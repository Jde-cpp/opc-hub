#pragma once
#include <jde/db/usings.h>
#include <jde/fwk/co/AnyAwait.h>
#include <jde/ql/IQLSession.h>
#include "usings.h"

namespace Jde::Web{ struct ISessionAuthority; }
namespace Jde::Web::FromServer{ class SessionInfo; }
//Holds web session information.
namespace Jde::Web::Server{
	struct IWebsocketSession;
	struct SessionInfo final : QL::IQLSession{
		SessionInfo( SessionPK sessionPK, steady_clock::time_point expiration, Jde::UserPK userPK, str userEndpointAddress, bool hasSocket )ι;
		SessionInfo( const Web::FromServer::SessionInfo& minted, const sp<ISessionAuthority>& server )ι;//a copy of one `server` minted;  a local server's is the session itself.

		SessionPK SessionId;
		string UserEndpoint;
		Jde::UserPK MintedBy;//the account that signed UserPK in - a stand-alone gateway, over the AppServer socket (AddSession, Login) - which may end it (SessionGraphQL::Purge).
		bool HasSocket;//before Expiration
		atomic<steady_clock::time_point> Expiration;//slid by a socket's thread while a request's reads it.
		atomic<steady_clock::time_point> LastServerUpdate;
		atomic<bool> Held{};//a registered instance's:  it lasts as long as its socket, however quiet that is.
		bool IsInitialRequest{};
		α IsLive()Ι->bool{ return Held || Expiration.load()>steady_clock::now(); }
		α NewExpiration()Ι->steady_clock::time_point;
	private:
		SessionInfo( SessionPK sessionPK, str UserEndpoint, bool hasSocket )ι;
		α Slide()ι->void;
		α Answered( steady_clock::duration timeToLive )ι->void;
		α ClaimAsk()ι->bool;//a copy whose server is due to be asked about it:  true to one caller, who asks.
		struct Origin{ wp<ISessionAuthority> Server; atomic<steady_clock::time_point> AskAt; };
		up<Origin> _origin;//a copy's;  null for one minted here.
		friend struct Sessions;
	};

	//The web sessions of one listener, and the sockets open on it.  An app has one (App::Server, Opc::Gateway and Opc::Server each
	//WebSessions()), which it hands its IRequestHandler:  two listeners in a process know of each other's sessions as two processes
	//would, by asking.  A host of two roles on one listener (OpcHub) gives both the same.
	//A session ends one way, whether removed, found lapsed or trimmed:  out of the map, the sockets on it closed, OnEnded's listeners told.
	struct Sessions final : noncopyable, std::enable_shared_from_this<Sessions>{
		struct UpsertAwait;
		α Add( UserPK userPK, string&& endpoint, bool isSocket, UserPK mintedBy={} )ι->sp<SessionInfo>;
		α Add( const Web::FromServer::SessionInfo& minted, const sp<ISessionAuthority>& server )ι->sp<SessionInfo>;//one `server` minted, known here before a request names it.
		α Find( SessionPK sessionId )ι->sp<SessionInfo>;
		//Find, and slide a still-live session's expiration to NewExpiration() - a day for a socket-backed one.  No endpoint
		//check:  the caller vouches for the asker (the AppServer's SessionInfo handler, for a registered app instance).  An
		//expired session is null, as UpdateExpiration has it:  answered as found, a split gateway revived it
		//(reviews-issue/pre-auth-pass.md #4).
		α Extend( SessionPK sessionId, bool hasSocket=false )ι->sp<SessionInfo>;
		//For a socket, on each message either way:  slides its session, and for a copy asks its server when that is due.  False once the
		//session has ended, or another has its id.
		α Use( const sp<SessionInfo>& session )ι->bool;
		α Remove( SessionPK sessionId )ι->bool;
		α Remove( const flat_set<SessionPK>& sessionIds )ι->void;//ended at the server that minted them.
		using EndedListener = function<void(const flat_set<SessionPK>&)>;
		α OnEnded( EndedListener listener )ι->void;//called on the thread that ended them, no lock held.
		Ω RestSessionTimeout()ι->steady_clock::duration;
		//The user a session minted for a caller with no Authorization takes (#483):  the AppServer's /access/guest, which it resolves and
		//keeps current (apps/AppServer/src/Guest.cpp), this library knowing nothing of access;  empty, as shipped, mints an anonymous one.
		α Guest()Ι->UserPK{ return UserPK{ _guest.load() }; }
		α SetGuest( UserPK userPK )ι->void{ _guest = userPK.Value; }
		α Get()ι->vector<sp<SessionInfo>>;
		α Sockets()ι->vector<sp<IWebsocketSession>>;
		α HasSocket( SocketId id )Ι->bool;//for tests.
	private:
		α Create( UserPK userPK, str endpoint, bool isSocket )ι->sp<SessionInfo>;//not yet in _sessions.
		α Upsert( sp<SessionInfo>& info )ι->void;//info:  the map's own, on return.
		α UpdateExpiration( SessionPK sessionId, str userEndpoint, bool socket )ε->sp<SessionInfo>;
		α Slide( SessionPK sessionId, const function<bool(SessionInfo&)>& admit )ι->sp<SessionInfo>;
		α Ask( sp<SessionInfo> copy, SL sl )ε->AnyVoidTask;//of the server that minted it:  throws NotFound where the session has ended there, and it has then ended here.
		α AskDetached( sp<SessionInfo> copy )ι->VoidTask;
		α EndLapsed( SessionPK sessionId )ι->void;
		α Trim()ι->void;
		α End( const flat_set<SessionPK>& sessionIds )ι->void;//they are out of _sessions.

		concurrent_flat_map<SessionPK,sp<SessionInfo>> _sessions;
		concurrent_flat_map<SocketId,wp<IWebsocketSession>> _sockets;//a SocketRegistration each.
		atomic<UserPK::Type> _guest{};
		vector<EndedListener> _endedListeners; mutex _endedMutex;
		friend struct SocketRegistration;
	};

	//The session of an Authorization header, minted where it names none.  One that names a session answers one of three:
	//- found, the session:  this process's, or its copy of the server's that minted it, and nobody's under the id where that server
	//  says it has ended;
	//- not found:  a null, or where `throw_` is set an exception of status 404;
	//- not known, that server not answering:  an exception of status 503, and nothing kept, so the next request asks again.
	struct Sessions::UpsertAwait : TAwait<sp<SessionInfo>>, noncopyable{
		using base = TAwait<sp<SessionInfo>>;
		UpsertAwait( sp<Sessions> sessions, str authorization, str endpoint, bool socket, sp<ISessionAuthority> authority, bool throw_=true, SRCE )ι:base{sl}, _sessions{move(sessions)}, _authority{move(authority)}, _authorization{authorization}, _endpoint{endpoint}, _socket{socket}, _throw{throw_}{}
		α Suspend()ι->void override{ Run(); }
	private:
		α Run()ι->VoidTask;
		sp<Sessions> _sessions; sp<ISessionAuthority> _authority; string _authorization; string _endpoint; bool _socket; bool _throw;
	};

	//A socket's entry in its listener's Sessions, which the socket owns:  the entry refers to it weakly, so it neither keeps the socket
	//nor outlives it.
	struct SocketRegistration final : noncopyable{
		SocketRegistration( sp<Sessions> sessions, const sp<IWebsocketSession>& socket )ι;
		~SocketRegistration();
		const sp<Sessions> Owner;
	private:
		const SocketId _id;
	};
}