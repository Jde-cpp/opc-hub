#include <jde/web/server/QueryClientAwait.h>
#include <jde/web/server/IWebsocketSession.h>

namespace Jde::Web::Server{
	α QueryClientAwait::Suspend()ι->void{
		IWebsocketSession::Send( _session, move(_query), _executer, _h, _sl );
	}
}