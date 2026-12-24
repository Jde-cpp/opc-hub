#pragma once
#include <jde/fwk/co/AnyAwait.h>
#include <jde/fwk/co/CoMutex.h>

namespace Jde::DB{ struct IDataSource; struct ITransaction; }
namespace Jde::QL{
	//A request's several mutations (#666):  they land together or not at all.  MutationsAwait makes one for a request of more
	//than one mutation, hands it to each, and ends it:  a commit once every one has answered, a rollback at the first refusal.
	//A stock op writes through its transaction, and publishes with its commit.  A custom mutation joins only where its IQL's
	//BatchMutation answers it, with an await that reads and writes through the transaction alone:  a read past it sees none of
	//the request's earlier writes on MySQL, and waits for them on SQL Server.  Any other custom mutation is refused, since a
	//rollback would take back neither its own statements nor its live side.
	struct Batch final : noncopyable{
		//The transaction, begun at its first ask, on `ds`.  Every mutation of the request is of that data source.
		α Open( sp<DB::IDataSource> ds, SRCE )ι->AnyVoidTask;
		α Transaction()Ι->sp<DB::ITransaction>{ return _transaction; }//null until Open.
		//A lock that `command`'s checks and its writes share, taken once and held until the request has ended.  Asked for before
		//the transaction opens, as a single mutation takes it ahead of its write:  after, a mutation that holds the lock may be
		//waiting on the transaction, sqlite having the one connection, and neither would end.
		α Lock( CoMutex& mutex, sv command, SRCE )ι->AnyVoidTask;
		//Commits or rolls back, then lets go of the locks.  A commit that throws wrote nothing.
		α End( bool commit, SRCE )ι->AnyVoidTask;
	private:
		sp<DB::IDataSource> _ds;
		sp<DB::ITransaction> _transaction;
		vector<std::pair<CoMutex*,CoGuard>> _held;
	};
}