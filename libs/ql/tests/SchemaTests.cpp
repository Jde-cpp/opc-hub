//#429:  `__schema` answered mutationType alone, and that understated:  a map table had its add and remove and none of the verbs
//its rows take, and a custom mutation had no place in the document.  The three root types answer now, cut to what is asked, each
//table's fields by its shape - the verbs the engine has a stock op for and does not refuse - and after them the fields a config
//declares (Introspection::Roots).  No data source:  the unit schema's tables, read as the parser reads them.
#include <gtest/gtest.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/ql/ops/MutationAwait.h>
#include <jde/ql/ops/TablesAwait.h>
#include <jde/ql/ql.h>
#include <jde/ql/types/Introspection.h>
#include "NullQL.h"
#include "RecordingListener.h"
#include "UnitSchema.h"

#define let const auto

namespace Jde::QL::Tests{
	constexpr sv TypeRef{ "type{ name kind ofType{ name kind ofType{ name kind } } }" };
	Ω run( string text, const vector<sp<DB::AppSchema>>& schemas )ε->jobject{
		vector<TableQL> tables; tables.push_back( QL::ParseQuery(move(text), {}, schemas) );
		return BlockAwait<TablesAwait,jvalue>( TablesAwait{move(tables), {}, Creds{UserPK{UserPK::System}}, sp<IQL>{ms<NullQL>(schemas)}, SRCE_CUR} ).as_object();
	}
	//a root's fields by name.
	Ω fields( sv root, const vector<sp<DB::AppSchema>>& schemas )ε->flat_map<string,jobject>{
		let y = run( Ƒ("__schema{{ {}{{ name fields{{ name description {} args{{ name description defaultValue {} }} }} }} }}", root, TypeRef, TypeRef), schemas );
		flat_map<string,jobject> byName;
		for( let& f : Json::AsArray(Json::AsObject(y, root), "fields") ){
			let& field = Json::AsObject( f );
			EXPECT_TRUE( byName.emplace(Json::AsString(field, "name"), field).second ) << Json::AsSV( field, "name" ) << " is advertised twice";
		}
		return byName;
	}
	Ω args( const jobject& field )ε->flat_map<string,jobject>{
		flat_map<string,jobject> y;
		for( let& a : Json::AsArray(field, "args") )
			y.emplace( Json::AsString(Json::AsObject(a), "name"), Json::AsObject(Json::AsObject(a), "type") );
		return y;
	}
	Ω names( const flat_map<string,jobject>& x )ι->string{
		vector<string> y;
		for( let& kv : x )
			y.push_back( kv.first );
		return Str::Join( y, "," );
	}
	Ω typeRef( sv kind, sv name )ι->jobject{ return jobject{ {"name", name.size() ? jvalue{name} : jvalue{}}, {"kind", kind} }; }
	Ω wrapped( sv kind, jobject of )ι->jobject{ return jobject{ {"name", nullptr}, {"kind", kind}, {"ofType", move(of)} }; }

	//tables in a database schema of their own.
	Ω ownSchema( sv name, flat_map<string,sp<DB::Table>> tables )ε->sp<DB::AppSchema>{
		auto db = ms<DB::DBSchema>( name, move(tables), "" );
		DB::DBSchema::Initialize( {}, db );
		return keepAlive( {db->AppSchemas.begin()->second} ).front();
	}

	//The engine's own refusals, spelled here apart from the document's:  a delete or a restore sets `deleted` (UpdateAwait), an add
	//or a remove is a map's (AddRemoveAwait), and a start, a stop or an execute has no stock op (MutationAwait).
	Ω stockOpTakes( const DB::Table& table, EMutationQL verb )ι->bool{
		using enum EMutationQL;
		switch( verb ){
		case Create: case Update: case Purge: return true;
		case Delete: case Restore: return table.FindColumn( "deleted" )!=nullptr;
		case Add: case Remove: return table.Map.has_value();
		default: return false;
		}
	}

	TEST( SchemaTests, ATablesMutationsAreTheVerbsItsShapeTakes ){
		let schema = schemas();
		let mutations = fields( "mutationType", schema );
		//each way:  what is advertised the engine takes, and what the engine takes is advertised - a command the parser reads
		//back as its table's.
		for( let& [_,table] : schema[0]->Tables ){
			for( uint i=0; i<MutationQLNames.size(); ++i ){
				let name = Ƒ( "{}{}", MutationQLNames[i].Verb, table->JsonName() );
				EXPECT_EQ( mutations.contains(name), stockOpTakes(*table, (EMutationQL)i) ) << name;
				if( !mutations.contains(name) )
					continue;
				ASSERT_TRUE( MutationQL::IsMutation(name) ) << name;
				let m = QL::ParseM( Ƒ("{}( id:1 )", name), {}, schema );
				EXPECT_EQ( m.DBTable, table ) << name;
				EXPECT_EQ( m.Type, (EMutationQL)i ) << name;
			}
		}
		EXPECT_TRUE( mutations.contains("restoreWidget") ) << names( mutations );//widgets has a `deleted`.
		EXPECT_FALSE( mutations.contains("deleteProvider") ) << "providers has none:  a provider leaves by purge";
	}

	TEST( SchemaTests, AMutationsArgsAreWhatItsOpReads ){
		let mutations = fields( "mutationType", schemas() );
		let create = args( mutations.at("createProvider") );
		EXPECT_EQ( names(create), "id,name,providerType" );//the key, which no sequence fills, and the columns by the members an insert reads.
		EXPECT_EQ( create.at("providerType"), typeRef("ENUM", "ProviderType") ) << "an enum's key goes by its name";
		EXPECT_EQ( create.at("name"), typeRef("SCALAR", "String") );
		EXPECT_EQ( create.at("id"), typeRef("SCALAR", "ID") );
		EXPECT_EQ( names(args(mutations.at("updateProvider"))), "id,name,providerType" );
		EXPECT_EQ( names(args(mutations.at("purgeProvider"))), "id" );
		EXPECT_EQ( names(args(mutations.at("deleteWidget"))), "id" );
		//#31:  a column graphql has no spelling for is left out, and the document survives it.
		let node = args( mutations.at("createNode") );
		EXPECT_TRUE( node.contains("guid") ) << names( node );
		EXPECT_FALSE( node.contains("secret") ) << names( node );
		let& type = Json::AsObject( mutations.at("createProvider"), "type" );
		EXPECT_EQ( type, typeRef("OBJECT", "Provider") ) << "a mutation answers its row";
	}

	TEST( SchemaTests, QueryTypeHasATableByItsPluralAndItsSingular ){
		let schema = schemas();
		let queries = fields( "queryType", schema );
		ASSERT_TRUE( queries.contains("providers") && queries.contains("provider") ) << names( queries );
		EXPECT_EQ( Json::AsObject(queries.at("providers"), "type"), wrapped("LIST", typeRef("OBJECT", "Provider")) );
		EXPECT_EQ( Json::AsObject(queries.at("provider"), "type"), typeRef("OBJECT", "Provider") );
		let filters = args( queries.at("providers") );
		for( let name : {"id", "name", "providerTypeId", "limit", "offset", "skip", "orderBy", "groupBy"} )
			EXPECT_TRUE( filters.contains(name) ) << name << " of " << names( filters );
		EXPECT_FALSE( args(queries.at("nodes")).contains("secret") );
		EXPECT_EQ( Json::AsSV(queries.at("nodes"), "description"), "A node" );
		EXPECT_TRUE( queries.at("providers").at("description").is_null() );
		for( let& [_,table] : schema[0]->Tables ){//each name is one the parser reads back as the table.  #42 too:  `startup` begins with a verb and is a query.
			auto singular = table->JsonName();
			singular[0] = (char)std::tolower( singular[0] );
			for( let& name : {DB::Names::ToJson(table->Name), singular} ){
				ASSERT_TRUE( queries.contains(name) ) << name << " of " << names( queries );
				let query = QL::ParseQuery( Ƒ("{}{{ id }}", name), {}, schema );
				EXPECT_EQ( query.DBTable(), table ) << name;
				EXPECT_EQ( query.IsPlural(), Json::AsSV(Json::AsObject(queries.at(name), "type"), "kind")=="LIST" ) << name;
				EXPECT_EQ( args(queries.at(name)).contains("groupBy"), query.IsPlural() ) << name << ":  refused of a single row";
			}
		}
	}

	//Each of the QL's schemas answers, wherever a config mounts it:  the SQL Server ones give access, app and gateway a database
	//schema apiece, and the document held only those in the first's.
	TEST( SchemaTests, ASchemaInADatabaseSchemaOfItsOwnAnswers ){
		auto schema = schemas();
		schema.push_back( ownSchema("_qlTestsOwn", {table("sprockets", R"({"columns":{"sprocket_id":{"sk":0,"i":0},"name":{"i":1}}})")}) );
		constexpr array<array<sv,3>,3> expected{{ {"queryType", "providers", "sprockets"}, {"mutationType", "createProvider", "createSprocket"}, {"subscriptionType", "providerCreated", "sprocketCreated"} }};
		for( let& [root, first, second] : expected ){
			let y = fields( root, schema );
			EXPECT_TRUE( y.contains(string{first}) && y.contains(string{second}) ) << root << ":  " << names( y );
		}
		EXPECT_FALSE( fields("queryType", schemas()).contains("sprockets") ) << "a QL without the schema has none of its tables";
	}

	//An update and a purge find the row by its one key, so the engine refuses them for a table keyed by two columns, which
	//profiles and acl are:  neither is listed but where it is declared, and an event is where its mutation is.
	TEST( SchemaTests, ATableKeyedByTwoColumnsHasNoStockUpdateOrPurge ){
		const vector<sp<DB::AppSchema>> schema{ ownSchema("_qlTestsKeys", {table("cogs", R"({"columns":{"cog_id":{"sk":0,"i":0},"slot":{"sk":1,"i":1},"teeth":{"i":2}}})")}) };
		QL::Declare( ERootType::Mutation, "purgeCog", "UInt", "Takes a cog out", {{"slot", "UInt!"}} );//declared from the start:  the registry only grows, and the suite may repeat.
		let mutations = fields( "mutationType", schema );
		EXPECT_TRUE( mutations.contains("createCog") ) << names( mutations );
		EXPECT_FALSE( mutations.contains("updateCog") );
		ASSERT_TRUE( mutations.contains("purgeCog") );
		EXPECT_EQ( names(args(mutations.at("purgeCog"))), "slot" );
		let subscriptions = fields( "subscriptionType", schema );
		EXPECT_EQ( names(subscriptions), "cogCreated,cogPurged" );
	}

	TEST( SchemaTests, SubscriptionTypeHasEachVerbsParticiple ){
		let schema = schemas();
		let subscriptions = fields( "subscriptionType", schema );
		for( let& [_,table] : schema[0]->Tables ){
			for( uint i=0; i<MutationQLNames.size(); ++i ){
				auto name = Ƒ( "{}{}", table->JsonName(), MutationQLNames[i].Participle );
				name[0] = (char)std::tolower( name[0] );
				EXPECT_EQ( subscriptions.contains(name), stockOpTakes(*table, (EMutationQL)i) ) << name;
				if( !subscriptions.contains(name) )
					continue;
				let subs = QL::ParseSubscriptions( Ƒ("subscription {0}{{ {0}(subscriptionId:1){{ id }} }}", name), {}, schema );
				ASSERT_EQ( subs.size(), 1u ) << name;
				EXPECT_EQ( subs[0].TableName, table->Name ) << name;
				EXPECT_EQ( subs[0].Type, (EMutationQL)i ) << name;
				let filters = args( subscriptions.at(name) );
				EXPECT_TRUE( filters.contains("subscriptionId") ) << name;
				EXPECT_TRUE( filters.contains("name") ) << name << ":  its arguments are a predicate (#53)";
			}
		}
		EXPECT_TRUE( subscriptions.contains("widgetRestored") ) << names( subscriptions );
	}

	//A custom mutation may publish nothing, and its event was listed, taken and never sent:  the meta's `events` holds the rest.
	TEST( SchemaTests, ATablesMetaWithdrawsItsEvents ){
		constexpr sv columns{ R"("columns":{"id":{"sk":0,"i":0},"name":{"i":1},"deleted":{"type":"DateTime","nullable":true,"i":2}})" };
		const vector<sp<DB::AppSchema>> schema{ ownSchema("_qlTestsEvents", {
			table("cams", Ƒ(R"({{{},"events":["None"]}})", columns)),
			table("gears", Ƒ(R"({{{},"events":["Create","Delete"]}})", columns)),
			table("shafts", Ƒ("{{{}}}", columns))
		}) };
		EXPECT_EQ( names(fields("subscriptionType", schema)), "gearCreated,gearDeleted,gearRestored,shaftCreated,shaftDeleted,shaftPurged,shaftRestored,shaftUpdated" );
		let mutations = fields( "mutationType", schema );
		EXPECT_TRUE( mutations.contains("updateCam") && mutations.contains("purgeGear") ) << "the mutations are still taken:  " << names( mutations );
	}

	//ql-review4 #14:  a table that code of its own writes was listed with a create, an update and a purge, each of which it refused.
	TEST( SchemaTests, ATableWithNoMutationHasNone ){
		let columns = [](sv more){ return Ƒ( R"({{"columns":{{"id":{{"sk":0,"i":0}},"name":{{"i":1}},"deleted":{{"type":"DateTime","nullable":true,"i":2}}}}{}}})", more ); };
		const vector<sp<DB::AppSchema>> schema{ ownSchema("_qlTestsNoMutation", {
			table("pistons", columns(R"(,"noMutation":"the engine alone writes them.")")),
			table("rods", columns(""))
		}) };
		let mutations = fields( "mutationType", schema );
		EXPECT_EQ( names(mutations).find("Piston"), string::npos ) << names( mutations );
		EXPECT_TRUE( mutations.contains("updateRod") );
		EXPECT_EQ( names(fields("subscriptionType", schema)), "rodCreated,rodDeleted,rodPurged,rodRestored,rodUpdated" ) << "nothing publishes the rest";
		EXPECT_TRUE( fields("queryType", schema).contains("pistons") ) << "still read";
		for( let verb : {"create"sv, "update"sv, "delete"sv, "restore"sv, "purge"sv, "add"sv, "remove"sv} ){
			let command = Ƒ( "{}Piston", verb );
			try{
				BlockAwait<MutationAwait,jvalue>( MutationAwait{QL::ParseM(Ƒ("{}( id:1, name:\"x\" )", command), {}, schema), Creds{UserPK{UserPK::System}}, ms<NullQL>(schema), SRCE_CUR} );
				ADD_FAILURE() << command << " was taken";
			}
			catch( const Exception& e ){
				EXPECT_EQ( string{e.what()}, Ƒ("'{}' is refused:  the engine alone writes them.", command) );
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest );
			}
		}
	}

	//A subscription takes the table's Read as a query does, so a noSelect table refuses every subscriber but the system:  it
	//has an event no more than it has a query.
	TEST( SchemaTests, ATableWithNoSelectHasNoEvents ){
		const vector<sp<DB::AppSchema>> schema{ ownSchema("_qlTestsNoSelect", {
			table("levers", R"({"columns":{"lever_id":{"sk":0,"i":0},"name":{"i":1}},"noSelect":"read by leverage"})"),
			table("cranks", R"({"columns":{"crank_id":{"sk":0,"i":0},"name":{"i":1}}})")
		}) };
		EXPECT_EQ( names(fields("subscriptionType", schema)), "crankCreated,crankPurged,crankUpdated" );
		EXPECT_EQ( names(fields("queryType", schema)).find("lever"), string::npos );
		auto subs = QL::ParseSubscriptions( "subscription leverCreated{ leverCreated(subscriptionId:1){ id } }", {}, schema );
		EXPECT_THROW( Subscriptions::Listen(ms<RecordingListener>("SchemaTests"), move(subs), UserPK{1}, SRCE_CUR), Exception ) << "what the listing leaves out is what is refused";
	}

	TEST( SchemaTests, TheRootsAreCutToWhatIsAsked ){
		let schema = schemas();
		let y = run( "__schema{ queryType{ name } mutationType{ name kind } subscriptionType{ name description fields{ name } } }", schema );
		EXPECT_EQ( Json::AsObject(y, "queryType"), (jobject{{"name", "Query"}}) );
		EXPECT_EQ( Json::AsObject(y, "mutationType"), (jobject{{"name", "Mutation"}, {"kind", "OBJECT"}}) );
		let& subscription = Json::AsObject( y, "subscriptionType" );
		EXPECT_EQ( Json::AsSV(subscription, "name"), "Subscription" );
		EXPECT_TRUE( subscription.at("description").is_null() );
		let& first = Json::AsObject( Json::AsArray(subscription, "fields").at(0) );
		EXPECT_EQ( first.size(), 1u ) << serialize( first ) << " - only the name was asked for";
	}

	TEST( SchemaTests, AnythingElseIsRefusedByName ){
		let schema = schemas();
		for( sv text : {"__schema{ types{ name } }", "__schema{ directives{ name } }", "__schema{ description }"} ){
			try{
				run( string{text}, schema );
				ADD_FAILURE() << text << " answered";
			}
			catch( const Exception& e ){
				EXPECT_NE( string{e.what()}.find("queryType, mutationType and subscriptionType"), string::npos ) << e.what();
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << text;//ql-review4 #15:  a 500's words are not sent.
			}
		}
	}

	//What no table can say:  a command by its whole name, its args with it, and a table's mutation whose args are more than its
	//columns.  The registry only grows, so each run declares the same names, and a name declared again changes nothing.
	TEST( SchemaTests, ADeclaredFieldJoinsItsRootAndTakesATablesPlace ){
		let schema = schemas();
		constexpr sv declared{ R"({
			"Mutation":{ "fields":[
				{ "name":"testWidget", "description":"Tries a widget", "type":{"kind":"OBJECT","name":"Widget"}, "args":[
					{ "name":"slug", "description":"Which one", "type":{"kind":"NON_NULL","name":null,"ofType":{"kind":"SCALAR","name":"String"}} },
					{ "name":"tries", "type":{"kind":"LIST","name":null,"ofType":{"kind":"SCALAR","name":"UInt"}} } ] },
				{ "name":"purgeStartup", "type":{"kind":"SCALAR","name":"UInt"}, "args":[ {"name":"slug","type":{"kind":"SCALAR","name":"String"}} ] },
				{ "name":"updateStartup", "extend":true, "description":"Checked against the version read", "type":{"kind":"OBJECT","name":"Startup"}, "args":[ {"name":"version","type":{"kind":"SCALAR","name":"UInt"}} ] }
			] },
			"Query":{ "fields":[ { "name":"widgetCount", "type":{"kind":"NON_NULL","name":null,"ofType":{"kind":"SCALAR","name":"UInt"}} } ] },
			"Widgetry":{ "fields":[ { "name":"teeth", "type":{"kind":"SCALAR","name":"UInt"} } ] }
		})" };
		for( uint i=0; i<2; ++i )//twice:  a file read again, as a second Configure reads it.
			QL::AddIntrospection( Introspection{Json::Parse(declared)} );
		let mutations = fields( "mutationType", schema );//`fields` fails a name advertised twice.
		ASSERT_TRUE( mutations.contains("testWidget") ) << names( mutations );
		let& test = mutations.at( "testWidget" );
		EXPECT_EQ( Json::AsSV(test, "description"), "Tries a widget" );
		EXPECT_EQ( Json::AsObject(test, "type"), typeRef("OBJECT", "Widget") );
		let testArgs = args( test );
		EXPECT_EQ( testArgs.at("slug"), wrapped("NON_NULL", typeRef("SCALAR", "String")) );
		EXPECT_EQ( testArgs.at("tries"), wrapped("LIST", typeRef("SCALAR", "UInt")) );
		let& slug = Json::AsObject( Json::AsArray(test, "args").at(0) );
		EXPECT_EQ( Json::AsSV(slug, "description"), "Which one" );
		EXPECT_TRUE( slug.at("defaultValue").is_null() );
		EXPECT_EQ( names(args(mutations.at("purgeStartup"))), "slug" ) << "the declared field, not the table's";
		EXPECT_EQ( names(args(mutations.at("purgeWidget"))), "id" ) << "and no other table's";
		EXPECT_EQ( names(args(mutations.at("updateStartup"))), "id,name,version" ) << "extend:  the table's args and the declared one";
		EXPECT_EQ( Json::AsSV(mutations.at("updateStartup"), "description"), "Checked against the version read" );

		let queries = fields( "queryType", schema );
		ASSERT_TRUE( queries.contains("widgetCount") ) << names( queries );
		EXPECT_TRUE( Json::AsArray(queries.at("widgetCount"), "args").empty() );
		EXPECT_FALSE( fields("subscriptionType", schema).contains("testWidget") );
		//a root is no type of the file's:  `__type` answers a table and a declared type, as it did.
		EXPECT_FALSE( QL::FindIntrospection("Mutation") );
		EXPECT_FALSE( QL::FindIntrospection("Query") );
		EXPECT_TRUE( QL::FindIntrospection("Widgetry") );
	}

	//A library with no config file declares in code, its types as graphql spells them.
	TEST( SchemaTests, AFieldDeclaredInCode ){
		QL::Declare( ERootType::Mutation, "copyWidget", "Widget", "Copies a widget", {{"id", "UInt!", "The one copied"}, {"names", "[String!]"}, {"at", "DateTime"}} );
		let mutations = fields( "mutationType", schemas() );
		ASSERT_TRUE( mutations.contains("copyWidget") ) << names( mutations );
		let& copy = mutations.at( "copyWidget" );
		EXPECT_EQ( Json::AsSV(copy, "description"), "Copies a widget" );
		EXPECT_EQ( Json::AsObject(copy, "type"), typeRef("OBJECT", "Widget") ) << "a name that is no scalar is an object's";
		let copyArgs = args( copy );
		EXPECT_EQ( copyArgs.at("id"), wrapped("NON_NULL", typeRef("SCALAR", "UInt")) );
		EXPECT_EQ( copyArgs.at("names"), wrapped("LIST", wrapped("NON_NULL", typeRef("SCALAR", "String"))) );
		EXPECT_EQ( copyArgs.at("at"), typeRef("SCALAR", "DateTime") );
		EXPECT_EQ( Json::AsSV(Json::AsObject(Json::AsArray(copy, "args").at(0)), "description"), "The one copied" );
		EXPECT_THROW( Type::Parse("[UInt]!"), Exception ) << "which Type can't hold, nor a config file say";
		EXPECT_THROW( Type::Parse("[UInt"), Exception );
		EXPECT_THROW( Type::Parse("!"), Exception );
	}
}