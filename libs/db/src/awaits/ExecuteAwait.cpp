#include <jde/db/awaits/ExecuteAwait.h>
#include <jde/db/IDataSource.h>

namespace Jde::DB{
	Ω rowsAffected( Result&& r )ι->uint32{ return (uint32)r.RowsAffected; }

	α ExecuteAwait::await_ready()ι->bool{
		return CompleteInline( *_ds, [&]{ return QueryNow( *_ds, move(_sql), false, base::_sl, rowsAffected ); } );
	}

	α ExecuteAwait::Execute()ι->QueryAwait::Task{
		return RunQuery( *this, *_ds, move(_sql), false, base::_sl, rowsAffected );
	}
}