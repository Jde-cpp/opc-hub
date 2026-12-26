#include <open62541/client_config_default.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/tests/Capture.h>
#include <jde/tests/HttpTest.h>
#include <jde/tests/WaitUntil.h>
#include "utils/ClientFixture.h"
#include "utils/Subscribing.h"
#include "utils/TestUaServer.h"
#include "../src/UAClient.h"
#include "../src/async/ConnectionManager.h"

#define let const auto

namespace Jde::Opc::Gateway::Tests{
	constexpr ELogTags _tags{ ELogTags::Test };
	namespace asio = boost::asio;
	using tcp = asio::ip::tcp;
	//The asio connection manager under the gateway's UA clients (#526):  open62541's contract for a UA_ConnectionManager, which
	//its client leans on at each step of a connect, a close and a shutdown, and the shutdown shape the executor's pool could not
	//serve.  The first two drive a bare UA_Client on the manager and the stock loop, as the gateway builds its own, with the
	//client's synchronous connect blocked inside el->run - the self-pipe wake is what ends it;  the rest go through the gateway.
	class ConnectionManagerTests : public ClientFixture{
	protected:
		static constexpr EThrowawayPort Port{ EThrowawayPort::ConnectionManager };
		Ω TearDownTestSuite()->void{
			PurgeServerCnnctn( Slug );
			for( let& slug : Slugs )
				PurgeServerCnnctn( slug );
		}
		α TearDown()ι->void override{
			UAClient::StopReconnects();//a server this suite took down leaves a chain retrying it.
			ClientFixture::TearDown();
		}
		Ω Configure( UA_ServerConfig& config )ε->void{
			UAε( UA_ServerConfig_addSecurityPolicyNone(&config, nullptr) );
			TestUaServer::Anonymous( config );
		}
		//A bare client on the manager, as UAClient::Create builds its own, with no wake:  nothing waits on it here.
		struct BareClient final{
			BareClient()ε{
				UA_ClientConfig config{};
				config.logging = &_logger;
				auto cm = AsioConnectionManager::Create( 0, ms<const function<void()>>([]{}) );
				config.eventLoop = UA_EventLoop_new_POSIX( config.logging );
				THROW_IF( !config.eventLoop, "no event loop" );
				config.eventLoop->registerEventSource( config.eventLoop, &cm->eventSource );
				UAε( UA_ClientConfig_setDefault(&config) );
				config.timeout = 10000;
				_ua = UA_Client_newWithConfig( &config );
				THROW_IF( !_ua, "no client" );
			}
			~BareClient(){ UA_Client_delete( _ua ); }
			α Stats()ι->AsioConnectionManager::Counts{ let y = AsioConnectionManager::Stats( _ua ); return y ? *y : AsioConnectionManager::Counts{}; }
			Opc::Logger _logger{};
			UA_Client* _ua{};
		};
		//Takes each connection and closes it `after` on, without a word:  a server with no channel free, a proxy with no server behind it.
		struct ClosingListener final{
			ClosingListener( milliseconds after )ε:
				_after{ after }{
				Accept();
				_thread = std::jthread{ [this]{ _ctx.run(); } };
			}
			~ClosingListener(){ _ctx.stop(); }
			α Accepted()Ι->uint{ return _accepted; }
		private:
			α Accept()ι->void{
				_acceptor.async_accept( [this]( const boost::system::error_code& ec, tcp::socket peer ){
					if( ec )
						return;
					++_accepted;
					auto hold = ms<asio::steady_timer>( _ctx, _after );
					hold->async_wait( [hold, peer=move(peer)]( const boost::system::error_code& )mutable{
						boost::system::error_code ignored;
						peer.close( ignored );
					});
					Accept();
				});
			}
			const milliseconds _after;
			atomic<uint> _accepted{};
			asio::io_context _ctx;
			tcp::acceptor _acceptor{ _ctx, tcp::endpoint{asio::ip::address_v4::loopback(), underlying(Port)} };
			std::jthread _thread;//last:  joined before what it runs on goes.
		};
		inline static const string Slug{ "opcTestsConnectionManager" };
		inline static const vector<string> Slugs{ "opcTestsConnectionManager1", "opcTestsConnectionManager2", "opcTestsConnectionManager3" };
		inline static const NodeId CurrentTime{ 0, UA_NS0ID_SERVER_SERVERSTATUS_CURRENTTIME };//a throwaway server's node that changes on its own.
		//Under BareClient's 10 s request timeout, which a connect that waited for a CLOSING would run out:  a refused connect costs
		//milliseconds on Linux and about 2 s an address on Windows (appClient.cpp).
		static constexpr Duration refusedBound{ 5s };
	};

	//Nothing listens:  OPENING is delivered inside openConnection and CLOSING from a later run, which the client turns into
	//BadConnectionRejected - BadConnectionClosed would say the OPENING came late, BadTimeout that the CLOSING never came.  The
	//reason is the manager's Warning.
	TEST_F( ConnectionManagerTests, ARefusedConnectIsRejectedAtOnce ){
		Logging::Capture capture{ ELogLevel::Warning };
		let refusal = Ƒ( "connect 127.0.0.1:{} failed:  ", underlying(Port) );
		let warnings = [&]{ return Logging::Find( [&]( const Logging::Entry& e ){ return e.Level==ELogLevel::Warning && e.Message().contains( refusal ); } ).size(); };
		let before = warnings();
		BareClient client;
		let start = steady_clock::now();
		let sc = UA_Client_connect( client._ua, Url(Port).c_str() );
		let elapsed = duration_cast<Duration>( steady_clock::now()-start );
		INFO( "connect: {} in {}", UAException::Message(sc), Chrono::ToString(elapsed) );
		EXPECT_EQ( sc, UA_STATUSCODE_BADCONNECTIONREJECTED ) << UAException::Message( sc );
		EXPECT_LT( elapsed, refusedBound ) << Chrono::ToString( elapsed );
		let stats = client.Stats();
		EXPECT_EQ( stats.Opened, 1u );
		EXPECT_EQ( stats.Established, 0u );
		EXPECT_EQ( stats.Closings, 1u );
		EXPECT_TRUE( WaitUntil([&]{ return warnings()==before+1; }, 1s) ) << "no Warning containing '" << refusal << "'";
	}

	//An IP address connects without the resolver, so it never waits on another client's lookup - getaddrinfo holds one of the
	//pool's threads ~10 s for a nameserver that never answers;  a hostname still resolves.
	TEST_F( ConnectionManagerTests, AnAddressSkipsTheResolver ){
		for( let& [host, resolves] : array<std::pair<sv,uint>,3>{{ {"127.0.0.1", 0}, {"[::1]", 0}, {"localhost", 1} }} ){
			BareClient client;
			let sc = UA_Client_connect( client._ua, Url(Port, host).c_str() );
			EXPECT_EQ( sc, UA_STATUSCODE_BADCONNECTIONREJECTED ) << host << ":  " << UAException::Message( sc );
			let stats = client.Stats();
			EXPECT_EQ( stats.Opened, 1u ) << host;
			EXPECT_EQ( stats.Resolves, resolves ) << host;
		}
	}

	//#353 review #3:  ReachableUrl looked a name up with a synchronous getaddrinfo on its blocking-pool thread, which a nameserver that
	//never answers holds ~10 s.  Resolve runs it on the net thread's resolver threads and gives up at the deadline.  No nameserver
	//here can be made to stall, so a deadline of now stands in:  the answer is two thread hops away when it is read, so nearly every
	//one is given up on, and those lookups finish on the net thread with nobody waiting - which a real lookup after them outlives.
	TEST_F( ConnectionManagerTests, AResolveGivesUpAtItsDeadline ){
		uint abandoned{};
		let start = steady_clock::now();
		for( uint i=0; i<20; ++i )
			abandoned += AsioConnectionManager::Resolve( "localhost", underlying(Port), 0s ).empty();
		EXPECT_LT( steady_clock::now()-start, 2s ) << "a deadline of now waits for no lookup";
		EXPECT_GT( abandoned, 0u ) << "every lookup was answered before its deadline of now was read";
		EXPECT_FALSE( AsioConnectionManager::Resolve("localhost", underlying(Port), 5s).empty() ) << "the net thread outlived the lookups given up on";
	}

	//A server that accepts and says nothing holds the synchronous connect inside el->run, blocked in its wait with no socket of the
	//loop's own to watch;  the manager's cancel is what gets the close to it when the server drops the connection.  The listener
	//stays for a reconnect, which open62541 made from inside the close, again and again, before 1.5.11:  a connection closed before
	//its channel opens now fails the connect.
	TEST_F( ConnectionManagerTests, ASilentServersCloseEndsTheSyncConnect ){
		ClosingListener listener{ 300ms };
		BareClient client;
		let start = steady_clock::now();
		let sc = UA_Client_connect( client._ua, Url(Port).c_str() );
		let elapsed = duration_cast<Duration>( steady_clock::now()-start );
		INFO( "connect: {} in {}", UAException::Message(sc), Chrono::ToString(elapsed) );
		EXPECT_EQ( sc, UA_STATUSCODE_BADCONNECTIONCLOSED ) << UAException::Message( sc );
		EXPECT_GE( elapsed, 250ms ) << Chrono::ToString( elapsed );
		EXPECT_LT( elapsed, refusedBound ) << "the close waited out the request timeout:  " << Chrono::ToString( elapsed );
		let stats = client.Stats();
		EXPECT_EQ( stats.Established, 1u );
		EXPECT_EQ( stats.Opened, 1u );
		EXPECT_EQ( stats.Closings, stats.Opened );
		EXPECT_EQ( listener.Accepted(), 1u );
	}

	//The same close under the gateway's connect:  its one attempt fails as a refused one does, a 502 - the server's failure, not the gateway's.
	TEST_F( ConnectionManagerTests, AServerThatClosesBeforeTheChannelIsABadGateway ){
		ClosingListener listener{ 0ms };
		GetConnection( Slug, Url(Port), "" );
		Attempt( Slug, Credential{} );
		ASSERT_TRUE( _exception );
		EXPECT_EQ( _exception->Code(), UA_STATUSCODE_BADCONNECTIONCLOSED ) << _exception->what();
		EXPECT_EQ( _exception->HttpStatus(), EHttpStatus::BadGateway ) << _exception->what();
		EXPECT_EQ( listener.Accepted(), 1u );
	}

	//A user's login to a server that is away was the 401 a wrong password gets.
	TEST_F( ConnectionManagerTests, ALoginToAServerThatIsAwayIsNoRefusal ){
		GetConnection( Slug, Url(Port), "" );
		try{
			HttpTest::Post( GatewayPort(), "/login", serialize(jobject{{"opc", Slug}, {"user", "user1"}, {"password", "0123456789ABCD"}}) );
			ADD_FAILURE() << "logged in to nothing";
		}
		catch( const Web::Client::ClientHttpResException& e ){
			EXPECT_EQ( e.Status(), boost::beast::http::status::bad_gateway ) << e.Res().Body();
			EXPECT_TRUE( e.Res().Body().contains("BadConnectionRejected") ) << e.Res().Body();
		}
	}

	//A server gone under a subscription:  every connection the client opened - the one it had, and the reconnect open62541 tries
	//from inside the close - gets its one CLOSING, and the gateway deregisters the client.
	TEST_F( ConnectionManagerTests, ARemoteCloseIsOneClosingPerOpen ){
		optional<TestUaServer> server;
		ASSERT_NO_THROW( server.emplace(Port, Configure) );
		GetConnection( Slug, Url(Port), "" );
		Attempt( Slug, Credential{} );
		ASSERT_FALSE( _exception ) << _exception->what();
		ASSERT_TRUE( _client );
		auto listener = ms<PushCount>();
		absl::Cleanup purge = [&]{ UAClient::PurgePending( listener ); };
		ASSERT_NO_THROW( SubscribeCounting(_client, listener, {CurrentTime}) );
		server.reset();
		ASSERT_TRUE( WaitUntil([&]{ return UAClient::Find(Slug, Credential{})!=_client; }, 10s) ) << "the client was not deregistered after its server went";
		std::this_thread::sleep_for( 500ms );
		let stats = AsioConnectionManager::Stats( _client->UAPointer() );
		ASSERT_TRUE( stats );
		EXPECT_EQ( stats->Established, 1u );
		EXPECT_EQ( stats->Closings, stats->Opened ) << "opened " << stats->Opened;
	}

	//RemoveClient's disconnect sends the CLO and closes behind it:  the server counts an aborted channel where a client closes
	//the socket with the CLO still queued.  The client's synchronous disconnect ends, and ~UAClient runs, with nothing but the
	//manager's net thread to answer it.
	TEST_F( ConnectionManagerTests, ACloseFlushesTheClo ){
		optional<TestUaServer> server;
		ASSERT_NO_THROW( server.emplace(Port, Configure) );
		GetConnection( Slug, Url(Port), "" );
		Attempt( Slug, Credential{} );
		ASSERT_FALSE( _exception ) << _exception->what();
		ASSERT_TRUE( _client );
		let before = UA_Server_getStatistics( server->Server() ).scs;
		EXPECT_EQ( before.currentChannelCount, 1u );
		wp<UAClient> weak = _client;
		UAClient::RemoveClient( move(_client) );
		ASSERT_TRUE( WaitUntil([&]{ return weak.expired(); }, 10s) ) << "the client never went away";
		ASSERT_TRUE( WaitUntil([&]{ return UA_Server_getStatistics(server->Server()).scs.currentChannelCount==0; }, 5s) ) << "the server still holds the channel";
		let after = UA_Server_getStatistics( server->Server() ).scs;
		EXPECT_EQ( after.channelAbortCount, before.channelAbortCount ) << "the channel was aborted, not closed";
	}

	//A chunk read before the close, and not yet taken by the loop, stays with the manager:  on a channel already CLOSING open62541
	//refuses it with BadInvalidState.  The manager alone, with no UA client:  open62541 also replays what is left of its own buffer
	//after the close (delayedNetworkCallback), logging the same error, which a client's log can't tell from the manager's.
	TEST_F( ConnectionManagerTests, NothingReachesTheClientAfterItsClose ){
		struct Heard final{ uintptr_t Id{}; vector<UA_ConnectionState> States; uint Bytes{}; } heard;
		Opc::Logger logger{};
		atomic<uint> events{};//the manager wakes once per event handed to the loop.
		asio::io_context ctx;
		tcp::acceptor acceptor{ ctx, tcp::endpoint{asio::ip::address_v4::loopback(), underlying(Port)} };
		auto cm = AsioConnectionManager::Create( 0, ms<const function<void()>>([&events]{ ++events; }) );
		auto el = UA_EventLoop_new_POSIX( &logger );
		ASSERT_TRUE( el );
		el->registerEventSource( el, &cm->eventSource );
		absl::Cleanup free = [el]{
			el->stop( el );
			EXPECT_TRUE( WaitUntil([el]{ el->run( el, 10 ); return el->state==UA_EVENTLOOPSTATE_STOPPED; }, 5s) );
			EXPECT_EQ( el->free(el), UA_STATUSCODE_GOOD );
		};
		ASSERT_EQ( el->start(el), UA_STATUSCODE_GOOD );

		UA_UInt16 port{ underlying(Port) };
		UA_String address = UA_STRING( (char*)"127.0.0.1" );
		array<UA_KeyValuePair,2> pairs{};
		pairs[0].key = UA_QUALIFIEDNAME( 0, (char*)"port" );
		UA_Variant_setScalar( &pairs[0].value, &port, &UA_TYPES[UA_TYPES_UINT16] );
		pairs[1].key = UA_QUALIFIEDNAME( 0, (char*)"address" );
		UA_Variant_setScalar( &pairs[1].value, &address, &UA_TYPES[UA_TYPES_STRING] );
		const UA_KeyValueMap params{ pairs.size(), pairs.data() };
		ASSERT_EQ( cm->openConnection(cm, &params, &heard, nullptr, []( UA_ConnectionManager*, uintptr_t id, void* application, void**, UA_ConnectionState state, const UA_KeyValueMap*, UA_ByteString msg ){
			auto& heard = *(Heard*)application;
			heard.Id = id;
			heard.States.push_back( state );
			heard.Bytes += msg.length;
		}), UA_STATUSCODE_GOOD );
		ASSERT_TRUE( WaitUntil([&]{ el->run( el, 10 ); return heard.States.size()==2; }, 5s) ) << "never established";
		auto peer = acceptor.accept();
		asio::write( peer, asio::buffer("late", 4) );
		ASSERT_TRUE( WaitUntil([&]{ return events==2; }, 5s) ) << "the chunk was never handed to the loop";
		ASSERT_EQ( cm->closeConnection(cm, heard.Id), UA_STATUSCODE_GOOD );
		ASSERT_TRUE( WaitUntil([&]{ el->run( el, 10 ); return heard.States.back()==UA_CONNECTIONSTATE_CLOSING; }, 5s) ) << "never closed";
		EXPECT_EQ( heard.States, (vector{UA_CONNECTIONSTATE_OPENING, UA_CONNECTIONSTATE_ESTABLISHED, UA_CONNECTIONSTATE_CLOSING}) );
		EXPECT_EQ( heard.Bytes, 0u );
	}

	//Shutdown stops every client at once, each disconnect spinning el->run on a pool thread:  with as many as the pool has threads,
	//a manager whose sockets ran on that pool could never close one.  Three against the suite's two threads.
	TEST_F( ConnectionManagerTests, SeveralClientsCloseAtOnce ){
		vector<sp<UAClient>> clients;
		for( let& slug : Slugs ){
			GetConnection( slug, OpcUrl(), "" );
			auto client = TryConnect( slug, SessionCredential() );
			ASSERT_TRUE( client ) << client.error()->what();
			clients.push_back( move(*client) );
		}
		vector<wp<UAClient>> weak{ clients.begin(), clients.end() };
		for( auto& client : clients )
			UAClient::RemoveClient( move(client) );
		clients.clear();
		ASSERT_TRUE( WaitUntil([&]{ return std::ranges::all_of( weak, [](let& w){ return w.expired(); } ); }, 10s) ) << "a client never went away";
	}
}