#include "IMutationAwait.h"
#include <jde/db/IDataSource.h>

namespace Jde::QL{
	α IMutationAwait::Write( DB::IDataSource& ds, bool atomic, function<AnyVoidTask(DB::ISqlRunner&)> statements )ι->AnyVoidTask{
		sp<DB::ITransaction> own;
		if( atomic && !_transaction )
			own = co_await ds.Begin( _sl );
		DB::ISqlRunner* runner{ &ds };
		if( _transaction )
			runner = _transaction.get();
		else if( own )
			runner = own.get();
		std::exception_ptr failed;//no co_await in a handler.
		try{
			co_await statements( *runner );
		}
		catch( const runtime_error& ){
			failed = std::current_exception();
		}
		if( own && failed )
			co_await own->Rollback( _sl );
		else if( own )
			co_await own->Commit( _sl );
		if( failed )
			std::rethrow_exception( failed );
	}
}