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

	α ITransaction::CheckOpen( SL sl )ε->void{
		THROW_IFSL( _ended, "The transaction has ended." );
		THROW_IFSL( _failed, "A statement of the transaction failed, so it takes no other." );
	}

	α ITransaction::Finish( sp<ITransaction> self, bool commit, SL sl )ι->AnyVoidTask{
		THROW_IFSL( self->_ended, "The transaction has ended." );
		self->_ended = true;
		let actions = move( self->_afterCommit );
		let failed = self->_failed.load();
		co_await self->End( commit && !failed, sl );
		if( !commit )
			co_return;
		THROW_IFSL( failed, "A statement of the transaction failed, so it was rolled back." );
		for( let& action : actions ){
			try{
				action();
			}
			catch( const std::exception& e ){//the writes stand, so it is no failure of the commit's.
				ERR( "An action after a commit failed:  {}", e.what() );
			}
		}
	}
}