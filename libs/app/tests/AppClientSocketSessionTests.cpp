//What an instance does with what the AppServer sends it.
//No socket is involved:  the session is constructed with an executor and an empty ssl context, and OnRead is driven directly
//through the TESTS seam.
#include <gtest/gtest.h>
#include <jde/fwk/process/execution.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/app/client/IAppClient.h>
#include <jde/app/proto/app.FromServer.h>
#include <jde/tests/WaitUntil.h>

#define let const auto

namespace Jde::App::Tests{
	using Client::AppClientSocketSession;
	using Trans = Proto::FromServer::Transmission;

	struct QueryAwait final : TAwait<jvalue>{
		QueryAwait( function<void()>* answer, SL sl )ι:TAwait<jvalue>{ sl }, _answer{ answer }{}
		α Suspend()ι->void override{
			if( _answer )
				*_answer = [this]{ Resume( jvalue{} ); };//by the test, when it likes.
			else
				Post( [this]{ Resume(jvalue{}); } );
		}
	private:
		function<void()>* _answer;
	};

	//The only member AppClientSocketSession reaches for on the query path;  everything else IAppClient needs is already concrete.
	struct RecordingAppClient final : Client::IAppClient{
		α ClientQuery( QL::RequestQL&&, Jde::UserPK executer, SL sl )ε->up<TAwait<jvalue>> override{
			Executers.push_back( executer );
			return mu<QueryAwait>( Answer, sl );
		}
		α OnSessionsEnded( const flat_set<SessionPK>& sessionIds )ι->void override{ Ended = sessionIds; }
		vector<Jde::UserPK> Executers;
		function<void()>* Answer{};
		flat_set<SessionPK> Ended;
	};

	struct AppClientSocketSessionTests : ::testing::Test{
	protected:
		α SetUp()->void override{
			_client = ms<RecordingAppClient>();
			_session = ms<AppClientSocketSession>( Executor(), optional<ssl::context>{}, nullptr, _client );
		}

		Ω clientQuery( uint32 executerPK )ι->Trans{
			Trans t;
			auto& q = *t.add_messages()->mutable_client_query();
			q.set_query( "{logs(limit:1){entries{level}}}" );//a system table:  QL::Parse resolves it without an AppSchema, which the session has none of.
			q.set_executer_pk( executerPK );
			q.set_raw( true );
			return t;
		}
		//ClientQuery is eager (suspend_never), so _appClient->ClientQuery has already been called when this returns.
		α Process( Trans t )ι->void{ _session->OnReadTest( move(t) ); }
		α Executers()Ι->const vector<Jde::UserPK>&{ return _client->Executers; }

		sp<RecordingAppClient> _client;
		sp<AppClientSocketSession> _session;
	};

	TEST_F( AppClientSocketSessionTests, TheAppServerEndsSessions ){
		Process( FromServer::SessionsEnded({4, 5}) );
		EXPECT_EQ( _client->Ended, (flat_set<SessionPK>{4, 5}) );
	}

	//QueryClient's executer is the user the AppServer is acting for.
	TEST_F( AppClientSocketSessionTests, AClientQueryKeepsItsExecuter ){
		Process( clientQuery(9) );
		ASSERT_EQ( Executers().size(), 1u );
		EXPECT_EQ( Executers().front(), Jde::UserPK{9} );
	}

	//The answer comes after the socket has gone, the fixture's reference standing in for its read loop's.
	TEST_F( AppClientSocketSessionTests, AQueryHoldsTheSessionItAnswersOn ){
		function<void()> answer;
		_client->Answer = &answer;
		Process( clientQuery(9) );
		ASSERT_TRUE( answer );
		wp<AppClientSocketSession> session = _session;
		_session = nullptr;
		answer();
		EXPECT_TRUE( WaitUntil([&]{ return session.expired(); }) );
	}
}