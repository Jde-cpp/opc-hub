#include "IMutationAwait.h"
#include <jde/db/IDataSource.h>

namespace Jde::QL{
	α IMutationAwait::Publish( jobject&& row )ι->void{
		if( _transaction )
			_transaction->AfterCommit( [m=_mutation, row=move(row)]{ Subscriptions::OnCommit( m, row ); } );
		else
			Subscriptions::OnCommit( _mutation, move(row) );
	}
	α IMutationAwait::ResumeQueued( jvalue v )ι->VoidTask{
		try{
			jobject row;
			co_await Subscriptions::ReadRow( _mutation, v, _transaction, row );
			Publish( move(row) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
			co_return;
		}
		base::Resume( move(v) );
	}
	α IMutationAwait::Write( DB::IDataSource& ds, bool atomic, function<AnyVoidTask(DB::ISqlRunner&)> statements )ι->AnyVoidTask{
		if( _transaction )
			co_await statements( *_transaction );
		else if( atomic )
			co_await ds.Transact( [&]( sp<DB::ITransaction> own ){ return statements( *own ); }, _sl );
		else
			co_await statements( ds );
	}
}