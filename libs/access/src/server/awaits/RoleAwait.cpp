#include <jde/access/server/awaits/RoleAwait.h>
#include <jde/db/IDataSource.h>
#include <jde/db/names.h>
#include <jde/db/generators/InsertClause.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/db/meta/Table.h>
#include <jde/db/awaits/ExecuteAwait.h>
#include <jde/db/awaits/SelectAwait.h>
#include <jde/db/Row.h>
#include <jde/fwk/chrono.h>
#include <jde/fwk/co/AnyAwait.h>
#include <jde/ql/ql.h>
#include <jde/ql/IQL.h>
#include <jde/ql/LocalSubscriptions.h>
#include <jde/ql/QLAwait.h>
#include <jde/ql/types/TableQL.h>
#include <jde/access/Authorize.h>
#include "../serverInternal.h"
#include "../../accessInternal.h"

#define let const auto
namespace Jde::Access::Server{

	//{ mutation addRole(id:42, allowed:255, denied:0, resource:{slug:"users"}) }
	//{ mutation addRole(id:11, role:{id:13}) }
	//{ mutation addRole(slug:"sa", role:{slug:"viewer"}) } - the seed's spelling, release.roles.
	//Suspend is noexcept, so nothing here may throw:  the arg shapes are checked, not asserted - a non-object `role` or
	//`permissionRight` from a client used to reach Json::AsObject and take the process down (access-review3 #7).  The args live
	//on the await rather than this frame:  the coroutines take them by reference, and AddPermission reads `rights` again after
	//its admin check, which suspends when the schema's authorizer is remote.
	α RoleMAwait::Start()ι->void{
		_args = _mutation.ExtrapolateVariables();
		if( auto id = _mutation.FindId<RolePK::Type>(); id )
			Dispatch( RolePK{*id} );
		else if( auto slug = _mutation.FindPtr<jstring>("slug"); slug )
			Resolve( string{*slug} );
		else
			ResumeExp( Exception{"Invalid mutation, expecting the role's id or slug."} );
	}
	Ω roleBySlug( const DB::Table& roles )ι->string{ return Ƒ( "select {} from {} where slug=?", roles.GetPK()->Name, roles.DBName ); }
	α RoleMAwait::Resolve( string slug )ι->DB::ScalerAwaitOpt<RolePK::Type>::Task{
		try{
			auto pk = co_await DS().ScalerOpt<RolePK::Type>( {roleBySlug(GetTable("roles")), {DB::Value{slug}}} );
			THROW_IFX( !pk, Exception(_sl, ELogLevel::Debug, "Role '{}' not found.", slug) );
			Dispatch( RolePK{*pk} );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	//The notification the listener updates the cache from reads ids (AccessListener::RoleChanged), so a slug-keyed mutation is
	//rewritten to the pks it resolved to before it is published - here for the role, in ResolveChildren for its members.
	α RoleMAwait::Dispatch( RolePK rolePK )ι->void{
		_mutation.Args["id"] = rolePK.Value;
		_mutation.Args.erase( "slug" );
		let rights = _args.if_contains( "permissionRight" );
		if( auto role = _args.if_contains("role"); role && role->is_object() )
			Members( rolePK, role->get_object() );
		else if( rights && rights->is_object() && _mutation.Type==QL::EMutationQL::Remove )
			RemovePermission( rolePK );
		else if( rights && rights->is_object() )
			AddPermission( rolePK, rights->get_object() );
		else
			ResumeExp( Exception{"Invalid mutation, expecting object 'role' or 'permissionRight'."} );
	}
	//`role:{id:N}`, `{id:[…]}`, `{slug:"viewer"}` or `{slug:[…]}` - ids go straight to the members step, slugs through a lookup each.
	Ω childSlugs( const jobject& childRole )ε->vector<string>{
		vector<string> y;
		if( auto slug = childRole.if_contains("slug"); slug )
			y = slug->is_array() ? Json::FromArray<string>( slug->get_array() ) : vector<string>{ string{Json::AsString(childRole, "slug")} };
		return y;
	}
	α RoleMAwait::Members( RolePK parentRolePK, const jobject& childRole )ι->void{
		try{
			TestAccessAdmin( "roles", _userPK, _sl );//TestAddRoleMember in AddMembers is only the cycle check - the executer gate is here, as in AclQLAwait::InsertRole.
			_children.clear();
			if( let ids = childRole.if_contains("id"); ids )
				Json::Visit( *ids, [&](const jvalue& v){ _children.push_back( RolePK{Json::AsNumber<RolePK::Type>(v)} ); } );
			if( auto slugs = childSlugs(childRole); slugs.size() )
				ResolveChildren( parentRolePK, move(slugs) );
			else if( _children.empty() )
				ResumeExp( Exception{"Invalid mutation, expecting 'id' or 'slug' in role."} );
			else if( _mutation.Type==QL::EMutationQL::Remove )
				RemoveMembers( parentRolePK );
			else
				AddMembers( parentRolePK );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	α RoleMAwait::ResolveChildren( RolePK parentRolePK, vector<string> slugs )ι->DB::ScalerAwaitOpt<RolePK::Type>::Task{
		try{
			let sql = roleBySlug( GetTable("roles") );
			for( let& slug : slugs ){
				auto pk = co_await DS().ScalerOpt<RolePK::Type>( {sql, {DB::Value{slug}}} );
				THROW_IFX( !pk, Exception(_sl, ELogLevel::Debug, "Role '{}' not found.", slug) );
				_children.push_back( RolePK{*pk} );
			}
			jarray ids; for( let child : _children ) ids.push_back( child.Value );
			_mutation.Args["role"] = jobject{ {"id", move(ids)} };//as above - the listener reads role/id.
			if( _mutation.Type==QL::EMutationQL::Remove )
				RemoveMembers( parentRolePK );
			else
				AddMembers( parentRolePK );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	//A member the role already holds is left alone rather than inserted twice:  the seed reruns on every -sync start, and a
	//duplicate key there would fail the whole file.  The cache's view - loaded at start, kept by the listener.
	α RoleMAwait::AddMembers( RolePK parentRolePK )ι->DB::ExecuteAwait::Task{
		try{
			let& table = GetTable( "role_members" );
			uint rowCount{};
			for( auto childRolePK : _children ){
				if( Authorizer().IsRoleMember(parentRolePK, childRolePK) )
					continue;
				Authorizer().TestAddRoleMember( parentRolePK, childRolePK );
				DB::InsertClause insert;
				insert.Add( table.GetColumnPtr("role_id"), parentRolePK.Value );
				insert.Add( table.GetColumnPtr("member_id"), childRolePK.Value );
				rowCount += co_await table.Schema->DS()->Execute( insert.Move() );
			}
			QL::Subscriptions::OnMutation( _mutation, jvalue{} );
			Resume( rowCount );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	//`resource:{id}`, or `{slug, schemaName?, criteria?, name?}` with the schema defaulting to the slug's.
	struct ResourceKey final{ string Slug; string Schema; optional<string> Criteria; optional<string> Name; };
	Ω resolveResourceKey( const jobject& resource, Authorize& auth, SL sl )ε->ResourceKey{
		ResourceKey y{ {}, {}, Json::FindString(resource, "criteria"), Json::FindString(resource, "name") };
		if( y.Criteria && y.Criteria->empty() )
			y.Criteria = nullopt;
		auto schema = Json::FindString( resource, "schemaName" );
		if( let key = DB::AsKey(resource); key.IsPK() ){
			let existing = auth.FindResource( ResourcePK{static_cast<ResourcePK::Type>(key.PK())} );
			THROW_IF( !existing, "Resource with PK '{}' not found.", key.PK() );
			y.Slug = existing->Slug;
			schema = existing->Schema;
			if( !y.Criteria && !existing->Criteria.empty() )//the row's own criteria, else a PK naming a criteria-scoped resource would grant on the slug's root instead.
				y.Criteria = existing->Criteria;
		}
		else
			y.Slug = key.NK();
		y.Schema = schema ? move( *schema ) : auth.GetSchema( y.Slug, sl );
		return y;
	}
	//Deleted rows too:  access_role_add creates a missing root resource unenforced (f8b191cd), and `deleted is null` missed
	//the very row it had just made - the grant went out with no resource id, the authorizer dropped it, and until a restart
	//a grant on it by id was refused, enforcing it threw in the listener, and Effective rights read a lockout
	//(reviews/m3-closing.md #11 - the hub's seed-created `opc.install nodeIds`).  Its id and `deleted` go out with the grant,
	//so the listener caches the row as it is;  only a live row joins the enforced set here.
	Ω resourceSelect( const ResourceKey& key )ε->DB::Sql{
		vector<DB::Value> params{ {key.Schema}, {key.Slug} };
		if( key.Criteria )
			params.emplace_back( *key.Criteria );
		return { Ƒ("select resource_id, deleted from {} where schema_name=? and slug=? and {}", GetTable("resources").DBName, key.Criteria ? "criteria=?" : "criteria is null"), move(params) };
	}
	//A grant names a resource there is:  its own row or, for a criteria, its slug's root, under which access_role_add makes a
	//node's or a group's row.  Only the seed's add makes a root, since it runs before a service declares its own:  a client's
	//grant on a name that is none answered 200 and left an unenforced row of it.
	Ω rowOrRootSelect( const ResourceKey& key )ε->DB::Sql{
		vector<DB::Value> params{ {key.Schema}, {key.Slug} };
		if( key.Criteria )
			params.emplace_back( *key.Criteria );
		return { Ƒ("select resource_id from {} where schema_name=? and slug=? and {}", GetTable("resources").DBName, key.Criteria ? "(criteria is null or criteria=?)" : "criteria is null"), move(params) };
	}
	Ω resourceRow( const DB::Row& row, const ResourceKey& key, Authorize& auth )ε->jobject{
		const ResourcePK resourcePK{ row.Get<ResourcePK::Type>(0) };
		jobject y{ {"id", resourcePK.Value} };
		if( let deleted = row.GetOpt<DB::DBTimePoint>(1); deleted )
			y["deleted"] = ToIsoString( *deleted );//a string:  Resource(jobject) reads it with Json::FindTimePoint, which takes nothing else
		else
			auth.AddResource( resourcePK, key.Schema, key.Slug, key.Criteria.value_or(string{}) );
		return y;
	}
	//a subscription filtering permissionRights{resource(schemaName:…)} hears only the schemas it names.
	Ω subscribesToSchema( const QL::TableQL& subscription, str schema )ι->bool{
		let permissionRights = subscription.FindTable( "permissionRights" );
		let resource = permissionRights ? permissionRights->FindTable( "resource" ) : nullptr;
		let filter = resource ? resource->FindPtr<jvalue>( "schemaName" ) : nullptr;
		if( !filter )
			return true;
		if( filter->is_string() )
			return schema==filter->get_string();
		if( filter->is_array() )
			return std::ranges::any_of( filter->get_array(), [&](let& v){ return v.is_string() && schema==v.get_string(); } );
		DBGT( ELogTags::Access, "Unexpected schemaName type in subscription: {}", serialize(*filter) );
		return false;
	}
	//addRole( id:1, permissionRight:{allowed:1, denied:0, resource:{schemaName:"opc.default", slug:"nodeIds", criteria:null}} )
	α RoleMAwait::AddPermission( RolePK rolePK, const jobject& rights )ι->TAwait<PermissionPK::Type>::Task{
		try{
			auto& auth = Authorizer();
			let key = resolveResourceKey( Json::AsObject(rights, "resource"), auth, _sl );
			auto adminCheck = auth.TestAdminGrant( key.Schema, key.Slug, key.Criteria.value_or(""), _userPK );//the schema's OpcServer answers when one is registered - it knows which resource governs the node; else the flat rule, where a criteria without a row falls back to the slug's root (appserver-review3 #13).
			co_await *adminCheck;
			let& table = GetTable( "roles" );
			auto ds = table.Schema->DS();
			if( !_mutation.AddIfMissing ){
				let named = co_await Any( ds->SelectAsync(rowOrRootSelect(key)) );
				THROW_IFX( named.empty(), Exception(_sl, ExceptionArgs{EHttpStatus::NotFound}, "Resource '{}/{}' not found.", key.Schema, key.Slug) );
			}
			else{//the seed's add (LocalQL::Upsert):  a role that already holds a grant on this resource keeps it as it is.  access_role_add would have rewritten it with the seed's numbers at every -sync start - Delete back on a hardened Engineer, a deny on Viewer cleared (reviews/m3-closing.md #12, ruled 09-21).
				let byCriteria = key.Criteria ? "r.criteria=?" : "r.criteria is null";
				vector<DB::Value> params{ {rolePK.Value}, {key.Slug}, {key.Schema} };
				if( key.Criteria )
					params.emplace_back( *key.Criteria );
				let held = co_await Any( ds->SelectAsync({ Ƒ("select m.member_id from {} m join {} p on p.permission_id=m.member_id join {} r on r.resource_id=p.resource_id where m.role_id=? and r.slug=? and r.schema_name=? and {}",
					GetTable("role_members").DBName, GetTable("permission_rights").DBName, GetTable("resources").DBName, byCriteria), move(params) }) );
				if( held.size() ){
					DBGT( ELogTags::Access, "[{}]Seed grant on '{}.{}' skipped - the role holds one.", rolePK.Value, key.Schema, key.Slug );
					Resume( jobject{{"permissionRight", jobject{{"id", held.front().Get<PermissionPK::Type>(0)}}}} );
					co_return;
				}
			}
			DB::InsertClause insert{ DB::Names::ToSingular(table.DBName)+"_add" };
			insert.Add( rolePK.Value );
			insert.Add( underlying(FindRights(rights, "allowed").value_or(ERights::None)) );//as the cache reads the event.
			insert.Add( underlying(FindRights(rights, "denied").value_or(ERights::None)) );
			insert.Add( key.Slug );
			insert.Add( key.Schema );
			insert.AddOpt( key.Name );
			insert.AddOpt( key.Criteria );
			let permissionPK = co_await ds->InsertSeq<PermissionPK::Type>( move(insert) );
			jobject y;
			auto& permissionRight = y["permissionRight"].emplace_object();
			if( auto resourcePK = auth.FindActiveResourcePK(key.Schema, key.Slug, key.Criteria.value_or(string{})); resourcePK )
				permissionRight["resource"] = jobject{ {"id", resourcePK->Value} };
			else{
				let rows = co_await Any( ds->SelectAsync(resourceSelect(key)) );
				if( rows.size() )
					permissionRight["resource"] = resourceRow( rows.front(), key, auth );
			}
			permissionRight["id"] = permissionPK;
			QL::Subscriptions::OnMutation( _mutation, y, [&]( QL::TableQL& subscription ){ return subscribesToSchema( subscription, key.Schema ); } );
			Resume( y );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	α RoleMAwait::RemoveMembers( RolePK parentRolePK )ι->DB::ExecuteAwait::Task{
		try{
			let& table = GetTable( "role_members" );
			//the membership row only - access_role_remove would also drop the child's access_permissions row, ie purge the role itself.
			let sql = Ƒ( "delete from {} where {}=? and {}=?", table.DBName, table.GetColumnPtr("role_id")->Name, table.GetColumnPtr("member_id")->Name );
			uint rowCount{};
			for( let childRolePK : _children )
				rowCount += co_await table.Schema->DS()->Execute( DB::Sql{sql, {DB::Value{parentRolePK.Value}, DB::Value{childRolePK.Value}}} );
			QL::Subscriptions::OnMutation( _mutation, jvalue{} );
			Resume( rowCount );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	α RoleMAwait::RemovePermission( RolePK parentRolePK )ι->DB::ExecuteAwait::Task{
		try{
			const PermissionPK permissionPK{ _mutation.AsPathNumber<PermissionPK::Type>("permissionRight/id") };
			auto adminCheck = Authorizer().TestAdminRevoke( permissionPK, _userPK, _sl );//the gate AddPermission takes to grant it, on the permission's resource.
			co_await *adminCheck;
			let& table = GetTable( "roles" );
			DB::InsertClause remove{ DB::Names::ToSingular(table.DBName)+"_remove" };
			remove.Add( parentRolePK.Value );
			remove.Add( permissionPK.Value );
			let y = co_await table.Schema->DS()->Execute( remove.Move() );
			QL::Subscriptions::OnMutation( _mutation, jvalue{} );
			ResumeScaler( y );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	RoleAwait::RoleAwait( const QL::TableQL& q, Jde::UserPK userPK, SL sl )ε:
		TAwait<jvalue>{ sl },
		MemberTable{ GetTablePtr("role_members") },
		Query{ q },
		UserPK{ userPK }
	{}

	//The child rows of only the roles the query asks for - its key, `deleted:null`, a name - not every role's, to be dropped later.  A
	//subquery rather than a join:  the role child already has access_roles in its from, as the child role.  No limit/offset in it
	//(mysql refuses LIMIT in an IN subquery), so Select still drops the roles past them.
	α RoleAwait::ParentFilter( DB::Statement& statement )ε->void{
		let& rolesTable = GetTable( "roles" );
		auto where = QL::ToWhereClause( Query, rolesTable );
		if( where.Empty() )
			return;
		auto params = move( where.Params() );
		statement.Where.Add( Ƒ("{} in (select {} from {} {})", MemberTable->GetColumnPtr("role_id")->FQName(), rolesTable.GetPK()->FQName(), rolesTable.SqlName(), where.Move()) );
		move( params.begin(), params.end(), back_inserter(statement.Where.Params()) );
	}

	α RoleAwait::RoleStatement( QL::TableQL& roleQL )ε->DB::Statement{ //role(id:11){role(id:13){id slug deleted}}
		auto statement = QL::SelectStatement( roleQL );
		let& roleTable = GetTable( "roles" );
		statement.From = { {MemberTable->GetColumnPtr("member_id"), roleTable.GetPK(), true} };
		let memberRoleIdCol = MemberTable->GetColumnPtr( "role_id" );
		ParentFilter( statement );
		statement.Select+=memberRoleIdCol;
		roleQL.Columns.push_back( QL::ColumnQL{"parentRoleId", memberRoleIdCol} );
		return statement;
	}

	α RoleAwait::PermissionsStatement( QL::TableQL& permissionQL )ε->DB::Statement{
		auto permissionStatement = QL::SelectStatement( permissionQL );
		let& permissionsTable = GetTable( "permission_rights" );
		permissionStatement.From = { {MemberTable->GetColumnPtr("member_id"), permissionsTable.GetPK(), true} };
		permissionStatement.From +={ permissionsTable.GetColumnPtr("resource_id"), GetTable("resources").GetPK(), true };
		let rolePKCol = MemberTable->GetColumnPtr( "role_id" );
		ParentFilter( permissionStatement );

		if( !permissionQL.FindColumn("id") ){
			permissionStatement.Select+=permissionsTable.GetPK();
			permissionQL.Columns.push_back( QL::ColumnQL{"id", permissionsTable.GetPK()} );
		}
		permissionStatement.Select+=rolePKCol;
		permissionQL.Columns.push_back( QL::ColumnQL{"parentRoleId", rolePKCol} );
		return permissionStatement;
	}

	//query{ role(id:42){permissionRights{id allowed denied resource(slug:"users",criteria:null)}} }
	α RoleAwait::Select()ι->QL::QLAwait<>::Task{
		try{
			Query.AuthorizeRead( UserPK, _sl );//roles is the resource asked for:  its permissionRights are its own data, read below as the system.
			const Jde::UserPK system{ Jde::UserPK::System };
			optional<jvalue> permissions;
			optional<jvalue> roleMembers;
			string permissionsKey = "permissionRights";
			bool permissionsPlural = true;
			// QL: role( id:16 ){ permissionRight{id allowed denied resource(slug:"users",criteria:null)} }
			if( auto permissionQL = Query.ExtractTable(permissionsKey); permissionQL ){
				if( permissionsPlural = permissionQL->IsPlural(); !permissionsPlural ){
					permissionQL->JsonName = permissionsKey;//bring back array could be single right for multiple roles.
					permissionsKey = DB::Names::ToSingular( permissionsKey );//where createRolesFromMembers puts a singular member
				}
				auto statement = PermissionsStatement( *permissionQL );
				auto rights = co_await QL::QLAwait<jvalue>{ move(*permissionQL), move(statement), system };
				permissions = move( rights.get_array() );
			}
			string roleKey = "roles";
			bool rolePlural = true;
			if( auto roleQL = Query.ExtractTable("roles"); roleQL ){
				auto statement = RoleStatement( *roleQL );
				rolePlural = roleQL->IsPlural();
				auto dbMembers = co_await QL::QLAwait( move(*roleQL), move(statement), system );
				if( dbMembers.is_array() )
					roleMembers = move( dbMembers.get_array() );
				else if( dbMembers.is_object() ){
					roleKey = "role";
					roleMembers = move( dbMembers.get_object() );
				}
			}

			flat_map<RolePK::Type,jobject> roles;
			auto createRolesFromMembers = [&roles]( jvalue& roleMembers, str memberName, bool plural ){
				auto addRoleMember = [&]( jobject& member ){
					let parentRolePK = Json::AsNumber<RolePK::Type>( member, "parentRoleId" );
					member.erase( "parentRoleId" );
					auto role = roles.try_emplace( parentRolePK, jobject{{"id", parentRolePK}} );
					auto& jmember = role.first->second;
					if( role.second || !jmember.contains(memberName) ){ //first row
						if( plural )
							jmember[memberName] = jarray{ move(member) };
						else
							jmember[DB::Names::ToSingular( memberName )] = move( member );
					}
					else if( plural )
						jmember[memberName].get_array().emplace_back( move(member) );
				};
				Json::Visit( roleMembers, addRoleMember );
			};

			if( permissions )
				createRolesFromMembers( *permissions, "permissionRights", permissionsPlural );
			if( roleMembers )
				createRolesFromMembers( *roleMembers, "roles", rolePlural );
			let& roleTable = GetTable( "roles" );
			if( !Query.FindColumn("id") )
				Query.Columns.push_back( QL::ColumnQL{"id", roleTable.GetPK()} );
			let returnArray = Query.IsPlural();
			Query.ReturnRaw = true;
			auto qlRoles = co_await QL::QLAwait( move(Query), system );
			//The child rows above only seed a role to hang its members on.  ParentFilter keeps out a role the query filtered out, but
			//not one past its limit/offset - which came back anyway, as a bare id with children and no name.
			vector<RolePK::Type> returned;//in the query's order:  `roles` is keyed by pk, and walking it dropped orderBy
			auto addRole = [&]( jobject&& roleProperties ){
				let rolePK = Json::AsNumber<RolePK::Type>( roleProperties, "id" );
				returned.push_back( rolePK );
				auto existing = roles.find( rolePK );
				if( existing!=roles.end() ){
					for( auto&& [key,value] : roleProperties )
						existing->second[key] = move( value );
				}else
					existing = roles.emplace( rolePK, move(roleProperties) ).first;
				auto& role = existing->second;
				if( permissions && !role.contains(permissionsKey) )
					role[permissionsKey] = permissionsPlural ? ( jvalue )jarray{} : ( jvalue )jobject{};
				if( roleMembers && !role.contains(roleKey) )
					role[roleKey] = rolePlural ? ( jvalue )jarray{} : ( jvalue )jobject{};
			};
			if( !qlRoles.is_null() )
				Json::Visit( qlRoles, [&]( jobject& role ){ addRole(move(role)); } );
			jvalue y;
			if( returnArray ){
				jarray jRoles;
				for( let pk : returned )
					jRoles.emplace_back( move(roles.at(pk)) );
				y = jRoles;
			}
			else if( returned.size() )
				y = move( roles.at(returned.front()) );
			Resume( move(y) );
		}
		catch( boost::system::system_error& e ){
			ResumeExp( CodeException{e.code(), ELogTags::Access, ELogLevel::Debug} );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}