//#429:  __schema has the app server's mutations and queries that no table's columns say, declared in code (QL::Declare)
//for want of an introspection file:  copyCalendarPattern by its whole name, updateInstanceTagLevel and purgeSession, whose
//args are not columns, updateLogSetting, every app's, and the reads over no table.
#include <jde/ql/ql.h>
#include "helpers.h"

#define let const auto

namespace Jde::App::Server::Tests{
	Ω root( sv name )ε->flat_map<string,flat_set<string>>{
		let schema = RunQL( Ƒ("__schema{{ {}{{ fields{{ name args{{ name }} }} }} }}", name) );
		flat_map<string,flat_set<string>> y;
		for( let& field : Json::AsArray(Json::AsObject(Json::AsObject(schema), name), "fields") ){
			auto& args = y[Json::AsString(Json::AsObject(field), "name")];
			for( let& arg : Json::AsArray(Json::AsObject(field), "args") )
				args.emplace( Json::AsString(Json::AsObject(arg), "name") );
		}
		return y;
	}

	TEST( SchemaTests, TheCustomMutationsAreAdvertised ){
		let fields = root( "mutationType" );
		ASSERT_FALSE( QL::SystemMutations().empty() );
		for( let& command : QL::SystemMutations() )
			EXPECT_TRUE( fields.contains(command) ) << command << " is declared nowhere";
		let args = [&]( str name ){ let p = fields.find( name ); return p==fields.end() ? flat_set<string>{} : p->second; };
		EXPECT_EQ( args("copyCalendarPattern"), (flat_set<string>{"id", "effective"}) );
		EXPECT_EQ( args("updateInstanceTagLevel"), (flat_set<string>{"id", "text", "binary", "appServer"}) ) << "what InstanceTagLevelMAwait reads, not the table's columns";
		EXPECT_EQ( args("purgeSession"), (flat_set<string>{"id"}) );
		EXPECT_EQ( args("updateLogSetting"), (flat_set<string>{"text", "binary", "appServer", "persist"}) );
		//the tables' own, and the access library's.
		EXPECT_TRUE( args("createCalendar").contains("timeZone") );
		EXPECT_TRUE( fields.contains("addRole") );
	}

	TEST( SchemaTests, TheCustomQueriesAreAdvertised ){
		let fields = root( "queryType" );
		let args = [&]( str name ){ let p = fields.find( name ); return p==fields.end() ? flat_set<string>{} : p->second; };
		for( sv name : {"status"sv, "logSetting"sv, "logs"sv, "session"sv, "sessions"sv, "setting"sv, "settings"sv, "userRights"sv, "groupRights"sv, "resourceRights"sv} )
			EXPECT_TRUE( fields.contains(string{name}) ) << name;
		EXPECT_EQ( args("calendarOccurrences"), (flat_set<string>{"calendar", "id", "start", "end"}) );
		EXPECT_EQ( args("instanceTagLevel"), (flat_set<string>{"id"}) ) << "what InstanceTagLevelQLAwait reads, not the table's columns";
		EXPECT_EQ( args("sessions"), (flat_set<string>{"id", "instanceId"}) );
		EXPECT_TRUE( args("logs").contains("level") );
		//the tables' own.
		EXPECT_TRUE( args("calendars").contains("slug") );
		EXPECT_TRUE( args("connections").contains("limit") );
		EXPECT_TRUE( fields.contains("users") && fields.contains("user") );
	}

	//updateInstanceTagLevel publishes nothing, so its event is not listed (the meta's `events`).
	TEST( SchemaTests, AnEventIsAdvertisedWhereItsMutationPublishes ){
		let fields = root( "subscriptionType" );
		EXPECT_FALSE( fields.contains("instanceTagLevelUpdated") );
		for( sv name : {"instanceTagLevelCreated"sv, "calendarUpdated"sv, "userCreated"sv} )
			EXPECT_TRUE( fields.contains(string{name}) ) << name;
	}
}