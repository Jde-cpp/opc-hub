//ql-review3 #24: users extends identities, and users.identity_id is that extension's pk - a value the insert about to run
//produces, never one the client picks.  InsertAwait honoured `identityId:N`, `id:N` and `identity:{id:N}` for it, so a caller
//with Create on users could bind their new row - their login_name - to somebody else's identity, while the identities row the
//same mutation inserted was left an orphan.
#include "gtest/gtest.h"
#include <absl/cleanup/cleanup.h>
#include <jde/db/DBException.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include "globals.h"

#define let const auto

namespace Jde::Access::Tests{
	struct ExtensionKeyTests : ::testing::Test{
		α SetUp()->void override{ _victim = UserPK{ GetId(GetUser("review24-victim", GetRoot())) }; }
		α TearDown()->void override{ PurgeUser( _victim, GetRoot() ); }
		Ω loginOf( UserPK identity )ε->string{
			let user = Select( "user", identity.Value, GetRoot(), "id loginName", true );
			return user.empty() || !user.contains("loginName") || user.at("loginName").is_null() ? string{} : string{ user.at("loginName").as_string() };
		}
		//the created row is looked up by slug rather than read out of the mutation's result: a multi-statement insert
		//answers with one entry per statement, and which one carries the id is not this test's subject.
		α create( str extraArg )ε->uint{
			let slug = "review24-"+std::to_string( ++_n );
			let m = "mutation createUser( "+extraArg+"name:\""+slug+"\", slug:\""+slug+"\", loginName:\""+slug+"-login\", providerId:1 )";
			QL().QuerySync<jvalue>( m, {}, GetRoot() );
			let id = GetId( Select("user", slug, GetRoot(), "id", true) );
			_created.push_back( UserPK{id} );
			return id;
		}
		α TearDownCreated()ε->void{ for( let u : _created ) PurgeUser( u, GetRoot() ); }
		UserPK _victim;
		vector<UserPK> _created;
		uint _n{};
	};

	TEST_F( ExtensionKeyTests, ClientSuppliedExtensionKeyIsIgnored ){
		let victimLogin = loginOf( _victim );
		//`id:N` is deliberately not here - see the review note: that branch still seeds the *base* table's pk, because the
		//schema's own enum seed (createRights( name:"None", id:0 )) inserts through it.
		let id = create( "identityId:"+std::to_string(_victim.Value)+", " );
		EXPECT_NE( id, _victim.Value ) << "the new row took the victim's identity";
		EXPECT_EQ( loginOf(_victim), victimLogin ) << "the victim's login was overwritten";
		EXPECT_FALSE( loginOf(UserPK{(uint32)id}).empty() ) << "the new identity has no users row - it was left an orphan";
		TearDownCreated();
	}
	//the control: the shape the ui sends still works, and still gets a fresh identity.
	TEST_F( ExtensionKeyTests, PlainCreateStillWorks ){
		let first = create( "" );
		let second = create( "" );
		EXPECT_NE( first, second );
		EXPECT_FALSE( loginOf(UserPK{(uint32)first}).empty() );
		TearDownCreated();
	}

	//ql-review4 #8:  groups is keyed by two columns, so the guard, asking for a table's lone key, passed both:  a create put a
	//member in whatever group it named, with neither addGroup's Update nor its ancestry check.
	TEST_F( ExtensionKeyTests, ACreateAddsNoGroupMember ){
		const GroupPK group{ GetId(GetGroup("review4-8-existing", GetRoot())) };
		let members = [&]{ return Json::AsArray( QL().QuerySync(Ƒ("group( id:{} ){{ groupMembers{{ id }} }}", group.Value), {}, GetRoot()), "groupMembers" ).size(); };
		let create = [&]( string args ){ QL().QuerySync<jvalue>( Ƒ(R"(mutation createGroup( name:"review4-8", slug:"review4-8"{} ))", args), {}, GetRoot() ); };
		let created = [&]{ return Select( "group", "review4-8", GetRoot(), "id", true ); };
		for( let& args : {Ƒ(", identityId:{}, memberId:{}", group.Value, _victim.Value), Ƒ(", memberId:{}", _victim.Value)} ){
			try{
				create( args );
				ADD_FAILURE() << "the member was taken:" << args;
			}
			catch( const Exception& e ){
				EXPECT_NE( string{e.what()}.find("'memberId' can't be set on a create:  addGroup adds it."), string::npos ) << e.what();
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest );
			}
			EXPECT_EQ( members(), 0u ) << args;
			let row = created();
			EXPECT_TRUE( row.empty() ) << args;
			if( !row.empty() )
				PurgeGroup( GroupPK{GetId(row)}, GetRoot() );
		}
		create( Ƒ(", identityId:{}", group.Value) );//the extended row's own id, ignored as users' is.
		let row = created();
		ASSERT_FALSE( row.empty() );
		EXPECT_NE( GetId(row), group.Value );
		PurgeGroup( GroupPK{GetId(row)}, GetRoot() );
		PurgeGroup( group, GetRoot() );
	}

	//#577:  the identity is written first, so a users row the db refuses takes it back.
	TEST_F( ExtensionKeyTests, ARefusedUserLeavesNoIdentity ){
		let table = GetTable( "users" )->SqlName();
		auto& ds = *GetTable( "users" )->Schema->DS();
		let& syntax = ds.Syntax();
		ds.ExecuteSync( {syntax.HasProcs() && !syntax.HasUnsigned()
			? Ƒ( "create trigger extension_key_refuse on {} for insert as if exists( select 1 from inserted where login_name='review4-refused' ) begin rollback transaction; throw 50000, 'refused by the test', 1; end", table )
			: syntax.HasProcs()
				? Ƒ( "create trigger extension_key_refuse before insert on {} for each row begin if new.login_name='review4-refused' then signal sqlstate '45000' set message_text='refused by the test'; end if; end", table )
				: Ƒ( "create trigger extension_key_refuse before insert on {} when new.login_name='review4-refused' begin select raise(abort, 'refused by the test'); end", table )} );
		absl::Cleanup drop = [&ds, trigger=table.substr(0, table.find('.')+1)+"extension_key_refuse"]{
			try{ ds.ExecuteSync( {"drop trigger "+trigger} ); }catch( const std::exception& e ){ ADD_FAILURE() << "the trigger wasn't dropped:  " << e.what(); }
		};
		EXPECT_THROW( QL().QuerySync<jvalue>(R"(mutation createUser( name:"review4-refused", slug:"review4-refused", loginName:"review4-refused", providerId:1 ))", {}, GetRoot()), DB::DBException );
		let& identities = *GetTable( "identities" );
		EXPECT_EQ( ds.ScalerSync<uint>({Ƒ("select count(*) from {} where slug=?", identities.SqlName()), {DB::Value{string{"review4-refused"}}}}), 0u );
	}
}