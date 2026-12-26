#include <jde/web/server/IRequestHandler.h>
#include <jde/web/Tls.h>

namespace Jde::Web::Server{

	IRequestHandler::IRequestHandler( jobject settings, sp<ISessionAuthority> authority, sp<Sessions> sessions )ι:
		_authority{ move(authority) },
		_sessions{ move(sessions) },
		_ctx{ TlsContext(ssl::context::tls_server) },
		_settings{ settings }
	{}

	α IRequestHandler::WebsocketSession( sp<ISocketStream>&&, TRequestType, tcp::endpoint, uint32 )ι->sp<IWebsocketSession>{
		return {};
	}
	α IRequestHandler::BlockTillStarted()ε->void{
		while( _started.load()==EStartState::None )
			_started.wait( EStartState::None );
		if( _started.load()==EStartState::Failed )//#11: the exit Server::Start's ε always implied.
			throw Exception{ SRCE_CUR, ExceptionArgs{ELogTags::Server|ELogTags::Http, 0, EHttpStatus::ServiceUnavailable}, "Web server could not start: {}", _startError };
	}
	α IRequestHandler::Start()ι->void{
		_started.store( EStartState::Started );
		_started.notify_all();
	}
	α IRequestHandler::FailStart( string&& why )ι->void{
		_startError = move( why );//before the store: the release/acquire pair on _started is what publishes it to BlockTillStarted.
		_started.store( EStartState::Failed );
		_started.notify_all();
	}
	α IRequestHandler::Stop( bool, SL )ι->void{
		_started.store( EStartState::None );
		_started.notify_all();
	}
}