#include "gtest/gtest.h"
#include <absl/cleanup/cleanup.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/io/json.h>
#include <jde/fwk/str.h>
#include <jde/access/server/awaits/AclAwait.h>
#include <jde/access/server/awaits/ResourceRightsAwait.h>
#include <jde/access/server/awaits/IdentityRightsAwait.h>
#include <jde/access/Authorize.h>
#include <jde/access/AccessListener.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/db/meta/Table.h>
#include "../src/accessInternal.h"
#include "../src/awaits/AclLoadAwait.h"
#include "globals.h"

#define let const auto
namespace Jde::Access{
	α Tests::SelectAcl( IdentityPK identityPK, string resourceSlug )ε->jobject{
		jobject vars{ {"identityId", identityPK.Underlying()}, {"resource", resourceSlug} };
		let q = "acl( identityId:$identityId ){ identityId permissionRight{ id allowed denied resource(slug:$resource){deleted}} }";
		let acl = BlockAwait( Server::AclQLSelectAwait{ QL::ParseQuery(q, vars, Schemas()), GetRoot()} ).as_array();
		return acl.empty() ? jobject{} : Json::AsObject(acl[0], "/permissionRight");
	}
	α Tests::SelectAcl( IdentityPK identityPK, RolePK rolePK )ε->jobject{
		let ql = Ƒ( "acl(identityId:{})<identityId role(id:{})<id slug deleted>>", identityPK.Underlying(), rolePK.Value );
		let acl = QL().QuerySync<jarray>( Str::Replace(Str::Replace(ql,"<","{"), ">", "}"), {}, GetRoot() );
		return acl.empty() ? jobject{} : Json::AsObject(acl[0], "/role");
	}
	α Tests::CreateAcl( IdentityPK identityPK, ERights allowed, ERights denied, string resource, UserPK executer )ε->PermissionPK{
		let resourcePK = Json::AsNumber<ResourcePK::Type>( SelectResource(resource, {UserPK::System}, true), "id" );
		jobject vars{ {"id", identityPK.Underlying()}, {"allowed", underlying(allowed)}, {"denied", underlying(denied)}, {"resource", resourcePK} };
		let q = "createAcl( identity:{ id:$id }, permissionRight:{ allowed:$allowed, denied:$denied, resource:{id:$resource}} ){ permissionRight{id} }";
		let y = BlockAwait( Server::AclQLAwait{ QL::ParseM(q, vars, Schemas()), executer} ).as_object();
		return PermissionPK{Json::AsNumber<PermissionPK::Type>( y, "permissionRight/id" )};
	}
	α Tests::PurgeAcl( IdentityPK identityPK, PermissionPK permissionPK, UserPK executer )ε->void{
		let q = Ƒ( "purgeAcl( identity:{{ id:{} }}, permissionRight:{{ id:{} }} )", identityPK.Underlying(), permissionPK.Value );
		BlockAwait( Server::AclQLAwait{ QL::ParseM(q, {}, Schemas()), executer} );
	}
	α Tests::CreateAcl( IdentityPK identityPK, RolePK rolePK, UserPK executer )ε->void{
		let existing = SelectAcl( identityPK, rolePK );
		if( existing.empty() ){
			jobject vars{ {"id", identityPK.Underlying()}, {"roleId", rolePK.Value} };
			let q = "createAcl( identity:{ id:$id }, role:{ id:$roleId } )";
			BlockAwait( Server::AclQLAwait{ QL::ParseM(q, vars, Schemas()), executer} );
		}
	}
	α Tests::RestoreResource( string name, UserPK executer )ε->void{
		auto resource = SelectResource( name, executer, true );
		if( !resource.at("deleted").is_null() )
			Restore( "resources", GetId(resource), executer );
	}
}
namespace Jde::Access::Tests{
	α AddRolePermission( RolePK rolePK, sv resourceName, ERights allowed, ERights denied, UserPK executer )ε->jobject;
	α AddRoleMember( RolePK parentRolePK, RolePK childRolePK, UserPK executer )ε->jobject;
	α RemoveRolePermission( RolePK rolePK, PermissionPK permissionPK, UserPK executer )ε->jvalue;
	α RemoveRoleMember( RolePK parentRolePK, RolePK childRolePK, UserPK executer )ε->jvalue;
	α InsertRoleMember( RolePK parentRolePK, RolePK childRolePK, UserPK executer )ε->jvalue;
	α GetRoleChild( RolePK parentRolePK, RolePK childRolePK, UserPK executer )ε->jobject;
	using namespace Json;
	class AclTests : public ::testing::Test{
	protected:
		Ω SetUpTestCase()->void;

		α TestEnabeledPermissions( str resourceName, str slug, UserPK executer )ε;
		static flat_map<string,jobject> _users;
		static flat_map<string,UserPK> _usersPKs;
		static ResourcePK _resourcePK;
	};
	flat_map<string,jobject> AclTests::_users;
	flat_map<string,UserPK> AclTests::_usersPKs;
	ResourcePK AclTests::_resourcePK;

	α GetAcl( IdentityPK identityPK, string resource, ERights allowed, ERights denied )ε->jobject{
		auto entry = SelectAcl( identityPK, resource );
		if( entry.empty() ){
			CreateAcl( identityPK, allowed, denied, resource, GetRoot() );
			entry = SelectAcl( identityPK, resource );
		}
		else{
			let existingAllowed = (ERights)Json::AsNumber<uint8>( entry, "allowed" ); //ToRights( Json::AsArray(entry, "allowed") );
			let existingDenied = (ERights)Json::AsNumber<uint8>( entry, "denied" ); //ToRights( Json::AsArray(entry, "denied") );
			if( allowed!=existingAllowed || existingDenied!=denied ){
				let update = Ƒ( "mutation updatePermissionRight( id:{}, allowed:{}, denied:{} )", Json::AsNumber<PermissionPK::Type>(entry, "id"), underlying(allowed), underlying(denied) );
				let updateJson = QL().QuerySync( update, {}, GetRoot() );
				entry = SelectAcl( identityPK, resource );
			}
		}
		return entry;
	}

	α AclTests::SetUpTestCase()ε->void{
		array<string,10> users{ "intruder", "creator", "reader", "updater", "deleter", "purger", "admin", "subscriber", "executor", "root" };
		let resourceSlug = "groups";
		let resource = SelectResource( resourceSlug, GetRoot(), true );
		_resourcePK = ResourcePK{ GetId(resource) };
		if( resource.at("deleted").is_null() )
			Delete( "resources", GetId(resource), GetRoot() );

		auto allowed = ERights::None;
		for( let& user : users ){
			let& juser = Tests::Get( "user", user, GetRoot() );
			UserPK userPK{ GetId(juser) };
			_usersPKs.emplace( user, userPK );
			let acl = GetAcl( userPK, resourceSlug, allowed, ERights::None );
			allowed = allowed==ERights::None
				? ERights::Create
				: allowed==ERights::Execute ? ERights::All : (ERights)(underlying(allowed)<<1);
			_users.emplace( user, acl );
		}
	}

	TEST_F( AclTests, DisabledPermissions ){
		let resourceName = "groups";
		let resource = SelectResource( resourceName, GetRoot() );
		if( resource.at("deleted").is_null() )
			Delete( "resources", GetId(resource), GetRoot() );
		let intruderPK = _usersPKs["intruder"];
		let groupId = TestCrud( "group", "DisabledPermission-Test-Member", intruderPK );
		TestAdd( resourceName, groupId, {_usersPKs["intruder"].Value, _usersPKs["creator"].Value, _usersPKs["reader"].Value}, intruderPK );
		TestRemove( resourceName, groupId, {_usersPKs["intruder"].Value, _usersPKs["creator"].Value}, intruderPK );
		TestPurge( resourceName, groupId, intruderPK );
	}

	α AclTests::TestEnabeledPermissions( str resourceName, str slug, UserPK executer )ε{
		let groupId = TestUnauthCrud( resourceName, slug, executer );
		TestUnauthAddRemove( resourceName, groupId, {_usersPKs["intruder"].Value, _usersPKs["creator"].Value, _usersPKs["reader"].Value}, executer );
		TestUnauthPurge( resourceName, groupId, executer );
		EXPECT_THROW( CreateAcl(_usersPKs["intruder"], ERights::All, ERights::None, resourceName, executer), Exception );
		const RolePK rolePK{ GetId( Get("role", "EnabledPermissionsTest", GetRoot()) ) };
		if( let existingPermission = GetRolePermission( rolePK, resourceName, GetRoot() ); !existingPermission.empty() )
			RemoveRolePermission( rolePK, PermissionPK{GetId(existingPermission)}, GetRoot() );
		EXPECT_THROW( InsertRolePermission(rolePK, resourceName, ERights::All, ERights::None, executer), Exception );
		RestoreResource( "roles", GetRoot() );
		EXPECT_THROW( CreateAcl(_usersPKs["intruder"], rolePK, executer), Exception );
		//review #3 #1 - RoleMAwait's add/remove branches gate on the executer, not only the cycle check.
		const RolePK childRolePK{ GetId( Get("role", "EnabledPermissionsTestChild", GetRoot()) ) };
		EXPECT_THROW( InsertRoleMember(rolePK, childRolePK, executer), Exception );
		EXPECT_THROW( RemoveRoleMember(rolePK, childRolePK, executer), Exception );
		EXPECT_TRUE( GetRoleChild(rolePK, childRolePK, GetRoot()).empty() );
		const PermissionPK permissionPK{ GetId(AddRolePermission(rolePK, resourceName, ERights::Read, ERights::None, GetRoot())) };
		EXPECT_THROW( RemoveRolePermission(rolePK, permissionPK, executer), Exception );
		EXPECT_FALSE( GetRolePermission(rolePK, resourceName, GetRoot()).empty() );
		const PermissionPK aclPermissionPK{ GetId(_users["reader"]) };//a direct acl grant, not a role member - access_role_remove would drop its rights row unscoped.
		EXPECT_THROW( RemoveRolePermission(rolePK, aclPermissionPK, executer), Exception );
		EXPECT_EQ( GetId(SelectAcl(_usersPKs["reader"], resourceName)), aclPermissionPK.Value );
		RemoveRolePermission( rolePK, permissionPK, GetRoot() );//an admin still passes the gate.
		EXPECT_TRUE( GetRolePermission(rolePK, resourceName, GetRoot()).empty() );
	}

	TEST_F( AclTests, EnabledPermissions ){
		let resourceName = "groups";
		RestoreResource( resourceName, GetRoot() );
		TestEnabeledPermissions( resourceName, "EnabledPermissions-Group3", _usersPKs["intruder"] );
		TRACET( ELogTags::Test, "EnabledPermissions" );
	}

	TEST_F( AclTests, DeletedUser ){
		let resourceName = "groups";
		RestoreResource( resourceName, GetRoot() );
		auto juser = GetUser( "deletedRoot", GetRoot(), true );
		UserPK executer{ GetId( juser ) };
		GetAcl( executer, "groups", ERights::All, ERights::None );
		if( !Json::FindTimePoint(juser, "deleted") )
			Delete( "users", GetId(juser), GetRoot() );
		TestEnabeledPermissions( resourceName, "AclTests-DeletedUser-Member", executer );
	}

	TEST_F( AclTests, TestHierarchy ){
		let groupResource = "groups";
		RestoreResource( groupResource, GetRoot() );
		let adminGroup = Tests::GetGroup( "HierarchyGroupAdmin", GetRoot() );
		GroupPK adminGroupPK{ GetId( adminGroup ) };

		let userGroup = Tests::GetGroup( "HierarchyGroupUsers", GetRoot() );
		let userGroupMembers = AsArray( userGroup, "groupMembers" );
		GroupPK userGroupPK{ GetId( userGroup ) };
		UserPK hierarchyUser{ GetId( GetUser("hierarchyUser", GetRoot()) ) };
		if( find_if(userGroupMembers, [=](const jvalue& member){ return GetId(Json::AsObject(member))==hierarchyUser.Value; })==userGroupMembers.end() )
			AddToGroup( userGroupPK, {hierarchyUser,adminGroupPK}, GetRoot() );
		const UserPK adminPK{ GetId( GetUser("hierarchyAdmin", GetRoot()) ) };
		let adminGroupMembers = AsArray( adminGroup, "groupMembers" );
		if( find_if(adminGroupMembers, [adminPK](const jvalue& member){ return GetId(Json::AsObject(member))==adminPK.Value; })==adminGroupMembers.end() )
			AddToGroup( adminGroupPK, {adminPK}, GetRoot() );

		const RolePK userRolePK{ GetId( Get("role", "HierarchyGroupUserRole", GetRoot()) ) };
		AddRolePermission( userRolePK, groupResource, ERights::Read, ERights::None, GetRoot() );
		const RolePK adminRolePK{ GetId( Get("role", "HierarchyGroupAdminRole", GetRoot()) ) };
		AddRolePermission( adminRolePK, groupResource, ERights::All & ~ERights::Read, ERights::None, GetRoot() );
		AddRoleMember( adminRolePK, userRolePK, GetRoot() );
		CreateAcl( userGroupPK, userRolePK, GetRoot() );
		CreateAcl( adminGroupPK, adminRolePK, GetRoot() );

		string testGroupSlug{ "hierarchyGroupTest" };
		auto testGroup = SelectGroup( testGroupSlug, hierarchyUser, true );
		if( !testGroup.empty() )
			PurgeGroup( {GetId(testGroup)}, adminPK );
		EXPECT_THROW( Create(groupResource, testGroupSlug, hierarchyUser), Exception );
		Create( groupResource, testGroupSlug, adminPK );
		testGroup = GetGroup( testGroupSlug, hierarchyUser );
		GroupPK testGroupPK{ GetId(testGroup) };
		TestUnauthUpdateName( groupResource, testGroupPK.Value, hierarchyUser, "newName" );
		TestUnauthDeleteRestore( groupResource, testGroupPK.Value, hierarchyUser );
		vector<uint> members{ userGroupPK.Value,adminGroupPK.Value, hierarchyUser.Value, adminPK.Value };
		TestUnauthAddRemove( groupResource, testGroupPK.Value, members, hierarchyUser );
		TestUnauthPurge( groupResource, testGroupPK.Value, hierarchyUser );
		PurgeGroup( testGroupPK, adminPK );

		let testGroupPK2 = TestCrud( groupResource, testGroupSlug, adminPK );
		TestAdd( groupResource, testGroupPK2, members, adminPK );
		TestRemove( groupResource, testGroupPK2, {hierarchyUser.Value, adminPK.Value}, adminPK );
		TestPurge( groupResource, testGroupPK2, adminPK );

		EXPECT_THROW( CreateAcl(_usersPKs["intruder"], ERights::All, ERights::None, groupResource, hierarchyUser), Exception );
		const RolePK rolePK{ GetId( Get("role", "HierarchyPermissionsTest", GetRoot()) ) };
		if( auto permission = GetRolePermission(rolePK, groupResource, GetRoot()); !permission.empty() )
			RemoveRolePermission( rolePK, PermissionPK{GetId(permission)}, GetRoot() );
		EXPECT_THROW( InsertRolePermission(rolePK, groupResource, ERights::All, ERights::None, hierarchyUser), Exception );
	}
	TEST_F( AclTests, TestDeny ){
		let resourceName = "groups";
		RestoreResource( resourceName, GetRoot() );

		let deniedGroup = Tests::GetGroup( "DeniedGroup", GetRoot() );
		let deniedGroupPK = GetId( deniedGroup );
		let allowedGroup = Tests::GetGroup( "allowedGroup", GetRoot() );
		let allowedGroupMembers = AsArray( allowedGroup, "groupMembers" );
		let allowedGroupPK = GetId( allowedGroup );
		UserPK executer{ GetId(GetUser("deniedUser", GetRoot())) };
		if( find_if(allowedGroupMembers, [executer](const jvalue& member){ return GetId(Json::AsObject(member))==executer.Value; })==allowedGroupMembers.end() )
			AddToGroup( {allowedGroupPK}, {executer}, GetRoot() );
		let deniedGroupMembers = AsArray( deniedGroup, "groupMembers" );
		if( find_if(deniedGroupMembers, [executer](const jvalue& member){ return GetId(Json::AsObject(member))==executer.Value; })==deniedGroupMembers.end() )
			AddToGroup( {deniedGroupPK}, {executer}, GetRoot() );

		const RolePK deniedRolePK{ GetId( Get("role", "DeniedRole", GetRoot()) ) };
		AddRolePermission( deniedRolePK, resourceName, ERights::None, ERights::All, GetRoot() );
		const RolePK allowedRolePK{ GetId( Get("role", "AllowedRole", GetRoot()) ) };
		AddRolePermission( allowedRolePK, resourceName, ERights::All, ERights::None, GetRoot() );
		CreateAcl( GroupPK{deniedGroupPK}, deniedRolePK, GetRoot() );
		CreateAcl( GroupPK{allowedGroupPK}, allowedRolePK, GetRoot() );
		TestEnabeledPermissions( resourceName, "AclTests-TestDeny-Group", executer );
	}
	TEST_F( AclTests, RemoveRoleChild ){
		let resourceName = "groups";
		RestoreResource( resourceName, GetRoot() );
		UserPK executer{ GetId( GetUser("roleChildUser", GetRoot()) ) };
		const RolePK parentRolePK{ GetId( Get("role", "RoleChildParent", GetRoot()) ) };
		const RolePK childRolePK{ GetId( Get("role", "RoleChildChild", GetRoot()) ) };
		AddRolePermission( childRolePK, resourceName, ERights::All, ERights::None, GetRoot() );//rights live on the child only.
		AddRoleMember( parentRolePK, childRolePK, GetRoot() );
		CreateAcl( executer, parentRolePK, GetRoot() );
		TestPurge( resourceName, TestCrud(resourceName, "AclTests-RoleChild-Group", executer), executer );//inherited through the child.

		RemoveRoleMember( parentRolePK, childRolePK, GetRoot() );
		TestUnauthPurge( resourceName, TestUnauthCrud(resourceName, "AclTests-RoleChild-Group", executer), executer );
	}
	TEST_F( AclTests, PurgeAcl ){
		let resourceName = "groups";
		RestoreResource( resourceName, GetRoot() );
		UserPK executer{ GetId( GetUser("purgeAclUser", GetRoot()) ) };
		let permissionPK = PermissionPK{Json::AsNumber<PermissionPK::Type>( GetAcl(executer, resourceName, ERights::All, ERights::None), "id" )};
		let groupId = TestCrud( resourceName, "AclTests-PurgeAcl-Group", executer );
		TestPurge( resourceName, groupId, executer );
		PurgeAcl( executer, permissionPK, GetRoot() );
		let groupId2 = TestUnauthCrud( resourceName, "AclTests-PurgeAcl-Group", executer );
		TestUnauthPurge( resourceName, groupId2, executer );
	}
	//access-review3 #5:  the permissionRight change subscription was registered under `permissions` while updatePermissionRight
	//publishes under `permission_rights`, so AccessListener::PermissionUpdated never fired and a grant narrowed through the UI kept
	//its old rights in the cache until restart.  ql-review3 #8 re-keyed it; SubscriptionTests pins the fan-out with an explicit
	//subscription, this pins the startup registration end to end - the mutation, then Authorize::Rights.
	TEST_F( AclTests, UpdatePermissionRightReachesTheCache ){
		let resourceName = "groups";
		RestoreResource( resourceName, GetRoot() );
		UserPK executer{ GetId( GetUser("permissionUpdateUser", GetRoot()) ) };
		let permissionPK = PermissionPK{Json::AsNumber<PermissionPK::Type>( GetAcl(executer, resourceName, ERights::All, ERights::None), "id" )};
		ASSERT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::All );
		auto update = [&]( sv args ){ QL().QuerySync<jvalue>( Ƒ("mutation updatePermissionRight( id:{}, {} )", permissionPK.Value, args), {}, GetRoot() ); };

		update( "allowed:0, denied:0" );
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::None ); //revoked - without a restart.
		update( Ƒ("allowed:{}", underlying(ERights::All)) ); //widened, denied omitted - a partial update must leave the other side alone.
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::All );
		update( Ƒ("denied:{}", underlying(ERights::Update)) );
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::All & ~ERights::Update );
		PurgeAcl( executer, permissionPK, GetRoot() );
	}
	Ω storedRights( PermissionPK pk, sv column )ε->string{
		return serialize( AsObject(QL().QuerySync<jarray>(Ƒ("permissionRights( id:{} ){{ allowed denied }}", pk.Value), {}, GetRoot()).at(0)).at(column) );
	}
	//ql-review4 #11:  a flags column sent a name, `true` or null was written as 0 and answered a success, so a denial was cleared.
	TEST_F( AclTests, AnUpdateTakesARightByItsName ){
		const string resourceName{ "groups" };
		RestoreResource( resourceName, GetRoot() );
		const UserPK user{ GetId(GetUser("review4-11-update", GetRoot())) };
		let pk = CreateAcl( user, ERights::All, ERights::None, resourceName, GetRoot() );
		let update = [&]( sv args ){ QL().QuerySync<jvalue>( Ƒ("mutation updatePermissionRight( id:{}, {} )", pk.Value, args), {}, GetRoot() ); };

		update( R"(denied:"Read")" );
		EXPECT_EQ( storedRights(pk, "denied"), R"(["Read"])" );
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, user), ERights::All & ~ERights::Read ) << "the running cache";
		for( let args : {"denied:true", "denied:null"} ){
			try{
				update( args );
				ADD_FAILURE() << "taken:  " << args;
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << args << " - " << e.what();
			}
			EXPECT_EQ( storedRights(pk, "denied"), R"(["Read"])" ) << args;
			EXPECT_EQ( Authorizer()->Rights("access", resourceName, user), ERights::All & ~ERights::Read ) << args;
		}
		update( "denied:[]" );
		EXPECT_EQ( storedRights(pk, "denied"), "[]" );
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, user), ERights::All );
		PurgeAcl( user, pk, GetRoot() );
		PurgeUser( user, GetRoot() );
	}
	//The row held 0 for rights sent by name, where the cache read them.
	TEST_F( AclTests, AGrantTakesRightsByName ){
		const string resourceName{ "groups" };
		RestoreResource( resourceName, GetRoot() );
		const UserPK user{ GetId(GetUser("review4-11-grant", GetRoot())) };
		let grant = Ƒ( R"(createAcl( identity:{{ id:{} }}, permissionRight:{{ allowed:["Read","Update"], denied:"Purge", resource:{{ id:{} }} }} ){{ permissionRight{{ id }} }})", user.Value, GetId(SelectResource(resourceName, GetRoot())) );
		const PermissionPK pk{ AsNumber<PermissionPK::Type>(BlockAwait(Server::AclQLAwait{QL::ParseM(grant, {}, Schemas()), GetRoot()}).as_object(), "permissionRight/id") };
		EXPECT_EQ( storedRights(pk, "allowed"), R"(["Read","Update"])" );
		EXPECT_EQ( storedRights(pk, "denied"), R"(["Purge"])" );
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, user), ERights::Read | ERights::Update );
		PurgeAcl( user, pk, GetRoot() );
		PurgeUser( user, GetRoot() );
	}
	//access-review3 #6:  Permission's jobject ctor was noexcept but read id/allowed/denied with the throwing Json::AsNumber.  The
	//mutation layer defaults an omitted allowed/denied to 0 and the notification is built from the mutation's args, so a
	//roleAdded without one of them crossed the noexcept boundary in RoleChanged and took the process down with std::terminate -
	//every subscriber's, the AppServer's included.  Drive the real listener with those payloads directly;  the permission pk is
	//invented, the cache is the subject.
	TEST_F( AclTests, PartialPermissionRightPayloadDoesNotTerminate ){
		let resourceName = "groups";
		RestoreResource( resourceName, GetRoot() );
		let resourcePK = GetId( SelectResource(resourceName, GetRoot()) );
		UserPK executer{ GetId( GetUser("partialPayloadUser", GetRoot()) ) };
		const RolePK rolePK{ GetId( Get("role", "PartialPayloadRole", GetRoot()) ) };
		CreateAcl( executer, rolePK, GetRoot() );
		ASSERT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::None ); //the role holds nothing yet.

		AccessListener listener{ QLPtr() };
		let roleAdded = (QL::SubscriptionId)underlying( ESubscription::Role | ESubscription::Added );
		auto notify = [&]( jobject permissionRight ){
			permissionRight["resource"] = jobject{ {"id", resourcePK} };
			listener.OnChange( jvalue{jobject{{"roleAdded", jobject{{"id", rolePK.Value}, {"permissionRight", move(permissionRight)}}}}}, roleAdded );
		};
		constexpr PermissionPK fakePK{ 987654321 };
		notify( {{"id", fakePK.Value}, {"allowed", underlying(ERights::Read)}} ); //denied omitted - used to terminate here.
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::Read );
		notify( {{"id", fakePK.Value}, {"denied", underlying(ERights::Read)}} ); //allowed omitted - None, as the mutation would have stored.
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::None );
		EXPECT_THROW( notify({{"allowed", underlying(ERights::All)}}), Exception ); //id omitted - unusable:  refused, not cached under pk 0, not terminated on.
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::None );
		//take the invented permission back out through the Removed path.  The role and its acl row stay (Get/CreateAcl are
		//get-or-create):  access_role_purge trips the acl fk on a role that is still assigned - finding 13, not this one.
		listener.OnChange( jvalue{jobject{{"roleRemoved", jobject{{"id", rolePK.Value}, {"permissionRight", jobject{{"id", fakePK.Value}}}}}}}, (QL::SubscriptionId)underlying(ESubscription::Role | ESubscription::Removed) );
		EXPECT_EQ( Authorizer()->Rights("access", resourceName, executer), ERights::None );
	}
	//#448:  an observer hears each change a listener applied to its cache, and none the cache refused.
	TEST_F( AclTests, AnObserverHearsEachAppliedChange ){
		std::atomic<uint> heard{};
		let handle = AccessListener::Observe( [&]{ ++heard; } );
		absl::Cleanup unobserve = [handle]{ AccessListener::Unobserve( handle ); };//on the way out of a throw too:  `heard` is this frame's.
		AccessListener listener{ QLPtr() };
		let updated = [&]{ listener.OnChange( jvalue{jobject{{"userUpdated", jobject{{"id", GetRoot().Value}}}}}, (QL::SubscriptionId)underlying(ESubscription::User | ESubscription::Updated) ); };
		updated();
		EXPECT_EQ( heard, 1u );
		EXPECT_THROW( listener.OnChange(jvalue{jobject{{"aclCreated", jobject{}}}}, (QL::SubscriptionId)underlying(ESubscription::Acl | ESubscription::Created)), Exception );
		EXPECT_EQ( heard, 1u ) << "a change the cache refused is none";
		std::move( unobserve ).Invoke();
		updated();
		EXPECT_EQ( heard, 1u );
	}
	//access-review3 #11:  purgeAcl gated on which key the client sent - role:{id} meant Administer of `roles`, whatever the pk was -
	//so a roles admin could revoke any identity's direct grant on any resource by spelling its pk as a role.  The gate now comes
	//from access_permissions.is_role, either spelling is accepted, and the notification carries the key the pk is, so the cache's
	//RemoveAcl finds the right entry whichever the client sent.
	TEST_F( AclTests, PurgeAclGatesOnWhatThePkIs ){
		RestoreResource( "roles", GetRoot() );
		RestoreResource( "groups", GetRoot() );
		UserPK rolesAdmin{ GetId( GetUser("purgeAclRolesAdmin", GetRoot()) ) };
		UserPK groupsAdmin{ GetId( GetUser("purgeAclGroupsAdmin", GetRoot()) ) };
		UserPK victim{ GetId( GetUser("purgeAclVictim", GetRoot()) ) };
		let rolesAdminPK = GetId( GetAcl(rolesAdmin, "roles", ERights::Administer, ERights::None) );
		let groupsAdminPK = GetId( GetAcl(groupsAdmin, "groups", ERights::Administer, ERights::None) );
		let grantPK = GetId( GetAcl(victim, "groups", ERights::Read, ERights::None) ); //a direct grant...
		const RolePK rolePK{ GetId( Get("role", "PurgeAclGateRole", GetRoot()) ) };
		AddRolePermission( rolePK, "groups", ERights::Update, ERights::None, GetRoot() );
		CreateAcl( victim, rolePK, GetRoot() ); //...and a role assignment, in the same pk space.
		ASSERT_EQ( Authorizer()->Rights("access", "groups", victim), ERights::Read | ERights::Update );
		auto purge = [&]( IdentityPK identity, sv key, uint pk, UserPK executer ){
			BlockAwait( Server::AclQLAwait{QL::ParseM(Ƒ("purgeAcl( identity:{{ id:{} }}, {}:{{ id:{} }} )", identity.Underlying(), key, pk), {}, Schemas()), executer} );
		};

		EXPECT_THROW( purge(victim, "role", grantPK, rolesAdmin), Exception ); //the finding:  a direct grant spelled as a role.
		EXPECT_EQ( GetId(SelectAcl(victim, "groups")), grantPK );
		EXPECT_THROW( purge(victim, "permissionRight", rolePK.Value, groupsAdmin), Exception ); //the mirror:  a role spelled as a permission.
		EXPECT_FALSE( SelectAcl(victim, rolePK).empty() );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", victim), ERights::Read | ERights::Update );

		purge( victim, "permissionRight", rolePK.Value, rolesAdmin ); //the right admin under the "wrong" spelling - what the pk is decides.
		EXPECT_TRUE( SelectAcl(victim, rolePK).empty() );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", victim), ERights::Read ); //and the cache dropped the role, not a permission of that pk.
		purge( victim, "role", grantPK, groupsAdmin );
		EXPECT_TRUE( SelectAcl(victim, "groups").empty() );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", victim), ERights::None );
		PurgeAcl( rolesAdmin, PermissionPK{rolesAdminPK}, GetRoot() );
		PurgeAcl( groupsAdmin, PermissionPK{groupsAdminPK}, GetRoot() );
	}
	//access-review4 #9:  createAcl's role:{id} took a direct grant's pk, gated on Administer of `roles` alone - so a roles admin
	//could hold any identity's grant on any resource, the cache typing the pk a role until a restart read it as the grant.
	TEST_F( AclTests, CreateAclTakesNoGrantForARole ){
		RestoreResource( "roles", GetRoot() );
		RestoreResource( "groups", GetRoot() );
		const UserPK rolesAdmin{ GetId(GetUser("createAclRolesAdmin", GetRoot())) };
		const UserPK victim{ GetId(GetUser("createAclVictim", GetRoot())) };
		const PermissionPK rolesAdminPK{ GetId(GetAcl(rolesAdmin, "roles", ERights::Administer, ERights::None)) };
		const PermissionPK grantPK{ GetId(GetAcl(victim, "groups", ERights::All, ERights::None)) };
		auto create = [&]( uint pk ){
			BlockAwait( Server::AclQLAwait{QL::ParseM(Ƒ("createAcl( identity:{{ id:{} }}, role:{{ id:{} }} )", rolesAdmin.Value, pk), {}, Schemas()), rolesAdmin} );
		};

		EXPECT_THROW( create(grantPK.Value), Exception );
		EXPECT_TRUE( SelectAcl(rolesAdmin, "groups").empty() ) << "the victim's grant is the roles admin's too";
		PurgeAcl( victim, grantPK, GetRoot() );
		PurgeAcl( rolesAdmin, rolesAdminPK, GetRoot() );
	}
	//access-review3 #12:  access_ac_upsert_permission looked the existing grant up with `criteria is null` - a column only
	//access_resources has, and one resource_id already pins - so for a criteria-scoped resource the lookup never matched, every
	//createAcl minted a new permission, and the identity's rights became the OR of every grant ever made (User::operator+= ORs
	//allowed and denied), live and after a reload.  Criteria-null resources - everything the UI reaches - were unaffected.
	TEST_F( AclTests, RegrantOnCriteriaResourceUpserts ){
		let root = GetRoot();
		const UserPK system{ UserPK::System }; //grants on a resource root holds no rights over - System early-passes TestAdmin.
		constexpr sv schema{ "access" }, slug{ "aclUpsert" }, criteria{ "nodeId:{ eq: 12 }" }; //in `access` (the resources subscription used to be filtered to it - it takes every schema now); criteria-scoped, so CheckDefaults' criteria:null count is untouched.
		let select = Ƒ( R"(resources( schemaName:"{}", slug:"{}", criteria:"{}" ){{ id }})", schema, slug, criteria );
		auto resources = QL().QuerySync<jarray>( select, {}, root );
		if( resources.empty() ){
			QL().QuerySync<jvalue>( Ƒ(R"(createResource( schemaName:"{}", name:"{}", slug:"{}", criteria:"{}", allowed:255 ))", schema, slug, slug, criteria), {}, system );
			resources = QL().QuerySync<jarray>( select, {}, root );
		}
		ASSERT_EQ( resources.size(), 1u );
		const ResourcePK resourcePK{ GetId(Json::AsObject(resources[0])) };
		const UserPK user{ GetId(GetUser("aclUpsertUser", root)) };
		auto grant = [&]( ERights allowed )->PermissionPK{
			let q = Ƒ( "createAcl( identity:{{ id:{} }}, permissionRight:{{ allowed:{}, denied:0, resource:{{ id:{} }} }} ){{ permissionRight{{id}} }}", user.Value, underlying(allowed), resourcePK.Value );
			return PermissionPK{Json::AsNumber<PermissionPK::Type>( BlockAwait( Server::AclQLAwait{QL::ParseM(q, {}, Schemas()), system} ).as_object(), "permissionRight/id" )};
		};
		auto aclRows = [&]{ return QL().QuerySync<jarray>( Ƒ("acl( identityId:{} ){{ identityId permissionRight{{ id }} }}", user.Value), {}, root ).size(); };

		let first = grant( ERights::Read | ERights::Administer );
		ASSERT_EQ( aclRows(), 1u );
		EXPECT_NO_THROW( Authorizer()->TestAdminResource(resourcePK, user) );
		let second = grant( ERights::Read ); //narrowed by a re-grant - the upsert the proc's name promises.
		EXPECT_EQ( second, first ) << "the same (identity, resource) has to come back as the same permission";
		EXPECT_EQ( aclRows(), 1u ) << "not a second acl row";
		EXPECT_THROW( Authorizer()->TestAdminResource(resourcePK, user), Exception ) << "Administer is gone live, not OR'd in from the first grant";
		let reloaded = BlockAwait<AclLoadAwait, flat_multimap<IdentityPK,PermissionRole>>( AclLoadAwait{QLPtr(), system} );
		EXPECT_EQ( reloaded.count(IdentityPK{user}), 1u ) << "and after a reload"; //the user holds nothing else.
		PurgeAcl( user, first, system );
		Purge( "resource", resourcePK, UserPK{UserPK::System} ); //leave no trace.
	}
	//access-review3 #14's sharper shape:  holding an acl grant or a group membership, purgeUser deleted access_users and then failed
	//on access_identities - an orphan identity row no api could purge, committed on the autocommit dialects.  The users purgeProc
	//takes the children first, so the identity goes cleanly.
	TEST_F( AclTests, PurgeUserWithGrantAndMembership ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const UserPK user{ GetId(GetUser("purgeUserInUse", root)) };
		GetAcl( user, "groups", ERights::All, ERights::None );
		const GroupPK group{ GetId(GetGroup("purgeUserInUseGroup", root)) };
		AddToGroup( group, {user}, root );
		auto countRows = [&]( str table, sv column ){ let& dbTable = *GetTable( table ); return dbTable.Schema->DS()->ScalerSync<uint>( DB::Sql{Ƒ("select count(*) from {} where {}=?", dbTable.SqlName(), column), {DB::Value{user.Value}}} ); };
		ASSERT_EQ( countRows("acl", "identity_id"), 1u );
		ASSERT_EQ( countRows("groups", "member_id"), 1u );

		EXPECT_NO_THROW( PurgeUser(user, root) );
		EXPECT_TRUE( SelectUser("purgeUserInUse", root, nullopt, true).empty() ) << "no orphaned identity row";
		EXPECT_EQ( countRows("acl", "identity_id"), 0u );
		EXPECT_EQ( countRows("groups", "member_id"), 0u );
		EXPECT_EQ( countRows("identities", "identity_id"), 0u );
		PurgeGroup( group, root );
	}
	//The group half of the same shape:  a group holding an acl grant and nested inside a parent group left the identity row
	//behind for the same reason - purgeGroup deleted only access_groups where identity_id=, then failed on access_identities'
	//fk from the acl row and from its own member_id row in the parent.  access_group_purge takes both first.
	TEST_F( AclTests, PurgeGroupWithGrantAndMembership ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const GroupPK group{ GetId(GetGroup("purgeGroupInUse", root)) };
		const GroupPK parent{ GetId(GetGroup("purgeGroupInUseParent", root)) };
		CreateAcl( IdentityPK{group}, ERights::All, ERights::None, "groups", root );
		AddToGroup( parent, {group}, root );
		auto countRows = [&]( str table, sv column ){ let& dbTable = *GetTable( table ); return dbTable.Schema->DS()->ScalerSync<uint>( DB::Sql{Ƒ("select count(*) from {} where {}=?", dbTable.SqlName(), column), {DB::Value{group.Value}}} ); };
		ASSERT_EQ( countRows("acl", "identity_id"), 1u );
		ASSERT_EQ( countRows("groups", "member_id"), 1u );

		EXPECT_NO_THROW( PurgeGroup(group, root) );
		EXPECT_TRUE( SelectGroup("purgeGroupInUse", root, true).empty() ) << "no orphaned identity row";
		EXPECT_EQ( countRows("acl", "identity_id"), 0u );
		EXPECT_EQ( countRows("groups", "member_id"), 0u );
		EXPECT_EQ( countRows("identities", "identity_id"), 0u );
		PurgeGroup( parent, root );
	}
	//userRights( id: ) - IdentityRightsAwait, the Effective rights tab's query.  The walk Authorize::UserRights makes has to say
	//what Rights() enforces, source by source:  a role granted to the grandparent group whose child role holds the grant, and a
	//direct deny on the same resource.
	Ω userRights( UserPK user, UserPK executer )ε->jarray{
		jobject vars{ {"id", user.Value} };
		let q = "userRights( id:$id ){ resource{id} allowed denied effective sources{ permissionId allowed denied path{id type} } }";
		return BlockAwait( Server::IdentityRightsAwait{QL::ParseQuery(q, vars, Schemas()), executer} ).as_array();
	}
	//userRights with no id - the caller's own, as the web's RightsStore asks (#232).
	Ω ownRights( UserPK executer )ε->jarray{
		let q = "userRights{ resource{id} allowed denied effective sources{ permissionId allowed denied path{id type} } }";
		return BlockAwait( Server::IdentityRightsAwait{QL::ParseQuery(q, {}, Schemas()), executer} ).as_array();
	}
	Ω findResourceRights( const jarray& rows, ResourcePK resourcePK )ε->jobject{
		auto p = find_if( rows, [=](const jvalue& row){ return ResourcePK{AsNumber<ResourcePK::Type>(Json::AsObject(row), "resource/id")}==resourcePK; } );
		return p==rows.end() ? jobject{} : p->as_object();
	}
	TEST_F( AclTests, UserRightsProvenance ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const UserPK user{ GetId(GetUser("userRightsUser", root)) };
		let group = GetGroup( "userRightsGroup", root );
		const GroupPK groupPK{ GetId(group) };
		let parent = GetGroup( "userRightsParent", root );
		const GroupPK parentPK{ GetId(parent) };
		auto addMember = [&]( const jobject& g, GroupPK gPK, IdentityPK member ){ //addGroup is not idempotent - TestHierarchy's guard.
			let members = AsArray( g, "groupMembers" );
			if( find_if(members, [=](const jvalue& m){ return GetId(Json::AsObject(m))==member.Underlying(); })==members.end() )
				AddToGroup( gPK, {member}, root );
		};
		addMember( group, groupPK, user );
		addMember( parent, parentPK, groupPK );
		const RolePK parentRolePK{ GetId( Get("role", "userRightsParentRole", root) ) };
		const RolePK childRolePK{ GetId( Get("role", "userRightsChildRole", root) ) };
		const PermissionPK permissionPK{ GetId(AddRolePermission(childRolePK, "groups", ERights::Read|ERights::Update, ERights::None, root)) };
		AddRoleMember( parentRolePK, childRolePK, root );
		CreateAcl( parentPK, parentRolePK, root );
		const PermissionPK denyPK{ GetId(GetAcl(user, "groups", ERights::None, ERights::Update)) };

		auto check = [&]( UserPK executer ){
			let row = findResourceRights( userRights(user, executer), _resourcePK );
			ASSERT_FALSE( row.empty() );
			EXPECT_EQ( AsNumber<uint8>(row, "allowed"), underlying(ERights::Read|ERights::Update) );
			EXPECT_EQ( AsNumber<uint8>(row, "denied"), underlying(ERights::Update) );
			EXPECT_EQ( AsNumber<uint8>(row, "effective"), underlying(ERights::Read) );
			EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read );//the guarantee:  the tab shows what enforcement answers.
			let sources = AsArray( row, "sources" );
			ASSERT_EQ( sources.size(), 2u );
			auto source = [&]( PermissionPK pk )->jobject{
				auto p = find_if( sources, [=](const jvalue& s){ return PermissionPK{AsNumber<PermissionPK::Type>(Json::AsObject(s), "permissionId")}==pk; } );
				return p==sources.end() ? jobject{} : p->as_object();
			};
			let viaRole = source( permissionPK );
			ASSERT_FALSE( viaRole.empty() );
			let path = AsArray( viaRole, "path" );
			ASSERT_EQ( path.size(), 4u ) << "top-down: the granted group, the group holding the user, the assigned role, the role holding the permission";
			const array<std::pair<uint32,string>,4> expected{ {{parentPK.Value, "group"}, {groupPK.Value, "group"}, {parentRolePK.Value, "role"}, {childRolePK.Value, "role"}} };
			for( uint i=0; i<expected.size(); ++i ){
				let step = Json::AsObject( path[i] );
				EXPECT_EQ( GetId(step), expected[i].first ) << i;
				EXPECT_EQ( AsString(step, "type"), expected[i].second ) << i;
			}
			let direct = source( denyPK );
			ASSERT_FALSE( direct.empty() );
			EXPECT_TRUE( AsArray(direct, "path").empty() );
			EXPECT_EQ( AsNumber<uint8>(direct, "denied"), underlying(ERights::Update) );
		};
		check( root );
		check( user );//one's own rights need no grant.

		Delete( "groups", groupPK.Value, root );//a deleted group stops the walk, as it stops enforcement.
		{
			let row = findResourceRights( userRights(user, root), _resourcePK );
			ASSERT_FALSE( row.empty() );
			EXPECT_EQ( AsArray(row, "sources").size(), 1u ) << "only the direct deny";
			EXPECT_EQ( AsNumber<uint8>(row, "effective"), 0u );
			EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::None );
		}
		Restore( "groups", groupPK.Value, root );
		check( root );

		Delete( "users", user.Value, root );//reviews-issue/252-effective-rights-group.md #4:  refused everything, so the tab shows nothing.
		{
			absl::Cleanup restore = [&]{
				try{ Restore( "users", user.Value, root ); }
				catch( const std::exception& e ){ ADD_FAILURE() << e.what(); }
			};
			EXPECT_TRUE( userRights(user, root).empty() );
			EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::None );
		}
		check( root );

		PurgeAcl( user, denyPK, root );
		RemoveRoleMember( parentRolePK, childRolePK, root );
	}
	//The gate is acl( identityId: )'s - Read on the acl resource - except for one's own row.  Enabled for the test only:
	//ReadAuthorization below asserts the row is disabled at its start, so this leaves it as the sync made it.
	TEST_F( AclTests, UserRightsGate ){
		auto resource = SelectResource( "acl", GetRoot(), true );
		ASSERT_FALSE( resource.at("deleted").is_null() ) << "created disabled, like every synced resource";
		let permissionPK = CreateAcl( GetRoot(), ERights::All, ERights::None, "acl", {UserPK::System} );
		RestoreResource( "acl", GetRoot() );
		let intruder = _usersPKs["intruder"];
		let reader = _usersPKs["reader"];
		EXPECT_THROW( userRights(reader, intruder), Exception );
		EXPECT_NO_THROW( userRights(reader, GetRoot()) );
		EXPECT_NO_THROW( userRights(intruder, intruder) );
		EXPECT_NO_THROW( ownRights(intruder) ) << "no id is the caller's own row, so it needs no grant either";
		EXPECT_FALSE( findResourceRights(ownRights(GetRoot()), ResourcePK{GetId(resource)}).empty() );
		EXPECT_EQ( jvalue{ownRights(GetRoot())}, jvalue{userRights(GetRoot(), GetRoot())} );
		let status = []( UserPK executer )->EHttpStatus{ try{ ownRights(executer); } catch( const Exception& e ){ return e.HttpStatus(); } return EHttpStatus::None; };
		EXPECT_EQ( status(UserPK{}), EHttpStatus::Unauthorized ) << "a caller who never signed in has no row to read";
		Delete( "resources", GetId(resource), GetRoot() );
		EXPECT_NO_THROW( userRights(reader, intruder) );//fail-open when disabled, as the acl read is.
		EXPECT_THROW( userRights(reader, UserPK{}), Exception ) << "but not to a caller who never signed in";//reviews-issue/251-resource-page.md #3
		PurgeAcl( GetRoot(), permissionPK, GetRoot() );
	}
	//resourceRights( id: ) - ResourceRightsAwait, the resource page's query:  UserRightsProvenance's grants read from the resource's
	//side.  Every row's path is relative to it, and a user's numbers are what Rights() enforces.
	Ω resourceRights( ResourcePK resourcePK, UserPK executer )ε->jobject{
		jobject vars{ {"id", resourcePK.Value} };
		let q = "resourceRights( id:$id ){ resource{id} roles{ id allowed denied sources{ permissionId allowed denied path{id type} } } groups{ id allowed denied sources{ permissionId allowed denied path{id type} } } users{ id allowed denied effective sources{ permissionId allowed denied path{id type} } } }";
		return BlockAwait( Server::ResourceRightsAwait{QL::ParseQuery(q, vars, Schemas()), executer} ).as_object();
	}
	Ω findHolder( const jobject& rights, sv list, uint32 id )ε->jobject{
		let rows = AsArray( rights, list );
		auto p = find_if( rows, [=](const jvalue& row){ return GetId(Json::AsObject(row))==id; } );
		return p==rows.end() ? jobject{} : p->as_object();
	}
	Ω pathOf( const jobject& source )ε->vector<std::pair<uint32,string>>{
		vector<std::pair<uint32,string>> y;
		for( let& step : AsArray(source, "path") )
			y.emplace_back( GetId(Json::AsObject(step)), AsString(Json::AsObject(step), "type") );
		return y;
	}
	TEST_F( AclTests, ResourceRightsHolders ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const UserPK user{ GetId(GetUser("resourceRightsUser", root)) };
		let goneJson = GetUser( "resourceRightsGone", root, true );
		const UserPK gone{ GetId(goneJson) };
		let group = GetGroup( "resourceRightsGroup", root );
		const GroupPK groupPK{ GetId(group) };
		let parent = GetGroup( "resourceRightsParent", root );
		const GroupPK parentPK{ GetId(parent) };
		auto addMember = [&]( const jobject& g, GroupPK gPK, IdentityPK member ){
			let members = AsArray( g, "groupMembers" );
			if( find_if(members, [=](const jvalue& m){ return GetId(Json::AsObject(m))==member.Underlying(); })==members.end() )
				AddToGroup( gPK, {member}, root );
		};
		addMember( group, groupPK, user );
		addMember( parent, parentPK, groupPK );
		const RolePK parentRolePK{ GetId( Get("role", "resourceRightsParentRole", root) ) };
		const RolePK childRolePK{ GetId( Get("role", "resourceRightsChildRole", root) ) };
		const PermissionPK permissionPK{ GetId(AddRolePermission(childRolePK, "groups", ERights::Read|ERights::Update, ERights::None, root)) };
		AddRoleMember( parentRolePK, childRolePK, root );
		CreateAcl( parentPK, parentRolePK, root );
		const PermissionPK denyPK{ GetId(GetAcl(user, "groups", ERights::None, ERights::Update)) };
		GetAcl( gone, "groups", ERights::All, ERights::None );
		if( !Json::FindTimePoint(goneJson, "deleted") )
			Delete( "users", gone.Value, root );
		using Path = vector<std::pair<uint32,string>>;
		auto onlySource = [&]( const jobject& holder )->jobject{
			let sources = AsArray( holder, "sources" );
			EXPECT_EQ( sources.size(), 1u );
			return sources.empty() ? jobject{} : Json::AsObject( sources[0] );
		};

		let rights = resourceRights( _resourcePK, root );
		EXPECT_EQ( ResourcePK{AsNumber<ResourcePK::Type>(rights, "resource/id")}, _resourcePK );
		let child = findHolder( rights, "roles", childRolePK.Value );
		ASSERT_FALSE( child.empty() );
		EXPECT_EQ( AsNumber<uint8>(child, "allowed"), underlying(ERights::Read|ERights::Update) );
		EXPECT_EQ( pathOf(onlySource(child)), Path{} ) << "held directly";
		let parentRole = findHolder( rights, "roles", parentRolePK.Value );
		ASSERT_FALSE( parentRole.empty() ) << "a role holding the permission through a member role";
		EXPECT_EQ( AsNumber<uint8>(parentRole, "allowed"), underlying(ERights::Read|ERights::Update) );
		EXPECT_EQ( pathOf(onlySource(parentRole)), (Path{{childRolePK.Value, "role"}}) );

		let parentGroup = findHolder( rights, "groups", parentPK.Value );
		ASSERT_FALSE( parentGroup.empty() );
		EXPECT_EQ( pathOf(onlySource(parentGroup)), (Path{{parentRolePK.Value, "role"}, {childRolePK.Value, "role"}}) ) << "granted to the group itself";
		let memberGroup = findHolder( rights, "groups", groupPK.Value );
		ASSERT_FALSE( memberGroup.empty() ) << "a group holding the role through its parent";
		EXPECT_EQ( pathOf(onlySource(memberGroup)), (Path{{parentPK.Value, "group"}, {parentRolePK.Value, "role"}, {childRolePK.Value, "role"}}) );

		let row = findHolder( rights, "users", user.Value );
		ASSERT_FALSE( row.empty() );
		EXPECT_EQ( AsNumber<uint8>(row, "allowed"), underlying(ERights::Read|ERights::Update) );
		EXPECT_EQ( AsNumber<uint8>(row, "denied"), underlying(ERights::Update) );
		EXPECT_EQ( AsNumber<uint8>(row, "effective"), underlying(ERights::Read) );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read );
		let sources = AsArray( row, "sources" );
		ASSERT_EQ( sources.size(), 2u );
		auto viaGroup = find_if( sources, [=](const jvalue& s){ return PermissionPK{AsNumber<PermissionPK::Type>(Json::AsObject(s), "permissionId")}==permissionPK; } );
		ASSERT_NE( viaGroup, sources.end() );
		EXPECT_EQ( pathOf(viaGroup->as_object()), (Path{{parentPK.Value, "group"}, {groupPK.Value, "group"}, {parentRolePK.Value, "role"}, {childRolePK.Value, "role"}}) );
		EXPECT_TRUE( findHolder(rights, "users", gone.Value).empty() ) << "a deleted user is refused everything";
		for( let& user : AsArray(rights, "users") ){
			let& juser = Json::AsObject( user );
			EXPECT_EQ( AsNumber<uint8>(juser, "effective"), underlying(Authorizer()->Rights("access", "groups", UserPK{GetId(juser)})) ) << GetId(juser);
		}

		Delete( "groups", groupPK.Value, root );//a deleted group stops the walk, as it stops enforcement.
		{
			absl::Cleanup restore = [&]{//on the way out of an ASSERT too - the group is looked up by slug next run.  A destructor:  nothing may leave it.
				try{ Restore( "groups", groupPK.Value, root ); }
				catch( const std::exception& e ){ ADD_FAILURE() << e.what(); }
			};
			let rights = resourceRights( _resourcePK, root );
			EXPECT_TRUE( findHolder(rights, "groups", groupPK.Value).empty() );
			EXPECT_FALSE( findHolder(rights, "groups", parentPK.Value).empty() );
			let row = findHolder( rights, "users", user.Value );
			ASSERT_FALSE( row.empty() );
			EXPECT_EQ( pathOf(onlySource(row)), Path{} ) << "only the direct deny";
			EXPECT_EQ( AsNumber<uint8>(row, "effective"), 0u );
		}

		PurgeAcl( user, denyPK, root );
		RemoveRoleMember( parentRolePK, childRolePK, root );
		{
			let rights = resourceRights( _resourcePK, root );
			EXPECT_TRUE( findHolder(rights, "roles", parentRolePK.Value).empty() ) << "no member role holds it any more";
			EXPECT_TRUE( findHolder(rights, "users", user.Value).empty() );
		}
		EXPECT_THROW( resourceRights(ResourcePK{std::numeric_limits<ResourcePK::Type>::max()}, root), Exception );
	}
	//acl( identityId: )'s gate - Read on the acl resource - with no exemption:  a resource has no "own row".
	TEST_F( AclTests, ResourceRightsGate ){
		auto resource = SelectResource( "acl", GetRoot(), true );
		ASSERT_FALSE( resource.at("deleted").is_null() ) << "created disabled, like every synced resource";
		let permissionPK = CreateAcl( GetRoot(), ERights::All, ERights::None, "acl", {UserPK::System} );
		RestoreResource( "acl", GetRoot() );
		let intruder = _usersPKs["intruder"];
		EXPECT_THROW( resourceRights(_resourcePK, intruder), Exception );
		EXPECT_NO_THROW( resourceRights(_resourcePK, GetRoot()) );
		Delete( "resources", GetId(resource), GetRoot() );
		EXPECT_NO_THROW( resourceRights(_resourcePK, intruder) );//fail-open when disabled, as the acl read is.
		EXPECT_THROW( resourceRights(_resourcePK, UserPK{}), Exception ) << "but not to a caller who never signed in";//reviews-issue/251-resource-page.md #3
		PurgeAcl( GetRoot(), permissionPK, GetRoot() );
	}
	//groupRights( id: ) - IdentityRightsAwait too, the group page's Effective rights tab:  UserRightsProvenance's walk ending at a group -
	//its own grants and its parents', none of its members' - each path relative to it, as resourceRights paths the group's row.
	Ω groupRights( GroupPK group, UserPK executer )ε->jarray{
		jobject vars{ {"id", group.Value} };
		let q = "groupRights( id:$id ){ resource{id} allowed denied effective sources{ permissionId allowed denied path{id type} } }";
		return BlockAwait( Server::IdentityRightsAwait{QL::ParseQuery(q, vars, Schemas()), executer} ).as_array();
	}
	TEST_F( AclTests, GroupRightsProvenance ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const UserPK user{ GetId(GetUser("groupRightsUser", root)) };
		let group = GetGroup( "groupRightsGroup", root );
		const GroupPK groupPK{ GetId(group) };
		let parent = GetGroup( "groupRightsParent", root );
		const GroupPK parentPK{ GetId(parent) };
		let child = GetGroup( "groupRightsChild", root );
		const GroupPK childPK{ GetId(child) };
		auto addMember = [&]( const jobject& g, GroupPK gPK, IdentityPK member ){
			let members = AsArray( g, "groupMembers" );
			if( find_if(members, [=](const jvalue& m){ return GetId(Json::AsObject(m))==member.Underlying(); })==members.end() )
				AddToGroup( gPK, {member}, root );
		};
		addMember( group, groupPK, user );
		addMember( group, groupPK, childPK );
		addMember( parent, parentPK, groupPK );
		const RolePK parentRolePK{ GetId( Get("role", "groupRightsParentRole", root) ) };
		const RolePK childRolePK{ GetId( Get("role", "groupRightsChildRole", root) ) };
		const PermissionPK permissionPK{ GetId(AddRolePermission(childRolePK, "groups", ERights::Read|ERights::Update, ERights::None, root)) };
		AddRoleMember( parentRolePK, childRolePK, root );
		CreateAcl( parentPK, parentRolePK, root );
		const PermissionPK denyPK{ GetId(GetAcl(groupPK, "groups", ERights::None, ERights::Update)) };
		const PermissionPK childGrantPK{ GetId(GetAcl(childPK, "groups", ERights::Delete, ERights::None)) };//a member's own grant - not the group's.
		using Path = vector<std::pair<uint32,string>>;
		using Sources = std::multiset<std::pair<PermissionPK::Type,Path>>;
		auto sourcesOf = []( const jobject& row ){
			Sources y;
			for( let& source : AsArray(row, "sources") )
				y.emplace( AsNumber<PermissionPK::Type>(Json::AsObject(source), "permissionId"), pathOf(Json::AsObject(source)) );
			return y;
		};
		const Path viaRole{ {parentRolePK.Value, "role"}, {childRolePK.Value, "role"} };
		auto prepend = []( Path groups, const Path& rest ){ groups.insert( groups.end(), rest.begin(), rest.end() ); return groups; };

		let row = findResourceRights( groupRights(groupPK, root), _resourcePK );
		ASSERT_FALSE( row.empty() );
		EXPECT_EQ( AsNumber<uint8>(row, "allowed"), underlying(ERights::Read|ERights::Update) );
		EXPECT_EQ( AsNumber<uint8>(row, "denied"), underlying(ERights::Update) );
		EXPECT_EQ( AsNumber<uint8>(row, "effective"), underlying(ERights::Read) );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read ) << "what a member holding nothing else gets";
		EXPECT_EQ( sourcesOf(row), (Sources{ {permissionPK.Value, prepend({{parentPK.Value, "group"}}, viaRole)}, {denyPK.Value, Path{}} }) ) << "the parent's role, the group's own deny - not the child's grant";
		{
			let holder = findHolder( resourceRights(_resourcePK, root), "groups", groupPK.Value );
			ASSERT_FALSE( holder.empty() );
			EXPECT_EQ( AsNumber<uint8>(holder, "allowed"), AsNumber<uint8>(row, "allowed") );
			EXPECT_EQ( AsNumber<uint8>(holder, "denied"), AsNumber<uint8>(row, "denied") );
			EXPECT_EQ( sourcesOf(holder), sourcesOf(row) ) << "the resource page's answer for the group";
		}
		{
			let parentRow = findResourceRights( groupRights(parentPK, root), _resourcePK );
			ASSERT_FALSE( parentRow.empty() );
			EXPECT_EQ( sourcesOf(parentRow), (Sources{ {permissionPK.Value, viaRole} }) ) << "granted to the group itself";
		}
		{
			let childRow = findResourceRights( groupRights(childPK, root), _resourcePK );
			ASSERT_FALSE( childRow.empty() );
			EXPECT_EQ( sourcesOf(childRow), (Sources{ {permissionPK.Value, prepend({{parentPK.Value, "group"}, {groupPK.Value, "group"}}, viaRole)}, {denyPK.Value, Path{{groupPK.Value, "group"}}}, {childGrantPK.Value, Path{}} }) );
			EXPECT_EQ( AsNumber<uint8>(childRow, "effective"), underlying(ERights::Read|ERights::Delete) );
			let holder = findHolder( resourceRights(_resourcePK, root), "groups", childPK.Value );
			ASSERT_FALSE( holder.empty() ) << "a memberless group, on the resource page as on its own tab";
			EXPECT_EQ( sourcesOf(holder), sourcesOf(childRow) );
		}

		Delete( "groups", parentPK.Value, root );//a deleted group stops the walk, as it stops enforcement.
		{
			absl::Cleanup restore = [&]{//on the way out of an ASSERT too - the group is looked up by slug next run.
				try{ Restore( "groups", parentPK.Value, root ); }
				catch( const std::exception& e ){ ADD_FAILURE() << e.what(); }
			};
			let row = findResourceRights( groupRights(groupPK, root), _resourcePK );
			ASSERT_FALSE( row.empty() );
			EXPECT_EQ( sourcesOf(row), (Sources{ {denyPK.Value, Path{}} }) ) << "only the direct deny";
			EXPECT_EQ( AsNumber<uint8>(row, "effective"), 0u );
		}
		Delete( "groups", groupPK.Value, root );
		{
			absl::Cleanup restore = [&]{
				try{ Restore( "groups", groupPK.Value, root ); }
				catch( const std::exception& e ){ ADD_FAILURE() << e.what(); }
			};
			EXPECT_TRUE( groupRights(groupPK, root).empty() ) << "a deleted group passes nothing on";
			let childRow = findResourceRights( groupRights(childPK, root), _resourcePK );
			ASSERT_FALSE( childRow.empty() );
			EXPECT_EQ( sourcesOf(childRow), (Sources{ {childGrantPK.Value, Path{}} }) );
		}
		Delete( "groups", childPK.Value, root );
		{
			absl::Cleanup restore = [&]{
				try{ Restore( "groups", childPK.Value, root ); }
				catch( const std::exception& e ){ ADD_FAILURE() << e.what(); }
			};
			EXPECT_TRUE( groupRights(childPK, root).empty() );
		}
		EXPECT_FALSE( findResourceRights(groupRights(childPK, root), _resourcePK).empty() ) << "restored";
		EXPECT_TRUE( groupRights(GroupPK{std::numeric_limits<GroupPK::Type>::max()}, root).empty() );

		PurgeAcl( groupPK, denyPK, root );
		PurgeAcl( childPK, childGrantPK, root );
		RemoveRoleMember( parentRolePK, childRolePK, root );
	}
	//resourceRights' gate - Read on the acl resource - with no exemption:  a group has no "own row".
	TEST_F( AclTests, GroupRightsGate ){
		auto resource = SelectResource( "acl", GetRoot(), true );
		ASSERT_FALSE( resource.at("deleted").is_null() ) << "created disabled, like every synced resource";
		const GroupPK groupPK{ GetId(GetGroup("groupRightsGate", GetRoot())) };//before the gate:  a throw while it is enforced would leave it on for the suite.
		let permissionPK = CreateAcl( GetRoot(), ERights::All, ERights::None, "acl", {UserPK::System} );
		RestoreResource( "acl", GetRoot() );
		let intruder = _usersPKs["intruder"];
		EXPECT_THROW( groupRights(groupPK, intruder), Exception );
		EXPECT_NO_THROW( groupRights(groupPK, GetRoot()) );
		Delete( "resources", GetId(resource), GetRoot() );
		EXPECT_NO_THROW( groupRights(groupPK, intruder) );//fail-open when disabled, as the acl read is.
		EXPECT_THROW( groupRights(groupPK, UserPK{}), Exception ) << "but not to a caller who never signed in";
		PurgeAcl( GetRoot(), permissionPK, GetRoot() );
	}
	//reviews-issue/252-effective-rights-group.md #13:  one await answers both names - CustomQuery routes each to it.
	TEST_F( AclTests, RightsQueriesRoute ){
		let root = GetRoot();
		const GroupPK group{ GetId(GetGroup("rightsQueriesRouteGroup", root)) };
		const UserPK user{ GetId(GetUser("rightsQueriesRouteUser", root)) };
		const PermissionPK groupGrant{ GetId(GetAcl(group, "groups", ERights::Read, ERights::None)) };
		const PermissionPK userGrant{ GetId(GetAcl(user, "groups", ERights::Update, ERights::None)) };
		const string shape{ "{ resource{id} allowed denied effective sources{ permissionId allowed denied path{id type} } }" };
		let viaQL = [&]( sv name, uint32 id ){ return QL().QuerySync<jvalue>( Ƒ("{}( id:{} ){}", name, id, shape), {}, root ); };
		let groupRows = groupRights( group, root ), userRows = userRights( user, root );
		EXPECT_FALSE( findResourceRights(groupRows, _resourcePK).empty() );
		EXPECT_FALSE( findResourceRights(userRows, _resourcePK).empty() );
		EXPECT_EQ( viaQL("groupRights", group.Value), jvalue{groupRows} );
		EXPECT_EQ( viaQL("userRights", user.Value), jvalue{userRows} );
		PurgeAcl( group, groupGrant, root );
		PurgeAcl( user, userGrant, root );
	}
	//#580:  the three rights reads answer the columns asked for, a list's rows and a path's steps too, where each emitted its
	//shape whole.
	TEST_F( AclTests, RightsQueriesAnswerTheSelection ){
		let root = GetRoot();
		const GroupPK group{ GetId(GetGroup("rightsSelectionGroup", root)) };
		const UserPK user{ GetId(GetUser("rightsSelectionUser", root)) };
		const PermissionPK grant{ GetId(GetAcl(group, "groups", ERights::Read, ERights::None)) };
		AddToGroup( group, {user}, root );
		let ask = [&]( string q ){ return QL().QuerySync<jvalue>( move(q), {}, root ); };
		let read = underlying( ERights::Read );

		let userRows = ask( Ƒ("userRights( id:{} ){{ effective resource{{ slug }} sources{{ path{{ id }} }} }}", user.Value) );
		EXPECT_EQ( serialize(userRows), Ƒ(R"([{{"effective":{},"resource":{{"slug":"groups"}},"sources":[{{"path":[{{"id":{}}}]}}]}}])", read, group.Value) );
		let groupRows = ask( Ƒ("groupRights( id:{} ){{ allowed sources{{ permissionId path{{ id }} }} }}", group.Value) );
		EXPECT_EQ( serialize(groupRows), Ƒ(R"([{{"allowed":{},"sources":[{{"permissionId":{},"path":[]}}]}}])", read, grant.Value) ) << "granted to the group itself:  an empty path stays a list";

		let holders = ask( Ƒ("resourceRights( id:{} ){{ resource{{ slug }} groups{{ id sources{{ permissionId }} }} }}", _resourcePK.Value) ).as_object();
		EXPECT_EQ( holders.size(), 2u ) << "no roles or users, which weren't asked for:  " << serialize( holders );
		EXPECT_EQ( serialize(holders.at("resource")), R"({"slug":"groups"})" );
		EXPECT_EQ( serialize(findHolder(holders, "groups", group.Value)), Ƒ(R"({{"id":{},"sources":[{{"permissionId":{}}}]}})", group.Value, grant.Value) );

		RemoveFromGroup( group, {user}, root );
		PurgeAcl( group, grant, root );
	}
	//reviews-issue/252-effective-rights-group.md #11:  a group is cached from its groupCreated, as a user is from its userCreated,
	//not from its first member - so a memberless group's grant is on the resource page as on its own tab, and its purge clears both.
	TEST_F( AclTests, MemberlessGroupRights ){
		let root = GetRoot();
		const string slug{ "memberlessGroup" };
		if( let previous = SelectGroup(slug, root, true); !previous.empty() )
			PurgeGroup( GroupPK{GetId(previous)}, root );
		const GroupPK group{ GetId(GetGroup(slug, root)) };
		const GroupPK parent{ GetId(GetGroup("memberlessGroupParent", root)) };
		CreateAcl( IdentityPK{group}, ERights::Read, ERights::None, "groups", root );
		AddToGroup( parent, {group}, root );
		let row = findResourceRights( groupRights(group, root), _resourcePK );
		ASSERT_FALSE( row.empty() );
		let holder = findHolder( resourceRights(_resourcePK, root), "groups", group.Value );
		ASSERT_FALSE( holder.empty() ) << "the resource page left out a group with no members";
		EXPECT_EQ( AsNumber<uint8>(holder, "allowed"), AsNumber<uint8>(row, "allowed") );

		PurgeGroup( group, root );
		EXPECT_TRUE( groupRights(group, root).empty() ) << "a purged group's grants stayed cached";
		EXPECT_TRUE( findHolder(resourceRights(_resourcePK, root), "groups", group.Value).empty() );
		PurgeGroup( parent, root );
	}
	//access-review3 #21:  acl was ops:["None"], so ResourceSync never created its resource row and the read gate below had nothing
	//to gate with - this test used to hand-create the row, which is exactly what no deployment does.  acl has ops now, so the
	//row is there from the sync, disabled like every other, and an operator enables the gate by restoring it.
	TEST_F( AclTests, ReadAuthorization ){
		auto resource = SelectResource( "acl", GetRoot(), true );
		ASSERT_FALSE( resource.empty() ) << "ResourceSync has to create the acl resource";
		ASSERT_FALSE( resource.at("deleted").is_null() ) << "created disabled, like every synced resource";
		let permissionPK = CreateAcl( GetRoot(), ERights::All, ERights::None, "acl", {UserPK::System} ); //grant root while disabled.
		RestoreResource( "acl", GetRoot() );
		let intruder = _usersPKs["intruder"];
		let q = "acl( identityId:$identityId ){ identityId permissionRight{id} }";
		jobject vars{ {"identityId", intruder.Value} };
		EXPECT_THROW( BlockAwait( Server::AclQLSelectAwait{QL::ParseQuery(q, vars, Schemas()), intruder} ), Exception );
		BlockAwait( Server::AclQLSelectAwait{QL::ParseQuery(q, vars, Schemas()), GetRoot()} );
		Delete( "resources", GetId(resource), GetRoot() );
		BlockAwait( Server::AclQLSelectAwait{QL::ParseQuery(q, vars, Schemas()), intruder} ); //fail-open when disabled.
		PurgeAcl( GetRoot(), permissionPK, GetRoot() );
		//the row stays, disabled, as the sync left it - ResourceTests.CheckDefaults counts it now.
	}
	//remove user from group/role.

	//access-refactor A8:  the json each acl( … ){ <child> } select returns - the shapes access-service.ts and SelectAcl read.  The
	//child table's columns nest under its singular, its pk renamed `id`;  acl's own columns, and the identities join's, go
	//under `identity`.  An identities child is the exception:  rows under `identities`, shaped by the query.
	TEST_F( AclTests, SelectShapes ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		let userJson = GetUser( "aclShapeUser", root );
		const UserPK user{ GetId(userJson) };
		let name = Json::AsString( userJson, "name" );
		const RolePK rolePK{ GetId(Get("role", "aclShapeRole", root)) };
		let grant = CreateAcl( user, ERights::Read, ERights::Update, "groups", root );
		CreateAcl( user, rolePK, root );
		let groupsPK = ResourcePK{AsNumber<ResourcePK::Type>( SelectResource("groups", root, true), "id" )};
		let select = [&]( string ql ){ return BlockAwait( Server::AclQLSelectAwait{QL::ParseQuery(ql, {}, Schemas()), root} ); };
		let expect = [&]( string args, string children, string json ){ EXPECT_EQ( select(Ƒ("acl( {} ){{ {} }}", args, children)), parse(json) ) << children; };
		let byUser = Ƒ( "identityId:{}", user.Value );
		expect( byUser, "identityId permissionRight{ id allowed denied resource{ id slug deleted } }",
			Ƒ(R"([{{"permissionRight":{{"id":{},"allowed":2,"denied":4,"resource":{{"id":{},"slug":"groups","deleted":null}}}},"identity":{{"id":{}}}}}])", grant.Value, groupsPK.Value, user.Value) );
		expect( byUser, "permissionRights{ id resource{ id deleted } }",
			Ƒ(R"([{{"permissionRight":{{"id":{},"resource":{{"id":{},"deleted":null}}}}}}])", grant.Value, groupsPK.Value) );
		expect( byUser, "identityId role{ id slug deleted }",
			Ƒ(R"([{{"role":{{"id":{},"slug":"aclShapeRole","deleted":null}},"identity":{{"id":{}}}}}])", rolePK.Value, user.Value) );
		expect( byUser, "identity{ id } permissionRight{ id }",
			Ƒ(R"([{{"permissionRight":{{"id":{}}},"identity":{{"id":{}}}}}])", grant.Value, user.Value) );
		expect( byUser, "identity{ id } role{ id }",
			Ƒ(R"([{{"role":{{"id":{}}},"identity":{{"id":{}}}}}])", rolePK.Value, user.Value) );
		expect( byUser, "identities{ name } permissionRight{ id }",
			Ƒ(R"([{{"permissionRight":{{"id":{}}},"identity":{{"name":"{}"}}}}])", grant.Value, name) );
		expect( Ƒ("permissionId:{}", grant.Value), "identities{ id isGroup }",
			Ƒ(R"([{{"identities":[{{"id":{},"isGroup":false}}]}}])", user.Value) );
		expect( byUser, "identityId permissions{ id }",
			Ƒ(R"([{{"permissions":{{"id":{}}},"identityId":{}}},{{"permissions":{{"id":{}}},"identityId":{}}}])", std::min<uint>(rolePK.Value, grant.Value), user.Value, std::max<uint>(rolePK.Value, grant.Value), user.Value) );

		PurgeAcl( user, grant, root );
		Purge( "role", rolePK, root );
		PurgeUser( user, root );
	}

	//access-review4 #4:  count(*) is no table's column, and the select read its table's name to place it - a null dereference, from
	//any caller while acl is unenforced.  It goes under the table that asks for it, acl's own with the identity like its columns.
	TEST_F( AclTests, SelectCounts ){
		let root = GetRoot();
		const UserPK user{ GetId(GetUser("aclCountUser", root)) };
		const RolePK rolePK{ GetId(Get("role", "aclCountRole", root)) };
		let groups = CreateAcl( user, ERights::Read, ERights::None, "groups", root );
		let users = CreateAcl( user, ERights::Read, ERights::None, "users", root );
		CreateAcl( user, rolePK, root );
		let expect = [&]( string children, string json ){
			let ql = Ƒ( "acl( identityId:{} ){{ {} }}", user.Value, children );
			EXPECT_EQ( BlockAwait(Server::AclQLSelectAwait{QL::ParseQuery(ql, {}, Schemas()), root}), parse(json) ) << children;
		};
		expect( "permissionRight{ count }", R"([{"permissionRight":{"count":2}}])" );
		expect( "permissionRights{ resource{ count } }", R"([{"permissionRight":{"resource":{"count":2}}}])" );
		expect( "role{ count }", R"([{"role":{"count":1}}])" );
		expect( "count permissionRight{ count }", R"([{"permissionRight":{"count":2},"identity":{"count":2}}])" );
		expect( "identities{ count } role{ count }", R"([{"role":{"count":1},"identity":{"count":1}}])" );
		expect( "permissions{ count }", R"([{"permissions":{"count":3}}])" );//no nesting:  the query's own shape, which counted already.

		PurgeAcl( user, groups, root );
		PurgeAcl( user, users, root );
		Purge( "role", rolePK, root );
		PurgeUser( user, root );
	}

	//access-review4 #5:  the lookup's awaiter read the arguments by a reference to InsertAcl's local, gone once the lookup suspends.
	//sqlite answers inline, so only a server's run (args/mysql, args/sqlServer) read freed memory here.
	TEST_F( AclTests, CreateByAMissingSlugNamesIt ){
		let ql = Ƒ( R"(createAcl( identity:{{ id:{} }}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"noSuchSchema", slug:"noSuchResource" }} }} ))", GetRoot().Value );
		try{
			BlockAwait( Server::AclQLAwait{QL::ParseM(ql, {}, Schemas()), GetRoot()} );
			ADD_FAILURE() << "granted on a resource there is not";
		}
		catch( const Exception& e ){
			EXPECT_STREQ( e.what(), "Resource not found for slug 'noSuchResource' schema 'noSuchSchema'" );
		}
	}
}