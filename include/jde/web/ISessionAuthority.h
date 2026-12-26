#pragma once
#include <jde/fwk/co/Await.h>

namespace Jde::Web{
	namespace FromServer{ class SessionInfo; }
	struct Jwt;
	//Who signs a listener's users in, and says whether a session it didn't mint is live:  the AppServer, by way of each app's App::IApp.
	struct ISessionAuthority{
		virtual ~ISessionAuthority()=default;
		β IsLocal()Ι->bool{ return false; }//this process:  the listener's sessions are all there are, and it is asked of none.
		β Login( Jwt&& jwt, SRCE )ε->up<TAwait<FromServer::SessionInfo>> =0;//the user a token is for, the answer's user_pk.
		β SessionInfoAwait( SessionPK sessionId, bool hasSocket=false, SRCE )ε->up<TAwait<FromServer::SessionInfo>> =0;//none where it can't be asked.
	};
}