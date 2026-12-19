#pragma once
#include <jde/db/usings.h>
#include <jde/fwk/co/Await.h>
#include <jde/fwk/co/Task.h>
#include <jde/ql/IQLSession.h>

namespace Jde::App{ struct IApp; }
namespace Jde::Web{ struct Jwt; }
namespace Jde::Web::FromServer{ class SessionInfo; }
//Holds web session information.
namespace Jde::Web::Server{
	struct SessionInfo;
	namespace Sessions::Internal{ α CreateSession( UserPK userPK, str endpoint, bool isSocket, bool add )ι->sp<SessionInfo>; }
	struct SessionInfo final : QL::IQLSession{
		SessionInfo()ι=default;
		SessionInfo( SessionPK sessionPK, steady_clock::time_point expiration, Jde::UserPK userPK, str userEndpointAddress, bool hasSocket )ι;

		SessionPK SessionId;
		string UserEndpoint;
		Jde::UserPK MintedBy;//the account that signed UserPK in - a stand-alone gateway, over the AppServer socket (AddSession, Login) - which may end it (SessionGraphQL::Purge).
		bool HasSocket;//before Expiration
		steady_clock::time_point Expiration;
		steady_clock::time_point LastServerUpdate;
		bool IsInitialRequest{};
		α NewExpiration()Ι->steady_clock::time_point;
	private:
		SessionInfo( SessionPK sessionPK, str UserEndpoint, bool hasSocket )ι;
		friend α Sessions::Internal::CreateSession( Jde::UserPK, str, bool, bool )ι->sp<SessionInfo>;
	};

	//TODO - change to GraphQL.
	namespace Sessions{
		α Add( UserPK userPK, string&& endpoint, bool isSocket, UserPK mintedBy={} )ι->sp<SessionInfo>;
		α Find( SessionPK sessionId )ι->sp<SessionInfo>;
		//Find, and slide a still-live session's expiration to NewExpiration() - a day for a socket-backed one.  No endpoint
		//check:  the caller vouches for the asker (the AppServer's SessionInfo handler, for a registered app instance).  An
		//expired session is null, as UpdateExpiration has it:  answered as found, a split gateway revived it
		//(reviews-issue/pre-auth-pass.md #4).
		α Extend( SessionPK sessionId )ι->sp<SessionInfo>;
		α Remove( SessionPK sessionId )ι->bool;
		α RestSessionTimeout()ι->steady_clock::duration;
		//The user a session minted for a caller with no Authorization takes (#483):  the AppServer's /access/guest, which it resolves and
		//keeps current (apps/AppServer/src/Guest.cpp), this library knowing nothing of access;  empty, as shipped, mints an anonymous one.
		α Guest()ι->UserPK;
		α SetGuest( UserPK userPK )ι->void;
		α Get()ι->vector<sp<SessionInfo>>;

		struct UpsertAwait : TAwait<sp<SessionInfo>>, noncopyable{
			using base = TAwait<sp<SessionInfo>>;
			UpsertAwait( str authorization, str endpoint, bool socket, sp<App::IApp> appClient, bool throw_=true, SRCE )ι:base{sl}, _appClient{move(appClient)}, _authorization{authorization}, _endpoint{endpoint}, _socket{socket}, _throw{throw_}{}
			α Suspend()ι->void override{ Run(); }
		private:
			α Run()ι->VoidTask;
			sp<App::IApp> _appClient; string _authorization; string _endpoint; bool _socket; bool _throw;
		};
	}
}