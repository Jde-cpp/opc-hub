#include <jde/ql/Batch.h>
#include <jde/fwk/exceptions/refuse.h>
#include <jde/db/IDataSource.h>

namespace Jde::QL{
	constexpr ELogTags _tags{ ELogTags::QL };

	α Batch::Open( sp<DB::IDataSource> ds, SL sl )ι->AnyVoidTask{
		if( _transaction ){
			REFUSE_IF( ds!=_ds, "The request's mutations are of more than one database, so they can't land together:  send each database's in a request of its own." );
			co_return;
		}
		_transaction = co_await ds->Begin( sl );
		_ds = move( ds );
	}
	α Batch::Lock( CoMutex& mutex, sv command, SL sl )ι->AnyVoidTask{
		if( std::ranges::contains(_held, &mutex, &std::pair<CoMutex*,CoGuard>::first) )
			co_return;
		REFUSE_IF( _transaction, "'{}' follows a mutation of another table in its request:  it takes a lock ahead of the request's transaction, so it goes first.", command );
		auto guard = co_await mutex.Lock();
		_held.emplace_back( &mutex, move(guard) );
	}
	α Batch::End( bool commit, SL sl )ι->AnyVoidTask{
		auto held = move( _held );//let go of as this ends, a commit's events published.
		if( auto transaction = move(_transaction); transaction ){
			if( commit )
				co_await transaction->Commit( sl );
			else
				co_await transaction->Rollback( sl );
		}
	}
}