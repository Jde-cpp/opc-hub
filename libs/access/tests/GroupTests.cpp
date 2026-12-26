#include "gtest/gtest.h"
#include <jde/ql/ql.h>
#include <jde/ql/types/Introspection.h>
#include <jde/ql/QLAwait.h>
#include <jde/ql/types/TableQL.h>
#include <jde/ql/types/MutationQL.h>
#include <jde/fwk/str.h>
#include <jde/access/Authorize.h>
#include "globals.h"

#define let const auto
namespace Jde::Access::Tests{
	using namespace Json;
	class GroupTests : public ::testing::Test{
	protected:
		Ω SetUpTestCase()->void;
	};

	α GroupTests::SetUpTestCase()->void{
	}
	Ω IsMember( str slug, GroupPK child, UserPK executer )ε->bool{
		let group = SelectGroup( slug, executer, true );
		if( auto members = FindArray(group, "groupMembers"); members ){
			for( let& member : *members ){
				if( GetId(AsObject(member))==child.Value )
					return true;
			}
		}
		return false;
	}
	TEST_F( GroupTests, Fields ){
		//const QL::TableQL ql{ "" };
		let query = "{ __type(name: \"Group\") { fields { name type { name kind ofType{name kind ofType{name kind ofType{name kind}}} } } } }";
		let actual = QL().QuerySync( query, {}, GetRoot() );
		auto obj = Json::ReadJsonNet( Ƒ("{}/libs/access/config/access-ql.jsonnet", Process::GetEnv("JDE_DIR").value_or("./")) );
		QL::Introspection intro{ move(obj) };
		QL::RequestQL request = QL::Parse( query, {}, Schemas() );
		jobject expected = intro.Find("Group")->ToJson( request.Queries()[0].Tables[0] );
		ASSERT_EQ( serialize(actual), serialize(expected) );
	}

	TEST_F( GroupTests, Crud ){
		let group = GetGroup( "groupTest", GetRoot() );
		let id = GetId( group );

 		let update = Ƒ( "mutation updateGroup( \"id\":{}, \"name\":\"{}\" )", id, "newName" );
 		let updateJson = QL().QuerySync<jvalue>( update, {}, GetRoot() );
		ASSERT_TRUE( AsSV(SelectGroup("groupTest", GetRoot()), "name")=="newName" );

 		let del = Ƒ( "{{mutation deleteGroup(\"id\":{}) }}", id );
 		let deleteJson = QL().QuerySync<jvalue>( del, {}, GetRoot() );
		ASSERT_TRUE( SelectGroup("groupTest", GetRoot()).empty() );
		ASSERT_TRUE( !SelectGroup("groupTest", GetRoot(), true).empty() );

 		PurgeGroup( {id}, GetRoot() );
 		ASSERT_TRUE( SelectGroup("groupTest", GetRoot(), true).empty() );
	}
	//GroupAwait's id-only shortcut - meant for one group's members - also caught a list, so `groups{ id }` skipped the query
	//and answered {} whatever the table held:  a client counting groups read zero.
	TEST_F( GroupTests, ListOnlyIds ){
		let root = GetRoot();
		const GroupPK a{ GetId(GetGroup("listIdsA", root)) }, b{ GetId(GetGroup("listIdsB", root)) };
		let ids = QL().QuerySync<jvalue>( "groups{ id }", {}, root );
		ASSERT_TRUE( ids.is_array() ) << serialize( ids );
		flat_set<uint> found;
		for( let& row : ids.get_array() )
			found.emplace( GetId(AsObject(row)) );
		EXPECT_TRUE( found.contains(a.Value) && found.contains(b.Value) ) << serialize( ids );
		EXPECT_EQ( ids.get_array().size(), QL().QuerySync<jvalue>("groups{ id name }", {}, root).as_array().size() );
		PurgeGroup( a, root );
		PurgeGroup( b, root );
	}
	TEST_F( GroupTests, AddRemove ){
		let root = GetRoot();
		const GroupPK hrManagers{ GetId(GetGroup("HR-Managers", root)) };
		const UserPK manager{ GetId(GetUser("manager", root)) };
		RemoveFromGroup( hrManagers, {manager}, root );
		AddToGroup( hrManagers, {manager}, root );
		constexpr sv ql = "group(id:{}){{ groupMembers{{id name}} }}";
		ASSERT_EQ( Json::AsArray(QL().QuerySync( Ƒ(ql, hrManagers.Value), {}, root), "groupMembers").size(), 1 );

		const GroupPK hr{ GetId( GetGroup("HR", root) ) };
		const UserPK associate{ GetId( GetUser("associate", root) ) };
		RemoveFromGroup( hr, {hrManagers, associate}, root );
		AddToGroup( {hr}, {hrManagers, associate}, root );
		let members = QL().QuerySync( Ƒ(ql, hr.Value), {}, root );
		let array = Json::AsArray( members, "groupMembers" );
		ASSERT_EQ( array.size(), 2 );

		constexpr sv userQL = "user(id:{}){{ groups{{id name}} }}";
		ASSERT_EQ( Json::AsArray(QL().QuerySync(Ƒ(userQL, manager.Value), {}, root), "groups" ).size(), 1 );

		RemoveFromGroup( hr, {hrManagers, associate}, root );
		RemoveFromGroup( hrManagers, {manager}, root );
		PurgeGroup( hr, root );
		PurgeGroup( hrManagers, root );
		PurgeUser( associate, root );
		PurgeUser( manager, root );
	}

	//reviews-issue/317-deleted-rows.md #3:  UserAwait::GroupStatement filtered on the user's key alone, so
	//`user{ groups(deleted:null){…} }` returned the user's deleted groups too.
	TEST_F( GroupTests, UserGroupsTakeTheirOwnFilter ){
		let root = GetRoot();
		const GroupPK live{ GetId(GetGroup("user-groups-live", root)) }, gone{ GetId(GetGroup("user-groups-deleted", root)) };
		const UserPK user{ GetId(GetUser("user-groups-user", root)) };
		AddToGroup( live, {user}, root );
		AddToGroup( gone, {user}, root );
		Delete( "groups", gone.Value, root );

		let groupIds = [&]( sv key, sv args ){
			vector<uint> ids;
			for( let& group : Json::AsArray(QL().QuerySync(Ƒ("user( {} ){{ groups{}{{ id }} }}", key, args), {}, root), "groups") )
				ids.push_back( GetId(AsObject(group)) );
			std::ranges::sort( ids );
			return ids;
		};
		auto both = vector<uint>{ live.Value, gone.Value }; std::ranges::sort( both );
		for( let& key : {Ƒ("id:{}", user.Value), string{"slug:\"user-groups-user\""}} ){
			EXPECT_EQ( groupIds(key, "(deleted:null)"), vector<uint>{live.Value} ) << key;
			EXPECT_EQ( groupIds(key, R"((deleted:{"ne":null}))"), vector<uint>{gone.Value} ) << key;
			EXPECT_EQ( groupIds(key, ""), both ) << key;
		}

		Restore( "groups", gone.Value, root );
		RemoveFromGroup( live, {user}, root );
		RemoveFromGroup( gone, {user}, root );
		PurgeGroup( live, root );
		PurgeGroup( gone, root );
		PurgeUser( user, root );
	}

	//reviews-issue/317-deleted-rows.md #4:  `group(id:N, deleted:null){ id groupMembers{…} }` took the id-only shortcut, which never
	//selects the group - so a deleted group's members came back under a group the query had excluded.
	TEST_F( GroupTests, FilteredOutGroupHasNoMembers ){
		let root = GetRoot();
		const GroupPK group{ GetId(GetGroup("filtered-out-group", root)) };
		const UserPK member{ GetId(GetUser("filtered-out-group-user", root)) };
		AddToGroup( group, {member}, root );
		Delete( "groups", group.Value, root );

		let query = [&]( sv args, sv columns ){ return QL().QuerySync( Ƒ("group( id:{}{} ){{ {} groupMembers{{ id }} }}", group.Value, args, columns), {}, root ); };
		for( let columns : {"id", ""} ){
			EXPECT_TRUE( query(", deleted:null", columns).empty() ) << '"' << columns << '"';
			let found = query( R"(, deleted:{"ne":null})", columns );
			EXPECT_EQ( Json::AsArray(found, "groupMembers").size(), 1 ) << serialize( found );
			EXPECT_EQ( found.contains("id"), *columns!='\0' ) << serialize( found );
			let byKey = query( "", columns );
			EXPECT_EQ( Json::AsArray(byKey, "groupMembers").size(), 1 ) << serialize( byKey );
			EXPECT_EQ( byKey.contains("id"), *columns!='\0' ) << serialize( byKey );
		}

		Restore( "groups", group.Value, root );
		RemoveFromGroup( group, {member}, root );
		PurgeGroup( group, root );
		PurgeUser( member, root );
	}

	//reviews-issue/317-deleted-rows.md #11:  `group(slug:"x"){ id }` took the members shortcut and came back {}, so Upsert's probe
	//re-created a seeded group an admin had deleted, and died on the slug index.
	TEST_F( GroupTests, KeyOnlyIdQueryFindsTheGroup ){
		let root = GetRoot();
		const GroupPK group{ GetId(GetGroup("key-only-group", root)) };
		Delete( "groups", group.Value, root );
		for( let& key : {Ƒ("id:{}", group.Value), string{R"(slug:"key-only-group")"}} ){
			let row = QL().QuerySync( Ƒ("group( {} ){{ id }}", key), {}, root );
			EXPECT_EQ( Json::FindNumber<uint32>(row, "id").value_or(0), group.Value ) << key << ' ' << serialize( row );
		}
		PurgeGroup( group, root );
	}

	//reviews-issue/317-deleted-rows.md #9:  MembersStatement copied every group arg onto group_members, so `groups(name:"ops")` kept
	//only the members whose own name was ops.
	TEST_F( GroupTests, GroupFilterIsNotTheMembers ){
		let root = GetRoot();
		let groupRow = GetGroup( "group-filter-group", root );
		const GroupPK group{ GetId(groupRow) };
		const UserPK member{ GetId(GetUser("group-filter-member", root)) };
		AddToGroup( group, {member}, root );

		let groups = QL().QuerySync<jarray>( Ƒ(R"(groups( name:"{}" ){{ id groupMembers{{ id }} }})", Json::AsString(groupRow, "name")), {}, root );
		ASSERT_EQ( groups.size(), 1 ) << serialize( groups );
		let members = Json::AsArray( groups[0].as_object(), "groupMembers" );
		ASSERT_EQ( members.size(), 1 ) << serialize( groups );
		EXPECT_EQ( GetId(members[0].as_object()), member.Value );

		RemoveFromGroup( group, {member}, root );
		PurgeGroup( group, root );
		PurgeUser( member, root );
	}

	//access-review4 #22:  children are matched to their parent by its id, and with none asked for the first row took every row's.
	TEST_F( GroupTests, ChildrenOfARowWithoutItsIdAreItsOwn ){
		let root = GetRoot();
		const array<GroupPK,2> groups{ GroupPK{GetId(GetGroup("no-id-group-a", root))}, GroupPK{GetId(GetGroup("no-id-group-b", root))} };
		const array<UserPK,2> users{ UserPK{GetId(GetUser("no-id-user-a", root))}, UserPK{GetId(GetUser("no-id-user-b", root))} };
		for( uint i=0; i<2; ++i )
			AddToGroup( groups[i], {users[i]}, root );
		let expect = [&]( str parent, str child, const array<uint,2>& children ){
			let args = Ƒ( R"(slug:["no-id-{0}-a","no-id-{0}-b"])", parent );
			let ids = [&]( const jobject& row ){
				vector<uint> y;
				for( let& o : AsArray(row, child) )
					y.push_back( GetId(AsObject(o)) );
				return y;
			};
			let named = QL().QuerySync<jarray>( Ƒ("{}s( {} ){{ slug {}{{ id }} }}", parent, args, child), {}, root );
			ASSERT_EQ( named.size(), 2u ) << serialize( named );
			for( let& v : named ){
				let& row = AsObject( v );
				EXPECT_EQ( ids(row), vector<uint>{children[AsSV(row, "slug").ends_with('a') ? 0 : 1]} ) << serialize( row );
				EXPECT_FALSE( row.contains("id") ) << "not asked for:  " << serialize( row );
			}
			let bare = QL().QuerySync<jvalue>( Ƒ("{}s( {} ){{ {}{{ id }} }}", parent, args, child), {}, root );
			ASSERT_TRUE( bare.is_array() && bare.get_array().size()==2 ) << "asked for its children alone:  " << serialize( bare );
			for( let& v : bare.get_array() )
				EXPECT_TRUE( ids(AsObject(v)).size()==1 && !AsObject(v).contains("id") ) << serialize( v );
			for( let columns : {"slug", ""} ){//the one row of a filter that is no key.
				let one = QL().QuerySync( Ƒ("{}( {} ){{ {} {}{{ id }} }}", parent, args, columns, child), {}, root );
				EXPECT_EQ( ids(one).size(), 1u ) << serialize( one );
			}
		};
		expect( "group", "groupMembers", {users[0].Value, users[1].Value} );
		expect( "user", "groups", {groups[0].Value, groups[1].Value} );
		let gone = QL().QuerySync<jvalue>( Ƒ(R"(user( id:{}, deleted:{{"ne":null}} ){{ groups{{ id }} }})", users[0].Value), {}, root );
		EXPECT_FALSE( gone.is_object() && gone.get_object().contains("groups") ) << "a user the filter leaves out:  " << serialize( gone );

		for( uint i=0; i<2; ++i ){
			RemoveFromGroup( groups[i], {users[i]}, root );
			PurgeGroup( groups[i], root );
			PurgeUser( users[i], root );
		}
	}

	//ql-review3 #13: QL::getChildParentParams accepts the map parent column's json name as well as "id", but the group hook of
	//the day read only "id", with AsNumber, inside a noexcept frame, so `addGroup( identityId:N, memberId:[M] )` from anyone
	//holding Update on groups terminated the server.  GroupAddMAwait reads both spellings.
	TEST_F( GroupTests, AddByParentColumnName ){
		let root = GetRoot();
		const GroupPK group{ GetId(GetGroup("review13-group", root)) };
		const UserPK member{ GetId(GetUser("review13-member", root)) };
		RemoveFromGroup( group, {member}, root );

		EXPECT_NO_THROW( QL().QuerySync<jvalue>(Ƒ("mutation addGroup( identityId:{}, memberId:[{}] )", group.Value, member.Value), {}, root) );
		EXPECT_TRUE( IsMember("review13-group", GroupPK{member.Value}, root) ) << "identityId has to mean what id means";

		RemoveFromGroup( group, {member}, root );
		PurgeGroup( group, root );
		PurgeUser( member, root );
	}

	//access-review4 #10:  ...and the event carried the client's spelling, of which the caches read `id` alone:  a member removed by
	//`identityId` kept what the group passes on until a restart, and with both sent the cache changed the other group.
	TEST_F( GroupTests, AChangeByParentColumnNameReachesTheCache ){
		let root = GetRoot();
		RestoreResource( "roles", root );
		const GroupPK group{ GetId(GetGroup("review4-10-group", root)) };
		const GroupPK other{ GetId(GetGroup("review4-10-other", root)) };
		const UserPK member{ GetId(GetUser("review4-10-member", root)) };
		let grant = CreateAcl( group, ERights::Read, ERights::None, "roles", root );
		let rights = [&]{ return Authorizer()->Rights( "access", "roles", member ); };
		let mutate = [&]( string ql ){ QL().QuerySync<jvalue>( "mutation "+ql, {}, root ); };
		ASSERT_EQ( rights(), ERights::None );

		mutate( Ƒ("addGroup( identityId:{}, memberId:[{}] )", group.Value, member.Value) );
		EXPECT_EQ( rights(), ERights::Read );
		mutate( Ƒ("removeGroup( identityId:{}, memberId:[{}] )", group.Value, member.Value) );
		EXPECT_EQ( rights(), ERights::None );
		mutate( Ƒ("addGroup( id:{}, identityId:{}, memberId:[{}] )", other.Value, group.Value, member.Value) );
		EXPECT_EQ( rights(), ERights::Read ) << "identityId's group is the one written";

		RemoveFromGroup( group, {member}, root );
		PurgeAcl( group, grant, root );
		PurgeGroup( group, root );
		PurgeGroup( other, root );
		PurgeUser( member, root );
	}

	//and neither spelling present is an error the caller receives, not a noexcept frame going down with it.  GroupAddMAwait
	//leaves an add that names no group to the stock op, so the ql validator's message (getChildParentParams) is the one that
	//arrives.
	TEST_F( GroupTests, AddWithNoParentIdThrows ){
		let root = GetRoot();
		const UserPK member{ GetId(GetUser("review13-orphan", root)) };
		try{
			QL().QuerySync<jvalue>( Ƒ("mutation addGroup( memberId:[{}] )", member.Value), {}, root );
			ADD_FAILURE() << "expected a throw";
		}
		catch( const Exception& e ){
			EXPECT_NE( string{e.what()}.find("identityId"), string::npos ) << e.what(); //named, delivered, and not a terminate.
		}
		PurgeUser( member, root );
	}

	TEST_F( GroupTests, Recursion ){
		const GroupPK groupA{ GetId(GetGroup("groupA", GetRoot())) };
		const GroupPK groupB{ GetId(GetGroup("groupB", GetRoot())) };
		if( !IsMember( "groupA", groupB, GetRoot()) )
			AddToGroup( groupA, {groupB}, GetRoot() );
		const GroupPK groupC{ GetId(GetGroup("groupC", GetRoot())) };
		if( !IsMember( "groupB", groupC, GetRoot()) )
			AddToGroup( groupB, {groupC}, GetRoot() );

		const GroupPK groupD{ GetId(GetGroup("groupD", GetRoot())) };
		EXPECT_THROW( AddToGroup( groupD, {groupD}, GetRoot() ), Exception );
		if( !IsMember( "groupC", groupD, GetRoot()) )
			AddToGroup( groupC, {groupD}, GetRoot() );
		EXPECT_THROW( AddToGroup( groupD, {groupA}, GetRoot() ), Exception );
		//TODO test implement deleted members.
	}

	//access-review3 #8's other half:  the hook's key set had diverged from getChildParentParams' (`id` only against either), so a
	//fix that merely swallowed the throw would have skipped TestAddGroupMember for the `identityId` spelling and let a cycle in.
	//The ancestry check has to fire under either spelling.
	TEST_F( GroupTests, AncestryCheckFiresByParentColumnName ){
		let root = GetRoot();
		const GroupPK outer{ GetId(GetGroup("review8-outer", root)) };
		const GroupPK inner{ GetId(GetGroup("review8-inner", root)) };
		if( !IsMember("review8-outer", inner, root) )
			AddToGroup( outer, {inner}, root );
		EXPECT_THROW( QL().QuerySync<jvalue>(Ƒ("mutation addGroup( identityId:{}, memberId:[{}] )", inner.Value, outer.Value), {}, root), Exception ); //outer into inner - its own ancestor.
		EXPECT_FALSE( IsMember("review8-inner", outer, root) ) << "the cycle must not have been written";
		EXPECT_THROW( QL().QuerySync<jvalue>(Ƒ("mutation addGroup( identityId:{}, memberId:[{}] )", inner.Value, inner.Value), {}, root), Exception ); //itself.
		//qlhook-removal #3:  both spellings, naming different groups.  The stock add writes identityId's, so that is the one judged -
		//"id" first judged outer, and inner was written a member of itself.
		EXPECT_THROW( QL().QuerySync<jvalue>(Ƒ("mutation addGroup( id:{}, identityId:{}, memberId:[{}] )", outer.Value, inner.Value, inner.Value), {}, root), Exception );
		EXPECT_FALSE( IsMember("review8-inner", inner, root) ) << "a group must not have been written a member of itself";
		RemoveFromGroup( outer, {inner}, root );
		PurgeGroup( inner, root );
		PurgeGroup( outer, root );
	}

	//access-review3 #9 (ql-review3 #5):  GroupAwait::Select adds is_group through TableQL::AddFilter, whose as_object() on a
	//client-supplied `filter` arg was a terminate.  Refused as an unknown column now.
	TEST_F( GroupTests, ScalarFilterArgIsRefusedNotFatal ){
		EXPECT_THROW( QL().QuerySync<jarray>("groups( filter:\"x\" ){ id }", {}, GetRoot()), Exception );
	}

	//GroupAwait::Select redirects the list to identities, but the redirect used to rename only the json name and leave the
	//query's table on access_groups - the member map, one row per member - so SelectStatement joined it back to its identities
	//base and a two-member group came back as two identical rows on /access/groups.
	TEST_F( GroupTests, MultiMemberGroupIsOneListRow ){
		let root = GetRoot();
		const GroupPK group{ GetId(GetGroup("list-fanout", root)) };
		const UserPK first{ GetId(GetUser("list-fanout-a", root)) };
		const UserPK second{ GetId(GetUser("list-fanout-b", root)) };
		AddToGroup( group, {first, second}, root );

		let rows = QL().QuerySync<jarray>( "groups( limit:100 ){ id name slug }", {}, root );
		uint count{};
		for( let& row : rows )
			count += GetId( AsObject(row) )==group.Value;
		EXPECT_EQ( count, 1u ) << serialize( rows );

		RemoveFromGroup( group, {first, second}, root );
		PurgeGroup( group, root );
		PurgeUser( first, root );
		PurgeUser( second, root );
	}

	//GroupAwait::Select moves _query into the identities query, then MembersStatement copied the group filter off it - an empty
	//jobject by then.  The members query ran unfiltered, and addMembers' in-memory filter needs the group's id in the result, so
	//`group( id:A ){ name groupMembers{ id } }` came back with every group's members.
	TEST_F( GroupTests, MembersStayWithTheirGroup ){
		let root = GetRoot();
		const GroupPK a{ GetId(GetGroup("members-own-a", root)) }, b{ GetId(GetGroup("members-own-b", root)) };
		const UserPK aMember{ GetId(GetUser("members-own-a-user", root)) }, bMember{ GetId(GetUser("members-own-b-user", root)) };
		AddToGroup( a, {aMember}, root );
		AddToGroup( b, {bMember}, root );

		for( let& key : {Ƒ("id:{}", a.Value), string{"slug:\"members-own-a\""}} ){
			let group = QL().QuerySync( Ƒ("group( {} ){{ name groupMembers{{ id }} }}", key), {}, root );
			vector<uint> ids;
			if( let members = FindArray(group, "groupMembers"); members ){
				for( let& member : *members )
					ids.push_back( GetId(AsObject(member)) );
			}
			EXPECT_EQ( ids, vector<uint>{aMember.Value} ) << key << ": " << serialize( group );
		}

		RemoveFromGroup( a, {aMember}, root );
		RemoveFromGroup( b, {bMember}, root );
		PurgeGroup( a, root );
		PurgeGroup( b, root );
		PurgeUser( aMember, root );
		PurgeUser( bMember, root );
	}
}