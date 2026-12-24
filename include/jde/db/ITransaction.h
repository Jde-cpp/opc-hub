#pragma once
#include <jde/fwk/co/AnyAwait.h>
#include "ISqlRunner.h"

namespace Jde::DB{
	struct ITransaction;
	//A transaction's begin, commit or rollback:  an AnyVoidTask with the caller's location, which BlockAwait and Any() read.
	struct TransactionAwait{
		TransactionAwait( AnyVoidTask&& task, SL sl )ι:_task{ move(task) }, _sl{ sl }{}
		α await_ready()Ι->bool{ return _task.await_ready(); }
		α await_suspend( coroutine_handle<> h )ι->coroutine_handle<>{ return _task.await_suspend( h ); }
		α await_resume()ε->void{ _task.await_resume(); }
		α Source()Ι->SL{ return _sl; }
	private:
		AnyVoidTask _task;
		SL _sl;
	};
	struct BeginAwait final : TransactionAwait{
		ΓDB BeginAwait( sp<ITransaction> transaction, SL sl )ι;
		α await_resume()ε->sp<ITransaction>{ TransactionAwait::await_resume(); return move( _transaction ); }
	private:
		sp<ITransaction> _transaction;
	};

	//Statements that land together or not at all (#577).  IDataSource::Begin answers one, open, holding a connection of its
	//data source until Commit or Rollback;  let go of before either, it rolls back.  Its statements are awaited one at a time.
	//One that fails ends it, whatever the server kept - SQL Server and MySQL roll the whole transaction back for some errors,
	//and the next statement would then commit on its own:  later ones are refused, and so is Commit, which rolls back.
	//A read through the data source meanwhile runs on another connection:  it doesn't see these writes, or waits for them.  On
	//sqlite, which has the one connection, it sees them uncommitted, and a write waits for the end.
	struct ΓDB ITransaction : ISqlRunner, noncopyable, std::enable_shared_from_this<ITransaction>{
		[[nodiscard]] α Commit( SRCE )ι->TransactionAwait; //throws when the writes didn't land.
		[[nodiscard]] α Rollback( SRCE )ι->TransactionAwait;
		//Run in order by Commit, once the connection is given back.  A rollback drops them.
		α AfterCommit( function<void()> f )ι->void;
		//Run in order by Commit and Rollback alike, whether or not a commit lands, once the connection is given back and ahead of
		//AfterCommit's:  for what a read outside may have kept of the writes while they stood uncommitted.
		α AfterEnd( function<void()> f )ι->void;
	protected:
		α Self()ι->sp<ISqlRunner> override{ return shared_from_this(); }
		α CheckOpen( SL sl )ε->void; //each statement's first act.
		α Fail()ι->void{ _failed = true; } //a statement's failure.
		β Start( SL sl )ι->AnyVoidTask=0;
		β End( bool commit, SL sl )ι->AnyVoidTask=0; //gives the connection back, whether or not it throws.  Only a commit throws.
	private:
		friend struct BeginAwait;
		Ω Finish( sp<ITransaction> self, bool commit, SL sl )ι->AnyVoidTask;
		vector<function<void()>> _afterCommit;
		vector<function<void()>> _afterEnd;
		atomic<bool> _failed;
		bool _ended{};
	};
}