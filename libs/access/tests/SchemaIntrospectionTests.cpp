//ql-review3 #31: `__schema{ mutationType{…} }` could never answer.  LoadTables binds __schema to whatever table sorts first
//(access `acl`), which CustomQuery then claimed as an acl query - "query not implemented"; had it got past that,
//ColumnQL::QLType throws for users.password (VarBinary) and killed the document; and QuerySchema returned the *inner*
//mutationType, so a client reading data.__schema.mutationType.fields got a TypeError.
#include "gtest/gtest.h"
#include <jde/db/meta/AppSchema.h>
#include <jde/db/meta/Table.h>
#include <jde/ql/ql.h>
#include "globals.h"

#define let const auto

namespace Jde::Access::Tests{
	TEST( SchemaIntrospectionTests, MutationTypeAnswersWithItsWrapper ){
		let y = QL().QuerySync( "__schema{ mutationType{ name fields{ name args{ name defaultValue type{ name } } } } }", {}, GetRoot() );
		let& mutationType = Json::AsObject( y, "mutationType" );//the wrapper the client reads, not its contents.
		EXPECT_EQ( Json::AsSV(mutationType, "name"), "Mutation" );

		let& fields = Json::AsArray( mutationType, "fields" );
		ASSERT_FALSE( fields.empty() );
		flat_set<string> names;
		for( let& f : fields )
			names.emplace( Json::AsString(Json::AsObject(f), "name") );
		EXPECT_TRUE( names.contains("updateUser") ) << "users is a plain table - it has to advertise the crud verbs";
		EXPECT_TRUE( names.contains("purgeUser") );

		//users.password is VarBinary, which graphql has no spelling for:  the column is left out, the document survives.
		for( let& f : fields ){
			let& o = Json::AsObject( f );
			if( Json::AsSV(o, "name")!="updateUser" )
				continue;
			for( let& arg : Json::AsArray(o, "args") )
				EXPECT_NE( Json::AsSV(Json::AsObject(arg), "name"), "password" ) << serialize( o );
		}
	}

	//ql-review3 #41: the document advertised `insert{Type}`, which is not one of MutationQLNames' ten verbs - and because
	//IsMutation("insertUser") is false, such a call was not even routed to LoadMutations;  it went to LoadTables as a query.
	//The `field["name"] = Ƒ("create{}")` above the lambda was the intended spelling and was never pushed.  Everything the
	//schema advertises has to be something the parser it advertises itself to will accept.
	TEST( SchemaIntrospectionTests, EveryAdvertisedMutationIsAVerbTheParserAccepts ){
		let y = QL().QuerySync( "__schema{ mutationType{ fields{ name } } }", {}, GetRoot() );
		let& fields = Json::AsArray( Json::AsObject(y, "mutationType"), "fields" );
		ASSERT_FALSE( fields.empty() );
		flat_set<string> names;
		for( let& f : fields )
			names.emplace( Json::AsString(Json::AsObject(f), "name") );
		for( let& name : names ){
			EXPECT_TRUE( QL::MutationQL::IsMutation(name) ) << name << " is not routed to LoadMutations at all";
			EXPECT_NO_THROW( QL::MutationQL::ParseCommand(name) ) << name;
		}
		EXPECT_TRUE( names.contains("createUser") ) << Str::Join( names, "," );
		EXPECT_FALSE( names.contains("insertUser") ) << Str::Join( names, "," );

		//Not this finding, and pinned as it behaves so a fix shows up here:  `acl` singularises to `Ac` - JsonName strips the
		//trailing 'l' as though it were a plural - so createAc/purgeAc/... are advertised.  They are legal verbs, which is why
		//the loop above passes, and DB::Names reads `ac` back as `acl`.  A naming defect, not a verb one.  No deleteAc since
		//#429:  acl has no `deleted`.
		EXPECT_TRUE( names.contains("purgeAc") ) << Str::Join( names, "," );
		EXPECT_FALSE( names.contains("deleteAc") ) << Str::Join( names, "," );
	}

	Ω fieldArgs( sv root )ε->flat_map<string,flat_set<string>>{
		let y = QL().QuerySync( Ƒ("__schema{{ {}{{ fields{{ name args{{ name }} }} }} }}", root), {}, GetRoot() );
		flat_map<string,flat_set<string>> fields;
		for( let& f : Json::AsArray(Json::AsObject(y, root), "fields") ){
			auto& args = fields[Json::AsString(Json::AsObject(f), "name")];
			for( let& arg : Json::AsArray(Json::AsObject(f), "args") )
				args.emplace( Json::AsString(Json::AsObject(arg), "name") );
		}
		return fields;
	}
	Ω join( const flat_map<string,flat_set<string>>& fields )ι->string{
		vector<string> names;
		for( let& kv : fields )
			names.push_back( kv.first );
		return Str::Join( names, "," );
	}

	//#429, the converse of the test above:  every verb the engine takes for a table is advertised.  A map table had its add and
	//remove alone, so `groups` left out createGroup, updateGroup, deleteGroup, restoreGroup and purgeGroup, each of which GroupTests
	//sends (TestCrud, TestPurge) - a group is an identities row, which `groups` extends.  The shape rules are spelled here apart
	//from the document's:  an update or a purge takes the row's one key (UpdateAwait, PurgeAwait), a delete or a restore sets
	//`deleted` (UpdateAwait), an add or a remove is a map's (AddRemoveAwait).
	TEST( SchemaIntrospectionTests, EveryVerbTheEngineTakesForATableIsAdvertised ){
		let mutations = fieldArgs( "mutationType" );
		for( let name : {"createGroup", "updateGroup", "deleteGroup", "restoreGroup", "purgeGroup", "addGroup", "removeGroup"} )
			EXPECT_TRUE( mutations.contains(name) ) << name << " of " << join( mutations );
		using enum QL::EMutationQL;
		const flat_set<string> declared{ "addRole", "removeRole", "createAc", "purgeAc", "updateProfile" };//custom mutations' (ACustomMutationIsDeclared).
		uint tables{};
		for( let& schema : Schemas() ){
			for( let& [_,table] : schema->Tables ){
				++tables;
				auto root = table;
				while( root->Extends )
					root = root->Extends;
				let hasKey = root->SurrogateKeys.size()==1;
				for( let verb : {Create, Update, Delete, Restore, Purge, Add, Remove} ){
					let shape = verb==Create
						|| ( (verb==Update || verb==Purge) && hasKey )
						|| ( (verb==Delete || verb==Restore) && table->FindColumn("deleted") )
						|| ( (verb==Add || verb==Remove) && table->Map );
					let name = Ƒ( "{}{}", QL::MutationQLNames[underlying(verb)].Verb, table->JsonName() );
					if( declared.contains(name) )
						continue;
					sp<DB::Table> parsed;//none for `seeds`:  DB::Names reads `seed` as a plural, so no command names the table.
					try{
						parsed = QL::ParseM( Ƒ("{}( id:1 )", name), {}, Schemas() ).DBTable;
					}
					catch( const Exception& )
					{}
					EXPECT_EQ( mutations.contains(name), shape && parsed==table ) << name;
				}
				for( let verb : {Start, Stop, Execute} )//the parser reads them, and nothing answers them for a table.
					EXPECT_FALSE( mutations.contains(Ƒ("{}{}", QL::MutationQLNames[underlying(verb)].Verb, table->JsonName())) ) << table->Name;
			}
		}
		EXPECT_GT( tables, 10u );
		EXPECT_FALSE( mutations.contains("createSeed") ) << "advertised until #429, and refused:  Could not find table 'seed'";
		EXPECT_FALSE( mutations.contains("addUser") ) << "users is no map";
		EXPECT_FALSE( mutations.contains("deleteProviderType") ) << "provider_types has no `deleted`";
		EXPECT_FALSE( mutations.contains("purgeProfile") ) << "ProfileAwait takes a create and an update";
		EXPECT_FALSE( mutations.contains("updateAc") ) << "a grant is purged and made again";

		EXPECT_EQ( Str::Join(mutations.at("updatePermissionRight"), ","), "allowed,denied,id" ) << "PermissionRightMAwait refuses a resourceId";
		//what the others of AdminWriteAwait.cpp take, by name:  a column their tables gain is one to name there, or to refuse here.
		EXPECT_EQ( Str::Join(mutations.at("createResource"), ","), "allowed,attributes,criteria,description,name,schemaName,slug" );
		EXPECT_EQ( Str::Join(mutations.at("updateResource"), ","), "allowed,attributes,criteria,description,id,name,schemaName,slug" );
		EXPECT_EQ( Str::Join(mutations.at("createProvider"), ","), "providerType,slug" );

		//a group's create and update set the identity's columns, its add and remove the map's.
		let& create = mutations.at( "createGroup" );
		EXPECT_TRUE( create.contains("name") && create.contains("slug") ) << Str::Join( create, "," );
		EXPECT_FALSE( create.contains("memberId") || create.contains("identityId") || create.contains("id") ) << Str::Join( create, "," );
		for( let name : {"createUser", "createGroup", "updateUser", "updateGroup"} )
			EXPECT_FALSE( mutations.at(name).contains("isGroup") ) << name;
		EXPECT_TRUE( mutations.at("updateGroup").contains("id") );
		EXPECT_EQ( Str::Join(mutations.at("addGroup"), ","), "id,identityId,memberId" );
		EXPECT_EQ( Str::Join(mutations.at("purgeGroup"), ","), "id" );
		EXPECT_EQ( Str::Join(mutations.at("deleteGroup"), ","), "id,slug" );
	}

	//#429:  what a table's shape can't say, access-ql.jsonnet's `Mutation` declares - roles has procs and no map, and RoleMAwait
	//answers its add and remove.
	TEST( SchemaIntrospectionTests, ACustomMutationIsDeclared ){
		let mutations = fieldArgs( "mutationType" );
		for( let name : {"addRole", "removeRole"} ){
			ASSERT_TRUE( mutations.contains(name) ) << name << " of " << join( mutations );
			EXPECT_TRUE( mutations.at(name).contains("id") ) << name;
		}
		EXPECT_EQ( Str::Join(mutations.at("updateProfile"), ","), "url,value" );
		for( let name : {"createAc", "purgeAc"} )
			EXPECT_EQ( Str::Join(mutations.at(name), ","), "identity,permissionRight,role" ) << name << ":  what AclQLAwait reads, not acl's columns";
	}

	//#429:  queryType and subscriptionType threw "Only mutationType implemented for __schema".
	TEST( SchemaIntrospectionTests, QueryAndSubscriptionTypesAnswer ){
		let queries = fieldArgs( "queryType" );
		for( let name : {"users", "user", "groups", "group", "roles", "acl", "groupMembers"} )
			EXPECT_TRUE( queries.contains(name) ) << name << " of " << join( queries );
		EXPECT_FALSE( queries.contains("usersQl") ) << "the view `users` reads through is no query of its own";
		EXPECT_TRUE( queries.at("users").contains("loginName") ) << "a filter is the view's column:  " << Str::Join( queries.at("users"), "," );
		EXPECT_FALSE( queries.at("users").contains("password") );
		let subscriptions = fieldArgs( "subscriptionType" );
		for( let name : {"userCreated", "userDeleted", "groupAdded", "groupRemoved", "roleUpdated", "roleAdded", "roleRemoved", "acCreated", "acPurged"} )//a declared mutation's too, which AccessListener hears.
			EXPECT_TRUE( subscriptions.contains(name) ) << name << " of " << join( subscriptions );
		EXPECT_FALSE( subscriptions.contains("userAdded") );
		EXPECT_FALSE( subscriptions.contains("profilePurged") || subscriptions.contains("acUpdated") ) << "no such mutation";
		EXPECT_FALSE( subscriptions.contains("profileCreated") || subscriptions.contains("profileUpdated") ) << "ProfileAwait publishes nothing";
		EXPECT_ANY_THROW( QL().QuerySync("__schema{ types{ name } }", {}, GetRoot()) );
	}
}