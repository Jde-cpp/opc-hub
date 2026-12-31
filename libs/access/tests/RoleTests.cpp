#include <fstream>
#include <absl/cleanup/cleanup.h>
#include "gtest/gtest.h"
#include <jde/access/server/awaits/RoleAwait.h>
#include <jde/access/Authorize.h>
#include <jde/fwk/io/file.h>
#include <jde/db/DBException.h>
#include <jde/db/db.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include "../src/awaits/RoleLoadAwait.h"
#include "globals.h"

#define let const auto
namespace Jde::Access{
	α Tests::GetRolePermission( RolePK rolePK, sv resourceName, UserPK executer )ε->jobject{
		jobject vars{ {"roleId", rolePK.Value}, {"resource", resourceName} };
		let q = "role( id:$roleId ){permissionRight{id allowed denied resource(slug:$resource,criteria:null)} }";
		let role = BlockAwait( Server::RoleAwait{QL::ParseQuery(q, vars, Schemas()), executer} ).as_object(); //{"role":{"member":{"id":1,"allowed":[],"denied":[]}}}
		return Json::FindDefaultObject( role, "permissionRight" );
	}
	α Tests::InsertRolePermission( RolePK rolePK, sv resourceName, ERights allowed, ERights denied, UserPK executer )ε->void{
		jobject vars{ {"roleId", rolePK.Value}, {"allowed", underlying(allowed)}, {"denied", underlying(denied)}, {"resource", resourceName} };
		let q = "addRole( id:$roleId, permissionRight:{allowed:$allowed, denied:$denied, resource:{slug:$resource}} )";
		BlockAwait( Server::RoleMAwait{QL::ParseM(q, vars, Schemas()), executer} );
	}
}
namespace Jde::Access::Tests{
	using namespace Json;
	class RoleTests : public ::testing::Test{
	protected:
		Ω SetUpTestCase()->void;
	};

	α RoleTests::SetUpTestCase()->void{
	}
	α RemoveRolePermission( RolePK rolePK, PermissionPK permissionPK, UserPK userPK )ε->jvalue{
		let remove = Ƒ( "mutation removeRole( id:{}, permissionRight:{{id:{}}} )", rolePK.Value, permissionPK.Value );
		return BlockAwait( Server::RoleMAwait{QL::ParseM(remove, {}, Schemas()), userPK} );
	}
	α RemoveRoleMember( RolePK parentRolePK, RolePK childRolePK, UserPK userPK )ε->jvalue{
		jobject vars{ {"parent", parentRolePK.Value}, {"child", childRolePK.Value} };
		let q = "mutation removeRole( id:$parent, role:{id:$child} )";
		return BlockAwait( Server::RoleMAwait{QL::ParseM(q, vars, Schemas()), userPK} );
	}
	//Tests::GetRolePermission on one schema's resource - a slug like `logs` that several schemas carry.
	α GetRolePermission( RolePK rolePK, sv schemaName, sv resourceName, UserPK executer )ε->jobject{
		jobject vars{ {"roleId", rolePK.Value}, {"schema", schemaName}, {"resource", resourceName} };
		let q = "role( id:$roleId ){permissionRight{id allowed denied resource(schemaName:$schema,slug:$resource,criteria:null)} }";
		let role = BlockAwait( Server::RoleAwait{QL::ParseQuery(q, vars, Schemas()), executer} ).as_object();
		return Json::FindDefaultObject( role, "permissionRight" );
	}
	α GetRoleChild( RolePK parentRolePK, RolePK childRolePK, UserPK userPK )ε->jobject{
		jobject vars = { {"parent", parentRolePK.Value}, {"child",childRolePK.Value} };
		let q = "role( id:$parent ){role(id:$child){id slug deleted} }";
		auto y = BlockAwait( Server::RoleAwait{QL::ParseQuery(q, vars, Schemas()), userPK} );
		return y.is_object() ? Json::FindDefaultObject( y.get_object(), "role" ) : jobject{};
	}

	α AddRolePermission( RolePK rolePK, sv resourceName, ERights allowed, ERights denied, UserPK userPK )ε->jobject{
		auto permission = GetRolePermission( rolePK, resourceName, userPK );
		if( !permission.empty() ){
			let existingAllowed = ToRights( Json::AsArray(permission, "allowed") );
			let existingDenied = ToRights( Json::AsArray(permission, "denied") );
			if( allowed!=existingAllowed || denied!=existingDenied ){
				let update = Ƒ( "mutation updatePermissionRight( id:{}, allowed:{}, denied:{} )", GetId(permission), underlying(allowed), underlying(denied) );
				QL().QuerySync<jvalue>( update, {}, userPK );
				permission = GetRolePermission( rolePK, resourceName, userPK );
			}
		}
		else{
			InsertRolePermission( rolePK, resourceName, allowed, denied, userPK );
			permission = GetRolePermission( rolePK, resourceName, userPK );
		}
		return permission;
	}
	α InsertRoleMember( RolePK parentRolePK, RolePK childRolePK, UserPK userPK )ε->jvalue{ //the bare mutation - AddRoleMember's pre-read trips the roles read gate before the mutation's own gate is reached.
		jobject vars{ {"parent", parentRolePK.Value}, {"child", childRolePK.Value} };
		let q = "mutation addRole( id:$parent, role:{id:$child} )";
		return BlockAwait( Server::RoleMAwait{QL::ParseM(q, vars, Schemas()), userPK} );
	}
	α AddRoleMember( RolePK parentRolePK, RolePK childRolePK, UserPK userPK )ε->jobject{
		auto y = GetRoleChild( parentRolePK, childRolePK, userPK );
		if( y.empty() ){
			InsertRoleMember( parentRolePK, childRolePK, userPK );
			y = GetRoleChild( parentRolePK, childRolePK, userPK );
		}
		return y;
	}

	TEST_F( RoleTests, Crud ){
		let pk = TestCrud( "role", "roleTest", GetRoot() );
		TestPurge( "role", pk, GetRoot() );
	}

	Ω getRole( str slug, UserPK executer )ε->jobject{ return Get("role", slug, executer); }
	//The seed's add (LocalQL::Upsert), which alone makes a resource nothing has declared yet.
	Ω seedAdd( str q, UserPK executer )ε->jobject{
		auto m = QL::ParseM( q, {}, Schemas() );
		m.AddIfMissing = true;
		return BlockAwait( Server::RoleMAwait{m, executer} ).as_object();
	}

	//A role the query filters out (deleted:null) that still holds a matched permission was seeded from the permission rows and
	//returned as a bare {id, permissionRight} - no name, and the node Access tab's sort on it threw.
	TEST_F( RoleTests, FilteredOutRoleWithAPermissionIsNotReturned ){
		//includeDeleted:  a run that threw before the purge below left the role deleted, and getRole's create then tripped roles.slug
		const RolePK rolePK{ GetId( Get("role", "roleFilteredTest", GetRoot(), {}, true) ) };
		AddRolePermission( rolePK, "users", ERights::Read, ERights::None, GetRoot() );
		const RolePK livePK{ GetId(getRole("roleFilteredLive", GetRoot())) };
		AddRolePermission( livePK, "users", ERights::Read, ERights::None, GetRoot() );
		QL().QuerySync<jvalue>( Ƒ("mutation deleteRole( id:{} )", rolePK.Value), {}, GetRoot() );
		let q = "roles( deleted:null ){ id name permissionRight{ id resource(slug:\"users\", criteria:null){ id } } }";
		let roles = BlockAwait( Server::RoleAwait{QL::ParseQuery(q, {}, Schemas()), GetRoot()} ).as_array();
		EXPECT_FALSE( roles.empty() );
		for( let& role : roles ){
			EXPECT_NE( GetId(role.as_object()), rolePK.Value ) << serialize( role );
			EXPECT_TRUE( role.as_object().contains("name") ) << serialize( role );
		}
		Purge( "role", rolePK, GetRoot() );//its permission with it
		Purge( "role", livePK, GetRoot() );
	}

	//reviews-issue/317-deleted-rows.md #5:  a singular permissionRight was looked for under "permissionsRight", so every role got a
	//bogus empty `permissionsRight` and one with no matching grant never got `permissionRight` at all.
	TEST_F( RoleTests, SingularPermissionKey ){
		const RolePK granted{ GetId( getRole("rolePermissionKeyGranted", GetRoot()) ) };
		const RolePK bare{ GetId( getRole("rolePermissionKeyBare", GetRoot()) ) };
		let permission = AddRolePermission( granted, "users", ERights::Read, ERights::None, GetRoot() );
		let q = Ƒ( "roles( id:[{},{}] ){{ id permissionRight{{ id resource(slug:\"users\", criteria:null){{ id }} }} }}", granted.Value, bare.Value );
		let roles = BlockAwait( Server::RoleAwait{QL::ParseQuery(q, {}, Schemas()), GetRoot()} ).as_array();
		ASSERT_EQ( roles.size(), 2 ) << serialize( roles );
		for( let& role : roles ){
			let& o = role.as_object();
			EXPECT_FALSE( o.contains("permissionsRight") ) << serialize( role );
			ASSERT_TRUE( o.contains("permissionRight") ) << serialize( role );
			if( GetId(o)==granted.Value )
				EXPECT_EQ( GetId(Json::AsObject(o, "permissionRight")), GetId(permission) ) << serialize( role );
			else
				EXPECT_TRUE( Json::AsObject(o, "permissionRight").empty() ) << serialize( role );
		}
		RemoveRolePermission( granted, PermissionPK{GetId(permission)}, GetRoot() );
	}

	//reviews-issue/317-deleted-rows.md #6:  the plural result was rebuilt from a map keyed by pk, so orderBy came back as pk order.
	TEST_F( RoleTests, KeepsOrderBy ){
		vector<RolePK::Type> pks;
		for( let slug : {"roleOrderA", "roleOrderB", "roleOrderC"} )
			pks.push_back( GetId(getRole(slug, GetRoot())) );
		let q = Ƒ( R"(roles( id:[{},{},{}], orderBy:[{{slug:"desc"}}] ){{ id slug permissionRights{{ id }} }})", pks[0], pks[1], pks[2] );
		vector<string> slugs;
		for( let& role : BlockAwait(Server::RoleAwait{QL::ParseQuery(q, {}, Schemas()), GetRoot()}).as_array() )
			slugs.push_back( string{Json::AsString(role.as_object(), "slug")} );
		EXPECT_EQ( slugs, (vector<string>{"roleOrderC", "roleOrderB", "roleOrderA"}) );
	}

	//reviews-issue/317-deleted-rows.md #8:  the child statements took only the role's key, so a filter past it (deleted:null) fetched
	//every role's children.  They take the query's whole filter now - the slug key included, which had its own join.
	TEST_F( RoleTests, ChildrenOfTheRolesAsked ){
		let root = GetRoot();
		const RolePK parent{ GetId( Get("role", "roleChildrenParent", root, {}, true) ) };
		const RolePK child{ GetId( getRole("roleChildrenChild", root) ) };
		let permission = AddRolePermission( parent, "users", ERights::Read, ERights::None, root );
		AddRoleMember( parent, child, root );
		let query = [&]( sv args )->jvalue{
			let q = Ƒ( R"(role( slug:"roleChildrenParent"{} ){{ id permissionRight{{ id resource(slug:"users", criteria:null){{ id }} }} roles{{ id }} }})", args );
			return BlockAwait( Server::RoleAwait{QL::ParseQuery(q, {}, Schemas()), root} );
		};
		let found = query( "" ).as_object();
		EXPECT_EQ( GetId(Json::AsObject(found, "permissionRight")), GetId(permission) ) << serialize( found );
		let roles = Json::AsArray( found, "roles" );
		ASSERT_EQ( roles.size(), 1 ) << serialize( found );
		EXPECT_EQ( GetId(roles[0].as_object()), child.Value );

		Delete( "roles", parent.Value, root );
		let filtered = query( ", deleted:null" );
		EXPECT_TRUE( filtered.is_null() || filtered.as_object().empty() ) << serialize( filtered );
		EXPECT_EQ( Json::AsArray(query(R"(, deleted:{"ne":null})").as_object(), "roles").size(), 1 );

		Purge( "role", parent, root );
		Purge( "role", child, root );
	}

	TEST_F( RoleTests, AddRemove ){
		const RolePK rolePK{ GetId( getRole("rolePermissionsTest", GetRoot()) ) };
		auto initial = AddRolePermission( rolePK, "users", ERights::All, ERights::None, GetRoot() );
		ASSERT_EQ( ToRights( Json::AsArray(initial, "allowed") ), ERights::All );
		ASSERT_EQ( ToRights( Json::AsArray(initial, "denied") ), ERights::None );

		RemoveRolePermission( rolePK, PermissionPK{GetId(initial)}, GetRoot() );
		auto roleMember = GetRolePermission( rolePK, "users", GetRoot() );
		ASSERT_TRUE( roleMember.empty() );

		AddRolePermission( rolePK, "users", ERights::Read, ERights::Update, GetRoot() );//purge with permissions.
		Purge( "role", rolePK, GetRoot() );
	}

	TEST_F( RoleTests, Recursion ){
		const RolePK aRole{ GetId(getRole("roleRecursionA", GetRoot())) };
		const RolePK bRole{ GetId(getRole("roleRecursionB", GetRoot())) };
		AddRoleMember( aRole, bRole, GetRoot() );
		const RolePK cRole{ GetId(getRole("roleRecursionC", GetRoot())) };
		AddRoleMember( bRole, cRole, GetRoot() );

		const RolePK dRole{ GetId(getRole("roleRecursionD", GetRoot())) };
		EXPECT_THROW( AddRoleMember( dRole, dRole, GetRoot() ), Exception );
		AddRoleMember( cRole, dRole, GetRoot() );
		EXPECT_THROW( AddRoleMember( dRole, aRole, GetRoot() ), Exception );
		//TODO test implement deleted roles.
	}

	TEST_F( RoleTests, RemoveChild ){
		const RolePK parent{ GetId(getRole("roleRemoveChildParent", GetRoot())) };
		const RolePK child{ GetId(getRole("roleRemoveChildChild", GetRoot())) };
		ASSERT_FALSE( AddRoleMember(parent, child, GetRoot()).empty() );
		RemoveRoleMember( parent, child, GetRoot() );
		ASSERT_TRUE( GetRoleChild(parent, child, GetRoot()).empty() );//the membership is gone...
		ASSERT_FALSE( getRole("roleRemoveChildChild", GetRoot()).empty() );//...but the child role itself survives.
		Purge( "role", parent, GetRoot() );
		Purge( "role", child, GetRoot() );
	}
	//access-refactor A5:  add and remove share one member path, slug lookup included - the seed adds by slug, nothing removed by one.
	TEST_F( RoleTests, RemoveChildBySlug ){
		let root = GetRoot();
		const RolePK parent{ GetId(getRole("roleRemoveSlugParent", root)) };
		const RolePK child{ GetId(getRole("roleRemoveSlugChild", root)) };
		auto mutate = [&]( sv op ){ BlockAwait( Server::RoleMAwait{QL::ParseM(Ƒ(R"(mutation {}Role( slug:"roleRemoveSlugParent", role:{{ slug:"roleRemoveSlugChild" }} ))", op), {}, Schemas()), root} ); };
		mutate( "add" );
		ASSERT_FALSE( GetRoleChild(parent, child, root).empty() );
		ASSERT_TRUE( Authorizer()->IsRoleMember(parent, child) );
		mutate( "remove" );
		EXPECT_TRUE( GetRoleChild(parent, child, root).empty() );
		EXPECT_FALSE( Authorizer()->IsRoleMember(parent, child) ) << "the published mutation did not carry the resolved ids";
		Purge( "role", parent, root );
		Purge( "role", child, root );
	}

	//access-review3 #2: access_role_remove's deletes were keyed on the permission alone, and both ids come from the client -
	//a (role, permission) pair that doesn't match destroyed another role's rights row, or a direct acl grant's.  The proc
	//now refuses a permission the role doesn't own.  Under ctest (sqlite) the old proc was already masked by the
	//native-proc transaction's rollback on the trailing fk failure; mysql/sqlServer autocommit each statement.
	TEST_F( RoleTests, RemoveScopedToRole ){
		const RolePK aRole{ GetId(getRole("roleRemoveScopeA", GetRoot())) };
		const RolePK bRole{ GetId(getRole("roleRemoveScopeB", GetRoot())) };
		AddRolePermission( aRole, "users", ERights::Read, ERights::None, GetRoot() );
		let bPermission = AddRolePermission( bRole, "users", ERights::Read, ERights::Update, GetRoot() );
		EXPECT_THROW( RemoveRolePermission(aRole, PermissionPK{GetId(bPermission)}, GetRoot()), Exception );//B's permission through A.
		let bAfter = GetRolePermission( bRole, "users", GetRoot() );
		ASSERT_FALSE( bAfter.empty() );
		EXPECT_EQ( GetId(bAfter), GetId(bPermission) );
		EXPECT_EQ( ToRights(Json::AsArray(bAfter, "allowed")), ERights::Read );
		EXPECT_EQ( ToRights(Json::AsArray(bAfter, "denied")), ERights::Update );

		const UserPK victim{ GetId(GetUser("roleRemoveScopeVictim", GetRoot())) };
		let aclPermissionPK = CreateAcl( victim, ERights::Read, ERights::None, "users", GetRoot() );//a direct grant, in no role at all.
		EXPECT_THROW( RemoveRolePermission(aRole, aclPermissionPK, GetRoot()), Exception );
		EXPECT_EQ( GetId(SelectAcl(victim, "users")), aclPermissionPK.Value );
		PurgeAcl( victim, aclPermissionPK, GetRoot() );
		Purge( "role", aRole, GetRoot() );
		Purge( "role", bRole, GetRoot() );
	}

	//The row held 0 for rights sent by name, where the cache read them.
	TEST_F( RoleTests, AGrantTakesRightsByName ){
		const RolePK role{ GetId(getRole("roleRightsByName", GetRoot())) };
		QL().QuerySync<jvalue>( Ƒ(R"(mutation addRole( id:{}, permissionRight:{{ allowed:["Read","Update"], denied:"Purge", resource:{{ schemaName:"access", slug:"groups" }} }} ))", role.Value), {}, GetRoot() );
		let permission = GetRolePermission( role, "groups", GetRoot() );
		ASSERT_FALSE( permission.empty() );
		EXPECT_EQ( ToRights(Json::AsArray(permission, "allowed")), ERights::Read|ERights::Update );
		EXPECT_EQ( ToRights(Json::AsArray(permission, "denied")), ERights::Purge );
		Purge( "role", role, GetRoot() );
	}

	//access-review3 #7:  Add()/Remove() are noexcept (Suspend is) and asserted the arg's shape with Json::AsObject, so a non-object
	//`role`/`permissionRight` from a client threw across the boundary into std::terminate - the whole AppServer, for one mutation.
	//Refused with an exception now.
	TEST_F( RoleTests, MalformedArgsAreRefusedNotFatal ){
		auto mutate = []( sv ql ){ return BlockAwait( Server::RoleMAwait{QL::ParseM(string{ql}, {}, Schemas()), GetRoot()} ); };
		EXPECT_THROW( mutate("mutation addRole( id:1, role:1 )"), Exception );
		EXPECT_THROW( mutate("mutation addRole( id:1, role:null )"), Exception );
		EXPECT_THROW( mutate("mutation addRole( id:1, permissionRight:5 )"), Exception );
		EXPECT_THROW( mutate("mutation removeRole( id:1, role:\"x\" )"), Exception );
		EXPECT_THROW( mutate("mutation removeRole( id:1, permissionRight:5 )"), Exception );
		EXPECT_THROW( mutate("mutation addRole( id:1, role:{} )"), Exception ); //neither 'id' nor 'slug' in the member.
		EXPECT_THROW( mutate("mutation removeRole( id:1, role:{} )"), Exception );
		EXPECT_THROW( mutate("mutation addRole( id:1 )"), Exception ); //neither key - the refusal that was already there.
	}

	//access-review3 #13:  access_role_purge never cleared the acl rows granting the role, nor the role's own membership in a parent,
	//so its final delete of the role's access_permissions row failed on their fk - a Conflict under sqlite's rollback, a role left
	//half-destroyed on the autocommit dialects.  Neither shape was covered:  the other purges here are of roles never granted.
	TEST_F( RoleTests, PurgeAssignedRole ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const RolePK rolePK{ GetId(getRole("rolePurgeAssigned", root)) };
		AddRolePermission( rolePK, "groups", ERights::Read, ERights::None, root );
		const UserPK user{ GetId(GetUser("rolePurgeAssignedUser", root)) };
		CreateAcl( user, rolePK, root );
		ASSERT_FALSE( SelectAcl(user, rolePK).empty() );
		ASSERT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read );
		let grants = [&]{ return DS().ScalerSync<uint>( {Ƒ("select count(*) from {} where identity_id=?", GetTable("acl")->SqlName()), {DB::Value{user.Value}}} ); };//an acl query joins the role, so finds none once it is gone.
		ASSERT_EQ( grants(), 1u );

		EXPECT_NO_THROW( Purge("role", rolePK, root) ); //used to throw on the acl fk.
		EXPECT_TRUE( QL().QuerySync<jarray>(R"(roles( slug:"rolePurgeAssigned" ){ id })", {}, root).empty() );
		EXPECT_EQ( grants(), 0u ) << "the grant went with the role";
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::None ); //and the cache dropped it.
	}
	//access-review4 #11:  a role no grant has named isn't cached, so its delete was passed over and its first grant cached it live.
	TEST_F( RoleTests, ARoleDeletedBeforeItsFirstGrantGivesNothing ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const RolePK rolePK{ GetId(getRole("roleDeletedUnseen", root)) };
		const UserPK user{ GetId(GetUser("roleDeletedUnseenUser", root)) };
		CreateAcl( user, rolePK, root );
		Delete( "roles", rolePK, root );
		AddRolePermission( rolePK, "groups", ERights::Read, ERights::None, root );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::None ) << "the role is deleted";
		Restore( "roles", rolePK, root );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read );

		Purge( "role", rolePK, root );
		PurgeUser( user, root );
	}
	TEST_F( RoleTests, PurgeNestedChildRole ){
		let root = GetRoot();
		const RolePK parent{ GetId(getRole("rolePurgeNestedParent", root)) };
		const RolePK child{ GetId(getRole("rolePurgeNestedChild", root)) };
		ASSERT_FALSE( AddRoleMember(parent, child, root).empty() );

		EXPECT_NO_THROW( Purge("role", child, root) ); //used to throw on the parent's membership fk.
		EXPECT_TRUE( GetRoleChild(parent, child, root).empty() ) << "no membership row left pointing at a permission that is no longer a role";
		EXPECT_FALSE( QL().QuerySync<jarray>(R"(roles( slug:"rolePurgeNestedParent" ){ id })", {}, root).empty() ) << "the parent survives";
		Purge( "role", parent, root );
	}
	//access-review4 #9:  a direct grant and a role share one pk space, and purgeRole and a role's members took either.  The proc
	//deleted the grant, which the cache - it holds no role of that pk - went on enforcing.
	TEST_F( RoleTests, PurgeRoleLeavesADirectGrant ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const UserPK user{ GetId(GetUser("rolePurgeGrantUser", root)) };
		let grant = CreateAcl( user, ERights::Read, ERights::None, "groups", root );
		EXPECT_NO_THROW( Purge("role", RolePK{grant.Value}, root) );//no role of that pk, so nothing goes.
		EXPECT_FALSE( SelectAcl(user, "groups").empty() ) << "purgeRole took a user's direct grant";
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read );
		PurgeAcl( user, grant, root );
	}
	TEST_F( RoleTests, OnlyARoleIsAMember ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const RolePK parent{ GetId(getRole("roleOnlyRolesParent", root)) };
		const RolePK child{ GetId(getRole("roleOnlyRolesChild", root)) };
		const RolePK sibling{ GetId(getRole("roleOnlyRolesSibling", root)) };
		const UserPK user{ GetId(GetUser("roleOnlyRolesUser", root)) };
		let grant = CreateAcl( user, ERights::All, ERights::None, "groups", root );
		let mutate = [&]( sv op, string ids ){ BlockAwait( Server::RoleMAwait{QL::ParseM(Ƒ("mutation {}Role( id:{}, role:{{ id:{} }} )", op, parent.Value, ids), {}, Schemas()), root} ); };

		EXPECT_THROW( mutate("add", std::to_string(grant.Value)), Exception );
		EXPECT_THROW( mutate("add", Ƒ("[{},{}]", child.Value, grant.Value)), Exception );
		EXPECT_TRUE( GetRolePermission(parent, "groups", root).empty() ) << "the user's grant is the role's too";
		EXPECT_TRUE( GetRoleChild(parent, child, root).empty() ) << "refused, so none of the list is added";
		EXPECT_NO_THROW( mutate("add", Ƒ("[{},{}]", child.Value, sibling.Value)) );
		EXPECT_FALSE( GetRoleChild(parent, child, root).empty() );
		EXPECT_FALSE( GetRoleChild(parent, sibling, root).empty() );
		EXPECT_NO_THROW( mutate("remove", Ƒ("[{0},{0}]", sibling.Value)) ) << "sent twice, one role";
		EXPECT_TRUE( GetRoleChild(parent, sibling, root).empty() );

		let own = GetId( AddRolePermission(parent, "groups", ERights::Read, ERights::None, root) );
		EXPECT_THROW( mutate("remove", std::to_string(own)), Exception );
		EXPECT_FALSE( GetRolePermission(parent, "groups", root).empty() ) << "the role's own permission went, past its resource's admin";

		PurgeAcl( user, grant, root );
		Purge( "role", parent, root );
		Purge( "role", child, root );
		Purge( "role", sibling, root );
	}
	//access-review4 E:  the parent's pk is typed by its row as a member's is.  A grant's, or no row's, reached access_role_add, which made a
	//permission and its rights before the membership failed on its key, and no transaction undid them.
	TEST_F( RoleTests, OnlyARoleHasMembers ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const RolePK child{ GetId(getRole("roleOnlyRolesHoldChild", root)) };
		const UserPK user{ GetId(GetUser("roleOnlyRolesHoldUser", root)) };
		let grant = CreateAcl( user, ERights::Read, ERights::None, "groups", root );
		let permissions = [&]{ return DS().ScalerSync<uint>( {Ƒ("select count(*) from {}", GetTable("permissions")->SqlName())} ); };
		let before = permissions();
		for( let parent : {(uint)grant.Value, (uint)4'000'000'000} ){
			for( let& ql : {
				Ƒ("mutation addRole( id:{}, permissionRight:{{ allowed:255, denied:0, resource:{{slug:\"groups\"}} }} )", parent),
				Ƒ("mutation addRole( id:{}, role:{{ id:{} }} )", parent, child.Value),
				Ƒ("mutation removeRole( id:{}, role:{{ id:{} }} )", parent, child.Value)} ){
				try{
					BlockAwait( Server::RoleMAwait{QL::ParseM(ql, {}, Schemas()), root} );
					ADD_FAILURE() << "accepted:  " << ql;
				}
				catch( const Exception& e ){
					EXPECT_EQ( e.HttpStatus(), EHttpStatus::NotFound ) << ql << " - " << e.what();
				}
			}
		}
		EXPECT_EQ( permissions(), before ) << "a refused grant left its permission behind";
		PurgeAcl( user, grant, root );
		Purge( "role", child, root );
	}
	//access_role_remove takes either pk, so a role's named as a permission would leave its parent past the Administer of `roles` that asks.
	TEST_F( RoleTests, ARoleIsNotRemovedAsAPermission ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		RestoreResource( "roles", root );
		const RolePK parent{ GetId(getRole("roleAsPermissionParent", root)) };
		const UserPK groupsAdmin{ GetId(GetUser("roleAsPermissionAdmin", root)) };
		let admin = CreateAcl( groupsAdmin, ERights::Administer, ERights::None, "groups", root );
		const RolePK child{ GetId(getRole("roleAsPermissionChild", root)) };
		ASSERT_FALSE( AddRoleMember(parent, child, root).empty() );
		try{
			RemoveRolePermission( parent, PermissionPK{child.Value}, groupsAdmin );
			ADD_FAILURE() << "a role was removed as a permission";
		}
		catch( const Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::NotFound ) << e.what();
		}
		EXPECT_FALSE( GetRoleChild(parent, child, root).empty() ) << "a groups admin took a role out of another";
		PurgeAcl( groupsAdmin, admin, root );
		Purge( "role", parent, root );
		Purge( "role", child, root );
	}
	//access-review4 #8:  a mutation naming both wrote its `role`, on Administer of `roles` alone, and published the client's
	//arguments, of which the caches read `permissionRight` - a grant, or its removal, that no row and no admin check backed.
	TEST_F( RoleTests, AMemberAndAPermissionAreNotOneMutation ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const RolePK parent{ GetId(getRole("roleBothParent", root)) };
		const RolePK child{ GetId(getRole("roleBothChild", root)) };
		const UserPK user{ GetId(GetUser("roleBothUser", root)) };
		CreateAcl( user, parent, root );
		ASSERT_FALSE( AddRoleMember(parent, child, root).empty() );
		let resourcePK = GetId( SelectResource("groups", root) );
		let refused = [&]( sv op, string rights ){
			try{
				BlockAwait( Server::RoleMAwait{QL::ParseM(Ƒ("mutation {}Role( id:{}, role:{{ id:{} }}, permissionRight:{{ {} }} )", op, parent.Value, child.Value, rights), {}, Schemas()), root} );
				ADD_FAILURE() << op << " took both";
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << e.what();
			}
		};

		refused( "add", Ƒ("id:999999, allowed:255, denied:0, resource:{{ id:{} }}", resourcePK) );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::None ) << "the cache holds a grant the database does not";
		let own = GetId( AddRolePermission(parent, "groups", ERights::Read, ERights::None, root) );
		refused( "remove", Ƒ("id:{}", own) );
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read ) << "the cache dropped a grant the database keeps";
		EXPECT_FALSE( GetRoleChild(parent, child, root).empty() );

		Purge( "role", parent, root );
		Purge( "role", child, root );
	}
	//Purging a role stripped every direct grant of its child roles:  access_role_purge deleted the acl rows of every member of the
	//role, and a member that is itself a role is shared - its grants are its own, not the parent's.  The cache never dropped them
	//(Authorize::PurgeRole sweeps the references to the purged role only), so the loss surfaced at the next restart.  The
	//parent's own permission rows still go with it - a purge leaves no orphans behind.
	TEST_F( RoleTests, PurgeParentKeepsChildGrants ){
		let root = GetRoot();
		RestoreResource( "groups", root );
		const RolePK parent{ GetId(getRole("rolePurgeParentGrants", root)) };
		const RolePK child{ GetId(getRole("rolePurgeChildGrants", root)) };
		ASSERT_FALSE( AddRoleMember(parent, child, root).empty() );
		let parentPermission = GetId( AddRolePermission(parent, "groups", ERights::Update, ERights::None, root) );
		let childPermission = GetId( AddRolePermission(child, "groups", ERights::Read, ERights::None, root) );
		const UserPK user{ GetId(GetUser("rolePurgeChildGrantsUser", root)) };
		CreateAcl( user, parent, root );
		CreateAcl( user, child, root ); //the child is granted directly as well as through its parent.
		ASSERT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read|ERights::Update );
		let permissionRow = [&]( uint id ){ return QL().QuerySync<jarray>( Ƒ("permissionRights( id:{} ){{ id }}", id), {}, root ); };
		ASSERT_EQ( permissionRow(parentPermission).size(), 1u );

		EXPECT_NO_THROW( Purge("role", parent, root) );
		EXPECT_TRUE( SelectAcl(user, parent).empty() ) << "the parent's own grant went with it";
		EXPECT_FALSE( SelectAcl(user, child).empty() ) << "the child's direct grant survives its parent";
		EXPECT_FALSE( GetRolePermission(child, "groups", root).empty() ) << "and so do the child's rights";
		EXPECT_EQ( permissionRow(childPermission).size(), 1u );
		EXPECT_TRUE( permissionRow(parentPermission).empty() ) << "the parent's own permission row is gone - no orphan";
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read ) << "the cache agrees with the db";

		Purge( "role", child, root );
		EXPECT_TRUE( SelectAcl(user, child).empty() );
		EXPECT_TRUE( permissionRow(childPermission).empty() );
	}

	//The seed's spelling - libs/access/config/release.roles, applied by DB::SyncData(".roles") through LocalQL::Upsert once the
	//access server is up:  createRole by slug, addRole naming the role and its member roles by slug (a file cannot know the
	//pks it just created), permissions by schema+slug.  Upsert skips a createRole whose slug exists, and an addRole whose role
	//already holds that member or a permission on that resource - so a second pass adds only what is missing, and an admin's
	//edit to a seeded grant survives it.  It used to rewrite the grant with the seed's numbers:  a hardened Engineer got Delete
	//back, a deny on Viewer was cleared, at every -sync start (reviews/m3-closing.md #12, ruled 09-21:  the admin's edits win).
	TEST_F( RoleTests, SeedBySlug ){
		let root = GetRoot();
		for( let slug : {"seedAdmin", "seedViewer"} ){//a previous run's rows would make the first pass a rerun.
			for( let& v : QL().QuerySync<jarray>(Ƒ(R"(roles( slug:"{}" ){{ id }})", slug), {}, root) )
				Purge( "role", GetId(Json::AsObject(v)), root );
		}
		constexpr sv seed = R"(mutation{
			createRole( slug:"seedViewer", name:"Seed Viewer", description:"seed" )
			addRole( slug:"seedViewer", permissionRight:{ allowed:2, denied:0, resource:{ schemaName:"access", slug:"groups" } } )
			createRole( slug:"seedAdmin", name:"Seed Admin", description:"seed" )
			addRole( slug:"seedAdmin", role:{ slug:"seedViewer" } )
			addRole( slug:"seedAdmin", permissionRight:{ allowed:32, denied:0, resource:{ schemaName:"access", slug:"groups" } } )
		})";
		const UserPK system{ UserPK::System };
		for( uint pass=0; pass<2; ++pass ){
			ASSERT_NO_THROW( QL().Upsert(string{seed}, {}, system) ) << "pass " << pass;
			const RolePK viewer{ GetId(getRole("seedViewer", root)) }, admin{ RolePK{GetId(getRole("seedAdmin", root))} };
			EXPECT_EQ( ToRights(Json::AsArray(GetRolePermission(viewer, "groups", root), "allowed")), ERights::Read ) << "pass " << pass;
			let adminGroups = GetRolePermission( admin, "groups", root );
			EXPECT_EQ( ToRights(Json::AsArray(adminGroups, "allowed")), pass==0 ? ERights::Administer : ERights::Read ) << "pass " << pass;
			EXPECT_EQ( ToRights(Json::AsArray(adminGroups, "denied")), pass==0 ? ERights::None : ERights::Update ) << "pass " << pass << " - the admin's deny";
			EXPECT_FALSE( GetRoleChild(admin, viewer, root).empty() ) << "pass " << pass;//and the second pass did not insert the membership twice - a duplicate key would have thrown above.
			if( pass==0 )//the admin hardens the seeded grant between starts - the Permissions tab's save
				QL().QuerySync<jvalue>( Ƒ("mutation updatePermissionRight( id:{}, allowed:{}, denied:{} )", GetId(adminGroups), underlying(ERights::Read), underlying(ERights::Update)), {}, root );
		}
		const RolePK admin{ GetId(getRole("seedAdmin", root)) };
		Purge( "role", admin, root );
		Purge( "role", RolePK{GetId(getRole("seedViewer", root))}, root );
	}

	//ql-review4 #3:  access_role_insert writes the role's permissions row ahead of its own, which the taken slug refuses.  sqlite's
	//twin undoes itself, so a server's run is what checks it.
	TEST_F( RoleTests, ARefusedCreateLeavesNoPermissionsRow ){
		let root = GetRoot();
		const RolePK role{ GetId(Tests::Get("role", "refusedCreate", root)) };
		let permissions = []{ return DS().ScalerSync<uint>( DB::Sql{Ƒ("select count(*) from {}", GetTable("permissions")->SqlName())} ); };
		let before = permissions();
		try{
			QL().QuerySync<jvalue>( R"(mutation createRole( name:"refusedCreate2", slug:"refusedCreate" ))", {}, root );
			ADD_FAILURE() << "the natural key was not enforced";
		}
		catch( const DB::DBException& e ){
			EXPECT_EQ( e.Error, DB::EDbError::Duplicate ) << e.what();
		}
		EXPECT_EQ( permissions(), before );
		Purge( "role", role, root );
	}

	//reviews/m3-closing.md #1:  a seeded row an admin soft-deleted is still a row - its slug and name keep their unique indexes -
	//so the next -sync start's pass has to count it as existing.  The probe filtered `deleted is null`, took the create branch
	//and died on the index, which escaped Startup:  the hub, and the UI whose Restore button would have undone it, stayed down.
	//A group too - access-opcGateway.mutation seeds one through the same Upsert in the .mutation pass.
	TEST_F( RoleTests, ASoftDeletedSeedRowIsNotRecreated ){
		let root = GetRoot();
		for( let& v : QL().QuerySync<jarray>(R"(roles( slug:"seedDeleted" ){ id deleted })", {}, root) )
			Purge( "role", GetId(Json::AsObject(v)), root );
		if( let group = SelectGroup("seedDeletedGroup", root, true); !group.empty() )
			PurgeGroup( {GetId(group)}, root );
		constexpr sv seed = R"(mutation{
			createRole( slug:"seedDeleted", name:"Seed Deleted", description:"seed" )
			addRole( slug:"seedDeleted", permissionRight:{ allowed:2, denied:0, resource:{ schemaName:"access", slug:"groups" } } )
			createGroups( slug:"seedDeletedGroup" )
		})";
		const UserPK system{ UserPK::System };
		ASSERT_NO_THROW( QL().Upsert(string{seed}, {}, system) );
		const RolePK role{ GetId(getRole("seedDeleted", root)) };
		const GroupPK group{ GetId(SelectGroup("seedDeletedGroup", root, false)) };
		Delete( "role", role, root );
		Delete( "group", group.Value, root );

		ASSERT_NO_THROW( QL().Upsert(string{seed}, {}, system) ) << "the next start's pass";
		let roleRow = Select( "role", "seedDeleted", root, {}, true );
		EXPECT_EQ( GetId(roleRow), role.Value ) << "no second row";
		EXPECT_TRUE( Json::FindTimePoint(roleRow, "deleted") ) << "and the admin's delete stands";
		let groupRow = SelectGroup( "seedDeletedGroup", root, true );
		EXPECT_EQ( GetId(groupRow), group.Value );
		EXPECT_TRUE( Json::FindTimePoint(groupRow, "deleted") );

		Purge( "role", role, root );
		PurgeGroup( group, root );
	}

	//reviews/m3-closing.md #12, ruled 09-21:  the .roles pass reran every file at every -sync start, so a permission or a child role
	//the admin removed from a seeded role came back at the next reboot.  A file is now recorded by content when it is applied and
	//skipped while unchanged;  a release whose seed changed applies it again - adding what is missing, rewriting nothing.
	TEST_F( RoleTests, AnUnchangedSeedFileIsNotReapplied ){
		let root = GetRoot();
		for( let slug : {"seedFileParent", "seedFileChild"} ){
			for( let& v : QL().QuerySync<jarray>(Ƒ(R"(roles( slug:"{}" ){{ id deleted }})", slug), {}, root) )
				Purge( "role", GetId(Json::AsObject(v)), root );
		}
		const string seed{ R"(mutation{
			createRole( slug:"seedFileChild", name:"Seed File Child", description:"seed" )
			createRole( slug:"seedFileParent", name:"Seed File Parent", description:"seed" )
			addRole( slug:"seedFileParent", role:{ slug:"seedFileChild" } )
			addRole( slug:"seedFileParent", permissionRight:{ allowed:2, denied:0, resource:{ schemaName:"access", slug:"groups" } } )
		})" };
		auto schema = GetTable( "roles" )->Schema;
		auto ql = QL().shared_from_this();
		constexpr sv name{ "access.seedFileTest.roles" };
		schema->DS()->ExecuteSync( {Ƒ("delete from {} where name=?", schema->GetTable("seeds").DBName), {DB::Value{string{name}}}} );//a direct run's db keeps the record
		ASSERT_TRUE( DB::SeedFile(*schema, string{name}, seed, ql, true) ) << "a file never applied is applied";
		const RolePK parent{ GetId(getRole("seedFileParent", root)) }, child{ RolePK{GetId(getRole("seedFileChild", root))} };
		let permission = GetRolePermission( parent, "groups", root );
		ASSERT_FALSE( permission.empty() );
		RemoveRoleMember( parent, child, root );//the admin unticks the child role, and clears the permission
		RemoveRolePermission( parent, PermissionPK{GetId(permission)}, root );

		EXPECT_FALSE( DB::SeedFile(*schema, string{name}, seed, ql, true) ) << "the next start's pass over the same file";
		EXPECT_TRUE( GetRoleChild(parent, child, root).empty() ) << "the admin's removal survives";
		EXPECT_TRUE( GetRolePermission(parent, "groups", root).empty() );

		EXPECT_TRUE( DB::SeedFile(*schema, string{name}, seed+"\n", ql, true) ) << "a release whose seed changed";
		EXPECT_FALSE( GetRoleChild(parent, child, root).empty() ) << "a changed seed adds what is missing";
		EXPECT_FALSE( GetRolePermission(parent, "groups", root).empty() );

		Purge( "role", parent, root );
		Purge( "role", child, root );
	}

	//An editor's backup beside a seed ran after it, its extension matched by starts_with (db-review4 #24).
	TEST_F( RoleTests, ASeedFilesBackupIsNotRun ){
		let root = GetRoot();
		let dir = fs::current_path()/"seedBackupTest";
		fs::create_directories( dir );
		{ std::ofstream os{ dir/"access.seedBackup.roles" }; os << R"(mutation{ createRole( slug:"seedBackup", name:"Seed Backup", description:"seed" ) })"; }
		{ std::ofstream os{ dir/"access.seedBackup.roles~" }; os << "not a mutation"; }
		const jvalue dataPaths{ Settings::FindDefaultArray("/dbServers/dataPaths") };
		absl::Cleanup cleanup = [&]{
			try{ Settings::Set( "/dbServers/dataPaths", dataPaths ); }
			catch( const std::exception& e ){ ADD_FAILURE() << e.what(); }
			std::error_code ec;
			fs::remove_all( dir, ec );
		};
		Settings::Set( "/dbServers/dataPaths", jarray{dir.string()} );
		EXPECT_NO_THROW( DB::SyncData(*GetTable("roles")->Schema, QL().shared_from_this(), ".roles") );
		let roles = QL().QuerySync<jarray>( R"(roles( slug:"seedBackup" ){ id })", {}, root );
		ASSERT_EQ( roles.size(), 1u ) << "the seed itself still runs";
		Purge( "role", GetId(Json::AsObject(roles[0])), root );
	}

	//The shipped seed itself - libs/access/config/release.roles, installed as access.roles (setup/OpcHubSetup.nsi) - applied the way
	//the hub applies it, twice:  the six roles, Owner over System Administrator over Viewer, Viewer reading and the administrator
	//administering every table, Owner holding what neither may.  The resources it grants on that no server has registered here
	//(opc.install) are created by access_role_add as the mutation names them.
	TEST_F( RoleTests, ReleaseRolesSeed ){
		let root = GetRoot();
		let& scriptPaths = Settings::FindDefaultArray( "/dbServers/scriptPaths" ); //<repo>/libs/access/config/sql/<dialect>
		ASSERT_FALSE( scriptPaths.empty() );
		let seed = IO::Load( fs::path{string{Json::AsSV(scriptPaths[0])}}.parent_path().parent_path()/"release.roles" );
		const UserPK system{ UserPK::System };
		for( uint pass=0; pass<2; ++pass )
			ASSERT_NO_THROW( QL().Upsert(seed, {}, system) ) << "pass " << pass;
		const RolePK viewer{ GetId(getRole("viewer", root)) }, sa{ RolePK{GetId(getRole("sa", root))} }, owner{ RolePK{GetId(getRole("owner", root))} };
		EXPECT_FALSE( GetRoleChild(sa, viewer, root).empty() );
		EXPECT_FALSE( GetRoleChild(owner, sa, root).empty() );
		EXPECT_FALSE( GetRoleChild(owner, viewer, root).empty() );
		for( let slug : {"engineer", "operator", "maint-tech"} )
			EXPECT_FALSE( GetRoleChild(RolePK{GetId(getRole(slug, root))}, viewer, root).empty() ) << slug;
		EXPECT_EQ( ToRights(Json::AsArray(GetRolePermission(viewer, "users", root), "allowed")), ERights::Read );
		EXPECT_EQ( ToRights(Json::AsArray(GetRolePermission(sa, "users", root), "allowed")), ERights::Administer );
		EXPECT_EQ( ToRights(Json::AsArray(GetRolePermission(sa, "resources", root), "allowed")), ERights::Administer ) << "TestSchemaAdmin(\"access\") once access.resources is enforced";
		EXPECT_EQ( ToRights(Json::AsArray(GetRolePermission(owner, "users", root), "allowed")), ERights::Create|ERights::Update|ERights::Delete|ERights::Purge|ERights::Subscribe|ERights::Execute );
		EXPECT_EQ( ToRights(Json::AsArray(GetRolePermission(owner, "resources", root), "allowed")), ERights::Delete|ERights::Subscribe );
		//Owner, "every permission on every resource":  on the historian's tables what Viewer's Read leaves, and each right on the
		//calendars', OEE's and the flows', which no other role names.  They went in with no line;  the hub's suite asks it of every
		//root the hub declares (OwnerHoldsEveryRightOnEveryResource).
		constexpr ERights writes{ ERights::Create|ERights::Update|ERights::Delete|ERights::Purge|ERights::Administer };
		let ownerOn = [&]( sv schema, sv slug ){ let p = GetRolePermission( owner, schema, slug, root ); return p.empty() ? ERights::None : ToRights( Json::AsArray(p, "allowed") ); };
		for( let slug : {"histTemplates", "histTemplateNodes", "histGroups", "histGroupNodes"} )
			EXPECT_EQ( ownerOn("gateway", slug), writes ) << slug;
		for( let slug : {"oeeMachines", "oeeMachineSignals", "oeeStops", "oeeIntervals", "oeeReasons", "oeeCodings", "oeeLines", "oeeLineMembers", "oeeFloors", "oeeFloorShapes", "flows", "flowVersions", "flowContexts", "flowRuns"} )
			EXPECT_EQ( ownerOn("gateway", slug), writes|ERights::Read ) << slug;
		for( let slug : {"calendars", "calendarPatterns", "calendarShifts", "calendarExceptions"} )
			EXPECT_EQ( ownerOn("app", slug), writes|ERights::Read ) << slug;
		EXPECT_EQ( ToRights(Json::AsArray(GetRolePermission(viewer, "resources", root), "allowed")), ERights::Read ) << "every page listing resources, once access.resources is enforced";
		//reviews/m2-closing.md #8:  every resource the gateway gates on, not just the one with a table behind it - or enforcing
		//gateway/sessions, gateway/search or gateway/endpoint locks out every role this seed ships, the administrators included.
		//#483:  and the historian's four tables, the gap docs/demo/spec.md *Guests* named - a viewer reads a group's history.
		for( let slug : {"serverConnections", "sessions", "search", "endpoint", "histTemplates", "histTemplateNodes", "histGroups", "histGroupNodes"} )
			EXPECT_EQ( ToRights(Json::AsArray(GetRolePermission(viewer, "gateway", slug, root), "allowed")), ERights::Read ) << slug;
		//#364:  the web sessions, app/sessions - beside the gateway's, so by schema.  Viewer lists them and the administrator purges.  A
		//stand-alone gateway's sign-out purges a session it began, which needs no grant (364-sessions-resource review #2).
		let sessions = [&]( str role, sv schema ){ let p = GetRolePermission( RolePK{GetId(getRole(role, root))}, schema, "sessions", root ); return p.empty() ? ERights::None : ToRights( Json::AsArray(p, "allowed") ); };
		EXPECT_EQ( sessions("viewer", "app"), ERights::Read );
		EXPECT_EQ( sessions("sa", "app"), ERights::Administer );
		EXPECT_EQ( sessions("gateway-instance", "app"), ERights::None ) << "its sign-out ends a session it began";
		for( let role : {"owner", "engineer", "operator", "maint-tech"} ){
			EXPECT_EQ( sessions(role, "app"), ERights::None ) << role;
			EXPECT_EQ( sessions(role, "gateway"), ERights::None ) << role;
		}
		//364-sessions-resource review #4:  and everything else the gateway's own account asks of the AppServer, as OPC Server Instance
		//covers its server's - its access load reads the five access tables, its provider rows (ProviderMAwait) want Administer on
		//users, its resource sync and a historian group's own-row purge (ResourceMAwait) want Administer on every gateway root
		//(TestSchemaAdmin), and its log levels answer to app/logs, since it registers no schema of its own (InstanceLogSchema).
		const RolePK gatewayInstance{ GetId(getRole("gateway-instance", root)) };
		let gatewayInstanceOn = [&]( sv schema, sv slug ){ let p = GetRolePermission( gatewayInstance, schema, slug, root ); return p.empty() ? ERights::None : ToRights( Json::AsArray(p, "allowed") ); };
		for( let slug : {"acl", "groups", "resources", "roles"} )
			EXPECT_EQ( gatewayInstanceOn("access", slug), ERights::Read ) << slug;
		EXPECT_EQ( gatewayInstanceOn("access", "users"), ERights::Read|ERights::Administer );
		for( let slug : {"serverConnections", "histTemplates", "histTemplateNodes", "histGroups", "histGroupNodes", "oeeMachines", "oeeMachineSignals", "oeeStops", "oeeIntervals", "oeeReasons", "oeeCodings", "oeeLines", "oeeLineMembers", "oeeFloors", "oeeFloorShapes", "flows", "flowVersions", "flowContexts", "flowRuns", "sessions", "search", "endpoint"} )//opcGateway-meta.jsonnet's tables and resources;  the hub's suite asks it of each root the gateway declares.
			EXPECT_EQ( gatewayInstanceOn("gateway", slug), ERights::Administer ) << slug;
		EXPECT_EQ( gatewayInstanceOn("app", "logs"), ERights::Read|ERights::Update );
		EXPECT_TRUE( GetRoleChild(gatewayInstance, viewer, root).empty() ) << "a machine account, not a person:  no Viewer";
		//reviews/m2-closing.md #9 - the role->grant table install-issues #34's fix shape asked for:  what each of the three job
		//roles grants *itself*, beside what its description says it is for.  Engineer's said "Configures server connections"
		//over nothing but Viewer's Read - the defect PR #174 reworded out of Operator and Maintenance Technician and left
		//standing here.  It carries that right now, and that one only;  the other two are Viewer by another name, carry
		//nothing of their own, and say so.  The provider row a new connection brings is written under the gateway's own
		//identity (ProviderMAwait), so gateway/serverConnections is all that configuring one asks of its user.
		constexpr array gated{ "acl", "groups", "providerTypes", "roles", "users", "instances", "instanceTagLevels", "serverConnections", "search", "nodeIds" };//sessions above, by schema
		let direct = [&]( str role, sv resource ){ let p = GetRolePermission( RolePK{GetId(getRole(role, root))}, resource, root ); return p.empty() ? ERights::None : ToRights( Json::AsArray(p, "allowed") ); };
		let description = [&]( sv role )->string{//from the file - what an operator reads on the Roles page.
			let start = seed.find( Ƒ("createRole( slug:\"{}\"", role) );
			return start==string::npos ? string{} : seed.substr( start, seed.find('\n', start)-start );
		};
		for( let resource : gated )
			EXPECT_EQ( direct("engineer", resource), sv{resource}=="serverConnections" ? ERights::Create|ERights::Update|ERights::Delete : ERights::None ) << "engineer on " << resource;
		EXPECT_TRUE( description("engineer").contains("server connections") ) << description( "engineer" );
		for( let role : {"operator", "maint-tech"} ){
			for( let resource : gated )
				EXPECT_EQ( direct(role, resource), ERights::None ) << role << " on " << resource;
			EXPECT_TRUE( description(role).contains("No configuration") ) << role << " grants nothing of its own, and its description has to say so: " << description( role );
		}
		//The logs resources, app/logs and opc.install/logs, with one grant on each:  what Maintenance Technician's "reads logs"
		//and System Administrator's "log settings" say.  Every other job role sees no log once one is enforced.  By schema:  both
		//carry the slug, and a lookup by slug alone answered with either (325-logs-resource review #12).
		for( let schema : {"app", "opc.install"} ){
			let directOn = [&]( str role ){ let p = GetRolePermission( RolePK{GetId(getRole(role, root))}, schema, "logs", root ); return p.empty() ? ERights::None : ToRights( Json::AsArray(p, "allowed") ); };
			EXPECT_EQ( directOn("maint-tech"), ERights::Read ) << schema;
			EXPECT_EQ( directOn("sa"), ERights::Read|ERights::Update|ERights::Administer ) << schema;
			for( let role : {"viewer", "engineer", "operator"} )
				EXPECT_EQ( directOn(role), ERights::None ) << role << " on " << schema;
		}
		for( let slug : {"owner", "engineer", "operator", "maint-tech", "gateway-instance", "sa", "viewer"} )//parents before children - a purge strips the parent's memberships, the children survive.
			Purge( "role", RolePK{GetId(getRole(slug, root))}, root );
	}

	//access-review3 #15:  sqlServer/access_role_add.sql inserted the resource name as sent, where mysql and sqlite coalesce it over
	//the slug - and the live grant-a-role-on-this-node path sends no name, into a not-null column.  Source parity, since no
	//sqlServer runs here:  every dialect's insert into access_resources has to coalesce the name parameter.
	TEST_F( RoleTests, AccessRoleAddCoalescesResourceNameInEveryDialect ){
		let& scriptPaths = Settings::FindDefaultArray( "/dbServers/scriptPaths" ); //<repo>/libs/access/config/sql/<dialect>
		ASSERT_FALSE( scriptPaths.empty() );
		let sqlRoot = fs::path{ string{Json::AsSV(scriptPaths[0])} }.parent_path();
		for( let& [file, spelling] : std::initializer_list<std::pair<sv,sv>>{ {"mysql/access_role_add.sql", "coalesce(_resourceName, _resourceSlug)"}, {"sqlServer/access_role_add.sql", "coalesce(@resourceName, @resourceSlug)"}, {"sqlite/access_role_add.cpp", "coalesce(?, ?)"} } ){
			let text = IO::Load( sqlRoot/file );
			let insert = text.find( "insert into access_resources(" );
			ASSERT_NE( insert, string::npos ) << file;
			let line = text.substr( insert, text.find('\n', insert)-insert );
			EXPECT_NE( line.find(spelling), string::npos ) << file << ": " << line;
		}
	}
	//access-review4 #29:  `is [not] distinct from` is SQL Server 2022's, and an older server refuses the proc that has one.  By
	//source, as above.
	TEST_F( RoleTests, SqlServerProcsRunBefore2022 ){
		let& scriptPaths = Settings::FindDefaultArray( "/dbServers/scriptPaths" );
		ASSERT_FALSE( scriptPaths.empty() );
		uint files{};
		for( let& entry : fs::directory_iterator{fs::path{string{Json::AsSV(scriptPaths[0])}}.parent_path()/"sqlServer"} ){
			if( entry.path().filename().string().starts_with('.') )//gitignored (`**/.*`):  a local scratch file, never a proc the repo installs.
				continue;
			++files;
			EXPECT_FALSE( IO::Load(entry.path()).contains("distinct from") ) << entry.path().filename();
		}
		EXPECT_GT( files, 0u );
	}
	//access-review3 #27:  the server-dialect procs declared allowed/denied narrower than the ulong columns they write (tinyint on
	//sqlServer, and mysql's upsert), and slug/criteria wider than theirs - a right above bit 7 would have failed on one dialect
	//and not the others, and an oversized slug was refused at the insert rather than the proc boundary.  Source parity, driven
	//by the meta:  every parameter that carries a column is declared at that column's width.
	TEST_F( RoleTests, ProcParametersMatchTheColumns ){
		let& rights = *GetTable( "permission_rights" );
		ASSERT_EQ( rights.GetColumnPtr("allowed")->Type, DB::EType::ULong ); //64 bits - what "bigint" below stands for.
		let& resources = *GetTable( "resources" );
		let width = [&]( sv column ){ return resources.GetColumnPtr(string{column})->MaxLength.value_or(0); };
		let& scriptPaths = Settings::FindDefaultArray( "/dbServers/scriptPaths" );
		ASSERT_FALSE( scriptPaths.empty() );
		let sqlRoot = fs::path{ string{Json::AsSV(scriptPaths[0])} }.parent_path();
		const vector<std::pair<string,vector<string>>> expectations{
			{ "mysql/access_role_add.sql", {"_allowed bigint unsigned", "_denied bigint unsigned", Ƒ("_resourceSlug varchar({})", width("slug")), Ƒ("_schema varchar({})", width("schema_name")), Ƒ("_criteria varchar({})", width("criteria"))} },
			{ "sqlServer/access_role_add.sql", {"@allowed bigint", "@denied bigint", Ƒ("@resourceSlug varchar({})", width("slug")), Ƒ("@schema varchar({})", width("schema_name")), Ƒ("@criteria varchar({})", width("criteria"))} },
			{ "mysql/access_ac_upsert_permission.sql", {"_allowed bigint unsigned", "_denied bigint unsigned"} },
			{ "sqlServer/access_ac_upsert_permission.sql", {"@allowed bigint", "@denied bigint"} }
		};
		for( let& [file, fragments] : expectations ){
			let text = IO::Load( sqlRoot/file );
			let start = text.find( "create" ); //"create procedure"/"create or alter proc" - the parameter list follows on that line (mysql's file opens with a drop).
			ASSERT_NE( start, string::npos ) << file;
			let header = text.substr( start, text.find('\n', start)-start );
			for( let& fragment : fragments )
				EXPECT_NE( header.find(fragment), string::npos ) << file << " lacks '" << fragment << "': " << header;
		}
	}
	//and the behaviour itself, on the dialects this suite runs against:  a role permission on a resource nothing has registered
	//yet, with no name - the resource is created, named after its slug.  The seed's add:  a client's is refused one.
	TEST_F( RoleTests, AddPermissionOnNewResourceWithoutName ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv slug{ "parityNew" }, criteria{ "x" };
		//criteria-scoped, so still created active (install-issues #25 ships only a criteria-null root resource unenforced).
		let select = Ƒ( R"(resources( schemaName:"access", slug:"{}", criteria:"{}" ){{ id name }})", slug, criteria );
		for( let& v : QL().QuerySync<jarray>(select, {}, root) ) //a previous run's row would make this a no-op.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		const RolePK rolePK{ GetId(getRole("roleParityNew", root)) };
		let q = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}", criteria:"{}" }} }} ))", rolePK.Value, slug, criteria );
		let added = seedAdd( q, root );
		let resources = QL().QuerySync<jarray>( select, {}, root );
		ASSERT_EQ( resources.size(), 1u );
		EXPECT_EQ( Json::AsSV(Json::AsObject(resources[0]), "name"), slug ) << "name coalesced over the slug";
		RemoveRolePermission( rolePK, PermissionPK{Json::AsNumber<PermissionPK::Type>(added, "permissionRight/id")}, system ); //root holds nothing over the new resource.
		Purge( "resource", GetId(Json::AsObject(resources[0])), system );
		Purge( "role", rolePK, root );
	}

	//install-issues #25: a root (criteria-null) resource that exists only because a role referenced it ships unenforced - created
	//deleted - so the OpcServer's own `opc.install nodeIds`, created this way by the hub's role seed before the OpcServer connects
	//and declares it, no longer ships enforced and closes node access on a fresh install.  The `deleted` column in the selection
	//is what returns the unenforced row; the criteria-scoped case above stays enforced.
	TEST_F( RoleTests, AddPermissionOnNewRootResourceShipsUnenforced ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv slug{ "parityRoot" };
		let select = Ƒ( R"(resources( schemaName:"access", slug:"{}", criteria:null ){{ id deleted }})", slug );
		for( let& v : QL().QuerySync<jarray>(select, {}, root) )
			Purge( "resource", GetId(Json::AsObject(v)), system );
		const RolePK rolePK{ GetId(getRole("roleParityRoot", root)) };
		let q = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}" }} }} ))", rolePK.Value, slug );
		let added = seedAdd( q, root );
		let resources = QL().QuerySync<jarray>( select, {}, root );
		ASSERT_EQ( resources.size(), 1u );
		EXPECT_FALSE( Json::AsObject(resources[0]).at("deleted").is_null() ) << "a role-referenced root resource should ship unenforced";
		RemoveRolePermission( rolePK, PermissionPK{Json::AsNumber<PermissionPK::Type>(added, "permissionRight/id")}, system );
		Purge( "resource", GetId(Json::AsObject(resources[0])), system );
		Purge( "role", rolePK, root );
	}

	//reviews-issue/historian-group-access.md #1:  removeRole asked Administer of the permission's own row (TestAdminResource), not the
	//gate AddPermission takes.  A criteria row whose slug's root is not enforced, which the flat rule doesn't consult, refused every
	//remove while the add passed - a historian group's grants froze from the first one - and a criteria row stopped from enforcing
	//let anyone remove what only the root's administrator may grant.
	TEST_F( RoleTests, RevokeAsGranted ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv slug{ "revokeAsGranted" }, criteria{ "x" };
		let select = Ƒ( R"(resources( schemaName:"access", slug:"{}" ){{ id criteria }})", slug );
		for( let& v : QL().QuerySync<jarray>(select, {}, root) )//a previous run's rows.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		const RolePK rolePK{ GetId(getRole("roleRevokeAsGranted", root)) };
		const UserPK nobody{ GetId(GetUser("revokeAsGrantedNobody", root)) };
		let grant = [&]( UserPK executer ){
			let q = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}", criteria:"{}" }} }} ))", rolePK.Value, slug, criteria );
			let added = BlockAwait( Server::RoleMAwait{QL::ParseM(q, {}, Schemas()), executer} ).as_object();
			return PermissionPK{ Json::AsNumber<PermissionPK::Type>(added, "permissionRight/id") };
		};
		let rootId = GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"access", name:"{0}", slug:"{0}" ){{ id }})", slug), {}, system) );
		QL().QuerySync<jvalue>( Ƒ("mutation deleteResource( id:{} )", rootId), {}, system );
		EXPECT_NO_THROW( RemoveRolePermission(rolePK, grant(nobody), nobody) ) << "the root unenforced:  the add passed nobody, so the remove does";

		QL().QuerySync<jvalue>( Ƒ("mutation restoreResource( id:{} )", rootId), {}, system );//the root, enforced
		let permission = grant( system );
		EXPECT_THROW( RemoveRolePermission(rolePK, permission, nobody), Exception ) << "an enforced root:  the criteria row governs, and nobody administers it";

		uint rowId{};
		for( let& v : QL().QuerySync<jarray>(select, {}, root) ){
			if( let& row = Json::AsObject(v); row.contains("criteria") && !row.at("criteria").is_null() )
				rowId = GetId( row );
		}
		ASSERT_NE( rowId, 0u );
		QL().QuerySync<jvalue>( Ƒ("mutation deleteResource( id:{} )", rowId), {}, system );
		EXPECT_THROW( RemoveRolePermission(rolePK, permission, nobody), Exception ) << "the criteria row unenforced:  the root governs, as it does the add";

		RemoveRolePermission( rolePK, permission, system );
		for( let& v : QL().QuerySync<jarray>(select, {}, root) )
			Purge( "resource", GetId(Json::AsObject(v)), system );
		Purge( "role", rolePK, root );
		PurgeUser( nobody, root );
	}

	//A grant takes Administer on its resource, so one enforced with nobody administering it could be granted on again only by
	//opening it, every right on it everyone's in between.  Where the install enforces access/resources, whoever holds Delete there,
	//the Enforced switch, may open it, so they administer it closed (Authorize::TestAdmin):  every admin check, a resource's edit as
	//well as a grant.  A deny on the row still refuses;  and with the switches unenforced, where anyone may flip one, nothing
	//changes:  that is not everyone administering.
	TEST_F( RoleTests, TheSwitchHolderAdministers ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		const string slug{ "switchHolder" };
		let select = Ƒ( R"(resources( schemaName:"access", slug:"{}" ){{ id }})", slug );
		for( let& v : QL().QuerySync<jarray>(select, {}, root) )//a previous run's row.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		const RolePK rolePK{ GetId(getRole("roleSwitchHolder", root)) };
		const UserPK keeper{ GetId(GetUser("switchHolderKeeper", root)) };
		QL().QuerySync<jvalue>( Ƒ(R"(mutation createResource( schemaName:"access", name:"{0}", slug:"{0}" ))", slug), {}, system );//enforced, and nobody is granted
		let grant = [&]( UserPK executer ){
			let q = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}" }} }} ))", rolePK.Value, slug );
			let added = BlockAwait( Server::RoleMAwait{QL::ParseM(q, {}, Schemas()), executer} ).as_object();
			return PermissionPK{ Json::AsNumber<PermissionPK::Type>(added, "permissionRight/id") };
		};
		EXPECT_THROW( grant(keeper), Exception ) << "enforced, and nobody administers it";

		let switches = SelectResource( "resources", root, true );
		ASSERT_FALSE( switches.at("deleted").is_null() ) << "the fixture leaves the switches unenforced";
		CreateAcl( keeper, ERights::Delete, ERights::None, "resources", system );
		EXPECT_THROW( grant(keeper), Exception ) << "the switches unenforced:  Delete there is everyone's, and says nothing";
		{
			QL().QuerySync<jvalue>( Ƒ("mutation restoreResource( id:{} )", GetId(switches)), {}, system );
			absl::Cleanup unenforce = [id=GetId(switches)]{//a destructor:  nothing may leave it.
				try{
					QL().QuerySync<jvalue>( Ƒ("mutation deleteResource( id:{} )", id), {}, UserPK{UserPK::System} );
				}
				catch( const std::exception& e ){
					ADD_FAILURE() << "access/resources is still enforced:  " << e.what();
				}
			};
			PermissionPK permission{};
			EXPECT_NO_THROW( permission = grant(keeper) ) << "the switches enforced, and theirs to flip";
			EXPECT_NO_THROW( RemoveRolePermission(rolePK, permission, keeper) ) << "who may grant may revoke";
			const UserPK nobody{ GetId(GetUser("switchHolderNobody", root)) };
			EXPECT_THROW( grant(nobody), Exception ) << "no Delete on the switches";
			let resourceId = GetId( Json::AsObject(QL().QuerySync<jarray>(select, {}, root).at(0)) );
			let rename = [&]( UserPK executer ){ QL().QuerySync<jvalue>( Ƒ(R"(mutation updateResource( id:{}, name:"switchHolderRenamed" ))", resourceId), {}, executer ); };
			EXPECT_NO_THROW( rename(keeper) ) << "every admin check, the resource's edit among them";
			EXPECT_THROW( rename(nobody), Exception );
			CreateAcl( keeper, ERights::None, ERights::Administer, slug, system );
			EXPECT_THROW( grant(keeper), Exception ) << "a deny on the row wins";
			EXPECT_THROW( rename(keeper), Exception ) << "a deny on the row wins";
			PurgeUser( nobody, root );
		}
		for( let& v : QL().QuerySync<jarray>(select, {}, root) )
			Purge( "resource", GetId(Json::AsObject(v)), system );
		Purge( "role", rolePK, root );
		PurgeUser( keeper, root );
	}

	//A grant names a resource there is:  its own row or, for a criteria, its slug's root, under which a node's or a group's row
	//is made.  A client's addRole on a name that is none answered 200 and left an unenforced row of it, and with a criteria an
	//enforced one under no root.  Only the seed's add makes a root, since it runs before a service declares its own.
	TEST_F( RoleTests, AGrantNamesAResourceThereIs ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv slug{ "noSuchResource" }, criteria{ "x" };
		let select = Ƒ( R"(resources( schemaName:"access", slug:"{}" ){{ id criteria deleted }})", slug );
		let purge = [&]{
			for( let& v : QL().QuerySync<jarray>(select, {}, root) )
				Purge( "resource", GetId(Json::AsObject(v)), system );
		};
		purge();//a previous run's rows.
		const RolePK rolePK{ GetId(getRole("roleNoSuchResource", root)) };
		let byRoot = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}" }} }} ))", rolePK.Value, slug );
		let byCriteria = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}", criteria:"{}" }} }} ))", rolePK.Value, slug, criteria );
		let add = [&]( str q ){ return BlockAwait( Server::RoleMAwait{QL::ParseM(q, {}, Schemas()), system} ).as_object(); };
		for( let& q : {byRoot, byCriteria} ){
			try{
				add( q );
				ADD_FAILURE() << "granted:  " << q;
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::NotFound ) << q << " - " << e.what();
			}
		}
		EXPECT_TRUE( QL().QuerySync<jarray>(select, {}, root).empty() ) << "a refused grant made a row";

		seedAdd( byRoot, system );
		let seeded = QL().QuerySync<jarray>( select, {}, root );
		ASSERT_EQ( seeded.size(), 1u ) << "the seed's add makes the root";
		EXPECT_FALSE( Json::AsObject(seeded[0]).at("deleted").is_null() ) << "unenforced";
		EXPECT_NO_THROW( add(byRoot) ) << "the root is there";
		EXPECT_NO_THROW( add(byCriteria) ) << "a criteria's row is made under its root";
		EXPECT_EQ( QL().QuerySync<jarray>(select, {}, root).size(), 2u );

		Purge( "role", rolePK, root );
		purge();
	}

	//reviews/m3-closing.md #11:  the resource the grant above creates never reached the running authorizer.  The lookup that
	//registers it asked for `deleted is null` and missed the row it had just made unenforced, so the published grant carried no
	//resource id and the cache dropped it - until a restart.  Meanwhile a grant on it by id (the Permissions tab) was refused
	//"Resource with PK not found", enforcing it threw in the listener, and Effective rights read it as a lockout.  The hub's
	//`opc.install nodeIds` is exactly this:  the role seed creates it before the OpcServer declares it.
	TEST_F( RoleTests, AResourceARoleGrantCreatesIsCachedWithoutARestart ){
		let root = GetRoot();
		constexpr sv slug{ "m3c11Seeded" };
		let select = Ƒ( R"(resources( schemaName:"access", slug:"{}", criteria:null ){{ id deleted }})", slug );
		for( let& v : QL().QuerySync<jarray>(select, {}, root) )
			Purge( "resource", GetId(Json::AsObject(v)), UserPK{UserPK::System} );
		const RolePK seeded{ GetId(getRole("roleM3c11Seeded", root)) }, granted{ GetId(getRole("roleM3c11Granted", root)) };
		const UserPK holder{ GetId(GetUser("m3c11Holder", root)) };
		CreateAcl( holder, granted, root );
		let add = [&]( RolePK role, string resource ){
			let q = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ {} }} }} ))", role.Value, resource );
			return BlockAwait( Server::RoleMAwait{QL::ParseM(q, {}, Schemas()), root} ).as_object();
		};
		seedAdd( Ƒ(R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}" }} }} ))", seeded.Value, slug), root );//the seed's add:  no row yet, so the grant makes one - unenforced
		let resources = QL().QuerySync<jarray>( select, {}, root );
		ASSERT_EQ( resources.size(), 1u );
		const ResourcePK resourcePK{ GetId(Json::AsObject(resources[0])) };
		ASSERT_FALSE( Json::AsObject(resources[0]).at("deleted").is_null() );

		EXPECT_NO_THROW( add(granted, Ƒ("id:{}", resourcePK.Value)) ) << "a grant by id, as the Permissions tab sends it";
		EXPECT_EQ( Authorizer()->Rights("access", string{slug}, holder), ERights::All ) << "caching the row must not enforce it";
		EXPECT_NO_THROW( Restore("resources", resourcePK, root) ) << "enforcing it - the Resources page's toggle";
		EXPECT_EQ( Authorizer()->Rights("access", string{slug}, holder), ERights::Read ) << "the holder's grant applies the moment it is enforced";

		Purge( "role", seeded, root );
		Purge( "role", granted, root );
		PurgeUser( holder, root );
		Purge( "resource", resourcePK, UserPK{UserPK::System} );
	}

	//access-review4 #3:  a live row's `deleted` was left out of the grant's result, so the client's stood in the event.  One that is
	//no time threw in Resource's noexcept constructor and ended the process;  one that is cached the live row as deleted.
	TEST_F( RoleTests, AGrantsDeletedIsTheRows ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv slug{ "review4Deleted" };
		let select = Ƒ( R"(resources( schemaName:"access", slug:"{}" ){{ id criteria deleted }})", slug );
		let purge = [&]{
			for( let& v : QL().QuerySync<jarray>(select, {}, root) )
				Purge( "resource", GetId(Json::AsObject(v)), system );
		};
		purge();//a previous run's rows.
		const RolePK rolePK{ GetId(getRole("roleReview4Deleted", root)) };
		seedAdd( Ƒ(R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}" }} }} ))", rolePK.Value, slug), system );//the root a criteria's row is made under.
		let add = [&]( sv criteria, sv deleted ){
			let q = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}", criteria:"{}", deleted:"{}" }} }} ))", rolePK.Value, slug, criteria, deleted );
			return BlockAwait( Server::RoleMAwait{QL::ParseM(q, {}, Schemas()), system} ).as_object();
		};
		for( let deleted : {"2020-01-01T00:00:00Z", "x"} ){
			let criteria = Ƒ( "by{}", deleted[0] );
			for( let made : {"makes the row", "finds it active"} ){
				let added = add( criteria, deleted );
				let resource = Authorizer()->FindResource( ResourcePK{Json::AsNumber<ResourcePK::Type>(added, "permissionRight/resource/id")} );
				ASSERT_TRUE( resource ) << deleted << " - the grant " << made;
				EXPECT_EQ( resource->Criteria, criteria );
				EXPECT_FALSE( resource->IsDeleted ) << deleted << " - the grant " << made;
			}
		}
		Purge( "role", rolePK, root );
		purge();
	}

	//access-review4 #2:  the grant is written on the row `resource` names, by its id where it has one, and the event told the
	//caches the names the client sent with it - which they took for the row's, and re-pointed another table's root at it.
	TEST_F( RoleTests, AGrantsEventNamesItsRow ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		RestoreResource( "roles", root );
		constexpr sv slug{ "review4Names" };
		let select = Ƒ( R"(resources( schemaName:"access", slug:"{}" ){{ id }})", slug );
		let purge = [&]{
			for( let& v : QL().QuerySync<jarray>(select, {}, root) )
				Purge( "resource", GetId(Json::AsObject(v)), system );
		};
		purge();//a previous run's rows.
		const RolePK rolePK{ GetId(getRole("roleReview4Names", root)) };
		seedAdd( Ƒ(R"(addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}" }} }} ))", rolePK.Value, slug), system );
		let add = [&]( string resource ){
			let q = Ƒ( "addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ {} }} }} )", rolePK.Value, resource );
			let added = BlockAwait( Server::RoleMAwait{QL::ParseM(q, {}, Schemas()), system} ).as_object();
			return ResourcePK{ Json::AsNumber<ResourcePK::Type>(added, "permissionRight/resource/id") };
		};
		let cached = [&]( ResourcePK pk )->string{ let r = Authorizer()->FindResource( pk ); return r ? Ƒ( "{}.{}[{}]", r->Schema, r->Slug, r->Criteria ) : string{}; };
		let expected = Ƒ( "access.{}[zz]", slug );

		let pk = add( Ƒ(R"(schemaName:"access", slug:"{}", criteria:"zz")", slug) );
		ASSERT_EQ( cached(pk), expected );
		let roles = Authorizer()->FindActiveResourcePK( "access", "roles", {} );
		ASSERT_TRUE( roles );
		EXPECT_EQ( add(Ƒ(R"(id:{}, schemaName:"access", slug:"roles")", pk.Value)), pk );
		EXPECT_EQ( cached(pk), expected );
		EXPECT_EQ( Authorizer()->FindActiveResourcePK("access", "roles", {}), roles ) << "`roles` is enforced by its own row";
		EXPECT_EQ( cached(add(Ƒ(R"(slug:"{}", criteria:"yy")", slug))), Ƒ("access.{}[yy]", slug) ) << "the schema its slug stands for";

		Purge( "role", rolePK, root );
		purge();
		if( roles )
			Authorizer()->AddResource( *roles, "access", "roles", {} );//as it was, for the suite's later cases, where the above fails.
	}

	TEST_F( RoleTests, DeletedLoad ){
		const RolePK rolePK{ GetId(getRole("roleDeletedLoadTest", GetRoot())) };
		Delete( "role", rolePK, GetRoot() );
		let roles = BlockAwait<RoleLoadAwait, flat_map<RolePK,Role>>( RoleLoadAwait{QLPtr(), {UserPK::System}} );
		auto p = roles.find( rolePK );
		ASSERT_NE( p, roles.end() );
		EXPECT_TRUE( p->second.IsDeleted );
		Purge( "role", rolePK, GetRoot() );
	}
}