//review3 #6:  TablesAwait routes logs/logSettings/status on the json name, around SelectAwait's Authorize, and the three IQL
//overloads it routes to took no credentials at all - so the log archive, the live log configuration and the status document
//answered an anonymous /graphql request.  They now take Creds like CustomQuery does, and AppQL::RequireAuthenticated is the
//gate.  Nothing here starts a server or reads an archive:  LogQLAwait's constructor only stores the query.
#include <gtest/gtest.h>
#include <jde/app/AppQL.h>
#include <jde/access/Authorize.h>
#include "helpers.h"

#define let const auto

namespace Jde::App::Tests{
	//AppQL is abstract (CustomQuery/CustomMutation stay pure);  CustomMutation asks LogSettingsMutation first, as the four apps do.
	struct QLStub final : AppQL{
		QLStub()ι:AppQL{ {}, {}, {} }{}
		QLStub( sp<Access::Authorize> authorizer, string logSchema )ι:AppQL{ {}, move(authorizer), move(logSchema) }{}
		α CustomQuery( QL::TableQL&, QL::Creds, SL )ι->up<TAwait<jvalue>> override{ return nullptr; }
		α CustomMutation( QL::MutationQL& m, QL::Creds creds, SL sl )ι->up<TAwait<jvalue>> override{ return LogSettingsMutation( m, creds, nullptr, sl ); }
	};
	Ω mutation( string command )ι->QL::MutationQL{
		static const vector<sp<DB::AppSchema>> noSchemas;
		return QL::MutationQL{ move(command), jobject{}, ms<jobject>(), optional<QL::TableQL>{}, true, noSchemas, true };
	}
	Ω anonymous()ι->QL::Creds{ return QL::Creds{ UserPK{} }; } //what Sessions::UpsertAwait hands a request with no Authorization header.
	Ω user()ι->QL::Creds{ return QL::Creds{ UserPK{7} }; }

	//the UI's own logs shape, as an anonymous GET /graphql would arrive, to a process with no logs resource (a standalone gateway) -
	//as are the other QLStub() anonymous refusals below.
	TEST( AppQLTests, LogQueryRefusesAnAnonymousCaller ){
		auto ql = ms<QLStub>();
		auto logs = table( "logs", "{limit:1}" );
		addColumns( addTable(logs, "entries", {}), {"level"} );
		try{
			ql->LogQuery( move(logs), anonymous(), SRCE_CUR );
			FAIL() << "expected a throw";
		}
		catch( const Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::Unauthorized ); //401, not a 500 - the status rides the base to the client.
			EXPECT_NE( string{e.what()}.find("logs"), string::npos ) << e.what();
		}
	}
	TEST( AppQLTests, LogQueryStillAnswersAnAuthenticatedCaller ){
		auto ql = ms<QLStub>();
		EXPECT_TRUE( ql->LogQuery(table("logs","{limit:1}"), user(), SRCE_CUR) ); //non-null LogQLAwait, nothing read yet.
	}

	TEST( AppQLTests, StatusQueryRefusesAnAnonymousCaller ){
		auto ql = ms<QLStub>();
		EXPECT_THROW( ql->StatusQuery(table("status"), anonymous(), SRCE_CUR), Exception );
	}
	//LogSettingsMutation:  every app's CustomMutation asks it first, so the anonymous refusal OpcQL alone had now covers all four.
	TEST( AppQLTests, LogSettingsMutationRefusesAnAnonymousCaller ){
		auto ql = ms<QLStub>();
		for( let command : {"updateLogSetting", "updateLogSettings"} ){
			auto m = mutation( command );
			auto y = ql->CustomMutation( m, anonymous(), SRCE_CUR );
			ASSERT_TRUE( y ) << command;
			ASSERT_TRUE( y->await_ready() ) << "a refusal answers ready - CustomMutation is noexcept, so it cannot throw";
			try{
				y->await_resume();
				FAIL() << "expected a throw";
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::Unauthorized ) << command;
			}
		}
	}
	TEST( AppQLTests, LogSettingsMutationRoutesAnAuthenticatedCaller ){
		auto m = mutation( "updateLogSetting" );
		auto y = ms<QLStub>()->CustomMutation( m, user(), SRCE_CUR );
		ASSERT_TRUE( y );
		EXPECT_FALSE( y->await_ready() ) << "LogSettingsMAwait suspends; only a refusal answers ready";
	}
	TEST( AppQLTests, LogSettingsMutationLeavesOtherMutations ){
		auto m = mutation( "updateUser" );
		EXPECT_FALSE( ms<QLStub>()->CustomMutation(m, anonymous(), SRCE_CUR) );
	}
	TEST( AppQLTests, LogSettingsQueryRefusesAnAnonymousCaller ){
		auto ql = ms<QLStub>();
		EXPECT_THROW( ql->LogSettingsQuery(table("logSettings"), anonymous(), SRCE_CUR), Exception );
		EXPECT_NO_THROW( ql->LogSettingsQuery(table("logSettings"), user(), SRCE_CUR) );
	}

	//One of the app's own resources enforced, <logSchema>/logs by default:  Read for the log and its settings, Update to change the
	//settings - after the user.
	struct AppAuthorize final : Access::Authorize{
		AppAuthorize( string slug="logs" )ι:Authorize{ "AppQLTests" }{
			Loaded = true;
			CreateResource( Access::Resource{_resource, jobject{{"schemaName","app"},{"slug",slug}}} );
			AddResource( _resource, "app", slug, {} );
			CreateUser( user().UserPK(), "user" );
		}
		α Grant( Access::ERights rights )ι->void{ AddAcl( user().UserPK().Value, {Access::PermissionPK{10}, _resource, rights, Access::ERights::None} ); }
		constexpr static Access::ResourcePK _resource{ 1 };
	};
	Ω status( auto&& f )->EHttpStatus{
		try{
			f();
		}
		catch( const Exception& e ){
			return e.HttpStatus();
		}
		return EHttpStatus::None;
	}
	Ω mutationStatus( QLStub& ql, QL::Creds creds )->EHttpStatus{//None when it routes - only a refusal answers ready.
		auto m = mutation( "updateLogSetting" );
		auto y = ql.CustomMutation( m, creds, SRCE_CUR );
		return y && y->await_ready() ? status( [&]{ y->await_resume(); } ) : EHttpStatus::None;
	}
	TEST( AppQLTests, AnEnforcedLogsResourceGatesTheLogRoutes ){
		auto auth = ms<AppAuthorize>();
		auto ql = ms<QLStub>( auth, "app" );
		EXPECT_EQ( status([&]{ ql->LogQuery(table("logs","{limit:1}"), anonymous(), SRCE_CUR); }), EHttpStatus::Unauthorized ) << "who is asking comes first";
		EXPECT_EQ( status([&]{ ql->LogSettingsQuery(table("logSettings"), anonymous(), SRCE_CUR); }), EHttpStatus::Unauthorized );
		EXPECT_EQ( mutationStatus(*ql, anonymous()), EHttpStatus::Unauthorized );
		EXPECT_EQ( status([&]{ ql->LogQuery(table("logs","{limit:1}"), user(), SRCE_CUR); }), EHttpStatus::Forbidden );
		EXPECT_EQ( status([&]{ ql->LogSettingsQuery(table("logSettings"), user(), SRCE_CUR); }), EHttpStatus::Forbidden );
		EXPECT_EQ( mutationStatus(*ql, user()), EHttpStatus::Forbidden );

		auth->Grant( Access::ERights::Read );
		EXPECT_TRUE( ql->LogQuery(table("logs","{limit:1}"), user(), SRCE_CUR) );
		EXPECT_NO_THROW( ql->LogSettingsQuery(table("logSettings"), user(), SRCE_CUR) );
		EXPECT_EQ( mutationStatus(*ql, user()), EHttpStatus::Forbidden ) << "changing the levels is Update, not Read";
	}
	TEST( AppQLTests, UpdateOnTheLogsResourceRoutesTheSettingsMutation ){
		auto auth = ms<AppAuthorize>();
		auth->Grant( Access::ERights::Update );
		EXPECT_EQ( mutationStatus(*ms<QLStub>(auth, "app"), user()), EHttpStatus::None );
	}
	//The status's memory, start and uptime are the app's instances' own (app/instances), its zone, a new calendar's default, any user's.
	TEST( AppQLTests, AnEnforcedInstancesResourceGatesTheStatus ){
		auto auth = ms<AppAuthorize>( "instances" );
		auto app = ms<QLStub>( auth, "app" ), other = ms<QLStub>( auth, "opc.install" );
		let ask = [&]( std::initializer_list<sv> columns, sp<QLStub> ql=nullptr ){
			auto t = table( "status" );
			addColumns( t, columns );
			return status( [&]{ (ql ? ql : app)->StatusQuery( move(t), user(), SRCE_CUR ); } );
		};
		EXPECT_EQ( ask({"timeZone"}), EHttpStatus::None );
		EXPECT_EQ( ask({"memory"}), EHttpStatus::Forbidden );
		EXPECT_EQ( ask({"timeZone", "startTime"}), EHttpStatus::Forbidden );
		EXPECT_EQ( ask({}), EHttpStatus::Forbidden ) << "no field named is every field";
		auto nested = table( "status" );
		addTable( nested, "memory", {"x"} );
		EXPECT_EQ( status([&]{ app->StatusQuery(move(nested), user(), SRCE_CUR); }), EHttpStatus::Forbidden ) << "a field with a selection of its own";
		EXPECT_EQ( ask({"memory"}, other), EHttpStatus::None ) << "another app's status";
		auth->Grant( Access::ERights::Read );
		EXPECT_EQ( ask({"memory", "uptimeSeconds"}), EHttpStatus::None );
	}
	//app-review4 #5:  the zone alone took no right, and was answered with the memory, the start and the uptime.
	TEST( AppQLTests, TheStatusIsCutToTheFieldsAskedFor ){
		auto ql = ms<QLStub>( ms<AppAuthorize>("instances"), "app" );
		auto zone = table( "status" );
		addColumns( zone, {"timeZone"} );
		let y = ql->StatusQuery( move(zone), user(), SRCE_CUR );
		EXPECT_TRUE( y.size()==1 && y.contains("timeZone") ) << serialize( y );
		EXPECT_EQ( ms<QLStub>()->StatusQuery(table("status"), user(), SRCE_CUR).size(), 4u ) << "no field named is every field";
	}
	//app-review4 #3:  a guest has a user, so a process with no logs resource took it for signed in.  It keeps the status, for its zone.
	TEST( AppQLTests, AGuestReadsNoLogWithoutALogsResource ){
		auto session = ms<QL::IQLSession>( user().UserPK() );
		session->IsGuest = true;
		auto ql = ms<QLStub>();
		for( let& guest : {QL::Creds{session}, QL::Creds{user().UserPK(), true}} ){
			EXPECT_EQ( status([&]{ ql->LogQuery(table("logs","{limit:1}"), guest, SRCE_CUR); }), EHttpStatus::Forbidden );
			EXPECT_EQ( status([&]{ ql->LogSettingsQuery(table("logSettings"), guest, SRCE_CUR); }), EHttpStatus::Forbidden );
			EXPECT_EQ( mutationStatus(*ql, guest), EHttpStatus::Forbidden );
			EXPECT_EQ( status([&]{ ql->StatusQuery(table("status"), guest, SRCE_CUR); }), EHttpStatus::None );
		}
	}
	//Another app's logs:  an OpcServer's QL tests opc.install/logs, so app/logs enforced does not reach it.
	TEST( AppQLTests, TheLogsResourceIsTheAppsOwn ){
		auto ql = ms<QLStub>( ms<AppAuthorize>(), "opc.install" );
		EXPECT_EQ( status([&]{ ql->LogQuery(table("logs","{limit:1}"), user(), SRCE_CUR); }), EHttpStatus::None );
	}
	//No logs row - the install default:  the log and its settings are anyone's, signed in or not.
	TEST( AppQLTests, AnUnenforcedLogsResourceIsOpen ){
		auto ql = ms<QLStub>( ms<AppAuthorize>("instances"), "app" );
		for( let& creds : {user(), anonymous()} ){
			EXPECT_EQ( status([&]{ ql->LogQuery(table("logs","{limit:1}"), creds, SRCE_CUR); }), EHttpStatus::None );
			EXPECT_EQ( status([&]{ ql->LogSettingsQuery(table("logSettings"), creds, SRCE_CUR); }), EHttpStatus::None );
			EXPECT_EQ( mutationStatus(*ql, creds), EHttpStatus::None );
		}
	}
	//access-review4 #7:  but not while the rights are still to load, as an OpcServer's are for as long as its hub is away.
	TEST( AppQLTests, TheLogRoutesWaitForTheRights ){
		auto ql = ms<QLStub>( ms<Access::Authorize>("AppQLTests"), "app" );
		for( let& creds : {user(), anonymous()} ){
			EXPECT_EQ( status([&]{ ql->LogQuery(table("logs","{limit:1}"), creds, SRCE_CUR); }), EHttpStatus::ServiceUnavailable );
			EXPECT_EQ( status([&]{ ql->LogSettingsQuery(table("logSettings"), creds, SRCE_CUR); }), EHttpStatus::ServiceUnavailable );
			EXPECT_EQ( mutationStatus(*ql, creds), EHttpStatus::ServiceUnavailable );
		}
	}
}