#pragma once
#include <jde/app/web/IAppRequestHandler.h>

namespace Jde::Web::Server{ struct HttpRequest; struct IHttpRequestAwait; struct IWebsocketSession;struct ISocketStream; }
namespace Jde::Opc::Gateway{
	α StartWebServer( jobject&& settings )ε->void;
	α StopWebServer( bool terminate, SL sl )ι->void;
	struct GatewaySocketSession;
	namespace Server{
		α Accept( sp<Web::Server::ISocketStream>&& stream, Web::Server::TRequestType req, tcp::endpoint userEndpoint, uint32 connectionIndex )ι->sp<GatewaySocketSession>;//an opc-protocol socket, made and registered - the gateway's handler, and a host's (OpcHub) on the gateway's path.
		α RemoveSession( uint socketSessionId )ι->void;
		α Shutdown( bool terminate, SL sl )ι->void;//close every registered socket - what the gateway's own listener does before stopping; a host without that listener registers this.
	}
	struct RequestHandler final : App::IAppRequestHandler{
		RequestHandler( jobject settings, sp<App::IApp> appClient, sp<Web::Server::Sessions> sessions, sp<QL::IQL> ql )ι: App::IAppRequestHandler{ move(settings), move(appClient), move(sessions) }, _ql{ move(ql) }{}
		α HandleRequest( Web::Server::HttpRequest&& req, SRCE )ι->up<Web::Server::IHttpRequestAwait> override;
		α WebsocketSession( sp<Web::Server::ISocketStream>&& stream, Web::Server::TRequestType req, tcp::endpoint userEndpoint, uint32 connectionIndex )ι->sp<Web::Server::IWebsocketSession> override;
		α QLServer()ι->sp<QL::IQL> override{ return _ql; }
		α Schemas()ι->const vector<sp<DB::AppSchema>>& override;
	private:
		sp<QL::IQL> _ql;
	};
}