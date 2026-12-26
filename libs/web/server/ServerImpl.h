#pragma once
#include "Streams.h"
#include <jde/web/server/HttpRequest.h>
#include <jde/web/server/Server.h>
#include <jde/web/server/usings.h>
#include <jde/web/server/IRequestHandler.h>

namespace Jde::DB{ struct AppSchema; }
namespace Jde::Web::Server{
namespace Internal{
	α Start( sp<IRequestHandler> handler )ε->void;
	α Stop( sp<IRequestHandler>&& handler, bool terminate, SL sl )ι->void;
	α ConnectionCount( IRequestHandler& handler )ι->uint;//its http connections, open or closing;  an upgraded one is its socket session's.
	α NextConnectionIndex()ι->uint32;//process-wide:  SubscribeLog and the log lines tell sockets apart by it, whatever their listener.
}

	α SendOptions( const HttpRequest&& req )ι->http::response<http::string_body>;
}