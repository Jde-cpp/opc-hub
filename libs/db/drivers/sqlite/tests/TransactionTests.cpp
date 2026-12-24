#include <thread>
#include <jde/fwk/co/AnyAwait.h>
#include <jde/db/DBException.h>
#include <jde/db/IDataSource.h>

#define let const auto

//#577:  statements that land together or not at all.
namespace Jde::DB::Sqlite::Tests{
	struct TransactionTests : BackendTests{
		α SetUp()ε->void override{
			BackendTests::SetUp();
			_ds->ExecuteSync( Sql{"drop table if exists zz_577"} );
			_ds->ExecuteSync( Sql{"create table zz_577( c integer unique )"} );
		}
		α TearDown()ε->void override{ _ds->ExecuteSync( Sql{"drop table if exists zz_577"} ); }
		α Count()ε->uint{ return _ds->ScalerSync<uint>( Sql{"select count(*) from zz_577"} ); }
	};
	INSTANTIATE_BACKENDS( TransactionTests );

	Ω run( ISqlRunner& runner, string sql )ε->uint{ return BlockAwait( runner.Execute(Sql{move(sql)}) ); }
	Ω begin( IDataSource& ds )ε->sp<ITransaction>{ return BlockAwait( ds.Begin() ); }
	Ω identityInsert( string slug )->Sql{
		return Sql{ "access_identity_insert(?,?,?,?,?,?,?)", {Value{string{"zz_577"}}, Value{}, Value{move(slug)}, Value{}, Value{}, Value{false}, Value{}}, true };
	}

	TEST_P( TransactionTests, CommitKeepsAndThenRunsItsActions ){
		vector<uint> actions;
		{
			auto transaction = begin( *_ds );
			EXPECT_EQ( run(*transaction, "insert into zz_577 values(1),(2)"), 2u );
			run( *transaction, "insert into zz_577 values(3)" );
			transaction->AfterCommit( [&]{ run(*_ds, "insert into zz_577 values(4)"); actions.push_back(1); } );//the connection is free by then.
			transaction->AfterCommit( []{ throw Exception{"an action's own"}; } );//no failure of the commit's, and the rest run.
			transaction->AfterCommit( [&]{ actions.push_back(2); } );
			transaction->AfterEnd( [&]{ actions.push_back(0); } );
			EXPECT_TRUE( actions.empty() );
			BlockAwait( transaction->Commit() );
			EXPECT_THROW( run(*transaction, "insert into zz_577 values(5)"), Exception ) << "it has ended";
			EXPECT_THROW( BlockAwait(transaction->Commit()), Exception );
		}
		EXPECT_EQ( actions, (vector<uint>{0, 1, 2}) );
		EXPECT_EQ( Count(), 4u );
	}

	TEST_P( TransactionTests, RolledBackOrLetGoLeavesNothing ){
		for( let explicitly : {true, false} ){
			bool acted{}, ended{};
			auto transaction = begin( *_ds );
			run( *transaction, "insert into zz_577 values(1)" );
			transaction->AfterCommit( [&]{ acted = true; } );
			transaction->AfterEnd( [&]{ ended = true; } );
			if( explicitly )
				BlockAwait( transaction->Rollback() );
			transaction = nullptr;
			EXPECT_EQ( Count(), 0u ) << explicitly;
			EXPECT_FALSE( acted ) << explicitly;
			EXPECT_EQ( ended, explicitly );
			run( *_ds, "insert into zz_577 values(9)" );//a statement of its own again.
			run( *_ds, "delete from zz_577" );
		}
	}

	TEST_P( TransactionTests, AFailedStatementEndsIt ){
		bool acted{};
		auto transaction = begin( *_ds );
		run( *transaction, "insert into zz_577 values(1)" );
		transaction->AfterCommit( [&]{ acted = true; } );
		try{
			run( *transaction, "insert into zz_577 values(1)" );
			ADD_FAILURE() << "expected a duplicate";
		}
		catch( const DBException& e ){
			EXPECT_EQ( e.Error, EDbError::Duplicate );
		}
		EXPECT_THROW( run(*transaction, "insert into zz_577 values(2)"), Exception );
		EXPECT_THROW( BlockAwait(transaction->Commit()), Exception );
		EXPECT_FALSE( acted );
		EXPECT_EQ( Count(), 0u );
	}

	//A native proc runs `begin immediate` of its own, which an open transaction refuses:  a savepoint there.
	TEST_P( TransactionTests, ProcsJoinIt ){
		let identities = [&]{ return _ds->ScalerSync<uint>( Sql{"select count(*) from access_identities where name='zz_577'"} ); };
		auto transaction = begin( *_ds );
		let inserted = BlockAwait( transaction->Query(identityInsert("zz_577_a"), true) );
		ASSERT_EQ( inserted.Rows.size(), 1u );
		EXPECT_GT( inserted.Rows[0].Get<uint>(0), 0u );
		BlockAwait( transaction->Query(identityInsert("zz_577_b"), true) );
		BlockAwait( transaction->Rollback() );
		EXPECT_EQ( identities(), 0u );

		transaction = begin( *_ds );
		BlockAwait( transaction->Query(identityInsert("zz_577_a"), true) );
		BlockAwait( transaction->Commit() );
		EXPECT_EQ( identities(), 1u );

		transaction = begin( *_ds );
		run( *transaction, "insert into zz_577 values(1)" );
		EXPECT_THROW( BlockAwait(transaction->Query(identityInsert("zz_577_a"), true)), DBException );//a duplicate.
		transaction = nullptr;
		EXPECT_EQ( Count(), 0u );
		_ds->ExecuteSync( Sql{"delete from access_identities where name='zz_577'"} );
	}

	//The one connection:  an outside read sees the writes uncommitted, as ruled, and an outside write waits for the end.
	TEST_P( TransactionTests, OutsideReadPassesAndWriteWaits ){
		auto transaction = begin( *_ds );
		run( *transaction, "insert into zz_577 values(1)" );
		EXPECT_EQ( Count(), 1u );
		std::atomic<bool> written{};
		std::jthread writer{ [&]{ _ds->ExecuteSync( Sql{"insert into zz_577 values(2)"} ); written = true; } };
		std::this_thread::sleep_for( 100ms );
		EXPECT_FALSE( written ) << "it joined the transaction";
		BlockAwait( transaction->Rollback() );
		writer.join();
		EXPECT_EQ( Count(), 1u ) << "the outside write alone";
	}
	TEST( ConnectionTests, AWritePastTheTransactionWaitIsATimeout ){
		auto ds = DS( "transactionWaiter" ); //transactionWaitMs: 500.
		ds->ExecuteSync( Sql{"create table if not exists zz_577(c)"} );
		auto transaction = begin( *ds );
		let refused = [&]( auto&& f ){
			let start = steady_clock::now();
			try{
				f();
				ADD_FAILURE() << "no throw";
			}
			catch( const DBException& e ){
				EXPECT_EQ( e.Error, EDbError::Timeout ) << e.what();
			}
			EXPECT_GE( steady_clock::now()-start, 400ms );
		};
		refused( [&]{ ds->ExecuteSync(Sql{"select 1; insert into zz_577 values(1)"}); } );
		refused( [&]{ begin(*ds); } );
		run( *transaction, "insert into zz_577 values(2)" );
		BlockAwait( transaction->Commit() );
		EXPECT_NO_THROW( begin(*ds) );
		ds->ExecuteSync( Sql{"drop table zz_577"} );
	}
	//busyTimeoutMs is for the file's other connections:  0 doesn't refuse a write behind this one's transaction.
	TEST( ConnectionTests, AWriteWaitsForATransactionWithNoBusyTimeout ){
		auto ds = DS( "noBusyTimeout" );
		ds->ExecuteSync( Sql{"create table if not exists zz_577(c)"} );
		auto transaction = begin( *ds );
		std::atomic<bool> written{};
		string error;
		std::jthread writer{ [&]{
			try{
				ds->ExecuteSync( Sql{"insert into zz_577 values(1)"} );
				written = true;
			}
			catch( const std::exception& e ){
				error = e.what();
			}
		} };
		std::this_thread::sleep_for( 100ms );
		EXPECT_FALSE( written ) << "it joined the transaction";
		BlockAwait( transaction->Commit() );
		writer.join();
		EXPECT_TRUE( written ) << error;
		ds->ExecuteSync( Sql{"drop table zz_577"} );
	}

	//A connection closed under it takes its writes along:  what follows is refused, not committed on its own.
	TEST_P( TransactionTests, ADisconnectEndsIt ){
		if( GetParam()=="memory" )
			GTEST_SKIP() << "the database goes with its connection";
		auto transaction = begin( *_ds );
		run( *transaction, "insert into zz_577 values(1)" );
		_ds->Disconnect();
		EXPECT_THROW( run(*transaction, "insert into zz_577 values(2)"), DBException );
		transaction = nullptr;
		EXPECT_EQ( Count(), 0u );
	}

	//In a coroutine of any return type, never suspending, however many there are.
	Ω many( IDataSource& ds, uint count )->VoidTask{
		auto transaction = co_await ds.Begin();
		for( uint i=0; i<count; ++i )
			co_await Any( transaction->Execute(Sql{"insert into zz_577 values(?)", {Value{i}}}) );
		co_await transaction->Commit();
	}
	TEST_P( TransactionTests, ManyStatements ){
		constexpr uint count{ 2'000 };
		many( *_ds, count );
		EXPECT_EQ( Count(), count );
	}
}