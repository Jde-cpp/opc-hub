#include "IdentityLoadAwait.h"
#include <jde/fwk/co/AllAwait.h>
#include <jde/access/types/Group.h>
#include <jde/access/types/User.h>
#include <jde/ql/IQL.h>

#define let const auto

namespace Jde::Access{
	α IdentityLoadAwait::Load()ι->VoidTask{
		try{
			auto identitiesQuery = _ql->QueryArray( "identities{ id deleted name is_group }", {}, _executer, true, _sl );
			auto groupsQuery = _ql->QueryArray( "groups{ id deleted groupMembers{id isGroup} }", {}, _executer, true, _sl );
			let [values, jgroups] = co_await All( *identitiesQuery, *groupsQuery );//at once (#345).  Two reads, so a group or a member made between them is in the groups alone (#292):  each says what it is, and none is looked up.
			Identities identities;
			for( let& value : values ){
				let& identity = Json::AsObject( value );
				let isGroup = Json::AsBool(identity, "is_group");
				let name = Json::AsString( identity, "name" );
				let pk{ Json::AsNumber<IdentityPK::Type>(identity, "id") };
				let deleted = Json::FindTimePoint( identity, "deleted" ).has_value();
				if( isGroup )
					identities.Groups.emplace( GroupPK{pk}, Group{GroupPK{pk}, deleted} );
				else
					identities.Users.emplace( UserPK{pk}, User{UserPK{pk}, name, deleted} );
			}
			for( let& value : jgroups ){
				let& group = Json::AsObject(value);
				const GroupPK groupPK{ Json::AsNumber<GroupPK::Type>(group, "id") };
				auto p = identities.Groups.try_emplace( groupPK, Group{groupPK, Json::FindTimePoint(group, "deleted").has_value()} ).first;
				for( let& jmember : Json::AsArray(group, "groupMembers") ){
					let& member = Json::AsObject( jmember );
					let memberPK{ Json::AsNumber<IdentityPK::Type>(member, "id") };
					p->second.Members.emplace( Json::AsBool(member, "isGroup") ? IdentityPK{GroupPK{memberPK}} : IdentityPK{UserPK{memberPK}} );
				}
			}
			Resume( std::move(identities) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}