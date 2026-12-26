//access-review4 #21:  what one access mutation writes lands together or not at all.  A trigger fails a later statement of each.
#include <absl/cleanup/cleanup.h>
#include "gtest/gtest.h"
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/access/Authorize.h>
#include "globals.h"

#define let const auto

namespace Jde::Access::Tests{
	struct TransactionTests : ::testing::Test{
		//A trigger that fails each `op` on `table` until the end of the scope, `condition` spelling the row as `$row`.
		Ω Failing( str table, sv op, string condition )ε{
			let name = GetTable( table )->SqlName();
			let& syntax = DS().Syntax();
			let sqlServer = syntax.HasProcs() && !syntax.HasUnsigned();
			let when = Str::Replace( condition, "$row.", sqlServer ? "" : op=="delete" ? "old." : "new." );
			DS().ExecuteSync( {sqlServer
				? Ƒ( "create trigger access_tests_fail on {} for {} as if exists( select 1 from {} where {} ) begin rollback transaction; throw 50000, 'refused by the test', 1; end", name, op, op=="delete" ? "deleted" : "inserted", when )
				: syntax.HasProcs()
					? Ƒ( "create trigger access_tests_fail before {} on {} for each row begin if {} then signal sqlstate '45000' set message_text='refused by the test'; end if; end", op, name, when )
					: Ƒ( "create trigger access_tests_fail before {} on {} when {} begin select raise(abort, 'refused by the test'); end", op, name, when )} );
			return absl::Cleanup{ [trigger=name.substr(0, name.find('.')+1)+"access_tests_fail"]{
				try{ DS().ExecuteSync( {"drop trigger "+trigger} ); }catch( const std::exception& e ){ ADD_FAILURE() << "the trigger wasn't dropped:  " << e.what(); }
			} };
		}
		Ω Mutate( string ql, UserPK executer=GetRoot() )ε->jvalue{ return QL().QuerySync<jvalue>( move(ql), {}, executer ); }
		Ω ExpectFails( str ql, UserPK executer=GetRoot() )->void{
			try{
				Mutate( ql, executer );
				ADD_FAILURE() << "accepted:  " << ql;
			}
			catch( const Exception& e ){
				EXPECT_NE( string{e.what()}.find("refused by the test"), string::npos ) << ql << " - " << e.what();
			}
		}
		Ω Count( str table, sv where="1=1" )ε->uint{ return DS().ScalerSync<uint>( {Ƒ("select count(*) from {} where {}", GetTable(table)->SqlName(), where)} ); }
		Ω Role( str slug )ε->RolePK{ return RolePK{ GetId(Get("role", slug, GetRoot())) }; }
		α SetUp()->void override{ RestoreResource( "groups", GetRoot() ); }
	};

	TEST_F( TransactionTests, ARolesMembersLandTogether ){
		let parent = Role( "txMembersParent" ), first = Role( "txMembersFirst" ), second = Role( "txMembersSecond" );
		let mutation = [&]( sv op ){ return Ƒ( "{}Role( id:{}, role:{{ id:[{},{}] }} )", op, parent.Value, first.Value, second.Value ); };
		let members = [&]{ return Count( "role_members", Ƒ("role_id={}", parent.Value) ); };
		let ofSecond = Ƒ( "$row.member_id={}", second.Value );
		{
			let failing = Failing( "role_members", "insert", ofSecond );
			ExpectFails( mutation("add") );
		}
		EXPECT_EQ( members(), 0u ) << "a member of a refused add stayed";
		EXPECT_NO_THROW( Mutate(mutation("add")) ) << "the member the cache doesn't have blocks the retry";
		EXPECT_EQ( members(), 2u );
		{
			let failing = Failing( "role_members", "delete", ofSecond );
			ExpectFails( mutation("remove") );
		}
		EXPECT_EQ( members(), 2u ) << "a member of a refused remove went";
		EXPECT_TRUE( Authorizer()->IsRoleMember(parent, first) );
		for( let role : {parent, first, second} )
			Purge( "role", role.Value, GetRoot() );
	}

	//access_role_add and access_role_remove are one statement to sqlite, and several, each committed, to MySQL and SQL Server.
	TEST_F( TransactionTests, ARolesPermissionIsWhole ){
		let role = Role( "txPermission" );
		let add = Ƒ( R"(addRole( id:{}, permissionRight:{{ allowed:1, denied:0, resource:{{ schemaName:"access", slug:"groups", criteria:"txPermission" }} }} ){{ permissionRight{{ id }} }})", role.Value );
		let ofRole = Ƒ( "$row.role_id={}", role.Value );
		let rows = [&]{ return array<uint,4>{ Count("resources", "criteria='txPermission'"), Count("permissions"), Count("permission_rights"), Count("role_members") }; };
		let before = rows();
		EXPECT_EQ( before[0], 0u );
		{
			let failing = Failing( "role_members", "insert", ofRole );
			ExpectFails( add );
		}
		EXPECT_EQ( rows(), before ) << "a refused grant left its resource, enforced, or its permission";
		let permission = Json::AsNumber<PermissionPK::Type>( Json::AsObject(Mutate(add)), "permissionRight/id" );
		let granted = rows();
		{
			let failing = Failing( "role_members", "delete", ofRole );
			ExpectFails( Ƒ("removeRole( id:{}, permissionRight:{{ id:{} }} )", role.Value, permission), {UserPK::System} );//nobody administers the resource the grant made.
		}
		EXPECT_EQ( rows(), granted ) << "a refused remove took the permission's rights";
		Purge( "role", role.Value, GetRoot() );
		Purge( "resource", DS().ScalerSync<uint>({Ƒ("select resource_id from {} where criteria='txPermission'", GetTable("resources")->SqlName())}), UserPK{UserPK::System} );
	}

	TEST_F( TransactionTests, ADirectGrantIsWhole ){
		const UserPK user{ GetId(GetUser("txGrant", GetRoot())) };
		let add = Ƒ( R"(createAcl( identity:{{ id:{} }}, permissionRight:{{ allowed:2, denied:0, resource:{{ schemaName:"access", slug:"groups" }} }} ){{ permissionRight{{ id }} }})", user.Value );
		let rows = [&]{ return array<uint,3>{ Count("permissions"), Count("permission_rights"), Count("acl", Ƒ("identity_id={}", user.Value)) }; };
		let before = rows();
		{
			let failing = Failing( "acl", "insert", Ƒ("$row.identity_id={}", user.Value) );
			ExpectFails( add );
		}
		EXPECT_EQ( rows(), before ) << "a refused grant left its permission";
		const PermissionPK permission{ Json::AsNumber<PermissionPK::Type>(Json::AsObject(Mutate(add)), "permissionRight/id") };
		{
			let failing = Failing( "permission_rights", "delete", Ƒ("$row.permission_id={}", permission.Value) );
			ExpectFails( Ƒ("purgeAcl( identity:{{ id:{} }}, permissionRight:{{ id:{} }} )", user.Value, permission.Value) );
		}
		EXPECT_FALSE( SelectAcl(user, "groups").empty() ) << "a refused purge took the grant, which the cache still enforces";
		EXPECT_EQ( Authorizer()->Rights("access", "groups", user), ERights::Read );
		PurgeAcl( user, permission, GetRoot() );
		PurgeUser( user, GetRoot() );
	}

	//createResource leaves its row unenforced (ResourceMAwait), and an enforced root nobody administers closes the schema to its creator.
	TEST_F( TransactionTests, ACreatedResourceIsDisabledOrNotThere ){
		constexpr sv create{ R"(createResource( schemaName:"txResource", name:"tx", slug:"tx", allowed:255 ){ id })" };
		{
			let failing = Failing( "resources", "update", "$row.schema_name='txResource'" );
			ExpectFails( string{create} );
		}
		EXPECT_EQ( Count("resources", "schema_name='txResource'"), 0u ) << "an enforced root stayed";
		let id = GetId( Json::AsObject(Mutate(string{create})) );
		EXPECT_EQ( Count("resources", "schema_name='txResource' and deleted is not null"), 1u );
		EXPECT_FALSE( Authorizer()->FindActiveResourcePK("txResource", "tx", {}) ) << "enforced in the cache";
		let cached = Authorizer()->FindResource( ResourcePK{id} );
		EXPECT_TRUE( cached && cached->IsDeleted ) << "the cache didn't hear of both";
		Purge( "resource", id, UserPK{UserPK::System} );
	}
}