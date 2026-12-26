//A create makes its own row and the one it extends.  An object naming another table made a row there too, first for a caller with no
//Create on it (ql-review3 #11), then as the system where a create is rerun as it (access-review4 #1).  It is refused, whoever asks.
#include "gtest/gtest.h"
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include "globals.h"

#define let const auto

namespace Jde::Access::Tests{
	struct NestedCreateTests : ::testing::Test{
		Ω expectRefused( str mutation, sv why, UserPK executer )->void{
			try{
				QL().QuerySync<jvalue>( mutation, {}, executer );
				ADD_FAILURE() << "the nested row was taken:  " << mutation;
			}
			catch( const Exception& e ){
				EXPECT_NE( string{e.what()}.find(why), string::npos ) << mutation << " - " << e.what();
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << mutation;
			}
		}
		Ω exists( sv table, str slug )ε->bool{ return !Select( table, slug, GetRoot(), "id", true ).empty(); }
	};

	TEST_F( NestedCreateTests, ACreateNestsNoRow ){
		const GroupPK group{ GetId(GetGroup("nested-group", GetRoot())) };
		constexpr sv user{ R"(mutation createUser( name:"nested", slug:"nested", loginName:"nested", providerId:1, {} ))" };
		const UserPK system{ UserPK::System };//every table is its to write.
		expectRefused( Ƒ(user, Ƒ("group:{{ id:{} }}", group.Value)), "'group' can't be nested in a create", system );
		expectRefused( Ƒ(user, Ƒ("identity:{{ id:{} }}", group.Value)), "'identity' can't be nested in a create", system );
		expectRefused( Ƒ(user, Ƒ(R"(provider:{{ slug:"nested", providerType:{} }})", underlying(EProviderType::OpcServer))), "'provider' can't be nested in a create", system );
		expectRefused( R"(mutation createGroup( name:"nested", slug:"nested", role:{ name:"nested", slug:"nested" } ))", "'role' can't be nested in a create", system );
		for( let table : {"user", "group", "role"} )
			EXPECT_FALSE( exists(table, "nested") ) << table;
		PurgeGroup( group, GetRoot() );
	}

	//createResource checks its caller for the schema it names, one nobody administers here, and is rerun as the system with the args
	//named for it.
	TEST_F( NestedCreateTests, AnAdminGatedCreateNestsNoRow ){
		const UserPK intruder{ GetId(Get("user", "nested-intruder", GetRoot())) };
		let held = GetId( Get("role", "nested-held", GetRoot()) );
		let owner = GetId( Get("role", "nested-owner", GetRoot()) );
		constexpr sv create{ R"(mutation createResource( schemaName:"nested", name:"nested", slug:"nested", {} ))" };
		expectRefused( Ƒ(create, R"(role:{ name:"nested-evil", slug:"nested-evil" })"), "takes only schemaName, name, slug, attributes, description, criteria, allowed, not 'role'", intruder );
		expectRefused( Ƒ(create, Ƒ("roleMember:{{ roleId:{}, memberId:{} }}", held, owner)), "not 'roleMember'", intruder );
		EXPECT_FALSE( exists("role", "nested-evil") );
		EXPECT_FALSE( exists("resource", "nested") );
		let& members = *GetTable( "role_members" );
		EXPECT_EQ( members.Schema->DS()->ScalerSync<uint>({Ƒ("select count(*) from {} where role_id=?", members.SqlName()), {DB::Value{held}}}), 0u );
		Purge( "roles", held, GetRoot() );
		Purge( "roles", owner, GetRoot() );
		PurgeUser( intruder, GetRoot() );
	}
}