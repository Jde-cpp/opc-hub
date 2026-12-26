#pragma once
#include <boost/asio/ssl/context.hpp>
#include <jde/fwk/crypto/CryptoSettings.h>
#include <jde/web/ISessionAuthority.h>
#include "usings.h"

namespace Jde::DB{ struct AppSchema; }
namespace Jde::QL{ struct IQL; }
namespace Jde::Web::Server{
	struct HttpRequest; struct IHttpRequestAwait; struct IWebsocketSession;struct ISocketStream; struct Listener; struct Sessions;
	//One listener's:  its settings, certificate and web sessions, and while it listens the Listener.  An app's is an App::IAppRequestHandler.
	struct IRequestHandler{
		IRequestHandler( jobject settings, sp<ISessionAuthority> authority, sp<Sessions> sessions )ι;
		virtual ~IRequestHandler()=default; //msvc error
		β HandleRequest( HttpRequest&& req, SRCE )ι->up<IHttpRequestAwait> =0;
		β QLServer()ι->sp<QL::IQL> =0;
		β Schemas()ι->const vector<sp<DB::AppSchema>>& =0;
		β WebsocketSession( sp<ISocketStream>&& stream, TRequestType req, tcp::endpoint userEndpoint, uint32 connectionIndex )ι->sp<IWebsocketSession>;//null as is:  the upgrade is declined and the connection closed (Internal::RunSocketSession).
		β ServerSettings()ε->jobject{ return {}; }//what GET /serverSettings says beside whether the caller's session is `active`.
		β Denial( const Exception& /*e*/ )ι->string{ return {}; }//the client's words for an `e` that refused a user;  empty where it isn't one.

		α Authority()Ι->const sp<ISessionAuthority>&{ return _authority; }
		α WebSessions()Ι->const sp<Sessions>&{ return _sessions; }
		α Context()ι->ssl::context&{ return _ctx; }
		α Start()ι->void;
		α FailStart( string&& why )ι->void;
		α Stop( bool terminate, SL sl )ι->void;
		α BlockTillStarted()ε->void;

		struct WebServerSettings{
			WebServerSettings( jobject settings )ι:_crypto{Json::FindDefaultObject(settings, "ssl")}, _settings(move(settings)){}
			α Address()Ι->string{ return Json::FindString(_settings, "address" ).value_or( "0.0.0.0" ); }
			α Port()Ι->PortType{ return Json::FindNumber<PortType>(_settings, "port" ).value_or( 6809 ); }
			α IoTimeout()Ι->Duration{ return Json::FindDuration(_settings, "ioTimeout" ).value_or( 30s ); }//how long an http peer may take:  over its TLS handshake, to send a request, and to take the next part of the response.
			α Crypto()Ι->const Crypto::CryptoSettings&{ return _crypto; }
		private:
			Crypto::CryptoSettings _crypto;
			jobject _settings;
		};
		α Settings()Ι->const WebServerSettings&{ return _settings; }
	private:
		friend struct Listener;
		sp<ISessionAuthority> _authority;
		sp<Sessions> _sessions;
		sp<Listener> _listener;//from Server::Start to Stop.
		ssl::context _ctx;
		WebServerSettings _settings;
		enum class EStartState : uint8{ None, Started, Failed };//a flag could not say "failed", which is why BlockTillStarted had no way out.
		atomic<EStartState> _started{ EStartState::None };
		string _startError;//written before the Failed store, read after the matching load - the atomic's release/acquire is what publishes it.
	};
}