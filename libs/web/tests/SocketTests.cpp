#include <absl/synchronization/mutex.h>
#include <jde/fwk/chrono.h>
#include <jde/fwk/utils/mathUtils.h>
#include <jde/fwk/utils/Stopwatch.h>
#include <jde/fwk/process/execution.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/crypto/issue.h>
#include <jde/web/Jwt.h>
#include <jde/web/client/ClientSsl.h>
#include <jde/web/client/http/ClientHttpAwait.h>
#include <jde/web/client/http/ClientHttpResException.h>
#include <jde/web/client/socket/ClientSocketAwait.h>
#include <jde/web/server/IHttpRequestAwait.h>
#include <jde/web/server/Web.FromServer.h>
#include <jde/ql/ql.h>
#include <jde/tests/Capture.h>
#include <jde/tests/WaitUntil.h>
#include "../server/ServerImpl.h"
#include "mocks/ServerSocketSession.h"//before the test's proto, whose Web::Proto hides Jde::Proto from IWebsocketSession.h.
#include "mocks/ClientSocketSession.h"
#include "mocks/ServerMock.h"

#define let const auto
namespace Jde::Web{
	constexpr ELogTags _tags{ ELogTags::Test };
	using Client::ClientSocketAwait;
	using Client::ClientHttpAwait;
	using Client::ClientHttpRes;

	using Mock::Host; using Mock::Port;

	struct SocketTests : ::testing::Test{
	protected:
		SocketTests():_pRequestHandler(ms<Mock::RequestHandler>(jobject{})) {}
		~SocketTests() override{}

		Ω SetUpTestCase()->void;
		α SetUp()->void override;
		α TearDown()->void override;
		Ω TearDownTestCase()->void;

		sp<Server::IRequestHandler> _pRequestHandler;
	};

	sp<Mock::ClientSocketSession> _clientSession{};
	SessionPK _sessionId;
	α SocketTests::SetUpTestCase()->void{
		Stopwatch _{ "SocketTests::SetUpTestCase", ELogTags::Test };
		Mock::Start( Settings::AsObject("/http") );
	}
	α SocketTests::TearDownTestCase()->void{
		Stopwatch _{ "SocketTests::TearDownTestCase", ELogTags::Test };
		Mock::Stop();
	}

	α SocketTests::SetUp()->void{
		Logging::ClearMemory();
	}
	//A flag awaited under the mutex, not a bare notify_one: a completion that lands before Wait() blocks is otherwise lost and the
	//test hangs instead of the code.  That happens whenever a close or a request finishes synchronously - which C3 and C6 both
	//made routine.
	absl::Mutex _mutex;
	bool _notified ABSL_GUARDED_BY(_mutex){};
	α Notify()ι{
		ul _{ _mutex };
		_notified = true;
	}
	α Close()ι->VoidTask{
		co_await _clientSession->Close( true, SRCE_CUR );
		Notify();
	}

	α Wait()ι{
		ul _{ _mutex };
		_mutex.Await( absl::Condition(&_notified) );
		_notified = false;
	}

	α SocketTests::TearDown()->void{
		if( _clientSession ){
			Close();
			Wait();
			TRACE( "_clientSession.use_count()={}", _clientSession.use_count() );
			//ASSERT( _clientSession.use_count()==1 );
			_clientSession = nullptr;
			TRACE( "_clientSession.use_count()={}", _clientSession.use_count() );
		}
		_sessionId = 0;
	}

	static up<Exception> _exception;
	Ω connect()->SessionPK{
		return BlockAwait<ClientSocketAwait<SessionPK>,SessionPK>( _clientSession->Connect( _sessionId ) );
	}
	Ω loginJwt()->string{
		Crypto::CryptoSettings settings{ "http/ssl" };//the client signs the jwt with its own key pair - the server's 'web.tests' identity is not the caller's.
		if( !fs::exists(settings.PrivateKey.Path) || !fs::exists(settings.PublicKey.Path) ){//first run on a machine; no certificate needed, the mock '/login' verifies the signature against the jwt's key.
			settings.CreateDirs();
			Crypto::CreateKey( settings, SRCE_CUR );
		}
		auto publicKey = Crypto::ReadPublicKey( settings.PublicKey.Path );
		Web::Jwt jwt{ move(publicKey), {0}, "testUser", "testUserCallSign", 0, "127.0.0.1", Clock::now()+1h, {}/*description*/, settings.PrivateKey };
		return jwt.Payload();
	}
	Ω postLogin( string jwt )->ClientHttpRes{
		return BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/login", serialize(jobject{{"jwt", move(jwt)}}), Port} );
	}
	Ω login()->void{
		if( _sessionId )
			return;
		let res = postLogin( loginJwt() );
		_sessionId = *Str::TryTo<SessionPK,16>( res[http::field::authorization] );
		INFO( "({:x})Loggin Complete.", _sessionId );
	}
	Ω connectSocket( optional<ssl::context> ctx=nullopt )->void{
		_clientSession = ms<Mock::ClientSocketSession>( Executor(), ctx );
		BlockAwait( _clientSession->RunSession( Host, Port ) );
		connect();
	}
	Ω createSession( optional<ssl::context> ctx=nullopt )->void{
		login();
		connectSocket( move(ctx) );
	}
	TEST_F( SocketTests, ALoginThatDoesNotVerifyIsRefused ){
		auto jwt = loginJwt();
		auto& signature = jwt[jwt.rfind('.')+1];
		signature = signature=='A' ? 'B' : 'A';
		try{
			let res = postLogin( move(jwt) );
			FAIL() << "expected unauthorized, got " << (uint32)res.Status();
		}
		catch( const Client::ClientHttpResException& e ){
			EXPECT_EQ( http::status::unauthorized, e.Status() );
		}
	}

	TEST_F( SocketTests, CreatePlain ){
		Stopwatch sw{ "WebTests::CreatePlain", ELogTags::Test };
		createSession();
		ASSERT_EQ( _sessionId, _clientSession->SessionId() );
	}

	TEST_F( SocketTests, CreateSsl ){
		std::this_thread::sleep_for( 1s );
		TRACET( ELogTags::Test, "WebTests::CreateSsl" );
		Stopwatch sw{ "WebTests::CreateSsl", ELogTags::Test };
		createSession( Client::Ssl::MakeContext() );
		ASSERT_EQ( _sessionId, _clientSession->SessionId() );
	}

	//A raw session id is only a credential from the endpoint it was minted for.  Resuming it from a different address must be
	//denied - otherwise a guessed or leaked id is a full account takeover (appserver-review2 #3, Sessions.cpp UpdateExpiration).
	//Driven through the Sessions API rather than the socket because both ends of a localhost socket share 127.0.0.1.
	TEST_F( SocketTests, SessionEndpointBinding ){
		using Server::SessionInfo; using UpsertAwait = Server::Sessions::UpsertAwait;
		let info = Mock::WebSessions()->Add( Jde::UserPK{7}, "10.9.9.1", true );//session bound to 10.9.9.1.
		let id = Ƒ("{:x}", info->SessionId);
		let resume = []( str authorization, str endpoint )->sp<SessionInfo> {
			return BlockAwait<UpsertAwait,sp<SessionInfo>>( UpsertAwait{ Mock::WebSessions(), authorization, endpoint, true, nullptr } );
		};
		EXPECT_THROW( resume(id, "10.9.9.2"), Exception ) << "a session id must not resume from a different endpoint";
		let same = resume( id, "10.9.9.1" );
		ASSERT_TRUE( same ) << "the minting endpoint must still resume the session";
		EXPECT_EQ( info->SessionId, same->SessionId );
		Mock::WebSessions()->Remove( info->SessionId );
	}

	//sessions{lastUpdate} reported the mint time:  both paths that slide Expiration left LastServerUpdate behind (web-refactor B5).
	TEST_F( SocketTests, SessionLastUpdateSlides ){
		using Server::SessionInfo; using UpsertAwait = Server::Sessions::UpsertAwait;
		let info = Mock::WebSessions()->Add( Jde::UserPK{7}, "10.9.9.4", true );
		let minted = info->LastServerUpdate.load();
		std::this_thread::sleep_for( 2ms );
		BlockAwait<UpsertAwait,sp<SessionInfo>>( UpsertAwait{Mock::WebSessions(), Ƒ("{:x}", info->SessionId), "10.9.9.4", true, nullptr} );
		let resumed = info->LastServerUpdate.load();
		EXPECT_GT( resumed, minted ) << "a resume (UpdateExpiration) must move it";
		std::this_thread::sleep_for( 2ms );
		Mock::WebSessions()->Extend( info->SessionId );
		EXPECT_GT( info->LastServerUpdate.load(), resumed ) << "an Extend must move it";
		Mock::WebSessions()->Remove( info->SessionId );
	}

	//web-review3 #10: FromSessionId's catch treated every SessionInfoAwait failure as "anonymous user" and cached it under the
	//caller's real session id, so an AppServer restart or its 60s request-deadline close - hit while a logged-in user was on the
	//gateway - turned that user anonymous for RestSessionTimeout, with UpdateExpiration refreshing the entry instead of ever
	//asking again.  Only a negative answer may be cached.
	TEST_F( SocketTests, TransportFailureNotCachedAsAnonymous ){
		using Server::SessionInfo; using UpsertAwait = Server::Sessions::UpsertAwait;
		let resume = []( SessionPK id, EHttpStatus status )->sp<SessionInfo> {
			return BlockAwait<UpsertAwait,sp<SessionInfo>>( UpsertAwait{ Mock::WebSessions(), Ƒ("{:x}", id), "10.9.9.3", true, Mock::FailingAppClient(status) } );
		};
		constexpr SessionPK transportId{ 0x7A11 };
		EXPECT_THROW( resume(transportId, EHttpStatus::InternalServerError), Exception ) << "'could not ask' must surface, not answer anonymous";
		EXPECT_FALSE( Mock::WebSessions()->Find(transportId) ) << "a transport failure must not seed _sessions - the entry would then answer from cache without ever asking again";

		constexpr SessionPK missingId{ 0x7A12 };
		let anon = resume( missingId, EHttpStatus::NotFound );//'no such session' - the case the anonymous cache is actually for.
		ASSERT_TRUE( anon ) << "a negative answer still resolves to an anonymous session";
		EXPECT_EQ( Jde::UserPK{0}, anon->UserPK );
		EXPECT_TRUE( Mock::WebSessions()->Find(missingId) ) << "and it is cached, so a repeated dead id does not re-ask every request";
		Mock::WebSessions()->Remove( missingId );
	}

	//The other half of the guard above (web-review3 #4).  UpdateExpiration only covers what is already in _sessions; when it denies
	//or misses, FromSessionId falls back to the 3rd party, which answers a bare Find with no endpoint check of its own.  Taking that
	//answer and rebinding UserEndpoint to the requester turned a sniffed id into a takeover, and cached it locally so every later
	//request hit the rebound entry.  Uses a non-local IApp - Mock::AppClient()'s IsLocal() short-circuits the fallback entirely.
	TEST_F( SocketTests, SessionEndpointBindingViaAppServer ){
		using Server::SessionInfo; using UpsertAwait = Server::Sessions::UpsertAwait;
		constexpr SessionPK sessionId{ 0x519E };//not in _sessions - the attacker's id is one the gateway has never seen.
		let id = Ƒ( "{:x}", sessionId );
		let resume = []( str authorization, str endpoint, str mintedAt )->sp<SessionInfo> {
			return BlockAwait<UpsertAwait,sp<SessionInfo>>( UpsertAwait{ Mock::WebSessions(), authorization, endpoint, true, Mock::ForeignAppClient(string{mintedAt})} );
		};
		EXPECT_THROW( resume(id, "10.9.9.2", "10.9.9.1"), Exception ) << "a 3rd party answer for another address must not be accepted";
		EXPECT_FALSE( Mock::WebSessions()->Find(sessionId) ) << "a denied id must not be cached locally";

		let same = resume( id, "10.9.9.1", "10.9.9.1" );
		ASSERT_TRUE( same ) << "the minting endpoint must still resume through the fallback";
		EXPECT_EQ( sessionId, same->SessionId );
		EXPECT_EQ( Jde::UserPK{7}, same->UserPK ) << "the accepted answer carries the 3rd party's user";
		Mock::WebSessions()->Remove( sessionId );
	}

	//pre-auth-pass.md #4:  the gateway's copy lapsed, it asked the AppServer, and whatever the answer - live, expired or NotFound -
	//the upsert slid the lapsed copy, user and all, a full timeout.  An expired answer is no session, and a lapsed copy is replaced.
	TEST_F( SocketTests, ALapsedCopyIsNotRevived ){
		using Server::SessionInfo; using UpsertAwait = Server::Sessions::UpsertAwait;
		const string endpoint{ "10.9.9.5" };
		let resume = [&]( SessionPK id, sp<ISessionAuthority> appServer ){ return BlockAwait<UpsertAwait,sp<SessionInfo>>( UpsertAwait{Mock::WebSessions(), Ƒ("{:x}", id), endpoint, false, move(appServer)} ); };
		//UpdateExpiration trims lapsed sessions at most once per /http/timeout, 3 s here, and a trim would take the copy before the
		//upsert sees it:  start just after one.
		let live = Mock::WebSessions()->Add( Jde::UserPK{9}, string{endpoint}, false );
		optional<steady_clock::time_point> trimmed;
		for( let deadline = steady_clock::now()+5s; !trimmed && steady_clock::now()<deadline; std::this_thread::sleep_for(100ms) ){
			let marker = Mock::WebSessions()->Add( Jde::UserPK{9}, string{endpoint}, false );
			marker->Expiration = steady_clock::now()-1min;
			resume( live->SessionId, nullptr );
			if( !Mock::WebSessions()->Find(marker->SessionId) )
				trimmed = steady_clock::now();
			Mock::WebSessions()->Remove( marker->SessionId );
		}
		Mock::WebSessions()->Remove( live->SessionId );
		ASSERT_TRUE( trimmed ) << "no trim in 5 s";
		//the copy, user 9, lapsed;  the AppServer's answer for it;  then what the next request finds.
		let ask = [&]( sp<ISessionAuthority> appServer )->std::pair<sp<SessionInfo>,sp<SessionInfo>> {
			let copy = Mock::WebSessions()->Add( Jde::UserPK{9}, string{endpoint}, false );
			copy->Expiration = steady_clock::now()-1min;
			let answered = resume( copy->SessionId, move(appServer) );
			let held = Mock::WebSessions()->Find( copy->SessionId );
			Mock::WebSessions()->Remove( copy->SessionId );
			return { answered, held };
		};
		let expired = ask( Mock::ForeignAppClient(endpoint, Jde::UserPK{9}, -1min) );
		let notFound = ask( Mock::FailingAppClient(EHttpStatus::NotFound) );
		let alive = ask( Mock::ForeignAppClient(endpoint, Jde::UserPK{7}) );
		ASSERT_LT( steady_clock::now()-*trimmed, 3s ) << "inconclusive:  a trim may have taken the copies";
		ASSERT_TRUE( expired.first && expired.second );
		EXPECT_EQ( Jde::UserPK{0}, expired.first->UserPK ) << "an expired answer ran as its user";
		EXPECT_EQ( Jde::UserPK{0}, expired.second->UserPK ) << "and the lapsed copy came back";
		ASSERT_TRUE( notFound.first && notFound.second );
		EXPECT_EQ( Jde::UserPK{0}, notFound.second->UserPK ) << "NotFound, and the lapsed copy came back";
		ASSERT_TRUE( alive.first && alive.second );
		EXPECT_EQ( alive.second, alive.first ) << "a live answer slid the lapsed copy instead of replacing it";
	}

	Ω resume( const sp<Server::Sessions>& sessions, SessionPK id, bool socket, sp<ISessionAuthority> appServer )ε->sp<Server::SessionInfo>{
		using UpsertAwait = Server::Sessions::UpsertAwait;
		return BlockAwait<UpsertAwait,sp<Server::SessionInfo>>( UpsertAwait{sessions, Ƒ("{:x}", id), "10.9.9.6", socket, move(appServer)} );
	}
	//web-review4 #8:  a caller's `Authorization: 0` was cached as an anonymous session, 0 also being what a socket with no session
	//answered to SessionId(), so its logout closed every such socket.
	TEST_F( SocketTests, ZeroIsNoSession ){
		let sessions = Mock::WebSessions();
		EXPECT_THROW( resume(sessions, 0, false, Mock::FailingAppClient(EHttpStatus::NotFound)), Exception );
		EXPECT_FALSE( sessions->Find(0) );

		optional<ssl::context> plain;
		_clientSession = ms<Mock::ClientSocketSession>( Executor(), plain );
		BlockAwait( _clientSession->RunSession(Host, Port) );//adopts no session.
		EXPECT_EQ( "still here", (BlockAwait<ClientSocketAwait<string>,string>(_clientSession->Echo("still here"))) );
		sessions->Remove( 0 );
		EXPECT_EQ( "and now", (BlockAwait<ClientSocketAwait<string>,string>(_clientSession->Echo("and now"))) ) << "a logout naming no session closed a socket that had none";
	}

	//web-review4 #9:  a copy of another server's session was slid by each use and never asked about again, so one ended there - a
	//logout, a purge - went on here for as long as it was used.
	struct SessionCopyTests : SocketTests{
	protected:
		static constexpr SessionPK Id{ 0x7A20 };
		static constexpr Jde::UserPK User{ 7 };
		α SetUp()->void override{
			SocketTests::SetUp();
			_sessions->OnEnded( [this]( let& ids ){
				lg _{ _endedMutex };
				_ended.insert( _ended.end(), ids.begin(), ids.end() );
			} );
		}
		α Ended()ι->vector<SessionPK>{ lg _{ _endedMutex }; return _ended; }
		//a copy the server is due to be asked about.
		α Copy( bool socket=false )ε->sp<Server::SessionInfo>{
			_ttl = 10ms;//the next ask is due after half of it.
			auto y = resume( _sessions, Id, socket, _server );
			_ttl = 1h;
			y->Expiration = steady_clock::now()+1h;
			std::this_thread::sleep_for( 10ms );
			return y;
		}
		const sp<Server::Sessions> _sessions{ ms<Server::Sessions>() };
		atomic<uint> _asks{}; atomic<bool> _askedWithSocket{};
		atomic<steady_clock::duration> _ttl{ 1h };
		atomic<UserPK::Type> _user{ User.Value };
		atomic<EHttpStatus> _refusal{ EHttpStatus::None };
		const sp<ISessionAuthority> _server{ Mock::AppServer( [this]( SessionPK id, bool hasSocket ){
			++_asks;
			_askedWithSocket = hasSocket;
			if( _refusal!=EHttpStatus::None )
				throw Exception{ "refused", ExceptionArgs{_refusal.load()} };
			return Server::ToProto( Server::SessionInfo{id, steady_clock::now()+_ttl.load(), Jde::UserPK{_user}, "10.9.9.6", hasSocket} );
		} ) };
	private:
		vector<SessionPK> _ended; mutex _endedMutex;
	};
	TEST_F( SessionCopyTests, ALiveAnswerKeepsIt ){
		let copy = Copy();
		EXPECT_EQ( 1u, _asks );
		EXPECT_EQ( copy, resume(_sessions, Id, false, _server) );
		EXPECT_EQ( 2u, _asks ) << "due, and not asked";
		EXPECT_EQ( copy, resume(_sessions, Id, false, _server) );
		EXPECT_EQ( 2u, _asks ) << "asked on each request";
		EXPECT_TRUE( Ended().empty() );
	}
	TEST_F( SessionCopyTests, OneEndedThereEndsHere ){
		Copy();
		_refusal = EHttpStatus::NotFound;
		EXPECT_THROW( resume(_sessions, Id, false, _server), Exception ) << "the request that found out ran as its user";
		EXPECT_FALSE( _sessions->Find(Id) );
		EXPECT_EQ( vector<SessionPK>{Id}, Ended() );
		let next = resume( _sessions, Id, false, _server );
		ASSERT_TRUE( next );
		EXPECT_FALSE( next->UserPK ) << "a dead id is nobody's";
	}
	TEST_F( SessionCopyTests, NotBeingAbleToAskKeepsIt ){
		let copy = Copy();
		_refusal = EHttpStatus::InternalServerError;
		EXPECT_EQ( copy, resume(_sessions, Id, false, _server) ) << "an AppServer that is down signed its user out";
		EXPECT_EQ( User, copy->UserPK );
		EXPECT_EQ( 2u, _asks );
		resume( _sessions, Id, false, _server );
		EXPECT_EQ( 2u, _asks ) << "and is asked again on each request";
	}
	TEST_F( SessionCopyTests, AnotherUsersIsNotIt ){
		Copy();
		_user = 8;
		EXPECT_THROW( resume(_sessions, Id, false, _server), Exception );
		EXPECT_EQ( vector<SessionPK>{Id}, Ended() );
		EXPECT_EQ( Jde::UserPK{8}, resume(_sessions, Id, false, _server)->UserPK );
	}
	//a socket's messages don't wait for the answer:  it ends the session, which closes the socket.
	TEST_F( SessionCopyTests, ASocketsUseAsks ){
		let copy = Copy( true );
		EXPECT_TRUE( _sessions->Use(copy) );
		EXPECT_TRUE( WaitUntil([&]{ return _asks==2; }, 5s) );
		EXPECT_TRUE( _askedWithSocket );
		_sessions->Remove( Id );
		let other = Copy( true );
		EXPECT_FALSE( _sessions->Use(copy) ) << "the id is another session's now";
		_refusal = EHttpStatus::NotFound;
		EXPECT_TRUE( _sessions->Use(other) );
		EXPECT_TRUE( WaitUntil([&]{ return !_sessions->Find(Id); }, 5s) );
		EXPECT_FALSE( _sessions->Use(other) );
	}
	//else the AppServer keeps the session of an idle page for /http/timeout, not /http/socketTimeout, and its lapse there ends it here.
	TEST_F( SessionCopyTests, ASocketsFirstUseTellsTheServer ){
		resume( _sessions, Id, false, _server );
		EXPECT_FALSE( _askedWithSocket );
		resume( _sessions, Id, true, _server );
		EXPECT_EQ( 2u, _asks ) << "told a minute later, or never on an idle page";
		EXPECT_TRUE( _askedWithSocket );
	}

	//web-review4 #10:  nothing on a socket's path read its session's expiration, so the socket went on as its user past it.
	struct SocketLapseTests : SocketTests{
	protected:
		α SetUp()->void override{
			SocketTests::SetUp();
			createSession();
			_session = Mock::WebSessions()->Find( _sessionId ); ASSERT_TRUE( _session );
		}
		α Closed()ι->bool{ return WaitUntil( []{ return _clientSession->OnCloseCount()>0; }, 5s ); }
		//a push:  written by the server with nothing read.
		α Push()ε->void{
			for( let& socket : Mock::WebSessions()->Sockets() ){
				if( socket->SessionId()==_sessionId )
					std::dynamic_pointer_cast<Mock::ServerSocketSession>( socket )->SendAck( 1 );
			}
		}
		sp<Server::SessionInfo> _session;
	};
	TEST_F( SocketLapseTests, ARequestClosesIt ){
		_session->Expiration = steady_clock::now()-1s;
		EXPECT_THROW( (BlockAwait<ClientSocketAwait<string>,string>(_clientSession->Echo("past it"))), Exception ) << "answered under a session that had lapsed";
		EXPECT_TRUE( Closed() );
		EXPECT_FALSE( Mock::WebSessions()->Find(_sessionId) );
	}
	TEST_F( SocketLapseTests, APushClosesIt ){
		_session->Expiration = steady_clock::now()-1s;
		Push();
		EXPECT_TRUE( Closed() );
		EXPECT_FALSE( Mock::WebSessions()->Find(_sessionId) );
	}
	TEST_F( SocketLapseTests, TheTrimClosesIt ){
		_session->Expiration = steady_clock::now()-1s;
		let other = Mock::WebSessions()->Add( Jde::UserPK{7}, "10.9.9.6", false );
		EXPECT_TRUE( WaitUntil([&]{//a trim runs at most once per /http/timeout, 3 s here.
			resume( Mock::WebSessions(), other->SessionId, false, nullptr );
			return _clientSession->OnCloseCount()>0;
		}, 6s) );
		EXPECT_FALSE( Mock::WebSessions()->Find(_sessionId) );
		Mock::WebSessions()->Remove( other->SessionId );
	}
	TEST_F( SocketLapseTests, TrafficSlidesIt ){
		let soon = steady_clock::now()+5s;//of the 30 s a socket's session has here.
		_session->Expiration = soon;
		BlockAwait<ClientSocketAwait<string>,string>( _clientSession->Echo("a request") );
		EXPECT_GT( _session->Expiration.load(), soon+10s );
		_session->Expiration = soon;
		Push();
		EXPECT_GT( _session->Expiration.load(), soon+10s ) << "a page that only listens is in use";
	}

	flat_map<RequestId,string> _requests; flat_map<RequestId,string> _responses; flat_map<RequestId,string> _echoFailures; mutex _echoMutex;
	//Records the outcome either way.  A failed echo used to skip the emplace, so EchoAttack's wait on _requests.size() could never
	//be met and the suite hung instead of failing - which ql-review3 #16's message cap made routine.
	α EchoText( uint requestId, string text )->ClientSocketAwait<string>::Task{
		string response; optional<string> failure;
		try{
			response = co_await _clientSession->Echo( text );
		}
		catch( std::exception& e ){
			failure = e.what();
		}
		lg _{ _echoMutex };
		_requests.emplace( requestId, move(text) );
		if( failure )
			_echoFailures.emplace( requestId, move(*failure) );
		else
			_responses.emplace( requestId, move(response) );
	}
	//A session created over rest carries the rest timeout; the socket connecting on it must promote it to /http/socketTimeout.
	TEST_F( SocketTests, SocketPromotesSessionTimeout ){
		Stopwatch sw{ "SocketTests::SocketPromotesSessionTimeout", ELogTags::Test };
		let restTimeout = Chrono::ToDuration( Settings::FindSV("/http/timeout").value_or("PT30S") );
		let socketTimeout = Chrono::ToDuration( Settings::FindSV("/http/socketTimeout").value_or("P1D") );
		ASSERT_GT( socketTimeout, restTimeout*2 );//need an unambiguous gap to tell the two apart.

		login();
		let authorization = Ƒ( "{:x}", _sessionId );
		let expiration = [&authorization]()->TimePoint{//the mock '/timeout' target echos SessionInfo::Expiration.
			let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/timeout", Port, {.Authorization=authorization}} );
			return Chrono::ToTimePoint( Json::AsString(res.Json(), "value") );
		};

		let restStart = Chrono::ToClock<Clock,steady_clock>( steady_clock::now() );
		let restExpiration = expiration();
		DBG( "rest expiration: '{}', expected before '{}'", ToIsoString(restExpiration), ToIsoString(restStart+restTimeout+1s) );
		ASSERT_LT( restExpiration, restStart+restTimeout+1s );//no socket yet.

		connectSocket();
		let socketStart = Chrono::ToClock<Clock,steady_clock>( steady_clock::now() );
		let socketExpiration = expiration();//a rest request, so this also proves the promotion is sticky.
		DBG( "socket expiration: '{}', expected after '{}'", ToIsoString(socketExpiration), ToIsoString(socketStart+restTimeout+1s) );
		ASSERT_GT( socketExpiration, socketStart+restTimeout+1s );
		ASSERT_LE( socketExpiration, socketStart+socketTimeout+1s );
	}

	TEST_F( SocketTests, EchoAttack ){
		Stopwatch sw{ "WebTests::EchoAttack", ELogTags::Test };
		createSession();
		//ql-review3 #16 caps a socket message (Streams.cpp read_message_max), so the largest echo has to stay under it: past the
		//cap the server drops the session and every request in flight fails - OversizeMessageClosesSocket covers that.  The cap is
		///http/socketMessageMax since web-review3 #14.  The envelope is the protobuf framing around echo_text: a few tags and
		//lengths plus the request id.
		let socketMax = Server::SocketMessageMax();
		constexpr uint size = 1000;
		constexpr uint envelope = 64;
		ASSERT_GT( socketMax, envelope+size ) << "Web.Tests.jsonnet sets /http/socketMessageMax; the echoes are sized from it";
		let payloadBase = (socketMax-envelope)/size;
		string text( payloadBase*size, 'a' );
		{
			lg _{ _echoMutex };
			_requests.clear(); _responses.clear(); _echoFailures.clear();
		}
		std::this_thread::sleep_for( 1ms );
		TRACE( "----------------------------------------------------------------" );
		for( uint i=1; i<=size; ++i ){
			EchoText( i, text.substr(0,i*payloadBase) );
		}
		//Bounded, so a stranded echo fails the test instead of hanging it.  Each request already has /web/client/socketRequestTimeout
		//to be answered before the client fails it, so this only trips if that watchdog did not release one.
		let deadline = steady_clock::now()+30s;
		for( ;; ){
			{
				lg _{ _echoMutex };
				if( _requests.size()==size )
					break;
				ASSERT_LT( steady_clock::now(), deadline ) << Ƒ( "{} of {} echoes completed", _requests.size(), size );
			}
			std::this_thread::sleep_for( 10ms );
		}
		ASSERT_TRUE( _echoFailures.empty() ) << Ƒ( "{} echoes failed, first [{}]: {}", _echoFailures.size(), _echoFailures.begin()->first, _echoFailures.begin()->second );
		for( auto&& [id, text] : _requests )
			ASSERT_EQ( text, _responses[id] );
	}

	//ql-review3 #16: a socket message is capped.  Past it Beast fails the server's read with message_too_big and the session is
	//dropped, so the client sees its request fail and OnClose run - not a 413, and not a hang: EchoAttack used to send 32KB echoes
	//and wait forever for answers that could never come.  web-review3 #14 moved the cap off /http/bodyLimit onto its own setting.
	TEST_F( SocketTests, OversizeMessageClosesSocket ){
		let limit = Server::SocketMessageMax();
		ASSERT_TRUE( limit ) << "Web.Tests.jsonnet sets /http/socketMessageMax; without it there is no cap to exceed";
		createSession();
		let sessionId = _clientSession->Id();
		//extra parens: the comma in BlockAwait<A,B> would otherwise split the macro's argument list.
		EXPECT_THROW( (BlockAwait<ClientSocketAwait<string>,string>( _clientSession->Echo(string(limit+1024, 'a')) )), Exception );
		for( uint i=0; i<100 && !_clientSession->OnCloseCount(); ++i )
			std::this_thread::sleep_for( 10ms );
		EXPECT_EQ( _clientSession->OnCloseCount(), 1u );
		//and it was the cap that ended it, not the request deadline.
		vector<Logging::Entry> logs;
		for( uint i=0; i<100 && logs.empty(); ++i ){
			logs = Logging::Find( [=](const Logging::Entry& m){
				return m.Text().contains("exceeded the locally configured limit") && m.Arguments.size()==1 && Logging::ArgText(m.Arguments[0])==Ƒ( "[{:x}]Server::OnClosed", sessionId );
			});
			if( logs.empty() )
				std::this_thread::sleep_for( 10ms );
		}
		EXPECT_FALSE( logs.empty() ) << "the server should have refused the message as too big";
	}

	//web-review3 #6: a read error other than websocket::error::closed - beast's idle timeout, connection_reset, message_too_big -
	//ends in OnClose too.  It went to a hook whose base was `{}`, so a session whose peer vanished without a close frame stayed
	//registered, the SocketServerListener<->session sp cycle kept it alive, and the fd leaked until process stop.  Driven by the
	//size cap because that is the one non-`closed` read error a client session can produce on demand.
	TEST_F( SocketTests, DisconnectClosesServerSession ){
		let limit = Server::SocketMessageMax();//web-review3 #14 moved this off /http/bodyLimit; the point here is only that it is a non-`closed` read error.
		ASSERT_TRUE( limit ) << "Web.Tests.jsonnet sets /http/socketMessageMax; without it there is no cap to exceed";
		createSession();
		let sessionId = _clientSession->Id();
		//extra parens: the comma in BlockAwait<A,B> would otherwise split the macro's argument list.
		EXPECT_THROW( (BlockAwait<ClientSocketAwait<string>,string>( _clientSession->Echo(string(limit+1024, 'a')) )), Exception );
		//LogRead's "[{:x}.{:x}]{}" stores the id formatted with its spec, so in hex.
		let serverClosed = [sessionId]{//the base OnClose's own log line is the externally visible proof the session was torn down.
			return !Logging::Find( [sessionId](const Logging::Entry& m){
				return m.Arguments.size()==3 && Logging::ArgText(m.Arguments[2])=="ServerSocket::OnClose." && Logging::ArgText(m.Arguments[0])==Ƒ( "{:x}", sessionId );
			}).empty();
		};
		for( uint i=0; i<100 && !serverClosed(); ++i )
			std::this_thread::sleep_for( 10ms );
		EXPECT_TRUE( serverClosed() ) << "a read error other than a close frame must still reach OnClose - otherwise the session, its listener cycle and its fd leak";
	}

	//web-review3 #7: a failed websocket handshake left the session registered, the SocketServerListener<->session
	//sp cycle intact and the fd held - Run() builds all three before DoAccept, and OnAccept's error path only logged and returned.
	//Unauthenticated: an upgrade without Sec-WebSocket-Key is enough, and a few thousand of them reach EMFILE.
	TEST_F( SocketTests, FailedAcceptClosesSession ){
		net::io_context ioc;
		tcp::resolver resolver{ ioc };
		tcp::socket socket{ ioc };
		net::connect( socket, resolver.resolve(Host, Ƒ("{}", Port)) );
		http::request<http::empty_body> req{ http::verb::get, "/", 11 };
		req.set( http::field::host, Host );
		req.set( http::field::connection, "upgrade" );
		req.set( http::field::upgrade, "websocket" );//no Sec-WebSocket-Key: is_upgrade() is still true, so a session is built, then async_accept fails with no_sec_key.
		http::write( socket, req );
		beast::error_code ec;
		beast::flat_buffer buffer;
		http::response<http::string_body> res;
		http::read( socket, buffer, res, ec );//whatever beast answers is not what is under test - only that the server let go of the session.
		socket.close( ec );

		//Text/Arguments, never Entry::Message() - see DisconnectClosesServerSession.  The id isn't knowable here, but SetUp cleared
		//the log and this test opens the only socket, so the marker alone is unambiguous.
		let serverClosed = []{
			return !Logging::Find( [](const Logging::Entry& m){
				return m.Arguments.size()==3 && Logging::ArgText(m.Arguments[2])=="ServerSocket::OnClose.";
			}).empty();
		};
		for( uint i=0; i<100 && !serverClosed(); ++i )
			std::this_thread::sleep_for( 10ms );
		EXPECT_TRUE( serverClosed() ) << "a failed accept must still reach OnClose - otherwise the session, its listener cycle and its fd leak";
	}

	//web-review4 #3: the erase was an argument of its TRACET, so it ran only where the tag logs at Trace, as this suite's loggers do.
	TEST_F( SocketTests, CloseUnregistersSessionBelowTrace ){
		constexpr ELogTags tags{ ELogTags::SocketServerRead };
		struct Restore final{ ~Restore(){ for( auto logger : Logging::Loggers() ) logger->ClearLevel( tags ); } } restore;
		for( auto logger : Logging::Loggers() )
			logger->SetLevel( tags, ELogLevel::Information );
		ASSERT_FALSE( Logging::ShouldLog(ELogLevel::Trace, tags) );

		createSession();
		let id = _clientSession->Id();
		ASSERT_TRUE( Mock::WebSessions()->HasSocket(id) );
		Close();
		Wait();
		_clientSession = nullptr;
		EXPECT_TRUE( WaitUntil([id]{ return !Mock::WebSessions()->HasSocket(id); }, 5s) ) << "the closed session is still registered";
	}

	//A browser lets any site's page open a socket here and CORS covers no upgrade:  the Origin is all that tells it from this site's.
	TEST_F( SocketTests, ForeignOriginUpgradeIsRefused ){
		auto upgrade = []( string origin )->http::status{
			net::io_context ioc;
			websocket::stream<tcp::socket> ws{ ioc };
			net::connect( ws.next_layer(), tcp::resolver{ioc}.resolve(Host, Ƒ("{}", Port)) );
			ws.set_option( websocket::stream_base::decorator([&origin](websocket::request_type& req){ req.set(http::field::origin, origin); }) );
			websocket::response_type res;
			beast::error_code ec;
			ws.handshake( res, Ƒ("{}:{}", Host, Port), "/", ec );
			if( !ec )
				ws.close( websocket::close_code::normal, ec );
			return res.result();
		};
		EXPECT_EQ( upgrade("https://evil.example.com"), http::status::forbidden );
		EXPECT_EQ( upgrade(Ƒ("https://{}:9999", Host)), http::status::switching_protocols ) << "this host's page, on any port";
	}

	//web-review3 #11: a listener that cannot bind left Server::Start parked in BlockTillStarted forever - the process neither
	//exited nor threw, despite Start being declared ε.  That is the "suites hang if anything holds the port" symptom; here the
	//fixture's own server is already on Mock::Port, so a second handler on it cannot bind.
	//web-review3 #12: every accepted connection pushed an sp<cancellation_signal> into Execution's process-global list and nothing
	//ever removed it - RemoveCancelSignal existed with zero callers.  Without keep-alive each http request is a fresh accept, so a
	//gateway serving a UI grew by several MB/day and Execution::Stop walked the lot at shutdown.
	TEST_F( SocketTests, AcceptedConnectionReleasesCancelSignal ){
		let before = Server::Internal::ConnectionCount(Mock::Handler());
		constexpr uint requests{ 5 };
		for( uint i=0; i<requests; ++i )//each ping is its own accept:  ClientHttpAwait keeps no connection.
			BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/ping", "", Port, {.Verb=http::verb::post}} );
		//<=, not ==: connections from earlier tests may still be draining, so the count can legitimately fall.  Growth is the bug -
		//before the fix this sat at before+5 and never came down.
		for( uint i=0; i<200 && Server::Internal::ConnectionCount(Mock::Handler())>before; ++i )
			std::this_thread::sleep_for( 10ms );
		EXPECT_LE( Server::Internal::ConnectionCount(Mock::Handler()), before ) << Ƒ( "{} accepted connections retained their cancellation_signal", Server::Internal::ConnectionCount(Mock::Handler())-before );
	}

	TEST_F( SocketTests, StartThrowsWhenPortIsHeld ){
		auto handler = ms<Mock::RequestHandler>( Settings::AsObject("/http") );
		EXPECT_THROW( Server::Start(handler), Exception ) << "a listener that cannot bind must fail Start, not park it";
	}

	//A second server beside the fixture's, on a port the OS picks.
	Ω startSecond( PortType& port, sp<ISessionAuthority> appServer=Mock::AppClient() )ε->sp<Server::IRequestHandler>{
		{
			net::io_context ioc;
			tcp::acceptor probe{ ioc, tcp::endpoint{net::ip::make_address("127.0.0.1"), 0} };
			port = probe.local_endpoint().port();
		}
		auto settings = Settings::AsObject( "/http" );
		settings["port"] = port;
		sp<Server::IRequestHandler> y = ms<Mock::RequestHandler>( settings, move(appServer) );
		Server::Start( y );
		return y;
	}

	//The sessions were the process's:  each listener answered for the others' (web-review4, architecture B).
	TEST_F( SocketTests, ListenersKeepTheirOwnSessions ){
		createSession();
		PortType port{};
		auto second = startSecond( port );
		let session = second->WebSessions()->Add( Jde::UserPK{7}, "127.0.0.1", false );
		EXPECT_FALSE( Mock::WebSessions()->Find(session->SessionId) );
		EXPECT_FALSE( second->WebSessions()->Find(_sessionId) );
		let ask = [&]( PortType to ){
			return BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, "/serverSettings", to, {.Authorization=Ƒ("{:x}", session->SessionId)}} ).Json().at("active").as_bool();
		};
		EXPECT_TRUE( ask(port) );
		EXPECT_FALSE( ask(Port) ) << "the fixture's server took the second's session";

		second->WebSessions()->SetGuest( Jde::UserPK{8} );
		EXPECT_FALSE( Mock::WebSessions()->Guest() );
		let id = _clientSession->Id();
		EXPECT_FALSE( second->WebSessions()->HasSocket(id) );
		Server::Stop( move(second) );
		EXPECT_TRUE( Mock::WebSessions()->HasSocket(id) );
		EXPECT_EQ( 0u, _clientSession->OnCloseCount() ) << "stopping the second server closed the fixture's socket";
	}

	//web-review4 #13:  a gateway whose AppServer didn't answer for a session id told the page 401, or that its session wasn't active,
	//and the page signed out of a session the AppServer still had.
	TEST_F( SocketTests, ASessionThatCannotBeAskedAboutIsNoRefusal ){
		optional<EHttpStatus> fails{ EHttpStatus::InternalServerError };//written between requests.
		let appServer = Mock::AppServer( [&fails]( SessionPK id, bool )->Web::FromServer::SessionInfo{
			THROW_IFX( fails, Exception(SRCE_CUR, {ELogLevel::NoLog, ELogTags::Test, 0, *fails}, "socket to 10.0.0.9 is down") );
			return Server::ToProto( Server::SessionInfo{id, steady_clock::now()+1h, Jde::UserPK{7}, "127.0.0.1", true} );
		} );
		PortType port{};
		auto gateway = startSecond( port, appServer );
		constexpr SessionPK id{ 0x7A13 };
		const string header{ "7a13" };
		let get = [port]( string target, string authorization )->std::pair<http::status,string>{
			try{
				let res = BlockAwait<ClientHttpAwait,ClientHttpRes>( ClientHttpAwait{Host, move(target), port, {.Authorization=move(authorization)}} );
				return { http::status::ok, res.Body() };
			}
			catch( const Client::ClientHttpResException& e ){
				return { e.Status(), e.Res().Body() };
			}
		};
		for( let status : {EHttpStatus::InternalServerError, EHttpStatus::Unauthorized, EHttpStatus::ServiceUnavailable} ){
			fails = status;
			for( let target : {"/echo", "/graphql?query=echo%7Ba%7D", "/serverSettings"} ){
				let [answered, body] = get( target, header );
				EXPECT_EQ( http::status::service_unavailable, answered ) << target << ":  " << body;
				EXPECT_FALSE( body.contains("10.0.0.9") ) << body;
			}
		}
		EXPECT_FALSE( gateway->WebSessions()->Find(id) ) << "a session nobody answered for was kept";

		fails = {};
		EXPECT_EQ( http::status::ok, get("/echo", header).first );
		EXPECT_TRUE( get("/serverSettings", header).second.contains(R"("active":true)") );
		gateway->WebSessions()->Remove( id );
		fails = EHttpStatus::NotFound;
		EXPECT_TRUE( get("/serverSettings", header).second.contains(R"("active":false)") ) << "ended there is an answer";
		EXPECT_EQ( http::status::unauthorized, get("/echo", "zzz").first );
		EXPECT_TRUE( get("/serverSettings", "zzz").second.contains(R"("active":false)") );
		Server::Stop( move(gateway) );
	}

	//Internal::Stop closes websockets itself:  a connection that has sent nothing has only its cancel to end it.
	TEST_F( SocketTests, StopCancelsAnIdleConnection ){
		net::io_context ioc;
		PortType port{};
		auto handler = startSecond( port );
		let before = Server::Internal::ConnectionCount(*handler);
		tcp::socket idle{ ioc };
		idle.connect( tcp::endpoint{net::ip::make_address("127.0.0.1"), port} );
		EXPECT_TRUE( WaitUntil([&]{ return Server::Internal::ConnectionCount(*handler)>before; }) ) << "the connection was never accepted";
		Server::Stop( move(handler) );
		bool closed{};
		std::array<char,1> buffer;
		idle.async_read_some( net::buffer(buffer), [&closed]( boost::system::error_code, uint ){ closed = true; } );
		EXPECT_TRUE( WaitUntil([&]{ ioc.poll(); return closed; }, 5s) ) << "Stop left the idle connection open";
	}

	//install-issues #56:  the check a server runs before its database, on the fixture's live listener's port and on one nothing holds.
	TEST_F( SocketTests, ThrowIfPortTaken ){
		const Server::IRequestHandler::WebServerSettings held{ Settings::AsObject("/http") };
		EXPECT_THROW( Server::ThrowIfPortTaken(held.Address(), held.Port()), Exception ) << "the fixture's listener holds this port";
		PortType free{};
		{
			net::io_context ioc;
			tcp::acceptor probe{ ioc, tcp::endpoint{net::ip::make_address(held.Address()), 0} };//the OS picks a free port, released at scope end
			free = probe.local_endpoint().port();
		}
		EXPECT_NO_THROW( Server::ThrowIfPortTaken(held.Address(), free) );
		EXPECT_NO_THROW( Server::ThrowIfPortTaken(held.Address(), free) ) << "the check released the port it bound";
	}

	TEST_F( SocketTests, BadSessionId ){
		_sessionId = Math::Random();
		EXPECT_THROW(createSession(), Exception);
	}

	TEST_F( SocketTests, CloseClientSide ){
		createSession();
		Close();
		Wait();
		let sessionId = _clientSession->Id();
		_clientSession = nullptr;
		std::this_thread::sleep_for( 1s );
		auto logs = Logging::Find( [=](const Logging::Entry& m){
			return m.Text().contains("The WebSocket stream was gracefully closed at both endpoints")
				&& m.Arguments.size()==1 && Logging::ArgText(m.Arguments[0])==Ƒ( "[{:x}]Server::OnClosed", sessionId );
		});
		ASSERT_TRUE( logs.size()>0 );
		std::this_thread::sleep_for( 100ms );
	}

	//C3: OnClose nulls the stream on the strand while Write/Close run on other threads.  Everything reaches it through StreamPtr()
	//now, and a second close finds null - which has to resume the await rather than dereference it or hang the caller.  TearDown
	//closes again after this, so the test also covers a third.
	TEST_F( SocketTests, CloseAfterClose ){
		createSession();
		Close();
		Wait();
		Close();
		Wait();
	}

	//web-refactor A1: the client shares the server's never-opened guard.  A close ahead of the websocket handshake has no stream to
	//send a close frame on - it closes the transport and still has to run OnClose, once, or the awaiting Close/Shutdown hangs.
	TEST_F( SocketTests, CloseBeforeHandshake ){
		optional<ssl::context> ctx;
		_clientSession = ms<Mock::ClientSocketSession>( Executor(), ctx );
		BlockAwait( _clientSession->Close(false, SRCE_CUR) );
		EXPECT_EQ( _clientSession->OnCloseCount(), 1u );
		_clientSession = nullptr;
	}

	enum class EConnect : uint8{ Waiting, Connected, Failed };
	Ω connectTo( sp<Mock::ClientSocketSession> session, PortType port, sp<atomic<EConnect>> result )ι->VoidTask{
		try{
			co_await session->RunSession( "127.0.0.1", port );
			*result = EConnect::Connected;
		}
		catch( runtime_error& ){
			*result = EConnect::Failed;
		}
	}

	//A listener driven by hand, on a port the OS picks.
	struct RawListener final{
		α Port()Ι->PortType{ return Acceptor.local_endpoint().port(); }
		net::io_context Ioc;
		tcp::acceptor Acceptor{ Ioc, tcp::endpoint{net::ip::make_address("127.0.0.1"), 0} };
	};

	//web-review4, architecture C:  a close that ran before or during the resolve left the connect's caller waiting for good.
	TEST_F( SocketTests, CloseFailsAPendingConnect ){
		RawListener listener;
		let failed = []( const sp<atomic<EConnect>>& result ){ return WaitUntil( [&]{ return *result==EConnect::Failed; }, 5s ); };
		let start = []{
			optional<ssl::context> ctx;
			return std::pair{ ms<Mock::ClientSocketSession>(Executor(), ctx), ms<atomic<EConnect>>(EConnect::Waiting) };
		};
		{
			auto [session, result] = start();
			BlockAwait( session->Close(false, SRCE_CUR) );
			connectTo( session, listener.Port(), result );
			EXPECT_TRUE( failed(result) ) << "connecting a closed session";
		}
		{
			auto [session, result] = start();
			connectTo( session, listener.Port(), result );
			BlockAwait( session->Close(false, SRCE_CUR) );
			EXPECT_TRUE( failed(result) ) << "closed as it connects";
			EXPECT_EQ( 1u, session->OnCloseCount() );
		}
		listener.Acceptor.close();
		RawListener silent;
		auto [session, result] = start();
		connectTo( session, silent.Port(), result );
		auto socket = silent.Acceptor.accept();//and never answers the handshake.
		BlockAwait( session->Close(false, SRCE_CUR) );
		EXPECT_TRUE( failed(result) ) << "closed awaiting the handshake";
		EXPECT_EQ( 1u, session->OnCloseCount() );
	}

	//web-review4 #15:  the reset's error went to the parked write, which only logged it, and the read's operation_aborted passed for a
	//Close of our own:  no OnClose, and the session stayed connected in name.  Beast gives the error to whichever completes first, the
	//write about one time in six, hence the rounds.
	TEST_F( SocketTests, ResetMidWriteClosesClient ){
		constexpr uint count{ 14 };//MB:  more than the socket buffers hold, and less than MaxWaiting.
		for( uint round=0; round<20 && !HasFailure(); ++round ){
			RawListener listener;
			optional<ssl::context> ctx;
			auto session = ms<Mock::ClientSocketSession>( Executor(), ctx );
			auto result = ms<atomic<EConnect>>( EConnect::Waiting );
			connectTo( session, listener.Port(), result );
			websocket::stream<tcp::socket> server{ listener.Acceptor.accept() };
			server.accept();
			ASSERT_TRUE( WaitUntil([&]{ return *result==EConnect::Connected; }, 5s) );
			_clientSession = session;
			{
				lg _{ _echoMutex };
				_requests.clear(); _responses.clear(); _echoFailures.clear();
			}
			for( uint i=0; i<count; ++i )
				EchoText( i, string(1024*1024, 'a') );
			std::this_thread::sleep_for( 50ms );
			ASSERT_EQ( 0u, session->OnCloseCount() );
			server.next_layer().set_option( net::socket_base::linger{true, 0} );
			server.next_layer().close();
			EXPECT_TRUE( WaitUntil([&]{ return session->OnCloseCount()>0; }, 1s) ) << "the session outlived its socket, round " << round;//socketRequestTimeout, 2 s, would close it.
			EXPECT_TRUE( WaitUntil([&]{ lg _{ _echoMutex }; return _echoFailures.size()==count; }, 1s) );
			EXPECT_EQ( 1u, session->OnCloseCount() );
		}
	}

	//app-review4 #15:  a close dropped the frames queued ahead of it, the last that RemoteLog sends at a shutdown among them.
	TEST_F( SocketTests, CloseSendsWhatIsQueued ){
		constexpr uint count{ 14 };//MB:  more than the socket buffers hold, and less than MaxWaiting.
		for( let reads : {true, false} ){
			SCOPED_TRACE( reads ? "peer reads" : "peer never reads" );
			RawListener listener;
			optional<ssl::context> ctx;
			auto session = ms<Mock::ClientSocketSession>( Executor(), ctx );
			auto result = ms<atomic<EConnect>>( EConnect::Waiting );
			connectTo( session, listener.Port(), result );
			websocket::stream<tcp::socket> server{ listener.Acceptor.accept() };
			server.accept();
			ASSERT_TRUE( WaitUntil([&]{ return *result==EConnect::Connected; }, 5s) );
			_clientSession = session;
			{
				lg _{ _echoMutex };
				_requests.clear(); _responses.clear(); _echoFailures.clear();
			}
			for( uint i=0; i<count; ++i )
				EchoText( i, string(1024*1024, 'a') );
			let start = steady_clock::now();
			Close();
			beast::error_code ec;
			uint received{};
			for( beast::flat_buffer buffer; reads && !ec; buffer.clear() ){
				server.read( buffer, ec );
				if( !ec )
					++received;
			}
			Wait();
			if( reads ){
				EXPECT_EQ( received, count );
				EXPECT_EQ( ec, websocket::error::closed ) << ec.message();
			}
			else
				EXPECT_LT( steady_clock::now()-start, CloseTimeout+2s );
			EXPECT_EQ( session->OnCloseCount(), 1u );
		}
	}

	//A client of the fixture's server that reads nothing after the handshake.
	struct DeafClient final{
		DeafClient(){
			auto& socket = Ws.next_layer();
			socket.open( tcp::v4() );
			socket.set_option( net::socket_base::receive_buffer_size{8192} );//before the connect, which settles the window.
			net::connect( socket, tcp::resolver{Ioc}.resolve(tcp::v4(), Host, Ƒ("{}", Port)) );
			Ws.handshake( Ƒ("{}:{}", Host, Port), "/" );
			Ws.binary( true );
			Proto::FromClientTransmission t;
			t.add_messages()->set_echo( string(Server::SocketMessageMax()-64, 'a') );
			_echo = t.SerializeAsString();
		}
		α Send()ι->beast::error_code{ beast::error_code ec; Ws.write( net::buffer(_echo), ec ); return ec; }
		net::io_context Ioc;
		websocket::stream<tcp::socket> Ws{ Ioc };
	private:
		string _echo;
	};
	Ω serverCloses()ι->uint{//SetUp cleared the log.
		return Logging::Find( [](let& m){ return m.Arguments.size()==3 && Logging::ArgText(m.Arguments[2])=="ServerSocket::OnClose."; } ).size();
	}

	//web-review4 #2:  each frame of a peer that never reads left its answer in the write queue, without limit and with no sign-in.
	TEST_F( SocketTests, PeerThatNeverReadsIsClosed ){
		DeafClient client;
		beast::error_code ec;
		uint sent{};
		for( ; !ec && sent<10'000; ++sent )
			ec = client.Send();
		EXPECT_TRUE( ec ) << sent << " answers are queued";
		EXPECT_TRUE( WaitUntil([]{ return Mock::WebSessions()->Sockets().empty(); }, 5s) );
		EXPECT_EQ( 1u, serverCloses() );
	}

	//The write had the reset's error and closed the session, and so did the read's operation_aborted:  OnClose ran twice.
	TEST_F( SocketTests, ResetMidWriteClosesServerOnce ){
		DeafClient client;
		for( uint i=0; i<600; ++i )//10 MB:  more than the socket buffers hold, and less than MaxWaiting.
			ASSERT_FALSE( client.Send() );
		std::this_thread::sleep_for( 200ms );
		ASSERT_EQ( 0u, serverCloses() );
		client.Ws.next_layer().set_option( net::socket_base::linger{true, 0} );
		client.Ws.next_layer().close();
		EXPECT_TRUE( WaitUntil([]{ return Mock::WebSessions()->Sockets().empty(); }, 5s) );
		std::this_thread::sleep_for( 100ms );
		EXPECT_EQ( 1u, serverCloses() );
	}

	//app-review2 #2: the server closing first must run the *whole* client teardown, not just drain _tasks.  Beast auto-replies
	//to the received close frame, so no async_close of ours ever completes and nothing else will ever call OnClose - which is
	//where _stream/_ioContext are nulled and where an app session drops its dead session and reconnects.  Draining _tasks alone
	//left the gateway wedged after every routine AppServer restart: still Connected(), never reconnecting.
	TEST_F( SocketTests, CloseServerSide ){
		createSession();
		EXPECT_THROW( (BlockAwait<ClientSocketAwait<string>,string>( _clientSession->CloseServerSide() )), Exception );
		for( uint i=0; i<100 && !_clientSession->OnCloseCount(); ++i )
			std::this_thread::sleep_for( 10ms );
		EXPECT_EQ( _clientSession->OnCloseCount(), 1u );//exactly once - firing it here as well as from an in-flight async_close would run a derived session's reconnect twice.
	}

	//web-review3 #5: revoking a session has to reach the live socket.  Sessions::Remove was a bare _sessions.erase, but every socket
	//query & subscription executes under the IWebsocketSession's *own* sp<SessionInfo>, so purgeSession/logout left the connection
	//running as the removed user until /http/socketTimeout - a day.
	TEST_F( SocketTests, RemoveClosesSocketSession ){
		createSession();
		ASSERT_EQ( 0u, _clientSession->OnCloseCount() );
		EXPECT_TRUE( Mock::WebSessions()->Remove(_sessionId) ) << "login() minted the session, so it is there to remove";
		for( uint i=0; i<100 && !_clientSession->OnCloseCount(); ++i )
			std::this_thread::sleep_for( 10ms );
		EXPECT_EQ( 1u, _clientSession->OnCloseCount() ) << "revocation must close the socket bound to the session, not just drop the map entry";
	}

	//web-review3 #15: a request issued on a session whose stream is already gone was registered in _tasks, had its frame silently
	//dropped by Write, and then had nothing left to answer it - AddTimeout's CloseOnError found no stream either and returned, so
	//the caller waited out the process rather than the request timeout.  Reachable whenever an sp<IClientSocketSession> captured
	//before the close is used after it, e.g. IAppClient::SessionInfoAwait built from an earlier LoadSession().
	TEST_F( SocketTests, RequestOnClosedSessionFails ){
		createSession();
		Close();//client-initiated: OnClose drains _tasks and nulls _stream.
		Wait();
		try{
			BlockAwait<ClientSocketAwait<string>,string>( _clientSession->Echo("after close") );
			ADD_FAILURE() << "a request on a closed session must fail, not park its caller forever";
		}
		catch( const Exception& e ){
			EXPECT_EQ( EHttpStatus::ServiceUnavailable, e.HttpStatus() ) << "a login's caller reads that nothing answered it, not that it was refused";
		}
	}

	//An answer whose request has already failed finds no task.
	TEST_F( SocketTests, AnAnswerNobodyAwaitsIsDropped ){
		createSession();
		Proto::FromClientTransmission t;
		auto request = t.add_messages();
		request->set_request_id( _clientSession->NextRequestId() );
		request->set_echo( "unawaited" );
		_clientSession->Write( move(t) );
		EXPECT_EQ( "awaited", (BlockAwait<ClientSocketAwait<string>,string>( _clientSession->Echo("awaited") )) );
	}

	//web-review4 #14:  one thread's write on the closed session fails every request pending, another thread's just registered among
	//them, and that one's caller unwound and freed the awaitable its thread was still sending from.
	Ω failedEcho( sp<Mock::ClientSocketSession> session, std::atomic<uint>& failures )ι->ClientSocketAwait<string>::Task{
		try{
			co_await session->Echo( "after close" );
		}
		catch( Exception& ){
			++failures;
		}
	}
	TEST_F( SocketTests, RequestsOnAClosedSessionFromManyThreads ){
		createSession();
		Close();
		Wait();
		constexpr uint count{ 500 };
		std::atomic<uint> failures{};
		vector<std::jthread> threads;
		for( uint i=0; i<4; ++i )
			threads.emplace_back( [&]{
				for( uint j=0; j<count; ++j )
					failedEcho( _clientSession, failures );
			} );
		threads.clear();
		EXPECT_TRUE( WaitUntil([&]{ return failures==4*count; }) ) << failures;
	}

	//The close fails the first request, whose caller makes another there and then:  the socket's end was past failing that one, and it
	//waited out socketRequestTimeout, 2 s here.
	Ω echoOnClose( sp<Mock::ClientSocketSession> session )ι->ClientSocketAwait<string>::Task{
		try{
			co_await session->CloseServerSide();
		}
		catch( Exception& )
		{}
		try{
			co_await session->Echo( "as it closes" );
		}
		catch( Exception& e ){
			_exception = e.Move();
		}
		Notify();
	}
	TEST_F( SocketTests, ARequestMadeAsTheSocketCloses ){
		createSession();
		let start = steady_clock::now();
		echoOnClose( _clientSession );
		Wait();
		EXPECT_LT( steady_clock::now()-start, 1s );
		EXPECT_TRUE( _exception );
		_exception = nullptr;
	}

	Ω queryClient( sp<Server::IWebsocketSession> session, optional<jvalue>& y )ι->TAwait<jvalue>::Task{
		try{
			y = co_await session->QueryClient( QL::ParseQuery("status{ memory }", {}, {}), Jde::UserPK{1} );
		}
		catch( Exception& e ){
			_exception = e.Move();
		}
		Notify();
	}
	TEST_F( SocketTests, AQueryAnsweredAsItIsSent ){
		createSession();
		optional<jvalue> y;
		queryClient( Mock::WebSessions()->Sockets().at(0), y );
		Wait();
		EXPECT_EQ( y, optional<jvalue>{"answered"} );
	}
	TEST_F( SocketTests, AQueryOnAClosedSocketFails ){
		createSession();
		let session = Mock::WebSessions()->Sockets().at( 0 );
		Close();
		Wait();
		ASSERT_TRUE( WaitUntil([&]{ return !session->IsOpen(); }) );
		optional<jvalue> y;
		let start = steady_clock::now();
		queryClient( session, y );
		Wait();
		EXPECT_LT( steady_clock::now()-start, 1s ) << "waited out the query's 10 s";
		EXPECT_TRUE( _exception );
		_exception = nullptr;
	}

	α BadTransmissionClientCall()ι->ClientSocketAwait<string>::Task{
		try{
			//C6: the server answers this with an exception carrying a requestId the client cannot match, so nothing ever resumes
			//the caller.  It used to hang here forever; /web/client/socketRequestTimeout now ends it.
			co_await _clientSession->BadTransmissionClient();
		}
		catch( Exception& e ){
			_exception = e.Move();
		}
		Notify();
	}

	TEST_F( SocketTests, BadTransmissionClient ){
		createSession();
		BadTransmissionClientCall();

		let expiration = steady_clock::now() + 60s;
		vector<Logging::Entry> logs;
		let id = Crypto::CalcMd5( "[{}]Failed to process incoming exception '{}'."sv );
		while( logs.size()==0 && steady_clock::now()<expiration ){
			std::this_thread::sleep_for( 100ms );
			logs = Logging::Find( id );
		}
		TRACET( ELogTags::Test, "logs.size(): {}", logs.size() );
		ASSERT_TRUE( logs.size()>0 );
		//C6: and the stranded caller is now released rather than left waiting - the request deadline fails it.
		Wait();
		ASSERT_TRUE( _exception!=nullptr ) << "the unanswerable request never completed";
		_exception = nullptr;
		_clientSession = nullptr;//the request deadline already closed this session.
	}

	α BadTransmissionServerCall()ι->ClientSocketAwait<string>::Task{
		try{
			[[maybe_unused]] string y = co_await _clientSession->BadTransmissionServer();
		}
		catch( Exception& e ){
			_exception = e.Move();
		}
		Notify();
	}
	TEST_F( SocketTests, BadTransmissionServer ){
		createSession();
		BadTransmissionServerCall();
		let expiration = steady_clock::now() + 20s;
		vector<Logging::Entry> logs;
		while( logs.size()==0 && steady_clock::now()<expiration ){
			std::this_thread::sleep_for( 100ms );
			logs = Logging::Find( Crypto::CalcMd5("ParsePartialFromArray returned false."sv) );//TODO send a exception to server.
		}
		ASSERT_TRUE( logs.size()>0 );
	}
}