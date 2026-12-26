#include "HubAppClient.h"
#include <jde/app/server/LocalClient.h>
#include <jde/app/server/WebServer.h>
#include <jde/app/server/awaits/AddSessionAwait.h>

namespace Jde::Opc::Hub{
	α HubAppClient::SessionInfoAwait( SessionPK id, bool hasSocket, SL sl )ι->up<TAwait<Web::FromServer::SessionInfo>>{
		return mu<CompletedAwait<Web::FromServer::SessionInfo>>( [id, hasSocket, sl]{
			auto info = App::Server::WebSessions()->Extend( id, hasSocket );
			if( !info )//NotFound, as the AppServer answers over the socket:  no such session, not could not ask.
				throw Exception{ sl, ExceptionArgs{EHttpStatus::NotFound}, "[{}] Session not found.", hex(id) };
			return Web::Server::ToProto( *info );
		}, sl );
	}
	α HubAppClient::QLServer()Ε->sp<QL::IQL>{
		return App::Server::QLPtr();
	}
	α HubAppClient::PublicKey()Ι->const Crypto::PublicKey&{
		return App::Server::AppClient()->PublicKey();
	}
	α HubAppClient::Login( Web::Jwt&& jwt, SL sl )ε->up<TAwait<Web::FromServer::SessionInfo>>{
		return App::Server::AppClient()->Login( move(jwt), sl );
	}
	α HubAppClient::AddSession( str domain, str loginName, Access::ProviderPK providerPK, str userEndPoint, bool isSocket, SL sl )ε->up<TAwait<Web::FromServer::SessionInfo>>{
		return mu<App::Server::AddSessionAwait>( domain, loginName, providerPK, userEndPoint, isSocket, Jde::UserPK{}, sl );
	}
}