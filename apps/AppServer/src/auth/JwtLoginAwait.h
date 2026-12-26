#pragma once
#include <jde/fwk/co/Await.h>
#include <jde/web/Jwt.h>
#include <jde/web/client/proto/Web.FromServer.pb.h>

namespace Jde::App::Server{
	//The user a token signs in, Google's or an enrolled key's.  The answer has no more than the user_pk:  who asked mints the session.
	struct JwtLoginAwait final : TAwaitEx<Web::FromServer::SessionInfo,TAwait<UserPK>::Task>{
		using base = TAwaitEx<Web::FromServer::SessionInfo,TAwait<UserPK>::Task>;
		JwtLoginAwait( Web::Jwt&& jwt, Crypto::PublicKey ownKey, SRCE )ι: base{ sl }, _jwt{ move(jwt) }, _ownKey{ move(ownKey) }{}
	private:
		α Execute()ι->TAwait<UserPK>::Task override;
		Web::Jwt _jwt;
		const Crypto::PublicKey _ownKey;//what this server signs with.
	};
}