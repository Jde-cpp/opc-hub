#include "IMutationAwait.h"
#include <jde/db/IDataSource.h>

namespace Jde::QL{
	α IMutationAwait::Write( DB::IDataSource& ds, bool atomic, function<AnyVoidTask(DB::ISqlRunner&)> statements )ι->AnyVoidTask{
		if( _transaction )
			co_await statements( *_transaction );
		else if( atomic )
			co_await ds.Transact( [&]( sp<DB::ITransaction> own ){ return statements( *own ); }, _sl );
		else
			co_await statements( ds );
	}
}