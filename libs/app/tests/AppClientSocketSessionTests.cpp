//app-review3 #1:  the AppServer forwards any socket's bytes to a gateway, and the gateway used to run the kClientQuery inside
//them as whatever executer_pk the payload named - UserPK::System included, which Authorize grants ERights::All.  The identity a
//forwarded transmission runs under must come from the envelope the AppServer stamped, and nesting must be bounded (C9).
//No socket is involved:  the session is constructed with an executor and an empty ssl context, and ProcessTransmission is driven
//directly through the TESTS seam.
#include <gtest/gtest.h>
#include <jde/fwk/io/protobuf.h>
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
		//What ForwardExecutionAwait writes for a kForwardExecutionAnonymous:  `levels` bytes-in-bytes envelopes with no identity.
		Ω anonymousEnvelopes( Trans inner, uint levels )ι->Trans{
			for( uint i=0; i<levels; ++i ){
				Trans outer;
				outer.add_messages()->set_execute_anonymous( Protobuf::ToString(inner) );
				inner = move( outer );
			}
			return inner;
		}
		//...and for a kForwardExecution:  one envelope naming the user the AppServer authenticated.
		Ω envelope( Trans inner, uint32 userPK )ι->Trans{
			Trans outer;
			auto& e = *outer.add_messages()->mutable_execute();
			e.set_user_pk( userPK );
			*e.mutable_transmission() = Protobuf::ToString( inner );
			return outer;
		}
		//ClientQuery is eager (suspend_never), so _appClient->ClientQuery has already been called when this returns.
		α Process( Trans t )ι->void{ _session->ProcessTransmissionTest( move(t), nullopt, nullopt, 0 ); }
		α Executers()Ι->const vector<Jde::UserPK>&{ return _client->Executers; }

		sp<RecordingAppClient> _client;
		sp<AppClientSocketSession> _session;
	};

	//The AppServer's to say:  a transmission it forwards is a client's bytes, which could name anyone's session.
	TEST_F( AppClientSocketSessionTests, OnlyTheAppServerEndsSessions ){
		let ended = []{ return FromServer::SessionsEnded( {4, 5} ); };
		Process( envelope(ended(), 9) );
		Process( anonymousEnvelopes(ended(), 1) );
		EXPECT_TRUE( _client->Ended.empty() );
		Process( ended() );
		EXPECT_EQ( _client->Ended, (flat_set<SessionPK>{4, 5}) );
	}

	//Depth 0 is the AppServer speaking on this socket - QueryClient's executer is the user it is acting for, and it still stands.
	TEST_F( AppClientSocketSessionTests, ADirectClientQueryKeepsItsExecuter ){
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

	//The attack:  no login at the AppServer, kForwardExecutionAnonymous, executer_pk=System in the payload.
	TEST_F( AppClientSocketSessionTests, AForwardedQueryMayNotNameAnExecuter ){
		Process( anonymousEnvelopes(clientQuery(Jde::UserPK::System), 1) );
		EXPECT_TRUE( Executers().empty() ) << "a forwarded payload named its own executer";
	}

	TEST_F( AppClientSocketSessionTests, AForwardedAnonymousQueryRunsAnonymous ){
		Process( anonymousEnvelopes(clientQuery(0), 1) );
		ASSERT_EQ( Executers().size(), 1u );
		EXPECT_EQ( Executers().front(), Jde::UserPK{0} );
	}

	//kForwardExecution: the AppServer stamped user 7 on the envelope, so 7 is what the payload runs as.
	TEST_F( AppClientSocketSessionTests, AForwardedQueryRunsAsTheEnvelopesUser ){
		Process( envelope(clientQuery(0), 7) );
		ASSERT_EQ( Executers().size(), 1u );
		EXPECT_EQ( Executers().front(), Jde::UserPK{7} );
	}

	//Identity may only narrow:  a nested kExecute is part of the forwarded payload, so its user_pk is the caller's to choose.
	TEST_F( AppClientSocketSessionTests, ANestedExecuteCannotWidenTheIdentity ){
		Process( anonymousEnvelopes(envelope(clientQuery(0), Jde::UserPK::System), 1) );
		ASSERT_EQ( Executers().size(), 1u );
		EXPECT_EQ( Executers().front(), Jde::UserPK{0} ) << "a nested Execute raised the identity the envelope set";
	}

	//_maxExecuteDepth==4:  four envelopes still reach the innermost message, five do not - without the cap a payload nested a few
	//thousand deep overflows the stack, since each level is a fresh Deserialize protobuf's own recursion guard never sees.
	TEST_F( AppClientSocketSessionTests, ExecuteDepthAtCapIsProcessed ){
		Process( anonymousEnvelopes(clientQuery(0), 4) );
		EXPECT_EQ( Executers().size(), 1u );
	}
	TEST_F( AppClientSocketSessionTests, ExecuteDepthOverCapIsRefused ){
		Process( anonymousEnvelopes(clientQuery(0), 5) );
		EXPECT_TRUE( Executers().empty() );
	}
}