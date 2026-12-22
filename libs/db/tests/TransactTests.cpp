#include <gtest/gtest.h>
#include <jde/db/DBException.h>
#include <jde/db/IDataSource.h>
#include <jde/db/generators/Syntax.h>

namespace Jde::DB::Tests{
	//Counts its ends, and throws from a rollback as odbc does when the thread for one can't start.
	struct StubTransaction final : ITransaction{
		StubTransaction( bool failRollback )ι:FailRollback{ failRollback }{}
		α Query( Sql&&, bool, SL )ε->QueryAwait override{ throw std::logic_error{"no server"}; }
		α Syntax()ι->const DB::Syntax& override{ return DB::Syntax::Instance(); }
		const bool FailRollback;
		uint Commits{}, Rollbacks{};
	private:
		α Start( SL )ι->AnyVoidTask override{ co_return; }
		α End( bool commit, SL sl )ι->AnyVoidTask override{
			++( commit ? Commits : Rollbacks );
			THROW_IFSL( !commit && FailRollback, "No thread for the rollback." );
			co_return;
		}
	};
	struct TransactDS final : IDataSource{
		TransactDS( bool failRollback )ι:Transaction{ ms<StubTransaction>(failRollback) }{}
		α Disconnect()ε->void override{}
		α SetConfig( const jobject& )ε->void override{}
		α ServerMeta()ι->IServerMeta& override{ std::abort(); }
		α Query( Sql&&, bool, SL )ε->QueryAwait override{ throw std::logic_error{"no server"}; }
		α Syntax()ι->const DB::Syntax& override{ return DB::Syntax::Instance(); }
		sp<StubTransaction> Transaction;
	protected:
		α NewTransaction( SL )ε->sp<ITransaction> override{ return Transaction; }
		α Execute( Sql&&, SL, Params )ε->uint override{ throw std::logic_error{"no server"}; }
		α InsertSeqSyncUInt( InsertClause&&, SL )ε->uint override{ throw std::logic_error{"no server"}; }
	};

	//The caller gets the work's own failure, whether or not the rollback after it lands.
	TEST( TransactTests, AFailedRollbackKeepsTheWorksError ){
		for( const auto failRollback : {false, true} ){
			auto ds = ms<TransactDS>( failRollback );
			try{
				BlockAwait( TransactionAwait{ds->Transact([]( sp<ITransaction> )->AnyVoidTask{
					throw DBException{ EDbError::Duplicate, Sql{}, "duplicate key", {ELogLevel::NoLog, ELogTags::Test} };
					co_return;
				}), SRCE_CUR} );
				ADD_FAILURE() << "no throw";
			}
			catch( const DBException& e ){
				EXPECT_EQ( e.Error, EDbError::Duplicate );
			}
			catch( const std::exception& e ){
				ADD_FAILURE() << "the rollback's error, not the work's:  " << e.what();
			}
			EXPECT_EQ( ds->Transaction->Rollbacks, 1u );
			EXPECT_EQ( ds->Transaction->Commits, 0u );
		}
	}
}