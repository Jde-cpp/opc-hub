#include <absl/cleanup/cleanup.h>
#include "gtest/gtest.h"
#include "globals.h"
#include <jde/fwk/co/BlockAwait.h>
#include <jde/ql/QLAwait.h>
#include <jde/db/meta/Table.h>
#include <jde/access/types/Resource.h>
#include <jde/access/Authorize.h>
#include <jde/ql/IQL.h>
#include <jde/ql/LocalQL.h>
#include "../src/awaits/ResourceLoadAwait.h"

#define let const auto
namespace Jde::Access::Tests{
	class ResourceTests : public ::testing::Test{
	};

	α selectResources( sv slug, string filter, bool includeDeleted=false )->jarray{
		let slugFilter = slug.size() ? Ƒ( ", slug:\"{}\"", slug ) : "";
		if( filter.size() )
			filter = Ƒ( ", criteria:\"{}\"", filter );
		let ql = Ƒ( "resources( schemaName:\"access\"{}{}{} ){{ id schemaName allowed name attributes created {} updated slug description }}", slugFilter, filter, includeDeleted ? "" : ", deleted:null", includeDeleted ? "deleted" : "" );
		return QL().QuerySync<jarray>( ql, {}, GetRoot() );
	}

	Ω expectBadRequest( string ql, sv words )ε->void{
		try{
			QL().QuerySync<jvalue>( string{ql}, {}, UserPK{UserPK::System} );
			ADD_FAILURE() << ql << " was taken";
		}
		catch( const Exception& e ){
			EXPECT_NE( string{e.what()}.find(words), string::npos ) << e.what();
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << ql;
		}
	}

	//access-review3 #24:  ResourceSync creates each resource active and disables it in a second, untransacted call.  A failure in
	//between left the table denying every non-System user, and the next sync skipped any slug that had a row, so it never healed.
	//This is the real LocalQL with the second call refused - the failure the finding describes - and the sync's own next pass.
	struct DeleteRefusingQL final : ForwardingQL{
		using ForwardingQL::ForwardingQL;
		α Query( string query, jobject vars, UserPK executer, bool returnRaw, SL sl )ε->up<TAwait<jvalue>> override{
			THROW_IF( query.starts_with("deleteResource"), "refused, as the finding's failure: {}", query );
			return ForwardingQL::Query( move(query), move(vars), executer, returnRaw, sl );
		}
	};
	//reviews/m3-closing.md #16:  what the Resources page now sends for a filter on its Enforced column - the server applies it
	//like any other, "null" as `is null` in the bare-array form and "not null" as `ne`.  The page used to drop the arg.
	TEST_F( ResourceTests, TheEnforcedFilterIsApplied ){
		const UserPK system{ UserPK::System };
		constexpr sv schema{ "enforcedFilter" };//rows of its own:  which of access' are enforced is up to the tests run before.
		let create = [&]( sv slug ){ return GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}" ){{ id }})", schema, slug), {}, system) ); };
		let enforced = create( "enforced" ), unenforced = create( "unenforced" );
		QL().QuerySync<jvalue>( Ƒ("mutation deleteResource( id:{} )", unenforced), {}, system );
		let ids = [&]( sv deleted, jobject vars ){
			vector<uint> y;
			for( let& r : QL().QuerySync<jarray>(Ƒ(R"(resources( schemaName:"{}", criteria:null, deleted:{} ){{ id }})", schema, deleted), move(vars), GetRoot()) )
				y.push_back( GetId(Json::AsObject(r)) );
			return y;
		};
		EXPECT_EQ( ids("$deleted", {{"deleted", jarray{nullptr}}}), vector<uint>{enforced} );
		EXPECT_EQ( ids(R"({"ne":null})", {}), vector<uint>{unenforced} );
		for( let id : {enforced, unenforced} )
			Purge( "resource", id, system );
	}

	TEST_F( ResourceTests, SyncHealsARowLeftActiveByAnInterruptedInstall ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		const string slug{ "providerTypes" }; //a synced table nothing here grants on - except root, whom GetRoot grants everything once.
		let rootGrant = SelectAcl( root, slug );
		ASSERT_FALSE( rootGrant.empty() );
		PurgeAcl( root, PermissionPK{GetId(rootGrant)}, system ); //or the resource row cannot be purged.
		auto row = SelectResource( slug, root, true );
		ASSERT_FALSE( row.empty() );
		Purge( "resource", GetId(row), UserPK{UserPK::System} ); //un-sync it - the next sync has to create it.

		//what the next start would enforce:  the loader (Authorize::Load) puts every active row into SchemaResources.  CreateResource
		//registers an active row the same way now (appserver-review3 #13) - it used to fill only Resources, so the lockout was a restart
		//away - but this looks through the loader rather than at Test(), as the finding is about what a start enforces.
		auto loadsActive = [&]()->optional<bool>{
			let loaded = BlockAwait<ResourceLoadAwait,ResourcePermissions>( ResourceLoadAwait{QLPtr(), Schemas(), {}, system} );
			auto p = find_if( loaded.Resources, [&](let& kv){ return kv.second.Slug==slug; } );
			return p==loaded.Resources.end() ? optional<bool>{} : optional<bool>{ !p->second.IsDeleted };
		};
		EXPECT_THROW( BlockAwait( ResourceSyncAwait{ms<DeleteRefusingQL>(QLPtr()), Schemas(), {}, system} ), Exception ); //the create lands, the disable is refused.
		row = SelectResource( slug, root, true );
		ASSERT_FALSE( row.empty() );
		ASSERT_TRUE( row.at("deleted").is_null() ) << "left active - the interrupted install";
		EXPECT_EQ( loadsActive(), optional<bool>{true} ) << "and a restart would enforce it:  deny-all, nobody holds a right on it";

		BlockAwait( ResourceSyncAwait{QLPtr(), Schemas(), {}, system} ); //the next start's sync.
		row = SelectResource( slug, root, true );
		EXPECT_FALSE( row.at("deleted").is_null() ) << "re-disabled by the sync";
		EXPECT_EQ( loadsActive(), optional<bool>{false} ) << "and loads disabled - fail-open, as the installation meant";
		CreateAcl( root, ERights::All, ERights::None, slug, system ); //as GetRoot left it.
	}

	//The heal's other side:  a resource enforced with no right on it - closed to all but the system - is no interrupted install, and a
	//start leaves it enforced.  It once took it for one, so a table nobody was granted opened to everyone at the next restart.  The
	//install's disable and the enforce each stamp `updated`, which the row an install never got to disable lacks.
	TEST_F( ResourceTests, SyncLeavesAResourceEnforcedWithNoRights ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		const string slug{ "providerTypes" };
		let rootGrant = SelectAcl( root, slug );
		ASSERT_FALSE( rootGrant.empty() );
		PurgeAcl( root, PermissionPK{GetId(rootGrant)}, system );
		auto row = SelectResource( slug, root, true );
		let id = GetId( row );
		ASSERT_EQ( Json::AsString(row, "description"), "From installation" );
		ASSERT_FALSE( row.at("deleted").is_null() ) << "unenforced, as the sync left it";
		ASSERT_TRUE( QL().QuerySync<jarray>(Ƒ("permissionRights( resourceId:{} ){{ id }}", id), {}, system).empty() );
		QL().QuerySync<jvalue>( Ƒ("mutation restoreResource( id:{} )", id), {}, system ); //the Enforced toggle.

		BlockAwait( ResourceSyncAwait{QLPtr(), Schemas(), {}, system} ); //the next start's sync.
		EXPECT_TRUE( SelectResource(slug, root, true).at("deleted").is_null() ) << "still enforced";

		QL().QuerySync<jvalue>( Ƒ("mutation deleteResource( id:{} )", id), {}, system );
		CreateAcl( root, ERights::All, ERights::None, slug, system ); //as GetRoot left it.
	}

	//install-issues #25 (the no-checkboxes half):  a resource that exists only because a role referenced it - the hub's role seed
	//names opc.install nodeIds before the OpcServer connects and declares it - carries no `allowed`, so the permission table shows
	//no checkboxes.  The OpcServer's next resource sync fills the ops from the meta, and does not re-enable the unenforced row.
	TEST_F( ResourceTests, SyncFillsOpsOnAResourceCreatedBareByARoleReference ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		const string slug{ "providerTypes" }; //a declared table; un-synced here so a role reference re-creates it bare.
		let bareAllowed = []( const jobject& o ){ auto p = o.if_contains("allowed"); return !p || p->is_null() || (p->is_array() && p->get_array().empty()); };
		if( auto grant = SelectAcl(root, slug); !grant.empty() )
			PurgeAcl( root, PermissionPK{GetId(grant)}, system );
		if( auto row = SelectResource(slug, root, true); !row.empty() )
			Purge( "resource", GetId(row), UserPK{UserPK::System} );

		//the seed's role references it -> access_role_add creates it, and (criteria-null, install-issues #25) bare and unenforced.
		const RolePK rolePK{ GetId(Get("role", "roleSyncOpsFill", root)) };
		QL().Upsert( Ƒ(R"(mutation{{ addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"{}" }} }} ) }})", rolePK.Value, slug), {}, root );
		auto row = SelectResource( slug, root, true );
		ASSERT_FALSE( row.empty() );
		EXPECT_TRUE( bareAllowed(row) ) << "created bare - the permission table would show no checkboxes";
		EXPECT_FALSE( row.at("deleted").is_null() ) << "and unenforced";

		BlockAwait( ResourceSyncAwait{QLPtr(), Schemas(), {}, system} );//the OpcServer's next start.
		row = SelectResource( slug, root, true );
		EXPECT_FALSE( bareAllowed(row) ) << "the sync filled the ops from the meta - the checkboxes are there now";
		EXPECT_FALSE( row.at("deleted").is_null() ) << "and left it unenforced - updateResource cannot touch deleted";

		//restore the shipped state:  drop the test role and resource, let the sync recreate it, and give root its grant back.
		Purge( "role", rolePK, root );
		if( auto r = SelectResource(slug, root, true); !r.empty() )
			Purge( "resource", GetId(r), UserPK{UserPK::System} );
		BlockAwait( ResourceSyncAwait{QLPtr(), Schemas(), {}, system} );
		CreateAcl( root, ERights::All, ERights::None, slug, system );
	}

	//access-review4 #13:  the natural key's nulls all differ to sqlite and MySQL, so a slug took a second root.  Its row was indexed over the
	//enforced one, and disabling it, as a create does, left the slug open to everyone.
	TEST_F( ResourceTests, ASlugHasOneRoot ){
		let root = GetRoot();
		const UserPK system{ UserPK::System }, unknown{ 999'999 };
		const string schema{ "resourceTests-13" };
		let rows = [&]{ return QL().QuerySync<jarray>( Ƒ("resources( schemaName:\"{}\" ){{ id slug criteria deleted }}", schema), {}, root ); };
		let purgeRows = [&]{
			for( let& v : rows() )
				Purge( "resource", GetId(Json::AsObject(v)), system );
		};
		purgeRows();//a previous run's.
		let create = [&]( sv slug, sv criteria={} ){ return Ƒ( R"(mutation createResource( schemaName:"{}", name:"{}", slug:"{}"{}, allowed:255 ){{ id }})", schema, slug, slug, criteria ); };
		let expectConflict = [&]( string ql, UserPK executer ){
			try{
				QL().QuerySync<jvalue>( string{ql}, {}, executer );
				ADD_FAILURE() << ql << " was taken";
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::Conflict ) << ql << " - " << e.what();
			}
		};
		let enforced = [&]( const ResourcePK pk ){
			EXPECT_EQ( Authorizer()->FindActiveResourcePK(schema, "widgets", ""), pk );
			EXPECT_THROW( Authorizer()->Test(schema, "widgets", ERights::Read, unknown), Exception );
		};
		const ResourcePK first{ (ResourcePK::Type)GetId(QL().QuerySync(create("widgets"), {}, system)) };
		enforced( first );
		for( let criteria : {"", ", criteria:null", ", criteria:\"\""} )
			expectConflict( create("widgets", criteria), system );
		enforced( first );

		let branch = GetId( QL().QuerySync(create("widgets", ", criteria:\"a\""), {}, system) );//any number of these.
		QL().QuerySync<jvalue>( create("widgets", ", criteria:\"b\""), {}, system );
		let other = GetId( QL().QuerySync(create("gadgets"), {}, system) );
		for( let& set : {Ƒ("id:{}, criteria:\"\"", branch), Ƒ("id:{}, criteria:null", branch), Ƒ("id:{}, slug:\"widgets\"", other)} )
			expectConflict( Ƒ("mutation updateResource( {} )", set), system );
		QL().QuerySync<jvalue>( Ƒ("mutation deleteResource( id:{} )", first.Value), {}, system );
		expectConflict( create("widgets"), system );//an unenforced root is the slug's too.
		QL().QuerySync<jvalue>( Ƒ("mutation restoreResource( id:{} )", first.Value), {}, system );
		enforced( first );
		EXPECT_EQ( rows().size(), 4u ) << serialize( rows() );
		purgeRows();
	}

	//Two instances of an app start at once:  each reads that a root is missing, and the later create is refused.
	TEST_F( ResourceTests, SyncTakesTheRootsAnotherMade ){
		struct BeforeTheOtherQL final : ForwardingQL{
			using ForwardingQL::ForwardingQL;
			α Query( string query, jobject vars, UserPK executer, bool returnRaw, SL sl )ε->up<TAwait<jvalue>> override{
				Creates += query.starts_with( "createResource" );
				return ForwardingQL::Query( absl::StrReplaceAll(query, {{"resources( schemaName:[\"access\"] )", "resources( schemaName:[\"resourceTests-none\"] )"}}), move(vars), executer, returnRaw, sl );
			}
			uint Creates{};
		};
		let rows = []{ return QL().QuerySync<jarray>( "resources( schemaName:\"access\" ){ id slug criteria deleted allowed updated }", {}, GetRoot() ); };
		let before = rows();
		auto ql = ms<BeforeTheOtherQL>( QLPtr() );
		EXPECT_NO_THROW( BlockAwait(ResourceSyncAwait{ql, Schemas(), {}, UserPK{UserPK::System}}) );
		EXPECT_GT( ql->Creates, 1u ) << "each root is tried";
		EXPECT_EQ( rows(), before );
	}

	//access-review4 #15:  a stand-alone gateway or OpcServer syncs as its own login, which administers its roots and may not switch
	//access/resources.  The AppServer un-enforces what such a caller creates, so the row needs no second call that its role is refused.
	TEST_F( ResourceTests, AnInstanceSyncsWhereResourcesAreEnforced ){
		struct InstanceQL final : ForwardingQL{//as its socket:  the session's user, whatever the process names.
			InstanceQL( sp<QL::IQL> inner, UserPK user )ι:ForwardingQL{ move(inner) }, User{ user }{}
			α Query( string query, jobject vars, UserPK, bool returnRaw, SL sl )ε->up<TAwait<jvalue>> override{ return ForwardingQL::Query( move(query), move(vars), User, returnRaw, sl ); }
			UserPK User;
		};
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		const string slug{ "providerTypes" };
		auto purgeRow = [&]{
			if( let grant = SelectAcl(root, slug); !grant.empty() )
				PurgeAcl( root, PermissionPK{GetId(grant)}, system );
			if( let row = SelectResource(slug, root, true); !row.empty() )
				Purge( "resource", GetId(row), system );
		};
		let resources = SelectResource( "resources", root, true );
		const ResourcePK resourcesPK{ GetId(resources) };
		let wasDeleted = !resources.at( "deleted" ).is_null();
		const UserPK instance{ GetId(GetUser("resource-sync-instance", root)) };
		purgeRow();
		vector<PermissionPK> grants;
		absl::Cleanup restore = [&]{
			try{
				for( let pk : grants )
					PurgeAcl( instance, pk, system );
				if( wasDeleted )
					Delete( "resources", resourcesPK, system );
				purgeRow();
				BlockAwait( ResourceSyncAwait{QLPtr(), Schemas(), {}, system} );
				CreateAcl( root, ERights::All, ERights::None, slug, system );//as GetRoot left it.
			}
			catch( const std::exception& e ){
				ADD_FAILURE() << "the resources are not as they were found:  " << e.what();
			}
		};
		if( wasDeleted )
			Restore( "resources", resourcesPK, system );
		for( let& v : QL().QuerySync<jarray>(R"(resources( schemaName:"access", criteria:null, deleted:null ){ slug })", {}, system) ){//what TestSchemaAdmin asks of an instance.
			let active = Json::AsString( v.as_object(), "slug" );
			grants.push_back( CreateAcl(instance, ERights::Read | ERights::Administer, ERights::None, active, system) );
		}
		ASSERT_THROW( Authorizer()->Test("access", "resources", ERights::Delete, instance), Exception );

		auto sync = [&]{ BlockAwait( ResourceSyncAwait{ms<InstanceQL>(QLPtr(), instance), Schemas(), {}, system} ); };
		EXPECT_NO_THROW( sync() );
		auto row = SelectResource( slug, root, true );
		ASSERT_FALSE( row.empty() ) << "the sync made it";
		EXPECT_FALSE( row.at("deleted").is_null() ) << "unenforced";
		EXPECT_NO_THROW( sync() ) << "the next start's";

		//The heal's disable is the instance's own, and refused:  the row stays closed to everyone, and the start goes on.
		Purge( "resource", GetId(row), system );
		EXPECT_THROW( BlockAwait(ResourceSyncAwait{ms<DeleteRefusingQL>(QLPtr()), Schemas(), {}, system}), Exception );
		ASSERT_TRUE( SelectResource(slug, root, true).at("deleted").is_null() ) << "an interrupted install's";
		EXPECT_NO_THROW( sync() );
		EXPECT_TRUE( SelectResource(slug, root, true).at("deleted").is_null() );
	}

	TEST_F( ResourceTests, CheckDefaults ){
		let ql = "resources( schemaName:\"access\", criteria:null ){ id allowed name attributes created deleted updated slug description }";
		let& resources = QL().QuerySync<jarray>( ql, {}, GetRoot() );
		ASSERT_EQ( resources.size(), 6 ); //"users", "members", "roles", "resources", "provider_types", "acl" (access-review3 #21)
		constexpr ERights base = ERights::Create | ERights::Read | ERights::Update | ERights::Delete | ERights::Purge | ERights::Administer;
		TRACET( ELogTags::Test, "base={:x}", underlying(base) );
		for( let& v : resources ){
			let& o = Json::AsObject( v );
			let slug = Json::AsSV( o, "slug" );
			auto allowed = ToRights( Json::AsArray(o, "allowed") );
			auto expected = base;
			//Subscribe on users/roles/resources/acl since 71e94e8a - the tables the SPA subscribes to; groups and providerTypes keep the defaults.
			//Read on resources:  its Enforced switch governs the read, as any table's.
			if( slug=="users" )
				expected = base | ERights::Execute | ERights::Subscribe;
			else if( slug=="roles" )
				expected = base | ERights::Subscribe;
			else if( slug=="resources" )
				expected = ERights::Read | ERights::Delete | ERights::Administer | ERights::Subscribe;
			else if( slug=="acl" )
				expected = ERights::Read | ERights::Administer | ERights::Subscribe;
			ASSERT_EQ( expected, allowed ) << "slug=" << slug;
		}
	}

	TEST_F( ResourceTests, Crud ){
		constexpr sv slug = "members";
		let userPK = GetId( GetUser("resourceTester", GetRoot()) );
		let filter = Ƒ( "userId:{{ eq: {} }}", userPK );
		auto resources = selectResources( slug, filter );
		if( !resources.size() ){
			let& userTable = *GetTable( "users" );
			let create = Ƒ( "mutation createResource( schemaName:\"access\", name:\"creator\", slug:\"{}\", criteria:\"{}\", rights:{} )", slug, filter, underlying(userTable.Operations) );
			let createJson = QL().QuerySync<jvalue>( create, {}, UserPK{UserPK::System} );
			resources = selectResources( slug, filter );
			ASSERT_EQ( resources.size(), 1 );
		}
		let id = GetId( Json::AsObject(resources[0]) );

		let update = Ƒ( "mutation updateResource( \"id\":{}, \"allowed\": [\"Read\"] )", id );
		let updateJson = QL().QuerySync<jvalue>( update, {}, UserPK{UserPK::System} );
		let rights = selectResources(slug, filter)[0].at("allowed").as_array();
		ASSERT_TRUE( rights.size()==1 );
		ASSERT_EQ( Json::AsSV(rights[0]), "Read" );

 		let del = Ƒ( "mutation deleteResource(\"id\":{})", id );
 		let deleteJson = QL().QuerySync<jvalue>( del, {}, GetRoot() );
		ASSERT_TRUE( selectResources(slug, filter).empty() );
		ASSERT_TRUE( !selectResources(slug, filter, true).empty() );

 		let restore = Ƒ( "mutation restoreResource(\"id\":{})", id );
 		let restoreJson = QL().QuerySync<jvalue>( restore, {}, GetRoot() );
		ASSERT_TRUE( !selectResources(slug, filter).empty() );

		//access-review3 #18:  the purge used to be built and never run, and the closing assertion was about GroupTests' group -
		//true in every ordering - so purgeResource had no coverage and the criteria-scoped `members` row leaked into the shared db.
		QL().QuerySync<jvalue>( Ƒ("mutation purgeResource( id:{} )", id), {}, UserPK{UserPK::System} );
		ASSERT_TRUE( selectResources(slug, filter, true).empty() ); //gone, deleted rows included.
	}

	//#357:  a purge takes the row's grants with it (access_resource_purge) - the role's membership row, the rights and the permission -
	//where the fk refused it while any stood (SyncHealsARowLeftActiveByAnInterruptedInstall purges the grant first), and the role,
	//shared, keeps its grants on other rows.  By the row's key, as a gateway purges a hist group's own row with the group.
	TEST_F( ResourceTests, APurgeByKeyTakesTheGrants ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv schema{ "resourceTests-357" };
		for( let& v : QL().QuerySync<jarray>(Ƒ("resources( schemaName:\"{}\" ){{ id }}", schema), {}, root) )//a previous run's.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		for( let& v : QL().QuerySync<jarray>("roles( slug:\"resourceTests-357\" ){ id }", {}, root) )
			Purge( "role", GetId(Json::AsObject(v)), system );
		let create = [&]( sv criteria ){ return GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{}", name:"{}", slug:"groups", criteria:"{}", allowed:255 ){{ id }})", schema, criteria, criteria), {}, system) ); };
		let purged = create( "guid-purged" ), kept = create( "guid-kept" );
		let roleId = GetId( QL().QuerySync(R"(mutation createRole( slug:"resourceTests-357", name:"357" ){ id })", {}, system) );
		for( let criteria : {"guid-purged", "guid-kept"} )
			QL().QuerySync<jvalue>( Ƒ(R"(mutation addRole( id:{}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"{}", slug:"groups", criteria:"{}" }} }} ))", roleId, schema, criteria), {}, system );
		let grants = [&]( uint resource ){ return QL().QuerySync<jarray>( Ƒ("permissionRights( resourceId:{} ){{ id }}", resource), {}, root ); };
		ASSERT_EQ( grants(purged).size(), 1u );
		ASSERT_EQ( grants(kept).size(), 1u );

		QL().QuerySync<jvalue>( Ƒ(R"(mutation purgeResource( schemaName:"{}", slug:"groups", criteria:"guid-purged" ))", schema), {}, root );//root administers a schema nobody enforces, as anyone does.
		let rows = QL().QuerySync<jarray>( Ƒ("resources( schemaName:\"{}\" ){{ id }}", schema), {}, root );
		ASSERT_EQ( rows.size(), 1u ) << serialize( rows );
		EXPECT_EQ( GetId(Json::AsObject(rows[0])), kept );
		EXPECT_TRUE( grants(purged).empty() ) << "the grant went with the row";
		EXPECT_EQ( grants(kept).size(), 1u ) << "the role keeps its grant on the other row";
		EXPECT_FALSE( Select("role", roleId, root, "id").empty() ) << "the role itself stays";

		Purge( "role", roleId, system );
		Purge( "resource", kept, system );
	}

	//access-review4 #31:  MySQL and SQL Server compared a resource's key without case, and the cache with it.  Two nodes differing in
	//case were one row, and a key in another case passed the admin check, as a resource nobody enforces, and wrote to the one enforced.
	TEST_F( ResourceTests, AKeysCaseIsItsOwn ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		constexpr sv schema{ "caseKeys" }, slug{ "caseSlug" };
		for( let column : {"schema_name", "slug", "criteria"} )
			EXPECT_TRUE( GetTable("resources")->GetColumnPtr(column)->CaseSensitive ) << column << " - sqlite compares by case without it";
		let rows = [&]{ return QL().QuerySync<jarray>( Ƒ("resources( schemaName:\"{}\" ){{ id criteria }}", schema), {}, root ); };
		for( let& v : rows() )//a previous run's.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		let create = [&]( sv criteria ){ return GetId( QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{}", name:"{}", slug:"{}", criteria:{}, allowed:255 ){{ id }})", schema, slug, slug, criteria), {}, system) ); };
		let top = create( "null" ), upper = create( R"("ns=1;s=Pump")" );
		const RolePK rolePK{ GetId(Get("role", "caseKeys", root)) };
		const UserPK nobody{ GetId(GetUser("caseKeysNobody", root)) };
		let grants = [&]( uint resource ){ return QL().QuerySync<jarray>( Ƒ("permissionRights( resourceId:{} ){{ id }}", resource), {}, root ).size(); };
		let status = [&]( str mutation )->EHttpStatus{
			try{
				QL().QuerySync<jvalue>( mutation, {}, nobody );
			}
			catch( const Exception& e ){
				return e.HttpStatus();
			}
			return EHttpStatus::None;
		};
		let grant = [&]( sv schemaName, sv slugName, sv criteria ){
			return status( Ƒ(R"(mutation addRole( id:{}, permissionRight:{{ allowed:255, denied:0, resource:{{ schemaName:"{}", slug:"{}", criteria:{} }} }} ))", rolePK.Value, schemaName, slugName, criteria) );
		};
		EXPECT_EQ( grant(schema, slug, "null"), EHttpStatus::Forbidden ) << "enforced, and nobody administers it";
		for( let& [schemaName, slugName] : std::initializer_list<std::pair<sv,sv>>{ {schema, "CASESLUG"}, {"CASEKEYS", slug}, {schema, "caseSlug "}, {"caseKeys ", slug} } ){
			EXPECT_EQ( grant(schemaName, slugName, "null"), EHttpStatus::NotFound ) << "'" << schemaName << "/" << slugName << "'";
			EXPECT_EQ( status(Ƒ(R"(mutation purgeResource( schemaName:"{}", slug:"{}", criteria:"ns=1;s=Pump" ))", schemaName, slugName)), schemaName==schema ? EHttpStatus::Forbidden : EHttpStatus::NotFound ) << "'" << schemaName << "/" << slugName << "'";
		}
		EXPECT_EQ( rows().size(), 2u ) << "none purged";
		EXPECT_EQ( grants(top), 0u ) << "none granted";

		QL().QuerySync<jvalue>( Ƒ("mutation createAcl( identity:{{id:{}}}, permissionRight:{{ allowed:{}, denied:0, resource:{{id:{}}} }} )", nobody.Value, underlying(ERights::Administer), top), {}, system );//the root's administrator, and no node's of its own.
		EXPECT_EQ( grant(schema, slug, R"("ns=1;s=Pump")"), EHttpStatus::Forbidden );
		EXPECT_EQ( grant(schema, slug, R"("NS=1;S=PUMP")"), EHttpStatus::None ) << "another node, which the root governs";
		EXPECT_EQ( grants(upper), 0u ) << "it was granted on the one they don't administer";
		EXPECT_EQ( rows().size(), 3u );
		EXPECT_NE( create(R"("ns=1;s=pump")"), upper );

		for( let& v : rows() )
			Purge( "resource", GetId(Json::AsObject(v)), system );
		Purge( "role", rolePK, root );
		PurgeUser( nobody, root );
	}

	//#364:  the cache follows a purge - EventsSubscribeAwait subscribes it.  It never did, so a row purged while enforced kept its
	//slug enforced until a restart, and a purged row stayed cached as deleted, where a lookup by slug alone could reach it ahead of
	//a live row with its key.
	TEST_F( ResourceTests, APurgeLeavesTheCache ){
		let root = GetRoot();
		const UserPK system{ UserPK::System }, unknown{ 999'999 };
		const string schema{ "resourceTests-364" };
		for( let& v : QL().QuerySync<jarray>(Ƒ("resources( schemaName:\"{}\" ){{ id }}", schema), {}, root) )//a previous run's.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		let createEnforced = [&]{
			const ResourcePK pk{ (ResourcePK::Type)GetId(QL().QuerySync(Ƒ(R"(mutation createResource( schemaName:"{}", name:"sessions", slug:"sessions", allowed:34 ){{ id }})", schema), {}, system)) };
			if( let cached = Authorizer()->FindResource(pk); cached && cached->IsDeleted )
				QL().QuerySync<jvalue>( Ƒ("mutation restoreResource( id:{} )", pk.Value), {}, system );
			return pk;
		};
		let first = createEnforced();
		ASSERT_EQ( Authorizer()->FindActiveResourcePK(schema, "sessions", ""), first );
		EXPECT_THROW( Authorizer()->Test(schema, "sessions", ERights::Read, unknown), Exception ) << "enforced";

		Purge( "resource", first.Value, system );
		EXPECT_FALSE( Authorizer()->FindResource(first) ) << "the row left the cache with the db";
		EXPECT_FALSE( Authorizer()->FindActiveResourcePK(schema, "sessions", "") );
		EXPECT_NO_THROW( Authorizer()->Test(schema, "sessions", ERights::Read, unknown) ) << "nothing enforces the slug now";

		let second = createEnforced();
		EXPECT_EQ( Authorizer()->FindActiveResourcePK(schema, "sessions", ""), second ) << "the key again - its new row answers";
		EXPECT_THROW( Authorizer()->Test(schema, "sessions", ERights::Read, unknown), Exception );
		Purge( "resource", second.Value, system );
	}

	//ql-review3 #48: the insert-side twin.  getEnumValue had its own flags loop that `continue`d past a non-string element, so
	//an all-numeric array - which no name lookup could ever match - wrote flags==0 with no error, and the resource was silently
	//unusable (allowed=0 hides it from the permission table).  Both paths share one parser now.
	TEST_F( ResourceTests, NumericFlagsAreAnErrorOnInsertToo ){
		constexpr sv schema{ "qlFlagTests" };
		constexpr sv slug{ "flagNumeric" };
		let select = Ƒ( R"(resources( schemaName:"{}", slug:"{}" ){{ id allowed }})", schema, slug );
		expectBadRequest( Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}", allowed:[1,2] ))", schema, slug), "'allowed' takes a list of names, not '1'." );
		EXPECT_TRUE( QL().QuerySync<jarray>(select, {}, GetRoot()).empty() ) << "the row was created with allowed=0";

		//and the same array through the update path, which has always refused it - the two now refuse it in the same words.
		QL().QuerySync<jvalue>( Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}", allowed:["Read"] ))", schema, slug), {}, UserPK{UserPK::System} );
		auto rows = QL().QuerySync<jarray>( select, {}, GetRoot() );
		ASSERT_EQ( rows.size(), 1u );
		let id = GetId( Json::AsObject(rows[0]) );
		expectBadRequest( Ƒ(R"(mutation updateResource( id:{}, allowed:[1,2] ))", id), "'allowed' takes a list of names, not '1'." );
		EXPECT_EQ( serialize(Json::AsObject(QL().QuerySync<jarray>(select, {}, GetRoot())[0]).at("allowed")), R"(["Read"])" );
		Purge( "resource", id, UserPK{UserPK::System} );
	}
	//the control:  a flags array of names still inserts, which is the shape everything in tree sends.
	TEST_F( ResourceTests, NamedFlagsStillInsert ){
		constexpr sv schema{ "qlFlagTests" };
		constexpr sv slug{ "flagNamed" };
		QL().QuerySync<jvalue>( Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}", allowed:["Read","Update"] ))", schema, slug), {}, UserPK{UserPK::System} );
		let rows = QL().QuerySync<jarray>( Ƒ(R"(resources( schemaName:"{}", slug:"{}" ){{ id allowed }})", schema, slug), {}, GetRoot() );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( Json::AsArray(Json::AsObject(rows[0]), "allowed").size(), 2u );
		Purge( "resource", GetId(Json::AsObject(rows[0])), UserPK{UserPK::System} );
	}
	//ql-review4 #11:  one name is a list of one, and a nullable flags column takes null.
	TEST_F( ResourceTests, FlagsTakeOneNameOrNull ){
		const UserPK system{ UserPK::System };
		constexpr sv create{ R"(mutation createResource( schemaName:"qlFlagTests", name:"flagOne", slug:"flagOne", allowed:{} ))" };
		constexpr sv select{ R"(resources( schemaName:"qlFlagTests", slug:"flagOne" ){ id allowed })" };
		expectBadRequest( Ƒ(create, "true"), "'allowed' takes a name, a list of them or a number, not 'true'." );
		QL().QuerySync<jvalue>( Ƒ(create, R"("Read")"), {}, system );
		let row = [&]{ return QL().QuerySync<jarray>( string{select}, {}, GetRoot() ).at( 0 ).as_object(); };
		let id = GetId( row() );
		EXPECT_EQ( serialize(row().at("allowed")), R"(["Read"])" );
		QL().QuerySync<jvalue>( Ƒ(R"(mutation updateResource( id:{}, allowed:"Update" ))", id), {}, system );
		EXPECT_EQ( serialize(row().at("allowed")), R"(["Update"])" );
		QL().QuerySync<jvalue>( Ƒ("mutation updateResource( id:{}, allowed:null )", id), {}, system );
		EXPECT_TRUE( row().at("allowed").is_null() ) << serialize( row() );
		Purge( "resource", id, system );
	}
	TEST_F( ResourceTests, UnknownFlagNameIsAnErrorNotAWipe ){
		constexpr sv schema{ "qlFlagTests" };
		constexpr sv slug{ "flagTypo" };
		let select = Ƒ( R"(resources( schemaName:"{}", slug:"{}" ){{ id allowed }})", schema, slug );
		if( QL().QuerySync<jarray>(select, {}, GetRoot()).empty() )
			QL().QuerySync<jvalue>( Ƒ(R"(mutation createResource( schemaName:"{0}", name:"{1}", slug:"{1}", allowed:["Read"] ))", schema, slug), {}, UserPK{UserPK::System} );
		auto rows = QL().QuerySync<jarray>( select, {}, GetRoot() );
		ASSERT_EQ( rows.size(), 1u );
		let id = GetId( Json::AsObject(rows[0]) );
		let before = serialize( Json::AsObject(rows[0]).at("allowed") );

		expectBadRequest( Ƒ(R"(mutation updateResource( "id":{}, "allowed":["Reed"] ))", id), "Could not find 'Reed' for allowed" );
		let after = QL().QuerySync<jarray>( select, {}, GetRoot() );
		ASSERT_EQ( after.size(), 1u );
		EXPECT_EQ( serialize(Json::AsObject(after[0]).at("allowed")), before ); //unchanged - the update never ran, rather than running with 0.
	}
}