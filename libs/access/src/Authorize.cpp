#include <expected>
#include <jde/access/Authorize.h>
#include <jde/fwk/str.h>
#include <jde/db/usings.h>
#include <jde/access/types/Group.h>
#include <jde/access/types/Identities.h>
#include <jde/access/types/User.h>
#include <jde/access/AccessException.h>
#include <jde/fwk/utils/collections.h>
#include "awaits/ResourceLoadAwait.h"
#include "jde/access/usings.h"

#define let const auto
namespace Jde::Access{
	constexpr ELogTags _tags{ ELogTags::Access };
	constexpr ELogTags _ptags{ ELogTags::Access | ELogTags::Pedantic };

	α Authorize::AddAdminAuthorizer( str schemaName, sp<IAdminAcl> authorizer, UserPK registrant )ι->void{
		_adminAuthorizers.insert_or_assign( schemaName, AdminAuthorizer{move(authorizer), registrant} );//not emplace: a restarted app must replace its stale registration, not be silently discarded behind the closed one.
	}
	α Authorize::RemoveAdminAuthorizer( const sp<IAdminAcl>& authorizer )ι->void{
		_adminAuthorizers.erase_if( [&](let& pair){ return pair.second.Acl==authorizer; } );//drop every schema this session authorized, so TestAdminGrant falls back to the local rule instead of a dead stream.
	}
	α Authorize::FindAdminAuthorizer( str schemaName )ι->optional<AdminAuthorizer>{
		optional<AdminAuthorizer> y;
		_adminAuthorizers.cvisit( schemaName, [&](let& pair){ y = pair.second; } );
		return y;
	}
	//The whole snapshot in one swap:  published table by table, users waited five round trips with no rights (access-refactor A1).
	α Authorize::Load( Identities&& identities, ResourcePermissions&& resources, flat_map<RolePK,Role>&& roles, flat_multimap<IdentityPK,PermissionRole>&& acl )ι->void{
		ul _{ Mutex };
		Users = move( identities.Users );
		Groups = move( identities.Groups );
		Resources = move( resources.Resources );
		SchemaResources.clear();
		for( let& [pk, resource] : Resources )
			Index( resource );
		Permissions = move( resources.Permissions );
		Roles = move( roles );
		Acl = move( acl );
		SetUserPermissions( {} );
		Loaded = true;
	}
	α Authorize::AddResource( ResourcePK resourcePK, string schema, string resourceSlug, string criteria )ι->void{
		ul _{ Mutex };
		Index( schema, resourceSlug, criteria, resourcePK );
	}
	α Authorize::Index( const Resource& resource )ι->void{
		if( !resource.IsDeleted )
			Index( resource.Schema, resource.Slug, resource.Criteria, resource.PK );
	}
	α Authorize::Index( str schema, str slug, str criteria, ResourcePK pk )ι->void{
		SchemaResources[schema][slug][criteria] = pk;
	}
	α Authorize::Unindex( const Resource& resource )ι->void{
		if( auto schema = SchemaResources.find(resource.Schema); schema!=SchemaResources.end() ){
			if( auto slug = schema->second.find(resource.Slug); slug!=schema->second.end() && Find(slug->second, resource.Criteria)==resource.PK ){
				slug->second.erase( resource.Criteria );
				if( slug->second.empty() )
					schema->second.erase( slug );
			}
		}
	}

	constexpr sv _nodeSlug{ "nodeIds" };//an OpcServer's nodes:  a row's criteria is its NodeId.
	Ω isOpcSchema( str schema )ι->bool{ return schema.contains( '.' ); }//an OpcServer's, "opc.<server>".
	//A bare slug names a schema only when one schema carries it.  An app schema wins over the opc ones ("opc.<server>"), which
	//answer only when one live one has the slug, since every OpcServer registers the same `nodeIds`.  Two app schemas with the slug
	//are as ambiguous as two opc ones - the hub's app/sessions and gateway/sessions, where the first by pk used to answer
	//(364-sessions-resource review #3).  Callers that can be specific (the acl/role mutations, which have the resource's PK) should
	//be - this is the fallback for those that cannot.
	α Authorize::GetSchema( str resourceSlug, SL sl )ε->string{
		rl _{ Mutex };
		optional<string> app, opc;
		bool appAmbiguous{}, opcAmbiguous{};
		for( let& [_,resource] : Resources ){
			if( resource.Slug!=resourceSlug )
				continue;
			let isApp = !isOpcSchema( resource.Schema );
			if( !isApp && resource.IsDeleted )
				continue;
			auto& found = isApp ? app : opc;
			if( found && *found!=resource.Schema )
				( isApp ? appAmbiguous : opcAmbiguous ) = true;
			else
				found = resource.Schema;
		}
		THROW_IFSL( appAmbiguous || (!app && opcAmbiguous), "Resource slug '{}' exists in more than one schema; send the resource 'id' or a 'schemaName'.", resourceSlug );
		if( app )
			return *app;
		if( opc )
			return *opc;
		THROWSL( "Schema not found for resource slug '{}'.", resourceSlug );
	}
	α Authorize::Test( str schemaName, str resourceName, ERights rights, UserPK executer, SL sl )ε->void{
		rl _{ Mutex };
		TestLoaded( executer, sl );
		auto resourcePK = FindActiveResourcePKLocked( schemaName, resourceName, {} );
		if( resourcePK )//else not enabled
			TestRights( *resourcePK, resourceName, rights, executer, sl );
	}
	α Authorize::Check( str schemaName, str resourceName, str criteria, ERights rights, UserPK userPK, SL sl )ι->std::expected<void, Access::AccessException>{
		rl _{ Mutex };
		if( auto loaded = CheckLoaded(userPK, sl); !loaded )
			return loaded;
		auto resourcePK = FindActiveResourcePKLocked( schemaName, resourceName, criteria );
		if( !resourcePK && criteria.size() )
			resourcePK = FindActiveResourcePKLocked( schemaName, resourceName, {} );//an unmapped criteria inherits the slug's root, as TestAdminLocal.
		return resourcePK
			? HasRights( *resourcePK, criteria.size() ? Ƒ("{}[{}]", resourceName, criteria) : resourceName, rights, userPK, sl )
			: std::expected<void, Access::AccessException>{};
	}
	α Authorize::Test( str schemaName, str resourceName, str criteria, ERights rights, UserPK executer, SL sl )ε->void{
		auto y = Check( schemaName, resourceName, criteria, rights, executer, sl );
		if( !y )
			throw move(y.error());
	}
	α Authorize::CheckEnforced( str schemaName, str resourceName, str criteria, ERights rights, UserPK executer, SL sl )ι->std::expected<void, Access::AccessException>{
		if( executer.Value==UserPK::System )
			return {};
		rl _{ Mutex };
		if( auto loaded = CheckLoaded(executer, sl); !loaded )
			return loaded;
		auto resourcePK = FindActiveResourcePKLocked( schemaName, resourceName, criteria );
		if( !resourcePK && criteria.size() )
			resourcePK = FindActiveResourcePKLocked( schemaName, resourceName, {} );
		let name = criteria.size() ? Ƒ( "{}[{}]", resourceName, criteria ) : resourceName;
		if( resourcePK )
			return HasRights( *resourcePK, name, rights, executer, sl );
		return std::unexpected(Access::AccessException{sl, executer, ELogLevel::Trace, "'{}' access to '{}' needs a grant on an enforced resource, and nothing enforces it.", ToString(rights), name} );
	}
	α Authorize::TestEnforced( str schemaName, str resourceName, str criteria, ERights rights, UserPK executer, SL sl )ε->void{
		if( auto allowed = CheckEnforced(schemaName, resourceName, criteria, rights, executer, sl); !allowed )
			throw move(allowed.error());
	}

	Ω accessException( EHttpStatus status, UserPK executer, SL sl )ι->Access::AccessException{
		if( status==EHttpStatus::ServiceUnavailable )
			return Access::AccessException{ sl, executer, ELogLevel::Debug, status, "Starting:  the access rights are not loaded yet." };
		return status==EHttpStatus::Unauthorized
			? Access::AccessException{ sl, executer, ELogLevel::Debug, EHttpStatus::Unauthorized, "User not found." }
			: Access::AccessException{ sl, executer, ELogLevel::Debug, "User is deleted." };
	}

	α Authorize::CheckLoaded( UserPK executer, SL sl )Ι->std::expected<void, Access::AccessException>{
		if( Loaded || executer.Value==UserPK::System )
			return {};
		return std::unexpected( accessException(EHttpStatus::ServiceUnavailable, executer, sl) );
	}
	α Authorize::TestLoaded( UserPK executer, SL sl )Ε->void{
		if( auto loaded = CheckLoaded(executer, sl); !loaded )
			throw move(loaded.error());
	}

	//FindUserLocked's error as the exception:  Unauthorized for an executer nobody knows, Forbidden for one who may not.
	[[noreturn]] Ω throwUserStatus( EHttpStatus status, UserPK executer, SL sl )ε->void{
		throw accessException( status, executer, sl );
	}

	α Authorize::TestSystem( str schemaName, str resourceName, ERights rights, UserPK executer, SL sl )ε->void{
		if( executer.Value==UserPK::System )
			return;
		TestUser( executer, sl );
		throw Access::AccessException{ sl, executer, ELogLevel::Debug, "User does not have '{}' access to '{}.{}' - the table grants it to no one.", ToString(rights), schemaName, resourceName };
	}
	α Authorize::TestUser( UserPK executer, SL sl )Ε->void{
		rl _{ Mutex };
		if( let user = FindUserLocked(executer); !user )
			throwUserStatus( user.error(), executer, sl );
	}
	α Authorize::FindUserLocked( UserPK executer )Ι->std::expected<const User*,EHttpStatus>{
		if( executer.Value==UserPK::System )
			return nullptr;
		if( !Loaded )
			return std::unexpected{ EHttpStatus::ServiceUnavailable };
		auto user = Users.find( executer );
		if( user==Users.end() )
			return std::unexpected{ EHttpStatus::Unauthorized };//not a known user - anonymous or stale - the one case the client's 401 policy is for.
		if( user->second.IsDeleted )
			return std::unexpected{ EHttpStatus::Forbidden };
		return &user->second;
	}
	α Authorize::ConfiguredRightsLocked( UserPK executer, ResourcePK resourcePK )Ι->std::expected<AllowedDisallowed,EHttpStatus>{
		let user = FindUserLocked( executer );
		if( !user )
			return std::unexpected{ user.error() };
		return *user ? (*user)->ResourceRights( resourcePK ) : AllowedDisallowed{ ERights::All, ERights::None };
	}
	//AccessException:  a plain Exception carries no http status, so ServerImpl fell through to its InternalServerError branch and
	//a denial reached the client as 500 "Query failed." - indistinguishable from a broken query.  Forbidden for what the executer
	//may do, Unauthorized only for who they are (access-review3 #17).  The executer is the exception's own field, not a "[{}]"
	//prefix:  ServerImpl formats it through UserName().
	α Authorize::TestRights( ResourcePK resourcePK, sv resourceName, ERights rights, UserPK executer, SL sl )Ε->void{
		if( auto hasRights = HasRights( resourcePK, resourceName, rights, executer, sl ); !hasRights )
			throw move(hasRights.error());
	}
	α Authorize::HasRights( ResourcePK resourcePK, sv resourceName, ERights rights, UserPK executer, SL sl )Ι->std::expected<void, Access::AccessException>{
		let configured = ConfiguredRightsLocked( executer, resourcePK );
		if( !configured )
			return std::unexpected( accessException(configured.error(), executer, sl) );
		if( !empty(configured->Denied & rights) )
			return std::unexpected( Access::AccessException(sl, executer, ELogLevel::Trace, "User denied '{}' access to '{}'.", ToString(rights), resourceName) );
		if( empty(configured->Allowed & rights) )
			return std::unexpected( Access::AccessException(sl, executer, ELogLevel::Trace, "User does not have '{}' access to '{}'.", ToString(rights), resourceName) );
		return {};
	}

	α Authorize::TestAdminResource( ResourcePK resourcePK, UserPK executer, SL sl )ε->void{
		rl _{ Mutex };
		TestLoaded( executer, sl );
		auto resource=Resources.find( resourcePK );
		if( resource!=Resources.end() && !resource->second.IsDeleted )
			TestAdmin( resource->second, executer, sl );
	}

	α Authorize::TestAdminGrant( str schema, str resource, str criteria, UserPK userPK, SL sl )ι->up<AnyVoidAwait>{
		if( auto remote = FindAdminAuthorizer(schema); remote ){
			try{
				TestSchemaAdmin( schema, remote->User, sl );//still entitled to answer for the schema - rights revoked since it registered fall through to the local rule.
				return remote->Acl->TestAdmin( resource, criteria, userPK, sl );
			}
			catch( const runtime_error& e ){
				DBGT( _tags, "[{}]registrant {} no longer administers the schema ({}) - local rule.", schema, remote->User.Value, e.what() );
			}
		}
		up<Exception> error;
		try{
			TestAdminLocal( schema, resource, criteria, userPK, sl );
		}
		catch( Exception& e ){ error = e.Move(); }
		catch( runtime_error& e ){ error = mu<Exception>( move(e) ); }
		return mu<AnyCompletedAwait>( move(error), sl );
	}
	α Authorize::TestAdminLocal( str schema, str resource, str criteria, UserPK executer, SL sl )ε->void{
		rl _{ Mutex };
		TestLoaded( executer, sl );
		auto active = [&]( str c ) ABSL_SHARED_LOCKS_REQUIRED(Mutex)->const Resource*{ //the row decides:  AddResource indexes a pk without caching its row.
			let pk = FindActiveResourcePKLocked( schema, resource, c );
			auto p = pk ? Resources.find( *pk ) : Resources.end();
			return p!=Resources.end() && !p->second.IsDeleted ? &p->second : nullptr;
		};
		auto p = active( criteria );
		if( !p && criteria.size() )
			p = active( {} );//an unmapped criteria inherits the slug's root, as OpcAuthorize::UserRights does for an unmapped node.
		if( p )//else permissions are not enabled for the slug - passes, as Test does.
			TestAdmin( *p, executer, sl );
		else if( criteria.size() && resource==_nodeSlug && isOpcSchema(schema) )
			TestAdminNodeLocal( schema, criteria, executer, sl );
	}
	α Authorize::TestAdminNodeLocal( str schema, str criteria, UserPK executer, SL sl )ε->void{
		bool governed{};
		for( let& [_,row] : Resources ){
			if( row.IsDeleted || row.Criteria.empty() || row.Slug!=_nodeSlug || row.Schema!=schema )
				continue;
			if( row.Criteria==criteria )
				return TestAdmin( row, executer, sl );
			governed = true;
		}
		if( governed && executer.Value!=UserPK::System )
			throw Access::AccessException{ sl, executer, ELogLevel::Debug, "No OpcServer answers for '{}', and only it can say who administers node '{}'.", schema, criteria };
	}
	α Authorize::TestSchemaAdmin( str schema, UserPK executer, SL sl )ε->void{
		rl _{ Mutex };
		TestLoaded( executer, sl );
		if( auto slugs = SchemaResources.find(schema); slugs!=SchemaResources.end() ){
			for( let& [_, criterias] : slugs->second ){
				auto root = criterias.find( string{} );
				auto p = root!=criterias.end() ? Resources.find( root->second ) : Resources.end();
				if( p==Resources.end() || p->second.IsDeleted )
					continue;
				TestAdmin( p->second, executer, sl );
			}
		}
	}
	//Administer on the row - or, where the install enforces access/resources, Delete there, the Enforced switch, which is what
	//deleteResource asks (MutationAwait):  whoever may stop enforcing a resource could open it, where everyone administers it,
	//so they administer it closed.  Else a grant on a resource nobody administers took that opening, the table every caller's
	//in between.  A deny on the row still refuses.  With the switches unenforced nothing changes:  anyone may flip one, and that
	//is not everyone administering.
	α Authorize::TestAdmin( const Resource& resource, UserPK executer, SL sl )ε->void{
		auto admin = HasRights( resource.PK, resource.Slug, ERights::Administer, executer, sl );
		if( admin )
			return;
		let configured = ConfiguredRightsLocked( executer, resource.PK );
		let switches = FindActiveResourcePKLocked( "access", "resources", {} );
		if( !configured || !empty(configured->Denied & ERights::Administer) || !switches || !HasRights(*switches, "resources", ERights::Delete, executer, sl) )
			throw move( admin.error() );
	}
	α Authorize::TestAdminPermission( PermissionPK permissionPK, UserPK userPK, SL sl )ε->void{
		ResourcePK resourcePK;
		{
			rl _{ Mutex };
			auto permission = Permissions.find( permissionPK );
			THROW_IFX( permission==Permissions.end(), Exception(sl, ExceptionArgs{EHttpStatus::NotFound}, "Permission '{}' not found.", permissionPK.Value) );
			resourcePK = permission->second.ResourcePK;
		}
		TestAdminResource( resourcePK, userPK, sl );
	}
	α Authorize::TestAdminRevoke( PermissionPK permissionPK, UserPK userPK, SL sl )ι->up<AnyVoidAwait>{
		optional<Resource> resource;
		up<Exception> error;
		try{
			rl _{ Mutex };
			auto permission = Permissions.find( permissionPK );
			THROW_IFX( permission==Permissions.end(), Exception(sl, ExceptionArgs{EHttpStatus::NotFound}, "Permission '{}' not found.", permissionPK.Value) );
			if( auto p = Resources.find(permission->second.ResourcePK); p!=Resources.end() )
				resource = p->second;
		}
		catch( Exception& e ){ error = e.Move(); }
		return resource
			? TestAdminGrant( resource->Schema, resource->Slug, resource->Criteria, userPK, sl )
			: mu<AnyCompletedAwait>( move(error), sl );
	}

	α Authorize::Rights( str schemaName, str resourceName, UserPK executer )ι->ERights{
		rl _{ Mutex };
		auto resourcePK = FindActiveResourcePKLocked( schemaName, resourceName, {} );
		if( !resourcePK )//not enabled
			return Loaded || executer.Value==UserPK::System ? ERights::All : ERights::None;
		let configured = ConfiguredRightsLocked( executer, *resourcePK );
		return configured ? configured->Effective() : ERights::None;
	}
	α Authorize::ScopedRights( str schemaName, str resourceName, str criteria, UserPK executer )ι->ScopeRights{
		if( executer.Value==UserPK::System )
			return { ERights::All, true };
		rl _{ Mutex };
		if( !Loaded )
			return { ERights::None, true };
		auto resourcePK = FindActiveResourcePKLocked( schemaName, resourceName, criteria );
		if( !resourcePK && criteria.size() )
			resourcePK = FindActiveResourcePKLocked( schemaName, resourceName, {} );//an unmapped criteria inherits the slug's root, as Check.
		if( !resourcePK )
			return { ERights::All, false };
		let configured = ConfiguredRightsLocked( executer, *resourcePK );
		return { configured ? configured->Effective() : ERights::None, true };
	}
	α Authorize::UserName( UserPK userPK )ι->string{
		rl _{ Mutex };
		if( auto user = Users.find(userPK); user!=Users.end() && user->second.Name.size() ) //an empty name - a userCreated event that carried none - would leave a history edit unattributed.
			return user->second.Name;
		else
			return std::to_string( userPK.Value );
	}

	α Authorize::RecursiveUsers( GroupPK groupPK )ι->flat_set<UserPK>{
		flat_set<GroupPK> visited;
		return RecursiveUsers( groupPK, visited );
	}
	α Authorize::RecursiveUsers( GroupPK groupPK, flat_set<GroupPK>& visited )ι->flat_set<UserPK>{
		flat_set<UserPK> users;
		auto group = visited.emplace( groupPK ).second ? Groups.find( groupPK ) : Groups.end();//visited guards cycles in existing data.
		if( group==Groups.end() || group->second.IsDeleted )
			return users;

		for( auto member : group->second.Members ){
			if( member.IsUser() ){
				users.emplace( member.UserPK() );
				if( auto user = Users.find(member.UserPK()); user!=Users.end() )
					user->second.Clear();
			}
			else{
				let groupUsers = RecursiveUsers( member.GroupPK(), visited );
				users.insert( groupUsers.begin(), groupUsers.end() );
			}
		}
		return users;
	}

	α Authorize::AddToGroup( GroupPK groupPK, flat_set<IdentityPK::Type> members )ι->void{
		ul _{ Mutex };
		flat_set<UserPK> users;
		auto& existing = Groups.try_emplace( groupPK, Group{groupPK, false} ).first->second;
		for( let& member : members ){
			if( auto pkUser = Users.find(UserPK{member}); pkUser!=Users.end() ){
				existing.Members.emplace( pkUser->first );
				pkUser->second.Clear();
				users.emplace( pkUser->first );
			}
			else{
				GroupPK childGroup{ member };
				existing.Members.emplace( childGroup );
				TRACET( _ptags, "[{}+{}]AddToGroup", groupPK.Value, childGroup.Value );
				let groupUsers = RecursiveUsers( childGroup );
				for( let user : groupUsers )
					users.emplace( user );
			}
		}
		if( users.size() )
			SetUserPermissions( users );
	}
	α Authorize::CreateGroup( GroupPK groupPK )ι->void{
		ul _{ Mutex };
		Groups.try_emplace( groupPK, Group{groupPK, false} );
	}
	α Authorize::RemoveFromGroup( GroupPK groupPK, flat_set<IdentityPK::Type> members )ι->void{
		ul _{ Mutex };
		flat_set<UserPK> users;
		auto group = Groups.find( groupPK );
		if( group==Groups.end() )
			return;
		for( let& member : members ){
			auto existing = group->second.Members.find( UserPK{member} );//compare on UserPK.
			if( existing==group->second.Members.end() )
				continue;
			if( auto pkUser = existing->IsUser() ? Users.find(existing->UserPK()) : Users.end(); pkUser!=Users.end() ){
				pkUser->second.Clear();
				users.emplace( pkUser->first );
			}
			else if( !existing->IsUser() ){
				for( let user : RecursiveUsers(existing->GroupPK()) )
					users.emplace( user );
			}
			group->second.Members.erase( existing );
		}
		if( users.size() )
			SetUserPermissions( users );
	}


	α Authorize::RestoreGroup( GroupPK groupPK )ι->void{
		ul _{ Mutex };
		if( auto p = Groups.find(groupPK); p!=Groups.end() ){
			p->second.IsDeleted = false;
			RecalcGroupMembers( groupPK );
		}
	}

	α Authorize::RecalcGroupMembers( GroupPK groupPK, bool remove )ι->void{
		auto users = RecursiveUsers( groupPK );
		if( remove )
			Groups.erase( groupPK );
		if( users.size() )
			SetUserPermissions( users );
	}
	α Authorize::AddAclEntry( IdentityPK identityPK, PermissionRole permissionRole )ι->void{
		let range = Acl.equal_range( identityPK );
		for( auto p=range.first; p!=range.second; ++p ){
			if( p->second==permissionRole )
				return;//multimap - a duplicate would survive RemoveAcl, which erases only the first match.
		}
		Acl.emplace( identityPK, permissionRole );
	}
	α Authorize::AddAcl( IdentityPK::Type userGroupPK, const Permission& permission )ι->void{
		ul _{ Mutex };
		const PermissionRole permissionRole{ permission.PK };
		ASSERT( Resources.find(permission.ResourcePK)!=Resources.end() );
		//access_ac_upsert_permission is an upsert on (identity, resource) - a re-grant returns the same pk carrying new rights.
		auto existing = Permissions.find( permission.PK );
		let changed = existing!=Permissions.end() && (existing->second.Allowed!=permission.Allowed || existing->second.Denied!=permission.Denied || existing->second.ResourcePK!=permission.ResourcePK);
		Permissions.insert_or_assign( permission.PK, permission );
		let identityPK = ToIdentityPK( userGroupPK );
		AddAclEntry( identityPK, permissionRole );
		if( changed )
			Recalc();//rebuild everything - the pk may be cached on identities other than this one.
		else if( identityPK.IsUser() ){
			if( auto user = Users.find(identityPK.UserPK()); user!=Users.end() )
				user->second.Clear();//rebuild, operator+= can only raise rights.
			SetUserPermissions( {identityPK.UserPK()} );
		}
		else
			RecalcGroupMembers( identityPK.GroupPK() );
	}

	α Authorize::AddAcl( IdentityPK::Type userGroupPK, RolePK rolePK )ι->void{
		ul _{ Mutex };
		let identityPK = ToIdentityPK( userGroupPK );
		AddAclEntry( identityPK, PermissionRole{rolePK} );
		if( identityPK.IsUser() )
			AddPermission( identityPK, PermissionRole{rolePK}, {identityPK.UserPK()} );
		else
			RecalcGroupMembers( identityPK.GroupPK() );
	}
	α Authorize::RemoveAcl( IdentityPK::Type userGroupPK, PermissionRole rolePK )ι->void{
		ul _{ Mutex };
		let identityPK = ToIdentityPK( userGroupPK );
		auto permissionRoles = Acl.equal_range( identityPK );
		for( auto p=permissionRoles.first; p!=permissionRoles.second; ++p ){
			if( p->second==rolePK ){
				Acl.erase( p );
				break;
			}
		}
		if( identityPK.IsUser() ){
			if( auto user = Users.find(identityPK.UserPK()); user!=Users.end() )
				user->second.Clear();
			SetUserPermissions( {identityPK.UserPK()} );
		}
		else
			RecalcGroupMembers( identityPK.GroupPK() );
	}

	α Authorize::ToIdentityPK( IdentityPK::Type userGroupPK )Ι->IdentityPK{
		auto user = Users.find( {userGroupPK} );
		return user!=Users.end() ? IdentityPK{ user->first } : IdentityPK{ GroupPK{userGroupPK} };
	}

	α Authorize::CreateResource( Resource&& resource )ε->void{
		ul _{ Mutex };
		Index( resource );//as Load registers every active row:  a row created active is enforced - and found by TestSchemaAdmin - now, not at the next start (appserver-review3 #13).
		Resources[resource.PK] = move( resource );//assignment, not emplace:  a sqlite file from before its keys were autoincrement reuses a purged pk, and a purge this cache missed - one before it subscribed (#364), or another process's - leaves a stale row there.
	}
	α Authorize::PurgeResource( ResourcePK pk )ι->void{
		ul _{ Mutex };
		Resources.erase( pk );
		//By pk, not through the row:  AddResource indexes a live row it never caches (RoleAwait's resourceRow), and that pk left
		//indexed kept its slug enforced, with nothing granted on it, until a restart (364-sessions-resource review #1).
		for( auto schema = SchemaResources.begin(); schema!=SchemaResources.end(); ){
			for( auto slug = schema->second.begin(); slug!=schema->second.end(); ){
				for( auto criteria = slug->second.begin(); criteria!=slug->second.end(); )
					criteria = criteria->second==pk ? slug->second.erase( criteria ) : std::next( criteria );
				slug = slug->second.empty() ? schema->second.erase( slug ) : std::next( slug );
			}
			schema = schema->second.empty() ? SchemaResources.erase( schema ) : std::next( schema );
		}
		//std::erase_if, one remove_if pass:  an erase per row shifted each container's tail, O(n·k) under the write lock (review #8).
		flat_set<PermissionRole> purged;
		std::erase_if( Permissions, [&]( let& p ){
			if( p.second.ResourcePK!=pk )
				return false;
			purged.emplace( p.first );
			return true;
		} );
		if( purged.empty() )
			return;
		std::erase_if( Acl, [&]( let& acl ){ return purged.contains( acl.second ); } );
		for( auto&& [_,role] : Roles ) //&&: flat_map iterates a proxy pair.
			std::erase_if( role.Members, [&]( let& member ){ return purged.contains( member ); } );
		//Recalc's answer, without rebuilding everyone:  the purged permissions were all on this resource, so only its rights change.
		for( auto&& [_,user] : Users ){
			if( user.Rights.erase(pk) ) //operator+= enters a resource's rights with each permission on it.
				std::erase_if( user.Permissions, [pk]( let& p ){ return p.second.ResourcePK==pk; } );
		}
	}
	α Authorize::UpdateResource( ResourcePK pk, const jobject& args )ε->bool{
		ul _{ Mutex };
		auto p = Resources.find( pk );
		if( p==Resources.end() ){//another app's, or one that just moved to this one's schema, with grants the event doesn't name:  that takes a load.
			THROW_IFX( args.contains("schemaName"), Exception(SRCE_CUR, ELogLevel::Debug, "Resource not found pk: {}, args:'{}'", pk.Value, serialize(args)) );
			return false;
		}
		Resource updated{ p->second };
		auto set = [&]( sv name, string& member ){
			if( args.contains(name) )
				member = Json::FindDefaultSV( args, name );
		};
		set( "schemaName", updated.Schema );
		set( "slug", updated.Slug );
		set( "criteria", updated.Criteria );
		if( updated.Schema==p->second.Schema && updated.Slug==p->second.Slug && updated.Criteria==p->second.Criteria )
			return false;
		Unindex( p->second );
		Index( updated );
		p->second = move( updated );
		return true;
	}
	//A pk names one row.  No pk - the fan-out could not pick one, because a by-slug delete hit several - names every row of that
	//schema+slug, and the db changed all of them, so the cache does too (access-review3 #22).
	α Authorize::UpdateResourceDeleted( ResourcePK pk, sv schemaName, const jobject& args, bool restored )ε->void{
		ul _{ Mutex };
		if( !pk )
			pk = ResourcePK{ Json::FindNumber<ResourcePK::Type>(args, "id").value_or(0) };
		let slug = Json::FindSV( args, "slug" );
		let criteria = args.contains( "criteria" ) ? Json::FindDefaultSV( args, "criteria" ) : optional<sv>{};//null is a root's.
		uint applied{};
		for( auto&& [resourcePK, resource] : Resources ){ //&&: flat_map iterates a proxy pair.
			//without a pk the event is of every row its key matched in the db:  each schema's and each criteria's, where it names none.
			if( pk ? pk!=resource.PK : !((schemaName.empty() || resource.Schema==schemaName) && slug && *slug==resource.Slug && (!criteria || *criteria==resource.Criteria)) )
				continue;
			++applied;
			resource.IsDeleted = restored ? optional<DB::DBTimePoint>{} : DB::DBClock::now();
			if( restored )
				Index( resource );
			else
				Unindex( resource );//this row alone, as the loader would leave it.  A missing root already disables its slug (FindActiveResourcePKLocked);  erasing the slug's criteria rows with it lost them until a restart.
			DBGT( _ptags, "[{}.{}.{}]{} schema resource.", resource.Schema, resource.Slug, resource.PK.Value, restored ? "Restored" : "Deleted" );
		}
		// ie Testing schema where testing app isn't started.
		THROW_IFX( !applied, Exception(SRCE_CUR, ELogLevel::Debug, "Resource not found pk: {}, schema:'{}', args:'{}'", pk.Value, schemaName, serialize(args)) );
	}


	α Authorize::CreateUser( UserPK userPK, string name )ι->void{
		ul _{ Mutex };
		if( auto p = Users.find(userPK); p!=Users.end() )
			p->second.Name = move( name ); //the server's own second call, or a pk an older sqlite file reused after a purge the cache never saw - CreateResource's stale entry.
		else
			Users.emplace( userPK, User{userPK, move(name), false} );
	}
	α Authorize::RenameUser( UserPK userPK, string name )ι->void{
		ul _{ Mutex };
		if( auto p = Users.find(userPK); p!=Users.end() )
			p->second.Name = move( name );
	}
	α Authorize::DeleteUser( UserPK identityPK )ι->void{
		ul _{ Mutex };
		if( auto p = Users.find(identityPK); p!=Users.end() )
			p->second.IsDeleted = true;
	}
	//a purged identity's acl rows and memberships are inert (lookups skip what isn't in Users/Groups) but would leak for the process lifetime.
	α Authorize::PurgeIdentity( IdentityPK identityPK )ι->void{
		Acl.erase( identityPK );
		for( let& group : Groups )
			group.second.Members.erase( identityPK );//IdentityPK orders on Underlying(), so this matches a user or group member.
	}
	α Authorize::PurgeUser( UserPK identityPK )ι->void{
		ul _{ Mutex };
		Users.erase( identityPK );
		PurgeIdentity( identityPK );
	}
	α Authorize::RestoreUser( UserPK identityPK )ι->void{
		ul _{ Mutex };
		if( auto p = Users.find(identityPK); p!=Users.end() )
			p->second.IsDeleted = false;
	}
	α Authorize::DeleteGroup( GroupPK groupPK )ι->void{
		ul _{ Mutex };
		auto p = Groups.find( groupPK );
		if( p==Groups.end() || p->second.IsDeleted )
			return;
		auto users = RecursiveUsers( groupPK );//collect+clear while still active, RecursiveUsers early-outs on a deleted group.
		p->second.IsDeleted = true;//soft delete, symmetric with DeleteUser - RestoreGroup needs the row.
		if( users.size() )
			SetUserPermissions( users );
	}
	//TODO test on deleted members.
	α Authorize::TestAddGroupMember( GroupPK parentGroupPK/*groupD*/, flat_set<IdentityPK::Type>&& memberPKs, SL sl )ε->void{
		rl _{ Mutex };
		//access_groups' fk is to access_identities, so the insert alone would give a user members (access-refactor B5).
		THROW_IFX( Users.contains({parentGroupPK.Value}), Exception(sl, ELogLevel::Debug, "Identity '{}' is a user - only a group has members.", parentGroupPK.Value) );
		for( let memberPK : memberPKs ){
			if( Users.contains({memberPK}) )
				continue;
			GroupPK childGroup{ memberPK };/*GroupA*/
			THROW_IFX( childGroup==parentGroupPK, Exception(sl, ELogLevel::Debug, "Group cannot be a member of itself.") );
			if( IsChild(Groups, childGroup, parentGroupPK) )
				throw Exception{ sl, ELogLevel::Debug, "Group '{}' cannot be a member of '{}' because it is a ancester.", childGroup.Value, parentGroupPK.Value };
		}
	}
	α Authorize::PurgeGroup( GroupPK groupPK )ι->void{
		ul _{ Mutex };
		auto p = Groups.find( groupPK );
		if( p==Groups.end() )
			return;
		if( p->second.IsDeleted )
			Groups.erase( p );//members were cleared+recalculated when it was deleted.
		else
			RecalcGroupMembers( groupPK, true );//collect+clear the members before erasing, RecursiveUsers can't find them after.
		PurgeIdentity( groupPK );//after the recalc - the group is already out of Groups, so its acl rows are inert either way.
	}

	α Authorize::TestAddRoleMember( RolePK parent, RolePK child, SL sl )ε->void{
		THROW_IFX( parent==child, Exception(sl, ELogLevel::Debug, "Role cannot be a member of itself.") );
		flat_set<RolePK> visited;
		function<bool( RolePK,RolePK )> isChild = [&]( RolePK parent, RolePK child )->bool {
			Mutex.AssertReaderHeld();//a std::function's call isn't analyzed, so an attribute here would be unchecked.
			auto children = visited.emplace( parent ).second ? Roles.find( parent ) : Roles.end();//visited guards cycles in existing data.
			if( children==Roles.end() )
				return false;
			for( PermissionRole member : children->second.Members ){
				if( let role = get_if<RolePK>(&member); role && (*role==child || isChild(*role, child)) )
					return true;
			}
			return false;
		};
		rl _{ Mutex };
		THROW_IFX( isChild(child, parent), Exception(sl, ELogLevel::Debug, "Role '{}' cannot be a member of '{}' because it is a ancester.", child.Value, parent.Value) );
	}
	α Authorize::IsRoleMember( RolePK parent, RolePK child )Ι->bool{
		rl _{ Mutex };
		auto p = Roles.find( parent );
		return p!=Roles.end() && p->second.Members.contains( PermissionRole{child} );
	}
	α Authorize::AddRolePermission( RolePK rolePK, const Permission& permission, const jobject& jResource )ι->void{
		ul _{ Mutex };
		Resource resource{ jResource };
		optional<ResourcePK> resourcePK;
		auto found = FindResourceLocked( resource );
		//The grant names its row - pk, schema and slug - and the entry cached under that pk is another resource:  sqlite reuses a
		//purged pk and this cache can miss a purge (CreateResource), so it is a stale row.  Taken as this one, the grant -
		//and every later grant on the new row by id - landed on the old row's slug (reviews/m3-closing.md #11).  Replace it.
		let names = [&]( const Resource& cached )->bool{//what the payload says, where it says it - a grant by slug alone names no schema
			return cached.Slug!=resource.Slug || (resource.Schema.size() && cached.Schema!=resource.Schema) || (jResource.contains("criteria") && cached.Criteria!=resource.Criteria);
		};
		if( found && found->PK==resource.PK && resource.Slug.size() && names(*found) ){
			Unindex( *found );
			found = nullptr;
		}
		if( found )
			resourcePK = found->PK;
		else if( resource.PK ){ //new resource, or a reused pk's
			auto& saved = Resources.insert_or_assign( resource.PK, move(resource) ).first->second;
			ASSERT( saved.Schema.size() && saved.Slug.size() );
			Index( saved );//as CreateResource:  a row a role grant created unenforced is cached - so a grant by id finds it, and enforcing it is the toggle's to do - but not enforced here (reviews/m3-closing.md #11)
			resourcePK = saved.PK;
		}
		if( auto existing = Permissions.find(permission.PK); existing!=Permissions.end() ){ //a re-grant, or a purged pk the db reused (sqlite) - the entry outlives PurgeAcl/RemoveRoleChildren, so take the resource from the payload like AddAcl does, not from the stale entry.
			existing->second.Allowed = permission.Allowed;
			existing->second.Denied = permission.Denied;
			if( resourcePK )
				existing->second.ResourcePK = *resourcePK;
		}
		else if( resourcePK )
			Permissions.emplace( permission.PK, Permission{permission.PK, *resourcePK, permission.Allowed, permission.Denied} );
		else
			DBGT( _ptags, "[{}]Role permission grants on '{}', a resource neither cached nor named by id in the grant - it applies once the resource loads.", permission.PK.Value, resource.Slug );//RoleMAwait now names every row it finds, deleted ones included (reviews/m3-closing.md #11), so this is a grant on a row the db does not have
		auto role = Roles.try_emplace( rolePK, rolePK, false );
		role.first->second.Members.emplace( permission.PK );
		Recalc();
		TRACET( _ptags, "[{}+{}]Added role permission.", rolePK.Value, permission.PK.Value );
	}
	α Authorize::AddRoleChild( RolePK parentRolePK, vector<RolePK>&& childRolePKs )ι->void{
		ul _{ Mutex };
		auto role = Roles.try_emplace( parentRolePK, parentRolePK, false );
		for( let childRolePK : childRolePKs )
			role.first->second.Members.emplace( childRolePK );

		Recalc();
		TRACET( _ptags, "[{}+{}]Added role child.", parentRolePK.Value, Str::Join(childRolePKs | std::views::transform(&RolePK::Value)) );
	}

	α Authorize::RemoveRoleChildren( RolePK rolePK, const flat_set<PermissionRole>& toRemove )ι->void{
		if( !toRemove.size() )
			return;
		ul _{ Mutex };
		auto role = Roles.find( rolePK );
		ASSERT( role!=Roles.end() );
		if( role==Roles.end() )
			return;
		for( let& member : toRemove )
			role->second.Members.erase( member );
		Recalc();
	}

	α	Authorize::DeleteRestoreRole( RolePK rolePK, bool deleted )ι->void{
		ul _{ Mutex };
		Roles.try_emplace( rolePK, rolePK, deleted ).first->second.IsDeleted = deleted;//a role no grant has named isn't cached, and its first would cache it live (access-review4 #11).
		Recalc();//not sure a better way than recalc all users.
	}
	α Authorize::PurgeRole( RolePK rolePK )ι->void{
		ul _{ Mutex };
		auto p = Roles.find( rolePK );
		if( p==Roles.end() )
			return;
		let deleted = p->second.IsDeleted;
		Roles.erase( p );
		const PermissionRole member{ rolePK };
		for( auto acl=Acl.begin(); acl!=Acl.end(); )//Acl is keyed by identity, so a role has to be swept by value.
			acl = acl->second==member ? Acl.erase( acl ) : std::next( acl );
		for( let& role : Roles )
			role.second.Members.erase( member );
		if( !deleted )
			Recalc();
	}

	α Authorize::AddPermission( IdentityPK identityPK, PermissionRole permissionRole, const flat_set<UserPK>& users )ι->void{
		flat_set<GroupPK> visitedGroups;
		AddPermission( identityPK, permissionRole, users, visitedGroups );
	}
	α Authorize::AddPermission( IdentityPK identityPK, PermissionRole permissionRole, const flat_set<UserPK>& users, flat_set<GroupPK>& visitedGroups )ι->void{
		if( auto pkUser = identityPK.IsUser() ? Users.find(identityPK.UserPK()) : Users.end(); pkUser!=Users.end() ){
			if( !users.empty() && !users.contains(pkUser->first) )
				return;
			flat_set<RolePK> visitedRoles;
			AddUserPermissions( pkUser->second, permissionRole, visitedRoles );
		}
		else if( auto group = identityPK.IsUser() ? Groups.end() : Groups.find(identityPK.GroupPK()); group!=Groups.end() && !group->second.IsDeleted && visitedGroups.emplace(group->first).second ){//deleted groups don't propagate, mirrors RecursiveUsers.
			for( auto member : group->second.Members )
				AddPermission( member, permissionRole, users, visitedGroups );//user
		}
	}
	α Authorize::AddUserPermissions( User& user, PermissionRole permissionRole, flat_set<RolePK>& visitedRoles )ι->void{
		if( let permissionPK = get_if<PermissionPK>(&permissionRole) ){
			if( auto p = Permissions.find(*permissionPK); p!=Permissions.end() )
				user += p->second;
		}
		else if( auto rolePermissions = Roles.find(get<RolePK>(permissionRole)); rolePermissions!=Roles.end() && !rolePermissions->second.IsDeleted && visitedRoles.emplace(rolePermissions->first).second ){
			for( let& rolePermission : rolePermissions->second.Members )
				AddUserPermissions( user, rolePermission, visitedRoles );
		}
	}
	α Authorize::UpdatePermission( PermissionPK permissionPK, optional<ERights> allowed, optional<ERights> denied )ε->void{
		ul _{ Mutex };
		auto p = Permissions.find( permissionPK ); THROW_IF( p==Permissions.end(), "[{}]Permission not found", permissionPK.Value );
		p->second.Update( allowed, denied );
		for( let& user : Users )
			user.second.UpdatePermission( permissionPK, allowed, denied );
	}
	α Authorize::Recalc()ι->void{
		for( let& user : Users )
			user.second.Clear();
		SetUserPermissions( {} );
	}
	α Authorize::SetUserPermissions( const flat_set<UserPK>& users )ι->void{
		for( let& [identityPK,permissionRole] : Acl )
			AddPermission( identityPK, permissionRole, users );
	}

	//The guards are on the path, not visited sets:  a group or role reached two ways is two sources here, where enforcement
	//expands it once - the OR'd bits are the same either way.  Deleted groups and roles stop the walk as AddPermission and
	//AddUserPermissions do;  a deleted resource stays in the result - unenforced is what the reader is trying to see.
	α Authorize::UserRights( UserPK userPK )Ι->vector<ResourceRights>{
		rl _{ Mutex };
		auto user = Users.find( userPK );
		return user!=Users.end() && !user->second.IsDeleted ? IdentityRightsLocked( userPK ) : vector<ResourceRights>{};
	}
	α Authorize::IsLiveUser( UserPK userPK )Ι->bool{
		rl _{ Mutex };
		auto user = Users.find( userPK );
		return user!=Users.end() && !user->second.IsDeleted;
	}
	α Authorize::GroupRights( GroupPK groupPK )Ι->vector<ResourceRights>{
		rl _{ Mutex };
		auto group = Groups.find( groupPK );
		return group!=Groups.end() && !group->second.IsDeleted ? IdentityRightsLocked( groupPK ) : vector<ResourceRights>{};
	}
	α Authorize::IdentityRightsLocked( IdentityPK target )Ι->vector<ResourceRights>{
		flat_map<ResourcePK,ResourceRights> byResource;
		vector<GroupPK> groups; vector<RolePK> roles;//the path so far
		auto expand = [&]( this auto&& self, PermissionRole permissionRole ) ABSL_SHARED_LOCKS_REQUIRED(Mutex) ι->void {
			if( let permissionPK = get_if<PermissionPK>(&permissionRole) ){
				auto p = Permissions.find( *permissionPK );
				if( p==Permissions.end() )
					return;
				auto& resource = byResource.try_emplace( p->second.ResourcePK, ResourceRights{p->second.ResourcePK} ).first->second;
				resource.Rights.Allowed |= p->second.Allowed;
				resource.Rights.Denied |= p->second.Denied;
				resource.Sources.emplace_back( RightsSource{p->first, p->second.Allowed, p->second.Denied, groups, roles} );
			}
			else{
				let rolePK = get<RolePK>( permissionRole );
				auto role = Roles.find( rolePK );
				if( role==Roles.end() || role->second.IsDeleted || std::ranges::find(roles, rolePK)!=roles.end() )
					return;
				roles.push_back( rolePK );
				for( let& member : role->second.Members )
					self( member );
				roles.pop_back();
			}
		};
		//does the acl identity reach the target - itself, or a live group whose members do - expanding the grant along each way in.
		auto reach = [&]( this auto&& self, IdentityPK identity, PermissionRole permissionRole ) ABSL_SHARED_LOCKS_REQUIRED(Mutex) ι->void {
			if( identity.Value==target.Value ){
				expand( permissionRole );
				return;
			}
			if( identity.IsUser() )
				return;
			let groupPK = identity.GroupPK();
			auto group = Groups.find( groupPK );
			if( group==Groups.end() || group->second.IsDeleted || std::ranges::find(groups, groupPK)!=groups.end() )
				return;
			groups.push_back( groupPK );
			for( let& member : group->second.Members )
				self( member, permissionRole );
			groups.pop_back();
		};
		for( let& [identity, permissionRole] : Acl )
			reach( identity, permissionRole );
		vector<ResourceRights> y; y.reserve( byResource.size() );
		for( auto&& [pk, resource] : byResource ){ //&&: flat_map iterates a proxy pair.
			if( auto p = Resources.find(pk); p!=Resources.end() )
				resource.Cached = p->second;
			y.push_back( move(resource) );
		}
		return y;
	}
	α Authorize::Holders( ResourcePK resourcePK )Ι->optional<ResourceHolders>{
		rl _{ Mutex };
		auto resource = Resources.find( resourcePK );
		if( resource==Resources.end() )
			return {};
		ResourceHolders y{ resource->second };
		auto add = []( HolderRights& holder, RightsSource source ){
			holder.Rights.Allowed |= source.Allowed;
			holder.Rights.Denied |= source.Denied;
			holder.Sources.push_back( move(source) );
		};
		auto onResource = [&]( PermissionPK permissionPK ) ABSL_SHARED_LOCKS_REQUIRED(Mutex) ι->const Permission* {
			auto p = Permissions.find( permissionPK );
			return p!=Permissions.end() && p->second.ResourcePK==resourcePK ? &p->second : nullptr;
		};
		vector<RolePK> roles;//the path so far, the role being expanded first - on-path cycle guard, as UserRights has.
		auto expand = [&]( this auto&& self, const Role& role, vector<RightsSource>& sources ) ABSL_SHARED_LOCKS_REQUIRED(Mutex) ι->void {
			for( let& member : role.Members ){
				if( let permissionPK = get_if<PermissionPK>(&member) ){
					if( let permission = onResource(*permissionPK) )
						sources.emplace_back( RightsSource{*permissionPK, permission->Allowed, permission->Denied, {}, {roles.begin()+1, roles.end()}} );
					continue;
				}
				let childPK = get<RolePK>( member );
				auto child = Roles.find( childPK );
				if( child==Roles.end() || child->second.IsDeleted || std::ranges::find(roles, childPK)!=roles.end() )
					continue;
				roles.push_back( childPK );
				self( child->second, sources );
				roles.pop_back();
			}
		};
		flat_map<RolePK,vector<RightsSource>> roleSources;
		for( let& [rolePK, role] : Roles ){
			if( role.IsDeleted )
				continue;
			vector<RightsSource> sources;
			roles = { rolePK };
			expand( role, sources );
			if( sources.empty() )
				continue;
			auto& holder = y.Roles[rolePK];
			for( let& source : sources )
				add( holder, source );
			roleSources.emplace( rolePK, move(sources) );
		}
		vector<GroupPK> groups;//the path so far
		auto reach = [&]( this auto&& self, IdentityPK identity, const vector<RightsSource>& sources ) ABSL_SHARED_LOCKS_REQUIRED(Mutex) ι->void {
			auto addAll = [&]( HolderRights& holder ){
				for( auto source : sources ){
					source.Groups = groups;
					add( holder, move(source) );
				}
			};
			if( identity.IsUser() ){
				if( auto user = Users.find(identity.UserPK()); user!=Users.end() && !user->second.IsDeleted )//a deleted user is refused everything (FindUserLocked).
					addAll( y.Users[user->first] );
				return;
			}
			let groupPK = identity.GroupPK();
			auto group = Groups.find( groupPK );
			if( group==Groups.end() || group->second.IsDeleted || std::ranges::find(groups, groupPK)!=groups.end() )
				return;
			addAll( y.Groups[groupPK] );
			groups.push_back( groupPK );
			for( let& member : group->second.Members )
				self( member, sources );
			groups.pop_back();
		};
		for( let& [identity, permissionRole] : Acl ){
			vector<RightsSource> sources;
			if( let permissionPK = get_if<PermissionPK>(&permissionRole) ){
				if( let permission = onResource(*permissionPK) )
					sources.emplace_back( RightsSource{*permissionPK, permission->Allowed, permission->Denied, {}, {}} );
			}
			else if( auto role = roleSources.find(get<RolePK>(permissionRole)); role!=roleSources.end() ){
				for( auto source : role->second ){
					source.Roles.insert( source.Roles.begin(), role->first );
					sources.push_back( move(source) );
				}
			}
			if( sources.size() )
				reach( identity, sources );
		}
		return y;
	}
}