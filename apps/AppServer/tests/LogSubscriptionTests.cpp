//325-logs-resource review #8:  SubscribeLog::Write, on whatever thread logged, only matches and queues;  a thread of its own runs
//the subscriber's gate and writes the line to the session.  A `logs` subscription over the socket still gets its line.
#include <jde/fwk/co/BlockAwait.h>
#include <jde/web/server/IWebsocketSession.h>
#include "helpers.h"
#include "../src/SubscribeLog.h"

#define let const auto
namespace Jde::App::Server::Tests{
	Ω log()ε->SubscribeLog&{ return Logging::GetLogger<SubscribeLog>(); }
	Ω connect( str instanceName )ε->sp<RawClientSession>{
		auto client = Connect();
		RegisterInstance( *client, "Tests.LogSubscription", instanceName, "logsub-host", 0 );
		return client;
	}
	//the subscription's id, and why it was refused, empty if it wasn't.
	Ω answer( RawClientSession& client, sv args, sv fields )ε->std::pair<RequestId,string>{
		let requestId = Send( client, [&](auto& m){ m.mutable_subscription()->set_text( Ƒ("subscription LogCreated{{ logCreated({}){{ {} }} }}", args, fields) ); } );
		let ack = client.WaitFor( [=](const FromServerMessage& r){ return r.request_id()==requestId && (r.value_case()==FromServerMessage::kSubscriptionAck || r.value_case()==FromServerMessage::kException); } );
		return { requestId, !ack ? "no answer" : ack->value_case()==FromServerMessage::kException ? ack->exception().what() : string{} };
	}
	//the subscription's id, 0 if it wasn't acknowledged.
	Ω subscribe( RawClientSession& client, sv args, sv fields="id" )ε->RequestId{
		let [id, refusal] = answer( client, args, fields );
		EXPECT_EQ( refusal, "" ) << args;
		return refusal.empty() ? id : 0;
	}
	Ω unsubscribe( RawClientSession& client, RequestId id )ι->void{ Send( client, [&](auto& m){ m.mutable_unsubscription()->add_request_ids( id ); } ); }
	//the next line delivered for the subscription, its first argument.
	Ω nextArg( RawClientSession& client, RequestId id, std::chrono::seconds timeout=std::chrono::seconds{10} )ι->optional<string>{
		let line = client.WaitFor( [=](const FromServerMessage& r){ return r.value_case()==FromServerMessage::kTraces && r.traces().values_size() && r.traces().values(0).id()==id; }, timeout );
		return line && line->traces().values( 0 ).args_size() ? optional<string>{ line->traces().values(0).args(0) } : nullopt;
	}
	//of the lines logged, the first arguments of those a subscription delivers.  A second one's line, logged last, says when they are in.
	Ω delivered( RawClientSession& client, sv args, sv fields, const function<void()>& log )ε->vector<string>{
		let id = subscribe( client, args, fields );
		let end = subscribe( client, R"(level:"Information", text:"LogSubscriptionTests end {}")" );
		log();
		INFOT( ELogTags::Test, "LogSubscriptionTests end {}", "end" );
		EXPECT_EQ( nextArg(client, end), "end" );
		vector<string> y;
		while( auto arg = nextArg(client, id, std::chrono::seconds{0}) )
			y.push_back( move(*arg) );
		unsubscribe( client, id );
		unsubscribe( client, end );
		return y;
	}

	TEST( LogSubscriptionTests, ASubscriberGetsTheLineFromTheDeliveryThread ){
		constexpr sv marker{ "LogSubscriptionTests delivery marker" };
		auto client = Connect();
		RegisterInstance( *client, "Tests.LogSubscription", "subscriber", "logsub-host", 0 );//adopts a session - a subscription needs one.
		let requestId = Send( *client, [&](auto& m){ m.mutable_subscription()->set_text( Ƒ(R"(subscription LogCreated{{ logCreated(level:"Information", text:"{}"){{ id }} }})", marker) ); } );
		let ack = client->WaitFor( [=](const FromServerMessage& r){ return r.request_id()==requestId && (r.value_case()==FromServerMessage::kSubscriptionAck || r.value_case()==FromServerMessage::kException); } );
		ASSERT_TRUE( ack );
		ASSERT_EQ( ack->value_case(), FromServerMessage::kSubscriptionAck ) << ack->exception().what();

		INFOT( ELogTags::Test, "LogSubscriptionTests delivery marker" );//the filter's text:  the template, as Write tests it.
		let line = client->WaitFor( [=](const FromServerMessage& r){ return r.value_case()==FromServerMessage::kTraces && r.traces().values_size() && r.traces().values(0).id()==requestId; } );
		EXPECT_TRUE( line ) << "no line for the subscription";
		BlockAwait( client->Close(true, SRCE_CUR) );
	}
	//reviews-issue/log-pass2.md #5:  an args filter passes a line if any of its arguments matches, as the archive's does, and
	//no line without arguments.  ANDing passed every argument-less line in the process and dropped the one asked for.
	TEST( LogSubscriptionTests, AnArgsFilterMatchesAnyArgument ){
		constexpr sv wanted{ "LogSubscriptionTests timeout" };
		auto client = Connect();
		RegisterInstance( *client, "Tests.LogSubscription", "args", "logsub-host", 0 );
		let requestId = Send( *client, [&](auto& m){ m.mutable_subscription()->set_text( Ƒ(R"(subscription LogCreated{{ logCreated(level:"Information", args:"{}"){{ id }} }})", wanted) ); } );
		let ack = client->WaitFor( [=](const FromServerMessage& r){ return r.request_id()==requestId && (r.value_case()==FromServerMessage::kSubscriptionAck || r.value_case()==FromServerMessage::kException); } );
		ASSERT_TRUE( ack );
		ASSERT_EQ( ack->value_case(), FromServerMessage::kSubscriptionAck ) << ack->exception().what();

		INFOT( ELogTags::Test, "LogSubscriptionTests args none" );
		INFOT( ELogTags::Test, "LogSubscriptionTests args {}", "other" );
		INFOT( ELogTags::Test, "LogSubscriptionTests args {} {}", string{wanted}, "conn 3" );
		let line = client->WaitFor( [=](const FromServerMessage& r){ return r.value_case()==FromServerMessage::kTraces && r.traces().values_size() && r.traces().values(0).id()==requestId; } );
		ASSERT_TRUE( line ) << "no line for the subscription";
		let& first = line->traces().values( 0 );
		ASSERT_EQ( first.args_size(), 2 ) << "the first line delivered isn't the one with the argument";
		EXPECT_EQ( first.args(0), wanted );
		EXPECT_EQ( first.args(1), "conn 3" );
		BlockAwait( client->Close(true, SRCE_CUR) );
	}
	//web-review4 #1:  what reading a subscription's arguments logs is a line for the subscribers, on the same thread.
	TEST( LogSubscriptionTests, ASubscriptionWhoseArgumentsLogIsAnswered ){
		auto client = connect( "arguments" );
		ASSERT_TRUE( subscribe(*client, R"(tags:"settings")") );
		EXPECT_EQ( answer(*client, R"(level:"warning")", "id").second, "'warning' is not a log level." );
		EXPECT_EQ( answer(*client, R"(tags:["sql","nosuchtag"])", "id").second, "'\"nosuchtag\"' is not a log tag." );
		BlockAwait( client->Close(true, SRCE_CUR) );
	}
	//web-review4 #19:  a subscription's arguments are read as a `logs` query's.  A level was a floor, whatever its operator.
	TEST( LogSubscriptionTests, ALevelIsTestedAsTheQuerysIs ){
		using Args = vector<string>;
		auto client = connect( "levels" );
		for( let& [level, expected] : vector<std::pair<sv,Args>>{
			{ R"({lte:"Information"})", {"Debug", "Information"} },
			{ "{lt:3}", {"Debug", "Information"} },
			{ R"({ne:"Information"})", {"Debug", "Warning", "Error"} },
			{ R"({gt:"Information"})", {"Warning", "Error"} },
			{ R"({gte:"Information", lt:"Error"})", {"Information", "Warning"} },
			{ R"(["Debug","Error"])", {"Debug", "Error"} },
			{ R"("Warning")", {"Warning"} },
			{ "3", {"Warning"} } } ){
			EXPECT_EQ( delivered(*client, Ƒ(R"(level:{}, text:"LogSubscriptionTests level {{}}")", level), "id", []{
				for( let l : {ELogLevel::Debug, ELogLevel::Information, ELogLevel::Warning, ELogLevel::Error} )
					Logging::Log( Logging::Entry{SRCE_CUR, l, ELogTags::Test, "LogSubscriptionTests level {}", ToString(l)} );
			}), expected ) << level;
		}
		BlockAwait( client->Close(true, SRCE_CUR) );
	}
	//The query's names for a forwarded line's origin, 0 for this process's own as the query answers.  appPK and appConnectionPK were read.
	TEST( LogSubscriptionTests, AnInstancesLinesAreAskedForAsTheQueryAsks ){
		using Args = vector<string>;
		auto client = Connect();
		let pks = RegisterInstance( *client, "Tests.LogSubscription", "origin", "logsub-host", 0 );
		for( let& [origin, expected] : vector<std::pair<string,Args>>{
			{ Ƒ("appId:{}", pks.Program), {"forwarded"} },
			{ Ƒ("appInstanceId:{}", pks.Instance), {"forwarded"} },
			{ Ƒ("appId:{}, appInstanceId:{}", pks.Program, pks.Instance+1), {} },
			{ "appId:0", {"own"} },
			{ "appInstanceId:0", {"own"} } } ){
			EXPECT_EQ( delivered(*client, Ƒ(R"({}, text:"LogSubscriptionTests origin {{}}")", origin), "id", [&]{
				INFOT( ELogTags::Test, "LogSubscriptionTests origin {}", "own" );
				Logging::Log( {Logging::Entry{SRCE_CUR, ELogLevel::Information, ELogTags::Test, "LogSubscriptionTests origin {}", "forwarded"}, pks.Program, pks.Instance} );//as SaveLogBatch does.
			}), expected ) << origin;
		}
		BlockAwait( client->Close(true, SRCE_CUR) );
	}
	TEST( LogSubscriptionTests, AFileFunctionOrUserIsAskedForAsTheQueryAsks ){
		using Args = vector<string>;
		auto client = connect( "source" );
		for( let& [fields, expected] : vector<std::pair<sv,Args>>{
			{ R"(file(name:"a.cpp"){ name })", {"a"} },
			{ R"(function(name:{ne:"A"}){ name })", {"b"} },
			{ "user(id:8){ id }", {"b"} } } ){
			EXPECT_EQ( delivered(*client, R"(text:"LogSubscriptionTests source {}")", fields, []{
				for( let& [name, user] : {std::pair{"a", 7}, std::pair{"b", 8}} )
					Logging::Log( Logging::Entry{ELogLevel::Information, ELogTags::Test, 1, Clock::now(), Jde::UserPK{(Jde::UserPK::Type)user}, "LogSubscriptionTests source {}", Ƒ("{}.cpp", name), string{(char)std::toupper(name[0])}, {string{name}}} );
			}), expected ) << fields;
		}
		BlockAwait( client->Close(true, SRCE_CUR) );
	}
	//web-review4 #17:  the level was set for a line carrying every tag the subscription names, where any one matches it.
	TEST( LogSubscriptionTests, ASubscriptionLowersEachTagItNames ){
		constexpr auto both = ELogTags::Test | ELogTags::Scheduler;
		ASSERT_EQ( log().MinLevel(ELogTags::Test), ELogLevel::Information );
		for( sv args : {R"(level:"Debug", text:"LogSubscriptionTests lowers {}")", R"(level:"Debug", tags:["test","scheduler"], text:"LogSubscriptionTests lowers {}")"} ){
			auto client = connect( "lowers" );
			let id = subscribe( *client, args );
			ASSERT_TRUE( id );
			DBGT( ELogTags::Test, "LogSubscriptionTests lowers {}", "one" );
			EXPECT_EQ( nextArg(*client, id), "one" ) << args;
			DBGT( both, "LogSubscriptionTests lowers {}", "both" );
			EXPECT_EQ( nextArg(*client, id), "both" ) << args;
			EXPECT_EQ( log().MinLevel(ELogTags::Test | ELogTags::Sql), ELogLevel::Debug ) << args;
			BlockAwait( client->Close(true, SRCE_CUR) );
			EXPECT_TRUE( WaitUntil([]{ return log().MinLevel(ELogTags::Test)==ELogLevel::Information && log().MinLevel(both)==ELogLevel::Information; }) ) << args;
		}
	}
	TEST( LogSubscriptionTests, ATagTurnedOffStaysOff ){
		log().SetLevel( ELogTags::Scheduler, ELogLevel::NoLog );
		struct Restore final{ ~Restore(){ log().ClearLevel( ELogTags::Scheduler ); } } restore;
		auto client = connect( "off" );
		ASSERT_TRUE( subscribe(*client, R"(level:"Debug", text:"LogSubscriptionTests off")") );
		ASSERT_TRUE( subscribe(*client, R"(level:"Debug", tags:"scheduler", text:"LogSubscriptionTests off")") );
		EXPECT_EQ( log().MinLevel(ELogTags::Test), ELogLevel::Debug );
		EXPECT_EQ( log().MinLevel(ELogTags::Scheduler), ELogLevel::NoLog );
		BlockAwait( client->Close(true, SRCE_CUR) );
	}
	//web-review4 #18:  an unsubscribe only reached the QL's subscriptions.
	TEST( LogSubscriptionTests, AnUnsubscribeEndsThatOneAlone ){
		auto client = connect( "unsubscribe" );
		let kept = subscribe( *client, R"(level:{gte:"Debug"}, tags:"test", text:"LogSubscriptionTests unsubscribe {}")" );
		let ended = subscribe( *client, R"(level:{gte:"Trace"}, tags:"test", text:"LogSubscriptionTests unsubscribe {}")" );
		ASSERT_TRUE( kept && ended );
		TRACET( ELogTags::Test, "LogSubscriptionTests unsubscribe {}", "trace" );
		EXPECT_EQ( nextArg(*client, ended), "trace" );

		unsubscribe( *client, ended );
		ASSERT_TRUE( WaitUntil([]{ return log().MinLevel(ELogTags::Test)==ELogLevel::Debug; }) ) << "the level is the one left's";
		INFOT( ELogTags::Test, "LogSubscriptionTests unsubscribe {}", "after" );
		EXPECT_EQ( nextArg(*client, kept), "after" );
		EXPECT_FALSE( client->WaitFor([=](const FromServerMessage& r){ return r.value_case()==FromServerMessage::kTraces && r.traces().values(0).id()==ended; }, std::chrono::seconds{0}) ) << "queued ahead of the one kept";

		unsubscribe( *client, kept );
		EXPECT_TRUE( WaitUntil([]{ return log().MinLevel(ELogTags::Test)==ELogLevel::Information; }) );
		BlockAwait( client->Close(true, SRCE_CUR) );
	}
	//Several at once, with lines logged meanwhile:  whichever sets the levels last sets them for all that are left.
	TEST( LogSubscriptionTests, SubscriptionsComeAndGoAtOnce ){
		std::atomic<bool> done{};
		std::jthread lines{ [&]{ for( ; !done; std::this_thread::sleep_for(std::chrono::microseconds{100}) ) DBGT( ELogTags::Test, "LogSubscriptionTests at once {}", "x" ); } };
		{
			vector<std::jthread> clients;
			for( uint i{}; i<4; ++i )
				clients.emplace_back( [i]{
					auto client = connect( Ƒ("atOnce{}", i) );
					for( uint j{}; j<25; ++j ){
						let id = subscribe( *client, i%2 ? R"(level:"Debug", tags:"test", text:"LogSubscriptionTests none")" : R"(level:"Trace", text:"LogSubscriptionTests none")" );
						if( j%2 )
							unsubscribe( *client, id );
					}
					BlockAwait( client->Close(true, SRCE_CUR) );
				} );
		}
		done = true;
		EXPECT_TRUE( WaitUntil([]{ return log().MinLevel(ELogTags::Test)==ELogLevel::Information; }) );
		EXPECT_TRUE( log().Overrides()==TagLevels{} );
	}

	//A session with no socket, which keeps the line it is given.
	struct KeepingSession final : Web::Server::IWebsocketSession{
		KeepingSession()ι:IWebsocketSession{ nullptr, {}, {}, 0 }{}
		α WriteSubscription( uint32, uint32, const Logging::Entry& e, const QL::Subscription& )ι->void override{ Line = e; Written.Notify(); }
		optional<Logging::Entry> Line;
		absl::Notification Written;
	private:
		α WriteSubscription( const jvalue&, RequestId )ι->void override{}
		α WriteSubscriptionAck( flat_set<QL::SubscriptionId>&&, RequestId )ι->void override{}
		α WriteComplete( RequestId )ι->void override{}
		α WriteException( runtime_error&&, RequestId, SL )ι->void override{}
		α WriteException( string&&, RequestId, SL )ι->void override{}
		α UserPK()Ι->Jde::UserPK override{ return {}; }
		α OnRead( const char*, uint )ι->void override{}
		α SendAck( uint32 )ι->void override{}
		α SendQueryClient( QL::TableQL&&, Jde::UserPK, RequestId )ε->void override{}
		α LocalQL()Ι->sp<QL::IQL> override{ return {}; }
	};
	//web-review4 #29:  the queue's copy viewed its template, file and function in the library that logged it, which a FreeLibrary
	//before the delivery unmaps.
	TEST( LogSubscriptionTests, AQueuedLineOwnsItsNames ){
		static constexpr char literal[]{ "LogSubscriptionTests view {}" };
		let session = ms<KeepingSession>();
		const uint32 appPK{ 1 }; const ConnectionPK connectionPK{ 1 };
		SubscribeLog log{ {}, appPK, connectionPK };
		log.Add( session, QL::ParseSubscriptions("subscription LogCreated{ logCreated{ id } }", {}, {}), {} );
		const Logging::Entry e{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, literal, 1 };
		ASSERT_EQ( e.Text().data(), literal );
		log.Write( e );
		ASSERT_TRUE( session->Written.WaitForNotificationWithTimeout(absl::Seconds(10)) );
		let& line = *session->Line;
		EXPECT_NE( line.Text().data(), literal ) << "the template";
		EXPECT_NE( line.File().data(), e.File().data() ) << "the file";
		EXPECT_NE( line.Function().data(), e.Function().data() ) << "the function";
		EXPECT_EQ( line.Text(), e.Text() );
		EXPECT_EQ( line.Id(), e.Id() );
		EXPECT_EQ( line.FileId(), e.FileId() );
		EXPECT_EQ( line.FunctionId(), e.FunctionId() );
		EXPECT_EQ( line.Arguments, e.Arguments );
		log.Shutdown( false, SRCE_CUR );
	}
}