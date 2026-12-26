//app-review3 M3: reconnect restored delivery but not state.  Subscriptions::Replay re-issues the event subscriptions, but the
//snapshot loaders ran once at startup and AccessListener only ever applies deltas - so anything that changed while the socket was
//down stayed invisible.  ConfigureAwait's reload mode re-runs the loaders, and the two things that make that safe are what is
//pinned here: it must fill the authorizer from the server, and it must NOT subscribe (Replay already did, and a second
//subscription delivers every event twice).  Run against a throwaway Authorize and listener so the suite's own state is untouched;
//a reload reads only - ResourceSyncAwait, the one step that writes, is skipped.
#include <absl/cleanup/cleanup.h>
#include <gtest/gtest.h>
#include <jde/access/AccessListener.h>
#include <jde/access/Authorize.h>
#include <jde/access/awaits/ConfigureAwait.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/ql/LocalSubscriptions.h>
#include <jde/tests/WaitUntil.h>
#include "globals.h"
#include "../src/awaits/ResourceLoadAwait.h"

#define let const auto

namespace Jde::Access::Tests{

	Ω reload( sp<Access::Authorize> authorizer, sp<Access::AccessListener> listener )ε->void{
		BlockAwait( ConfigureAwait{QLPtr(), Schemas(), authorizer, UserPK{UserPK::System}, listener, {}, true} );
	}

	TEST( ConfigureReloadTests, ReloadLoadsTheSnapshotWithoutSubscribing ){
		let root = GetRoot();
		let missing = std::to_string( root.Value );//UserName falls back to the pk as a string when Users has no such row.
		auto authorizer = ms<Access::Authorize>( "access" );
		auto listener = ms<Access::AccessListener>( QLPtr() );
		ASSERT_EQ( authorizer->UserName(root), missing ) << "the throwaway authorizer started populated, so this proves nothing";

		reload( authorizer, listener );

		EXPECT_NE( authorizer->UserName(root), missing ) << "the reload did not re-read the identity snapshot";
		//StopListen returns what it removed; nothing to remove means the reload stopped at Acl instead of falling through to Subscribe.
		EXPECT_TRUE( QL::Subscriptions::StopListen(listener).empty() ) << "a reload subscribed a second time - every event would now arrive twice";
	}

	//access-review4 #7:  an authorizer nothing has loaded holds no enforced row, and read as a site that enforces nothing.  A gateway's
	//and an OpcServer's listeners are up before their snapshot is, the OpcServer's for as long as its hub is away.
	TEST( ConfigureReloadTests, NothingPassesBeforeTheFirstLoad ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		const string schema{ "access" }, slug{ "nothingEnforcesIt" };
		auto authorizer = ms<Access::Authorize>( schema );
		let status = [&]( function<void()> check )->EHttpStatus{
			try{
				check();
			}
			catch( const Exception& e ){
				return e.HttpStatus();
			}
			return EHttpStatus::None;
		};
		let checks = [&]( UserPK user )->vector<EHttpStatus>{ return {
			status( [&]{ authorizer->Test(schema, slug, ERights::Read, user); } ),
			status( [&]{ authorizer->Test(schema, slug, "a", ERights::Read, user); } ),
			status( [&]{ authorizer->TestAdminLocal(schema, slug, {}, user); } ),
			status( [&]{ authorizer->TestAdminResource(ResourcePK{999'999}, user); } ),
			status( [&]{ authorizer->TestSchemaAdmin("noSuchSchema", user); } )
		}; };
		using enum EHttpStatus;
		const vector<EHttpStatus> closed( 5, ServiceUnavailable ), open( 5, EHttpStatus::None );
		EXPECT_EQ( checks(root), closed );
		EXPECT_EQ( checks({}), closed ) << "an anonymous caller";
		EXPECT_EQ( checks(system), open ) << "the start's own work";
		EXPECT_EQ( status([&]{ authorizer->TestEnforced(schema, slug, {}, ERights::Read, root); }), ServiceUnavailable );
		EXPECT_EQ( status([&]{ authorizer->TestUser(root); }), ServiceUnavailable ) << "not 401, which would end the caller's session";
		EXPECT_EQ( authorizer->Rights(schema, slug, root), ERights::None );
		EXPECT_EQ( authorizer->ScopedRights(schema, slug, {}, root), (Authorize::ScopeRights{ERights::None, true}) );

		reload( authorizer, ms<Access::AccessListener>(QLPtr()) );
		EXPECT_EQ( checks(root), open );
		EXPECT_EQ( checks({}), open ) << "unenforced is open to everyone";
		EXPECT_EQ( status([&]{ authorizer->TestUser(root); }), EHttpStatus::None );
		EXPECT_EQ( authorizer->Rights(schema, slug, root), ERights::All );
	}

	//#448 (reviews-issue/448-flows-host.md #5):  a reconnect's reload is a change no event reports, so it is heard as an applied
	//change is - the gateway's running flows are admitted again on it.
	TEST( ConfigureReloadTests, AReloadIsHeard ){
		std::atomic<uint> heard{};
		let handle = AccessListener::Observe( [&]{ ++heard; } );
		absl::Cleanup unobserve = [handle]{ AccessListener::Unobserve( handle ); };
		reload( ms<Access::Authorize>("access"), ms<Access::AccessListener>(QLPtr()) );
		EXPECT_GE( heard, 1u );
	}

	//access-refactor A1:  a reload is one swap.  The chain it replaced swapped Users for fresh, rightless User objects, then ran
	//five more queries before SetUserPermissions - and a live service refused every request in between.  Each loader query here
	//first asks the authorizer for a grant the old snapshot holds.
	struct ProbingQL final : ForwardingQL{
		ProbingQL( sp<QL::IQL> inner, function<void()> probe )ι:ForwardingQL{ move(inner) }, _probe{ move(probe) }{}
		α QueryArray( string query, jobject vars, UserPK executer, bool returnRaw, SL sl )ε->up<TAwait<jarray>> override{
			_probe();
			return ForwardingQL::QueryArray( move(query), move(vars), executer, returnRaw, sl );
		}
		function<void()> _probe;
	};
	TEST( ConfigureReloadTests, ReloadKeepsTheOldSnapshotUntilItSwaps ){
		let root = GetRoot();
		const string slug{ "providerTypes" };//a synced table nothing here grants on but root.
		const UserPK user{ GetId(GetUser("reload-window-grantee", root)) };
		let resource = SelectResource( slug, root, true );
		ASSERT_FALSE( resource.empty() );
		const ResourcePK resourcePK{ GetId(resource) };
		let wasDeleted = !resource.at("deleted").is_null();
		if( wasDeleted )
			Restore( "resources", resourcePK, root );//enforced, so the grant decides.
		let grant = CreateAcl( user, ERights::Read, ERights::None, slug, root );

		auto authorizer = ms<Access::Authorize>( "access" );
		auto listener = ms<Access::AccessListener>( QLPtr() );
		reload( authorizer, listener );
		ASSERT_EQ( authorizer->Rights("access", slug, user), ERights::Read );

		vector<ERights> seen; std::mutex seenMutex;//the loaders run at once (#345):  on a dialect that answers off-thread, so does the probe.
		auto probing = ms<ProbingQL>( QLPtr(), [&]{ let rights = authorizer->Rights( "access", slug, user ); std::lock_guard _{seenMutex}; seen.push_back( rights ); } );
		BlockAwait( ConfigureAwait{probing, Schemas(), authorizer, UserPK{UserPK::System}, listener, {}, true} );
		EXPECT_GE( seen.size(), 5u ) << "the probe did not see the loaders' queries";
		EXPECT_TRUE( std::ranges::all_of(seen, [](ERights r){ return r==ERights::Read; }) ) << "a query ran while the authorizer held a half-loaded snapshot";
		EXPECT_EQ( authorizer->Rights("access", slug, user), ERights::Read );

		QL::Subscriptions::StopListen( listener );
		PurgeAcl( user, grant, root );
		if( wasDeleted )
			Delete( "resources", resourcePK, root );
	}

	//The half of the reload that is not just "run the loaders again":  Loader::Resources used to `emplace` into maps it never cleared,
	//which keeps the incumbent - so a resource that changed, or was deleted, while the socket was down would have kept its stale entry
	//however many times the loaders ran.
	TEST( ConfigureReloadTests, ReloadReplacesTheResourceMapsRatherThanMergingIntoThem ){
		auto authorizer = ms<Access::Authorize>( "access" );
		auto listener = ms<Access::AccessListener>( QLPtr() );
		reload( authorizer, listener );

		authorizer->AddResource( ResourcePK{0xFFFF}, "reload-test", "stale", "" );//stands in for a resource the server no longer returns.
		ASSERT_TRUE( authorizer->FindActiveResourcePK("reload-test", "stale", "") );

		reload( authorizer, listener );
		EXPECT_FALSE( authorizer->FindActiveResourcePK("reload-test", "stale", "") ) << "the reload merged into the resource maps, so a stale entry survived it";
		QL::Subscriptions::StopListen( listener );
	}

	//access-enforce-toggle #1:  the rights load selected the nested resource by id alone, and a select naming no `deleted` column was then
	//"active rows only" - so every grant on an unenforced resource was dropped at load.  Harmless until the Enforced toggle restored
	//the row live:  enforcement then ran against a map that never held it, and every identity was denied until a restart.  The
	//regression the review asked for, without OPC:  a soft-deleted resource with a direct grant, loaded, restored through the
	//listener's path, still resolves the grant.
	struct RestoringAuthorize final : Access::Authorize{ using Authorize::Authorize; using Authorize::UpdateResourceDeleted; };//the listener's protected entry, driven by the test.
	TEST( ConfigureReloadTests, LoadsRightsOnAnUnenforcedResource ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		const string slug{ "providerTypes" };//a synced table nothing here grants on but root.
		const UserPK user{ GetId(GetUser("unenforced-grantee", root)) };
		let resource = SelectResource( slug, root, true );
		ASSERT_FALSE( resource.empty() );
		const ResourcePK resourcePK{ GetId(resource) };
		let wasActive = resource.at("deleted").is_null();
		let grant = CreateAcl( user, ERights::Read, ERights::None, slug, root );
		if( wasActive )
			Delete( "resources", resourcePK, root );//the shipped state:  every row unenforced.

		let loaded = BlockAwait<ResourceLoadAwait,ResourcePermissions>( ResourceLoadAwait{QLPtr(), Schemas(), {}, system} );
		EXPECT_TRUE( std::ranges::any_of(loaded.Permissions, [&](let& kv){ return kv.second.ResourcePK==resourcePK; }) ) << "the load dropped the rights on the unenforced resource";

		auto authorizer = ms<RestoringAuthorize>( "access" );
		auto listener = ms<Access::AccessListener>( QLPtr() );
		reload( authorizer, listener );
		authorizer->UpdateResourceDeleted( resourcePK, "access", {}, true );//what AccessListener applies on restoreResource - the Enforced toggle.
		EXPECT_EQ( authorizer->Rights("access", slug, user), ERights::Read ) << "enforced live against rights that were never loaded";
		EXPECT_NO_THROW( authorizer->Test("access", slug, ERights::Read, user) );

		QL::Subscriptions::StopListen( listener );
		PurgeAcl( user, grant, root );
		if( wasActive )
			Restore( "resources", resourcePK, root );
	}

	//#292 (access-review4 #19):  a change made between a loader's read and the swap was applied to the cache the swap replaced, or, before
	//the first load, heard by no one.  Makes `change` once the query starting with `query` has its answer.
	struct ChangingQL final : ForwardingQL{
		ChangingQL( sp<Access::Authorize> authorizer )ι:ForwardingQL{ QLPtr() }, _authorizer{ move(authorizer) }{}
		α Authorizer()ε->Access::Authorize& override{ return *_authorizer; }//what a listener on this ql applies its events to.
		α AuthorizerPtr()ε->sp<Access::Authorize> override{ return _authorizer; }
		α QueryArray( string query, jobject vars, UserPK executer, bool returnRaw, SL sl )ε->up<TAwait<jarray>> override{
			let changes = _query.size() && query.starts_with( _query );
			if( query.starts_with("acl{") )
				++Loads;
			sp<TAwait<jarray>> inner{ ForwardingQL::QueryArray(move(query), move(vars), executer, returnRaw, sl) };
			return mu<CompletedAwait<jarray>>( [this, changes, inner]{
				auto rows = BlockAwait<TAwait<jarray>,jarray>( move(*inner) );
				if( changes ){
					_query.clear();
					_change();
				}
				return rows;
			}, sl );
		}
		α After( string query, function<void()> change )ι->void{ _query = move( query ); _change = move( change ); }
		std::atomic<uint> Loads{};
	private:
		sp<Access::Authorize> _authorizer;
		string _query;
		function<void()> _change;
	};
	TEST( ConfigureReloadTests, AChangeDuringALoadIsKept ){
		let root = GetRoot();
		const string slug{ "providerTypes" };//a synced table nothing here grants on but root.
		const UserPK user{ GetId(GetUser("load-window-grantee", root)) };
		let resource = SelectResource( slug, root, true );
		const ResourcePK resourcePK{ GetId(resource) };
		let wasDeleted = !resource.at("deleted").is_null();
		if( wasDeleted )
			Restore( "resources", resourcePK, root );

		auto authorizer = ms<Access::Authorize>( "access" );
		auto ql = ms<ChangingQL>( authorizer );
		auto listener = ms<Access::AccessListener>( ql );
		auto load = [&]( bool isReload ){ BlockAwait( ConfigureAwait{ql, Schemas(), authorizer, UserPK{UserPK::System}, listener, {}, isReload} ); };
		PermissionPK grant;
		auto rights = [&]{ return authorizer->Rights( "access", slug, user ); };

		ql->After( "acl{", [&]{ grant = CreateAcl( user, ERights::Read, ERights::None, slug, root ); } );
		load( false );
		EXPECT_EQ( rights(), ERights::Read ) << "granted once the first load had read the acl";

		ql->After( "acl{", [&]{
			let unknown = jobject{ {"id",0xFFFFFF}, {"allowed",underlying(ERights::All)} };
			listener->OnChange( jvalue{jobject{{"permissionRightUpdated", unknown}}}, (QL::SubscriptionId)underlying(ESubscription::Permission | ESubscription::Updated) );//the cache refuses it, and the revoke behind it still counts.
			PurgeAcl( user, grant, root );
			EXPECT_EQ( rights(), ERights::Read ) << "held until the snapshot is in";
		} );
		load( true );
		EXPECT_EQ( rights(), ERights::None ) << "revoked once the reload had read the acl";

		ql->After( "identities{", [&]{ grant = CreateAcl( user, ERights::Read, ERights::None, slug, root ); } );//the acl is read after it, so the snapshot has it too.
		load( true );
		EXPECT_EQ( rights(), ERights::Read );
		PurgeAcl( user, grant, root );
		EXPECT_EQ( rights(), ERights::None ) << "the grant was cached twice, so one revoke left it";

		QL::Subscriptions::StopListen( listener );
		if( wasDeleted )
			Delete( "resources", resourcePK, root );
	}

	//access-review4 B, step 3:  a change the cache can't apply left it behind the db until a restart.  It asks for a load, one for however
	//many ask before it runs, and one that fails as a load ends asks for another.
	TEST( ConfigureReloadTests, AChangeThatDoesNotApplyLoadsAgain ){
		let root = GetRoot();
		const string slug{ "providerTypes" };
		const UserPK user{ GetId(GetUser("load-again-grantee", root)) };
		let resource = SelectResource( slug, root, true );
		const ResourcePK resourcePK{ GetId(resource) };
		let wasDeleted = !resource.at("deleted").is_null();
		if( wasDeleted )
			Restore( "resources", resourcePK, root );

		auto authorizer = ms<Access::Authorize>( "access" );
		auto ql = ms<ChangingQL>( authorizer );
		auto listener = ms<Access::AccessListener>( ql );
		BlockAwait( ConfigureAwait{ql, Schemas(), authorizer, UserPK{UserPK::System}, listener, {}, true} );//unsubscribed, so it hears none of what follows.
		auto rights = [&]{ return authorizer->Rights( "access", slug, user ); };
		auto refused = [&]{ listener->OnChange( jvalue{jobject{{"permissionRightUpdated", jobject{{"id",0xFFFFFF}, {"allowed",1}}}}}, (QL::SubscriptionId)underlying(ESubscription::Permission | ESubscription::Updated) ); };
		auto idLess = [&]{ listener->OnChange( jvalue{jobject{{"userDeleted", jobject{}}}}, (QL::SubscriptionId)underlying(ESubscription::User | ESubscription::Deleted) ); };

		let grant = CreateAcl( user, ERights::Read, ERights::None, slug, root );
		ASSERT_EQ( rights(), ERights::None );
		for( uint i=0; i<3; ++i )
			EXPECT_THROW( refused(), Exception );
		EXPECT_TRUE( WaitUntil([&]{ return rights()==ERights::Read; }) ) << "refused, and not loaded again";
		EXPECT_EQ( ql->Loads, 2u ) << "one load for the three";

		PurgeAcl( user, grant, root );
		ql->After( "acl{", refused );
		idLess();
		EXPECT_TRUE( WaitUntil([&]{ return rights()==ERights::None; }) ) << "a change that names no row, and not loaded again";
		EXPECT_TRUE( WaitUntil([&]{ return ql->Loads==4u; }) ) << "refused as the load ended";

		listener->Shutdown( false, SRCE_CUR );
		EXPECT_TRUE( WaitUntil([&]{ //held while the last load still runs.
			try{ refused(); }
			catch( const Exception& ){ return true; }
			return false;
		}) );
		std::this_thread::sleep_for( 1500ms );
		EXPECT_EQ( ql->Loads, 4u ) << "loaded once shut down";
		if( wasDeleted )
			Delete( "resources", resourcePK, root );
	}

	//access-review4 #11:  a client holds its own schemas' resources.  One that moves into them comes with grants the event doesn't name,
	//so the client loads again;  an update that moves none is not its business.
	TEST( ConfigureReloadTests, AResourceMovedToASchemaIsLoadedWithItsGrants ){
		let root = GetRoot();
		const UserPK system{ UserPK::System };
		const string slug{ "reloadMoved" };
		for( let& v : QL().QuerySync<jarray>(Ƒ(R"(resources( slug:"{}" ){{ id }})", slug), {}, root) )//a previous run's.
			Purge( "resource", GetId(Json::AsObject(v)), system );
		QL().QuerySync<jvalue>( Ƒ(R"(mutation createResource( schemaName:"reloadElsewhere", name:"{0}", slug:"{0}", allowed:255 ))", slug), {}, system );
		const ResourcePK pk{ GetId(Json::AsObject(QL().QuerySync<jarray>(Ƒ(R"(resources( slug:"{}" ){{ id }})", slug), {}, root).at(0))) };
		const UserPK user{ GetId(GetUser("reload-moved-grantee", root)) };
		QL().QuerySync<jvalue>( Ƒ("mutation createAcl( identity:{{ id:{} }}, permissionRight:{{ allowed:2, resource:{{ id:{} }} }} )", user.Value, pk.Value), {}, system );
		auto update = [&]( sv set ){ QL().QuerySync<jvalue>( Ƒ("mutation updateResource( id:{}, {} )", pk.Value, set), {}, system ); };

		auto authorizer = ms<Access::Authorize>( "access" );
		auto ql = ms<ChangingQL>( authorizer );
		auto listener = ms<Access::AccessListener>( ql );
		BlockAwait( ConfigureAwait{ql, Schemas(), authorizer, system, listener, {}} );
		ASSERT_FALSE( authorizer->FindResource(pk) );
		update( R"(description:"another app's")" );
		update( R"(schemaName:"access")" );
		EXPECT_TRUE( WaitUntil([&]{ return authorizer->FindActiveResourcePK("access", slug, "")==pk; }) );
		EXPECT_EQ( authorizer->Rights("access", slug, user), ERights::Read ) << "the grant it came with";
		EXPECT_EQ( ql->Loads, 2u );

		update( R"(schemaName:"reloadElsewhere")" );
		EXPECT_FALSE( authorizer->FindActiveResourcePK("access", slug, "") ) << "moved away";

		listener->Shutdown( false, SRCE_CUR );
		Purge( "resource", pk, system );
		PurgeUser( user, root );
	}

	//The groups are a second read, after the identities':  a group made between the two failed the whole load, and a user made there was
	//cached as a member group, which no grant reaches.
	TEST( ConfigureReloadTests, AMemberMadeBetweenTheIdentityReadsIsKept ){
		let root = GetRoot();
		const string slug{ "providerTypes" };
		let resource = SelectResource( slug, root, true );
		const ResourcePK resourcePK{ GetId(resource) };
		let wasDeleted = !resource.at("deleted").is_null();
		if( wasDeleted )
			Restore( "resources", resourcePK, root );
		const GroupPK existing{ GetId(GetGroup("load-window-existing", root)) };
		let grant = CreateAcl( existing, ERights::Read, ERights::None, slug, root );

		auto authorizer = ms<Access::Authorize>( "access" );
		auto ql = ms<ChangingQL>( authorizer );
		auto listener = ms<Access::AccessListener>( ql );
		auto load = [&]( bool isReload ){ BlockAwait( ConfigureAwait{ql, Schemas(), authorizer, UserPK{UserPK::System}, listener, {}, isReload} ); };
		load( false );

		UserPK user; GroupPK created; PermissionPK createdGrant;
		ql->After( "identities{", [&]{
			user = UserPK{ GetId(GetUser("load-window-member", root)) };
			AddToGroup( existing, {user}, root );
		} );
		load( true );
		EXPECT_EQ( authorizer->Rights("access", slug, user), ERights::Read ) << "the member was not taken as a user";

		ql->After( "identities{", [&]{
			created = GroupPK{ GetId(GetGroup("load-window-created", root)) };
			AddToGroup( created, {user}, root );
			createdGrant = CreateAcl( created, ERights::Update, ERights::None, slug, root );
		} );
		load( true );
		EXPECT_EQ( authorizer->Rights("access", slug, user), ERights::Read | ERights::Update ) << "the group made during the load, and its grant";

		QL::Subscriptions::StopListen( listener );
		PurgeAcl( created, createdGrant, root );
		PurgeAcl( existing, grant, root );
		PurgeGroup( created, root );
		PurgeGroup( existing, root );
		PurgeUser( user, root );
		if( wasDeleted )
			Delete( "resources", resourcePK, root );
	}
}
#undef let