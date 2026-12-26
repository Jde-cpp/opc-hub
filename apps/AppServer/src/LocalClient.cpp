#include <jde/app/server/LocalClient.h>
#include <jde/access/Authorize.h>
#include "auth/JwtLoginAwait.h"

namespace Jde::App{
	sp<Server::LocalClient> _appClient = ms<Server::LocalClient>();
	α Server::AppClient()ι->sp<LocalClient>{ return _appClient; }
	sp<Access::Authorize> _authorizer = ms<Access::Authorize>( "App" );
	α Server::Authorizer()ι->sp<Access::Authorize>{ return _authorizer; }

namespace Server{
	α LocalClient::InitLogging()ι->void{
		Logging::Add<ProtoLog>( "proto" );
		Logging::Init();
	}
	α LocalClient::Login( Web::Jwt&& jwt, SL sl )ε->up<TAwait<Web::FromServer::SessionInfo>>{
		return mu<JwtLoginAwait>( move(jwt), _publicKey, sl );
	}
}}