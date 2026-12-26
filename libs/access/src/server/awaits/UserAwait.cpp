#include "UserAwait.h"
#include <jde/db/IDataSource.h>
#include <jde/db/generators/Statement.h>
#include <jde/db/meta/Column.h>
#include <jde/db/meta/Table.h>
#include <jde/ql/QLAwait.h>
#include <jde/ql/types/FilterQL.h>
#include "../serverInternal.h"
#define let const auto


namespace Jde::Access::Server{
	α UserAwait::GroupStatement()->DB::Statement{
		let& identityTable = GetTable( "identities" );
		auto pk = identityTable.GetPK();
		let& groupDBTable = GetTable( "groups" );
		DB::Statement statement;
		auto& groupTable = _query.GetTable( "groups" );
		let memberIdColumn = groupDBTable.GetColumnPtr( "member_id" );
		groupTable.Columns.emplace_back( QL::ColumnQL{"memberId", memberIdColumn} );

		//the user is the aliased identity, so the group's own row takes the `groups` child's filters - `groups(deleted:null)`
		statement.From+={ pk, "users_", memberIdColumn, {}, true };
		statement.From+={ groupDBTable.SurrogateKeys[0], pk, true };
		if( let key = _query.FindKey(); key )
			statement.Where += DB::WhereClause{ {"users_", key->IsPK() ? pk : identityTable.GetColumnPtr("slug")}, DB::Value::FromKey(*key).Variant };
		statement.Where += QL::ToWhereClause( groupTable, identityTable );
		statement.Select.TryAdd( memberIdColumn );
		for( auto& c : groupTable.Columns ){//DBColumn is what TableQL::SetResult maps a selected column back by - unset, `groups{ id }` came back [{}]
			c.DBColumn = c.JsonName=="memberId" ? memberIdColumn : c.JsonName=="id" ? pk : identityTable.GetColumnPtr( DB::Names::FromJson(c.JsonName) );
			statement.Select.TryAdd( c.DBColumn );
		}
		return statement;
	}
	α UserAwait::QueryGroups()ι->QL::QLAwait<jarray>::Task{
		try{
			auto groupStatement = GroupStatement();
			auto groupInfo = co_await QL::QLAwait<jarray>{ move(_query.GetTable("groups")), move(groupStatement), _executer, _sl };
			QueryTables( move(groupInfo) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	α UserAwait::QueryTables( jarray groups )ι->QL::QLAwait<jvalue>::Task{
		try{
			_query.Tables.clear();
			_query.ReturnRaw = true;
			let keyAlone = IsKeyAlone( _query );
			let addedId = !keyAlone && _query.AddColumn( "id" );//the groups are matched to their user by it, so it is taken out below (access-review4 #22).
			auto userInfo = keyAlone ? jobject{} : co_await QL::QLAwait<jvalue>( move(_query), {}, _executer, _sl );
			if( !userInfo.is_null() ){
				Json::Visit( userInfo, [&](jobject& user){
					let userPK = keyAlone ? optional<UserPK::Type>{} : QL::AsId<UserPK::Type>( user );
					jarray userGroups;
					for( auto v=groups.begin(); v!=groups.end(); ){
						auto& group = v->as_object();
						if( let memberId = Json::AsNumber<UserPK::Type>( group, "memberId" ); !userPK || memberId==*userPK ){
							group.erase( "memberId" );
							userGroups.push_back( move(group) );
							v = groups.erase( v );
						}else
							v = std::next(v);
					}
					user["groups"] = userGroups;
					if( addedId )
						user.erase( "id" );
				} );
			}
			Resume( move(userInfo) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}