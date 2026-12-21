#include <jde/db/IDataSource.h>
#include <jde/db/generators/FromClause.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/db/meta/Catalog.h>
#include <jde/db/meta/Column.h>
#include <jde/db/meta/DBSchema.h>
#include <jde/db/meta/Table.h>
#include "../../../src/meta/ddl/TableDdl.h"
#include "../src/MySqlSyntax.h"

#define let const auto

namespace Jde::DB::MySql::Tests{
	//Answers the dialect only - FromClause::ToString reaches it through Table > AppSchema > DBSchema > Catalog.
	struct SyntaxOnlyDS final : IDataSource{
		α Disconnect()ε->void override{}
		α SetConfig( const jobject& )ε->void override{}
		α ServerMeta()ι->IServerMeta& override{ std::abort(); }
		α Query( Sql&&, bool, SL )ε->QueryAwait override{ throw std::logic_error{"no server"}; }
		α Syntax()ι->const DB::Syntax& override{ return MySqlSyntax::Instance(); }
	protected:
		α Execute( Sql&&, SL, Params )ε->uint override{ throw std::logic_error{"no server"}; }
		α InsertSeqSyncUInt( InsertClause&&, SL )ε->uint override{ throw std::logic_error{"no server"}; }
	};

	Ω column( const sp<AppSchema>& schema, string table, sv name )ι->sp<Column>{
		auto t = ms<Table>( move(table) );
		t->Schema = schema;
		auto c = ms<Column>( name );
		c->Table = move( t );
		return c;
	}

	//#590: a list under `glob` is a clause and a placeholder for each pattern, all of which must match - the three dialects
	//share Syntax::FormatOperator and differ in the pattern operator alone.
	TEST( SyntaxTests, AGlobListIsEveryPattern ){
		auto schema = ms<AppSchema>( "access", flat_map<string,sp<Table>>{}, "access_" );
		schema->DBSchema = ms<DBSchema>( "", flat_map<string,sp<Table>>{}, "" );
		schema->DBSchema->Catalog = ms<Catalog>( ms<SyntaxOnlyDS>() );
		let name = column( schema, "access_identities", "name" );
		let& my = MySqlSyntax::Instance();
		EXPECT_EQ( my.FormatOperator(*name, EOperator::Glob), "access_identities.name regexp ?" );
		EXPECT_EQ( my.FormatOperator(*name, EOperator::Glob, 2), "(access_identities.name regexp ? and access_identities.name regexp ?)" );
		EXPECT_THROW( my.FormatOperator(*name, EOperator::Glob, 0), Exception );
		EXPECT_THROW( my.FormatOperator(*name, EOperator::Regex, 2), Exception );//a regex is still one pattern.
		const Syntax tsql;
		EXPECT_EQ( tsql.FormatOperator(*name, EOperator::Glob, 3), R"((access_identities.name like ? escape '\' and access_identities.name like ? escape '\' and access_identities.name like ? escape '\'))" );
	}

	//db-review4 #33:  the primary key was named from the unprefixed name, where SQL Server's loader reads `{table}_pk` back.  A
	//`schema.` stays out:  SQL Server's DBName carries one when the app schema is not the login's default (AppSchema::Initialize).
	TEST( SyntaxTests, PrimaryKeyNamedFromTheDbName ){
		auto schema = ms<AppSchema>( "access", flat_map<string,sp<Table>>{}, "access_" );
		schema->DBSchema = ms<DBSchema>( "", flat_map<string,sp<Table>>{}, "" );
		schema->DBSchema->Catalog = ms<Catalog>( ms<SyntaxOnlyDS>() );
		auto table = ms<Table>( "role_members", boost::json::parse(R"({"columns":{"role_id":{"sk":0,"type":"UInt"},"member_id":{"sk":1,"type":"UInt"}}})").as_object() );
		table->Schema = schema;
		for( auto& c : table->Columns )
			c->Table = table;
		let pk = [&]( string dbName ){
			table->DBName = move( dbName );
			let create = TableDdl{ *table }.CreateStatement();
			let start = create.find( "CONSTRAINT " );
			return start==string::npos ? string{} : create.substr( start+11, create.find(' ', start+11)-start-11 );
		};
		EXPECT_EQ( pk("access_role_members"), "access_role_members_pk" );
		EXPECT_EQ( pk("access.role_members"), "role_members_pk" );
		for( auto& c : table->Columns )
			c->Table = nullptr; //the table holds its columns.
	}

	//#321: MySQL writes a comment inline - on the column's definition, and after the table's - quoted as a default is,
	//its `'` doubled and its backslash too.  Nothing runs after the create.
	TEST( SyntaxTests, CommentsAreInline ){
		auto schema = ms<AppSchema>( "access", flat_map<string,sp<Table>>{}, "access_" );
		schema->DBSchema = ms<DBSchema>( "", flat_map<string,sp<Table>>{}, "" );
		schema->DBSchema->Catalog = ms<Catalog>( ms<SyntaxOnlyDS>() );
		auto table = ms<Table>( "profiles", boost::json::parse(R"({"comment":"Per-user UI profile blobs","columns":{"profile_id":{"sk":0,"type":"UInt","i":0},"url":{"comment":"profile key, e.g. 'favorites', C:\\temp","i":1},"value":{"i":2}}})").as_object() );
		table->Schema = schema;
		table->DBName = "access_profiles";
		for( auto& c : table->Columns )
			c->Table = table;
		TableDdl ddl{ *table };
		let create = ddl.CreateStatement();
		EXPECT_NE( create.find(R"(url varchar not null comment 'profile key, e.g. ''favorites'', C:\\temp',)"), string::npos ) << create;
		EXPECT_NE( create.find("value varchar not null,"), string::npos ) << create; //no comment, no clause.
		EXPECT_TRUE( create.ends_with(") comment 'Per-user UI profile blobs'") ) << create;
		EXPECT_TRUE( ddl.CommentStatements().empty() );
		for( auto& c : table->Columns )
			c->Table = nullptr; //the table holds its columns.
	}

	//#355: `using(identity_id)` coalesces against every table already in the from clause, and the user's aliased
	//identities row has an identity_id too - mysql refused UserAwait::GroupStatement at prepare (1052 ambiguous).
	TEST( JoinTests, GroupStatementJoinsWithOn ){
		auto schema = ms<AppSchema>( "access", flat_map<string,sp<Table>>{}, "access_" );
		schema->DBSchema = ms<DBSchema>( "", flat_map<string,sp<Table>>{}, "" );
		schema->DBSchema->Catalog = ms<Catalog>( ms<SyntaxOnlyDS>() );
		let userId = column( schema, "access_identities", "identity_id" );

		FromClause from;
		from += { userId, "users_", column(schema, "access_groups", "member_id"), {}, true };
		from += { column(schema, "access_groups", "identity_id"), column(schema, "access_identities", "identity_id"), true };
		EXPECT_EQ( from.ToString(),
			"from access_identities users_"
			"\n\tjoin access_groups on users_.identity_id=access_groups.member_id"
			"\n\tjoin access_identities on access_groups.identity_id=access_identities.identity_id" );
	}
}