#include "ServerImpl.h"
#include <boost/asio/experimental/parallel_group.hpp>
#include <jde/fwk/crypto/issue.h>
#include <jde/fwk/io/file.h>
#include <jde/fwk/process/execution.h>
#include "jde/db/DBException.h"
#include <jde/ql/ql.h>
#include <jde/ql/Batch.h>
#include <jde/ql/QLAwait.h>
#include <jde/access/AccessException.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/web/server/IHttpRequestAwait.h>
#include <jde/web/server/IWebsocketSession.h>
#include <jde/web/server/RestException.h>
#include <jde/web/server/SettingQL.h>
#define let const auto

namespace Jde::Web{
namespace Server{
	Τ Ω doEof( T& stream )ι->net::awaitable<void, executor_type>{ beast::error_code ec; stream.socket().shutdown( tcp::socket::shutdown_send, ec ); co_return; }
	Τ Ω doEof( beast::ssl_stream<T>& stream )ι->net::awaitable<void, executor_type>{ co_await stream.async_shutdown(); }

	Ω plain( const net::ip::address& a )ι->net::ip::address{//a dual-stack listener reads 127.0.0.1 as ::ffff:127.0.0.1
		return a.is_v6() && a.to_v6().is_v4_mapped() ? net::ip::address{ net::ip::make_address_v4(net::ip::v4_mapped, a.to_v6()) } : a;
	}
	//make_address, refusing an address with a port, which Windows' parse (WSAStringToAddressA) takes and drops.
	Ω makeAddress( sv text, beast::error_code& ec )ι->net::ip::address{
		auto y = net::ip::make_address( text, ec );
		if( !ec && (y.is_v4() ? text.contains(':') : text.contains(']')) )
			ec = net::error::invalid_argument;
		return y;
	}
	absl::Mutex _proxiesMutex;
	vector<net::ip::address> _proxies ABSL_GUARDED_BY(_proxiesMutex);//each plain:  /http/trustedProxies, as ReadTrustedProxies read it.
	std::atomic_flag _unlistedFrontWarned;

	//The caller a trusted front's X-Forwarded-For names, read from its end past each address that is a listed front too, a front
	//before the front:  the first that is not, whatever the caller wrote ahead of it, or the first of a header of fronts alone.  An
	//entry that does not parse stops the walk at the front after it;  the last one not parsing, there is none.  Repeated lines are
	//one list (RFC 9110 §5.3), a field's lines adjacent in beast's list.
	Ω forwardedCaller( auto line, auto end, const vector<net::ip::address>& proxies )ι->optional<net::ip::address>{
		optional<net::ip::address> caller;
		for( auto it = end; it!=line; ){
			sv list = (--it)->value();
			for( auto more = true; more; ){
				let comma = list.rfind( ',' );
				more = comma!=sv::npos;
				beast::error_code ec;
				let address = makeAddress( Str::Trim(more ? list.substr(comma+1) : list), ec );
				if( ec )
					return caller;
				caller = address;
				if( find(proxies, plain(address))==proxies.end() )
					return caller;
				if( more )
					list = list.substr( 0, comma );
			}
		}
		return caller;
	}
	//The address a request came from.  Behind a front every peer is the front, which appends the caller's own address to
	//X-Forwarded-For:  where the peer is one of /http/trustedProxies, the header names the caller (forwardedCaller).  A peer outside
	//the list is the caller itself and the header its own claim, so it is not read;  no header, or none that parses, keeps the peer.
	//The front's connection has a port, the caller's is not known.  A loopback peer forwarding with no front listed is a front the
	//settings miss, so every caller would be the front:  a Warning, once.
	Ω userEndpoint( const tcp::endpoint& peer, const TRequestType& request )ι->tcp::endpoint{
		auto [line, end] = request.equal_range( "X-Forwarded-For" );
		if( line==end )
			return peer;
		let peerAddress = plain( peer.address() );
		optional<net::ip::address> caller;
		bool noneListed;
		{
			rl _{ _proxiesMutex };
			noneListed = _proxies.empty();
			if( find(_proxies, peerAddress)!=_proxies.end() )
				caller = forwardedCaller( line, end, _proxies );
		}
		if( noneListed && peerAddress.is_loopback() && !_unlistedFrontWarned.test_and_set() )
			WARNT( ELogTags::App, "X-Forwarded-For came from {}, a front on this host, but /http/trustedProxies lists none, so every caller is taken for the front.  List the front there;  a key over a hidden one shows only with ':::'.", peerAddress.to_string() );
		return caller ? tcp::endpoint{ *caller, 0 } : peer;
	}

	//A request or an upgrade from another site's page (OriginAllowed):  403 and the connection closed, nothing run and no session minted.
	Ω forbidOrigin( HttpRequest&& req )ι->http::message_generator{
		auto origin = req.Header( "origin" );
		auto res = RestException{ EHttpStatus::Forbidden, SRCE_CUR, move(req), "Origin '{}' is not allowed.", move(origin) }.Response();
		res.keep_alive( false );
		return res;
	}

	Τ Ω runSession( T& stream, beast::flat_buffer& buffer, tcp::endpoint peer, bool isSsl, uint32 connectionIndex, IRequestHandler* reqHandler )ι->net::awaitable<void, executor_type>{
		optional<http::request_parser<http::string_body>> parser;// a new parser must be used for every message so we use an optional to reconstruct it every time.
		parser.emplace();
		parser->body_limit( BodyLimit() );
		auto [ec, bytes_transferred] = co_await http::async_read( stream, buffer, *parser );
		if( ec == http::error::end_of_stream )
			co_await doEof( stream );
		if( ec ){
			CodeException{ ec, ELogTags::HttpServerRead, ErrorSeverity(ec, EErrorRole::HttpServerRead) };
			co_return;
		}

		// this can be while ((co_await net::this_coro::cancellation_state).cancelled() == net::cancellation_type::none) on most compilers
		for( auto cs = co_await net::this_coro::cancellation_state; cs.cancelled() == net::cancellation_type::none; cs = co_await net::this_coro::cancellation_state ){
			let allowed = OriginAllowed( parser->get() );
			if( allowed && websocket::is_upgrade(parser->get()) ){
				beast::get_lowest_layer(stream).expires_never();// Disable the timeout. The websocket::stream uses its own timeout settings.
				auto user = userEndpoint( peer, parser->get() );
				Internal::RunSocketSession( reqHandler->WebsocketSession(ms<RestStream<T>>(move(stream)), move(buffer), parser->release(), move(user), connectionIndex), reqHandler );
				co_return;
			}
			auto user = userEndpoint( peer, parser->get() );
			HttpRequest req{ parser->release(), move(user), isSsl, connectionIndex };
			optional<http::message_generator> res;
			if( !allowed )
				res = forbidOrigin( move(req) );
			else if( req.Method() == http::verb::options )
				res = SendOptions( move(req) );
			else if( req.IsPost("/ping") ){
				auto pingRes{ req.Response<http::empty_body>() };
				pingRes.set( "summary", Jde::format("SSL={}", isSsl) );
				pingRes.prepare_payload();
				res = move(pingRes);
			}
			else if( req.IsGet("/serverSettings") ){
				SendServerSettings( move(req), ms<RestStream<T>>(move(stream)), reqHandler->AppServer() );
				co_return;
			}
			if( !res ){
				HandleRequest( move(req), ms<RestStream<T>>(move(stream)), reqHandler );
				co_return;//the socket is the RestStream's now, and it answers Connection: close - no keep-alive (web-refactor B3).
			}
			if( res && !res->keep_alive() ){
				auto [ec, sz] = co_await beast::async_write( stream, move(*res) );
				if( ec )
					CodeException{ ec, ELogTags::HttpServerWrite, ELogLevel::Debug };
				co_return;
			}
			parser.reset();// we must use a new parser for every async_read
			parser.emplace();
			parser->body_limit( BodyLimit() );//the keep-alive parser is rebuilt per message, so it needs the same cap.
			http::message_generator msg{ move(*res) };
			auto [_, ec_r, sz_r, ec_w, sz_w ] = co_await net::experimental::make_parallel_group(
				http::async_read( stream, buffer, *parser, net::deferred ),
				beast::async_write( stream, move(msg), net::deferred ) ).async_wait( net::experimental::wait_for_all(), net::as_tuple(net::use_awaitable_t<executor_type>{}) );
			if (ec_r){
				CodeException{ ec_r, ELogTags::HttpServerRead, ELogLevel::Trace };
				co_return;
			}
			if (ec_w){
				CodeException{ ec_w, ELogTags::HttpServerWrite, ELogLevel::Trace };
				co_return;
			}
		}
	}

	Ω detectSession( StreamType stream, tcp::endpoint peer, Server::IRequestHandler* handler )ι->net::awaitable<void, executor_type>{
		beast::flat_buffer buffer;
		stream.expires_after( std::chrono::seconds(30) );// Set the timeout.
		auto [ec, isSsl] = co_await beast::async_detect_ssl( stream, buffer );// on_run
		if( ec ){
			CodeException{ ec, ELogTags::Server | ELogTags::Http, ELogLevel::Debug };
			co_return;
		}
		let index = Internal::NextConnectionIndex();
		if( isSsl ){
			beast::ssl_stream<StreamType> ssl_stream{ move(stream), handler->Context() };
			auto [ec, bytes_used] = co_await ssl_stream.async_handshake( ssl::stream_base::server, buffer.data() );
			if( ec ){
				CodeException{ ec, ELogTags::Server | ELogTags::Http, ELogLevel::Warning };
				co_return;
			}

			buffer.consume( bytes_used );
			co_await runSession( ssl_stream, buffer, move(peer), true, index, handler );
		}
		else
			co_await runSession( stream, buffer, move(peer), false, index, handler );
	}

	Ω send( HttpRequest&& req, sp<IRestStream> stream, jvalue j, sv contentType={}, SRCE )ι->void{
		auto res = req.Response( move(j), sl );
		if( contentType.size() )
			res.set( http::field::content_type, contentType );
		stream->AsyncWrite( move(res) );
	}

	Ω send( RestException&& e, sp<IRestStream> stream, sv contentType={} )ι->void{
		auto res = e.Response();
		if( contentType.size() )
			res.set( http::field::content_type, contentType );
		stream->AsyncWrite( move(res) );
	}

	Ω graphQL( HttpRequest req, sp<IRestStream> stream, IRequestHandler* reqHandler )->QL::QLAwait<>::Task{
		constexpr sv contentType = "application/graphql-response+json";
		try{
			let returnRaw = req.Params().contains( "raw" );
			auto [query, vars] = req.GraphQLQuery();
			THROW_IFX( query.empty(), RestException(EHttpStatus::BadRequest, SRCE_CUR, move(req), "No query sent.") );
			req.LogRead( query, ELogLevel::Trace );
			optional<QL::RequestQL> q;
			try{
				q = QL::Parse( move(query), move(vars), reqHandler->Schemas(), returnRaw );
			}
			catch( runtime_error& e ){
				DBGT( ELogTags::HttpServerRead, "parsing failed: {}", e.what() );
				co_return send( RestException{EHttpStatus::BadRequest, move(e), move(req), "Query parsing failed."}, move(stream), contentType );
			}
			THROW_IFX( q->IsMutation() && !req.IsPost(), RestException(EHttpStatus::BadRequest, SRCE_CUR, move(req), "Mutations must use post.") );//a GET must not have side effects.
			if( Logging::ShouldLog(ELogLevel::Debug, ELogTags::HttpServerRead) ){
				req.LogRead( q->ToString(), ELogLevel::Debug );
			}

			auto result = co_await QL::QLAwait{ move(*q), {req.SessionInfo}, reqHandler->QLServer() };
			jobject y{ {"data", move(result)} };
			send( move(req), move(stream), move(y), contentType );
		}
		catch( RestException& e ){
			send( move(e), move(stream), contentType );
			co_return;
		}
		catch( Access::AccessException& e ){
			send( RestException{e.HttpStatus(), move(e), move(req), "[{}]{}", reqHandler->UserName(e.Executer), e.what()}, move(stream), contentType ); //the exception owns its status - 403 for a denial, 401 only for an unknown executer (access-review3 #17).
		}
		catch( QL::CommitException& e ){
			req.ResponseHeaders.emplace( ErrorHeader, "commit" );
			send( RestException{move(e), move(req)}, move(stream), contentType );
		}
		catch( Exception& e ){
			if( !empty(e.Tags & ELogTags::Parsing) )
				send( RestException{EHttpStatus::BadRequest, move(e), move(req), "Query parsing failed."}, move(stream), contentType );
			else if( e.HttpStatus()!=EHttpStatus::InternalServerError && e.ClientDetail().empty() )//its what() is the client's message.
				send( RestException{move(e), move(req)}, move(stream), contentType );
			else//wrapped, not sliced:  a ClientDetail means what() carries internals - a DBException's names the statement - and the
				//status may be the subclass's own (#520 review #8).  Braced-init sequences left-to-right: the status reads before move(e) - do not switch to parens.
				send( RestException{e.HttpStatus(), move(e), move(req), "Query failed."}, move(stream), contentType );
			co_return;
		}
		catch( runtime_error& e ){
			send( RestException{EHttpStatus::InternalServerError, SRCE_CUR, move(req), "Query failed: {}", e.what()}, move(stream), contentType );
			co_return;
		}
	}

	Ω handleCustomRequest( HttpRequest req, sp<IRestStream> stream, IRequestHandler* reqHandler )ι->IHttpRequestAwait::Task{
		//keep the await in the coroutine frame instead of a temporary: it took ownership of req, and the catch blocks below need
		//the request back to build the error response - a moved-from one loses the session-id authorization header & version.
		auto requestAwait = reqHandler->HandleRequest( move(req) );
		try{
			HttpTaskResult result = co_await *requestAwait;
			THROW_IF( !result.Request, "Request not set." );
			if( result.Body )//a file of the site (StaticSite), sent as is - the resolver's headers ride on the request's ResponseHeaders.
				stream->AsyncWrite( result.Request->Response(move(*result.Body), result.ContentType, result.Source.value_or(SRCE_CUR)) );
			else
				send( move(*result.Request), move(stream), move(result.Json), {}, result.Source.value_or(SRCE_CUR) );
		}
		catch( RestException& e ){
			send( move(e), move(stream) );
		}
		catch( Exception& e ){
			if( e.HttpStatus()>=500 )//a relayed 401/409 is the caller's fault - only server faults escalate.
				e.SetLevel( ELogLevel::Critical );
			send( RestException{e.HttpStatus(), move(e), move(requestAwait->Request()), "Error handling request."}, move(stream) );
		}
	}

	//The listener's and ThrowIfPortTaken's, so the check refuses exactly the ports the listener would.
	template<class TAcceptor> Ω exclusiveUse( TAcceptor& acceptor, beast::error_code& ec )ι->void{
#ifdef _WIN32
		//On Windows SO_REUSEADDR lets a second socket bind a port another socket is *listening* on and take its connections, so a Start
		//on a held port succeeded where POSIX fails with EADDRINUSE (SocketTests.StartThrowsWhenPortIsHeld).  SO_EXCLUSIVEADDRUSE is the
		//Windows spelling of "mine alone"; it still allows re-binding over the previous listener's TIME_WAIT connections (Server 2003+).
		acceptor.set_option( net::detail::socket_option::boolean<SOL_SOCKET, SO_EXCLUSIVEADDRUSE>(true), ec );
#else
		acceptor.set_option( net::socket_base::reuse_address(true), ec );//restart over TIME_WAIT; POSIX still refuses a port with a live listener.
#endif
	}
	Ω initListener( typename tcp::acceptor::rebind_executor<executor_with_default>::other& acceptor, const tcp::endpoint& endpoint )ι->bool{
		beast::error_code ec;
		acceptor.open( endpoint.protocol(), ec );
		if( ec ){
			DBGT( ELogTags::App, "!initListener {}:{}", endpoint.address().to_string(), endpoint.port() );
			CodeException{ ec, ELogTags::Server | ELogTags::Http, ELogLevel::Critical };
			return false;
		}

		exclusiveUse( acceptor, ec );
		if( ec ){
			CodeException{ ec, ELogTags::Server | ELogTags::Http, ELogLevel::Critical };
			return false;
		}

		acceptor.bind( endpoint, ec );// Bind to the server address
		if( ec ){
			DBGT( ELogTags::App, "!initListener {}:{}", endpoint.address().to_string(), endpoint.port() );
			CodeException{ ec, ELogTags::Server | ELogTags::Http, ELogLevel::Critical };
			return false;
		}
		acceptor.listen( net::socket_base::max_listen_connections, ec );
		if( ec ){
			CodeException{ ec, ELogTags::Server | ELogTags::Http, ELogLevel::Critical };
			return false;
		}
		return true;
	}

	Ω loadServerCertificate( ssl::context& ctx, const Crypto::CryptoSettings& settings, SRCE )ε->void{
		Crypto::EnsureKeyCertificate( settings, sl );
		ctx.set_options( ssl::context::default_workarounds | ssl::context::no_sslv2 | ssl::context::single_dh_use );
		let cert = IO::Load( settings.Certificate.Path );
		ctx.use_certificate_chain( net::buffer(cert.data(), cert.size()) );

		ctx.set_password_callback( [=](uint, ssl::context_base::password_purpose){return settings.PrivateKey.Passcode;} );
		let key = IO::Load( settings.PrivateKey.Path );
		ctx.use_private_key( net::buffer(key.data(), key.size()), ssl::context::file_format::pem );
		static const string dhStatic =
			"-----BEGIN DH PARAMETERS-----\n"
			"MIIBCAKCAQEArzQc5mpm0Fs8yahDeySj31JZlwEphUdZ9StM2D8+Fo7TMduGtSi+\n"
			"/HRWVwHcTFAgrxVdm+dl474mOUqqaz4MpzIb6+6OVfWHbQJmXPepZKyu4LgUPvY/\n"
			"4q3/iDMjIS0fLOu/bLuObwU5ccZmDgfhmz1GanRlTQOiYRty3FiOATWZBRh6uv4u\n"
			"tff4A9Bm3V9tLx9S6djq31w31Gl7OQhryodW28kc16t9TvO1BzcV3HjRPwpe701X\n"
			"oEEZdnZWANkkpR/m/pfgdmGPU66S2sXMHgsliViQWpDCYeehrvFRHEdR9NV+XJfC\n"
			"QMUk26jPTIVTLfXmmwU0u8vUkpR7LQKkwwIBAg==\n"
			"-----END DH PARAMETERS-----\n";
		string dh = fs::exists( settings.DhPath ) ? IO::Load( settings.DhPath ) : dhStatic;
		ctx.use_tmp_dh( net::buffer(dh.data(), dh.size()) );
	}

	//A signal may only be emitted from the strand its coroutine runs on:  it has no lock of its own.
	struct Connection{ sp<net::cancellation_signal> Signal; executor_type Strand; };
	struct Listener final{
		Listener( executor_type strand )ι: Strand{ move(strand) }{}
		sp<net::cancellation_signal> Signal{ ms<net::cancellation_signal>() };
		executor_type Strand;
		concurrent_flat_map<const net::cancellation_signal*, Connection> Connections;
	};
	concurrent_flat_map<const IRequestHandler*, sp<Listener>> _listeners;
	α Internal::ConnectionCount()ι->uint{
		uint count{};
		_listeners.cvisit_all( [&count]( let& entry ){ count += entry.second->Connections.size(); } );
		return count;
	}

	constexpr auto _acceptBackoff{ std::chrono::milliseconds{100} };// short enough that recovery is prompt, long enough that a wedged accept loop is not a busy wait.
	Ω listen( tcp::endpoint endpoint, sp<IRequestHandler> handler, sp<Listener> listener )ι->net::awaitable<void, executor_type>{
		typename tcp::acceptor::rebind_executor<executor_with_default>::other acceptor{ co_await net::this_coro::executor };
		if( !initListener(acceptor, endpoint) ){
			DBGT( ELogTags::App, "!initListener" );
			_listeners.erase( handler.get() );
			handler->FailStart( Ƒ("could not listen on {}:{}", endpoint.address().to_string(), endpoint.port()) );//this co_return is before handler->Start(), so without it Internal::Start parks in BlockTillStarted forever.
			co_return;
		}

		TRACET( ELogTags::App, "Web Server accepting." );
		handler->Start();
		while( (co_await net::this_coro::cancellation_state).cancelled() == net::cancellation_type::none ){
			auto [ec, sock] = co_await acceptor.async_accept( executor_with_default{net::make_strand(acceptor.get_executor().get_inner_executor())} );
			if( ec ){//  Descriptor exhaustion is not a per-connection error - every following
				//accept fails the same way, so the loop spun at 100% cpu.  Pause long enough for closing sessions on the io
				//threads to hand descriptors back, and log it: the old `if(!ec)` left the spin with nothing in the log at all.
				let exhausted = ec==net::error::no_descriptors || ec==boost::system::errc::too_many_files_open_in_system || ec==net::error::no_buffer_space || ec==net::error::no_memory;
				CodeException{ ec, ELogTags::Server | ELogTags::Http, exhausted ? ELogLevel::Error : ELogLevel::Debug };
				if( exhausted ){
					typename net::steady_timer::rebind_executor<executor_with_default>::other backoff{ co_await net::this_coro::executor };
					backoff.expires_after( _acceptBackoff );
					co_await backoff.async_wait();
				}
			}
			else{
				if( (co_await net::this_coro::cancellation_state).cancelled()!=net::cancellation_type::none )
					break;//Stop has already cancelled the connections, so nothing would end this one.
				let exec = sock.get_executor();
				beast::error_code endpointEc;
				auto peer = sock.remote_endpoint( endpointEc );
				if( endpointEc ){
					CodeException{ endpointEc, ELogTags::Server | ELogTags::Http, ELogLevel::Debug };
					continue;
				}
				auto cancelSignal = ms<net::cancellation_signal>();
				listener->Connections.emplace( cancelSignal.get(), Connection{cancelSignal, executor_type{exec}} );
				net::co_spawn(
					exec,
					detectSession( StreamType(move(sock)), move(peer), handler.get() ),
					net::bind_cancellation_slot( cancelSignal->slot(),
					[listener, cancelSignal]( std::exception_ptr e ){
						listener->Connections.erase( cancelSignal.get() );
						//Do NOT rethrow: net::detached's handler has an empty body (asio/impl/detached.hpp), so it discards this.
						//Rethrowing would only reach the executor's catch-all, as an unexplained handler failure.  Log instead:
						//it keeps what detached silently dropped visible without changing who unwinds.
						if( e ){
							try{ std::rethrow_exception( e ); }
							catch( const std::exception& x ){ DBGT( ELogTags::Server|ELogTags::Http, "Session ended with an exception: {}", x.what() ); }
						}
					})
				);
			}
		}
	}

	//A second copy of a running product found its port taken only here, in Start - after its whole startup had run against the
	//first's database:  the hub's ended every live app connection and registered itself (reviews/install-issues.md #56).  The same
	//open, option and bind as the listener, on a throwaway acceptor, released before Start binds for real.
	α ThrowIfPortTaken( str addressString, PortType port, SL sl )ε->void{
		net::io_context ioc;
		tcp::acceptor acceptor{ ioc };
		beast::error_code ec;
		let address = net::ip::make_address( addressString, ec );
		if( !ec ){
			let endpoint = tcp::endpoint{ address, port };
			acceptor.open( endpoint.protocol(), ec );
			if( !ec )
				exclusiveUse( acceptor, ec );
			if( !ec )
				acceptor.bind( endpoint, ec );
		}
		if( ec )
			throw Exception{ sl, ELogLevel::Error, "Cannot listen on {}:{} - {}.  Is another copy running?", addressString, port, ec.message() };
	}

	α Internal::Start( sp<IRequestHandler> handler )ε->void{
		loadServerCertificate( handler->Context(), handler->Settings().Crypto() );
		//the server is its own root: anchor the (possibly just-generated) cert for THIS process's web clients, so every
		//embedder gets trust plus register-before-first-client-context ordering by construction - each embedding test
		//main used to repeat the AddTrustAnchor incantation, and a forgotten one surfaced as an opaque TLS failure.
		//Benign in production: the anchor names a cert whose private key this process already holds.
		Client::Ssl::AddTrustAnchor( handler->Settings().Crypto().Certificate.Path );

		ReadTrustedProxies();
		let port = handler->Settings().Port();
		let addressString = handler->Settings().Address();
		let address = tcp::endpoint{ net::ip::make_address(addressString), port };
		auto listener = ms<Listener>( net::make_strand(*Executor()) );
		_listeners.emplace( handler.get(), listener );
		net::co_spawn(
			listener->Strand,
			listen( address, handler, listener ),
			net::bind_cancellation_slot( listener->Signal->slot(), [listener]( std::exception_ptr ){} )
		);
		handler->BlockTillStarted(); // wait for boost to end.
		INFOT( ELogTags::App, "Web Server started:  {}:{}.", address.address().to_string(), address.port() );
	}

	//One map for every listener in the process (OpcHub runs two, Jde.Opc.Tests three): the id comes from NextConnectionIndex,
	//not a per-handler counter, or the second listener's sockets collided with the first's and emplace silently dropped them -
	//Sessions::Remove and Stop then never reached them.  The handler is kept so Stop closes only its own listener's sockets.
	struct SocketEntry{ const IRequestHandler* Handler; sp<IWebsocketSession> Session; };
	concurrent_flat_map<SocketId, SocketEntry> _socketSessions;
	α Internal::NextConnectionIndex()ι->uint32{
		static atomic<uint32> _connectionIndex{};
		return _connectionIndex.fetch_add( 1, std::memory_order_relaxed );
	}
	α Internal::Stop( sp<IRequestHandler>&& handler, bool terminate, SL sl )ι->void{
		sp<Listener> listener;
		_listeners.erase_if( handler.get(), [&listener]( let& entry ){ listener = entry.second; return true; } );
		if( listener )//on the accept loop's strand, so every connection it has registered is here to cancel.
			net::post( listener->Strand, [listener]{
				listener->Signal->emit( net::cancellation_type::all );
				listener->Connections.visit_all( []( auto& entry ){
					net::post( entry.second.Strand, [signal=entry.second.Signal]{ signal->emit( net::cancellation_type::all ); } );
				} );
			} );
		handler->Stop( terminate, sl );
		//Close each session, don't just drop the refs: a pending async_read holds the session (and io_context work count)
		//alive, so a peer that never disconnects (e.g. an abandoned client socket) would keep ioc->run() from returning and
		//wedge shutdown at the executor join. Close hops to the stream's strand, so calling it from this (shutdown) thread
		//while io threads run the sessions' handlers is safe; async_close completes the read; the close closure keeps the
		//session alive until then, and OnClose erases it from _socketSessions.
		let mine = [h=handler.get()]( auto& idEntry ){ return idEntry.second.Handler==h; };
		_socketSessions.visit_all( [&mine]( auto& idEntry ){ if( mine(idEntry) ) idEntry.second.Session->Close(); } );
		_socketSessions.erase_if( mine );//server sessions hold beast streams tied to the io_context; drop them here (still in the shutdown-function phase, io_context alive) so they don't outlive it and UAF at static destruction.
	}

	α Internal::RunSocketSession( sp<IWebsocketSession>&& session, const IRequestHandler* handler )ι->void{
		if( !session ){
			WARNT( ELogTags::Socket | ELogTags::Server, "Request handler declined the websocket upgrade;  connection closed." );
			return;
		}
		let id = session->Id();
		_socketSessions.emplace( id, SocketEntry{handler, session} );
		session->Run();
	}

	α Internal::RemoveSocketSession( SocketId id )ι->void{
		TRACET( ELogTags::SocketServerRead, "erased socket: {:x}", _socketSessions.erase(id) );
	}

	//#5: revoking a session has to reach the sockets running under it - Sessions::Remove only drops the _sessions entry, and each
	//IWebsocketSession holds its own sp<SessionInfo>.
	α Internal::CloseSocketSessions( SessionPK sessionId )ι->uint{
		vector<sp<IWebsocketSession>> sessions;
		_socketSessions.cvisit_all( [sessionId, &sessions]( auto& idEntry ){
			if( idEntry.second.Session->SessionId()==sessionId )
				sessions.push_back( idEntry.second.Session );
		} );
		for( auto& session : sessions )//outside the visit: Close net::dispatch'es, so it runs inline when the caller is already on the stream's strand, and its OnClose erases from _socketSessions - which would deadlock under the visit.
			session->Close();
		return sessions.size();
	}
}
	α Server::ReadTrustedProxies()ι->void{
		vector<net::ip::address> proxies;
		if( let setting = Json::FindValue(Settings::Value(), "/http/trustedProxies"); setting && !setting->is_null() && !setting->is_array() )
			WARNT( ELogTags::App, "/http/trustedProxies is {}, not a list of addresses - ignored.  X-Forwarded-For is read only from a peer at a listed address.", serialize(*setting) );
		for( let& entry : Settings::FindDefaultArray("/http/trustedProxies") ){
			beast::error_code ec;
			let address = entry.is_string() ? makeAddress( Settings::Expand(string{entry.get_string()}), ec ) : net::ip::address{};
			if( entry.is_string() && !ec )
				proxies.push_back( plain(address) );
			else
				WARNT( ELogTags::App, "/http/trustedProxies names {}, which is not an address - ignored.", serialize(entry) );
		}
		ul _{ _proxiesMutex };
		_proxies = move( proxies );
		_unlistedFrontWarned.clear();
	}
	α Server::HandleRequest( HttpRequest req, sp<IRestStream> stream, IRequestHandler* reqHandler )ι->TAwait<sp<SessionInfo>>::Task{
		try{
			req.DecodeBody();
		}
		catch( Exception& e ){
			send( RestException{move(e), move(req)}, move(stream) );//keeps DecodeBody's status and message.
			co_return;
		}
		try{
			req.SessionInfo = co_await Sessions::UpsertAwait( req.Header("authorization"), req.UserEndpoint.address().to_string(), false, reqHandler->AppServer() );
		}
		catch( runtime_error& e ){
			send( RestException{ EHttpStatus::Unauthorized, move(e), move(req), "Could not get sessionInfo."}, move(stream) );
			co_return;
		}
		if( req.IsGet("/graphql") || req.IsPost("/graphql") )
			graphQL( move(req), stream, reqHandler );
		else
			handleCustomRequest( move(req), move(stream), reqHandler );
	}

	Ω allowMethods()ι->str{
		static const string y = Settings::FindString( "/http/accessControl/allowMethods" ).value_or( "GET, POST, OPTIONS" );
		return y;
	}
	Ω allowHeaders()ι->str{
		static const string y = Settings::FindString( "/http/accessControl/allowHeaders" ).value_or( "Content-Type, Authorization, Content-Encoding" );//Content-Encoding is not CORS-safelisted, and SendOptions advertises gzip bodies.
		return y;
	}
	α Server::SendOptions( const HttpRequest&& req )ι->http::message_generator{
		auto res = req.Response<http::empty_body>( http::status::no_content );
		res.set( http::field::access_control_allow_methods, allowMethods() );
		res.set( http::field::accept_encoding, "gzip" );//request bodies - HandleRequest inflates them.
		res.set( http::field::access_control_allow_headers, allowHeaders() );
		res.set( http::field::access_control_expose_headers, "Authorization" );
		res.set( http::field::access_control_max_age, "7200" ); //2 hours chrome max
		return res;
	}
	α Server::SendServerSettings( HttpRequest req, sp<IRestStream> stream, sp<App::IApp> appClient )ι->Sessions::UpsertAwait::Task{
		jobject j;
		j["restSessionTimeout"] = ServerSetting( "restSessionTimeout", *appClient );
		j["connectionId"] = ServerSetting( "serverConnection", *appClient );
		try{
			sp<SessionInfo> session;
			//a session id, or none:  a call with no header, a page's first, is minted its session and told it, as every route tells one
			//(HttpRequest::Response), so the page keeps it and `active` says whose it is - the guest's where one is set (#483), else
			//nobody's.  It used to mint none, the answer carrying none back:  one orphan per page load.  A Bearer header is a sign-in,
			///login's, and mints none here.
			if( let authorization = req.Header("authorization"); !authorization.starts_with("Bearer ") ){
				session = co_await Sessions::UpsertAwait( authorization, req.UserEndpoint.address().to_string(), false, appClient, false );
				req.SessionInfo = session;
			}
			j["active"] = ( bool )session && session->UserPK;
		}
		catch( Exception& e ){
			j["active"] = false;
			e.SetLevel( ELogLevel::Trace );
		}

		send( move(req), move(stream), j, "application/json" );
	}
}