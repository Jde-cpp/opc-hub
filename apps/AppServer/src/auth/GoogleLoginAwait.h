#pragma once
#include <jde/fwk/co/Await.h>
#include <jde/web/Jwt.h>

namespace Jde::App::Server{
	//The keys Google signs with, its JWKS.  They are fetched when a token names one that isn't here:  Google rotates them.
	α SetGoogleKeys( sp<const jobject> jwks )ι->void;//visible for testing.

	struct GoogleLoginAwait : TAwaitEx<UserPK,TAwait<UserPK>::Task>{
		using base = TAwaitEx<UserPK,TAwait<UserPK>::Task>;
		GoogleLoginAwait( Web::Jwt jwt, SRCE ):base{sl},_jwt{ move(jwt) }{}
	private:
		α Execute()ι->TAwait<UserPK>::Task;

		Web::Jwt _jwt;
	};
}