#include <jde/web/client/socket/ClientSocketAwait.h>
#include <jde/web/client/socket/IClientSocketSession.h>

namespace Jde::Web::Client{
	α IClientSocketVoidAwait::SessionId()ι->SessionPK{ return _session->Id(); }

	α IClientSocketVoidAwait::Send( PendingTask&& task, SL sl )ι->void{
		IClientSocketSession::Send( _session, move(_request), _requestId, move(task), sl );
	}
}