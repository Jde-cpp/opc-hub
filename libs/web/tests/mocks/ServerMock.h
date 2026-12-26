#pragma once
#include "HttpRequestAwait.h"
#include <jde/web/server/IRequestHandler.h>
#include <thread>

namespace Jde::Web::Server{ struct IWebsocketSession; }
namespace Jde::Web::Mock{
	using namespace Jde::Web::Server;
	const string Host{ "127.0.0.1" };//not localhost:  Windows tries its ::1 first, which the IPv4 listener refuses only after some 2 s.
	constexpr PortType Port{ 5005 };
	α Start( jobject settings )ε->void;
	α Stop()ι->void;
	α AppClient()ι->sp<ISessionAuthority>;
	α Handler()ι->IRequestHandler&;//the started server's.
	α WebSessions()ι->const sp<Sessions>&;//its sessions.
	//A 3rd party (an AppServer) that is *not* local, so a session id Sessions doesn't hold is asked of it, and a copy asked about
	//again.  AppClient() can't drive either - its IsLocal() is true.  A copy holds it weakly:  the test keeps it.
	using SessionAnswer = function<Web::FromServer::SessionInfo( SessionPK sessionId, bool hasSocket )>;//may throw, as the AppServer refuses.
	α AppServer( SessionAnswer answer )ι->sp<ISessionAuthority>;
	//#4: one that answers for a session minted at userEndpoint, expiring expiresIn from now.
	α ForeignAppClient( string userEndpoint, UserPK userPK={7}, steady_clock::duration expiresIn=1h )ι->sp<ISessionAuthority>;
	//#10: a 3rd party whose SessionInfoAwait *fails*, with a caller-chosen status - NotFound is "no such session", anything else is
	//"could not ask".  The gateway must cache anonymous only for the first.
	α FailingAppClient( EHttpStatus status )ι->sp<ISessionAuthority>;
	α Gzip( sv text )ι->string;
	α LastSocketEndpoint()ι->string;//the address the listener handed the last socket session it accepted

	struct RequestHandler final : IRequestHandler{
		RequestHandler( jobject settings, sp<ISessionAuthority> appServer=AppClient() )ι: IRequestHandler{ settings, move(appServer), ms<Sessions>() }{}
		α HandleRequest( HttpRequest&& req, SRCE )ι->up<IHttpRequestAwait> override{ return mu<HttpRequestAwait>( move(req), sl ); }
		α QLServer()ι->sp<QL::IQL> override;
		α Schemas()ι->const vector<sp<DB::AppSchema>>& override{ return _schemas; }
		α WebsocketSession( sp<ISocketStream>&& stream, TRequestType req, tcp::endpoint userEndpoint, uint32 connectionIndex )ι->sp<Server::IWebsocketSession> override;

		α Query( QL::RequestQL&&, UserPK, bool, SL )ε->up<TAwait<jvalue>>{ ASSERT(false); return {}; }
	private:
		vector<sp<DB::AppSchema>> _schemas;
	};
}