#include <jde/web/server/Sessions.h>
#include <jde/fwk/str.h>
#include <jde/fwk/crypto/digest.h>
#include <jde/web/ISessionAuthority.h>
#include <jde/web/Jwt.h>
#include <jde/web/client/proto/Web.FromServer.pb.h>
#include <jde/web/server/HttpRequest.h>
#include <jde/web/server/IWebsocketSession.h>

#define let const auto
namespace Jde::Web::Server{
	constexpr ELogTags _tags{ ELogTags::Sessions };
	steady_clock::duration _restExpirationDuration{};
	α Sessions::RestSessionTimeout()ι->steady_clock::duration{
		if( _restExpirationDuration==steady_clock::duration::zero() )
			_restExpirationDuration = Settings::FindDuration( "/http/timeout" ).value_or( 30min );
		return _restExpirationDuration;
	}
	steady_clock::duration _sockExpirationDuration{};
	Ω sockExpirationDuration(){
		if( _sockExpirationDuration==steady_clock::duration::zero() )
			_sockExpirationDuration = Settings::FindDuration( "/http/socketTimeout" ).value_or( 24h );
		return _sockExpirationDuration;
	}
	steady_clock::time_point _lastTrim{ steady_clock::now() };
	//A server says when a session of its own ends (App.FromServer.proto SessionsEnded).  This bounds how long a copy outlives one it
	//could not tell us of, at a round trip a minute for each copy in use.
	constexpr auto _askInterval{ 1min };

	α Sessions::Upsert( sp<SessionInfo>& info )ι->void{
		if( _sessions.emplace_or_visit(info->SessionId, info, [&info](auto& existing){
			if( !existing.second->IsLive() ){//replaced:  slid, it came back with its user on any answer the gateway was given for it, NotFound included (reviews-issue/pre-auth-pass.md #4).
				existing.second = info;
				return;
			}
			existing.second->HasSocket|=info->HasSocket;
			existing.second->Slide();
			info = existing.second;
		}) ){
			TRACE( "Session added: id: {:x}, userPK: {}, endpoint: '{}', expiration: '{}'", info->SessionId, info->UserPK.Value, info->UserEndpoint, ToIsoString<seconds>(info->Expiration.load()) );
		}
	}

	α Sessions::Create( UserPK userPK, str endpoint, bool isSocket )ι->sp<SessionInfo>{
		SessionPK sessionId;
		do{
			sessionId = Crypto::Random<uint32_t>();
		}while( !sessionId || _sessions.contains(sessionId) );//0 is refused as a credential.
		auto y = sp<SessionInfo>( new SessionInfo{sessionId, endpoint, isSocket} );
		y->UserPK = userPK;
		return y;
	}
	α Sessions::Add( UserPK userPK, string&& endpoint, bool isSocket, UserPK mintedBy )ι->sp<SessionInfo>{
		auto newSession = Create( userPK, move(endpoint), isSocket );
		newSession->MintedBy = mintedBy;
		Upsert( newSession );
		return newSession;
	}
	α Sessions::Add( const Web::FromServer::SessionInfo& minted, const sp<ISessionAuthority>& server )ι->sp<SessionInfo>{
		auto y = ms<SessionInfo>( minted, server );
		Upsert( y );
		return y;
	}

	α Sessions::Remove( SessionPK sessionId )ι->bool{
		let y = _sessions.erase( sessionId );
		End( {sessionId} );
		return y;
	}
	α Sessions::Remove( const flat_set<SessionPK>& sessionIds )ι->void{
		for( let id : sessionIds )
			_sessions.erase( id );
		End( sessionIds );
	}
	α Sessions::EndLapsed( SessionPK sessionId )ι->void{
		if( _sessions.erase_if(sessionId, [](auto& kv){ return !kv.second->IsLive(); }) ){
			TRACE( "[{:x}]Session lapsed.", sessionId );
			End( {sessionId} );
		}
	}
	α Sessions::Trim()ι->void{
		if( _lastTrim>=steady_clock::now()-RestSessionTimeout() )
			return;
		vector<SessionPK> lapsed;
		_sessions.erase_if( [&lapsed](auto& kv){
			if( kv.second->IsLive() )
				return false;
			lapsed.push_back( kv.first );
			return true;
		} );
		_lastTrim = steady_clock::now();
		if( lapsed.size() )
			End( {lapsed.begin(), lapsed.end()} );
	}
	α Sessions::End( const flat_set<SessionPK>& sessionIds )ι->void{
		//#5: erasing the entry is not revocation on its own.  Every socket query & subscription executes under the
		//IWebsocketSession's own sp<SessionInfo>, so an open connection kept running as the removed user until its own timeout
		//(/http/socketTimeout, a day) - logout & purgeSession were not effective against it.
		uint closed{};
		for( auto& socket : Sockets() ){
			if( let id = socket->SessionId(); !id || !sessionIds.contains(*id) || !socket->IsOpen() )
				continue;
			++closed;
			socket->Close();
		}
		if( closed )
			DBG( "{} session(s) ended - closing {} socket session(s) bound to them.", sessionIds.size(), closed );
		vector<EndedListener> listeners;
		{
			lg _{ _endedMutex };
			listeners = _endedListeners;
		}
		for( let& listener : listeners )
			listener( sessionIds );
	}
	α Sessions::OnEnded( EndedListener listener )ι->void{
		lg _{ _endedMutex };
		_endedListeners.push_back( move(listener) );
	}

	α Sessions::Find( SessionPK sessionId )ι->sp<SessionInfo>{
		sp<SessionInfo> y;
		_sessions.cvisit( sessionId, [&y](auto& kv){y = kv.second;} );
		return y;
	}

	//The live session under the id, slid, where `admit` takes it.  One found lapsed ends here;  a copy is left for UpsertAwait, its
	//server knowing whether the session goes on.
	α Sessions::Slide( SessionPK sessionId, const function<bool(SessionInfo&)>& admit )ι->sp<SessionInfo>{
		sp<SessionInfo> y; bool lapsed{};
		_sessions.visit( sessionId, [&]( auto& kv ){
			auto& session = *kv.second;
			if( !session.IsLive() )
				lapsed = !session._origin;
			else if( admit(session) ){
				session.Slide();
				y = kv.second;
			}
		} );
		if( lapsed )
			EndLapsed( sessionId );
		return y;
	}
	α Sessions::Extend( SessionPK sessionId, bool hasSocket )ι->sp<SessionInfo>{
		return Slide( sessionId, [hasSocket]( auto& session ){
			session.HasSocket |= hasSocket;
			return true;
		} );
	}
	α Sessions::Use( const sp<SessionInfo>& session )ι->bool{
		let live = Slide( session->SessionId, [&session]( let& found ){ return &found==session.get(); } )!=nullptr;
		if( live && session->ClaimAsk() )
			AskDetached( session );//the message goes on under the copy:  a socket's are in order, and an ending closes it.
		return live;
	}

	Ω notFound( SessionPK sessionId, SL sl )ι->Exception{
		return { sl, {ELogLevel::Debug, _tags, 0, EHttpStatus::NotFound}, "[{}]Session not found.", Ƒ("{:x}", sessionId) };
	}
	//Not being able to ask is no answer, and the copy goes on:  an AppServer that is down signs no one out.
	α Sessions::Ask( sp<SessionInfo> copy, SL sl )ε->AnyVoidTask{
		try{
			let server = copy->_origin->Server.lock();
			auto await = server ? server->SessionInfoAwait( copy->SessionId, copy->HasSocket, sl ) : nullptr;
			if( !await )
				co_return;
			let answer = co_await Any( *await );
			if( answer.expires_in_ms() && answer.user_pk()==copy->UserPK.Value ){
				copy->Answered( std::chrono::milliseconds{answer.expires_in_ms()} );
				co_return;
			}
		}
		catch( Exception& e ){
			if( e.HttpStatus()!=EHttpStatus::NotFound )
				co_return;
			e.SetLevel( ELogLevel::Debug );
		}
		catch( runtime_error& ){
			co_return;
		}
		Remove( copy->SessionId );
		throw notFound( copy->SessionId, sl );
	}
	α Sessions::AskDetached( sp<SessionInfo> copy )ι->VoidTask{
		let keepAlive = shared_from_this();
		try{
			co_await Ask( move(copy), SRCE_CUR );
		}
		catch( runtime_error& )//it has ended, its sockets closed.
		{}
	}

	α Sessions::Get()ι->vector<sp<SessionInfo>>{
		vector<sp<SessionInfo>> y;
		_sessions.cvisit_all( [&y](auto& kv){y.emplace_back(kv.second);} );
		return y;
	}

	//Copied out, every one:  a socket's last reference takes its entry out of the map, so none may be dropped in the visit.
	α Sessions::Sockets()ι->vector<sp<IWebsocketSession>>{
		vector<sp<IWebsocketSession>> y;
		_sockets.cvisit_all( [&y](auto& kv){
			if( auto socket = kv.second.lock(); socket )
				y.push_back( move(socket) );
		} );
		return y;
	}
	α Sessions::HasSocket( SocketId id )Ι->bool{//for tests.
		return _sockets.contains( id );
	}

	SocketRegistration::SocketRegistration( sp<Sessions> sessions, const sp<IWebsocketSession>& socket )ι:
		Owner{ move(sessions) },
		_id{ socket->Id() }{
		Owner->_sockets.emplace( _id, socket );
	}
	SocketRegistration::~SocketRegistration(){
		Owner->_sockets.erase( _id );
	}

	SessionInfo::SessionInfo( SessionPK sessionPK, str userEndpoint, bool hasSocket )ι:
		SessionId{ sessionPK },
		UserEndpoint{ userEndpoint },
		HasSocket{ hasSocket },
		Expiration{ NewExpiration() },
		LastServerUpdate{ steady_clock::now() },
		IsInitialRequest{ true }
	{}

	SessionInfo::SessionInfo( SessionPK sessionPK, steady_clock::time_point expiration, Jde::UserPK userPK, str userEndpointAddress, bool hasSocket )ι:
		QL::IQLSession{ userPK },
		SessionId{ sessionPK },
		UserEndpoint{ userEndpointAddress },
		HasSocket{ hasSocket },
		Expiration{ expiration },
		LastServerUpdate{ steady_clock::now() }
	{}
	SessionInfo::SessionInfo( const Web::FromServer::SessionInfo& minted, const sp<ISessionAuthority>& server )ι:
		SessionInfo{ minted.session_id(), steady_clock::now()+std::chrono::milliseconds{minted.expires_in_ms()}, Jde::UserPK{minted.user_pk()}, minted.user_endpoint(), minted.has_socket() }{
		IsGuest = minted.is_guest();
		if( !server->IsLocal() ){
			_origin = mu<Origin>( server );
			Answered( std::chrono::milliseconds{minted.expires_in_ms()} );
		}
	}

	α SessionInfo::Slide()ι->void{
		Expiration = NewExpiration();
		LastServerUpdate = steady_clock::now();
	}
	α SessionInfo::Answered( steady_clock::duration timeToLive )ι->void{
		_origin->AskAt = steady_clock::now()+std::min<steady_clock::duration>( _askInterval, timeToLive/2 );//half:  the ask is what slides the session there.
	}
	α SessionInfo::ClaimAsk()ι->bool{
		if( !_origin )
			return false;
		let now = steady_clock::now();
		auto due = _origin->AskAt.load();
		return now>=due && _origin->AskAt.compare_exchange_strong( due, now+_askInterval );
	}

	α SessionInfo::NewExpiration()Ι->steady_clock::time_point{
		return steady_clock::now()+( HasSocket ? sockExpirationDuration() : Sessions::RestSessionTimeout() );
	}

	Ω normalizedAddress( str s )ι->string{//::ffff:127.0.0.1 (an IPv4-mapped IPv6 address) and 127.0.0.1 name the same peer - strip the prefix so they compare equal.
		constexpr sv mapped{ "::ffff:" };
		return s.starts_with(mapped) && s.find('.')!=string::npos ? s.substr(mapped.size()) : s;
	}
	Ω sameEndpoint( str a, str b )ι->bool{//is this the address the session was minted for?
		let na = normalizedAddress( a ); let nb = normalizedAddress( b );
		if( na==nb )
			return true;
		boost::system::error_code eca, ecb;
		let aa = net::ip::make_address( na, eca ); let bb = net::ip::make_address( nb, ecb );
		return !eca && !ecb && aa.is_loopback() && bb.is_loopback();//127.0.0.1 vs ::1 - same host, so not a trust boundary; every other address requires an exact match.
	}
	α Sessions::UpdateExpiration( SessionPK sessionId, str userEndpoint, bool socket )ε->sp<SessionInfo>{
		auto info = Slide( sessionId, [&]( auto& existing ){
			if( !sameEndpoint(existing.UserEndpoint, userEndpoint) ){//proof of possession - a session id is only a credential from the address it was minted for; otherwise a guessed/leaked id is a full takeover.  Return null so the caller reports the generic "Session not found", not an existence oracle for a bound-elsewhere id.
				WARNT( ELogTags::HttpServerRead, "[{:x}]Session endpoint '{}' does not match request endpoint '{}' - denying.", sessionId, existing.UserEndpoint, userEndpoint );
				return false;
			}
			if( socket && !existing.HasSocket && existing._origin )//its server has it at the rest timeout, which an idle page outlasts.
				existing._origin->AskAt = steady_clock::now();
			existing.HasSocket |= socket;//sticky - a socket connecting on a rest session promotes it to the socket timeout, later rest requests must not demote it.
			return true;
		} );
		Trim();
		return info;
	}

	α Sessions::UpsertAwait::Run()ι->VoidTask{
		try{
			if( _authorization.empty() || _authorization.starts_with("Bearer ") ){
				UserPK userPK{ _sessions->Guest() };//no sign-in:  the guest's, where one is set (#483), else nobody's.
				if( _authorization.size() ){
					auto login = _authority->Login( Jwt{_authorization.substr(7)}, _sl );
					userPK = { (co_await Any(*login)).user_pk() };
				}
				auto info = _sessions->Create( userPK, _endpoint, _socket );
				info->IsGuest = _authorization.empty() && userPK;
				_sessions->Upsert( info );
				Resume( move(info) );
				co_return;
			}
			optional<SessionPK> sessionId = Str::TryTo<SessionPK,16>( _authorization );
			THROW_IFX( !sessionId || !*sessionId, Exception(SRCE_CUR, {ELogLevel::Debug, _tags, 0, EHttpStatus::NotFound}, "Invalid sessionId:  '{}'.", _authorization) );//0 is no session's.
			auto info = _sessions->UpdateExpiration( *sessionId, _endpoint, _socket );
			if( info && info->ClaimAsk() )
				co_await _sessions->Ask( info, _sl );
			else if( !info ){
				up<TAwait<Web::FromServer::SessionInfo>> await{ !_authority || _authority->IsLocal() ? nullptr : _authority->SessionInfoAwait(*sessionId, _socket, _sl) };//3rd party, eg AppServer
				if( !await ){  //no 3rd party
					if( _throw )
						throw notFound( *sessionId, SRCE_CUR );
					Resume( nullptr );
					co_return;
				}
				bool denied{}, negative{}; string remoteEndpoint;
				try{
					Web::FromServer::SessionInfo proto{ co_await Any(*await) };
					remoteEndpoint = proto.user_endpoint();
					//#4: the 3rd party answers a bare Sessions::Find with no endpoint check of its own, so the proof of possession
					//UpdateExpiration enforces locally has to be repeated on its answer.  Without it, overwriting UserEndpoint below
					//rebinds a sniffed/guessed id to whoever presented it, and every later request hits the rebound local entry.
					denied = !sameEndpoint( remoteEndpoint, _endpoint );
					auto answered = ms<SessionInfo>( proto, _authority );
					negative = !answered->IsLive();//an expired session is no session (reviews-issue/pre-auth-pass.md #4).
					if( !denied && !negative ){
						info = move( answered );
						info->SessionId = *sessionId;
						info->UserEndpoint = _endpoint;//normalize - sameEndpoint accepts ::ffff: mapped & loopback variants, store what later requests compare against.
						info->HasSocket = _socket;
					}
				}
				catch( runtime_error& e ){
					//only a *negative answer* may become an anonymous user.  Every failure used to land here, so an AppServer
					//restart or its request-deadline close - hit while a logged-in user was on the gateway - cached that user as
					//anonymous under their own session id, and UpdateExpiration then kept refreshing the entry without ever asking
					//again: permission denied everywhere for RestSessionTimeout, and it outlived the outage.  The status is what
					//distinguishes them (ServerSocketSession::SessionInfo answers NotFound); it survives the wire on the base.
					auto p = Exception::From( move(e) );
					if( p->HttpStatus()!=EHttpStatus::NotFound )//"could not ask" - cache nothing, so the next request retries.
						throw Exception{ _sl, {ELogLevel::Debug, _tags, 0, EHttpStatus::ServiceUnavailable}, move(*p), "The server that holds the session did not say whether it is live." };
					p->SetLevel( ELogLevel::Debug );
					negative = true;
				}
				if( denied ){//outside the catch - a denial must not fall through to the anonymous-user entry, which would cache an attacker-chosen id.  Same generic answer as the no-3rd-party branch, never an existence oracle.
					DBGT( ELogTags::HttpServerRead, "[{:x}]Session endpoint '{}' does not match request endpoint '{}' - denying.", *sessionId, remoteEndpoint, _endpoint );
					if( _throw )
						throw notFound( *sessionId, SRCE_CUR );
					Resume( nullptr );
					co_return;
				}
				if( negative ){
					_sessions->EndLapsed( *sessionId );//the copy:  what was kept for its user isn't this one's.
					info = ms<SessionInfo>( *sessionId, steady_clock::now()+RestSessionTimeout(), UserPK{0}, _endpoint, _socket );
				}
				_sessions->Upsert( info );
			}
			Resume( move(info) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}