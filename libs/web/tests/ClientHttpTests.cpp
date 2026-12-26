#include <absl/synchronization/notification.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/web/client/http/ClientHttpAwait.h>
#include <jde/web/client/http/ClientHttpException.h>
#include "mocks/ServerMock.h"

#define let const auto

//web-review4's architecture H:  what the client sends, follows and refuses, against a server that answers to the byte.
namespace Jde::Web{
	using Client::ClientHttpAwait; using Client::ClientHttpRes; using Client::HttpAwaitArgs; using Client::Origin; using Client::Url;
	using Mock::Host;
	using http::verb;

	//Answers what `Answer` makes of each request, and drops the connection:  under TLS without a close_notify, as a worker that times out does.
	struct ScriptedServer final{
		using Request = http::request<http::string_body>;
		using Answer = function<string( const Request& )>;
		ScriptedServer( Answer answer, bool ssl=false, uint dropped=0/*handshakes*/ )ε:
			_answer{ move(answer) }, _ssl{ ssl }, _dropped{ dropped }, _acceptor{ _ioc, tcp::endpoint{net::ip::address_v4::loopback(), 0} }, Port{ _acceptor.local_endpoint().port() },
			_thread{ [this]{ while( Serve() ); } }
		{}
		~ScriptedServer(){
			_stopped = true;
			beast::error_code ec;
			tcp::socket{ _ioc }.connect( {net::ip::address_v4::loopback(), Port}, ec );
		}
		α Requests()Ι->vector<Request>{ lg _{ _mutex }; return _requests; }
		atomic<uint> Connections{};
	private:
		α Serve()ι->bool{
			beast::error_code ec;
			tcp::socket socket{ _ioc };
			_acceptor.accept( socket, ec );
			if( _stopped || ec )
				return false;
			if( ++Connections<=_dropped ){
				array<char,16384> hello;//with TLS 1.3 its key shares pass 1 KB, and any left unread would make the close a reset.
				socket.read_some( net::buffer(hello), ec );
				return true;
			}
			if( !_ssl )
				Exchange( socket );
			else{
				ssl::stream<tcp::socket&> stream{ socket, Mock::Handler().Context() };
				stream.handshake( ssl::stream_base::server, ec );
				if( !ec )
					Exchange( stream );
			}
			return true;
		}
		α Exchange( auto& stream )ι->void{
			beast::flat_buffer buffer; Request req; beast::error_code ec;
			http::read( stream, buffer, req, ec );
			if( ec )
				return;
			{
				lg _{ _mutex };
				_requests.push_back( req );
			}
			net::write( stream, net::buffer(_answer(req)), ec );
		}
		const Answer _answer;
		const bool _ssl;
		const uint _dropped;
		net::io_context _ioc;
		tcp::acceptor _acceptor;
		atomic<bool> _stopped{};
		mutable mutex _mutex;
		vector<Request> _requests;
	public:
		const PortType Port;
	private:
		std::jthread _thread;//last:  joined before what it runs on goes.
	};
	constexpr sv _ok{ "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok" };
	Ω redirectTo( string location, uint status=302 )ι->string{ return Ƒ( "HTTP/1.1 {} Moved\r\nLocation: {}\r\nContent-Length: 0\r\n\r\n", status, location ); }

	struct ClientHttpTests : ::testing::Test{
		Ω SetUpTestCase()->void{ Mock::Start( Settings::AsObject("/http") ); }//its certificate is ScriptedServer's too, and trusted.
		Ω TearDownTestCase()->void{ Mock::Stop(); }
		Ω Send( PortType port, string target, string body, HttpAwaitArgs args )ε->ClientHttpRes{ return BlockAwait( ClientHttpAwait{Host, move(target), move(body), port, move(args)} ); }
	};

	//#12:  a server that closes without a close_notify once it has the request may have done what it asked.
	TEST_F( ClientHttpTests, APostIsNotSentAgain ){
		ScriptedServer server{ []( let& ){ return "HTTP/1.1 200 OK\r\n\r\nto the close"; }, true };
		EXPECT_ANY_THROW( Send(server.Port, "/", "x", {.Verb=verb::post}) );
		EXPECT_EQ( server.Requests().size(), 1u );
		EXPECT_ANY_THROW( Send(server.Port, "/", {}, {.Verb=verb::get}) );
		EXPECT_EQ( server.Requests().size(), 3u ) << "a GET asks for the same twice";
	}
	TEST_F( ClientHttpTests, APostTheHandshakeDroppedIsSentAgain ){
		ScriptedServer server{ []( let& ){ return string{_ok}; }, true, 1 };
		EXPECT_EQ( Send(server.Port, "/", "x", {.Verb=verb::post}).Body(), "ok" );
		EXPECT_EQ( server.Connections, 2u );
		EXPECT_EQ( server.Requests().size(), 1u );
	}

	//#16 and #24:  its answer has the headers of the GET's, and none of the body they describe.
	TEST_F( ClientHttpTests, AHeadEndsWithItsHeaders ){
		ScriptedServer server{ []( let& ){ return "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Encoding: gzip\r\n\r\n"; } };
		let res = Send( server.Port, "/", {}, {.Verb=verb::head, .IsSsl=false} );
		EXPECT_EQ( res.Status(), http::status::ok );
		EXPECT_EQ( res[http::field::content_length], "5" );
		EXPECT_EQ( res.Body(), "" );
	}

	//#21:  the body went to each hop, whatever the status.
	TEST_F( ClientHttpTests, ARedirectsStatusSaysWhatIsSentOn ){
		auto next = []( uint status, verb method ){
			ScriptedServer server{ [status]( let& req ){ return req.target()=="/next" ? string{_ok} : redirectTo("/next", status); } };
			Send( server.Port, "/", method==verb::head ? "" : "x", {.ContentType="text/plain", .Verb=method, .IsSsl=false} );
			return server.Requests().at( 1 );
		};
		for( let status : {301, 302, 303} ){
			let req = next( status, verb::post );
			EXPECT_EQ( req.method(), verb::get ) << status;
			EXPECT_EQ( req.body(), "" ) << status;
			EXPECT_EQ( req.count(http::field::content_type)+req.count(http::field::content_length), 0u ) << status;
			EXPECT_EQ( next(status, verb::head).method(), verb::head ) << status;
		}
		for( let status : {307, 308} ){
			let req = next( status, verb::post );
			EXPECT_EQ( req.method(), verb::post ) << status;
			EXPECT_EQ( req.body(), "x" ) << status;
			EXPECT_EQ( req[http::field::content_type], "text/plain" ) << status;
		}
	}
	//#21:  another port is another server, which the caller gave no credential.
	TEST_F( ClientHttpTests, AuthorizationStaysWithItsOrigin ){
		ScriptedServer other{ []( let& ){ return string{_ok}; } };
		ScriptedServer server{ [&other]( let& req ){ return redirectTo( req.target()=="/" ? "/own" : Ƒ("http://{}:{}/", Host, other.Port) ); } };
		Send( server.Port, "/", {}, {.Authorization="7a13", .Verb=verb::get, .IsSsl=false} );
		ASSERT_EQ( server.Requests().size(), 2u );
		EXPECT_EQ( server.Requests()[1][http::field::authorization], "7a13" );
		ASSERT_EQ( other.Requests().size(), 1u );
		EXPECT_EQ( other.Requests()[0].count(http::field::authorization), 0u );
		EXPECT_EQ( other.Requests()[0][http::field::host], Ƒ("{}:{}", Host, other.Port) );
	}
	//#21:  a path that had a url in its query was followed to the url's server.
	TEST_F( ClientHttpTests, AUrlInALocationsQueryIsNotFollowed ){
		ScriptedServer other{ []( let& ){ return string{_ok}; } };
		let target = Ƒ( "/login?next=http://{}:{}/home", Host, other.Port );
		ScriptedServer server{ [&target]( let& req ){ return req.target()=="/" ? redirectTo( target ) : string{_ok}; } };
		EXPECT_EQ( Send(server.Port, "/", {}, {.Verb=verb::get, .IsSsl=false}).Body(), "ok" );
		ASSERT_EQ( server.Requests().size(), 2u );
		EXPECT_EQ( server.Requests()[1].target(), target );
		EXPECT_EQ( other.Connections, 0u );
	}
	TEST_F( ClientHttpTests, ARedirectCanBeRefused ){
		ScriptedServer server{ []( let& ){ return redirectTo( "/next" ); } };
		string asked;
		EXPECT_ANY_THROW( Send(server.Port, "/", {}, {.Verb=verb::get, .IsSsl=false, .OnRedirect=[&asked]( let& res, let& to ){
			asked = Ƒ( "{} {}", (uint)res.Status(), to.ToString() );
			THROW( "no" );
		}}) );
		EXPECT_EQ( asked, Ƒ("302 http://{}:{}/next", Host, server.Port) );
		EXPECT_EQ( server.Requests().size(), 1u );
	}
	//#31:  only a 302 was, and the rest were thrown as errors.
	TEST_F( ClientHttpTests, ARedirectNotFollowedIsTheAnswer ){
		for( let status : {301, 302, 303, 307, 308} ){
			ScriptedServer server{ [status]( let& ){ return redirectTo( "/next", status ); } };
			try{
				let res = Send( server.Port, "/", {}, {.Verb=verb::get, .IsSsl=false, .AllowRedirects=false} );
				EXPECT_EQ( (int)res.Status(), status );
				EXPECT_EQ( res[http::field::location], "/next" );
			}
			catch( const Exception& e ){
				ADD_FAILURE() << status << ":  " << e.what();
			}
			EXPECT_EQ( server.Requests().size(), 1u ) << status;
		}
	}

	//#26, and what beast capped alone:  each is BodyTooLarge, so a caller doesn't ask again for what will be as large.
	TEST_F( ClientHttpTests, ABodyIsCapped ){
		let zeros = Mock::Gzip( string(1<<20, '0') );
		ScriptedServer server{ [&zeros]( let& ){ return Ƒ( "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: {}\r\n\r\n", zeros.size() )+zeros; } };
		let tooLarge = [&]( uint sent, uint inflated ){
			try{
				Send( server.Port, "/", {}, {.Verb=verb::get, .IsSsl=false, .MaxBody=sent, .MaxInflated=inflated} );
				return false;
			}
			catch( const Client::ClientHttpException& e ){
				return e.BodyTooLarge();
			}
		};
		EXPECT_FALSE( tooLarge(zeros.size(), 1<<20) );
		EXPECT_TRUE( tooLarge(zeros.size()-1, 1<<20) );
		EXPECT_TRUE( tooLarge(zeros.size(), (1<<20)-1) );
	}
	TEST_F( ClientHttpTests, ACallersTimeoutIsKept ){
		absl::Notification asked;//by the time it is, the caller has given up.
		ScriptedServer server{ [&asked]( let& ){ asked.WaitForNotificationWithTimeout( absl::Seconds(20) ); return string{_ok}; } };
		let start = steady_clock::now();
		EXPECT_ANY_THROW( Send(server.Port, "/", {}, {.Verb=verb::get, .IsSsl=false, .Timeout=100ms}) );
		EXPECT_LT( steady_clock::now()-start, 10s ) << "/web/client/timeout is 30 s";
		asked.Notify();
	}

	//#11 and #22:  each ended the process, or went out as another request's line or header.
	TEST_F( ClientHttpTests, WhatCannotBeSentIsRefused ){
		ScriptedServer server{ []( let& ){ return string{_ok}; } };
		let send = [&]( string target, string body, HttpAwaitArgs args ){
			args.IsSsl = false;
			Send( server.Port, move(target), move(body), move(args) );
		};
		EXPECT_THROW( send("/", "x", {.Verb=verb::trace}), runtime_error );
		EXPECT_THROW( send("/", {}, {.Authorization=string(70'000, 'a')}), runtime_error );
		EXPECT_THROW( send("/", {}, {.Authorization="a\r\nX-Injected: 1"}), Exception );
		EXPECT_THROW( send("/", {}, {.ContentType="a\nb"}), Exception );
		EXPECT_THROW( send("/ HTTP/1.1\r\nX-Injected: 1\r\n\r\n", {}, {}), Exception );
		EXPECT_THROW( send("/a b", {}, {}), Exception );
		EXPECT_THROW( (ClientHttpAwait{"a b", "/"}), Exception );
		EXPECT_EQ( server.Connections, 0u );
		EXPECT_NO_THROW( send("", {}, {.ContentType="a\tb", .Verb=verb::trace}) );
	}
	//#11's other half:  a proxy's page in place of the json asked for ended the process.
	TEST_F( ClientHttpTests, JsonThatIsNoneThrows ){
		ScriptedServer server{ []( let& ){ return "HTTP/1.1 200 OK\r\nContent-Length: 6\r\n\r\n<html>"; } };
		let res = Send( server.Port, "/", {}, {.Verb=verb::get, .IsSsl=false} );
		EXPECT_THROW( res.Json(), runtime_error );
	}

	TEST( UrlTests, Parse ){
		struct Case{ string Text; string Host; PortType Port; bool IsSsl; string Target; string Whole; };
		for( let& c : vector<Case>{
			{"https://h/a?b=c#d", "h", 443, true, "/a?b=c", "https://h/a?b=c"},
			{"HTTP://h:8080", "h", 8080, false, "/", "http://h:8080/"},
			{"https://h:80?x=/y", "h", 80, true, "/?x=/y", "https://h:80/?x=/y"},
			{"http://[::1]:81/x", "::1", 81, false, "/x", "http://[::1]:81/x"},
			{"http://h/?to=http://user@other:1/", "h", 80, false, "/?to=http://user@other:1/", "http://h/?to=http://user@other:1/"}
		} ){
			const Url url{ c.Text };
			EXPECT_EQ( url.Origin.Host, c.Host ) << c.Text;
			EXPECT_EQ( url.Origin.Port, c.Port ) << c.Text;
			EXPECT_EQ( url.Origin.IsSsl, c.IsSsl ) << c.Text;
			EXPECT_EQ( url.Target, c.Target ) << c.Text;
			EXPECT_EQ( url.ToString(), c.Whole );
		}
		for( string text : {"", "/a", "h", "ftp://h/", "https://", "http://:80/", "http://u@h/", "http://ok\\@h/", "http://ok\\h/", "http://h:8x/", "http://h:99999/", "http://[::1/", "http://h/a b", "http://h/a\r\nX: 1"} )
			EXPECT_THROW( Url{text}, Exception ) << text;
		EXPECT_THROW( Url(string{"http://h\0.allowed.com/", 22}), Exception ) << "#40:  a resolver would stop at the NUL, and a list of hosts not";
	}
	TEST( UrlTests, Resolve ){
		const Url base{ "https://h:8443/a?b" };
		let to = [&]( sv location ){ return base.Resolve( location ).ToString(); };
		EXPECT_EQ( to("/c#d"), "https://h:8443/c" );
		EXPECT_EQ( to("/login?next=https://other/"), "https://h:8443/login?next=https://other/" );
		EXPECT_EQ( to("//other/c"), "https://other/c" );
		EXPECT_EQ( to("http://h:8443/c"), "http://h:8443/c" );
		for( let location : {"", "c", "ftp://h/", "javascript:alert(1)"} )
			EXPECT_THROW( to(location), Exception ) << location;

		EXPECT_EQ( base.Resolve("https://H:8443/").Origin, base.Origin );
		for( let location : {"https://h/", "http://h:8443/", "https://other:8443/"} )
			EXPECT_NE( base.Resolve(location).Origin, base.Origin ) << location;
	}
}