#include <thread>
#ifndef _WIN32
	#include <dlfcn.h>
#endif
#include <boost/asio/as_tuple.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/connect.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>
#include <jde/fwk/process/execution.h>
#include <jde/fwk/process/process.h>
#include <jde/fwk/settings.h>
#include <jde/db/DBException.h>
#include <jde/db/IDataSource.h>
#include <jde/tests/Capture.h>

#define let const auto

namespace Jde::DB::MySql::Tests{
	namespace asio = boost::asio;
	//#733:  the awaited statements' sessions.  The driver is loaded from the build, never linked.
	Ω driver()->fs::path{
#ifdef _WIN32
		return Process::ExePath().parent_path()/"Jde.DB.MySql.dll";
#else
		return Process::ExePath().parent_path().parent_path()/"lib"/"libJde.DB.MySql.so";
#endif
	}
	Ω dataSource( jobject config )->sp<IDataSource>{
		config["driver"] = driver().string();
		return DB::DataSource( config );
	}
	Ω unreachable( jobject config={} )->sp<IDataSource>{//nothing listens on port 1.
		for( let& [key, value] : jobject{{"host", "127.0.0.1"}, {"port", 1}, {"username", "nobody"}, {"password", ""}, {"schema", "jde"}} )
			config.emplace( key, value );
		return dataSource( move(config) );
	}
	Ω query( IDataSource& ds, string sql )->Result{ return BlockAwait<QueryAwait,Result>( ds.Query(Sql{move(sql)}) ); }
	Ω loaded()->bool{
#ifdef _WIN32
		return ::GetModuleHandleW( L"Jde.DB.MySql.dll" );
#else
		return ::dlopen( driver().c_str(), RTLD_LAZY | RTLD_NOLOAD );
#endif
	}

	//First, as the process's first awaited statement:  one before it pins the driver.  A statement that fails before it
	//takes a session, here at its parameters, leaves the driver loaded too:  its strand registered asio's strand service from
	//the driver's image.
	TEST( ConnectTests, AStatementThatFailsFirstKeepsTheDriverLoaded ){
		{
			auto ds = unreachable();
			EXPECT_THROW( (BlockAwait<QueryAwait,Result>(ds->Query(Sql{"select 1"}, true))), DBException ) << "an OUT parameter with no parameters";
		}
		EXPECT_TRUE( loaded() );
	}

	//A connect that is refused fails its statement at once, as it did before the pool, and leaves no place taken:  the
	//second statement connects for itself.
	TEST( ConnectTests, UnreachableServerFailsAtOnce ){
		auto ds = unreachable();
		for( uint i=0; i<2; ++i ){
			let start = steady_clock::now();
			try{
				query( *ds, "select 1" );
				ADD_FAILURE() << "no throw";
			}
			catch( const DBException& e ){
				EXPECT_EQ( e.Error, EDbError::Connection ) << e.what();
				EXPECT_EQ( e.Sql.Text, "select 1" ) << "the statement it failed";
			}
			EXPECT_LT( steady_clock::now()-start, 5s );
		}
	}

	//An awaited statement leaves the driver loaded after its last data source:  unloaded, it left the executor's io_context
	//services in the freed image, and the process crashed at exit.
	TEST( ConnectTests, QueryKeepsTheDriverLoaded ){
		{
			auto ds = unreachable();
			EXPECT_THROW( query(*ds, "select 1"), DBException );
		}
		EXPECT_TRUE( loaded() );
	}

	//A session setting that doesn't parse is warned of, not silently replaced by its default.
	TEST( ConnectTests, UnreadableSessionSettingsWarn ){
		Logging::Capture capture{ ELogLevel::Warning };
		auto ds = unreachable( jobject{{"maxSessions", "64"}, {"sessionWait", 60}, {"sessionIdle", 300}} );
		EXPECT_TRUE( ds );
		let found = [&]( sv prefix ){ return capture.Find( [prefix]( const auto& e ){ return e.Message().starts_with(prefix); } ).size(); };
		EXPECT_EQ( found("Ignoring maxSessions \"64\""), 1u );
		EXPECT_EQ( found("Ignoring sessionWait 60"), 1u );
		EXPECT_EQ( found("Ignoring sessionIdle 300"), 1u );
	}

	//A data source at no schema is refused:  a pooled session keeps the last schema it was at, and a statement there would
	//run in another data source's.
	TEST( ConnectTests, EmptySchemaIsRefused ){
		EXPECT_THROW( unreachable(jobject{{"schema", ""}}), Exception );
		EXPECT_THROW( unreachable()->AtSchema(""), Exception );
	}

	//On a real MySQL, under Jde.DB.MySql.Tests.mysql, whose args name the server.  A test sees and kills its own login's
	//sessions alone, which needs no privilege.
	struct Session final{
		uint Id;
		string TimeZone;
		string Schema;
	};
	struct Burst final{
		vector<Session> Sessions;
		vector<string> Failures;
		α Ids()Ι->std::set<uint>{
			std::set<uint> y;
			for( let& session : Sessions )
				y.insert( session.Id );
			return y;
		}
	};
	//A TCP proxy to the server, on an io_context and a thread of its own.  Stall leaves the connections it has open but
	//passing nothing either way, as a firewall that dropped an idle flow without a reset does.
	struct Proxy final{
		using tcp = asio::ip::tcp;
		Proxy( string host, uint16 port )ι:
			_acceptor{ _ctx, tcp::endpoint{asio::ip::make_address("127.0.0.1"), 0} },
			_server{ tcp::resolver{_ctx}.resolve(host, std::to_string(port)) }{
			Accept();
			_thread = std::jthread{ [this]{ _ctx.run(); } };
		}
		~Proxy(){ _ctx.stop(); }
		α Port()Ι->uint16{ return _acceptor.local_endpoint().port(); }
		α Stall()ι->void{ _stalled = _opened.load(); }
		α Close()ι->void{ asio::post( _ctx, [this]{ for( auto& pair : _pairs ){ if( auto p = pair.lock(); p && p->Index<=_stalled ) p->Close(); } } ); }//what TCP does at last.
	private:
		struct Pair final{
			Pair( tcp::socket client, asio::io_context& ctx, uint index )ι:Client{ move(client) }, Server{ ctx }, Index{ index }{}
			α Close()ι->void{ boost::system::error_code ec; Client.close( ec ); Server.close( ec ); }
			tcp::socket Client, Server;
			const uint Index;
		};
		α Accept()ι->void{
			_acceptor.async_accept( [this]( boost::system::error_code ec, tcp::socket client ){
				if( ec )
					return;
				auto pair = ms<Pair>( move(client), _ctx, ++_opened );
				_pairs.push_back( pair );
				asio::async_connect( pair->Server, _server, [this, pair]( boost::system::error_code ec, auto&& ){
					if( ec )
						return pair->Close();
					asio::co_spawn( _ctx, Pump(pair, pair->Client, pair->Server), asio::detached );
					asio::co_spawn( _ctx, Pump(pair, pair->Server, pair->Client), asio::detached );
				} );
				Accept();
			} );
		}
		α Pump( sp<Pair> pair, tcp::socket& from, tcp::socket& to )ι->asio::awaitable<void>{
			std::array<char, 16*1024> buffer;
			for( ;; ){
				let [ec, size] = co_await from.async_read_some( asio::buffer(buffer), asio::as_tuple(asio::deferred) );
				if( ec )
					break;
				if( pair->Index<=_stalled )
					continue;
				let [writeError, written] = co_await asio::async_write( to, asio::buffer(buffer, size), asio::as_tuple(asio::deferred) );
				if( writeError )
					break;
			}
			pair->Close();
		}
		asio::io_context _ctx;
		tcp::acceptor _acceptor;
		const tcp::resolver::results_type _server;
		vector<wp<Pair>> _pairs;
		std::atomic<uint> _opened{}, _stalled{};
		std::jthread _thread;
	};

	struct PoolTests : ::testing::Test{
		α SetUp()->void override{
			if( !Settings::FindObject("/testing/mysql") )
				GTEST_SKIP() << "No server in /testing/mysql:  Jde.DB.MySql.Tests.mysql names one.";
			_monitor = DataSource();
		}
		Ω DataSource( jobject overrides={} )->sp<IDataSource>{
			jobject config = *Settings::FindObject( "/testing/mysql" );
			for( let& [key, value] : overrides )
				config[key] = value;
			return dataSource( move(config) );
		}
		//`hold`:  seconds the statement keeps its session.
		Ω Current( IDataSource& ds, double hold=0 )->Session{
			let row = query( ds, Ƒ("select connection_id(), @@session.time_zone, database(), sleep({})", hold) ).Rows.at( 0 );
			return { row.Get<uint>(0), row.GetString(1), row.GetString(2) };
		}
		//`statements` at once, each from a thread, over `sources` in turn.
		Ω Run( const vector<sp<IDataSource>>& sources, uint statements, double hold )->Burst{
			Burst y;
			mutex m;
			{
				vector<std::jthread> threads;
				for( uint i=0; i<statements; ++i )
					threads.emplace_back( [&, ds=sources[i%sources.size()]]{
						try{
							auto session = Current( *ds, hold );
							lg _{ m };
							y.Sessions.push_back( move(session) );
						}
						catch( const std::exception& e ){
							lg _{ m };
							y.Failures.push_back( e.what() );
						}
					} );
			}
			return y;
		}
		//The login's statements in flight that carry `marker`.
		α InFlight( sv marker )->uint{
			return _monitor->ScalerSync<uint>( Sql{"select count(*) from information_schema.processlist where id<>connection_id() and info like ?", {Value{Ƒ("%{}%", marker)}}} );
		}
		//Holds a session of ds for 1 s, from a thread, and returns once the server shows the statement in flight.
		α Hold( sp<IDataSource> ds, string marker, std::atomic<bool>& failed )->std::jthread{
			std::jthread holder{ [ds, marker, &failed]{
				try{
					query( *ds, Ƒ("select sleep(1) /*{}*/", marker) );
				}
				catch( const std::exception& ){
					failed = true;
				}
			} };
			for( let until = steady_clock::now()+5s; !InFlight(marker) && steady_clock::now()<until; )
				std::this_thread::sleep_for( 10ms );
			return holder;
		}
		sp<IDataSource> _monitor;
	};

	//One statement after another keeps a session, where each opened a connection.  A second is opened when the next asks
	//while the first is still being reset.
	TEST_F( PoolTests, StatementsShareASession ){
		auto ds = DataSource();
		std::set<uint> ids;
		for( uint i=0; i<10; ++i )
			ids.insert( Current(*ds).Id );
		EXPECT_LE( ids.size(), 2u );
	}

	//The pool's connections carry no schema, and a reset puts a session's time zone and collation back to the server's:  each
	//session is put at its data source's schema, in UTC and at the collation it connected with as it is taken, a new
	//connection and a reset one alike.
	TEST_F( PoolTests, SessionsAreAtTheirSchemaInUtc ){
		auto ds = DataSource();
		for( uint i=0; i<3; ++i ){
			let session = Current( *ds );
			EXPECT_EQ( session.TimeZone, "+00:00" );
			EXPECT_EQ( session.Schema, "information_schema" );
			EXPECT_EQ( query(*ds, "select @@collation_connection").Rows.at(0).GetString(0), "utf8mb4_general_ci" );
		}
	}

	//A burst past maxSessions waits its turn on that many connections, where each statement opened one of its own.
	TEST_F( PoolTests, BurstWaitsForASession ){
		constexpr uint max{ 4 }, statements{ 6*max };
		let burst = Run( {DataSource(jobject{{"maxSessions", max}})}, statements, .1 );
		EXPECT_TRUE( burst.Failures.empty() ) << burst.Failures.front();
		EXPECT_EQ( burst.Sessions.size(), statements );
		let ids = burst.Ids();
		EXPECT_GT( ids.size(), 1u ) << "one at a time";
		EXPECT_LE( ids.size(), max );
	}

	//The server's own limit, below maxSessions:  a connect past it is refused (1040), and its statement waits its turn on the
	//sessions the pool has.  The dev server allows 151, and a burst past that would refuse its other clients, so this runs
	//against a scratch mysqld started with --max-connections=8, by hand.
	TEST_F( PoolTests, BurstPastTheServersLimit ){
		let limit = _monitor->ScalerSync<uint>( Sql{"select @@max_connections"} );
		if( limit>16 )
			GTEST_SKIP() << "The server allows " << limit << " connections:  a burst past that would refuse its other clients.";
		let burst = Run( {DataSource(jobject{{"maxSessions", 0}})}, 3*limit, .1 );
		EXPECT_TRUE( burst.Failures.empty() ) << burst.Failures.size() << " failed, the first:  " << burst.Failures.front();
		EXPECT_EQ( burst.Sessions.size(), 3*limit );
	}

	//With every session in use past sessionWait, a statement fails with a Connection error, a 503, that names it.
	TEST_F( PoolTests, NoSessionWithinTheWaitIsAConnectionError ){
		auto ds = DataSource( jobject{{"maxSessions", 1}, {"sessionWait", "PT0.2S"}} );
		std::atomic<bool> holderFailed{};
		auto holder = Hold( ds, "733-wait", holderFailed );
		ASSERT_GT( InFlight("733-wait"), 0u ) << "the holder's statement never ran";
		try{
			query( *ds, "select 1" );
			ADD_FAILURE() << "no throw";
		}
		catch( const DBException& e ){
			EXPECT_EQ( e.Error, EDbError::Connection ) << e.what();
			EXPECT_EQ( e.Sql.Text, "select 1" ) << "the statement that waited";
			EXPECT_NE( string{e.what()}.find("all 1 are in use"), string::npos ) << e.what();
		}
		holder.join();
		EXPECT_FALSE( holderFailed );
	}

	//maxSessions 0 is no limit:  a statement runs while another holds a session.
	TEST_F( PoolTests, ZeroMaxSessionsIsNoLimit ){
		auto ds = DataSource( jobject{{"maxSessions", 0}, {"sessionWait", "PT0.2S"}} );
		std::atomic<bool> holderFailed{};
		auto holder = Hold( ds, "733-nolimit", holderFailed );
		ASSERT_GT( InFlight("733-nolimit"), 0u ) << "the holder's statement never ran";
		EXPECT_NO_THROW( query(*ds, "select 1") );
		holder.join();
		EXPECT_FALSE( holderFailed );
	}

	//A statement that fails gives its session back, as one that runs does.
	TEST_F( PoolTests, AFailedStatementGivesItsSessionBack ){
		auto ds = DataSource( jobject{{"maxSessions", 1}, {"sessionWait", "PT0.5S"}} );
		for( uint i=0; i<3; ++i ){
			try{
				query( *ds, "selec 1" );
				ADD_FAILURE() << "no throw";
			}
			catch( const DBException& e ){
				EXPECT_EQ( e.Error, EDbError::Syntax ) << e.what();
			}
		}
		EXPECT_NO_THROW( Current(*ds) );
	}

	//The data sources AtSchema makes share the server's sessions and its limit, each statement at its own schema.
	TEST_F( PoolTests, AtSchemaSharesTheSessions ){
		constexpr sv otherSchema{ "test_app_server" };
		_monitor->ExecuteSync( Sql{Ƒ("create database if not exists {}", otherSchema)} );
		constexpr uint max{ 2 };
		auto ds = DataSource( jobject{{"maxSessions", max}} );
		auto other = ds->AtSchema( otherSchema );
		ASSERT_NE( other, ds );
		let burst = Run( {ds, other}, 12, .05 );
		EXPECT_TRUE( burst.Failures.empty() ) << burst.Failures.front();
		EXPECT_LE( burst.Ids().size(), max );
		let at = [&]( sv schema ){ return std::ranges::count_if( burst.Sessions, [schema]( let& session ){ return session.Schema==schema; } ); };
		EXPECT_EQ( at("information_schema"), 6 );
		EXPECT_EQ( at(otherSchema), 6 );
	}

	//A pooled connection the server dropped is found as a statement takes it, before anything of the statement is sent:  the
	//statement takes another, and the pool reconnects the dropped one.
	TEST_F( PoolTests, DroppedSessionIsReplaced ){
		auto ds = DataSource( jobject{{"maxSessions", 3}} );
		let killed = Run( {ds}, 6, .05 ).Ids();
		ASSERT_FALSE( killed.empty() );
		for( let id : killed )
			_monitor->ExecuteSync( Sql{Ƒ("kill {}", id)} );
		Logging::Capture capture{ ELogLevel::Debug };
		for( uint i=0; i<2*killed.size(); ++i ){
			try{
				EXPECT_FALSE( killed.contains(Current(*ds).Id) );
			}
			catch( const DBException& e ){
				ADD_FAILURE() << e.what();
			}
		}
		EXPECT_GT( capture.Find([]( const auto& e ){ return e.Message().starts_with("A pooled session had been dropped"); }).size(), 0u ) << "no statement met a dropped session";
	}

	//Disconnect closes the pool's connections, and the next statement starts it afresh.
	TEST_F( PoolTests, DisconnectStartsThePoolAfresh ){
		auto ds = DataSource();
		let before = Current( *ds ).Id;
		ds->Disconnect();
		EXPECT_NE( Current(*ds).Id, before );
	}

	//The statements that wait for the one session take it in the order they asked.
	TEST_F( PoolTests, WaitsAreServedInOrder ){
		auto ds = DataSource( jobject{{"maxSessions", 1}} );
		std::atomic<bool> holderFailed{};
		auto holder = Hold( ds, "733-order", holderFailed );
		ASSERT_GT( InFlight("733-order"), 0u ) << "the holder's statement never ran";
		vector<uint> order;
		mutex m;
		{
			vector<std::jthread> waiters;
			for( uint i=0; i<4; ++i ){
				waiters.emplace_back( [&, i]{
					try{
						Current( *ds );
						lg _{ m };
						order.push_back( i );
					}
					catch( const std::exception& ){}
				} );
				std::this_thread::sleep_for( 50ms );
			}
		}
		holder.join();
		EXPECT_FALSE( holderFailed );
		EXPECT_EQ( order, (vector<uint>{0, 1, 2, 3}) );
	}

	//Past maxSessions a statement waits its turn, first come first served:  under a steady load of statements, each asking
	//again as its last answers, one that arrives later is answered while the load still runs.  boost's connection_pool
	//passed it over until the load ended.
	Ω load( sp<IDataSource> ds, uint statements, std::atomic<uint>& left )->QueryAwait::Task{
		for( uint i=0; i<statements; ++i ){
			try{
				co_await ds->Query( Sql{"select 1"} );
			}
			catch( const std::exception& ){}
			--left;
		}
	}
	TEST_F( PoolTests, AWaitingStatementKeepsItsPlace ){
		constexpr uint chains{ 6 }, each{ 400 };
		auto ds = DataSource( jobject{{"maxSessions", 2}} );
		std::atomic<uint> left{ chains*each };
		for( uint i=0; i<chains; ++i )
			load( ds, each, left );
		for( uint i=0; i<5; ++i ){
			std::this_thread::sleep_for( 20ms );
			let before = left.load();
			EXPECT_NO_THROW( query(*ds, "select 1") );
			let passed = before-left.load();
			EXPECT_GT( before, 0u ) << "the load ended before the statement was sent";
			EXPECT_LT( passed, 4*chains ) << "statements of the load answered while this one waited";
		}
		for( let until = steady_clock::now()+60s; left && steady_clock::now()<until; )
			std::this_thread::sleep_for( 10ms );
		EXPECT_EQ( left, 0u );
	}

	//sessionWait bounds the wait for a session, not the connect:  at PT0S a statement that needn't wait still connects.
	TEST_F( PoolTests, ZeroWaitStillConnects ){
		auto ds = DataSource( jobject{{"sessionWait", "PT0S"}} );
		EXPECT_NO_THROW( Current(*ds) );
	}

	//A pooled session that answers nothing, as one a firewall dropped without a reset, is given up after 10 s, and its
	//statement opens another in its place:  it is answered before a statement that asked after it.
	TEST_F( PoolTests, AStalledSessionIsReplacedInItsPlace ){
		let& server = *Settings::FindObject( "/testing/mysql" );
		Proxy proxy{ string{Json::FindSV(server, "host").value_or("localhost")}, Json::FindNumber<uint16>(server, "port").value_or(3306) };
		auto ds = DataSource( jobject{{"host", "127.0.0.1"}, {"port", proxy.Port()}, {"maxSessions", 1}} );
		let stalled = Current( *ds ).Id;
		std::this_thread::sleep_for( 200ms );//its reset done, a round trip, so the session is idle as it stalls.
		proxy.Stall();
		Logging::Capture capture{ ELogLevel::Debug };
		vector<string> answered;
		mutex m;
		let ask = [&]( string name ){
			return std::jthread{ [&, name]{
				string y = name;
				try{
					if( Current(*ds).Id==stalled )
						y += " on the stalled session";
				}
				catch( const std::exception& e ){
					y += Ƒ( " failed:  {}", e.what() );
				}
				lg _{ m };
				answered.push_back( y );
			} };
		};
		let start = steady_clock::now();
		{
			auto first = ask( "first" );
			std::this_thread::sleep_for( 200ms );//the first has the stalled session.
			auto second = ask( "second" );
			std::jthread release{ [&]( std::stop_token stop ){//without the timeout, the first waits until the connection closes.
				for( let until = steady_clock::now()+30s; !stop.stop_requested() && steady_clock::now()<until; )
					std::this_thread::sleep_for( 50ms );
				proxy.Close();
			} };
			first.join();
			second.join();
		}
		EXPECT_LT( steady_clock::now()-start, 20s ) << "the stalled session was given up only when it closed";
		EXPECT_EQ( answered, (vector<string>{"first", "second"}) );
		EXPECT_GT( capture.Find([]( const auto& e ){ return e.Message().starts_with("A pooled session had been dropped"); }).size(), 0u );
	}

	//A session idle for sessionIdle is closed, and the next statement opens another.  One that goes on being used stays.
	TEST_F( PoolTests, IdleSessionsClose ){
		auto ds = DataSource( jobject{{"sessionIdle", "PT0.5S"}} );
		let id = Current( *ds ).Id;
		for( uint i=0; i<10; ++i ){
			std::this_thread::sleep_for( 100ms );
			EXPECT_EQ( Current(*ds).Id, id ) << "a session in use was closed";
		}
		let open = [&]{ return _monitor->ScalerSync<uint>( Sql{"select count(*) from information_schema.processlist where id=?", {Value{id}}} ); };
		for( let until = steady_clock::now()+5s; open() && steady_clock::now()<until; )
			std::this_thread::sleep_for( 50ms );
		EXPECT_EQ( open(), 0u ) << "the idle session was never closed";
		EXPECT_NE( Current(*ds).Id, id );
	}

	//A pool whose data sources are gone closes its idle sessions then, not at sessionIdle:  its trim holds it only while it
	//closes one.
	TEST_F( PoolTests, ADataSourceThatGoesClosesItsSessions ){
		auto ds = DataSource();
		let id = Current( *ds ).Id;
		ds = nullptr;
		let open = [&]{ return _monitor->ScalerSync<uint>( Sql{"select count(*) from information_schema.processlist where id=?", {Value{id}}} ); };
		for( let until = steady_clock::now()+5s; open() && steady_clock::now()<until; )
			std::this_thread::sleep_for( 50ms );
		EXPECT_EQ( open(), 0u ) << "the idle session outlived its data source";
	}

	//#577:  a transaction holds one of the pool's sessions, here the only one, until its end.
	struct TransactionTests : PoolTests{
		α SetUp()->void override{
			PoolTests::SetUp();
			if( IsSkipped() )
				return;
			_monitor->ExecuteSync( Sql{"create database if not exists test_app_server"} );
			_ds = DataSource( jobject{{"schema", "test_app_server"}, {"maxSessions", 1}, {"sessionWait", "PT5S"}} );
			for( sv sql : {"drop procedure if exists zz_577_add", "drop table if exists zz_577", "create table zz_577( c int unique )", "create procedure zz_577_add( _c int, out _id int ) begin insert into zz_577 values(_c); set _id=_c; end"} )
				_ds->ExecuteSync( Sql{string{sql}} );
		}
		α TearDown()->void override{
			if( !_ds )
				return;
			for( sv sql : {"drop procedure if exists zz_577_add", "drop table if exists zz_577"} )
				_ds->ExecuteSync( Sql{string{sql}} );
		}
		α Begin()->sp<ITransaction>{ return BlockAwait( _ds->Begin() ); }
		Ω Insert( ISqlRunner& runner, int c )->uint{ return BlockAwait( runner.Execute(Sql{"insert into zz_577 values(?)", {Value{c}}}) ); }
		α Count()->uint{ return _ds->ScalerSync<uint>( Sql{"select count(*) from zz_577"} ); }//on a connection of its own.
		//A statement on the pool's one session, which had the transaction:  outside it, and in no other.
		α ExpectClean()->void{
			EXPECT_EQ( Insert(*_ds, 99), 1u );
			EXPECT_EQ( _ds->ScalerSync<uint>(Sql{"select count(*) from zz_577 where c=99"}), 1u ) << "it didn't commit on its own";
			_ds->ExecuteSync( Sql{"delete from zz_577 where c=99"} );
		}
		sp<IDataSource> _ds;
	};
	TEST_F( TransactionTests, CommitKeeps ){
		uint seen{};
		auto transaction = Begin();
		for( int i=1; i<=3; ++i )
			EXPECT_EQ( Insert(*transaction, i), 1u );
		let added = BlockAwait( transaction->Query(Sql{"zz_577_add(?,?)", {Value{4}, Value{0}}, true}, true) );
		ASSERT_EQ( added.Rows.size(), 1u );
		EXPECT_EQ( added.Rows[0].Get<uint>(0), 4u );
		EXPECT_EQ( Count(), 0u ) << "seen before the commit";
		transaction->AfterCommit( [&]{ seen = query(*_ds, "select count(*) from zz_577").Rows.at(0).Get<uint>(0); } );//the one session is free by then.
		BlockAwait( transaction->Commit() );
		EXPECT_EQ( seen, 4u );
		EXPECT_EQ( Count(), 4u );
		ExpectClean();
	}
	TEST_F( TransactionTests, RolledBackOrLetGoLeavesNothing ){
		for( let explicitly : {true, false} ){
			auto transaction = Begin();
			Insert( *transaction, 1 );
			if( explicitly )
				BlockAwait( transaction->Rollback() );
			transaction = nullptr;
			ExpectClean();
			EXPECT_EQ( Count(), 0u ) << explicitly;
		}
	}
	TEST_F( TransactionTests, AFailedStatementEndsIt ){
		auto transaction = Begin();
		Insert( *transaction, 1 );
		try{
			Insert( *transaction, 1 );
			ADD_FAILURE() << "expected a duplicate";
		}
		catch( const DBException& e ){
			EXPECT_EQ( e.Error, EDbError::Duplicate ) << e.what();
		}
		EXPECT_THROW( Insert(*transaction, 2), Exception );
		EXPECT_THROW( BlockAwait(transaction->Commit()), Exception );
		EXPECT_EQ( Count(), 0u );
		ExpectClean();
	}
	//The server drops the connection:  the next statement fails, and nothing is kept.
	TEST_F( TransactionTests, AKilledSessionKeepsNothing ){
		auto transaction = Begin();
		Insert( *transaction, 1 );
		let id = BlockAwait( transaction->Query(Sql{"select connection_id()"}) ).Rows.at( 0 ).Get<uint>( 0 );
		_monitor->ExecuteSync( Sql{Ƒ("kill {}", id)} );
		EXPECT_THROW( Insert(*transaction, 2), DBException );
		transaction = nullptr;
		EXPECT_EQ( Count(), 0u );
		ExpectClean();
	}

#ifndef _WIN32
	//Last:  it stops the executor, which Windows doesn't export.  A statement in flight is waited for, and so is the one its
	//awaiter sends next, which waits its turn at the one session.  The idle session's timer is cancelled, so it doesn't hold
	//the drain.
	Ω inFlight( sp<IDataSource> ds, std::atomic<uint>& answered, string& error )->QueryAwait::Task{
		try{
			co_await ds->Query( Sql{"select sleep(0.3)"} );
			++answered;
			co_await ds->Query( Sql{"select 1"} );
			++answered;
		}
		catch( const std::exception& e ){
			error = e.what();
		}
	}
	struct ShutdownTests : PoolTests{};//of its own:  gtest runs a fixture's cases together, in the order of the fixtures' first.
	TEST_F( ShutdownTests, StatementsInFlightAreDrained ){
		auto ds = DataSource( jobject{{"maxSessions", 1}} );
		Current( *ds );
		std::atomic<uint> answered{};
		string error;
		inFlight( ds, answered, error );
		let start = steady_clock::now();
		Execution::Stop( false );
		EXPECT_LT( steady_clock::now()-start, 5s ) << "the pool held the drain";
		EXPECT_TRUE( error.empty() ) << error;
		EXPECT_EQ( answered, 2u );
	}
#endif
}