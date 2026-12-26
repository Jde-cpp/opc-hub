#pragma once
#include <jde/web/server/Sessions.h>
#include <jde/web/client/proto/Web.FromServer.pb.h>

namespace Jde::Web::Server{
	Ξ ToProto( const Web::Server::SessionInfo& session )ι->FromServer::SessionInfo{
		FromServer::SessionInfo proto;
		proto.set_expires_in_ms( std::max<int64_t>(0, duration_cast<std::chrono::milliseconds>(session.Expiration.load()-steady_clock::now()).count()) );
		proto.set_session_id( session.SessionId );
		proto.set_user_pk( session.UserPK.Value );
		proto.set_user_endpoint( session.UserEndpoint );
		proto.set_has_socket( session.HasSocket );
		proto.set_is_guest( session.IsGuest );
		return proto;
	}
}