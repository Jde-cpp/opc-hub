//GHSA-g354-grf2-r8vh:  the tables that define rights - identities, providers, permissions, permissionRights, roleMembers,
//rights, seeds - declare ops:["None"], and resources declared Delete alone.  Table::Authorize tested only the rights a table
//declares, so a generic create/update/delete/purge on them was refused to no one - the unauthenticated UserPK{0} included -
//and ResourceLoadAwait makes no resource row for an undeclared op, so enforcing every resource could not close it.  Such a
//write is the system's alone now (IAcl::TestSystem), a read outside the ops any known user's (IAcl::TestUser), and an
//extension's purge still covers the row it extends.  A few have callers that are not the system and take an admin check instead (AdminWriteAwait.h):
//updatePermissionRight, resources' create/update and providers' create/purge.
#include "gtest/gtest.h"
#include <jde/access/AccessException.h>
#include <jde/access/Authorize.h>
#include "globals.h"

#define let const auto

namespace Jde::Access::Tests{
	struct UndeclaredWriteTests : ::testing::Test{
		Ω SetUpTestCase()->void{ _intruder = UserPK{ GetId(Tests::Get("user", "ghsa-g354-intruder", GetRoot())) }; }
		Ω TearDownTestCase()->void{ PurgeUser( _intruder, GetRoot() ); }
		//Refused by the gate and nothing else:  every generic op authorizes before it reads its args, and a parse or data failure
		//answers 400/500, so the status is what tells a refusal from a mutation that merely failed.
		Ω expectRefused( str ql, UserPK executer, EHttpStatus status )->void{
			try{
				QL().QuerySync<jvalue>( ql, {}, executer );
				ADD_FAILURE() << "accepted for executer " << executer.Value << ": " << ql;
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), status ) << ql << " - " << e.what();
			}
		}
		static UserPK _intruder;
	};
	UserPK UndeclaredWriteTests::_intruder{};

	//One write of each generic kind per table, as a client would send it.  The anonymous caller is unknown (401), the intruder a
	//user with no grant on anything (403) - the advisory's two callers.
	TEST_F( UndeclaredWriteTests, AnonymousAndNonAdminAreRefused ){
		//no row has these keys, bar the intruder's own:  a gate that regressed changes nothing in the shared db (review #10).
		let id = _intruder.Value;
		constexpr uint missing{ 4'000'000'000 };
		constexpr uint missingRight{ 3 };//rights ids are single bits.
		const vector<string> writes{
			"mutation createIdentity( name:\"ghsa-g354\", slug:\"ghsa-g354\" )",
			Ƒ( "mutation updateIdentity( id:{}, description:\"ghsa-g354\" )", id ),
			Ƒ( "mutation deleteIdentity( id:{} )", id ),
			Ƒ( "mutation purgeIdentity( id:{} )", id ),
			Ƒ( "mutation updateProvider( id:{}, slug:\"ghsa-g354\" )", missing ),
			Ƒ( "mutation deleteProvider( id:{} )", missing ),
			"mutation createPermission( isRole:false )",
			Ƒ( "mutation updatePermission( id:{}, isRole:true )", missing ),
			Ƒ( "mutation purgePermission( id:{} )", missing ),
			Ƒ( "mutation createPermissionRight( permissionId:{0}, resourceId:{0}, allowed:255, denied:0 )", missing ),
			Ƒ( "mutation purgePermissionRight( id:{} )", missing ),
			Ƒ( "mutation createRoleMember( roleId:{0}, memberId:{0} )", missing ),
			Ƒ( "mutation addRoleMember( id:{0}, memberId:[{0}] )", missing ),
			Ƒ( "mutation removeRoleMember( id:{0}, memberId:[{0}] )", missing ),
			Ƒ( "mutation purgeRoleMember( id:{} )", missing ),
			"mutation createRights( id:8, name:\"ghsa-g354\" )",//Delete's id:  a regressed insert is a duplicate.
			Ƒ( "mutation updateRights( id:{}, name:\"ghsa-g354\" )", missingRight ),
			Ƒ( "mutation purgeRights( id:{} )", missingRight ),
			"mutation createSeeds( name:\"ghsa-g354\", contentHash:\"0\", applied:\"2026-10-09T00:00:00Z\" )",//plural, as rights:  Names::IsPlural reads the -ed of `seed` as a plural, so the singular resolves no table.
			"mutation updateSeeds( name:\"ghsa-g354\", contentHash:\"0\" )",
			Ƒ( "mutation purgeResource( id:{} )", missing )//create/update: ResourceWritesNeedTheSchemasAdmin.  Providers' create/purge: ProviderWritesNeedTheUsersAdmin.
		};
		for( let& ql : writes ){
			expectRefused( ql, UserPK{}, EHttpStatus::Unauthorized );
			expectRefused( ql, _intruder, EHttpStatus::Forbidden );
		}
		//and no insert landed.
		let root = GetRoot();
		EXPECT_TRUE( QL().QuerySync("identity( slug:\"ghsa-g354\" ){ id }", {}, root).empty() );
		EXPECT_TRUE( QL().QuerySync("provider( name:\"ghsa-g354\" ){ id }", {}, root).empty() );
		EXPECT_TRUE( QL().QuerySync<jarray>("seeds( name:\"ghsa-g354\" ){ name }", {}, root).empty() );
	}

	//access-review4 #6:  a request of several mutations captures its refusal and rethrows it once rolled back, which copies it on
	//Windows alone:  there an AccessException's copy shared the original's buffers, and the process crashed.
	TEST_F( UndeclaredWriteTests, ARefusalOfSeveralIsRefusedAsOneIs ){
		const string ql{ "mutation{ createPermission( isRole:false ) createPermission( isRole:false ) }" };
		expectRefused( ql, UserPK{}, EHttpStatus::Unauthorized );
		expectRefused( ql, _intruder, EHttpStatus::Forbidden );
		EXPECT_THROW( QL().QuerySync<jvalue>(ql, {}, _intruder), Access::AccessException ) << "its type kept";
	}

	//updatePermissionRight is the Permissions tab's save, so it is not the system's alone:  Server::CustomMutation routes it
	//through an Administer check on the grant's resource - the right that drops the grant - before the stock update runs.
	TEST_F( UndeclaredWriteTests, UpdatePermissionRightNeedsAdministerOnItsResource ){
		let root = GetRoot();
		const string resource{ "groups" };
		RestoreResource( resource, root );//enforced, so the check is live.
		const UserPK holder{ GetId(GetUser("ghsa-g354-holder", root)) };
		let permissionPK = CreateAcl( holder, ERights::Read, ERights::None, resource, root );
		let update = Ƒ( "mutation updatePermissionRight( id:{}, allowed:255 )", permissionPK.Value );
		expectRefused( update, UserPK{}, EHttpStatus::Unauthorized );
		expectRefused( update, _intruder, EHttpStatus::Forbidden );
		EXPECT_EQ( Authorizer()->Rights("access", resource, holder), ERights::Read ) << "a refused update changed nothing";
		//not even an admin moves a grant:  the check covered `groups` only (review #1).
		let resourceOf = [&]{ return Json::AsNumber<ResourcePK::Type>( Json::AsObject(QL().QuerySync<jarray>(Ƒ("permissionRights( id:{} ){{ resource{{ id }} }}", permissionPK.Value), {}, root).at(0)), "resource/id" ); };
		let groupsPK = resourceOf();
		let users = GetId( SelectResource("users", root, true) );
		expectRefused( Ƒ("mutation updatePermissionRight( id:{}, resourceId:{}, allowed:255 )", permissionPK.Value, users), root, EHttpStatus::BadRequest );
		EXPECT_EQ( resourceOf(), groupsPK );
		expectRefused( "mutation updatePermissionRight( id:4000000000, allowed:255 )", root, EHttpStatus::NotFound );
		EXPECT_EQ( Authorizer()->Rights("access", resource, holder), ERights::Read ) << "a refused update changed nothing";
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(update, {}, root) );//root administers every resource.
		EXPECT_EQ( Authorizer()->Rights("access", resource, holder), ERights::All ) << "and the admin's reached the cache";
		//unenforced, the admin check passes anyone - but not a caller nobody knows (review #2).
		Delete( "resources", groupsPK, root );
		expectRefused( Ƒ("mutation updatePermissionRight( id:{}, allowed:0 )", permissionPK.Value), UserPK{}, EHttpStatus::Unauthorized );
		RestoreResource( resource, root );
		EXPECT_EQ( Authorizer()->Rights("access", resource, holder), ERights::All );
		PurgeAcl( holder, permissionPK, root );
		expectRefused( update, root, EHttpStatus::NotFound );//the cache still has the permission, and its row is gone (access-review4 E).
		PurgeUser( holder, root );
	}

	//createResource/updateResource are every instance's resource sync, run as the instance's login, so they are not the system's
	//alone:  a known user who administers the row's schema - on an update, the schema it is in and any it moves to.  A schema
	//with no enforced root passes, as an instance's own does on a fresh install.
	TEST_F( UndeclaredWriteTests, ResourceWritesNeedTheSchemasAdmin ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		RestoreResource( "groups", root );//an enforced access root, so administering `access` means something.
		let groups = GetId( SelectResource("groups", root) );
		let createInAccess = Ƒ( R"(mutation createResource( schemaName:"access", name:"{0}", slug:"{0}" ))", "ghsa-g354-r" );
		let updateGroups = Ƒ( "mutation updateResource( id:{}, description:\"ghsa-g354\" )", groups );
		const string purgeGroups{ R"(mutation purgeResource( schemaName:"access", slug:"groups", criteria:null ))" };//the schema's admin check before a root's key is refused to everyone (review #4); by id, the system's (AnonymousAndNonAdminAreRefused).
		for( let& ql : {createInAccess, updateGroups, purgeGroups} ){
			expectRefused( ql, UserPK{}, EHttpStatus::Unauthorized );
			expectRefused( ql, _intruder, EHttpStatus::Forbidden );
		}
		EXPECT_TRUE( Select("resource", "ghsa-g354-r", root, "id", true).empty() );
		EXPECT_EQ( Json::AsString(Select("resource", groups, root, "description", true), "description"), "From installation" );

		//the sync's own shape, in a schema nobody enforces:  create, then disable;  a later update to the disabled row.
		constexpr sv schema{ "ghsa-g354-schema" }, other{ "ghsa-g354-other" };
		for( let s : {schema, other} )//a previous run's, which ends in other (review #8).
			for( let& v : QL().QuerySync<jarray>(Ƒ("resources( schemaName:\"{}\" ){{ id deleted }}", s), {}, root) )
				Purge( "resource", GetId(Json::AsObject(v)), system );
		let id = GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{0}", slug:"{0}" ){{ id }})", schema), {}, _intruder) );
		Delete( "resources", id, root );
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(Ƒ("mutation updateResource( id:{}, description:\"ghsa-g354\" )", id), {}, _intruder) );
		expectRefused( Ƒ("mutation updateResource( id:{}, description:\"ghsa-g354\" )", id), UserPK{}, EHttpStatus::Unauthorized );

		//moving it into a schema the intruder does not administer is refused;  into another nobody enforces, it is not.  (Not root
		//into access for the positive half:  the suite's other tests leave enforced access roots root holds nothing on.)
		expectRefused( Ƒ("mutation updateResource( id:{}, schemaName:\"access\" )", id), _intruder, EHttpStatus::Forbidden );
		EXPECT_EQ( Json::AsString(Select("resource", id, root, "schemaName", true), "schemaName"), schema );
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(Ƒ("mutation updateResource( id:{}, schemaName:\"{}\" )", id, other), {}, _intruder) );
		EXPECT_EQ( Json::AsString(Select("resource", id, root, "schemaName", true), "schemaName"), other );
		//and a criteria row purged by its key there, as a gateway purges a hist group's own row (#357);  a key no row has is NotFound, once
		//the admin check passes, and a root's key - its criteria missing, null or empty - is refused (review #4).
		let row = GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}", criteria:"row" ){{ id }})", other, schema), {}, _intruder) );
		let purge = [&]( sv criteria ){ return Ƒ( R"(mutation purgeResource( schemaName:"{}", slug:"{}"{} ))", other, schema, criteria ); };
		for( let criteria : {"", ", criteria:null", ", criteria:\"\""} )
			expectRefused( purge(criteria), _intruder, EHttpStatus::BadRequest );
		EXPECT_FALSE( Select("resource", id, root, "id", true).empty() ) << "a root's key purged nothing";
		expectRefused( purge(", criteria:\"none\""), _intruder, EHttpStatus::NotFound );
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(purge(", criteria:\"row\""), {}, _intruder) );
		EXPECT_TRUE( Select("resource", row, root, "id", true).empty() );
		Purge( "resource", id, system );
	}

	//The OpcServer's answer for its schema (OpcAuthorize::TestAdminNode):  Administer of the row governing the node, a branch's own
	//while its root is open.
	struct BranchAdminAcl final : IAdminAcl{
		BranchAdminAcl( ResourcePK branch )ι:Branch{ branch }{}
		α TestAdmin( str, str, UserPK userPK, SL sl )ι->up<AnyVoidAwait> override{
			up<Exception> error;
			try{
				Authorizer()->TestAdminResource( Branch, userPK, sl );
			}
			catch( Exception& e ){ error = e.Move(); }
			return mu<AnyCompletedAwait>( move(error), sl );
		}
		const ResourcePK Branch;
	};
	//An enforced criteria row - an OPC branch protected while its slug's root stays open - is no root, so TestSchemaAdmin never
	//saw it:  retargeting it, moving it to another schema (review #3), or purging it by its key (#357 review #1), opened the branch.
	TEST_F( UndeclaredWriteTests, AnEnforcedCriteriaRowNeedsItsOwnAdmin ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv schema{ "ghsa-g354-branch" };
		for( let& v : QL().QuerySync<jarray>(Ƒ("resources( schemaName:\"{}\" ){{ id deleted }}", schema), {}, root) )//a previous run's.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		let rootRow = GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{}", name:"nodes", slug:"nodes" ){{ id }})", schema), {}, system) );
		Delete( "resources", rootRow, root );
		let branch = GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{}", name:"nodes", slug:"nodes", criteria:"branch" ){{ id }})", schema), {}, system) );
		auto opcServer = ms<BranchAdminAcl>( ResourcePK{branch} );
		Authorizer()->AddAdminAuthorizer( string{schema}, opcServer, system );
		let purge = Ƒ( R"(mutation purgeResource( schemaName:"{}", slug:"nodes", criteria:"branch" ))", schema );
		for( let& ql : {Ƒ("mutation updateResource( id:{}, criteria:\"other\" )", branch), Ƒ("mutation updateResource( id:{}, schemaName:\"junk\" )", branch), purge} )
			expectRefused( ql, _intruder, EHttpStatus::Forbidden );
		let row = Select( "resource", branch, root, "schemaName criteria", true );
		EXPECT_EQ( Json::AsString(row, "schemaName"), schema );
		EXPECT_EQ( Json::AsString(row, "criteria"), "branch" );
		Delete( "resources", branch, root );//unenforced, it is as open as any other row.
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(Ƒ("mutation updateResource( id:{}, description:\"ghsa-g354\" )", branch), {}, _intruder) );
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(purge, {}, _intruder) );
		EXPECT_TRUE( Select("resource", branch, root, "id", true).empty() );
		Authorizer()->RemoveAdminAuthorizer( opcServer );
		Purge( "resource", rootRow, system );
	}

	//access-review4 #32:  ...and with that OpcServer disconnected, or not connected yet, the flat rule passed any user on the branch, on a
	//node below it, and on the branch's purge, which takes its grants.
	TEST_F( UndeclaredWriteTests, AProtectedBranchIsNoOnesWithoutItsServer ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv schema{ "opc.review4-32" };
		let purgeRows = [&]{
			for( let& v : QL().QuerySync<jarray>(Ƒ("resources( schemaName:\"{}\" ){{ id deleted }}", schema), {}, root) )
				Purge( "resource", GetId(Json::AsObject(v)), system );
		};
		purgeRows();//a previous run's.
		let create = [&]( sv criteria ){ return GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{}", name:"nodeIds", slug:"nodeIds"{} ){{ id }})", schema, criteria), {}, system) ); };
		Delete( "resources", create({}), root );
		let branch = create( ", criteria:\"branch\"" );
		let role = GetId( Get("role", "review4-32-role", root) );
		let add = [&]( sv criteria ){ return Ƒ( R"(mutation addRole( id:{}, permissionRight:{{ allowed:255, denied:0, resource:{{ schemaName:"{}", slug:"nodeIds", criteria:"{}" }} }} ))", role, schema, criteria ); };
		let mutate = [&]( str ql, UserPK executer ){ EXPECT_NO_THROW( QL().QuerySync<jvalue>(ql, {}, executer) ) << ql; };
		mutate( add("branch"), system );
		let grant = GetId( Json::FindDefaultObject(QL().QuerySync(Ƒ(R"(role( id:{} ){{ permissionRight{{ id resource( schemaName:"{}", criteria:"branch" ){{ id }} }} }})", role, schema), {}, root), "permissionRight") );
		let remove = Ƒ( "mutation removeRole( id:{}, permissionRight:{{ id:{} }} )", role, grant );
		let purge = Ƒ( R"(mutation purgeResource( schemaName:"{}", slug:"nodeIds", criteria:"branch" ))", schema );
		for( let& ql : {add("branch"), add("child"), remove, purge} )
			expectRefused( ql, _intruder, EHttpStatus::Forbidden );
		EXPECT_EQ( QL().QuerySync<jarray>(Ƒ("resources( schemaName:\"{}\" ){{ id deleted }}", schema), {}, root).size(), 2u ) << "no row for the child, and the branch's still there";

		mutate( Ƒ("mutation createAcl( identity:{{ id:{} }}, permissionRight:{{ allowed:32, denied:0, resource:{{ id:{} }} }} )", _intruder.Value, branch), system );
		expectRefused( add("child"), _intruder, EHttpStatus::Forbidden );//the branch's administrator, but only the server knows the node is below it.
		mutate( remove, _intruder );
		mutate( add("branch"), _intruder );
		mutate( purge, _intruder );

		Purge( "role", role, root );
		purgeRows();
	}

	//access-review4 #14, ruled 2026-12-25:  a grant is a known user's to make or drop.  The admin checks pass anyone on an unenforced
	//resource, and an anonymous caller handed out a role - checked on `roles` alone, whatever it holds.  Any user still passes them there.
	TEST_F( UndeclaredWriteTests, AGrantNeedsAKnownUser ){
		let root = GetRoot();
		vector<uint> opened;
		for( let slug : {"groups", "roles"} ){
			if( let resource = SelectResource(slug, root, true); resource.at("deleted").is_null() ){
				opened.push_back( GetId(resource) );
				Delete( "resources", opened.back(), root );
			}
		}
		let id = _intruder.Value;
		let role = GetId( Get("role", "review4-14-role", root) );
		let child = GetId( Get("role", "review4-14-child", root) );
		let groups = GetId( SelectResource("groups", root, true) );
		let right = Ƒ( "permissionRight:{{ allowed:2, denied:0, resource:{{ id:{} }} }}", groups );
		let run = [&]( str ql )->jvalue{//refused to the anonymous, and then a user's with no grant on anything.
			expectRefused( "mutation "+ql, UserPK{}, EHttpStatus::Unauthorized );
			jvalue y;
			EXPECT_NO_THROW( y = QL().QuerySync<jvalue>("mutation "+ql, {}, _intruder) ) << ql;
			return y;
		};
		expectRefused( R"(mutation addRole( slug:"review4-14-none", role:{ id:1 } ))", UserPK{}, EHttpStatus::Unauthorized );//ahead of the lookup:  which roles there are is not told either.
		run( Ƒ("addRole( id:{}, {} )", role, right) );
		run( Ƒ("addRole( slug:\"review4-14-role\", role:{{ id:{} }} )", child) );
		run( Ƒ("createAcl( identity:{{ id:{} }}, role:{{ id:{} }} )", id, role) );
		run( Ƒ("createAcl( identity:{{ id:{} }}, {} )", id, right) );
		let held = [&]( str ql ){ return QL().QuerySync<jarray>( ql, {}, root ); };
		let grants = held( Ƒ("acl( identityId:{} ){{ identityId permissionRight{{ id }} }}", id) );
		EXPECT_EQ( grants.size(), 1u ) << serialize( grants );

		run( Ƒ("purgeAcl( identity:{{ id:{} }}, permissionRight:{{ id:{} }} )", id, grants.empty() ? 0 : Json::AsNumber<uint>(Json::AsObject(grants[0]), "permissionRight/id")) );
		run( Ƒ("purgeAcl( identity:{{ id:{} }}, role:{{ id:{} }} )", id, role) );
		run( Ƒ("removeRole( id:{}, role:{{ id:{} }} )", role, child) );
		run( Ƒ("removeRole( id:{}, permissionRight:{{ id:{} }} )", role, GetId(GetRolePermission(RolePK{(RolePK::Type)role}, "groups", root))) );

		Purge( "role", role, root );
		Purge( "role", child, root );
		for( let resource : opened )
			Restore( "resources", resource, root );
	}

	//The positive half of the resource gates where they bite (review #11):  a user granted Administer on an enforced root writes the
	//schema's rows, and on an enforced criteria row once granted that row too - the intruder, holding nothing, writes neither.
	TEST_F( UndeclaredWriteTests, AnEnforcedSchemasAdminWritesItsRows ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv schema{ "ghsa-g354-admin" };
		for( let& v : QL().QuerySync<jarray>(Ƒ("resources( schemaName:\"{}\" ){{ id deleted }}", schema), {}, root) )//a previous run's.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		let create = [&]( sv slug, sv criteria, UserPK executer ){
			return GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}"{2} ){{ id }})", schema, slug, criteria), {}, executer) );
		};
		let rootRow = create( "nodes", {}, system );//the system's creates stay enforced.
		let branch = create( "nodes", ", criteria:\"branch\"", system );
		const UserPK admin{ GetId(GetUser("ghsa-g354-schema-admin", root)) };
		let grant = [&]( uint resource ){
			let y = QL().QuerySync( Ƒ("mutation createAcl( identity:{{ id:{} }}, permissionRight:{{ allowed:{}, denied:0, resource:{{ id:{} }} }} ){{ permissionRight{{ id }} }}", admin.Value, underlying(ERights::Administer), resource), {}, system );
			return PermissionPK{ Json::AsNumber<PermissionPK::Type>(y, "permissionRight/id") };
		};
		let rootGrant = grant( rootRow );

		let createLeaf = Ƒ( R"(mutation createResource( schemaName:"{}", name:"leaf", slug:"leaf" ){{ id }})", schema );
		let updateRoot = Ƒ( "mutation updateResource( id:{}, description:\"ghsa-g354\" )", rootRow );
		let moveBranch = Ƒ( "mutation updateResource( id:{}, criteria:\"moved\" )", branch );
		for( let& ql : {createLeaf, updateRoot, moveBranch} )
			expectRefused( ql, _intruder, EHttpStatus::Forbidden );
		let leaf = GetId( QL().QuerySync(createLeaf, {}, admin) );
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(updateRoot, {}, admin) );
		EXPECT_EQ( Json::AsString(Select("resource", rootRow, root, "description", true), "description"), "ghsa-g354" );
		expectRefused( moveBranch, admin, EHttpStatus::Forbidden );//the root's admin, not the branch's.
		let branchGrant = grant( branch );
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(moveBranch, {}, admin) );
		EXPECT_EQ( Json::AsString(Select("resource", branch, root, "criteria", true), "criteria"), "moved" );

		PurgeAcl( admin, branchGrant, system );
		PurgeAcl( admin, rootGrant, system );
		for( let id : {leaf, branch, rootRow} )
			Purge( "resource", id, system );
		PurgeUser( admin, root );
	}

	//A non-system create lands unenforced, as the sync's create-then-disable leaves it.  Enforced, it was a root nobody administers:
	//everyone but the system was locked out of it, and its creator out of the schema's next write (review #7).
	TEST_F( UndeclaredWriteTests, ANonSystemCreateIsUnenforced ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv schema{ "ghsa-g354-created" };
		for( let& v : QL().QuerySync<jarray>(Ƒ("resources( schemaName:\"{}\" ){{ id deleted }}", schema), {}, root) )//a previous run's.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		let create = [&]( sv slug ){ return GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}" ){{ id }})", schema, slug), {}, _intruder) ); };
		let first = create( "first" );
		EXPECT_FALSE( Select("resource", first, root, "id", true).at("deleted").is_null() );
		EXPECT_EQ( Authorizer()->Rights(string{schema}, "first", _intruder), ERights::All ) << "not enforced";
		let second = create( "second" );//the creator still administers the schema.
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(Ƒ("mutation updateResource( id:{}, description:\"ghsa-g354\" )", first), {}, _intruder) );
		Purge( "resource", first, system );
		Purge( "resource", second, system );
	}

	//createProvider/purgeProvider are a standalone gateway's, run as its own login when it adds or purges an OpcServer connection
	//(the hub's run as the system):  a known user who administers `users`, since a purge takes the provider's identities with it.
	TEST_F( UndeclaredWriteTests, ProviderWritesNeedTheUsersAdmin ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr auto select = "provider( name:\"ghsa-g354-p\" ){ id }";
		if( let leftover = QL().QuerySync(select, {}, root); !leftover.empty() )//a previous run's.
			Purge( "provider", GetId(leftover), system );
		const UserPK admin{ GetId(GetUser("ghsa-g354-users-admin", root)) };
		let usersPK = GetId( SelectResource("users", root, true) );
		let wasEnforced = SelectResource( "users", root, true ).at( "deleted" ).is_null();
		RestoreResource( "users", system );
		let grant = CreateAcl( admin, ERights::Administer, ERights::None, "users", system );

		const string create{ "mutation createProvider( slug:\"ghsa-g354-p\", providerType:\"OpcServer\" ){ id }" };//the gateway's own shape.
		for( let& ql : {create, string{"mutation purgeProvider( id:4000000000 )"}} ){//no such row:  a gate that regressed purges nothing.
			expectRefused( ql, UserPK{}, EHttpStatus::Unauthorized );
			expectRefused( ql, _intruder, EHttpStatus::Forbidden );
		}
		EXPECT_TRUE( QL().QuerySync(select, {}, root).empty() );
		//and the args each names, no other (access-review4 C).
		expectRefused( "mutation createProvider( slug:\"ghsa-g354-p\", providerType:\"OpcServer\", name:\"ghsa-g354-p\" ){ id }", admin, EHttpStatus::BadRequest );
		EXPECT_TRUE( QL().QuerySync(select, {}, root).empty() );
		let id = GetId( QL().QuerySync(create, {}, admin) );
		expectRefused( Ƒ("mutation purgeProvider( id:{}, slug:\"ghsa-g354-p\" )", id), admin, EHttpStatus::BadRequest );
		EXPECT_FALSE( QL().QuerySync(select, {}, root).empty() ) << "a refused purge took the provider";
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(Ƒ("mutation purgeProvider( id:{} )", id), {}, admin) );
		EXPECT_TRUE( QL().QuerySync(select, {}, root).empty() );

		PurgeAcl( admin, grant, system );
		if( !wasEnforced )
			Delete( "resources", usersPK, system );
		PurgeUser( admin, root );
	}

	//access-review4 C:  each of these runs as the system once its caller is checked, so it writes the args named for it and no other.
	//One it had no column for was dropped, and the rest written.
	TEST_F( UndeclaredWriteTests, AnAdminGatedWriteTakesItsNamedArgsAlone ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv schema{ "ghsa-g354-args" };
		auto expectNamed = [&]( str ql, sv arg ){
			try{
				QL().QuerySync<jvalue>( ql, {}, _intruder );
				ADD_FAILURE() << "accepted:  " << ql;
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << ql << " - " << e.what();
				EXPECT_NE( string{e.what()}.find(Ƒ("not '{}'", arg)), string::npos ) << ql << " - " << e.what();
			}
		};
		auto rows = [&]( sv where )->jarray{ return QL().QuerySync<jarray>( Ƒ("resources( schemaName:\"{}\"{} ){{ id description deleted }}", schema, where), {}, root ); };
		for( let& row : rows("") )//a previous run's.
			Purge( "resource", GetId(Json::AsObject(row)), system );
		//its admin check passes anyone:  nobody enforces the schema.
		constexpr sv create{ R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}"{2} ){{ id }})" };
		expectNamed( Ƒ(create, schema, "refused", ", rights:255"), "rights" );
		expectNamed( Ƒ(create, schema, "refused", ", id:4000000000"), "id" );
		expectNamed( Ƒ(create, schema, "refused", ", deleted:null"), "deleted" );
		EXPECT_TRUE( rows("").empty() ) << "a refused create made a row";
		let id = GetId( QL().QuerySync(Ƒ(create, schema, "taken", R"(, attributes:1, description:"made", criteria:"row", allowed:["Read"])"), {}, _intruder) );
		expectNamed( Ƒ("mutation updateResource( id:{}, description:\"moved\", resourceId:{} )", id, id+5000), "resourceId" );
		EXPECT_EQ( Json::AsString(Json::AsObject(rows("").at(0)), "description"), "made" ) << "a refused update wrote its other columns";
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(Ƒ("mutation updateResource( id:{}, name:\"moved\", slug:\"moved\", attributes:2, description:\"moved\", criteria:\"moved\", allowed:[\"Read\",\"Update\"] )", id), {}, _intruder) );
		EXPECT_EQ( Json::AsString(Json::AsObject(rows(", slug:\"moved\", criteria:\"moved\"").at(0)), "description"), "moved" );
		Purge( "resource", id, system );
	}

	//The controls:  the system still writes them - the seeds, ResourceLoadAwait and the hub's provider insert all run as System -
	//and any known user reads outside a table's ops:  the rights enum every permission table renders.
	TEST_F( UndeclaredWriteTests, TheSystemWritesAndAKnownUserReads ){
		const UserPK system{ UserPK::System };
		let id = GetId( QL().QuerySync(Ƒ("createProvider( slug:\"ghsa-g354-control\", providerType:{} ){{ id }}", underlying(EProviderType::Key)), {}, system) );
		EXPECT_NO_THROW( QL().QuerySync<jvalue>(Ƒ("mutation purgeProvider( id:{} )", id), {}, system) );
		EXPECT_FALSE( QL().QuerySync<jarray>("rights{ id name }", {}, _intruder).empty() );
	}

	//No resource row can enforce a read outside a table's ops, so it needs a known user:  anonymous, the rights tables returned
	//every login's email and the whole grant table even with users and acl enforced (review #8).
	TEST_F( UndeclaredWriteTests, ReadsOutsideTheOpsNeedAKnownUser ){
		let root = GetRoot();
		const vector<string> reads{ "identities{ id name email }", "permissionRights{ id allowed resource{ slug } }", "rights{ id name }" };
		const UserPK deleted{ GetId(GetUser("ghsa-g354-deleted", root)) };
		Delete( "users", deleted.Value, root );
		for( let& ql : reads ){
			expectRefused( ql, UserPK{}, EHttpStatus::Unauthorized );
			expectRefused( ql, deleted, EHttpStatus::Forbidden );
			EXPECT_NO_THROW( QL().QuerySync<jarray>(ql, {}, _intruder) ) << ql;
		}
		PurgeUser( deleted, root );
	}

	//Unenforced means unenforced:  a read of a resource whose switch is off is open to everyone, the anonymous caller included,
	//through whatever tables back it - groups reads identities and group_members, roles its permissionRights, and neither
	//declares Read.  Enforced, only a grant does.
	TEST_F( UndeclaredWriteTests, AReadFollowsItsResourcesSwitch ){
		let root = GetRoot();
		const vector<std::pair<string,string>> reads{
			{ "resources", "resources{ id }" },
			{ "groups", "groups{ id name groupMembers{ id } }" },
			{ "roles", "roles{ id name permissionRights{ id allowed resource{ slug } } }" }
		};
		for( let& [slug, ql] : reads ){
			let resource = SelectResource( slug, root, true );
			let id = GetId( resource );
			let wasDeleted = !resource.at( "deleted" ).is_null();
			if( !wasDeleted )
				Delete( "resources", id, root );
			EXPECT_NO_THROW( QL().QuerySync<jvalue>(ql, {}, UserPK{}) ) << ql;
			Restore( "resources", id, root );
			expectRefused( ql, UserPK{}, EHttpStatus::Unauthorized );
			expectRefused( ql, _intruder, EHttpStatus::Forbidden );
			EXPECT_NO_THROW( QL().QuerySync<jvalue>(ql, {}, root) ) << ql;
			if( wasDeleted )
				Delete( "resources", id, root );
		}
	}

	//__type{ enumValues } read any column of any table unauthorized - every login's email to an anonymous caller (review #15).  A
	//lookup table (IsEnum) still answers anyone;  any other table's rows are a read, authorized as one, id and name alone.
	TEST_F( UndeclaredWriteTests, EnumValuesOfATableAreARead ){
		const string identity{ "__type( name:\"Identity\" ){ enumValues{ id name email } }" };
		expectRefused( identity, UserPK{}, EHttpStatus::Unauthorized );
		let values = Json::AsArray( QL().QuerySync(identity, {}, _intruder), "enumValues" );
		ASSERT_FALSE( values.empty() );
		EXPECT_FALSE( Json::AsObject(values[0]).contains("email") ) << "id and name only";
		EXPECT_FALSE( Json::AsArray(QL().QuerySync("__type( name:\"Provider\" ){ enumValues{ id name } }", {}, UserPK{}), "enumValues").empty() ) << "the login page's, signed out";
		EXPECT_FALSE( Json::AsArray(QL().QuerySync("__type( name:\"ProviderType\" ){ enumValues{ id name } }", {}, UserPK{}), "enumValues").empty() );
	}

	//PurgeAwait::Statements authorized every table of the extension chain, so a user purge also asked Purge on identities -
	//which declares no ops, and the gate would have refused every executer but the system.  The extension's own Purge covers the
	//row it extends.
	TEST_F( UndeclaredWriteTests, AnExtensionsPurgeStillCoversTheRowItExtends ){
		let root = GetRoot();
		const UserPK user{ GetId(GetUser("ghsa-g354-purged", root)) };
		EXPECT_NO_THROW( PurgeUser(user, root) );
		EXPECT_TRUE( SelectUser("ghsa-g354-purged", root, nullopt, true).empty() );
	}
}