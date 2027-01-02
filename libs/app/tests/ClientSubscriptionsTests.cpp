//The registry app-review2 #15 turns on: what the process asked to be subscribed to, as opposed to what the current
//socket happens to be carrying.  A close drops the second - server-side subscriptions really do die with the socket - so
//the first has to outlive it or a reconnect has nothing to put back.  Since M1 the second lives on the session that owns
//it (AppClientSocketSession::ListenRemote/ClearSubscriptions), which is what the session-scoped cases below pin.
//Replay()'s re-issue needs a live session, so it is not driven here; what is, is the bookkeeping it reads and which client's requests it picks.
#include <gtest/gtest.h>
#include <jde/fwk/process/execution.h>
#include <jde/ql/types/Subscription.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/app/client/clientSubscriptions.h>
#include <jde/app/client/AppClientSocketSession.h>
#include <jde/app/client/IAppClient.h>
#include "helpers.h"//table(): TableQL has no default ctor.
#include <thread>

#define let const auto

namespace Jde::App::Tests{

	struct Listener final : QL::IListener{
		Listener( str name )ι:IListener{name}{}
		α OnChange( const jvalue&, QL::SubscriptionId )ε->void override{ ++Changes; }
		atomic<uint> Changes{};
	};

	struct ClientSubscriptionsTests : ::testing::Test{
	protected:
		//_requests is a file-global, so each test starts by emptying it of whatever the last one left.
		α SetUp()->void override{ Client::Subscriptions::Clear(); _a = ms<Listener>("a"); _b = ms<Listener>("b"); }
		α TearDown()->void override{ Client::Subscriptions::Clear(); }
		α Remember( sp<Listener> listener, sv query )ι->void{
			Client::Subscriptions::Remember( nullptr, string{query}, jobject{{"id", 1}}, move(listener) );
		}
		α Queries()ι->vector<string>{
			vector<string> y;
			for( let& r : Client::Subscriptions::Remembered() )
				y.push_back( r.Query );
			return y;
		}
		//A socket-less session is enough for the subscription map: it needs an executor and an empty ssl context to construct.
		α NewSession()ι->sp<Client::AppClientSocketSession>{ return ms<Client::AppClientSocketSession>( Executor(), optional<ssl::context>{}, nullptr, nullptr ); }
		Ω subscription( QL::SubscriptionId id )ε->QL::Subscription{
			QL::Subscription sub{ "tests", QL::EMutationQL::Create, table("tests") };
			sub.Id = id;
			return sub;
		}
		sp<Listener> _a, _b;
	};

	//Each client's are its own:  a session-less client fails each request inside the replay, after the count.
	TEST_F( ClientSubscriptionsTests, ReplayCarriesOnlyItsOwnClients ){
		auto a = ms<Client::IAppClient>(); auto b = ms<Client::IAppClient>();
		Client::Subscriptions::Remember( a.get(), "subscription A{ a{id} }", jobject{}, _a );
		Client::Subscriptions::Remember( a.get(), "subscription B{ b{id} }", jobject{}, _b );
		Client::Subscriptions::Remember( b.get(), "subscription C{ c{id} }", jobject{}, _a );
		bool ran{};
		EXPECT_EQ( Client::Subscriptions::Replay(a, [&]{ ran=true; }), 2u );
		EXPECT_TRUE( ran ) << "told when the replay was answered";
		EXPECT_EQ( Client::Subscriptions::Replay(b), 1u );
		ran = false;
		EXPECT_EQ( Client::Subscriptions::Replay(ms<Client::IAppClient>(), [&]{ ran=true; }), 0u );
		EXPECT_TRUE( ran ) << "a client whose every request was refused and dropped has the reconnect's reload alone";
	}
	//app-review4 #4:  a session that died mid-replay counted as the server refusing, so three in a row dropped the access and calendar
	//subscriptions for the life of the process.
	TEST_F( ClientSubscriptionsTests, ALostSessionIsNoRefusal ){
		struct ConnectedClient final : Client::IAppClient{ α Connected()Ι->bool override{ return true; } };//its Subscribe fails all the same, as one the server refused.
		auto lost = ms<Client::IAppClient>(); auto refused = ms<ConnectedClient>();
		Client::Subscriptions::Remember( lost.get(), "subscription A{ a{id} }", jobject{}, _a );
		Client::Subscriptions::Remember( refused.get(), "subscription B{ b{id} }", jobject{}, _a );
		for( uint i=0; i<5; ++i ){
			EXPECT_EQ( Client::Subscriptions::Replay(lost), 1u ) << i;
			EXPECT_EQ( Client::Subscriptions::Replay(refused), i<3 ? 1u : 0u ) << i;
		}
		let remembered = Client::Subscriptions::Remembered();
		ASSERT_EQ( remembered.size(), 1u );
		EXPECT_EQ( remembered.front().Client, lost.get() );
		EXPECT_EQ( remembered.front().Failures, 0u );
	}
	//The same listener, text and variables from two clients are two requests, so each is replayed, and dropped, by itself.
	TEST_F( ClientSubscriptionsTests, ARequestIsPerClient ){
		auto a = ms<Client::IAppClient>(); auto b = ms<Client::IAppClient>();
		Client::Subscriptions::Remember( a.get(), "subscription A{ a{id} }", jobject{}, _a );
		Client::Subscriptions::Remember( b.get(), "subscription A{ a{id} }", jobject{}, _a );
		auto remembered = Client::Subscriptions::Remembered();
		ASSERT_EQ( remembered.size(), 2u );
		bool dropped{};
		for( uint i=0; i<10 && !dropped; ++i )
			dropped = Client::Subscriptions::NoteReplayFailure( remembered[0] );
		ASSERT_TRUE( dropped );
		remembered = Client::Subscriptions::Remembered();
		ASSERT_EQ( remembered.size(), 1u );
		EXPECT_EQ( remembered[0].Client, b.get() );
	}

	TEST_F( ClientSubscriptionsTests, RemembersPerRequest ){
		Remember( _a, "subscription A{ a{id} }" );
		Remember( _b, "subscription B{ b{id} }" );
		EXPECT_EQ( Queries().size(), 2u );
	}

	//The reason a replay is safe to run repeatedly: it re-issues the same query, and its ack must find the entry
	//rather than add a second one - which would then be replayed twice, and deliver every event twice.
	TEST_F( ClientSubscriptionsTests, ReplayingAddsNoSecondRequest ){
		Remember( _a, "subscription A{ a{id} }" );
		Remember( _a, "subscription A{ a{id} }" );//a new session's ack.
		EXPECT_EQ( Client::Subscriptions::Remembered().size(), 1u ) << "a replayed request was recorded twice";
	}

	//Same query text, different listener, is a different subscription - both have to come back.
	TEST_F( ClientSubscriptionsTests, SameQueryDifferentListenersAreDistinct ){
		Remember( _a, "subscription A{ a{id} }" );
		Remember( _b, "subscription A{ a{id} }" );
		EXPECT_EQ( Client::Subscriptions::Remembered().size(), 2u );
	}

	//#15's core invariant: a close is about the live socket's ids, not about what was asked for.
	TEST_F( ClientSubscriptionsTests, ClearDoesNotForgetRequests ){
		Remember( _a, "subscription A{ a{id} }" );
		auto session = NewSession();
		session->ListenRemote( _a, subscription(4242) );
		session->ClearSubscriptions();//what CloseTasks does on every socket close.
		session->OnSubscription( jobject{{"x",1}}, 4242 );
		EXPECT_EQ( _a->Changes.load(), 0u ) << "the close left the socket's subscription";
		EXPECT_EQ( Client::Subscriptions::Remembered().size(), 1u ) << "the close dropped the request, so a reconnect has nothing to replay";
	}

	TEST_F( ClientSubscriptionsTests, ASecondSessionsCloseLeavesTheLiveSessionsSubscriptions ){
		auto live = NewSession();
		live->ListenRemote( _a, subscription(4242) );
		NewSession()->ClearSubscriptions();
		live->OnSubscription( jobject{{"x",1}}, 4242 );
		EXPECT_EQ( _a->Changes.load(), 1u ) << "another session's close emptied this one's subscription map";
	}

	//...and the same isolation the other way: two sessions minting the same id are two different subscriptions (C6 - client and
	//server mint into one id space from independent counters).
	TEST_F( ClientSubscriptionsTests, SessionsDoNotShareAnIdSpace ){
		auto first = NewSession(); auto second = NewSession();
		first->ListenRemote( _a, subscription(7) );
		second->ListenRemote( _b, subscription(7) );
		first->OnSubscription( jobject{{"x",1}}, 7 );
		EXPECT_EQ( _a->Changes.load(), 1u );
		EXPECT_EQ( _b->Changes.load(), 0u ) << "a push on one session reached the other session's listener";
	}

	//M8: OnSubscription (and OnTraces, since removed) invoked their listeners while holding the shared_lock, so a listener that closes
	//the session in response to an event re-entered ClearSubscriptions - which takes the same mutex exclusively - and hung.
	//The re-entrant call runs on another thread, not this one, for two reasons: a same-thread relock of a shared_mutex is
	//UB rather than a guaranteed hang, and this way a regression fails on the deadline instead of wedging the suite.
	//T3: what is asserted is SawClear, taken here inside the callback, not Cleared read after the call returns.
	//Under the regression the detached thread is blocked on the lock for the whole of the spin below and is released the
	//instant OnSubscription returns - the same instant the assert would run - so reading it out there is a race the test
	//can lose, and losing it reports green.  Read from inside, the deadline is the answer and nothing races it.
	struct ClearingListener final : QL::IListener{
		ClearingListener()ι:IListener{"clears-on-change"}{}
		α OnChange( const jvalue&, QL::SubscriptionId )ε->void override{
			std::thread{ [this]{
				Session->ClearSubscriptions();
				Cleared = true;//last touch of `this` - the test waits for it before letting the listener go.
			} }.detach();
			for( uint i=0; i<200 && !Cleared; ++i )
				std::this_thread::sleep_for( 10ms );
			SawClear = Cleared.load();
		}
		sp<Client::AppClientSocketSession> Session;//the session carrying the id - the map is per socket since M1.
		atomic<bool> Cleared{};
		atomic<bool> SawClear{};//Cleared as of the end of the callback, which is what the invariant is about.
	};

	TEST_F( ClientSubscriptionsTests, AListenerMayClearFromItsOwnCallback ){
		auto session = NewSession();
		auto listener = ms<ClearingListener>();
		listener->Session = session;
		session->ListenRemote( listener, subscription(4242) );
		session->OnSubscription( jobject{{"x",1}}, 4242 );
		EXPECT_TRUE( listener->SawClear.load() ) << "the callback ran with _subsMutex held, so the clear could not take it";
		//T3: and the thread's store is its last touch of the listener, so it has to land while the listener is still held.
		//On the passing path it already has - the spin only ends when it does.  On the failing one the thread is unblocked
		//by the return above and finishes here, instead of writing through a listener the end of this test has freed.
		for( let expiration = steady_clock::now()+std::chrono::seconds{5}; !listener->Cleared && steady_clock::now()<expiration; )
			std::this_thread::sleep_for( std::chrono::milliseconds{1} );
	}

	//L5: a request the server refuses on replay was re-issued on every reconnect forever, one WARN at a time.  The header's "must
	//not be replayed forever" only ever covered the *initial* request.
	TEST_F( ClientSubscriptionsTests, ARefusedReplayIsDroppedEventually ){
		Remember( _a, "subscription A{ a{id} }" );
		let request = [&]{ return Client::Subscriptions::Remembered().front(); };
		EXPECT_FALSE( Client::Subscriptions::NoteReplayFailure(request()) ) << "dropped on the first refusal";
		EXPECT_FALSE( Client::Subscriptions::NoteReplayFailure(request()) );
		EXPECT_TRUE( Client::Subscriptions::NoteReplayFailure(request()) ) << "still being replayed after three refusals";
		EXPECT_TRUE( Client::Subscriptions::Remembered().empty() );
	}

	//...and the count is consecutive, not cumulative: Remember runs on the ack, so a replay the server accepts starts it over.
	TEST_F( ClientSubscriptionsTests, AnAcceptedReplayResetsTheFailureCount ){
		Remember( _a, "subscription A{ a{id} }" );
		let request = [&]{ return Client::Subscriptions::Remembered().front(); };
		Client::Subscriptions::NoteReplayFailure( request() );
		Client::Subscriptions::NoteReplayFailure( request() );
		Remember( _a, "subscription A{ a{id} }" );//the ack of a replay that worked.
		EXPECT_EQ( Client::Subscriptions::Remembered().front().Failures, 0u );
		EXPECT_FALSE( Client::Subscriptions::NoteReplayFailure(request()) );
		EXPECT_FALSE( Client::Subscriptions::NoteReplayFailure(request()) ) << "the count carried over from before the accepted replay";
		EXPECT_FALSE( Client::Subscriptions::Remembered().empty() );
	}
}