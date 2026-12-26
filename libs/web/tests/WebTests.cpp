#include <execution>
#include <absl/cleanup/cleanup.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/web/client/http/ClientHttpAwait.h>
#include <jde/web/client/http/ClientHttpResException.h>
#include <jde/web/Jwt.h>
#include <jde/fwk/chrono.h>
#include <jde/fwk/utils/Stopwatch.h>
#include <jde/fwk/str.h>
#include <jde/fwk/process/execution.h>
#include <jde/db/DBException.h>
#include <jde/ql/Batch.h>
#include <jde/web/server/Server.h>
#include <jde/tests/Capture.h>
#include <jde/tests/HttpTest.h>
#include "jde/fwk/exceptions/Exception.h"
#include "mocks/ServerMock.h"

#define let const auto

namespace Jde::Web{
	constexpr ELogTags _tags{ ELogTags::Test };
	using Mock::Host; using Mock::Port;

	struct WebTests : ::testing::Test{
	protected:
		WebTests():_requestHandler(ms<Mock::RequestHandler>(jobject{})) {}
		~WebTests() override{}

		Ω SetUpTestCase()->void;
		α SetUp()->void override{};
		α TearDown()->void override{}
		Ω TearDownTestCase()->void;

		sp<Server::IRequestHandler> _requestHandler;
	};
	constexpr sv ContentType{ "application/x-www-form-urlencoded" };
	static mutex _exceptionMutex;
	static up<Exception> _exception;
	Ω setException( Exception&& e )ι->void{
		lg _{ _exceptionMutex };
		if( !_exception )//keep the first: it carries the original context, and what follows is usually its fallout.
			_exception = e.Move();
	}
	Ω hasException()ι->bool{ lg _{ _exceptionMutex }; return _exception!=nullptr; }
	Ω takeException()ι->up<Exception>{ lg _{ _exceptionMutex }; return move(_exception); }

	//A plain connection of the test's own, for what ClientHttpAwait does not do:  several requests on one connection, or a
	//Content-Encoding on the request.  Reads are bounded, so a server that stops answering fails the test instead of hanging it.
	struct RawConnection final{
		RawConnection()ε{ _stream.connect( tcp::resolver{_ioc}.resolve(Host, std::to_string(Port)) ); }
		α Read()ι->std::pair<http::response<http::string_body>,beast::error_code>{
			http::response<http::string_body> res;
			beast::error_code ec;
			_stream.expires_after( 5s );
			http::async_read( _stream, _buffer, res, [&ec]( beast::error_code e, uint ){ ec = e; } );
			_ioc.restart();
			_ioc.run();
			return { move(res), ec };
		}
		α Exchange( http::request<http::string_body> req )ε->http::response<http::string_body>{
			req.set( http::field::host, Host );
			req.prepare_payload();
			http::write( _stream, req );
			auto [res, ec] = Read();
			THROW_IF( ec, "{} {}: {}", string{http::to_string(req.method())}, string{req.target()}, ec.message() );
			return move( res );
		}
	private:
		net::io_context _ioc;
		beast::tcp_stream _stream{ _ioc };
		beast::flat_buffer _buffer;
	};

	α WebTests::SetUpTestCase()->void{
		Stopwatch _{ "WebTests::SetUpTestCase", _tags };
		Mock::Start( Settings::AsObject("/http") );
	}

	α WebTests::TearDownTestCase()->void{
		Stopwatch _{ "WebTests::TearDownTestCase", _tags };
		Mock::Stop();
	}
	using Web::Client::ClientHttpAwait;
	using Web::Client::ClientHttpRes;
	using Web::Client::ClientHttpResException;

	TEST_F( WebTests, IsSsl ){
		auto await = ClientHttpAwait{ Host, "/ping", Port, {.ContentType="text/ping", .Verb=http::verb::post} };
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( move(await) );
		ASSERT_TRUE( res[http::field::server].contains("SSL") );
	}

	//What a client whose newest version is `newest`, 0 for the library's own, agrees with the server:  none where it is refused.
	Ω tlsVersion( int newest )ε->optional<string>{
		net::io_context ioc;
		ssl::context ctx{ ssl::context::tls_client };
		::SSL_CTX_set_security_level( ctx.native_handle(), 0 );//above it, OpenSSL offers nothing before 1.2.
		::SSL_CTX_set_max_proto_version( ctx.native_handle(), newest );
		beast::ssl_stream<tcp::socket> stream{ ioc, ctx };
		net::connect( stream.next_layer(), tcp::resolver{ioc}.resolve(Host, std::to_string(Port)) );
		beast::error_code ec;
		stream.handshake( ssl::stream_base::client, ec );
		return ec ? nullopt : optional<string>{ ::SSL_get_version(stream.native_handle()) };
	}
	TEST_F( WebTests, TlsIsTheNewestBothHaveAndNoneBelow12 ){
		EXPECT_EQ( tlsVersion(0), "TLSv1.3" );
		EXPECT_EQ( tlsVersion(TLS1_2_VERSION), "TLSv1.2" );
		EXPECT_FALSE( tlsVersion(TLS1_1_VERSION) );
		//a peer's own floor may be what refused 1.1.
		EXPECT_EQ( ::SSL_CTX_get_min_proto_version(Mock::Handler().Context().native_handle()), TLS1_2_VERSION );
		auto client = Client::Ssl::MakeContext();
		EXPECT_EQ( ::SSL_CTX_get_min_proto_version(client.native_handle()), TLS1_2_VERSION );
		EXPECT_EQ( ::SSL_CTX_get_max_proto_version(client.native_handle()), 0 );
	}

	//#247: a third party's live host, so offline it fails - run it with --gtest_also_run_disabled_tests.
	TEST_F( WebTests, DISABLED_GoogleCerts ){
		auto await = ClientHttpAwait{ "www.googleapis.com", "/oauth2/v3/certs", 443, {.ContentType="", .Verb=http::verb::get} };
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( move(await) );
		let certs = res.Json();
		ASSERT_TRUE( certs.contains("keys") );
		let keys = certs.at("keys").as_array();
		ASSERT_GT( keys.size(), 0 );
		ASSERT_TRUE( keys[0].is_object() );
	}
	//#247: the mock gzips only when asked, so this covers the client's Accept-Encoding and its inflate.  64k of one byte deflates
	//to about a hundred bytes, so the inflate buffer - sized from the compressed body, 512 at least - has to grow several times.
	TEST_F( WebTests, GZip ){
		constexpr uint size{ 1<<16 };//64 KB.
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, Ƒ("/gzip?size={}", size), Port} );
		ASSERT_EQ( "gzip", res[http::field::content_encoding] );
		EXPECT_EQ( size, res.Body().size() );
		EXPECT_EQ( string::npos, res.Body().find_first_not_of('x') );
		for( let coding : {"GZIP", "x-gzip"} ){//#248: RFC 9110 §8.4.1.3 - any case, and the legacy alias.
			let spelled = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, Ƒ("/gzip?size={}&coding={}", size, coding), Port} );
			ASSERT_EQ( coding, spelled[http::field::content_encoding] );
			EXPECT_EQ( size, spelled.Body().size() ) << coding;
		}
	}
	//#248: the other direction.  SendOptions advertises Accept-Encoding: gzip, so a gzip request body reaches the handler inflated,
	//and BodyLimit holds for what it inflates to - the parser only ever saw the compressed bytes.
	TEST_F( WebTests, GzipRequestBody ){
		let options = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/echoBody", Port, {.Verb=http::verb::options}} );
		ASSERT_EQ( "gzip", options[http::field::accept_encoding] ) << "the advertisement this test holds the server to";
		EXPECT_TRUE( options[http::field::access_control_allow_headers].contains("Content-Encoding") ) << "not CORS-safelisted, so a cross-origin browser sends it only once the preflight allows it";

		let post = []( string body, sv encoding, sv secondLine={} ){
			http::request<http::string_body> req{ http::verb::post, "/echoBody", 11 };
			req.set( http::field::content_type, "application/json" );
			req.set( http::field::content_encoding, encoding );
			if( secondLine.size() )
				req.insert( http::field::content_encoding, secondLine );
			req.body() = move( body );
			return RawConnection{}.Exchange( move(req) );
		};
		let echoedEncoding = []( const http::response<http::string_body>& res ){ return Json::AsString( Json::Parse(res.body()), "contentEncoding" ); };
		let json = serialize( jobject{{"text", string(1000, 'x')}} );
		let res = post( Mock::Gzip(json), "gzip" );
		ASSERT_EQ( http::status::ok, res.result() ) << res.body();
		let echo = Json::Parse( res.body() );
		EXPECT_EQ( json, serialize(echo.at("body")) );
		EXPECT_EQ( "", Json::AsString(echo, "contentEncoding") ) << "the handler gets an identity body, and must not be told otherwise";
		for( let coding : {"GZIP", "x-gzip"} )
			EXPECT_EQ( http::status::ok, post(Mock::Gzip(json), coding).result() ) << coding;

		let limit = Server::BodyLimit();
		let bomb = Mock::Gzip( serialize(jobject{{"text", string(limit, 'x')}}) );
		ASSERT_LT( bomb.size(), limit ) << "under the cap on the wire, or the parser is what refuses it";
		EXPECT_EQ( http::status::payload_too_large, post(bomb, "gzip").result() );

		EXPECT_EQ( http::status::bad_request, post(json, "gzip").result() ) << "not gzip at all";
		let gz = Mock::Gzip( json );
		EXPECT_EQ( http::status::bad_request, post(gz.substr(0, gz.size()/2), "gzip").result() ) << "truncated";
		EXPECT_EQ( http::status::bad_request, post(gz+"JUNK", "gzip").result() ) << "trailing garbage";
		EXPECT_EQ( http::status::bad_request, post(gz+gz, "gzip").result() ) << "a second member";

		let unsupported = post( json, "br" );
		EXPECT_EQ( http::status::unsupported_media_type, unsupported.result() );
		EXPECT_EQ( "gzip", unsupported[http::field::accept_encoding] ) << "RFC 9110 §12.5.3: a 415 for a content coding names the ones accepted";
		EXPECT_EQ( http::status::unsupported_media_type, post(Mock::Gzip(gz), "gzip", "gzip").result() ) << "two lines are one list - a stacked coding";
		EXPECT_EQ( http::status::unsupported_media_type, post(gz, "identity", "gzip").result() ) << "the first line alone is not the coding";

		let identity = post( json, "identity" );
		ASSERT_EQ( http::status::ok, identity.result() ) << identity.body();
		EXPECT_EQ( "", echoedEncoding(identity) ) << "no coding, so none passed on";
		EXPECT_EQ( http::status::bad_request, post("not json", "identity").result() ) << "the mock answers a body it can't parse, instead of ending the test run";
		for( let encoding : {"gzip", "br"} ){
			let empty = post( {}, encoding );
			ASSERT_EQ( http::status::ok, empty.result() ) << encoding << ": an empty body has nothing to decode - " << empty.body();
			EXPECT_EQ( "", echoedEncoding(empty) ) << encoding;
		}
	}

	TEST_F( WebTests, IsPlain ){
		auto await = ClientHttpAwait{ Host, "/ping", Port, {.ContentType="text/ping", .Verb=http::verb::post, .IsSsl=false} };
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( move(await) );
		ASSERT_FALSE( res[http::field::server].contains("SSL") );
	}

	TEST_F( WebTests, EchoAttack ){
		constexpr uint count=200; //windows seems to limit Socket.Listen(backlog) to 200.
		array<uint,count> indexes;
		for( uint i=0; i<count; ++i )
			indexes[i] = i;
		array<atomic<SessionPK>,count> sessionIds{};
		try{
			atomic<uint> connections = 0;
			std::for_each( indexes.begin(), indexes.end(), [&sessionIds,&connections]( uint index )mutable{
				[]( auto index, auto& sessionIds, auto& connections )->ClientHttpAwait::Task {
					if( hasException() )
						co_return;
					auto pSessionIds = &sessionIds;
					const uint idx = index;
					try{
						++connections;
						ClientHttpRes res = co_await ClientHttpAwait{ Host, Ƒ("/echo?{}", idx), Port };
						--connections;
						auto jsonResult = Json::Parse( res.Body() )["params"].at(0);
						let echoIndex = Str::TryTo<SessionPK>( Json::AsString(jsonResult) ).value_or( 0 );
						if( echoIndex!=idx )
							THROW( "index={} echoIndex={}", idx, echoIndex );
						(*pSessionIds)[idx] = *Str::TryTo<SessionPK,16>( res[http::field::authorization] );
					}
					catch( Exception& e ){
						DBG( "connections={}", connections.load() );
						setException( move(e) );
					}
				}( index, sessionIds, connections );
			});
			while( find_if(sessionIds, [](auto& s){return s.load()==0;})!=sessionIds.end() && !hasException() )
				std::this_thread::yield();
			if( auto e = takeException(); e )
				e->Throw();
			for_each( indexes, [&sessionIds]( auto index )mutable{
				[&sessionIds,index]()->ClientHttpAwait::Task{
					auto pSessionIds=&sessionIds;
					uint idx = index;
					let sessionId = (*pSessionIds)[idx].load();
					ClientHttpRes res = co_await ClientHttpAwait{ Host, "/Authorization", Port, {.Authorization=Ƒ("{:x}", sessionId)} };
					if( sessionId!=*Str::TryTo<uint,16>(res[http::field::authorization]) )
						THROW( "sessionId={} authorization={}", sessionId, res[http::field::authorization] );
					(*pSessionIds)[idx] = 0;
				}();
			});
		}
		catch( const Exception& e ){
			FAIL() << e.what();
		}
		while( find_if(sessionIds, [](auto& s){return s.load()!=0;})!=sessionIds.end() )
			std::this_thread::yield();
	}
	TEST_F( WebTests, BadSessionId ){
		try{
			BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/echo?InvalidSessionId", Port, {.Authorization="xxxxxx"}} );
			FAIL() << "expected unauthorized";
		}
		catch( const ClientHttpResException& e ){
			ASSERT_EQ( http::status::unauthorized, e.Status() );
		}
	}
	TEST_F( WebTests, CloseMidRequest ){
		namespace beast = boost::beast;
		net::any_io_executor strand = net::make_strand( *Executor() );
		tcp::resolver resolver{ strand };
		auto stream = mu<beast::tcp_stream>( strand );
		let results = resolver.resolve( Host, std::to_string(Port) );
		stream->connect( results );
		uint delay = 2;
		http::request<http::empty_body> req{ http::verb::get, Ƒ("/delay?seconds={}", delay), 11 };
		req.set( http::field::content_type, ContentType );
		absl::Notification readDone;
		auto onWrite = []( beast::error_code ec, uint /*bytes_transferred*/ )ι{
			ASSERT( !ec );
			DBG( "onWrite" );
		};
		net::post( strand, [&]{
			http::async_write( *stream, req, onWrite );
		});
		auto onRead = [&]( beast::error_code ec, uint /*bytes_transferred*/ )ε{
			CodeException{ ec, _tags }; //expected.
			readDone.Notify();
		};
		beast::flat_buffer buffer;
		http::request_parser<http::string_body> parser;
		http::async_read( *stream, buffer, parser, onRead );
		net::post( strand, [&]{
			beast::error_code ec;
			stream->socket().shutdown( tcp::socket::shutdown_both, ec );//TODO use cancellation token.
			ASSERT( !ec );
			stream->socket().close( ec );
			ASSERT( !ec );
			stream = nullptr;
			DBG( "client stream shutdown" );
		});
		readDone.WaitForNotification();//a Notification, not a predicate-less cv.wait:  a read that completes first is not lost.
		std::this_thread::sleep_for( std::chrono::seconds{delay}+500ms );
		//TODO rest stream write succeeds even though stream is shutdown.
	}
	//#483:  a call with no header, a page's first, is minted its session and told it, as every route tells one (HttpRequest::Response),
	//so the page keeps it and `active` says whose it is - the guest's where one is set, else nobody's.  It used to mint none, the
	//answer carrying none back:  each page load left an orphan.  A Bearer header is a sign-in, /login's, and still mints none.
	TEST_F( WebTests, ServerSettingsMintsForNoHeader ){
		auto ask = []( string authorization={} ){ return BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/serverSettings", Port, {.Authorization=move(authorization)}} ); };
		let nobody = ask();
		let nobodyId = HttpTest::Minted( nobody );
		ASSERT_TRUE( nobodyId ) << "the answer names no session";
		absl::Cleanup removeNobody{ [&]{ Mock::WebSessions()->Remove( *nobodyId ); } };
		EXPECT_FALSE( nobody.Json().at("active").as_bool() ) << "nobody's";
		ASSERT_TRUE( Mock::WebSessions()->Find(*nobodyId) );
		EXPECT_FALSE( Mock::WebSessions()->Find(*nobodyId)->UserPK );

		Mock::WebSessions()->SetGuest( Jde::UserPK{7} );
		absl::Cleanup unset{ []{ Mock::WebSessions()->SetGuest( {} ); } };
		let guest = ask();
		let guestId = HttpTest::Minted( guest );
		ASSERT_TRUE( guestId );
		absl::Cleanup removeGuest{ [&]{ Mock::WebSessions()->Remove( *guestId ); } };
		EXPECT_TRUE( guest.Json().at("active").as_bool() ) << "the guest's";
		ASSERT_TRUE( Mock::WebSessions()->Find(*guestId) );
		EXPECT_EQ( Mock::WebSessions()->Find(*guestId)->UserPK.Value, 7u );
		let named = ask( Ƒ("{:x}", *guestId) );
		EXPECT_TRUE( named.Json().at("active").as_bool() ) << "the session named, as a page's later load names it";
		EXPECT_EQ( HttpTest::Minted(named), guestId ) << "its own, as every answer carries its session";

		let bearer = ask( "Bearer ey.token.sig" );
		EXPECT_FALSE( bearer.Json().at("active").as_bool() ) << serialize( bearer.Json() );
		EXPECT_FALSE( HttpTest::Minted(bearer) ) << "a sign-in is /login's";
	}
	//#484:  behind a front every peer is the front, so a peer named in /http/trustedProxies is read by the last address of its
	//X-Forwarded-For, the one the front appended, or past it where that is a listed front too:  the session is the visitor's, tied
	//to that address and refused from another.  A peer outside the list is the caller itself, whatever the header says, and so is
	//a listed one whose header does not parse.  A list that is none is a Warning, and so, once, is a loopback front with none.
	TEST_F( WebTests, TrustedProxies ){
		Logging::Capture warnings{ ELogLevel::Warning };
		auto warned = [&]( sv text ){ return warnings.Find( [=]( const Logging::Entry& e ){ return e.Text().contains(text); } ).size(); };
		auto trust = []( jvalue proxies ){ Settings::Set( "/http/trustedProxies", move(proxies) ); Server::ReadTrustedProxies( Mock::Handler() ); };
		auto ask = []( sv target, vector<string> forwardedFor, string authorization={} ){
			http::request<http::string_body> req{ http::verb::get, target, 11 };
			for( let& line : forwardedFor )
				req.insert( "X-Forwarded-For", line );
			if( authorization.size() )
				req.set( http::field::authorization, authorization );
			return RawConnection{}.Exchange( move(req) );
		};
		vector<SessionPK> sessions;
		absl::Cleanup remove{ [&]{ for( let id : sessions ) Mock::WebSessions()->Remove( id ); } };
		auto minted = [&]( vector<string> forwardedFor )->string{//the address the server minted a caller's session for
			let id = Str::TryTo<SessionPK,16>( string{ask("/Authorization", move(forwardedFor))[http::field::authorization]} );
			let session = id ? Mock::WebSessions()->Find( *id ) : nullptr;
			if( !session )
				return {};
			sessions.push_back( *id );
			return session->UserEndpoint;
		};
		let peer = minted( {} );
		ASSERT_FALSE( peer.empty() );
		EXPECT_EQ( minted({"203.0.113.7"}), peer ) << "no proxy is trusted, as shipped";
		EXPECT_EQ( minted({"203.0.113.7"}), peer );
		EXPECT_EQ( warned("lists none"), 1u ) << "a loopback front with none listed, once";

		absl::Cleanup unset{ [&]{ trust( jvalue{} ); } };
		trust( "192.0.2.1" );
		EXPECT_EQ( warned("not a list of addresses"), 1u ) << "a key the overlay set to an address, not a list";
		trust( jarray{"192.0.2.1"} );
		EXPECT_EQ( minted({"203.0.113.7"}), peer ) << "the peer is not the front named";
		EXPECT_EQ( warned("lists none"), 1u ) << "a front is listed";

		trust( jarray{7, peer} );
		EXPECT_EQ( warned("which is not an address"), 1u );
		EXPECT_EQ( minted({"203.0.113.7"}), "203.0.113.7" ) << "the entry that is an address kept";

		trust( jarray{"192.0.2.1", peer} );
		EXPECT_EQ( minted({"203.0.113.7"}), "203.0.113.7" );
		EXPECT_EQ( minted({"198.51.100.1, 203.0.113.8"}), "203.0.113.8" ) << "the caller wrote the first, the front appended the last";
		EXPECT_EQ( minted({"198.51.100.1", "198.51.100.2,203.0.113.9"}), "203.0.113.9" ) << "two lines are one list";
		EXPECT_EQ( minted({"2001:db8::7"}), "2001:db8::7" );
		EXPECT_EQ( minted({}), peer ) << "no header";
		EXPECT_EQ( minted({"203.0.113.7, unknown"}), peer ) << "a last address that is none";
		EXPECT_EQ( minted({"203.0.113.7:4711"}), peer ) << "an address alone, no port";
		EXPECT_EQ( minted({"203.0.113.40, 192.0.2.1"}), "203.0.113.40" ) << "a listed front before the front, read past";
		EXPECT_EQ( minted({"203.0.113.41", "192.0.2.1"}), "203.0.113.41" ) << "read past over two lines";
		EXPECT_EQ( minted({"192.0.2.1, "+peer}), "192.0.2.1" ) << "fronts alone:  the first";
		EXPECT_EQ( minted({"unknown, 192.0.2.1"}), "192.0.2.1" ) << "the front after what does not parse";

		let visitor = ask( "/Authorization", {"203.0.113.20"} );
		let authorization = string{ visitor[http::field::authorization] };
		let visitorId = Str::TryTo<SessionPK,16>( authorization );
		ASSERT_TRUE( visitorId ) << visitor;
		sessions.push_back( *visitorId );
		EXPECT_EQ( ask("/timeout", {"203.0.113.20"}, authorization).result(), http::status::ok ) << "its own address";
		EXPECT_EQ( ask("/timeout", {"198.51.100.1, 203.0.113.20"}, authorization).result(), http::status::ok );
		EXPECT_EQ( ask("/timeout", {"203.0.113.21"}, authorization).result(), http::status::unauthorized ) << "another visitor's address";
		EXPECT_EQ( ask("/timeout", {"203.0.113.21, 203.0.113.20"}, authorization).result(), http::status::ok ) << "a claim ahead of the front's is not read";
		EXPECT_EQ( ask("/timeout", {}, authorization).result(), http::status::unauthorized ) << "the front's own address is not the visitor's";

		auto socket = []( string forwardedFor )->string{//the address a socket's session is handed, the upgrade carrying the header
			net::io_context ioc;
			websocket::stream<beast::tcp_stream> ws{ ioc };
			beast::get_lowest_layer( ws ).connect( tcp::resolver{ioc}.resolve(Host, std::to_string(Port)) );
			ws.set_option( websocket::stream_base::decorator( [&]( websocket::request_type& req ){
				if( forwardedFor.size() )
					req.set( "X-Forwarded-For", forwardedFor );
			} ) );
			ws.handshake( Host, "/" );
			auto endpoint = Mock::LastSocketEndpoint();
			ws.async_close( websocket::close_code::normal, []( beast::error_code ){} );
			ioc.run_for( 2s );
			return endpoint;
		};
		EXPECT_EQ( socket("198.51.100.1, 203.0.113.30"), "203.0.113.30" );
		EXPECT_EQ( socket({}), peer );
		trust( jarray{"192.0.2.1"} );
		EXPECT_EQ( socket("203.0.113.30"), peer ) << "the peer is not the front named";
	}
	//web-refactor B3: the server reads one request per connection, so a handled response must not advertise keep-alive - a
	//browser would reuse a connection that is already closing.
	TEST_F( WebTests, HandledResponseClosesTheConnection ){
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/serverSettings", Port} );
		EXPECT_EQ( "close", res[http::field::connection] );
	}
	//#248: the same, pinned on one connection.  It reads on after OPTIONS and /ping, and closes after what a handler answered, so the
	//read after that response finds the end of the stream rather than a hang.
	TEST_F( WebTests, KeepAlive ){
		RawConnection connection;
		let request = []( http::verb verb, sv target ){ return http::request<http::string_body>{ verb, target, 11 }; };
		for( uint i=0; i<2; ++i ){
			let ping = connection.Exchange( request(http::verb::post, "/ping") );
			EXPECT_EQ( http::status::ok, ping.result() ) << "ping #" << i;
			EXPECT_TRUE( ping.keep_alive() ) << "ping #" << i;
		}
		let options = connection.Exchange( request(http::verb::options, "/echo") );
		EXPECT_EQ( http::status::no_content, options.result() );
		EXPECT_TRUE( options.keep_alive() );

		let handled = connection.Exchange( request(http::verb::get, "/echo?keepAlive") );
		EXPECT_EQ( http::status::ok, handled.result() ) << handled.body();
		EXPECT_FALSE( handled.keep_alive() );
		EXPECT_EQ( http::error::end_of_stream, connection.Read().second ) << "the server closes after a handled response";
	}

	//#248: /graphql end to end, against the mock's EchoQL - the query and its variables from either transport, and the shape of
	//what comes back.  The query-string parsing alone is HttpRequestTests.ParamValueMayContainEquals.
	Ω encodeUri( sv text )ι->string{
		constexpr sv hex{ "0123456789ABCDEF" };
		string y;
		for( let c : text ){
			let u = (unsigned char)c;
			if( std::isalnum(u) || c=='-' || c=='_' || c=='.' || c=='~' )
				y += c;
			else
				y.append( {'%', hex[u>>4], hex[u&15]} );
		}
		return y;
	}
	Ω graphQL( string target )ε->jobject{
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, move(target), Port} );
		EXPECT_EQ( "application/graphql-response+json", res[http::field::content_type] );
		return res.Json();
	}
	Ω graphQL( jobject body )ε->jobject{
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/graphql", serialize(body), Port, {.ContentType="application/json"}} );
		EXPECT_EQ( "application/graphql-response+json", res[http::field::content_type] );
		return res.Json();
	}
	Ω expectEcho( const jobject& res )ι->void{
		let echo = res.at( "data" ).at( "echo" ).as_object();
		EXPECT_EQ( 7, echo.at("args").at("id").to_number<int>() ) << serialize( res );
		EXPECT_EQ( "x", echo.at("args").at("name").as_string() ) << serialize( res );
		EXPECT_EQ( (jarray{"a", "b"}), echo.at("columns").as_array() ) << serialize( res );
	}
	constexpr sv EchoQuery{ R"({ echo(id:$id, name:"x"){ a b } })" };
	TEST_F( WebTests, GraphQLGet ){
		expectEcho( graphQL(Ƒ("/graphql?query={}&variables={}", encodeUri(EchoQuery), encodeUri(R"({"id":7})"))) );
	}
	TEST_F( WebTests, GraphQLPost ){
		expectEcho( graphQL(jobject{ {"query", EchoQuery}, {"variables", jobject{{"id", 7}}} }) );

		let mutation = graphQL( jobject{ {"query", "mutation createEcho( name:$name ){ command args }"}, {"variables", jobject{{"name", "y"}}} } );
		let created = mutation.at( "data" ).at( "createEcho" ).as_object();
		EXPECT_EQ( "createEcho", created.at("command").as_string() ) << serialize( mutation );
		EXPECT_EQ( "y", created.at("args").at("name").as_string() ) << serialize( mutation );
	}
	TEST_F( WebTests, GraphQLBadRequests ){
		let status = []( string target ){
			try{
				BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, move(target), Port} );
				return http::status::ok;
			}
			catch( const ClientHttpResException& e ){
				return e.Status();
			}
		};
		EXPECT_EQ( http::status::bad_request, status("/graphql") ) << "no query";
		EXPECT_EQ( http::status::bad_request, status("/graphql?query="+encodeUri("{ noSuchTable{ a } }")) ) << "parse fails on the unknown table";
		EXPECT_EQ( http::status::bad_request, status("/graphql?query="+encodeUri(R"(mutation createEcho( name:"y" ){ command })")) ) << "a GET must not mutate";
	}
	TEST_F( WebTests, BadTarget ){
		try{
			auto await = ClientHttpAwait{ Host, "/BadTarget", Port };
			let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( move(await) );
			FAIL() << "expected not_found, got " << (uint32)res.Status();
		}
		catch( const ClientHttpResException& e ){
			ASSERT_EQ( http::status::not_found, e.Status() );
		}
	}
	//web-refactor A2: the error names the request that was answered - host, port and target.
	TEST_F( WebTests, ErrorResponseNamesTheUrl ){
		try{
			BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/BadTarget", Port} );
			FAIL() << "expected not_found";
		}
		catch( const ClientHttpResException& e ){
			EXPECT_TRUE( string{e.what()}.contains(Ƒ("{}:{}/BadTarget", Host, Port)) ) << e.what();
		}
	}
	TEST_F( WebTests, BadAwaitable ){
		try{
			BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/BadAwaitable", Port} );
			FAIL() << "expected internal_server_error";
		}
		catch( const ClientHttpResException& e ){
			ASSERT_EQ( http::status::internal_server_error, e.Status() );
		}
	}
	//#3: the error funnel has to build its response from the await's request - the local was moved into HandleRequest, and a
	//moved-from one carries no SessionInfo, so an initial request would fail without ever being told its session id.
	TEST_F( WebTests, ErrorResponseKeepsSession ){
		try{
			let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/NoResult", Port} );
			FAIL() << "expected internal_server_error, got " << (uint32)res.Status();
		}
		catch( const ClientHttpResException& e ){
			ASSERT_EQ( http::status::internal_server_error, e.Status() );
			let authorization = e.Res()[http::field::authorization];
			let sessionId = Str::TryTo<SessionPK,16>( authorization );
			ASSERT_TRUE( sessionId && *sessionId ) << Ƒ( "authorization='{}'", authorization );
		}
	}
	TEST_F( WebTests, TestTimeout ){
		let testStartTime = Chrono::ToClock<Clock,steady_clock>( steady_clock::now() );
		let timeoutString = Settings::FindSV("/http/timeout").value_or( "PT30S" );
		let timeout = Chrono::ToDuration( timeoutString );
		ASSERT( timeout<=30s );//too long to wait.

		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/timeout", Port} );//fetch timeout
		let currentTimeoutString = Json::AsString( res.Json(), "value" );//
		let currentTimeout = Chrono::ToTimePoint( currentTimeoutString );
		DBG( "Expected: ({}+{}) '{}'  Actual:  '{}'", ToIsoString(testStartTime), timeoutString, ToIsoString(testStartTime+timeout), ToIsoString(currentTimeout) );
		ASSERT_LE( testStartTime+timeout-1s, currentTimeout );
		let authorization = res[http::field::authorization];

		auto await2 = ClientHttpAwait{ Host, "/timeout", Port, {.Authorization=authorization} };
		let res2 = BlockAwait<ClientHttpAwait,ClientHttpRes>( move(await2) );
		let nextSystemEndTime = Chrono::ToTimePoint( Json::AsString(Json::Parse(res2.Body()), "value") );
		ASSERT_GT( nextSystemEndTime, testStartTime );
		DBG( "newTimeout:  '{}'", ToIsoString(nextSystemEndTime) );

		std::this_thread::sleep_for( timeout+1s );
		DBG( "TestTimeout:  '{}'", ToIsoString(Clock::now()) );
		try{
			BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/timeout", Port, {.Authorization=authorization}} );
			FAIL() << "expected unauthorized";
		}
		catch( const ClientHttpResException& e ){
			ASSERT_EQ( http::status::unauthorized, e.Status() );
		}
	}
	//#7: LogRead & UserPK() ran straight through a null SessionInfo.  every call site happens to resolve the session first,
	//but nothing enforces it - UpsertAwait itself returns a null sp when constructed with throw_=false.
	TEST( HttpRequestTests, NoSessionInfo ){
		Server::HttpRequest req{ Server::TRequestType{}, tcp::endpoint{}, false, 0 };
		ASSERT_EQ( nullptr, req.SessionInfo );
		EXPECT_FALSE( req.UserPK() ); //anonymous, not a deref.
		EXPECT_EQ( 0u, req.SessionId() );
		req.LogRead( "no session" );//used to segfault.
	}

	//with no session resolved the log line falls back to what the client asked for.
	TEST( HttpRequestTests, SessionIdFromHeader ){
		Server::TRequestType raw;
		raw.set( http::field::authorization, "1a2b" );
		Server::HttpRequest req{ move(raw), tcp::endpoint{}, false, 0 };
		EXPECT_EQ( 0x1a2bu, req.SessionId() );
		req.LogRead( "unresolved session" );
	}

	//web-review3 L5: the lookup read "http/maxLogLength" with no leading slash, so Settings never matched it and the 255 default
	//always won - the setting was inert on the client side while the server read the same key correctly.
	TEST( ClientSettingsTests, MaxLogLengthReadsTheSetting ){
		let configured = Settings::FindNumber<uint16>( "/http/maxLogLength" );
		ASSERT_TRUE( configured ) << "Web.Tests.jsonnet sets /http/maxLogLength; without it this proves nothing";
		EXPECT_EQ( *configured, Web::MaxLogLength() ) << "one function reads the key for both sides";
	}

	//web-review3 L2: ParseUri split each param on *every* '=' and only took the value when it got exactly two pieces, so any value
	//containing one - base64 padding, a nested query, a jwt - was silently replaced by the empty string.  RFC 3986 gives '=' no
	//meaning inside a value: the first one separates, the rest are data.
	TEST( HttpRequestTests, ParamValueMayContainEquals ){
		Server::TRequestType raw;
		//Literal '=' in the values, not %3D: ParseUri splits before decoding, so a percent-encoded one never reached the bug.
		//Unencoded is legal (RFC 3986 sub-delims) and is how base64 padding usually arrives.
		raw.target( "/graphql?a=1&b64=YWJjZA==&nested=x=y&enc=p%3Dq&empty=&bare&last=end" );
		Server::HttpRequest req{ move(raw), tcp::endpoint{}, false, 0 };
		let& params = req.Params();
		EXPECT_EQ( "1", params.at("a") );
		EXPECT_EQ( "YWJjZA==", params.at("b64") ) << "base64 padding is the common case that vanished";
		EXPECT_EQ( "x=y", params.at("nested") ) << "only the first '=' separates; the rest are data";
		EXPECT_EQ( "p=q", params.at("enc") ) << "and a percent-encoded one still decodes";
		EXPECT_EQ( "", params.at("empty") ) << "an explicit empty value stays empty";
		EXPECT_EQ( "", params.at("bare") ) << "a valueless param is still the empty string";
		EXPECT_EQ( "end", params.at("last") ) << "parsing continues past the awkward ones";
	}

	//C1: the client verifies peers now.  The mock's self-signed cert is a trust anchor (Web::Server::Start self-registers it) and names
	//DNS:localhost,IP:127.0.0.1 - trusting it must not make it acceptable for any other host we happen to dial.
	TEST_F( WebTests, TlsVerifiesHostName ){
		auto ping = []( string host ){ return ClientHttpAwait{ move(host), "/ping", Port, {.ContentType="text/ping", .Verb=http::verb::post} }; };
		//in the SAN, same server, same anchor - the control that says the rejection below is about the name and nothing else.
		EXPECT_NO_THROW( (BlockAwait<ClientHttpAwait,ClientHttpRes>( ping("127.0.0.1") )) );
		//another loopback address the certificate does not name.  before this the handshake accepted whatever was offered.
		EXPECT_ANY_THROW( (BlockAwait<ClientHttpAwait,ClientHttpRes>( ping("127.0.0.2") )) );
	}

	//C4: redirects were followed recursively with no hop limit, and the full args - Authorization included - were re-sent to
	//whatever host the Location header named.
	TEST_F( WebTests, RedirectLimit ){
		//the mock answers /redirectLoop with a 302 back to itself; without a budget this never returns.
		EXPECT_ANY_THROW( (BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/redirectLoop", Port} )) );

		//AllowRedirects=false hands the 3xx back instead of following it - there used to be no way to ask for that.
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/redirectLoop", Port, {.AllowRedirects=false}} );
		EXPECT_EQ( http::status::found, res.Status() );
	}

	//web-review3 L3: OnRead is a coroutine whose Task nobody holds, so anything that escapes it lands in unhandled_exception on a
	//discarded task and the caller is never resumed - the request hangs instead of failing.  Two ways in: the ClientHttpRes ctor
	//inflates a gzip body outside the try, and RedirectVariables' std::stoul throws std::out_of_range - a logic_error, which the
	//catch( runtime_error& ) missed (the same gap #3 closed on the server side).
	TEST_F( WebTests, MalformedRedirectFailsRatherThanHangs ){
		EXPECT_ANY_THROW( (BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/redirectBadPort", Port} )) );
	}

	//web-review3 L4: IsSsl was fixed when the session was constructed and a redirect copied the original args, so an http->https
	//Location (or the reverse) was followed on the original transport - sessions are keyed on (host, port, IsSsl), so the hop
	//reached the right host and port over the wrong scheme.  The mock answers both schemes on one port, so the Location here
	//changes nothing but the scheme.  The Server response header is what names the transport that actually served it.
	TEST_F( WebTests, RedirectFollowsLocationScheme ){
		let direct = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/authHeader", Port} );
		ASSERT_TRUE( direct[http::field::server].contains("SSL") ) << "the control: reached directly, this request is served over SSL";

		let redirected = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/redirectPlain", Port} );
		EXPECT_FALSE( redirected[http::field::server].contains("SSL") ) << "an http:// Location must be followed over http, not the original scheme";
	}

	TEST_F( WebTests, RedirectDropsAuthorizationCrossHost ){
		//a real session id, not a made-up string: an unknown one is rejected as 401 before the handler runs, and the session id is
		//precisely the credential at stake here.
		let seed = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/echo?seed", Port} );
		let authorization = seed[http::field::authorization];
		ASSERT_FALSE( authorization.empty() );

		//same server, reached by a name its certificate also covers, so only the host string differs - which is exactly the
		//condition under which a credential must not travel.
		let crossHost = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/redirectHost", Port, {.Authorization=authorization}} );
		EXPECT_EQ( "", Json::AsString(crossHost.Json(), "authorization") ) << "Authorization followed a redirect to another host";

		//control: reaching the same target directly still carries it, so the assertion above is about the redirect, not the echo.
		let direct = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{"localhost", "/authHeader", Port, {.Authorization=authorization}} );
		EXPECT_EQ( authorization, Json::AsString(direct.Json(), "authorization") );
	}

	//A caller's User-Agent goes out in place of the client's own, and on the hop a redirect makes too, without its control
	//characters and cut at 1024 bytes, short of a character the cut would split.
	TEST_F( WebTests, UserAgentIsTheCallers ){
		let own = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/userAgent", Port} );
		EXPECT_EQ( Client::UserAgent(true), Json::AsString(own.Json(), "userAgent") );

		const string callers{ "Jde.Web.Tests admin@example.com" };
		let set = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/userAgent", Port, {.UserAgent=callers}} );
		EXPECT_EQ( callers, Json::AsString(set.Json(), "userAgent") );

		let redirected = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/redirectUserAgent", Port, {.UserAgent=callers}} );
		EXPECT_EQ( callers, Json::AsString(redirected.Json(), "userAgent") );

		let injected = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/userAgent", Port, {.UserAgent=callers+"\r\nX-Injected: 1"}} );
		EXPECT_EQ( callers+"X-Injected: 1", Json::AsString(injected.Json(), "userAgent") );

		let longest = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/userAgent", Port, {.UserAgent=string(70'000, 'a')}} );
		EXPECT_EQ( string(1024, 'a'), Json::AsString(longest.Json(), "userAgent") );

		const string twoBytes{ "\xC3\xA9" };//é
		let split = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/userAgent", Port, {.UserAgent=string(1023, 'a')+twoBytes+"b"}} );
		EXPECT_EQ( string(1023, 'a'), Json::AsString(split.Json(), "userAgent") ) << "the character the cut splits goes whole";
		let whole = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/userAgent", Port, {.UserAgent=string(1022, 'a')+twoBytes+"b"}} );
		EXPECT_EQ( string(1022, 'a')+twoBytes, Json::AsString(whole.Json(), "userAgent") ) << "one the cut ends on stays";
	}

	TEST_F( WebTests, BodyLimit ){
		let limit = Settings::FindNumber<uint>( "/http/bodyLimit" ).value_or( 0 );
		ASSERT_TRUE( limit && limit<10000 ) << "the configured limit has to sit below the old hard-coded 10000 or the over-limit case proves nothing";
		//extra parens: the comma in BlockAwait<A,B> would otherwise split the macro's argument list.
		let post = []( uint size ){ return ClientHttpAwait{ Host, "/ping", string(size, 'x'), Port, {.ContentType="text/plain", .Verb=http::verb::post} }; };

		EXPECT_NO_THROW( (BlockAwait<ClientHttpAwait,ClientHttpRes>( post(limit/2) )) );
		//past the cap beast fails the read and drops the connection instead of answering, so the client sees a throw, not a 413.
		EXPECT_ANY_THROW( (BlockAwait<ClientHttpAwait,ClientHttpRes>( post(limit+1024) )) );
	}

	//web-review3 O3: #14's remnant.  SendOptions answered a hardcoded `Access-Control-Allow-Headers: *` while every config in the
	//tree declared /http/accessControl/allowHeaders and allowMethods - written, and read by nobody.  `*` is not honoured as a
	//wildcard by browsers once a request carries credentials, which an authorized request here does, so it was both lax and
	//ineffective.
	TEST_F( WebTests, CorsPreflightUsesConfiguredHeaders ){
		let headers = Settings::FindString( "/http/accessControl/allowHeaders" ).value_or( "Content-Type, Authorization, Content-Encoding" );//the configs leave allowHeaders hidden, to the default.
		let methods = Settings::FindString( "/http/accessControl/allowMethods" );
		ASSERT_TRUE( methods ) << "Web.Tests.jsonnet declares it; without it this proves nothing";
		let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/echo?cors", Port, {.Verb=http::verb::options}} );
		EXPECT_EQ( headers, res[http::field::access_control_allow_headers] ) << "the preflight must answer what the deployment configured, or the default";
		EXPECT_NE( "*", res[http::field::access_control_allow_headers] ) << "and never the wide-open value #14 set out to close";
		EXPECT_EQ( *methods, res[http::field::access_control_allow_methods] );
	}

	//#14: Access-Control-Allow-Origin was a flat "*".  it carries one value, so "same host, any port" can only be done by
	//reflecting the request's Origin - the deployment is AppServer 1967, OpcGateway 1968 and the spa each on their own port.
	TEST_F( WebTests, CorsSameHostAnyPort ){
		let sameHost = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/echo?cors", Port, {.Origin=Ƒ("https://{}:9999", Host)}} );
		EXPECT_EQ( Ƒ("https://{}:9999", Host), sameHost[http::field::access_control_allow_origin] );
		EXPECT_EQ( "Origin", sameHost[http::field::vary] ) << "reflected without Vary, so a cache can hand this to another origin";

		//a different host's page is refused, not just left without the header:  the browser blocks only the answer, and a
		//text/plain post asks no preflight, so the request itself had run.
		let sessions = Mock::WebSessions()->Get().size();
		try{
			BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/echo?cors", "{}", Port, {.Origin="https://evil.example.com", .ContentType="text/plain"}} );
			FAIL() << "expected forbidden";
		}
		catch( const ClientHttpResException& e ){
			EXPECT_EQ( http::status::forbidden, e.Status() );
			EXPECT_EQ( "", e.Res()[http::field::access_control_allow_origin] );
			EXPECT_EQ( "Origin", e.Res()[http::field::vary] ) << "the refusal is origin-specific too, so it still varies";
		}
		EXPECT_EQ( sessions, Mock::WebSessions()->Get().size() ) << "refused before a session is minted or a route runs";

		//no Origin at all is not a cross-origin request; nothing to reflect, and it must not fall back to "*".
		let none = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/echo?cors", Port} );
		EXPECT_EQ( "", none[http::field::access_control_allow_origin] );
	}

	//#11: a jwt with no `exp` was accepted forever - App::Client::getJwt mints exactly that for certificate login and posts it as a
	//bearer credential.  it is now bounded by `iat` instead, but only when there is no exp: a google id token, or the jwt
	//ServerSocketSession::Login replays, carries an hours-old iat next to a still-valid exp, so the window must not reach those.
	//the parser does not verify the signature, so these hand-built tokens need no key.
	Ω encodeJwt( jobject body )ι->string{
		let head = jobject{ {"alg","RS256"}, {"typ","JWT"} };
		return Str::Encode64( serialize(head), true )+"."+Str::Encode64( serialize(body), true )+"."+Str::Encode64( "notVerifiedHere"s, true );
	}
	Ω parseJwt( jobject body )ε->Jwt{ return Jwt{ encodeJwt(move(body)) }; }

	TEST( JwtExpirationTests, UnboundedTokenRejected ){
		let now = time( nullptr );
		constexpr time_t stale{ Jwt::MaxAgeWithoutExpiration+60 };

		EXPECT_NO_THROW( parseJwt({{"iat", now}}) );              //fresh & exp-less: certificate login, still works.
		EXPECT_THROW( parseJwt({{"iat", now-stale}}), Exception );//the hole - this was replayable forever.
		EXPECT_THROW( parseJwt({{"iat", now+stale}}), Exception );//future-dated iat would otherwise age into validity.

		//an exp is authoritative on its own; the iat window must not touch these or google login and socket re-auth break.
		EXPECT_NO_THROW( parseJwt({{"iat", now-stale}, {"exp", now+3600}}) );
		EXPECT_THROW( parseJwt({{"iat", now}, {"exp", now-1}}), Exception );
	}

	//A token's description is the enrolling client's own account of itself, written to users.description as-is.  It used to fall
	//back to the key's md5 fingerprint, restating the modulus/exponent stored on the same row; a token without one is empty now.
	TEST( JwtDescriptionTests, TakenVerbatimOrEmpty ){
		let now = time( nullptr );
		EXPECT_EQ( "Jde.OpcGateway 'Debug' on host", parseJwt({{"iat", now}, {"description", "Jde.OpcGateway 'Debug' on host"}}).Description );
		EXPECT_EQ( "", parseJwt({{"iat", now}}).Description ) << "nothing claimed - nothing invented";
		let keyed = parseJwt( {{"iat", now}, {"n", Str::Encode64("modulus"s, true)}, {"e", Str::Encode64("\x01\x00\x01"s, true)}} );//a key without a description used to get the fingerprint
		EXPECT_EQ( "", keyed.Description );
		EXPECT_FALSE( keyed.UserName.empty() ) << "the fingerprint still names an anonymous key";
	}

	//security-review #1:  SetModulus/SetExponent were noexcept around a throwing Decode64, so a malformed n or e claim - read
	//before exp, iat or any signature - terminated the process instead of failing the parse.
	TEST( JwtKeyClaimTests, MalformedKeyClaimThrows ){
		let now = time( nullptr );
		EXPECT_THROW( parseJwt({{"iat", now}, {"n", "!!!"}, {"e", Str::Encode64("\x01\x00\x01"s, true)}}), Exception );
		EXPECT_THROW( parseJwt({{"iat", now}, {"n", Str::Encode64("modulus"s, true)}, {"e", "!!!"}}), Exception );
	}

	//web-review3 O4: the parse gate above bounds when a token may be *presented*; Expires() is what bounds the session a consumer
	//mints from it, and for an exp-less token it answered TimePoint::max().  UAAccess::ActivateSession feeds it straight into
	//SessionContext::Expiration, so a certificate-login token good for ten minutes bought an OPC session good forever.
	TEST( JwtExpirationTests, ExpLessTokenReportsTheIatBound ){
		let now = time( nullptr );
		let expLess = parseJwt( {{"iat", now}} );
		EXPECT_NE( TimePoint::max(), expLess.Expires() ) << "an exp-less token must not report an unbounded lifetime";
		EXPECT_EQ( Clock::from_time_t(now+Jwt::MaxAgeWithoutExpiration), expLess.Expires() ) << "it is bounded by the same iat window Jwt::Jwt enforces";

		let expiring = parseJwt( {{"iat", now}, {"exp", now+3600}} );
		EXPECT_EQ( Clock::from_time_t(now+3600), expiring.Expires() ) << "an explicit exp is still authoritative";
	}

	//Answer's policy, by what a client is told:  status, body and Jde-Error.
	Ω answer( runtime_error&& e, optional<EHttpStatus> as={} )ι->http::response<http::string_body>{
		Mock::RequestHandler handler{ {} };
		return Server::Answer( move(e), Server::HttpRequest{Server::TRequestType{}, tcp::endpoint{}, false, 0}, "Query failed.", handler, as ).Response();
	}
	//#15: a proc-raised message reaches the client, and - #5 - the statement does not.
	TEST( AnswerTests, AClientDetailIsTold ){
		DB::Sql sql; sql.Text = "exec access_user_insert_key ?,?";
		let res = answer( DB::DBException{DB::EDbError::App, move(sql), "Slug 'x' already exists.", {0}, SRCE_CUR} );
		EXPECT_EQ( http::status::bad_request, res.result() );
		EXPECT_EQ( "Query failed.  (app) Slug 'x' already exists.", res.body() );
	}
	//web-review4 #5:  a duplicate was sliced, so it answered 500, and its what(), the statement, was the body.
	TEST( AnswerTests, ADatabaseErrorKeepsItsStatusAndNotItsWords ){
		for( let [error,status] : vector<std::pair<DB::EDbError,http::status>>{
			{DB::EDbError::Duplicate, http::status::conflict}, {DB::EDbError::ForeignKey, http::status::conflict}, {DB::EDbError::NotNull, http::status::bad_request},
			{DB::EDbError::Permission, http::status::forbidden}, {DB::EDbError::Connection, http::status::service_unavailable}, {DB::EDbError::Timeout, http::status::gateway_timeout},
			{DB::EDbError::Syntax, http::status::internal_server_error}
		} ){
			let res = answer( DB::DBException{error, DB::Sql{}, "UNIQUE constraint failed: access_identities.slug", {ELogLevel::NoLog, {}, 2067}, SRCE_CUR} );
			EXPECT_EQ( status, res.result() ) << DB::ToString( error );
			EXPECT_EQ( "Query failed.", res.body() ) << DB::ToString( error );
		}
	}
	TEST( AnswerTests, WordsThrownWithAStatusAreTheClients ){
		let said = answer( Exception{SRCE_CUR, {ELogLevel::NoLog, ELogTags::Test, 0, EHttpStatus::Conflict}, "'{}' is taken.", "x"} );
		EXPECT_EQ( http::status::conflict, said.result() );
		EXPECT_EQ( "'x' is taken.", said.body() );

		let unsaid = answer( Exception{SRCE_CUR, ELogLevel::NoLog, "/etc/key.pem not readable"} );
		EXPECT_EQ( http::status::internal_server_error, unsaid.result() );
		EXPECT_EQ( "Query failed.", unsaid.body() );
		let foreign = answer( runtime_error{"not ours"} );
		EXPECT_EQ( http::status::internal_server_error, foreign.result() );
		EXPECT_EQ( "Query failed.", foreign.body() );
		let imposed = answer( Exception{SRCE_CUR, ELogLevel::NoLog, "Token of 'x' expired."}, EHttpStatus::Unauthorized );
		EXPECT_EQ( http::status::unauthorized, imposed.result() );
		EXPECT_EQ( "Query failed.", imposed.body() ) << "a status the caller gives doesn't make the words the client's";
	}
	//Its writes may stand, which the body says and Jde-Error marks, whichever status the commit failed with.
	TEST( AnswerTests, AFailedCommitIsMarked ){
		for( let error : {DB::EDbError::Connection, DB::EDbError::None} ){
			let res = answer( QL::CommitException{DB::DBException{error, DB::Sql{}, "Lost connection", {ELogLevel::NoLog}, SRCE_CUR}, SRCE_CUR} );
			EXPECT_EQ( "commit", res[Server::ErrorHeader] );
			EXPECT_TRUE( res.body().contains("isn't known whether they are written") ) << res.body();
			EXPECT_FALSE( res.body().contains("Lost connection") ) << res.body();
		}
		EXPECT_EQ( "answered", answer(Exception{SRCE_CUR, ELogLevel::NoLog, "no commit"})[Server::ErrorHeader] );
	}
	TEST( AnswerTests, AnAnswerIsItself ){
		let res = answer( Server::RestException{EHttpStatus::NotFound, SRCE_CUR, Server::HttpRequest{Server::TRequestType{}, tcp::endpoint{}, false, 0}, "Unknown target '{}'", "/x"}, EHttpStatus::BadRequest );
		EXPECT_EQ( http::status::not_found, res.result() );
		EXPECT_EQ( "Unknown target '/x'", res.body() );
	}
	//web-review4 #13:  a page drops its session on a 401, so one that could not be checked isn't one.
	TEST( AnswerTests, OnlyARefusedCredentialIsUnauthorized ){
		let status = []( EHttpStatus own ){ return Server::CredentialStatus( Exception{SRCE_CUR, {ELogLevel::NoLog, ELogTags::Test, 0, own}, "x"} ); };
		for( let own : {EHttpStatus::None, EHttpStatus::BadRequest, EHttpStatus::NotFound, EHttpStatus::Conflict, EHttpStatus::InternalServerError} )
			EXPECT_EQ( EHttpStatus::Unauthorized, status(own) ) << (uint)own;
		for( let own : {EHttpStatus::BadGateway, EHttpStatus::ServiceUnavailable, EHttpStatus::GatewayTimeout} )
			EXPECT_EQ( own, status(own) );
		EXPECT_EQ( EHttpStatus::Unauthorized, Server::CredentialStatus(runtime_error{"x"}) );
	}

	//the mark that tells an answer of this server's from a proxy's page, and that a page of another origin may read.
	TEST( RestExceptionTests, ErrorsAreMarked ){
		let response = []( EHttpStatus status, flat_map<string,string> headers={} ){
			Server::HttpRequest req{ Server::TRequestType{}, tcp::endpoint{}, false, 0 };
			req.ResponseHeaders = move( headers );
			return Server::RestException{ status, SRCE_CUR, move(req), "boom" }.Response();
		};
		for( let status : {EHttpStatus::BadRequest, EHttpStatus::Conflict, EHttpStatus::InternalServerError, EHttpStatus::ServiceUnavailable} ){
			let res = response( status );
			EXPECT_EQ( res[Server::ErrorHeader], "answered" ) << (uint)status;
			EXPECT_TRUE( res[http::field::access_control_expose_headers].contains(Server::ErrorHeader) ) << (uint)status;
		}
		let commit = response( EHttpStatus::ServiceUnavailable, {{string{Server::ErrorHeader}, "commit"}} );
		EXPECT_EQ( commit[Server::ErrorHeader], "commit" ) << "the request's own, kept";
		EXPECT_EQ( commit.count(Server::ErrorHeader), 1u );
		EXPECT_EQ( response(EHttpStatus::Found).count(Server::ErrorHeader), 0u ) << "a redirect is no error";
	}

#ifndef _WIN32
	//Last:  it stops the executor, which Windows doesn't export.  A request made after that waited for good.
	TEST( ExecutorDownTests, ARequestIsRefused ){
		Execution::Stop( false );
		ClientHttpAwait await{ Host, "/ping", Port };
		ASSERT_TRUE( await.await_ready() );
		EXPECT_THROW( BlockAwait(move(await)), Exception );
	}
#endif
}