#include "gtest/gtest.h"
#include <jde/fwk/chrono.h>
#include <jde/fwk/io/json.h>
#include <jde/access/Authorize.h>

#define let const auto
namespace Jde::Access::Tests{
	using enum ERights;
	//in-memory unit tests - no db/ql. exercises the recalculation logic directly.
	struct TestAuthorize final : Authorize{
		TestAuthorize()ι:Authorize{"AuthorizeTests"}{ Loaded = true; }//these fill the caches themselves.
		//The caches, for single-threaded inspection - outside the -Wthread-safety contract, which is about the service's threads.
		ABSL_NO_THREAD_SAFETY_ANALYSIS α Acl()ι->auto&{ return Authorize::Acl; }
		ABSL_NO_THREAD_SAFETY_ANALYSIS α Groups()ι->auto&{ return Authorize::Groups; }
		ABSL_NO_THREAD_SAFETY_ANALYSIS α Permissions()ι->auto&{ return Authorize::Permissions; }
		ABSL_NO_THREAD_SAFETY_ANALYSIS α Roles()ι->auto&{ return Authorize::Roles; }
		using Authorize::AddAcl;
		using Authorize::AddToGroup;
		using Authorize::CreateResource;
		using Authorize::CreateUser;
		using Authorize::DeleteGroup;
		using Authorize::DeleteUser;
		using Authorize::PurgeGroup;
		using Authorize::PurgeResource;
		using Authorize::PurgeRole;
		using Authorize::PurgeUser;
		using Authorize::RemoveAcl;
		using Authorize::RemoveFromGroup;
		using Authorize::RenameUser;
		using Authorize::RestoreGroup;
		using Authorize::UpdatePermission;
		using Authorize::UpdateResourceDeleted;
	};
	//access-refactor A3:  three ids, three types - a role id where a permission's goes, or a bare number, does not compile.
	static_assert( !std::is_convertible_v<RolePK,PermissionPK> && !std::is_convertible_v<PermissionPK,RolePK> && !std::is_convertible_v<uint32,ResourcePK> );
	constexpr ResourcePK _resourcePK{ 1 };
	const UserPK _user{ 100 };
	const string _schema{ "unitTest" };
	const string _slug{ "widgets" };

	Ω createAuthorizer()ε->sp<TestAuthorize>{
		auto auth = ms<TestAuthorize>();
		auth->CreateResource( Resource{_resourcePK, jobject{{"schemaName",_schema},{"slug",_slug}}} );
		auth->AddResource( _resourcePK, _schema, _slug, {} );
		auth->CreateUser( _user, "user" );
		return auth;
	}
	Ω rights( TestAuthorize& auth )ι->ERights{ return auth.Rights(_schema, _slug, _user); }

	TEST( AuthorizeTests, RemoveAclRevokes ){
		auto auth = createAuthorizer();
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		ASSERT_EQ( rights(*auth), Read );
		auth->RemoveAcl( _user.Value, PermissionRole{PermissionPK{10}} );
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, UpdatePermissionDeniedOnly ){
		auto auth = createAuthorizer();
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		auth->UpdatePermission( PermissionPK{10}, {}, Delete );//denied-only update must not wipe allowed.
		ASSERT_EQ( rights(*auth), Read );
	}

	TEST( AuthorizeTests, UpdatePermissionSiblings ){
		auto auth = createAuthorizer();
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		auth->AddAcl( _user.Value, {PermissionPK{11}, _resourcePK, Create, None} );
		ASSERT_EQ( rights(*auth), Read | Create );
		auth->UpdatePermission( PermissionPK{10}, Update, {} );//sibling 11 must keep its own rights.
		ASSERT_EQ( rights(*auth), Update | Create );
	}

	TEST( AuthorizeTests, NestedGroupRevocation ){
		auto auth = createAuthorizer();
		const GroupPK parent{ 200 }, child{ 201 };
		auth->AddToGroup( child, {_user.Value} );
		auth->AddToGroup( parent, {child.Value} );
		auth->AddAcl( parent.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		ASSERT_EQ( rights(*auth), Read );
		auth->RemoveFromGroup( parent, {child.Value} );//removing nested group must clear its users' rights.
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, DeleteRestoreGroup ){
		auto auth = createAuthorizer();
		const GroupPK group{ 240 };
		auth->AddToGroup( group, {_user.Value} );
		auth->AddAcl( group.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		ASSERT_EQ( rights(*auth), Read );
		auth->DeleteGroup( group );//soft delete - members lose the group's grants...
		ASSERT_EQ( rights(*auth), None );
		auth->RestoreGroup( group );//...and the row survives, so restore puts them back.
		ASSERT_EQ( rights(*auth), Read );
	}

	TEST( AuthorizeTests, DeleteRestoreNestedGroup ){
		auto auth = createAuthorizer();
		const GroupPK parent{ 250 }, child{ 251 };
		auth->AddToGroup( child, {_user.Value} );
		auth->AddToGroup( parent, {child.Value} );
		auth->AddAcl( parent.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		ASSERT_EQ( rights(*auth), Read );
		auth->DeleteGroup( parent );
		ASSERT_EQ( rights(*auth), None );
		auth->RestoreGroup( parent );
		ASSERT_EQ( rights(*auth), Read );
	}

	TEST( AuthorizeTests, DeletedGroupDoesNotRegrant ){
		auto auth = createAuthorizer();
		const GroupPK group{ 260 };
		auth->AddToGroup( group, {_user.Value} );
		auth->AddAcl( group.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		auth->DeleteGroup( group );
		ASSERT_EQ( rights(*auth), None );
		auth->AddToGroup( group, {_user.Value} );//a later recalc must not re-apply a deleted group's acl.
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, DeletedGroupPurgeableAndRestorable ){
		auto auth = createAuthorizer();
		const GroupPK deleted{ 270 }, purged{ 271 };
		auth->AddToGroup( deleted, {_user.Value} );
		auth->AddToGroup( purged, {_user.Value} );
		auth->AddAcl( deleted.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		auth->AddAcl( purged.Value, {PermissionPK{11}, _resourcePK, Create, None} );
		ASSERT_EQ( rights(*auth), Read | Create );
		auth->DeleteGroup( purged );
		auth->PurgeGroup( purged );//delete-then-purge: the deleted branch of PurgeGroup, reachable now.
		ASSERT_FALSE( auth->Groups().contains(purged) );
		ASSERT_EQ( rights(*auth), Read );//the other group's grant is untouched.
	}

	TEST( AuthorizeTests, PurgeGroupRevokes ){
		auto auth = createAuthorizer();
		const GroupPK group{ 210 };
		auth->AddToGroup( group, {_user.Value} );
		auth->AddAcl( group.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		ASSERT_EQ( rights(*auth), Read );
		auth->PurgeGroup( group );//purging an active group must clear its members' rights.
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, PurgeNestedGroupRevokes ){
		auto auth = createAuthorizer();
		const GroupPK parent{ 220 }, child{ 221 };
		auth->AddToGroup( child, {_user.Value} );
		auth->AddToGroup( parent, {child.Value} );
		auth->AddAcl( parent.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		ASSERT_EQ( rights(*auth), Read );
		auth->PurgeGroup( parent );//the grant is on the parent - the nested member must lose it too.
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, PurgeDeletedGroupKeepsDirectGrant ){
		auto auth = createAuthorizer();
		const GroupPK group{ 230 };
		auth->AddToGroup( group, {_user.Value} );
		auth->AddAcl( _user.Value, {PermissionPK{11}, _resourcePK, Create, None} );
		auth->Groups().find( group )->second.IsDeleted = true;//soft-deleted row - members already recalculated.
		auth->PurgeGroup( group );//the deleted branch just erases, unrelated grants must survive.
		ASSERT_EQ( rights(*auth), Create );
		ASSERT_FALSE( auth->Groups().contains(group) );
	}

	TEST( AuthorizeTests, AclUpsertLowersRights ){
		auto auth = createAuthorizer();
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read | Update, None} );
		ASSERT_EQ( rights(*auth), Read | Update );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );//re-grant is an upsert on the same pk - it must lower.
		ASSERT_EQ( rights(*auth), Read );
		ASSERT_EQ( auth->Acl().count(IdentityPK{_user}), 1u );//...and must not append a duplicate entry.
	}

	TEST( AuthorizeTests, AclUpsertRaisesDenied ){
		auto auth = createAuthorizer();
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read | Update, None} );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read | Update, Update} );//denied added on the re-grant.
		ASSERT_EQ( rights(*auth), Read );
	}

	TEST( AuthorizeTests, AclUpsertKeepsSiblingGrant ){
		auto auth = createAuthorizer();
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read | Update, None} );
		auth->AddAcl( _user.Value, {PermissionPK{11}, _resourcePK, Create, None} );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );//lowering 10 must not disturb 11.
		ASSERT_EQ( rights(*auth), Read | Create );
	}

	TEST( AuthorizeTests, AclRegrantThenRemoveRevokes ){
		auto auth = createAuthorizer();
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );//identical re-grant.
		auth->RemoveAcl( _user.Value, PermissionRole{PermissionPK{10}} );
		ASSERT_EQ( auth->Acl().count(IdentityPK{_user}), 0u );//RemoveAcl breaks after the first match - a duplicate would outlive the purge.
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, AclUpsertLowersGroupRights ){
		auto auth = createAuthorizer();
		const GroupPK group{ 280 };
		auth->AddToGroup( group, {_user.Value} );
		auth->AddAcl( group.Value, {PermissionPK{10}, _resourcePK, Read | Update, None} );
		ASSERT_EQ( rights(*auth), Read | Update );
		auth->AddAcl( group.Value, {PermissionPK{10}, _resourcePK, Read, None} );//the member must follow the group's lowered grant.
		ASSERT_EQ( rights(*auth), Read );
		ASSERT_EQ( auth->Acl().count(IdentityPK{group}), 1u );
	}

	TEST( AuthorizeTests, AclRoleGrantNotDuplicated ){
		auto auth = createAuthorizer();
		const RolePK role{ 60 };
		auth->Roles().try_emplace( role, Role{role,false} ).first->second.Members.emplace( PermissionRole{PermissionPK{10}} );
		auth->Permissions().emplace( PermissionPK{10}, Permission{PermissionPK{10}, _resourcePK, Read, None} );
		auth->AddAcl( _user.Value, role );
		auth->AddAcl( _user.Value, role );//re-granting the same role must not append a second entry either.
		ASSERT_EQ( auth->Acl().count(IdentityPK{_user}), 1u );
		auth->RemoveAcl( _user.Value, PermissionRole{role} );
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, PurgeUserSweepsReferences ){
		auto auth = createAuthorizer();
		const GroupPK group{ 290 };
		auth->AddToGroup( group, {_user.Value} );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		ASSERT_EQ( auth->Acl().count(IdentityPK{_user}), 1u );
		ASSERT_TRUE( auth->Groups().find(group)->second.Members.contains(IdentityPK{_user}) );
		auth->PurgeUser( _user );
		ASSERT_EQ( auth->Acl().count(IdentityPK{_user}), 0u );//acl rows and memberships must not outlive the identity.
		ASSERT_FALSE( auth->Groups().find(group)->second.Members.contains(IdentityPK{_user}) );
	}

	TEST( AuthorizeTests, PurgeGroupSweepsReferences ){
		auto auth = createAuthorizer();
		const GroupPK parent{ 300 }, child{ 301 };
		auth->AddToGroup( child, {_user.Value} );
		auth->AddToGroup( parent, {child.Value} );
		auth->AddAcl( child.Value, {PermissionPK{10}, _resourcePK, Read, None} );
		ASSERT_EQ( rights(*auth), Read );
		auth->PurgeGroup( child );
		ASSERT_EQ( auth->Acl().count(IdentityPK{child}), 0u );
		ASSERT_FALSE( auth->Groups().find(parent)->second.Members.contains(IdentityPK{child}) );
		ASSERT_EQ( rights(*auth), None );//sweeping must not disturb the revocation from #1.
	}

	TEST( AuthorizeTests, PurgeRoleSweepsReferences ){
		auto auth = createAuthorizer();
		const RolePK parent{ 70 }, child{ 71 };
		auth->Roles().try_emplace( child, Role{child,false} ).first->second.Members.emplace( PermissionRole{PermissionPK{10}} );
		auth->Roles().try_emplace( parent, Role{parent,false} ).first->second.Members.emplace( PermissionRole{child} );
		auth->Permissions().emplace( PermissionPK{10}, Permission{PermissionPK{10}, _resourcePK, Read, None} );
		auth->AddAcl( _user.Value, child );
		ASSERT_EQ( rights(*auth), Read );
		auth->PurgeRole( child );
		ASSERT_EQ( auth->Acl().count(IdentityPK{_user}), 0u );//the acl row named the purged role - swept by value, not by key.
		ASSERT_FALSE( auth->Roles().find(parent)->second.Members.contains(PermissionRole{child}) );
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, SystemExecuterConsistent ){
		auto auth = createAuthorizer();
		const UserPK system{ UserPK::System };
		ASSERT_EQ( auth->Rights(_schema, _slug, system), All );//all three entry points must agree that System is all-access.
		EXPECT_NO_THROW( auth->Test(_schema, _slug, All, system) );
		EXPECT_NO_THROW( auth->TestAdminLocal(_schema, _slug, "", system) );
		EXPECT_NO_THROW( auth->TestUser(system) );

		const UserPK unknown{ 999 };//...and that an unknown non-System user is not.
		ASSERT_EQ( auth->Rights(_schema, _slug, unknown), None );
		EXPECT_THROW( auth->Test(_schema, _slug, Read, unknown), Exception );
		EXPECT_THROW( auth->TestAdminLocal(_schema, _slug, "", unknown), Exception );
	}

	//access-refactor A4:  Test, TestAdmin, TestUser and Rights share one lookup, so each state answers alike through all four -
	//Unauthorized only for who the user is, Forbidden for what they may do.
	Ω status( function<void()> f )ι->EHttpStatus{
		try{
			f();
		}
		catch( const Exception& e ){
			return e.HttpStatus();
		}
		return EHttpStatus::None;
	}
	TEST( AuthorizeTests, EntryPointsAgree ){
		auto auth = createAuthorizer();
		let test = [&]( UserPK user ){ return status( [&]{ auth->Test(_schema, _slug, Read, user); } ); };
		let testAdmin = [&]( UserPK user ){ return status( [&]{ auth->TestAdminLocal(_schema, _slug, "", user); } ); };
		let testUser = [&]( UserPK user ){ return status( [&]{ auth->TestUser(user); } ); };

		const UserPK unknown{ 999 };
		EXPECT_EQ( auth->Rights(_schema, _slug, unknown), None );
		EXPECT_EQ( test(unknown), EHttpStatus::Unauthorized );
		EXPECT_EQ( testAdmin(unknown), EHttpStatus::Unauthorized );
		EXPECT_EQ( testUser(unknown), EHttpStatus::Unauthorized );

		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read | Administer, None} );
		EXPECT_EQ( rights(*auth), Read | Administer );
		EXPECT_EQ( test(_user), EHttpStatus::None );
		EXPECT_EQ( testAdmin(_user), EHttpStatus::None );
		EXPECT_EQ( testUser(_user), EHttpStatus::None );

		auth->UpdatePermission( PermissionPK{10}, {}, Administer );
		EXPECT_EQ( rights(*auth), Read );
		EXPECT_EQ( test(_user), EHttpStatus::None );
		EXPECT_EQ( testAdmin(_user), EHttpStatus::Forbidden );

		auth->DeleteUser( _user );
		EXPECT_EQ( rights(*auth), None );
		EXPECT_EQ( test(_user), EHttpStatus::Forbidden );
		EXPECT_EQ( testAdmin(_user), EHttpStatus::Forbidden );
		EXPECT_EQ( testUser(_user), EHttpStatus::Forbidden );
	}

	//todo.md §12: with no remote registered for the schema, the schema overload returns a pre-completed awaitable any coroutine
	//can co_await - the denial arrives at the co_await, not at the call. VoidTask return: the awaitable dictates no task type.
	Ω testAdminAwait( TestAuthorize& auth, UserPK user, bool& threw, bool& completed )->VoidTask{
		try{
			auto check = auth.TestAdminGrant( _schema, _slug, "", user );
			co_await *check;
			threw = false;
		}
		catch( Exception& ){ threw = true; }
		completed = true;
	}
	TEST( AuthorizeTests, TestAdminAwaitable ){
		auto auth = createAuthorizer();
		bool threw{}, completed{};
		testAdminAwait( *auth, UserPK{UserPK::System}, threw, completed );
		ASSERT_TRUE( completed );//pre-completed awaitable, so the coroutine runs synchronously to the end.
		EXPECT_FALSE( threw ) << "System must pass the admin check";
		completed = false;
		testAdminAwait( *auth, UserPK{999}, threw, completed );
		ASSERT_TRUE( completed );
		EXPECT_TRUE( threw ) << "an unknown user must fail the admin check through the awaitable";
	}

	//appserver-review3 #13:  the flat rule behind the admin check when no OpcServer answers for the schema - the (schema,slug,
	//criteria) row when it is active, else the slug's root, which an unmapped criteria inherits as an unmapped node does in
	//OpcAuthorize::UserRights;  neither active is "not enabled", a pass.
	TEST( AuthorizeTests, TestAdminLocalBySchemaSlugCriteria ){
		auto auth = createAuthorizer();
		constexpr ResourcePK criteriaPK{ 2 };
		const string criteria{ "ns=4;i=1" };
		auth->CreateResource( Resource{criteriaPK, jobject{{"schemaName",_schema},{"slug",_slug},{"criteria",criteria}}} );
		auth->AddResource( criteriaPK, _schema, _slug, criteria );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Administer, None} );//admin of the root only.

		EXPECT_NO_THROW( auth->TestAdminLocal(_schema, _slug, "", _user) );
		EXPECT_NO_THROW( auth->TestAdminLocal(_schema, _slug, "ns=4;i=2", _user) ) << "an unmapped criteria inherits the root";
		EXPECT_THROW( auth->TestAdminLocal(_schema, _slug, criteria, _user), Exception ) << "a mapped criteria is its own resource - root admin holds nothing over it";
		EXPECT_NO_THROW( auth->TestAdminLocal(_schema, _slug, criteria, UserPK{UserPK::System}) );
		EXPECT_THROW( auth->TestAdminLocal(_schema, _slug, "", UserPK{999}), Exception ) << "unknown user";
		EXPECT_NO_THROW( auth->TestAdminLocal(_schema, "notEnabled", "x", UserPK{999}) ) << "no active root - not enabled, as Test";
		EXPECT_NO_THROW( auth->TestAdminLocal("other", _slug, "", UserPK{999}) ) << "the schema is part of the key";

		auth->UpdateResourceDeleted( criteriaPK, _schema, jobject{{"id",criteriaPK.Value}}, false );
		EXPECT_NO_THROW( auth->TestAdminLocal(_schema, _slug, criteria, _user) ) << "a deleted criteria row falls back to the root";
	}

	//access-review4 #32:  a node's row holds under an open root (OpcAuthorize), and with no OpcServer connected the flat rule passed
	//everyone on it, and on a node below it.  Any other criteria row is inert there, as Test reads it.
	TEST( AuthorizeTests, TestAdminLocalOfANodeUnderAnOpenRoot ){
		auto auth = createAuthorizer();
		const string opc{ "opc.a" }, nodeIds{ "nodeIds" }, branch{ "ns=4;i=1" }, other{ "ns=4;i=2" };
		constexpr ResourcePK rootPK{ 2 }, branchPK{ 3 };
		let create = [&]( ResourcePK pk, str schema, str slug, str criteria={} ){ auth->CreateResource( Resource{pk, jobject{{"schemaName",schema},{"slug",slug},{"criteria",criteria}}} ); };
		let testAdmin = [&]( str criteria, UserPK user=_user ){ return status( [&]{ auth->TestAdminLocal(opc, nodeIds, criteria, user); } ); };
		let setDeleted = [&]( ResourcePK pk, bool deleted ){ auth->UpdateResourceDeleted( pk, opc, jobject{{"id",pk.Value}}, !deleted ); };
		create( rootPK, opc, nodeIds );
		setDeleted( rootPK, true );
		EXPECT_FALSE( testAdmin(branch) ) << "no node has a live row:  open, as its server would leave it";

		create( branchPK, opc, nodeIds, branch );
		EXPECT_EQ( testAdmin(branch), EHttpStatus::Forbidden );
		EXPECT_EQ( testAdmin(other), EHttpStatus::Forbidden ) << "it may be below the branch, which its server alone knows";
		EXPECT_FALSE( testAdmin({}) ) << "the root's own row, unenforced";
		for( let& criteria : {branch, other} )
			EXPECT_FALSE( testAdmin(criteria, UserPK{UserPK::System}) );
		auth->AddAcl( _user.Value, {PermissionPK{10}, branchPK, Administer, None} );
		EXPECT_FALSE( testAdmin(branch) ) << "the branch's administrator";
		EXPECT_EQ( testAdmin(other), EHttpStatus::Forbidden );

		setDeleted( rootPK, false );
		EXPECT_EQ( testAdmin(other), EHttpStatus::Forbidden ) << "an enforced root is the unmapped node's";
		auth->AddAcl( _user.Value, {PermissionPK{11}, rootPK, Administer, None} );
		EXPECT_FALSE( testAdmin(other) );
		setDeleted( rootPK, true );
		setDeleted( branchPK, true );
		for( let& criteria : {branch, other} )
			EXPECT_FALSE( testAdmin(criteria) ) << "no live row again";

		create( ResourcePK{4}, "gateway", "histGroups", "guid" );
		for( let criteria : {"guid", "guid2"} )
			EXPECT_NO_THROW( auth->TestAdminLocal("gateway", "histGroups", criteria, _user) ) << "nothing enforces a group's row under an open root, nor administers it";
	}

	//Historian 5a (#222):  Test with a criteria - a hist group by its id (spec *Authorization*) - resolves as TestAdminLocal does:
	//the (schema, slug, criteria) row when active, else the slug's root, which an unmapped criteria inherits;  neither = not
	//enforced.  The web's rights and the gateway's gates keep the criteria-less overload.
	TEST( AuthorizeTests, TestBySchemaSlugCriteria ){
		auto auth = createAuthorizer();
		constexpr ResourcePK criteriaPK{ 2 };
		const string criteria{ "7" };
		auth->CreateResource( Resource{criteriaPK, jobject{{"schemaName",_schema},{"slug",_slug},{"criteria",criteria}}} );
		auth->AddResource( criteriaPK, _schema, _slug, criteria );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );//Read on the root only.

		EXPECT_NO_THROW( auth->Test(_schema, _slug, "", Read, _user) ) << "the root, as the criteria-less overload";
		EXPECT_NO_THROW( auth->Test(_schema, _slug, "8", Read, _user) ) << "an unmapped criteria inherits the root";
		EXPECT_EQ( status([&]{ auth->Test(_schema, _slug, criteria, Read, _user); }), EHttpStatus::Forbidden ) << "a mapped criteria is its own resource - the root's grant holds nothing over it";
		EXPECT_NO_THROW( auth->Test(_schema, _slug, criteria, Read, UserPK{UserPK::System}) );
		EXPECT_EQ( status([&]{ auth->Test(_schema, _slug, "8", Read, UserPK{999}); }), EHttpStatus::Unauthorized ) << "unknown user";
		EXPECT_NO_THROW( auth->Test(_schema, "notEnabled", "7", Read, UserPK{999}) ) << "no active root - not enforced, as Test";

		auth->AddAcl( _user.Value, {PermissionPK{11}, criteriaPK, Update, Read} );//the group's own row:  Update granted, Read denied.
		EXPECT_NO_THROW( auth->Test(_schema, _slug, criteria, Update, _user) );
		EXPECT_EQ( status([&]{ auth->Test(_schema, _slug, criteria, Read, _user); }), EHttpStatus::Forbidden ) << "denied on the row, whatever the root grants";
		EXPECT_EQ( status([&]{ auth->Test(_schema, _slug, "", Update, _user); }), EHttpStatus::Forbidden ) << "the row's grant does not reach the root";

		auth->UpdateResourceDeleted( criteriaPK, _schema, jobject{{"id",criteriaPK.Value}}, false );
		EXPECT_NO_THROW( auth->Test(_schema, _slug, criteria, Read, _user) ) << "a deleted criteria row falls back to the root";
	}

	//The gateway's served nodes (servers spec *Sessions and rights*):  ScopedRights resolves as Test's criteria overload does, and says
	//whether the row it answered from is enforced, which CheckEnforced requires of an edit.
	TEST( AuthorizeTests, ScopedRightsByCriteria ){
		auto auth = createAuthorizer();
		constexpr ResourcePK criteriaPK{ 2 };
		const string criteria{ "7" };
		auth->CreateResource( Resource{criteriaPK, jobject{{"schemaName",_schema},{"slug",_slug},{"criteria",criteria}}} );
		auth->AddResource( criteriaPK, _schema, _slug, criteria );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Read, None} );//Read on the root only.
		using Scope = Authorize::ScopeRights;
		let scoped = [&]( const string& slug, const string& c, UserPK user=_user ){ return auth->ScopedRights( _schema, slug, c, user ); };

		EXPECT_EQ( scoped(_slug, "8"), (Scope{Read, true}) ) << "an unmapped criteria inherits the root";
		EXPECT_EQ( scoped(_slug, criteria), (Scope{None, true}) ) << "a mapped criteria is its own resource - the root's grant holds nothing over it";
		EXPECT_EQ( scoped("notEnabled", criteria), (Scope{All, false}) ) << "no active root:  open, as Test, but nothing enforces it";
		EXPECT_EQ( scoped("notEnabled", criteria, UserPK{UserPK::System}), (Scope{All, true}) ) << "the system user passes, as CheckEnforced";

		auth->AddAcl( _user.Value, {PermissionPK{11}, criteriaPK, Update, Read} );//the group's own row:  Update granted, Read denied.
		EXPECT_EQ( scoped(_slug, criteria), (Scope{Update, true}) ) << "the row's grant, its denial out";
		auth->UpdateResourceDeleted( criteriaPK, _schema, jobject{{"id",criteriaPK.Value}}, false );
		EXPECT_EQ( scoped(_slug, criteria), (Scope{Read, true}) ) << "a deleted criteria row falls back to the root";
	}

	//access-refactor A2:  a delete unindexes its own row and nothing else, as a restart would load the cache.  The root still
	//disables its slug (FindActiveResourcePKLocked), but deleting it used to erase the slug's criteria rows too, so restoring it
	//left them unenforced until a restart;  and a deleted criteria row stayed indexed.
	TEST( AuthorizeTests, DeleteUnindexesItsRowOnly ){
		auto auth = createAuthorizer();
		constexpr ResourcePK criteriaPK{ 2 };
		const string criteria{ "ns=4;i=1" };
		auth->CreateResource( Resource{criteriaPK, jobject{{"schemaName",_schema},{"slug",_slug},{"criteria",criteria}}} );
		ASSERT_EQ( auth->FindActiveResourcePK(_schema, _slug, criteria), criteriaPK );

		auth->UpdateResourceDeleted( _resourcePK, _schema, jobject{{"id",_resourcePK.Value}}, false );
		EXPECT_FALSE( auth->FindActiveResourcePK(_schema, _slug, criteria) ) << "a deleted root disables its slug";
		auth->UpdateResourceDeleted( _resourcePK, _schema, jobject{{"id",_resourcePK.Value}}, true );
		EXPECT_EQ( auth->FindActiveResourcePK(_schema, _slug, criteria), criteriaPK ) << "restoring the root brings its criteria rows back";

		auth->UpdateResourceDeleted( criteriaPK, _schema, jobject{{"id",criteriaPK.Value}}, false );
		EXPECT_FALSE( auth->FindActiveResourcePK(_schema, _slug, criteria) ) << "a deleted criteria row is unindexed";
		EXPECT_EQ( auth->FindActiveResourcePK(_schema, _slug, ""), _resourcePK ) << "and only that row";
		auth->UpdateResourceDeleted( criteriaPK, _schema, jobject{{"id",criteriaPK.Value}}, true );
		EXPECT_EQ( auth->FindActiveResourcePK(_schema, _slug, criteria), criteriaPK );
	}

	//#364:  the hub holds two `sessions` - the app schema's and the gateway's - and the gate that asked by slug alone answered with
	//whichever row had the lower pk.  By (schema, slug), each row answers for its own schema only.
	TEST( AuthorizeTests, ASlugAnswersForItsOwnSchema ){
		auto auth = createAuthorizer();//_schema's row, pk 1:  enforced, nothing granted on it.
		constexpr ResourcePK appPK{ 2 };
		const string app{ "app" };
		auth->CreateResource( Resource{appPK, jobject{{"schemaName",app},{"slug",_slug}}} );
		auth->AddAcl( _user.Value, {PermissionPK{10}, appPK, Read | Administer, None} );
		EXPECT_NO_THROW( auth->Test(app, _slug, Read, _user) );
		EXPECT_NO_THROW( auth->TestAdminLocal(app, _slug, "", _user) ) << "the lower pk is another schema's";
		EXPECT_EQ( status([&]{ auth->Test(_schema, _slug, Read, _user); }), EHttpStatus::Forbidden ) << "and app's grant does not reach it";
		auth->UpdateResourceDeleted( appPK, app, jobject{{"id",appPK.Value}}, false );
		EXPECT_NO_THROW( auth->Test(app, _slug, Read, UserPK{999}) ) << "app's unenforced - another schema's enforced row does not gate it";
	}

	//#364:  resource purges are subscribed (AccessListener).  Left cached as deleted, a purged row was what a by-slug lookup could
	//reach first, and one purged while enforced kept its slug enforced and its grants counted until a restart.  A purge takes
	//what access_resource_purge takes:  the permissions on the row, and the acl rows and role members naming them.
	TEST( AuthorizeTests, PurgeResourceSweepsItsGrants ){
		auto auth = createAuthorizer();
		constexpr ResourcePK otherPK{ 2 };
		auth->CreateResource( Resource{otherPK, jobject{{"schemaName",_schema},{"slug","gadgets"}}} );
		const RolePK role{ 70 };
		auth->Permissions().emplace( PermissionPK{11}, Permission{PermissionPK{11}, _resourcePK, Read, None} );
		auth->Permissions().emplace( PermissionPK{12}, Permission{PermissionPK{12}, otherPK, Read, None} );
		auto& members = auth->Roles().try_emplace( role, Role{role,false} ).first->second.Members;
		members.emplace( PermissionPK{11} );
		members.emplace( PermissionPK{12} );
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Update, None} );
		auth->AddAcl( _user.Value, role );
		ASSERT_EQ( rights(*auth), Read | Update );
		ASSERT_EQ( auth->Rights(_schema, "gadgets", _user), Read );

		auth->PurgeResource( _resourcePK );
		EXPECT_FALSE( auth->FindResource(_resourcePK) );
		EXPECT_FALSE( auth->FindActiveResourcePK(_schema, _slug, "") ) << "no longer enforced";
		EXPECT_EQ( rights(*auth), All ) << "not enforced, as a slug nothing declares";
		EXPECT_FALSE( auth->Permissions().contains(PermissionPK{10}) || auth->Permissions().contains(PermissionPK{11}) );
		EXPECT_EQ( auth->Acl().count(IdentityPK{_user}), 1u ) << "the direct grant went, the role assignment stays";
		let& kept = auth->Roles().find( role )->second.Members;
		EXPECT_TRUE( kept.size()==1 && kept.contains(PermissionRole{PermissionPK{12}}) ) << "the role keeps only its grant on the other row";
		EXPECT_EQ( auth->Rights(_schema, "gadgets", _user), Read );

		//review #8:  the users' rights on the row go without a Recalc - a pk sqlite reuses must not find them.
		auth->CreateResource( Resource{_resourcePK, jobject{{"schemaName",_schema},{"slug","reused"}}} );
		EXPECT_EQ( auth->Rights(_schema, "reused", _user), None ) << "nothing granted on the reused pk";
		auth->PurgeResource( _resourcePK );

		auth->CreateResource( Resource{ResourcePK{3}, jobject{{"schemaName",_schema},{"slug",_slug}}} );//the key again, enforced
		EXPECT_EQ( auth->FindActiveResourcePK(_schema, _slug, ""), ResourcePK{3} );
		EXPECT_EQ( status([&]{ auth->Test(_schema, _slug, Read, _user); }), EHttpStatus::Forbidden ) << "the new row, which grants nothing, answers";
	}
	//364-sessions-resource review #3:  a grant naming a slug and no schema (RoleAwait's key resolution) - the hub carries `sessions` in
	//two app schemas, and the first by pk answered.  An app schema still wins over the opc ones, unenforced or not.
	TEST( AuthorizeTests, GetSchemaOfABareSlug ){
		auto auth = createAuthorizer();
		let create = [&]( ResourcePK pk, str schema, str slug, bool deleted=false ){
			jobject j{ {"schemaName",schema}, {"slug",slug} };
			if( deleted )
				j["deleted"] = ToIsoString( DB::DBClock::now() );
			auth->CreateResource( Resource{pk, j} );
		};
		create( ResourcePK{2}, "opc.a", "nodeIds" );
		EXPECT_EQ( auth->GetSchema("nodeIds", SRCE_CUR), "opc.a" ) << "the one opc schema";
		create( ResourcePK{3}, "opc.b", "nodeIds" );
		EXPECT_THROW( auth->GetSchema("nodeIds", SRCE_CUR), Exception ) << "two live opc schemas";
		create( ResourcePK{4}, "opc.a", "logs" );
		create( ResourcePK{5}, "app", "logs", true );
		EXPECT_EQ( auth->GetSchema("logs", SRCE_CUR), "app" ) << "an app schema wins over an opc one, unenforced too";
		EXPECT_EQ( auth->GetSchema(_slug, SRCE_CUR), _schema );
		create( ResourcePK{6}, "app", _slug );
		EXPECT_THROW( auth->GetSchema(_slug, SRCE_CUR), Exception ) << "two app schemas - app/sessions beside gateway/sessions";
		EXPECT_THROW( auth->GetSchema("unknown", SRCE_CUR), Exception );
	}
	//364-sessions-resource review #1:  a pk AddResource indexed without caching its row - RoleAwait's resourceRow, for a live row the
	//cache never saw - was left indexed by a purge that looked for the row first:  enforced, with nothing granted on it, until a restart.
	TEST( AuthorizeTests, PurgeResourceUnindexesAnUncachedRow ){
		auto auth = createAuthorizer();
		constexpr ResourcePK indexedPK{ 2 };
		auth->AddResource( indexedPK, _schema, "gadgets", {} );
		auth->Permissions().emplace( PermissionPK{10}, Permission{PermissionPK{10}, indexedPK, Read, None} );
		auth->Acl().emplace( IdentityPK{_user}, PermissionRole{PermissionPK{10}} );
		ASSERT_FALSE( auth->FindResource(indexedPK) ) << "indexed, not cached";
		ASSERT_EQ( auth->FindActiveResourcePK(_schema, "gadgets", ""), indexedPK );
		ASSERT_EQ( status([&]{ auth->Test(_schema, "gadgets", Read, UserPK{999}); }), EHttpStatus::Unauthorized ) << "enforced";

		auth->PurgeResource( indexedPK );
		EXPECT_FALSE( auth->FindActiveResourcePK(_schema, "gadgets", "") ) << "unindexed by its pk";
		EXPECT_NO_THROW( auth->Test(_schema, "gadgets", Read, UserPK{999}) );
		EXPECT_FALSE( auth->Permissions().contains(PermissionPK{10}) );
		EXPECT_EQ( auth->Acl().count(IdentityPK{_user}), 0u );
		EXPECT_EQ( auth->FindActiveResourcePK(_schema, _slug, ""), _resourcePK ) << "and nothing else";
	}

	//The gate on standing in for a schema (AddAdminAuthorizer):  Administer on every active criteria-less resource of the
	//schema.  A schema with no active root is not enforced - see Authorize.h;  appserver-review3 #4 wanted that to be a
	//denial and was rejected, so the no-op is asserted here rather than left to drift.
	TEST( AuthorizeTests, TestSchemaAdmin ){
		auto auth = createAuthorizer();
		EXPECT_NO_THROW( auth->TestSchemaAdmin("unknown", _user) ) << "no active root - nothing to enforce, as Test does";
		EXPECT_THROW( auth->TestSchemaAdmin(_schema, _user), Exception ) << "no rights yet";
		auth->AddAcl( _user.Value, {PermissionPK{10}, _resourcePK, Administer, None} );
		EXPECT_NO_THROW( auth->TestSchemaAdmin(_schema, _user) );
		EXPECT_NO_THROW( auth->TestSchemaAdmin(_schema, UserPK{UserPK::System}) );
		constexpr ResourcePK otherPK{ 3 };
		auth->CreateResource( Resource{otherPK, jobject{{"schemaName",_schema},{"slug","gadgets"}}} );
		auth->AddResource( otherPK, _schema, "gadgets", {} );
		EXPECT_THROW( auth->TestSchemaAdmin(_schema, _user), Exception ) << "every active root, not just one";
		auth->UpdateResourceDeleted( otherPK, _schema, jobject{{"id",otherPK.Value}}, false );
		EXPECT_NO_THROW( auth->TestSchemaAdmin(_schema, _user) ) << "a disabled root is not enforced";
	}

	struct StubAdminAcl final : IAdminAcl{
		α TestAdmin( str, str, UserPK, SL sl )ι->up<AnyVoidAwait> override{ ++Calls; return mu<AnyCompletedAwait>( up<Exception>{}, sl ); }
		uint Calls{};
	};
	//and the routing:  a registered IAdminAcl answers while its registrant administers the schema;  stripped, the local rule does.
	TEST( AuthorizeTests, TestAdminRoutesToTheRegistrantWhileItAdministersTheSchema ){
		auto auth = createAuthorizer();
		const UserPK registrant{ 101 };
		auth->CreateUser( registrant, "registrant" );
		auth->AddAcl( registrant.Value, {PermissionPK{11}, _resourcePK, Administer, None} );
		auto stub = ms<StubAdminAcl>();
		auth->AddAdminAuthorizer( _schema, stub, registrant );
		bool threw{}, completed{};
		testAdminAwait( *auth, UserPK{999}, threw, completed );//unknown to the local rule; the stub passes everyone.
		ASSERT_TRUE( completed );
		EXPECT_FALSE( threw ) << "the registered authorizer answers";
		EXPECT_EQ( stub->Calls, 1u );
		auth->RemoveAcl( registrant.Value, PermissionRole{PermissionPK{11}} );
		completed = false;
		testAdminAwait( *auth, UserPK{999}, threw, completed );
		ASSERT_TRUE( completed );
		EXPECT_TRUE( threw ) << "a registrant without the schema's Administer is not consulted - the local rule denies the unknown user";
		EXPECT_EQ( stub->Calls, 1u );
		auth->RemoveAdminAuthorizer( stub );
	}

	//access-review3 #29:  the fallback called std::to_string( userPK ), which bound PK's then-implicit operator bool and printed "1"
	//for every unknown id - the one identifier the "User not found" response carries.  PK's conversion is explicit now, too.
	TEST( AuthorizeTests, UserNameFallbackPrintsThePk ){
		auto auth = createAuthorizer();
		EXPECT_EQ( "4242", auth->UserName(UserPK{4242}) ); //not in Users - the numeric fallback.
		EXPECT_EQ( "0", auth->UserName(UserPK{0}) );
		auth->CreateUser( UserPK{4243}, "" ); //a userCreated event that carried no name - an AppServer older than #198 sends only the id.
		EXPECT_EQ( "4243", auth->UserName(UserPK{4243}) ) << "a cached user with no name answered with an empty one";
		auth->RenameUser( UserPK{4243}, "named" );
		EXPECT_EQ( "named", auth->UserName(UserPK{4243}) );
	}
	//#198:  history edits store UserName, so a user created or renamed after the snapshot has to answer with its current name.
	TEST( AuthorizeTests, UserNameFollowsCreateAndRename ){
		auto auth = createAuthorizer();
		EXPECT_EQ( "user", auth->UserName(_user) );
		auth->RenameUser( _user, "renamed" );
		EXPECT_EQ( "renamed", auth->UserName(_user) );
		auth->RenameUser( UserPK{4242}, "nobody" );
		EXPECT_EQ( "4242", auth->UserName(UserPK{4242}) ) << "a rename of an uncached user created it";
	}
	//authorize-names review #4:  CreateUser emplaced, so a userCreated event for a pk the cache still held kept the name it had.
	//sqlite reuses a purged pk, and a purge the cache never saw leaves the purged user's entry - the next user to get that pk
	//would have had its history edits stored under the purged user's name.
	TEST( AuthorizeTests, CreateUserNamesAPkTheCacheStillHolds ){
		auto auth = createAuthorizer();
		auth->CreateUser( _user, "the pk's next user" );
		EXPECT_EQ( "the pk's next user", auth->UserName(_user) );
	}

	TEST( AuthorizeTests, FindResourceBySchemaSlug ){
		auto auth = createAuthorizer();
		let found = auth->FindResource( Resource{jobject{{"schemaName",_schema},{"slug",_slug}}} );//no pk - resolve from schema/slug.
		static_assert( std::is_same_v<decltype(found), const optional<Resource>> ); //access-review3 #19: a copy, not a pointer into Resources that outlives the lock.
		ASSERT_TRUE( found );
		ASSERT_EQ( found->PK, _resourcePK );
		EXPECT_FALSE( auth->FindResource(Resource{ResourcePK{99}, {}}) ); //unknown pk, no schema/slug to fall back on.
		ASSERT_TRUE( auth->FindResource(_resourcePK) );
		EXPECT_EQ( auth->FindResource(_resourcePK)->Slug, _slug );
		EXPECT_FALSE( auth->FindResource(ResourcePK{99}) );
	}

	TEST( AuthorizeTests, GroupCycleGuards ){
		auto auth = createAuthorizer();
		const GroupPK a{ 300 }, b{ 301 };//cycle in existing data - bypasses TestAddGroupMember.
		auth->Groups().try_emplace( a, Group{a,false} ).first->second.Members.emplace( IdentityPK{b} );
		auto& groupB = auth->Groups().try_emplace( b, Group{b,false} ).first->second;
		groupB.Members.emplace( IdentityPK{a} );
		groupB.Members.emplace( IdentityPK{_user} );
		EXPECT_NO_THROW( auth->TestAddGroupMember( GroupPK{999}, {a.Value} ) );//IsChild traverses the cycle.
		auth->AddAcl( a.Value, {PermissionPK{10}, _resourcePK, Read, None} );//RecursiveUsers+AddPermission traverse the cycle.
		ASSERT_EQ( rights(*auth), Read );
		auth->DeleteGroup( a );
		ASSERT_EQ( rights(*auth), None );
	}

	TEST( AuthorizeTests, RoleCycleGuards ){
		auto auth = createAuthorizer();
		const RolePK r1{ 50 }, r2{ 51 };//cycle in existing data - bypasses TestAddRoleMember.
		auth->Roles().try_emplace( r1, Role{r1,false} ).first->second.Members.emplace( PermissionRole{r2} );
		auto& role2 = auth->Roles().try_emplace( r2, Role{r2,false} ).first->second;
		role2.Members.emplace( PermissionRole{r1} );
		role2.Members.emplace( PermissionRole{PermissionPK{10}} );
		auth->Permissions().emplace( PermissionPK{10}, Permission{PermissionPK{10}, _resourcePK, Read, None} );
		EXPECT_NO_THROW( auth->TestAddRoleMember( RolePK{52}, r1 ) );//isChild traverses the cycle.
		auth->AddAcl( _user.Value, r1 );//role walk traverses the cycle to reach permission 10.
		ASSERT_EQ( rights(*auth), Read );
	}
}