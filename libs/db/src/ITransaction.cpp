#include <jde/db/ITransaction.h>

#define let const auto
namespace Jde::DB{
	constexpr ELogTags _tags{ ELogTags::Sql };

	BeginAwait::BeginAwait( sp<ITransaction> transaction, SL sl )ι:
		TransactionAwait{ transaction->Start(sl), sl },
		_transaction{ move(transaction) }
	{}

	α ITransaction::Commit( SL sl )ι->TransactionAwait{ return { Finish(shared_from_this(), true, sl), sl }; }
	α ITransaction::Rollback( SL sl )ι->TransactionAwait{ return { Finish(shared_from_this(), false, sl), sl }; }

	α ITransaction::AfterCommit( function<void()> f )ι->void{
		ASSERT( !_ended );
		_afterCommit.push_back( move(f) );
	}
	α ITransaction::AfterEnd( function<void()> f )ι->void{
		ASSERT( !_ended );
		_afterEnd.push_back( move(f) );
	}

	α ITransaction::CheckOpen( SL sl )ε->void{
		THROW_IFSL( _ended, "The transaction has ended." );
		THROW_IFSL( _failed, "A statement of the transaction failed, so it takes no other." );
	}

	Ω run( const vector<function<void()>>& actions )ι->void{
		for( let& action : actions ){
			try{
				action();
			}
			catch( const std::exception& e ){//the transaction has ended, so it is no failure of the commit's.
				ERR( "An action after a transaction failed:  {}", e.what() );
			}
		}
	}
	α ITransaction::Finish( sp<ITransaction> self, bool commit, SL sl )ι->AnyVoidTask{
		THROW_IFSL( self->_ended, "The transaction has ended." );
		self->_ended = true;
		let committed = move( self->_afterCommit );
		let ended = move( self->_afterEnd );
		let failed = self->_failed.load();
		std::exception_ptr lost;
		try{
			co_await self->End( commit && !failed, sl );
		}
		catch( const runtime_error& ){
			lost = std::current_exception();
		}
		run( ended );
		if( lost )
			std::rethrow_exception( lost );
		if( !commit )
			co_return;
		THROW_IFSL( failed, "A statement of the transaction failed, so it was rolled back." );
		run( committed );
	}
}