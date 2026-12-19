#include <jde/web/server/auth/JwtLoginAwait.h>
#include <jde/fwk/co/AnyAwait.h>
#include <jde/access/server/awaits/LoginAwait.h>
#include "GoogleLoginAwait.h"

#define let const auto
namespace Jde::Web::Server{
	α JwtLoginAwait::Execute()ι->TAwait<UserPK>::Task{
		try{
			UserPK userPK{};
			if( !_appClient->IsLocal() ){
				auto login = _appClient->Login( move(_jwt), _sl );
				userPK = { (co_await Any(*login)).user_pk() };
			}
			else if( _jwt.Iss()=="https://accounts.google.com" )
				userPK = co_await GoogleLoginAwait( move(_jwt) );
			else{
				//This server signs a certless token for any session that asks (GetJwt), and the hub's collector is enrolled
				//under the same key:  as a key login it was the collector's (reviews-issue/pre-auth-pass.md #2).  Such a token
				//is presented to an OPC server, which checks it with IApp::Verify, never here.
				THROW_IF( _jwt.Certificate.empty() && _jwt.PublicKey==_appClient->PublicKey(), "A token this server signed is no login." );
				Crypto::Verify( _jwt.PublicKey, _jwt.HeaderBodyEncoded, _jwt.Signature );
				userPK = co_await Access::Server::LoginAwait( move(_jwt.PublicKey), move(_jwt.Certificate), move(_jwt.Description), {} );//name/slug derive from the certificate at enrollment.
			}
			ResumeScaler( userPK );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}