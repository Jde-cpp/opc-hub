#include <jde/ql/Batch.h>
#include <jde/fwk/exceptions/refuse.h>
#include <jde/db/IDataSource.h>

namespace Jde::QL{
	constexpr ELogTags _tags{ ELogTags::QL };

	CommitException::CommitException( Exception&& inner, SL sl )ι:
		Exception{ sl, {_tags, 0, inner.HttpStatus()<500 ? EHttpStatus::InternalServerError : inner.HttpStatus()}, move(inner), "The commit of the request's mutations failed, so it isn't known whether they are written." }
	{}
	α CommitException::Throw()->void{ throw move( *this ); }

	α Batch::Run( function<AnyVoidTask(sp<Batch>)> work, SL sl )ι->AnyVoidTask{
		auto batch = ms<Batch>();
		std::exception_ptr refused;//rethrown once the batch is rolled back:  no co_await in a handler.
		try{
			co_await work( batch );
		}
		catch( const runtime_error& ){
			refused = std::current_exception();
		}
		if( refused ){
			try{
				co_await batch->End( false, sl );
			}
			catch( const runtime_error& e ){//the caller's is the refusal.
				LOGSL( ELogLevel::Error, sl, _tags, "A request whose mutation was refused could not be rolled back:  {}", e.what() );
			}
			std::rethrow_exception( refused );
		}
		co_await batch->End( true, sl );
	}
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
			if( !commit ){
				co_await transaction->Rollback( sl );
				co_return;
			}
			try{
				co_await transaction->Commit( sl );
			}
			catch( runtime_error& e ){
				throw CommitException{ move(*Exception::From(move(e))), sl };
			}
		}
	}
}