//Ported from apps/OpcGateway/tests/LogSettingTests.cpp - the same "read the log settings, flip a default, read it back"
//round trip, driven against the awaitables in Jde.App.Shared instead of a running gateway.  LogSettingsAwait's CompletedAwait resolves
//in await_ready and LogSettingsMAwait's Resume/ResumeExp are synchronous, so BlockAwait runs both on this thread.
#include <gtest/gtest.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/log/SpdLog.h>
#include <jde/ql/types/RequestQL.h>
#include <jde/app/IApp.h>
#include <jde/app/log/LogSettingsAwait.h>
#include <jde/app/log/ProtoLog.h>
#include "helpers.h"

#define let const auto

namespace Jde::App::Tests{
	//Only the query hand-off is reachable from here;  every other IApp member is a hard error if the mutation ever calls it.
	struct AppStub final : IApp{
		α PublicKey()Ι->Crypto::PublicKey override{ return {}; }
		α SessionInfoAwait( SessionPK, bool, SL )ε->up<TAwait<Web::FromServer::SessionInfo>> override{ throw Exception{"AppStub::SessionInfoAwait"}; }
		α Login( Web::Jwt&&, SL )ε->up<TAwait<Web::FromServer::SessionInfo>> override{ throw Exception{"AppStub::Login"}; }
		α ClientQuery( QL::RequestQL&&, UserPK, SL )ε->up<TAwait<jvalue>> override{ throw Exception{"AppStub::ClientQuery"}; }

		string Query;      //what the mutation forwarded to the app server.
		jobject Variables;
		uint Queries{};
	private:
		α QueryArray( string&&, jobject, bool, SL )ε->up<TAwait<jarray>> override{ throw Exception{"AppStub::QueryArray"}; }
		α QueryObject( string&&, jobject, bool, SL )ε->up<TAwait<jobject>> override{ throw Exception{"AppStub::QueryObject"}; }
		α QueryValue( string&& q, jobject variables, bool, SL )ε->up<TAwait<jvalue>> override{
			Query = move( q );
			Variables = move( variables );
			++Queries;
			return mu<CompletedAwait<jvalue>>( []{ return jvalue{true}; } );//resolves in await_ready, so the mutation's forward to the app server never leaves this thread.
		}
	};

	//logSetting{ text binary tags }
	Ω logSettings( std::initializer_list<sv> columns={"text","binary","tags"} )ε->jobject{
		auto ql = table( "logSetting" );
		addColumns( ql, columns );
		let y = BlockAwait( move(*LogSettingsAwait(move(ql))) );
		return y.as_object();
	}
	Ω defaultLevel( sv logger )ε->ELogLevel{ return ToLogLevel( logSettings().at(logger).at("default").as_string() ); }

	//updateLogSetting( text:{default: $default} )
	Ω updateLogSettings( sv args, jobject variables, sp<AppStub> app )ε->jvalue{
		static const vector<sp<DB::AppSchema>> noSchemas;
		QL::MutationQL m{ "updateLogSetting", QL::Parser::ParseArgs(string{args}), ms<jobject>(move(variables)), optional<QL::TableQL>{}, true, noSchemas, true };
		return BlockAwait( LogSettingsMAwait{move(m), app, UserPK{}} );
	}

	//T8: the per-tag overrides, which are as process-wide as the default level and were not being put back - `ql` at Critical
	//outlived UpdateSetsATagLevel and every later suite ran under it.  Snapshotted rather than remembered by name: any test
	//here can set any tag, and one that is added later would otherwise leak silently.
	Ω tagLevels( const LogLevels& logger )ι->flat_map<ELogTags,ELogLevel>{ return logger.Effective().Levels; }

	struct LogSettingsTests : ::testing::Test{
	protected:
		α SetUp()->void override{
			_text = Logging::FindLogger<Logging::SpdLog>();
			_binary = Logging::FindLogger<App::ProtoLog>();
			ASSERT_TRUE( _text );
			ASSERT_TRUE( _binary ); //config/App.Tests.jsonnet configures /logging/proto - without it the binary half is vacuous.
			_textDefault = _text->DefaultLevel();
			_binaryDefault = _binary->DefaultLevel();
			_textTags = tagLevels( *_text );
			_binaryTags = tagLevels( *_binary );
		}
		α TearDown()->void override{ //process-wide loggers - put back what the other suites' log output depends on.
			if( !_text || !_binary )//SetUp's asserts:  TearDown runs all the same.
				return;
			_text->SetDefaultLevel( _textDefault );
			_binary->SetDefaultLevel( _binaryDefault );
			restore( *_text, _textTags );
			restore( *_binary, _binaryTags );//half of T8 was the cumulative filter left at the last mutation's levels:  every edit republishes it now.
		}
		//Both directions: a tag the test added has to go, and one it overwrote has to go back to what it was.
		Ω restore( LogLevels& logger, const flat_map<ELogTags,ELogLevel>& original )ι->void{
			for( let& [tag, _] : tagLevels(logger) ){
				if( !original.contains(tag) )
					logger.ClearLevel( tag );
			}
			for( let& [tag, level] : original )
				logger.SetLevel( tag, level );
		}
		Logging::SpdLog* _text{};
		App::ProtoLog* _binary{};
		ELogLevel _textDefault{};
		ELogLevel _binaryDefault{};
		flat_map<ELogTags,ELogLevel> _textTags, _binaryTags;
	};

	TEST_F( LogSettingsTests, QueryReturnsEachRequestedLogger ){
		let y = logSettings();
		ASSERT_TRUE( y.contains("text") );
		ASSERT_TRUE( y.contains("binary") );
		ASSERT_TRUE( y.contains("tags") );
		EXPECT_EQ( ToLogLevel(y.at("text").as_object().at("default").as_string()), _text->DefaultLevel() );
		EXPECT_EQ( ToLogLevel(y.at("binary").as_object().at("default").as_string()), _binary->DefaultLevel() );
	}

	//Column-driven, like every other QL result:  what was not asked for is not in the object.
	TEST_F( LogSettingsTests, QueryOmitsUnrequestedColumns ){
		let y = logSettings( {"text"} );
		EXPECT_TRUE( y.contains("text") );
		EXPECT_FALSE( y.contains("binary") );
		EXPECT_FALSE( y.contains("tags") );
		EXPECT_TRUE( logSettings({}).empty() );
	}

	//Each logger reports the per-tag levels it was configured with, spelled the way the settings spell them.
	TEST_F( LogSettingsTests, QueryReportsConfiguredTagLevels ){
		let text = logSettings( {"text"} ).at( "text" ).as_object();
		EXPECT_EQ( text.at("app").as_string(), "Trace" );        //logging.spd.tags in App.Tests.jsonnet…
		EXPECT_EQ( text.at("settings").as_string(), "Debug" );
		let binary = logSettings( {"binary"} ).at( "binary" ).as_object();
		EXPECT_EQ( binary.at("externalLogger").as_string(), "None" ); //…and logging.proto.tags.
	}

	//`tags` is the name->bit map the settings UI builds its tag list from, not a per-logger level.  The query asks for
	//the *user* catalog - Tags(true) - which adds the composite tags (http.server.read = Http|Server|Read &c) on top of
	//the single-bit ones, so assert against that overload, not the bare Tags().
	TEST_F( LogSettingsTests, QueryReturnsTheTagCatalog ){
		let tags = logSettings( {"tags"} ).at( "tags" ).as_object();
		EXPECT_EQ( tags.size(), Logging::Tags(true).size() );
		EXPECT_GT( Logging::Tags(true).size(), Logging::Tags().size() ) << "the user catalog is a superset of the single-bit tags";
		EXPECT_EQ( tags.at("app").to_number<uint>(), (uint)ELogTags::App );
		EXPECT_EQ( tags.at("test").to_number<uint>(), (uint)ELogTags::Test );
		//a catalogue name the ui cannot save is worse than no name: it must be the spelling ToLogTags reads and the one
		//the logSetting/instanceTagLevel answers carry, which is ToString's - bit order, not the config's reading order.
		let composite = ToName( ELogTags::HttpServerRead );
		EXPECT_EQ( tags.at(composite).to_number<uint>(), (uint)ELogTags::HttpServerRead ) << "composite tags have to reach the UI";
		EXPECT_EQ( ToLogTags(sv{composite}), ELogTags::HttpServerRead ) << "and have to come back";
		for( let& [name, id] : tags )
			EXPECT_EQ( underlying(ToLogTags(sv{name})), id.to_number<uint>() ) << "every catalogue name round-trips: " << name;
	}

	//The ported round trip:  flip the default, read it back through the query, for each logger in turn - and then the gate, not just
	//the stored field (T1).  MinLevel memoizes per tag into the logger's Gate and consults the default only on a miss, so reading
	//the value back says nothing about whether any entry is admitted differently:  that is exactly how #6 stayed green while the Log
	//Settings page's default control was inert for every tag already logged.  Sql is configured on neither logger
	//([`App.Tests.jsonnet`] sets app/exception/test/settings/externalLogger), so it always falls through to the default.
	TEST_F( LogSettingsTests, UpdateDefault ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		let setDefault = [&]( sv logger, ELogLevel level ){
			updateLogSettings( Ƒ("{{{}: {{default: $default}}}}", logger), jobject{{"default", ToString(level)}}, app );
		};
		let testUpdate = [&]( sv name, LogLevels& logger, ELogLevel current ){
			let updated = current==ELogLevel::Information ? ELogLevel::Warning : ELogLevel::Information;
			setDefault( name, updated );
			EXPECT_EQ( defaultLevel(name), updated ) << name;
			//Fill the memo at a level the tag passes, then drop the default below it.  Pre-fix the second ShouldLog answered from
			//the stale entry and stayed true - any unrelated per-tag edit in the same session masked it, which is why nobody saw it.
			setDefault( name, ELogLevel::Information );
			ASSERT_TRUE( logger.ShouldLog(ELogLevel::Information, ELogTags::Sql) ) << name;
			setDefault( name, ELogLevel::Critical );
			EXPECT_FALSE( logger.ShouldLog(ELogLevel::Information, ELogTags::Sql) ) << name << ": the default level is stored but the gate still answers from the per-tag memo";
		};
		testUpdate( "text", *_text, _text->DefaultLevel() );
		testUpdate( "binary", *_binary, _binary->DefaultLevel() );
	}

	TEST_F( LogSettingsTests, UpdateSetsATagLevel ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		updateLogSettings( R"({text: {ql: "Critical"}})", {}, app );
		EXPECT_EQ( logSettings({"text"}).at("text").as_object().at("ql").as_string(), "Critical" );
		EXPECT_EQ( _text->DefaultLevel(), _textDefault ); //a tag level is not the default.
	}

	//install-issues #21: a null level deletes the override, and the tag has to go back to what the settings configured -
	//`settings` is Debug in App.Tests.jsonnet - not fall to the default (or, for the default itself, stay where the override
	//left it) until a restart.
	TEST_F( LogSettingsTests, UpdateNullRestoresTheConfiguredLevel ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		updateLogSettings( R"({text: {settings: "Critical", default: "Critical"}})", {}, app );
		ASSERT_EQ( logSettings({"text"}).at("text").as_object().at("settings").as_string(), "Critical" );
		ASSERT_EQ( defaultLevel("text"), ELogLevel::Critical );
		ASSERT_FALSE( _text->ShouldLog(ELogLevel::Debug, ELogTags::Settings) );

		updateLogSettings( R"({text: {settings: null, default: null}})", {}, app );
		EXPECT_EQ( logSettings({"text"}).at("text").as_object().at("settings").as_string(), "Debug" ) << "the configured level, not the default and not the cleared override";
		EXPECT_EQ( defaultLevel("text"), _textDefault ) << "the settings' default";
		EXPECT_TRUE( _text->ShouldLog(ELogLevel::Debug, ELogTags::Settings) ) << "and the gate answers from it";
	}

	//The runtime update and the app-server hand-off are two halves of one mutation:  the levels change here, and the same
	//args are forwarded as the instance's stored tag levels so they survive a restart.
	TEST_F( LogSettingsTests, UpdateForwardsToTheAppServer ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		updateLogSettings( R"({text: {default: "Warning"}})", {}, app );
		ASSERT_EQ( app->Queries, 1u );
		EXPECT_NE( app->Query.find("updateInstanceTagLevel"), string::npos ); //re-addressed from updateLogSetting…
		EXPECT_NE( app->Query.find("\"id\":42"), string::npos );              //…at this instance's pk.
		EXPECT_NE( app->Query.find("Warning"), string::npos );
	}

	//app-review4 #10:  the running levels were read from the bound arguments and what is stored from the unbound, so a sink's levels
	//sent as a variable changed here, and the app server refused the object it was forwarded in place of its list.
	TEST_F( LogSettingsTests, UpdateForwardsAVariablesLevels ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		updateLogSettings( "{text: $text, binary: {ql: $level}, persist: $persist}", jobject{{"text", jobject{{"ql", "Critical"}}}, {"level", "Error"}, {"persist", true}}, app );
		EXPECT_EQ( logSettings({"text"}).at("text").as_object().at("ql").as_string(), "Critical" );
		ASSERT_EQ( app->Queries, 1u );
		EXPECT_NE( app->Query.find(R"("text":[{"tags":["ql"],"level":"Critical"}])"), string::npos ) << app->Query;
		EXPECT_NE( app->Query.find(R"("binary":[{"tags":["ql"],"level":"Error"}])"), string::npos ) << app->Query;
		EXPECT_EQ( app->Query.find("persist"), string::npos ) << app->Query;
	}
	//An unbound variable read as null, and a null level clears the override.
	TEST_F( LogSettingsTests, UpdateRejectsAnUnboundVariable ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		updateLogSettings( R"({text: {ql: "Critical"}, persist: false})", {}, app );
		for( sv args : {"{text: {ql: $level}}", "{text: $text}", "{text: {ql: null}, persist: $persist}"} ){
			try{
				updateLogSettings( args, jobject{{"levl", "Debug"}}, app );
				ADD_FAILURE() << args;
			}
			catch( const Exception& e ){
				EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << e.what();
			}
		}
		EXPECT_EQ( logSettings({"text"}).at("text").as_object().at("ql").as_string(), "Critical" ) << "the override stands";
		EXPECT_EQ( app->Queries, 0u );
	}

	//No instance pk means nothing to store against, so the mutation fails - but only after the in-process levels are set,
	//which is what a gateway that has not finished connecting still needs.
	TEST_F( LogSettingsTests, UpdateWithoutAnInstanceStillSetsTheRuntimeLevels ){
		auto app = ms<AppStub>(); //no SetAppPKs - InstancePK() is 0.
		EXPECT_THROW( updateLogSettings(R"({text: {default: "Critical"}})", {}, app), Exception );
		EXPECT_EQ( app->Queries, 0u );
		EXPECT_EQ( defaultLevel("text"), ELogLevel::Critical );
	}

	//L9: an unknown name was not rejected, it was dropped - ToLogTags warns and returns what it recognised, ELogTags::None here.
	//SetLevel wrote a None row that MinLevel can never match, ToJson reported it back as a "none" tag, and the typo was forwarded
	//to updateInstanceTagLevel to be persisted as tag 0 - the row "default" writes.  A typo is a request the caller has to hear about.
	TEST_F( LogSettingsTests, UpdateRejectsAnUnknownTag ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		EXPECT_THROW( updateLogSettings(R"({text: {sqll: "Critical"}})", {}, app), Exception );
		EXPECT_EQ( app->Queries, 0u ) << "the unknown tag was forwarded to the app server to be persisted";
		EXPECT_FALSE( logSettings({"text"}).at("text").as_object().contains("none") ) << "an unmatchable None override was written, and is reported back as a tag";
	}

	//A combined key has to be checked a part at a time:  ToLogTags splits on TagSeparator and ORs what it knows, so an unknown
	//part is dropped and the rest still applies - "socket.bogus" set a plain socket override, wider than what was asked for.
	TEST_F( LogSettingsTests, UpdateRejectsAnUnknownTagInACombinedKey ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		EXPECT_THROW( updateLogSettings(R"({text: {"socket.bogus": "Critical"}})", {}, app), Exception );
		EXPECT_FALSE( logSettings({"text"}).at("text").as_object().contains("socket") ) << "the recognised half of the key was applied on its own";
		//…and the composite spellings the catalogue does offer still go through - by ToString, which is the spelling it offers.
		let composite = ToName( ELogTags::SocketClientRead );
		updateLogSettings( Ƒ(R"({{text: {{"{}": "Critical"}}}})", composite), {}, app );
		EXPECT_EQ( logSettings({"text"}).at("text").as_object().at(composite).as_string(), "Critical" );
	}

	//The mutation is one unit:  a bad key anywhere in it must not leave an earlier group applied.
	TEST_F( LogSettingsTests, UpdateAppliesNothingWhenAnyGroupHasAnUnknownTag ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		EXPECT_THROW( updateLogSettings(R"({text: {ql: "Trace"}, binary: {sqll: "Critical"}})", {}, app), Exception );
		//if_contains, not at: with T8's restore in place `ql` is configured on neither logger, and reading it as a key that
		//has to exist was this test borrowing the override UpdateSetsATagLevel used to leak into it.
		let text = logSettings( {"text"} ).at( "text" ).as_object();//held: if_contains returns a pointer into it, and the query result is a temporary.
		let ql = text.if_contains( "ql" );
		EXPECT_TRUE( !ql || ql->as_string()!="Trace" ) << "the good group was applied before the bad one was read";
	}

	//app-review4 #7:  a level it did not know was Error, so "debug" quieted the log it was to open, and one of another type cleared
	//the override.
	TEST_F( LogSettingsTests, UpdateRejectsWhatIsNoLevel ){
		auto app = ms<AppStub>();
		app->SetAppPKs( 42, 1 );
		let before = serialize( logSettings({"text", "binary"}) );
		for( sv level : {R"("debug")", R"("Info")", R"("Warn")", R"("")", R"("3")", "3", "true", "{}"} ){
			EXPECT_THROW( updateLogSettings(Ƒ("{{text: {{default: {}}}}}", level), {}, app), Exception ) << level;
			EXPECT_THROW( updateLogSettings(Ƒ("{{text: {{settings: {}}}}}", level), {}, app), Exception ) << level;
			EXPECT_THROW( updateLogSettings(Ƒ("{{text: {{break: {}}}}}", level), {}, app), Exception ) << level;
			EXPECT_THROW( updateLogSettings(Ƒ("{{text: {{ql: \"Trace\"}}, binary: {{sql: {}}}, persist: false}}", level), {}, app), Exception ) << level << ":  the app server's push, and a good sink before the bad one";
		}
		EXPECT_THROW( updateLogSettings("{text: {default: $level}}", jobject{{"level", "debug"}}, app), Exception ) << "a variable's";
		EXPECT_EQ( serialize(logSettings({"text", "binary"})), before ) << "nothing was applied";
		EXPECT_EQ( app->Queries, 0u ) << "nor forwarded to be stored";
	}

	//instanceTagLevel groups the tags under their level, since a combined tag is only spellable as an array and an array
	//is no object key; SetLevels and the config file key on the tag.  The flip between them has to be lossless, or an
	//instance silently drops at startup the overrides the app server just handed it.
	TEST_F( LogSettingsTests, ToTagLevelsFlipsTheGrouping ){
		jobject grouped;
		grouped["Debug"] = jarray{ ToValue(ELogTags::Sql), ToValue(ELogTags::SocketClientRead) };
		grouped["Warning"] = jarray{ jstring{"default"} };
		let flat = ToTagLevels( grouped );
		ASSERT_EQ( flat.size(), 3u );
		EXPECT_EQ( flat.at("sql").as_string(), "Debug" );
		EXPECT_EQ( flat.at("default").as_string(), "Warning" ) << "the default level rides as the 'default' tag - parseTags looks for that exact spelling";
		auto found = false;//the combined tag joins back with the separator ToLogTags splits on, whatever order the bits came out in.
		for( let& kv : flat )
			found |= kv.key()!="sql" && kv.key()!="default" && ToLogTags(sv{kv.key()})==ELogTags::SocketClientRead;
		EXPECT_TRUE( found );
	}

	//updateInstanceTagLevel takes a record per override for the same reason: `tags` is a value, so a combined tag can be
	//an array there too.  Either spelling of it arrives - the parts, or the joined name - and both flatten the same.
	TEST_F( LogSettingsTests, ToTagLevelsReadsTheMutationArgument ){
		let flat = ToTagLevels( jarray{
			jobject{ {"tags", jarray{jstring{"socket"},jstring{"client"},jstring{"read"}}}, {"level", "Debug"} },
			jobject{ {"tags", jarray{jstring{"socket.client.write"}}}, {"level", "Error"} },
			jobject{ {"tags", jarray{jstring{"crypto"}}}, {"level", nullptr} },
			jobject{ {"tags", jarray{jstring{"parsing"}}} }//no level at all - the same "remove this override" a null is.
		} );
		ASSERT_EQ( flat.size(), 4u );
		EXPECT_TRUE( flat.contains("socket.client.read") ) << "the parts join with the separator ToLogTags splits on";
		EXPECT_EQ( flat.at("socket.client.write").as_string(), "Error" );
		EXPECT_TRUE( flat.at("crypto").is_null() );
		EXPECT_TRUE( flat.at("parsing").is_null() );

		let roundTrip = ToTagLevels( ToTagLevelArray(flat) );//and back out to the wire and in again.
		EXPECT_EQ( serialize(roundTrip), serialize(flat) );
	}

	TEST_F( LogSettingsTests, IsApplicable ){
		static const vector<sp<DB::AppSchema>> noSchemas;
		let mutation = []( sv command )ε{ return QL::MutationQL{ string{command}, jobject{}, ms<jobject>(), optional<QL::TableQL>{}, true, noSchemas, true }; };
		EXPECT_TRUE( LogSettingsMAwait::IsApplicable(mutation("updateLogSetting")) );
		EXPECT_TRUE( LogSettingsMAwait::IsApplicable(mutation("updateLogSettings")) );
		EXPECT_FALSE( LogSettingsMAwait::IsApplicable(mutation("updateLogLevel")) );
		EXPECT_FALSE( LogSettingsMAwait::IsApplicable(mutation("updateUser")) );
	}

	//T8: declared last, so what it reads is whatever the tests above it left on the process-wide logger.  Overrides are as
	//shared as the default level was, and were not being put back: `ql` at Critical outlived UpdateSetsATagLevel and every
	//suite after this one ran under it - and `Critical` on a tag is close enough to silence to hide a diagnostic.
	TEST_F( LogSettingsTests, TearDownRestoresTagLevels ){
		let text = logSettings( {"text"} ).at( "text" ).as_object();
		EXPECT_FALSE( text.contains("ql") ) << "UpdateSetsATagLevel's override outlived its test";
		EXPECT_FALSE( text.contains(ToName(ELogTags::SocketClientRead)) ) << "UpdateRejectsAnUnknownTagInACombinedKey's override outlived its test";
		EXPECT_EQ( text.at("app").as_string(), "Trace" ) << "…and what the settings did configure is still configured";
		EXPECT_EQ( text.at("settings").as_string(), "Debug" );
	}
}