#include <absl/cleanup/cleanup.h>
#include <jde/app/server/WebServer.h>
#include "helpers.h"
#include "../src/ServerSocketSession.h"
#include "../src/ql/AppInstanceMAwait.h"
#define let const auto

//the _sessions registry in WebServer.cpp: FindApp targeting, FindConnection/FindApplications lookups, and the
//RemoveExisting host:port eviction - driven through real websocket registrations (kInstance).
namespace Jde::App::Server::Tests{

	struct SessionMapTests : ::testing::Test{
		α TearDown()->void override{
			for( auto& session : _sessions ){
				if( session )
					BlockAwait( session->Close(true, SRCE_CUR) );
			}
			_sessions.clear();
		}
		α Connect()->sp<RawClientSession>{
			return _sessions.emplace_back( Tests::Connect() );
		}
		Ω Ping( str text, RequestId requestId )->FromServerTrans{
			FromServerTrans t;
			auto& m = *t.add_messages();
			m.set_request_id( requestId );
			m.set_query_result( text );//any string member the raw client can read back; nothing interprets it.
			return t;
		}
		vector<sp<RawClientSession>> _sessions;
	};

	TEST_F( SessionMapTests, FindApplications ){
		auto client = Connect();
		let pks = RegisterInstance( *client, "Tests.FindApps", "find-1", "find-host", 0, 4242 );
		EXPECT_NE( pks.Program, 0u ); EXPECT_NE( pks.Instance, 0u ); EXPECT_NE( pks.Connection, 0u );
		let instances = Server::FindApplications( "Tests.FindApps" );
		ASSERT_EQ( instances.size(), 1u );
		EXPECT_EQ( instances[0].host(), "find-host" );
		EXPECT_EQ( instances[0].instance_name(), "find-1" );
		EXPECT_EQ( instances[0].pid(), 4242u );
		EXPECT_TRUE( Server::FindApplications("Tests.NoSuchApp").empty() );
	}

	//403, not a 401, on which a page drops its session.
	TEST_F( SessionMapTests, AnotherHostsInstanceIsNotStopped ){
		auto client = Connect();
		let pks = RegisterInstance( *client, "Tests.StopRemote", "stop-1", "stop-host", 0 );
		const QL::MutationQL stop{ "stopApplicationInstance", {{"id", pks.Connection}}, ms<jobject>(), nullopt, true, {}, true };//built here:  a request's is refused as it is parsed, no table having the name.
		auto await = Server::AppInstanceMutation( stop, SRCE_CUR );
		ASSERT_TRUE( await );
		EXPECT_EQ( Status([&]{ BlockAwait<TAwait<jvalue>,jvalue>(move(*await)); }), EHttpStatus::Forbidden );
	}

	TEST_F( SessionMapTests, FindAppTargetsInstance ){
		auto client = Connect();
		let pks = RegisterInstance( *client, "Tests.WriteTarget", "wt-1", "wt-host", 0 );
		let session = Server::FindApp( pks.Program, pks.Instance );
		EXPECT_EQ( session->ConnectionPK(), pks.Connection );//the pk a forward binds its response to must be the connection actually written to.
		session->Write( Ping("ping-targeted", 777) );
		auto m = client->WaitFor( [](let& m){ return m.value_case()==FromServerMessage::kQueryResult; } );
		ASSERT_TRUE( m );
		EXPECT_EQ( m->query_result(), "ping-targeted" );
		EXPECT_EQ( m->request_id(), 777u );
	}

	TEST_F( SessionMapTests, FindAppWildcardInstance ){
		auto client = Connect();
		let pks = RegisterInstance( *client, "Tests.WriteWild", "ww-1", "ww-host", 0 );
		let session = Server::FindApp( pks.Program, nullopt );//instancePK nullopt = any instance of the app.
		EXPECT_EQ( session->ConnectionPK(), pks.Connection );
		session->Write( Ping("ping-wild", 778) );
		auto m = client->WaitFor( [](let& m){ return m.value_case()==FromServerMessage::kQueryResult; } );
		ASSERT_TRUE( m );
		EXPECT_EQ( m->query_result(), "ping-wild" );
	}

	TEST_F( SessionMapTests, FindAppWrongInstanceThrows ){
		auto client = Connect();
		let pks = RegisterInstance( *client, "Tests.WriteWrongInst", "wwi-1", "wwi-host", 0 );
		EXPECT_THROW( Server::FindApp(pks.Program, pks.Instance+999), runtime_error );
	}

	//an unregistered session's ProgramPK is 0 - appPK 0 must not match it, else a forward addressed to "app 0" lands on
	//an arbitrary connecting socket.
	TEST_F( SessionMapTests, FindAppZeroAppThrows ){
		auto unregistered = Connect();
		EXPECT_THROW( Server::FindApp(0, nullopt), runtime_error );
		EXPECT_THROW( Server::FindApp(0xFFFFF0, nullopt), runtime_error );
	}

	TEST_F( SessionMapTests, FindConnection ){
		auto client = Connect();
		let pks = RegisterInstance( *client, "Tests.FindConnection", "fc-1", "fc-host", 0 );
		auto session = Server::FindConnection( pks.Connection );
		ASSERT_TRUE( session );
		EXPECT_EQ( session->ConnectionPK(), pks.Connection );
		EXPECT_EQ( session->ProgramPK(), pks.Program );
		EXPECT_EQ( session->InstancePK(), pks.Instance );
		EXPECT_EQ( session->Instance().application(), "Tests.FindConnection" );
		EXPECT_FALSE( Server::FindConnection(0) );//0 = not-yet-registered; must never match.
		EXPECT_FALSE( Server::FindConnection(0xFFFFF1) );
	}

	//a reconnecting app re-registers with the same host:web_port - the superseded socket must be evicted and closed.
	TEST_F( SessionMapTests, RemoveExistingEvicts ){
		auto first = Connect();
		RegisterInstance( *first, "Tests.Evict", "evict-old", "evict-host", 7777 );
		auto second = Connect();
		RegisterInstance( *second, "Tests.Evict", "evict-new", "evict-host", 7777 );
		EXPECT_TRUE( first->WaitForClose() ) << "superseded socket must be closed";
		WaitUntil( []{ return Server::FindApplications("Tests.Evict").size()==1; } );//eviction erase runs on the closing session's strand.
		let instances = Server::FindApplications( "Tests.Evict" );
		ASSERT_EQ( instances.size(), 1u );
		EXPECT_EQ( instances[0].instance_name(), "evict-new" );
	}

	//web_port 0 (a client with no /http/port, e.g. this suite) is not a unique endpoint - matching on it would evict
	//every other portless session on the host.
	TEST_F( SessionMapTests, PortlessNotEvicted ){
		auto first = Connect();
		RegisterInstance( *first, "Tests.Portless", "portless-1", "portless-host", 0 );
		auto second = Connect();
		RegisterInstance( *second, "Tests.Portless", "portless-2", "portless-host", 0 );
		std::this_thread::sleep_for( std::chrono::milliseconds{250} );//give a wrongful eviction time to land.
		EXPECT_EQ( first->CloseCount(), 0u );
		EXPECT_EQ( Server::FindApplications("Tests.Portless").size(), 2u );
	}

	//Owner ruling 2026-09-04 "issued token: renew", shape (a):  a registered app instance asking about a session (the
	//OpcServer's UAAccess renewal, the gateway's lookup) slides it, so an OPC session whose browser reaches the AppServer
	//through nothing but the gateway outlives /http/socketTimeout.  An unregistered socket gets a read only - it has not
	//proven possession of the id - and an expired session is not revived.
	Ω sessionInfo( RawClientSession& session, SessionPK id, bool hasSocket=false )->optional<FromServerMessage>{
		let requestId = Send( session, [=](auto& m){
			auto& ask = *m.mutable_session_info();
			ask.set_session_id( id );
			ask.set_has_socket( hasSocket );
		});
		return session.WaitFor( [requestId](const FromServerMessage& m){ return m.request_id()==requestId && (m.value_case()==FromServerMessage::kSessionInfo || m.value_case()==FromServerMessage::kException); } );
	}

	TEST_F( SessionMapTests, SessionInfoSlidesForRegisteredInstance ){
		let id = MintSession();//socket-backed: NewExpiration is /http/socketTimeout, a day.
		auto info = App::Server::WebSessions()->Find( id ); ASSERT_TRUE( info );
		info->Expiration = steady_clock::now()+std::chrono::minutes{1};//about to lapse.
		auto client = Connect();
		RegisterInstance( *client, "Tests.SessionSlide", "slide-1", "slide-host", 0 );
		auto reply = sessionInfo( *client, id );
		ASSERT_TRUE( reply );
		ASSERT_EQ( reply->value_case(), FromServerMessage::kSessionInfo );
		EXPECT_GT( info->Expiration.load(), steady_clock::now()+std::chrono::hours{1} );
	}

	//A page whose one socket is a gateway's:  signed in over rest, its session here had /http/timeout, and lapsed under an idle page.
	TEST_F( SessionMapTests, SessionInfoTakesTheAskersSocket ){
		let session = App::Server::WebSessions()->Add( Jde::UserPK{1}, string{Host}, false );
		absl::Cleanup remove{ [&]{ App::Server::WebSessions()->Remove( session->SessionId ); } };
		auto client = Connect();
		RegisterInstance( *client, "Tests.SessionSlide", "slide-3", "slide-host", 0 );
		let ttl = [&]( bool hasSocket ){
			auto reply = sessionInfo( *client, session->SessionId, hasSocket );
			return reply ? std::chrono::milliseconds{ reply->session_info().expires_in_ms() } : std::chrono::milliseconds{};
		};
		let rest = ttl( false );
		EXPECT_GT( rest, 0ms ) << "the time left, not a time by this machine's clock";
		EXPECT_LE( rest, Web::Server::Sessions::RestSessionTimeout() );
		EXPECT_GT( ttl(true), Web::Server::Sessions::RestSessionTimeout() );
	}

	//web-review4 #9:  a session ended here - logged out, purged, lapsed - is told to every registered instance, whose copy would go on.
	TEST_F( SessionMapTests, AnEndedSessionIsToldToTheInstances ){
		auto instance = Connect(); auto page = Connect();
		RegisterInstance( *instance, "Tests.SessionsEnded", "ended-1", "ended-host", 0 );
		let told = []( RawClientSession& client, SessionPK id, std::chrono::seconds timeout ){
			return client.WaitFor( [id](const FromServerMessage& m){
				let& ids = m.sessions_ended().session_ids();
				return m.value_case()==FromServerMessage::kSessionsEnded && std::find( ids.begin(), ids.end(), id )!=ids.end();
			}, timeout ).has_value();
		};
		let removed = MintSession();
		App::Server::WebSessions()->Remove( removed );
		EXPECT_TRUE( told(*instance, removed, std::chrono::seconds{10}) );
		EXPECT_FALSE( told(*page, removed, std::chrono::seconds{0}) ) << "a session id told to a socket that has registered nothing";

		let lapsed = MintSession();
		App::Server::WebSessions()->Find( lapsed )->Expiration = steady_clock::now()-std::chrono::minutes{1};
		EXPECT_FALSE( App::Server::WebSessions()->Extend(lapsed) );
		EXPECT_TRUE( told(*instance, lapsed, std::chrono::seconds{10}) );
	}

	//Its session is its socket's:  an instance that has nothing to say for /http/socketTimeout isn't dropped for it.
	TEST_F( SessionMapTests, AnInstancesSessionDoesNotLapse ){
		let id = MintSession();
		auto client = Connect();
		let requestId = Send( *client, [id](auto& m){
			auto& instance = *m.mutable_instance();
			instance.set_application( "Tests.SessionHeld" );
			instance.set_instance_name( "session-held" );
			instance.set_host( "session-held-host" );
			instance.set_pid( 1234 );
			instance.set_session_id( id );
		});
		AwaitInstance( *client, requestId, "session-held" );
		auto session = App::Server::WebSessions()->Find( id ); ASSERT_TRUE( session );
		session->Expiration = steady_clock::now()-std::chrono::minutes{1};
		let user = MintSession();
		absl::Cleanup remove{ [user]{ App::Server::WebSessions()->Remove( user ); } };
		auto reply = sessionInfo( *client, user );
		ASSERT_TRUE( reply ) << "closed";
		EXPECT_EQ( reply->value_case(), FromServerMessage::kSessionInfo );
		EXPECT_GT( session->Expiration.load(), steady_clock::now() );
	}

	//An unregistered socket is refused, not answered: answered to anyone, kSessionInfo was an existence-and-owner oracle over the
	//32-bit id space that the failed-adoption cap does not throttle, which the demo's public app socket exposed (appserver-review3
	//#8, reversed for the demo - reviews-issue/demo-0.4-preauth.md).  The reply is the same NotFound a real miss gives.
	TEST_F( SessionMapTests, SessionInfoRefusedForUnregisteredSocket ){
		let id = MintSession();
		auto info = App::Server::WebSessions()->Find( id ); ASSERT_TRUE( info );
		let soon = steady_clock::now()+std::chrono::minutes{1};
		info->Expiration = soon;
		auto client = Connect();//no kInstance - a browser, or anything else that has not registered.
		auto reply = sessionInfo( *client, id );
		ASSERT_TRUE( reply );
		EXPECT_EQ( reply->value_case(), FromServerMessage::kException );
		EXPECT_EQ( info->Expiration.load(), soon ) << "neither slid nor read";
	}

	//A registration speaks for an application and unlocks the server-to-server arms, so it needs a signed-in principal - not the
	//anonymous (UserPK 0) or guest session /serverSettings hands any visitor (appserver-review3 #4/#5, reversed for the demo).
	TEST_F( SessionMapTests, InstanceRefusedForAnonymousSession ){
		let id = MintSession( Jde::UserPK{0} );
		absl::Cleanup remove{ [id]{ App::Server::WebSessions()->Remove( id ); } };
		auto client = Connect();
		let requestId = Send( *client, [id](auto& m){
			auto& instance = *m.mutable_instance();
			instance.set_application( "Tests.AnonInstance" );
			instance.set_instance_name( "anon" );
			instance.set_host( "anon-host" );
			instance.set_pid( 1234 );
			instance.set_session_id( id );
		});
		auto reply = client->WaitFor( [requestId](const FromServerMessage& m){ return m.request_id()==requestId && m.value_case()==FromServerMessage::kException; } );
		ASSERT_TRUE( reply ) << "an anonymous session must not register an instance";
		EXPECT_TRUE( reply->exception().what().contains("signed-in") ) << reply->exception().what();
		BlockAwait( client->Close(true, SRCE_CUR) );
	}

	//An instance's session is minted by its /login for the one connection, so it ends with the socket - a restarted OpcServer
	//left a `Key\<instance>.web` row on the Web Sessions tab for a day.
	TEST_F( SessionMapTests, AnInstancesSessionEndsWithItsSocket ){
		let id = MintSession();
		auto client = Connect();
		let requestId = Send( *client, [id](auto& m){
			auto& instance = *m.mutable_instance();
			instance.set_application( "Tests.SessionEnd" );
			instance.set_instance_name( "session-end" );
			instance.set_host( "session-end-host" );
			instance.set_pid( 1234 );
			instance.set_session_id( id );
		});
		AwaitInstance( *client, requestId, "session-end" );
		ASSERT_TRUE( App::Server::WebSessions()->Find(id) );
		BlockAwait( client->Close(true, SRCE_CUR) );
		EXPECT_TRUE( WaitUntil([id]{ return !App::Server::WebSessions()->Find(id); }) );
	}

	//A browser's session (kSessionId) outlives its socket - a reload reconnects on it.
	TEST_F( SessionMapTests, ABrowsersSessionOutlivesItsSocket ){
		let id = MintSession();
		absl::Cleanup remove{ [id]{ App::Server::WebSessions()->Remove( id ); } };
		auto client = Connect();
		let requestId = Send( *client, [id](auto& m){ m.set_session_id( id ); } );
		ASSERT_TRUE( client->WaitFor([requestId](const FromServerMessage& m){ return m.request_id()==requestId && m.value_case()==FromServerMessage::VALUE_NOT_SET; }) ) << "no Complete for the kSessionId";
		BlockAwait( client->Close(true, SRCE_CUR) );
		std::this_thread::sleep_for( std::chrono::milliseconds{250} );//give a wrongful removal time to land.
		EXPECT_TRUE( App::Server::WebSessions()->Find(id) );
	}

	//pre-auth-pass.md #4:  an expired session not yet trimmed was answered as found, with its past expiration, and a split gateway
	//took it as live.  It is NotFound, as a trimmed one is.
	TEST_F( SessionMapTests, SessionInfoDoesNotReviveExpired ){
		let id = MintSession();
		absl::Cleanup remove{ [id]{ App::Server::WebSessions()->Remove( id ); } };
		auto info = App::Server::WebSessions()->Find( id ); ASSERT_TRUE( info );
		let past = steady_clock::now()-std::chrono::minutes{1};
		info->Expiration = past;
		auto client = Connect();
		RegisterInstance( *client, "Tests.SessionSlide", "slide-2", "slide-host", 0 );
		auto reply = sessionInfo( *client, id );
		ASSERT_TRUE( reply );
		ASSERT_EQ( reply->value_case(), FromServerMessage::kException ) << "answered as found";
		EXPECT_EQ( reply->exception().status_code(), underlying(EHttpStatus::NotFound) );
		EXPECT_EQ( info->Expiration.load(), past );
	}
}