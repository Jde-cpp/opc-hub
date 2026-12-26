#pragma once
#include <jde/fwk/co/AnyAwait.h>
#include <jde/fwk/co/CoMutex.h>

namespace Jde::DB{ struct IDataSource; struct ITransaction; }
namespace Jde::QL{
	//A request's commit that failed.  Its connection may have been lost with the answer, so whether the writes stand isn't known,
	//where any other refusal has written nothing;  the server's answer over http says which (RestException.h ErrorHeader).
	struct CommitException final : Exception{
		CommitException( Exception&& inner, SL sl )ι;
		α Move()ι->up<Exception> override{ return mu<CommitException>( move(*this) ); }
		[[noreturn]] α Throw()->void override;
		α ClientDetail()Ι->string override{ return What(); }
	};
	//A request's several mutations (#666):  they land together or not at all.  MutationsAwait runs a request of more than one
	//mutation in one, handing it to each:  a commit once every one has answered, a rollback at the first refusal.
	//A stock op writes through its transaction, and publishes with its commit.  A custom mutation joins only where its IQL's
	//BatchMutation answers it, with an await that reads and writes through the transaction alone:  a read past it sees none of
	//the request's earlier writes on MySQL, and waits for them on SQL Server.  Any other custom mutation is refused, since a
	//rollback would take back neither its own statements nor its live side.
	struct Batch final : noncopyable{
		//`work` in a batch of its own:  committed once it ends, or rolled back, before this answers, when it throws.
		Ω Run( function<AnyVoidTask(sp<Batch>)> work, SRCE )ι->AnyVoidTask;
		//The transaction, begun at its first ask, on `ds`.  Every mutation of the request is of that data source.
		α Open( sp<DB::IDataSource> ds, SRCE )ι->AnyVoidTask;
		α Transaction()Ι->sp<DB::ITransaction>{ return _transaction; }//null until Open.
		//A lock that `command`'s checks and its writes share, taken once and held until the request has ended.  Asked for before
		//the transaction opens, as a single mutation takes it ahead of its write:  after, a mutation that holds the lock may be
		//waiting on the transaction, sqlite having the one connection, and neither would end.
		α Lock( CoMutex& mutex, sv command, SRCE )ι->AnyVoidTask;
		//Commits or rolls back, then lets go of the locks.  A commit that fails throws a CommitException.
		α End( bool commit, SRCE )ι->AnyVoidTask;
	private:
		sp<DB::IDataSource> _ds;
		sp<DB::ITransaction> _transaction;
		vector<std::pair<CoMutex*,CoGuard>> _held;
	};
}