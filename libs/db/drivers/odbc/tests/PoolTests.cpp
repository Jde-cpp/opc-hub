#include <thread>
#include <jde/fwk/process/process.h>
#include <jde/fwk/settings.h>
#include <jde/db/DBException.h>
#include <jde/db/IDataSource.h>

#define let const auto

namespace Jde::DB::Odbc::Tests{
	//#733:  sessions on a real SQL Server, under Jde.DB.Odbc.Tests.sqlServer, whose args name the DSN.  A test's data source
	//has an APP of its own, which keys its own driver manager pool and names its sessions in the server's views.
	struct Connection final{
		_int Spid;
		string Connected;
		α operator<=>( const Connection& )Ι=default;
	};
	struct PoolTests : ::testing::Test{
		α SetUp()->void override{
			if( !Settings::FindString("/testing/sqlServer") )
				GTEST_SKIP() << "No DSN in /testing/sqlServer:  Jde.DB.Odbc.Tests.sqlServer names one.";
			_monitor = DataSource( "OdbcPoolTests.Monitor" );
			if( _monitor->ScalerSync<_int>(Sql{"select cast(has_perms_by_name(null, null, 'VIEW SERVER STATE')+has_perms_by_name(null, null, 'ALTER ANY CONNECTION') as bigint)"})<2 )
				GTEST_SKIP() << "The login needs VIEW SERVER STATE, to see the sessions, and ALTER ANY CONNECTION, to kill them.";
		}
		Ω DataSource( sv app, sv keys={}, jobject config={} )->sp<IDataSource>{
			config["driver"] = ( Process::ExePath().parent_path()/"Jde.DB.Odbc.dll" ).string();
			config["connectionString"] = Ƒ( "{};APP={}{}", *Settings::FindString("/testing/sqlServer"), app, keys );
			return DB::DataSource( config );
		}
		Ω Current( IDataSource& ds )->Connection{
			let rows = ds.Select( Sql{"select cast(@@spid as bigint), convert(varchar(27), connect_time, 121) from sys.dm_exec_connections where session_id=@@spid"} );
			return { rows.at(0).Get<_int>(0), rows.at(0).GetString(1) };
		}
		//What the server holds for `app`:  in use or idle in the driver manager's pool.
		α Sessions( sv app )->vector<Connection>{
			vector<Connection> y;
			for( let& row : _monitor->Select(Sql{"select cast(c.session_id as bigint), convert(varchar(27), c.connect_time, 121) from sys.dm_exec_connections c join sys.dm_exec_sessions s on s.session_id=c.session_id where s.program_name=?", {Value{string{app}}}}) )
				y.push_back( {row.Get<_int>(0), row.GetString(1)} );
			return y;
		}
		α Requests( sv app )->uint{
			return (uint)_monitor->ScalerSync<_int>( Sql{"select cast(count(*) as bigint) from sys.dm_exec_requests r join sys.dm_exec_sessions s on s.session_id=r.session_id where s.program_name=?", {Value{string{app}}}} );
		}
		α Kill( sv app )->vector<Connection>{
			let killed = Sessions( app );
			for( let& session : killed )
				_monitor->ExecuteSync( Sql{Ƒ("kill {}", session.Spid)} );
			for( let until = steady_clock::now()+5s; Sessions(app).size() && steady_clock::now()<until; )
				std::this_thread::sleep_for( 10ms );
			return killed;
		}
		//Holds a session of ds for 1 s, from a thread, and returns once the server shows the statement in flight.
		α Hold( sp<IDataSource> ds, sv app, std::atomic<bool>& failed )->std::jthread{
			std::jthread holder{ [ds, &failed]{
				try{
					ds->ExecuteSync( Sql{"waitfor delay '00:00:01'"} );
				}
				catch( const std::exception& ){
					failed = true;
				}
			} };
			for( let until = steady_clock::now()+5s; !Requests(app) && steady_clock::now()<until; )
				std::this_thread::sleep_for( 10ms );
			return holder;
		}
		sp<IDataSource> _monitor;
	};

	//The driver manager reuses a connection:  it opened a second on its first reuse here, and none after.
	TEST_F( PoolTests, StatementsShareASession ){
		auto ds = DataSource( "OdbcPoolTests.Share" );
		std::set<Connection> connections;
		for( uint i=0; i<10; ++i )
			connections.insert( Current(*ds) );
		EXPECT_LE( connections.size(), 2u );
	}

	//The driver manager has no limit:  each statement in flight held a connection of its own, so a burst reached the
	//server's limit.  It still keeps idle connections it passes over, on every SQL Server driver here:  6 to 14 for 4 in use
	//on Driver 17, where the burst without the limit opened one for each statement.  So the connections are bounded by
	//maxSessions, not held to it, and stay under one per statement.
	TEST_F( PoolTests, BurstWaitsForASession ){
		constexpr uint max{ 4 }, statements{ 6*max };
		constexpr sv app{ "OdbcPoolTests.Burst" };
		auto ds = DataSource( app, {}, jobject{{"maxSessions", max}} );
		std::atomic<uint> failed{};
		std::atomic<bool> done{};
		uint requests{}, connections{};
		string samplerError;
		std::jthread sampler{ [&]{
			try{
				for( ; !done; std::this_thread::sleep_for(5ms) ){
					requests = std::max( requests, Requests(app) );
					connections = std::max<uint>( connections, Sessions(app).size() );
				}
			}
			catch( const std::exception& e ){//escaping its thread would terminate the suite.
				samplerError = e.what();
			}
		} };
		{
			vector<std::jthread> burst;
			for( uint i=0; i<statements; ++i )
				burst.emplace_back( [&]{
					try{
						BlockAwait<QueryAwait,Result>( ds->Query(Sql{"waitfor delay '00:00:00.100'; select 1"}) );
					}
					catch( const std::exception& ){
						++failed;
					}
				} );
		}
		done = true;
		sampler.join();
		EXPECT_TRUE( samplerError.empty() ) << "the sampler's query failed:  " << samplerError;
		EXPECT_EQ( failed, 0u );
		EXPECT_GT( requests, 0u ) << "the sampler saw none in flight";
		EXPECT_LE( requests, max );
		EXPECT_LT( connections, statements ) << "one for each statement, as with no limit";
	}

	//AtCatalog asks for the current catalog's name.  With every session held it waits its turn and fails, where it took
	//the wait for a failed connect and answered a second data source on the same catalog.
	TEST_F( PoolTests, AtCatalogWaitsForASession ){
		constexpr sv app{ "OdbcPoolTests.AtCatalog" };
		auto ds = DataSource( app, {}, jobject{{"maxSessions", 1}, {"sessionWait", "PT0.1S"}} );
		std::atomic<bool> holderFailed{};
		auto holder = Hold( ds, app, holderFailed );
		ASSERT_GT( Requests(app), 0u ) << "the holder's statement never ran";
		try{
			ds->AtCatalog( _monitor->CatalogName() );
			ADD_FAILURE() << "no throw";
		}
		catch( const DBException& e ){
			EXPECT_EQ( e.Error, EDbError::Connection ) << e.what();
			EXPECT_FALSE( e.Sql.Text.empty() ) << "the statement that waited";
		}
		holder.join();
		EXPECT_FALSE( holderFailed );
	}

	//maxSessions 0 is no limit:  a statement runs while another holds a session.
	TEST_F( PoolTests, ZeroMaxSessionsIsNoLimit ){
		constexpr sv app{ "OdbcPoolTests.NoLimit" };
		auto ds = DataSource( app, {}, jobject{{"maxSessions", 0}, {"sessionWait", "PT0.1S"}} );
		std::atomic<bool> holderFailed{};
		auto holder = Hold( ds, app, holderFailed );
		ASSERT_GT( Requests(app), 0u ) << "the holder's statement never ran";
		EXPECT_NO_THROW( ds->ExecuteSync(Sql{"select 1"}) );
		holder.join();
		EXPECT_FALSE( holderFailed );
	}

	//#44:  a row callback may run a statement on the same data source.  The rows reach it after the statement's session
	//is given back, so with one session the inner statement takes it.
	TEST_F( PoolTests, CallbackRunsAStatement ){
		auto ds = DataSource( "OdbcPoolTests.Callback", {}, jobject{{"maxSessions", 1}, {"sessionWait", "PT0.1S"}} );
		uint seen{}, inner{};
		try{
			ds->Select( Sql{"select 1 union all select 2"}, [&]( Row&& ){
				++seen;
				inner += (uint)ds->Select( Sql{"select 1"} ).size();
			} );
		}
		catch( const DBException& e ){
			ADD_FAILURE() << e.what();
		}
		EXPECT_EQ( seen, 2u );
		EXPECT_EQ( inner, 2u );
	}

	//Whether the driver manager hands a statement one of the dropped sessions or passes them over for a new connection
	//varies, so each test runs enough statements to meet every one.
	Ω statementsAfter( const vector<Connection>& killed )->uint{ return 2*killed.size()+2; }

	//ODBC Driver 17's connection resiliency (ConnectRetryCount, 1 by default) reconnects a pooled session the server
	//dropped, before its statement is sent.
	TEST_F( PoolTests, DroppedSessionIsReplaced ){
		constexpr sv app{ "OdbcPoolTests.Dropped" };
		auto ds = DataSource( app );
		for( uint i=0; i<3; ++i )
			Current( *ds );
		let killed = Kill( app );
		ASSERT_FALSE( killed.empty() );
		for( uint i=0; i<statementsAfter(killed); ++i )
			EXPECT_FALSE( std::ranges::contains(killed, Current(*ds)) );
	}

	//Without resiliency a dropped session fails the statement given it, a Connection error, and the driver manager
	//discards it:  one failure each at most.  The last of statementsAfter's statements may still meet one, so the test runs
	//on until a statement succeeds, which one does within the dropped sessions left.
	TEST_F( PoolTests, DroppedSessionFailsOnceWithoutRetry ){
		constexpr sv app{ "OdbcPoolTests.NoRetry" };
		auto ds = DataSource( app, ";ConnectRetryCount=0" );
		for( uint i=0; i<3; ++i )
			Current( *ds );
		let killed = Kill( app );
		ASSERT_FALSE( killed.empty() );
		uint failures{};
		bool lastFailed{};
		for( uint i=0; i<statementsAfter(killed) || (lastFailed && failures<=killed.size()); ++i ){
			try{
				EXPECT_FALSE( std::ranges::contains(killed, Current(*ds)) );
				lastFailed = false;
			}
			catch( const DBException& e ){
				EXPECT_EQ( e.Error, EDbError::Connection ) << e.what();
				++failures;
				lastFailed = true;
			}
		}
		EXPECT_LE( failures, killed.size() );
		EXPECT_FALSE( lastFailed ) << "no statement succeeded after the last failure";
	}
}