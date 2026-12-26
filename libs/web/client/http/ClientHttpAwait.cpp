#include <jde/web/client/http/ClientHttpAwait.h>
#include <thread>
#include <jde/fwk/process/execution.h>
#include <jde/web/Gzip.h>
#include <jde/web/client/client.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/web/client/http/ClientHttpException.h>
#include <jde/web/client/http/ClientHttpResException.h>
#include "webClientUtils.h"

#define let const auto

namespace Jde::Web{
	Duration _handshakeTimeout{};
	Ω handshakeTimeout()ι{
		if( _handshakeTimeout==Duration::zero() )
			_handshakeTimeout = Settings::FindDuration( "/web/client/timeoutHandshake" ).value_or( std::chrono::seconds(30) );
		return _handshakeTimeout;
	}
	Duration _timeout{};
	Ω timeout()ι{
		if( _timeout==Duration::zero() )
			_timeout = Settings::FindDuration( "/web/client/timeout" ).value_or( std::chrono::seconds(30) );
		return _timeout;
	}
	constexpr ELogTags _tags{ ELogTags::HttpClientWrite };
	constexpr auto _token{ net::as_tuple(net::use_awaitable) };

	//Process shutdown waits out the requests still in flight, their connections' shutdowns included.
	static atomic<uint> _inFlight{};
	struct InFlight final{
		InFlight()ι{ ++_inFlight; }
		InFlight( const InFlight& )ι{ ++_inFlight; }
		~InFlight(){ --_inFlight; }
	};
	struct RequestShutdown final : IShutdown{
		RequestShutdown()ι{ Execution::AddShutdown(this); }
		α Shutdown( bool terminate, SL )ι->void override{
			while( !terminate && _inFlight )
				std::this_thread::sleep_for( 100ms );
		}
	};
	RequestShutdown _requestShutdown;

	using PlainStream = beast::tcp_stream;
	using SslStream = beast::ssl_stream<beast::tcp_stream>;

	Ŧ makeStream( const net::any_io_executor& strand, str host )ε->T{
		using namespace Client;
		if constexpr( std::is_same_v<T,PlainStream> )
			return T{ strand };
		else{
			T stream{ strand, Ssl::Context() };
			if( !SSL_set_tlsext_host_name(stream.native_handle(), host.c_str()) )
				throw ClientHttpException{ beast::error_code{static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()}, host };
			Ssl::SetVerifyHost( stream, host );//C1: the context brings the trust anchors, this binds the answer to the host we dialled.
			return stream;
		}
	}

	Ω shutdown( SslStream stream, InFlight )ι->net::awaitable<void>{
		beast::get_lowest_layer( stream ).expires_after( handshakeTimeout() );
		let [ec] = co_await stream.async_shutdown( _token );
		if( ec )
			LOG( ErrorSeverity(ec, EErrorRole::HttpClientShutdown), ELogTags::Shutdown | ELogTags::Http | ELogTags::Client, "shutdown: {}", ec.message() );
	}

	//One exchange on a connection of its own:  resolve, connect, handshake if TLS, write, read.  T: PlainStream | SslStream.
	//`asked` is set once any of the request may have reached the peer.
	Ŧ send( const Client::Url& url, const http::request<http::string_body>& req, const Client::HttpAwaitArgs& args, bool& asked, SL sl )ε->net::awaitable<Client::ClientHttpRes>{
		using namespace Client;
		let& [host, port, _] = url.Origin;
		let& target = url.Target;
		let handshake = args.HandshakeTimeout==Duration::zero() ? handshakeTimeout() : args.HandshakeTimeout;
		let strand = co_await net::this_coro::executor;
		auto stream = makeStream<T>( strand, host );
		tcp::resolver resolver{ strand };
		auto [ec, resolved] = co_await resolver.async_resolve( host, std::to_string(port), _token );
		if( ec )
			throw ClientHttpException{ ec };
		beast::get_lowest_layer( stream ).expires_after( handshake );
		std::tie( ec, std::ignore ) = co_await beast::get_lowest_layer( stream ).async_connect( PreferV4(resolved), _token );// async_connect walks endpoints serially; try IPv4 first to avoid dead-IPv6 connect stalls (see PreferV4).
		if( ec )
			throw ClientHttpException{ ec };
		if constexpr( std::is_same_v<T,SslStream> ){
			beast::get_lowest_layer( stream ).expires_after( handshake );
			std::tie( ec ) = co_await stream.async_handshake( ssl::stream_base::client, _token );
			if( ec )
				throw ClientHttpException{ ec };
		}

		LOGSL( ELogLevel::Trace, sl, _tags, "{}:{}{} - {}", host, port, target, req.body().substr(0, MaxLogLength()) );
		beast::get_lowest_layer( stream ).expires_after( args.Timeout==Duration::zero() ? timeout() : args.Timeout );
		beast::flat_buffer buffer;
		http::response_parser<http::string_body> parser;
		parser.body_limit( args.MaxBody );
		parser.skip( req.method()==http::verb::head );//its answer has a body's headers and no body.
		asked = true;
		std::tie( ec, std::ignore ) = co_await http::async_write( stream, req, _token );
		if( !ec )
			std::tie( ec, std::ignore ) = co_await http::async_read( stream, buffer, parser, _token );

		if constexpr( std::is_same_v<T,SslStream> )
			net::co_spawn( strand, shutdown(move(stream), {}), net::detached );//started, not awaited: the response does not wait on the peer's close_notify.
		else{
			beast::error_code shutdownEc;
			stream.socket().shutdown( tcp::socket::shutdown_both, shutdownEc );
			if( shutdownEc )
				LOG( ErrorSeverity(shutdownEc, EErrorRole::HttpClientShutdown), ELogTags::Shutdown | ELogTags::Http | ELogTags::Client, "shutdown: {}", shutdownEc.message() );
		}
		if( ec )
			throw ClientHttpException{ ec, host, target, port };
		auto res = parser.release();
		if( IsGzip(res[http::field::content_encoding]) && res.body().size() ){
			auto inflated = Gunzip( res.body(), args.MaxInflated );
			if( !inflated )
				throw ClientHttpException{ http::error::body_limit, host, target, port };
			res.body() = move( *inflated );
		}
		ClientHttpRes y{ move(res) };
		LOGSL( ELogLevel::Trace, sl, ELogTags::HttpClientRead, "{}:{}{} - {}", host, port, target, y.Body().substr(0, MaxLogLength()) );
		co_return y;
	}

	//Asked twice, it does what it does once (RFC 9110 9.2.2).
	Ω idempotent( http::verb method )ι->bool{
		using enum http::verb;
		return method==get || method==head || method==options || method==trace || method==put || method==delete_;
	}
	//The request as it is made of the next hop.
	Ω redirect( http::request<http::string_body>& req, const Client::Url& from, const Client::Url& to, http::status status, const Client::HttpAwaitArgs& args )ε->void{
		req.target( to.Target );
		req.set( http::field::host, to.Origin.Authority() );
		if( args.UserAgent.empty() )
			req.set( http::field::user_agent, Client::UserAgent(to.Origin.IsSsl) );
		//Whoever controls the Location would otherwise be handed the caller's session id or bearer token.
		if( from.Origin!=to.Origin && req.erase(http::field::authorization) )
			DBG( "dropping Authorization: {} is not {}", to.Origin.Authority(), from.Origin.Authority() );
		if( (uint)status<307 && req.method()!=http::verb::get && req.method()!=http::verb::head ){
			req.method( http::verb::get );
			req.body().clear();
			req.erase( http::field::content_type );
			req.prepare_payload();
		}
	}

	//The request and the redirects that follow it.  Spawned on a strand of its own.
	Ω request( Client::Url url, http::request<http::string_body> req, Client::HttpAwaitArgs args, SL sl, InFlight={}/*a parameter: counted from the call, not from when the strand gets to it.*/ )ε->net::awaitable<Client::ClientHttpRes>{
		using namespace Client;
		for( ;; ){
			ClientHttpRes res;
			for( bool retried{};; retried=true ){
				bool asked{};
				try{
					res = url.Origin.IsSsl ? co_await send<SslStream>( url, req, args, asked, sl ) : co_await send<PlainStream>( url, req, args, asked, sl );
					break;
				}
				catch( ClientHttpException& e ){//a peer that dropped the TLS stream without a close_notify gets one more attempt:  it may have done what it was asked.
					if( retried || !e.SslStreamTruncated() || (asked && !idempotent(req.method())) )
						throw;
				}
			}
			if( !res.IsRedirect() || !args.AllowRedirects ){
				THROW_IFX( res.IsError(), ClientHttpResException(move(res), url.ToString(), sl) );
				co_return res;
			}

			let location = res[http::field::location];
			if( !args.Redirects )//budget spent - a server redirecting to itself would otherwise loop forever.
				throw Exception{ sl, {ELogTags::HttpClientRead}, "Too many redirects from {} - last Location '{}'.", url.ToString(), location };
			--args.Redirects;
			auto to = url.Resolve( location, sl );
			if( args.OnRedirect )
				args.OnRedirect( res, to );
			DBG( "redirecting from {} to {}", url.ToString(), to.ToString() );
			redirect( req, url, to, res.Status(), args );
			url = move( to );
		}
	}

namespace Client{
	//What a header can carry:  a control character would end it and start another, and past beast's limit set() throws.  The
	//cut is in bytes, so a UTF-8 character it would split goes whole.
	Ω cleanUserAgent( string& userAgent )ι->void{
		std::erase_if( userAgent, []( char c ){ return (uint8)c<0x20 || c==0x7f; } );
		if( userAgent.size()<=1024 )
			return;
		userAgent.resize( 1024 );
		uint lead = userAgent.size()-1;
		while( lead && ((uint8)userAgent[lead] & 0xC0)==0x80 )
			--lead;
		const uint8 c = userAgent[lead];
		const uint length = c>=0xF0 ? 4 : c>=0xE0 ? 3 : c>=0xC0 ? 2 : 1;
		if( userAgent.size()-lead<length )
			userAgent.resize( lead );
	}

	Ω makeRequest( const Url& url, string&& body, http::verb verb, const HttpAwaitArgs& args, SL sl )ε->http::request<http::string_body>{
		THROW_IFSL( verb==http::verb::trace && body.size(), "A TRACE has no body." );//beast's prepare_payload would throw a logic_error.
		http::request<http::string_body> req{ verb, url.Target, 11 };
		auto set = [&]( http::field field, sv value ){//beast throws for one past 65,533 bytes, and writes any other as it is.
			THROW_IFSL( std::ranges::any_of(value, [](char c){ return ((uint8)c<0x20 && c!='\t') || c==0x7f; }), "The {} header has a control character.", sv{http::to_string(field)} );
			if( value.size() )
				req.set( field, value );
		};
		set( http::field::host, url.Origin.Authority() );
		set( http::field::user_agent, args.UserAgent.empty() ? UserAgent(url.Origin.IsSsl) : args.UserAgent );
		set( http::field::content_type, args.ContentType );
		set( http::field::accept_encoding, "gzip" );
		set( http::field::authorization, args.Authorization );
		set( http::field::origin, args.Origin );
		req.body() = move( body );
		req.prepare_payload();
		return req;
	}

	ClientHttpAwait::ClientHttpAwait( Url url, string&& body, http::verb verb, HttpAwaitArgs&& args, SL sl )ε:
		base{ sl },
		_args{ move(args) },
		_url{ move(url) },
		_ioContext{ Executor() }{
		if( let asked = _args.Verb.value_or(http::verb::unknown); asked!=http::verb::unknown )
			verb = asked;
		cleanUserAgent( _args.UserAgent );
		_request = makeRequest( _url, move(body), verb, _args, sl );
	}
	ClientHttpAwait::ClientHttpAwait( string host, string target, PortType port, HttpAwaitArgs args, SL sl )ε:
		ClientHttpAwait{ Url{{move(host), port, args.IsSsl}, move(target), sl}, {}, http::verb::get, move(args), sl }
	{}
	ClientHttpAwait::ClientHttpAwait( string host, string target, string body, PortType port, HttpAwaitArgs args, SL sl )ε:
		ClientHttpAwait{ Url{{move(host), port, args.IsSsl}, move(target), sl}, move(body), http::verb::post, move(args), sl }
	{}

	α ClientHttpAwait::Suspend()ι->void{
		net::co_spawn( net::make_strand(*_ioContext), request(_url, _request, _args, _sl), [this]( std::exception_ptr exp, ClientHttpRes res )ι{
			if( !exp ){
				Resume( move(res) );
				return;
			}
			try{
				std::rethrow_exception( exp );
			}
			catch( runtime_error& e ){//ResumeExp takes runtime_error - a Jde/ClientHttp exception keeps its type through it.
				ResumeExp( move(e) );
			}
			catch( std::exception& e ){//a logic_error must still fail the caller rather than hang it.
				ResumeExp( Exception{_sl, ELogLevel::Critical, "{}", e.what()} );
			}
		});
	}

	α ClientHttpAwait::await_resume()ε->ClientHttpRes{
		if( !Promise() )
			throw Exception( "Executor down." );
		return base::await_resume();
	}
}}