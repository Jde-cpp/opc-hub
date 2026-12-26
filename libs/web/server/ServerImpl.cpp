#include "ServerImpl.h"
#include <absl/synchronization/notification.h>
#include <jde/fwk/crypto/issue.h>
#include <jde/fwk/io/file.h>
#include <jde/fwk/process/execution.h>
#include <jde/ql/ql.h>
#include <jde/ql/QLAwait.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/web/server/IHttpRequestAwait.h>
#include <jde/web/server/IWebsocketSession.h>
#define let const auto

namespace Jde::Web{
namespace Server{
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
	struct Connection;
	struct Listener final{
		Listener( executor_type strand, Duration ioTimeout )ι: Strand{ move(strand) }, IoTimeout{ ioTimeout }{ ReadTrustedProxies(); }
		Ω Of( IRequestHandler& handler )ι->sp<Listener>&{ return handler._listener; }
		α ReadTrustedProxies()ι->void;
		α UserEndpoint( const tcp::endpoint& peer, const TRequestType& request )ι->tcp::endpoint;

		sp<net::cancellation_signal> Signal{ ms<net::cancellation_signal>() };
		executor_type Strand;
		const Duration IoTimeout;
		concurrent_flat_map<const Connection*, wp<Connection>> Connections;
	private:
		absl::Mutex _proxiesMutex;
		vector<net::ip::address> _proxies ABSL_GUARDED_BY(_proxiesMutex);//each plain:  /http/trustedProxies, as ReadTrustedProxies read it.
		std::atomic_flag _unlistedFrontWarned;
	};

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
	α Listener::UserEndpoint( const tcp::endpoint& peer, const TRequestType& request )ι->tcp::endpoint{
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

	using Response = http::response<http::string_body>;

	//One accepted connection, from its first byte to its close or its upgrade to a websocket.  Its coroutine, on a strand of its own,
	//holds the stream, reads each request, awaits its answer and writes it, each step under a deadline of its own.
	struct Connection final{
		Connection( executor_type strand, tcp::endpoint peer, sp<IRequestHandler> handler, sp<Listener> listener )ι:
			Strand{ move(strand) }, _handler{ move(handler) }, _index{ Internal::NextConnectionIndex() }, _listener{ move(listener) }, _peer{ move(peer) }
		{}
		α Run( StreamType stream )ε->net::awaitable<void, executor_type>;
		//On Strand.  One that owes no answer is cancelled;  one that does ends once the answer is written, and keeps `owed` until then.
		α Stop( sp<void> owed )ι->void;

		const executor_type Strand;
		net::cancellation_signal Signal;//emitted on Strand alone:  it has no lock of its own.
	private:
		Ŧ Serve( T& stream, beast::flat_buffer& buffer )ε->net::awaitable<void, executor_type>;
		Ŧ Write( T& stream, Response&& res )ε->net::awaitable<beast::error_code, executor_type>;
		Ŧ Close( T& stream )ε->net::awaitable<void, executor_type>;

		bool _answering{};//from a request's last byte to its answer's.
		const sp<IRequestHandler> _handler;//what a request awaits may outlast Server::Stop.
		const uint32 _index;
		const sp<Listener> _listener;
		sp<void> _owed;
		const tcp::endpoint _peer;
		bool _stopping{};
	};

	//A request or an upgrade from another site's page (OriginAllowed):  403 and the connection closed, nothing run and no session minted.
	Ω forbidOrigin( HttpRequest&& req )ι->Response{
		auto origin = req.Header( "origin" );
		return RestException{ EHttpStatus::Forbidden, SRCE_CUR, move(req), "Origin '{}' is not allowed.", move(origin) }.Response();
	}

	Ω graphQL( HttpRequest req, IRequestHandler& handler, Response& y )ι->AnyVoidTask{
		try{
			let returnRaw = req.Params().contains( "raw" );
			auto [query, vars] = req.GraphQLQuery();
			THROW_IFX( query.empty(), RestException(EHttpStatus::BadRequest, SRCE_CUR, move(req), "No query sent.") );
			req.LogRead( query, ELogLevel::Trace );
			optional<QL::RequestQL> q;
			try{
				q = QL::Parse( move(query), move(vars), handler.Schemas(), returnRaw );
			}
			catch( runtime_error& e ){
				DBGT( ELogTags::HttpServerRead, "parsing failed: {}", e.what() );
				y = Answer( move(e), move(req), "Query parsing failed.", handler, EHttpStatus::BadRequest ).Response();
				co_return;
			}
			THROW_IFX( q->IsMutation() && !req.IsPost(), RestException(EHttpStatus::BadRequest, SRCE_CUR, move(req), "Mutations must use post.") );//a GET must not have side effects.
			if( Logging::ShouldLog(ELogLevel::Debug, ELogTags::HttpServerRead) ){
				req.LogRead( q->ToString(), ELogLevel::Debug );
			}

			QL::QLAwait ql{ move(*q), {req.SessionInfo}, handler.QLServer() };
			auto result = co_await Any( ql );
			y = req.Response( jobject{ {"data", move(result)} } );
		}
		catch( runtime_error& e ){
			let known = dynamic_cast<const Exception*>( &e );
			let parsing = known && !empty( known->Tags & ELogTags::Parsing );//json, or a value in it, that doesn't parse is the request's.
			y = Answer( move(e), move(req), parsing ? "Query parsing failed." : "Query failed.", handler, parsing ? optional{EHttpStatus::BadRequest} : nullopt ).Response();
		}
	}

	Ω customRequest( HttpRequest req, IRequestHandler& handler, Response& y )ι->AnyVoidTask{
		//keep the await in the coroutine frame instead of a temporary: it took ownership of req, and the catch below needs
		//the request back to build the error response - a moved-from one loses the session-id authorization header & version.
		auto requestAwait = handler.HandleRequest( move(req) );
		try{
			HttpTaskResult result = co_await Any( *requestAwait );
			THROW_IFX( !result.Request, Exception(SRCE_CUR, ELogLevel::Critical, "Request not set.") );
			let sl = result.Source.value_or( SRCE_CUR );
			if( result.Body )//a file of the site (StaticSite), sent as is - the resolver's headers ride on the request's ResponseHeaders.
				y = result.Request->Response( move(*result.Body), result.ContentType, sl );
			else
				y = result.Request->Response( move(result.Json), sl );
		}
		catch( runtime_error& e ){
			y = Answer( move(e), move(requestAwait->Request()), "Request failed.", handler ).Response();
		}
	}

	Ω serverSettings( HttpRequest req, IRequestHandler& handler, Response& y )ι->AnyVoidTask{
		auto j = handler.ServerSettings();
		try{
			sp<SessionInfo> session;
			//a session id, or none:  a call with no header, a page's first, is minted its session and told it, as every route tells one
			//(HttpRequest::Response), so the page keeps it and `active` says whose it is - the guest's where one is set (#483), else
			//nobody's.  It used to mint none, the answer carrying none back:  one orphan per page load.  A Bearer header is a sign-in,
			///login's, and mints none here.
			if( let authorization = req.Header("authorization"); !authorization.starts_with("Bearer ") ){
				Sessions::UpsertAwait upsert{ handler.WebSessions(), authorization, req.UserEndpoint.address().to_string(), false, handler.Authority(), false };
				session = co_await Any( upsert );
				req.SessionInfo = session;
			}
			j["active"] = ( bool )session && session->UserPK;
		}
		catch( Exception& e ){
			if( let status = CredentialStatus(e); status!=EHttpStatus::Unauthorized ){//not known to have ended:  the page drops a session that isn't active.
				y = Answer( move(e), move(req), "Could not get sessionInfo.", handler, status ).Response();
				co_return;
			}
			j["active"] = false;
			e.SetLevel( ELogLevel::Trace );
		}
		y = req.Response( move(j) );
		y.set( http::field::content_type, "application/json" );
	}

	Ω handle( HttpRequest req, IRequestHandler& handler, Response& y )ι->AnyVoidTask{
		if( req.IsGet("/serverSettings") ){
			co_await serverSettings( move(req), handler, y );
			co_return;
		}
		try{
			req.DecodeBody();
		}
		catch( runtime_error& e ){
			y = Answer( move(e), move(req), "Could not read the body.", handler ).Response();
			co_return;
		}
		try{
			Sessions::UpsertAwait upsert{ handler.WebSessions(), req.Header("authorization"), req.UserEndpoint.address().to_string(), false, handler.Authority() };
			req.SessionInfo = co_await Any( upsert );
		}
		catch( runtime_error& e ){
			let status = CredentialStatus( e );
			y = Answer( move(e), move(req), "Could not get sessionInfo.", handler, status ).Response();
			co_return;
		}
		if( req.IsGet("/graphql") || req.IsPost("/graphql") ){
			co_await graphQL( move(req), handler, y );
			y.set( http::field::content_type, "application/graphql-response+json" );
		}
		else
			co_await customRequest( move(req), handler, y );
	}
	//`handle` for the connection's coroutine, asio's:  `answered` is its completion, posted to its strand.
	Ω answer( auto answered, HttpRequest req, sp<IRequestHandler> handler )ι->VoidTask{
		Response y{ http::status::internal_server_error, 11 };
		try{
			co_await handle( move(req), *handler, y );
		}
		catch( const Exception& ){//no runtime_error, which `handle` answers.
			y = { http::status::internal_server_error, 11 };
			y.prepare_payload();
		}
		auto strand = net::get_associated_executor( answered );
		net::post( strand, [answered=move(answered), y=move(y)]()mutable{ move(answered)( move(y) ); } );
	}

	α Connection::Stop( sp<void> owed )ι->void{
		_stopping = true;
		if( _answering )
			_owed = move( owed );
		else
			Signal.emit( net::cancellation_type::all );
	}

	α Connection::Run( StreamType stream )ε->net::awaitable<void, executor_type>{
		beast::flat_buffer buffer;
		stream.expires_after( _listener->IoTimeout );
		auto [ec, isSsl] = co_await beast::async_detect_ssl( stream, buffer );
		if( ec )
			CodeException{ ec, ELogTags::Server | ELogTags::Http, ELogLevel::Debug };
		else if( !isSsl )
			co_await Serve( stream, buffer );
		else{
			beast::ssl_stream<StreamType> sslStream{ move(stream), _handler->Context() };
			beast::get_lowest_layer( sslStream ).expires_after( _listener->IoTimeout );
			auto [ec, bytes_used] = co_await sslStream.async_handshake( ssl::stream_base::server, buffer.data() );
			if( ec ){
				CodeException{ ec, ELogTags::Server | ELogTags::Http, ELogLevel::Warning };
				co_return;
			}
			buffer.consume( bytes_used );
			co_await Serve( sslStream, buffer );
		}
	}

	Ŧ Connection::Serve( T& stream, beast::flat_buffer& buffer )ε->net::awaitable<void, executor_type>{
		constexpr bool isSsl = !std::is_same_v<T,StreamType>;
		for( bool first{true}, keepAlive{true}; keepAlive && !_stopping; first=false ){
			http::request_parser<http::string_body> parser;
			parser.body_limit( BodyLimit() );
			beast::get_lowest_layer( stream ).expires_after( _listener->IoTimeout );
			auto [ec, _] = co_await http::async_read( stream, buffer, parser );
			if( ec ){
				CodeException{ ec, ELogTags::HttpServerRead, first || parser.got_some() ? ErrorSeverity(ec, EErrorRole::HttpServerRead) : ELogLevel::Trace };
				if( ec!=http::error::end_of_stream )
					co_return;
				break;
			}

			let allowed = OriginAllowed( parser.get() );
			let upgrade = websocket::is_upgrade( parser.get() );
			auto user = _listener->UserEndpoint( _peer, parser.get() );
			if( allowed && upgrade ){
				beast::get_lowest_layer( stream ).expires_never();//the websocket::stream uses its own timeout settings.
				if( auto session = _handler->WebsocketSession(ms<SocketStream<websocket::stream<T>>>(move(stream), move(buffer)), parser.release(), move(user), _index); session )
					session->Run( _handler->WebSessions() );
				else
					WARNT( ELogTags::Socket | ELogTags::Server, "Request handler declined the websocket upgrade;  connection closed." );
				co_return;
			}

			_answering = true;
			HttpRequest req{ parser.release(), move(user), isSsl, _index };
			let options = req.Method()==http::verb::options;
			keepAlive = allowed && (options || req.IsPost("/ping"));//no request a handler answers keeps the connection (web-refactor B3).
			Response res;
			if( !allowed )
				res = forbidOrigin( move(req) );
			else if( options )
				res = SendOptions( move(req) );
			else if( keepAlive ){
				res = req.Response<http::string_body>();
				res.set( "summary", Ƒ("SSL={}", isSsl) );
				res.prepare_payload();
			}
			else{
				res = co_await net::async_initiate<const net::use_awaitable_t<executor_type>, void(Response)>( []( auto answered, HttpRequest req, sp<IRequestHandler> handler ){
					answer( move(answered), move(req), move(handler) );
				}, net::use_awaitable_t<executor_type>{}, move(req), _handler );
			}
			keepAlive = keepAlive && res.keep_alive() && !_stopping;
			res.keep_alive( keepAlive );//else a browser would reuse a connection that is already closing.
			ec = co_await Write( stream, move(res) );
			_answering = false;
			_owed = nullptr;
			if( ec ){
				CodeException{ ec, ELogTags::HttpServerWrite, ErrorSeverity(ec, EErrorRole::HttpServerWrite) };
				co_return;
			}
		}
		co_await Close( stream );
	}

	//The deadline is for each part of it to go out, not the whole:  a long download ends only where its peer has stopped reading.
	Ŧ Connection::Write( T& stream, Response&& res )ε->net::awaitable<beast::error_code, executor_type>{
		http::message_generator message{ move(res) };
		beast::error_code ec;
		while( !message.is_done() ){
			let buffers = message.prepare( ec );
			if( ec )
				break;
			beast::get_lowest_layer( stream ).expires_after( _listener->IoTimeout );
			uint sent;
			std::tie( ec, sent ) = co_await stream.async_write_some( buffers );
			if( ec )
				break;
			message.consume( sent );
		}
		co_return ec;
	}

	Ŧ Connection::Close( T& stream )ε->net::awaitable<void, executor_type>{
		beast::error_code ec;
		if constexpr( std::is_same_v<T,StreamType> )
			stream.socket().shutdown( tcp::socket::shutdown_send, ec );
		else{
			beast::get_lowest_layer( stream ).expires_after( 5s );//a peer that never answers the close_notify must not hold the socket.
			std::tie( ec ) = co_await stream.async_shutdown();
			if( ec )
				TRACET( ELogTags::HttpServerWrite, "shutdown: {}", ec.message() );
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

	α Internal::ConnectionCount( IRequestHandler& handler )ι->uint{
		let& listener = Listener::Of( handler );
		return listener ? listener->Connections.size() : 0;
	}

	constexpr auto _acceptBackoff{ std::chrono::milliseconds{100} };// short enough that recovery is prompt, long enough that a wedged accept loop is not a busy wait.
	Ω listen( tcp::endpoint endpoint, sp<IRequestHandler> handler, sp<Listener> listener )ι->net::awaitable<void, executor_type>{
		typename tcp::acceptor::rebind_executor<executor_with_default>::other acceptor{ co_await net::this_coro::executor };
		if( !initListener(acceptor, endpoint) ){
			DBGT( ELogTags::App, "!initListener" );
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
				beast::error_code endpointEc;
				auto peer = sock.remote_endpoint( endpointEc );
				if( endpointEc ){
					CodeException{ endpointEc, ELogTags::Server | ELogTags::Http, ELogLevel::Debug };
					continue;
				}
				auto connection = ms<Connection>( executor_type{sock.get_executor()}, move(peer), handler, listener );
				listener->Connections.emplace( connection.get(), connection );
				net::co_spawn(
					connection->Strand,
					connection->Run( StreamType(move(sock)) ),
					net::bind_cancellation_slot( connection->Signal.slot(),
					[listener, connection]( std::exception_ptr e ){//holds the connection while its coroutine runs.
						listener->Connections.erase( connection.get() );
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

	α Internal::Start( sp<IRequestHandler> handler )ε->void{
		loadServerCertificate( handler->Context(), handler->Settings().Crypto() );
		//the server is its own root: anchor the (possibly just-generated) cert for THIS process's web clients, so every
		//embedder gets trust plus register-before-first-client-context ordering by construction - each embedding test
		//main used to repeat the AddTrustAnchor incantation, and a forgotten one surfaced as an opaque TLS failure.
		//Benign in production: the anchor names a cert whose private key this process already holds.
		Client::Ssl::AddTrustAnchor( handler->Settings().Crypto().Certificate.Path );

		let port = handler->Settings().Port();
		let addressString = handler->Settings().Address();
		let address = tcp::endpoint{ net::ip::make_address(addressString), port };
		auto listener = ms<Listener>( net::make_strand(*Executor()), handler->Settings().IoTimeout() );
		net::co_spawn(
			listener->Strand,
			listen( address, handler, listener ),
			net::bind_cancellation_slot( listener->Signal->slot(), [listener]( std::exception_ptr ){} )
		);
		handler->BlockTillStarted();//until listen() has bound the port;  throws if it could not.
		Listener::Of( *handler ) = listener;//not before:  one that could not listen leaves the handler none.
		INFOT( ELogTags::App, "Web Server started:  {}:{}.", address.address().to_string(), address.port() );
	}

	α Internal::NextConnectionIndex()ι->uint32{
		static atomic<uint32> _connectionIndex{};
		return _connectionIndex.fetch_add( 1, std::memory_order_relaxed );
	}
	constexpr Duration _stopTimeout{ 5s };//well under /shutdown/timeout, the whole shutdown's.
	α Internal::Stop( sp<IRequestHandler>&& handler, bool terminate, SL sl )ι->void{
		if( auto listener = std::exchange(Listener::Of(*handler), nullptr); listener ){
			//The requests being answered are let finish, for a time:  the shutdowns that follow this one take what they use.
			let answered = ms<absl::Notification>();
			sp<void> owed{ nullptr, [answered]( void* ){ answered->Notify(); } };//gone once each connection has been told, and has written the answer it owes.
			net::post( listener->Strand, [listener, owed=move(owed)]{//on the accept loop's strand, so every connection it has registered is here to tell.
				listener->Signal->emit( net::cancellation_type::all );
				listener->Connections.visit_all( [&owed]( auto& entry ){
					if( auto connection = entry.second.lock(); connection ){
						let strand = connection->Strand;
						net::post( strand, [connection=move(connection), owed]{ connection->Stop( owed ); } );
					}
				} );
			} );
			if( !answered->WaitForNotificationWithTimeout(absl::FromChrono(_stopTimeout)) )
				WARNT( ELogTags::App | ELogTags::Shutdown, "Web Server stopped with a request still unanswered after {}.", Chrono::ToString(_stopTimeout) );
		}
		handler->Stop( terminate, sl );
		//Close each session: a pending async_read holds the session (and io_context work count)
		//alive, so a peer that never disconnects (e.g. an abandoned client socket) would keep ioc->run() from returning and
		//wedge shutdown at the executor join. Close hops to the stream's strand, so calling it from this (shutdown) thread
		//while io threads run the sessions' handlers is safe; async_close completes the read, and the close closure keeps the
		//session alive until then.
		for( auto& socket : handler->WebSessions()->Sockets() )
			socket->Close();
	}
}
	//A second copy of a running product found its port taken only here, in Start - after its whole startup had run against the
	//first's database:  the hub's ended every live app connection and registered itself (reviews/install-issues.md #56).  The same
	//open, option and bind as the listener, on a throwaway acceptor, released before Start binds for real.
	α Server::ThrowIfPortTaken( str addressString, PortType port, SL sl )ε->void{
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
	α Server::ReadTrustedProxies( IRequestHandler& handler )ι->void{
		if( let& listener = Listener::Of(handler); listener )
			listener->ReadTrustedProxies();
	}
	α Server::Listener::ReadTrustedProxies()ι->void{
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

	Ω allowMethods()ι->str{
		static const string y = Settings::FindString( "/http/accessControl/allowMethods" ).value_or( "GET, POST, OPTIONS" );
		return y;
	}
	Ω allowHeaders()ι->str{
		static const string y = Settings::FindString( "/http/accessControl/allowHeaders" ).value_or( "Content-Type, Authorization, Content-Encoding" );//Content-Encoding is not CORS-safelisted, and SendOptions advertises gzip bodies.
		return y;
	}
	α Server::SendOptions( const HttpRequest&& req )ι->http::response<http::string_body>{
		auto res = req.Response<http::string_body>( http::status::no_content );
		res.set( http::field::access_control_allow_methods, allowMethods() );
		res.set( http::field::accept_encoding, "gzip" );//request bodies - DecodeBody inflates them.
		res.set( http::field::access_control_allow_headers, allowHeaders() );
		res.set( http::field::access_control_expose_headers, "Authorization" );
		res.set( http::field::access_control_max_age, "7200" ); //2 hours chrome max
		return res;
	}
}