#include <jde/app/web/IAppRequestHandler.h>
#include <jde/access/AccessException.h>
#include <jde/access/IAcl.h>
#include <jde/app/web/SettingQL.h>
#include <jde/db/meta/AppSchema.h>

#define let const auto

namespace Jde::App{
	Ω userName( UserPK userPK, const vector<sp<DB::AppSchema>>& schemas )ι->string{
		return schemas.empty() || !schemas.front()->Authorizer ? std::to_string( userPK.Value ) : schemas.front()->Authorizer->UserName( userPK );
	}
	α IAppRequestHandler::Denial( const Exception& e )ι->string{
		let denial = dynamic_cast<const Access::AccessException*>( &e );
		return denial ? Ƒ( "[{}]{}", userName(denial->Executer, Schemas()), denial->what() ) : string{};
	}
	α IAppRequestHandler::ServerSettings()ε->jobject{
		return { {"restSessionTimeout", ServerSetting("restSessionTimeout", *_app)}, {"connectionId", ServerSetting("serverConnection", *_app)} };
	}
}