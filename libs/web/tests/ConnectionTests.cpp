#include <absl/cleanup/cleanup.h>
#include <absl/synchronization/notification.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/web/server/Server.h>
#include <jde/web/server/Web.FromServer.h>
#include <jde/tests/Capture.h>
#include <jde/tests/WaitUntil.h>
#include "mocks/ServerMock.h"
#include "../server/ServerImpl.h"

#define let const auto

//web-review4's architecture A:  each step of a connection has a deadline of its own, and Stop lets an answer finish.
namespace Jde::Web{
	using Mock::Host;
	using http::verb;

	struct ConnectionTests : ::testing::Test{
	protected:
		//A server of the test's own, on a port the OS picks.
		α Start( string ioTimeout, sp<ISessionAuthority> appServer=Mock::AppClient() )ε->void{
			{
				net::io_context ioc;
				tcp::acceptor probe{ ioc, tcp::endpoint{net::ip::make_address(Host), 0} };
				_port = probe.local_endpoint().port();
			}
			auto settings = Settings::AsObject( "/http" );
			settings["port"] = _port;
			settings["ioTimeout"] = move( ioTimeout );
			_handler = ms<Mock::RequestHandler>( settings, move(appServer) );
			Server::Start( _handler );
		}
		α TearDown()->void override{
			if( _handler )
				Server::Stop( move(_handler) );
		}
		α Connections()ι->uint{ return Server::Internal::ConnectionCount( *_handler ); }

		sp<Server::IRequestHandler> _handler;
		PortType _port{};
	};

	struct Peer final{
		Peer( PortType port, optional<uint> receiveBuffer={} )ε:_stream{ _ioc }{
			auto& socket = _stream.socket();
			socket.open( tcp::v4() );
			if( receiveBuffer )
				socket.set_option( net::socket_base::receive_buffer_size{(int)*receiveBuffer} );
			socket.connect( {net::ip::make_address(Host), port} );
		}
		α Send( verb method, string target, string authorization={} )ε->void{
			http::request<http::string_body> req{ method, target, 11 };
			req.set( http::field::host, Host );
			if( authorization.size() )
				req.set( http::field::authorization, authorization );
			http::write( _stream.socket(), req );
		}
		α Read()ι->std::pair<http::response<http::string_body>,beast::error_code>{
			http::response<http::string_body> res;
			beast::error_code ec;
			_stream.expires_after( 10s );
			http::async_read( _stream, _buffer, res, [&ec]( beast::error_code e, uint ){ ec = e; } );
			Run();
			return { move(res), ec };
		}
		//The bytes read, up to `size`:  fewer where the server closed first.
		α Read( uint size )ι->uint{
			string bytes( size, 0 );
			uint y{};
			_stream.expires_after( 10s );
			net::async_read( _stream, net::buffer(bytes), [&y]( beast::error_code, uint read ){ y = read; } );
			Run();
			return y;
		}
		α Closed()ι->bool{
			array<char,1> byte;
			beast::error_code ec;
			_stream.expires_after( 5s );
			_stream.async_read_some( net::buffer(byte), [&ec]( beast::error_code e, uint ){ ec = e; } );
			Run();
			return ec && ec!=beast::error::timeout;
		}
	private:
		α Run()ι->void{ _ioc.restart(); _ioc.run(); }
		net::io_context _ioc;
		beast::tcp_stream _stream;
		beast::flat_buffer _buffer;
	};

	//#4:  the accept's deadline was the connection's only one, so an answer ready after it closed the socket with nothing sent.
	TEST_F( ConnectionTests, AnAnswerMayTakeLongerThanTheDeadline ){
		Start( "PT0.5S" );
		Peer peer{ _port };
		peer.Send( verb::get, "/delay?seconds=1" );
		let [res, ec] = peer.Read();
		EXPECT_FALSE( ec ) << ec.message();
		EXPECT_EQ( res.result(), http::status::ok );
		EXPECT_EQ( res[http::field::connection], "close" );
		EXPECT_TRUE( peer.Closed() );
	}
	TEST_F( ConnectionTests, EachRequestHasItsOwnDeadline ){
		Start( "PT1S" );
		Peer peer{ _port };
		for( uint i=0; i<3; ++i ){
			peer.Send( verb::options, "/echo" );
			let [res, ec] = peer.Read();
			ASSERT_FALSE( ec ) << i << ":  " << ec.message();
			EXPECT_TRUE( res.keep_alive() );
			std::this_thread::sleep_for( 600ms );
		}
		EXPECT_TRUE( peer.Closed() ) << "one that asks for nothing more ends";
	}
	//#4:  a download was cut where the accept's deadline fell.  32 MB is past what the kernel holds of it.
	constexpr uint _large{ 32<<20 };
	TEST_F( ConnectionTests, ALongDownloadIsNotCut ){
		Start( "PT1S" );
		Peer peer{ _port, 64<<10 };
		peer.Send( verb::get, Ƒ("/gzip?size={}", _large) );
		uint read{};
		for( uint i=0; i<8; ++i ){
			read += peer.Read( _large/8 );
			std::this_thread::sleep_for( 200ms );
		}
		EXPECT_EQ( read, _large );
	}
	TEST_F( ConnectionTests, APeerThatStopsReadingIsClosed ){
		Start( "PT0.5S" );
		Peer peer{ _port, 64<<10 };
		peer.Send( verb::get, Ƒ("/gzip?size={}", _large) );
		EXPECT_TRUE( WaitUntil([&]{ return Connections()==1; }) );
		EXPECT_TRUE( WaitUntil([&]{ return Connections()==0; }, 5s) );
	}

	//#30:  a browser's spare connection, its handshake done and nothing asked, was an Error:  30 s after, or once the browser closed it,
	//which is a reset where TLS 1.3's session tickets are unread.
	TEST_F( ConnectionTests, AnUnusedConnectionIsNoError ){
		Start( "PT0.2S" );
		for( let closed : {false, true} ){
			Logging::Capture capture{ ELogTags::HttpServerRead, ELogLevel::Debug };
			net::io_context ioc;
			ssl::stream<tcp::socket> spare{ ioc, Client::Ssl::Context() };
			spare.lowest_layer().connect( {net::ip::make_address(Host), _port} );
			spare.handshake( ssl::stream_base::client );
			if( closed ){
				EXPECT_TRUE( WaitUntil([&]{ return spare.lowest_layer().available(); }) ) << "no session tickets to leave unread";
				spare.lowest_layer().close();
			}
			EXPECT_TRUE( WaitUntil([&]{ return Connections()==0; }, 5s) );
			let entries = capture.Find( []( const Logging::Entry& e ){ return (e.Tags & ELogTags::HttpServerRead)==ELogTags::HttpServerRead; } );
			ASSERT_EQ( entries.size(), 1u ) << closed;
			EXPECT_EQ( entries[0].Level, ELogLevel::Debug ) << entries[0].Message();
		}
	}

	//#20:  Stop didn't wait, and the request it left ran on a handler that had gone.
	TEST_F( ConnectionTests, StopWaitsForAnAnswer ){
		absl::Notification asked, answer;
		let appServer = Mock::AppServer( [&]( SessionPK id, bool )->Web::FromServer::SessionInfo{
			asked.Notify();
			answer.WaitForNotificationWithTimeout( absl::Seconds(10) );
			return Server::ToProto( Server::SessionInfo{id, steady_clock::now()+1h, Jde::UserPK{7}, Host, true} );
		} );
		Start( "PT30S", appServer );
		Peer idle{ _port };//answered once, and waited on for its next request.
		idle.Send( verb::options, "/echo" );
		EXPECT_FALSE( idle.Read().second );
		Peer peer{ _port };
		peer.Send( verb::get, "/echo?a=b", "7a13" );
		ASSERT_TRUE( asked.WaitForNotificationWithTimeout(absl::Seconds(5)) );

		atomic<bool> stopped{};
		std::jthread stop{ [&]{
			Server::Stop( move(_handler) );
			_handler = nullptr;//the last hold but the connection's.
			stopped = true;
		} };
		EXPECT_TRUE( idle.Closed() );
		std::this_thread::sleep_for( 100ms );
		EXPECT_FALSE( stopped );
		answer.Notify();
		let [res, ec] = peer.Read();
		EXPECT_FALSE( ec ) << ec.message();
		EXPECT_EQ( res.result(), http::status::ok ) << res.body();
		EXPECT_TRUE( WaitUntil([&]{ return stopped.load(); }) );
	}
}