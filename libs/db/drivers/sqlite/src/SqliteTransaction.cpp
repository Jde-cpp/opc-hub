#include "SqliteTransaction.h"
#include "SqliteQueryAwait.h"

namespace Jde::DB::Sqlite{
	α SqliteTransaction::Query( Sql&& sql, bool /*outParams*/, SL sl )ε->QueryAwait{
		CheckOpen( sl );
		auto run = [this, self=shared_from_this()]( Sql&& sql, RowΛ& f, SL sl )ε->uint{
			try{
				return _ds->Execute( *this, move(sql), f, sl );
			}
			catch( ... ){
				Fail();
				throw;
			}
		};
		return QueryAwait{ mu<SqliteQueryAwait>(move(run), move(sql), sl), sl };
	}
	α SqliteTransaction::Start( SL sl )ι->AnyVoidTask{
		_ds->BeginTransaction( *this, sl );
		co_return;
	}
	α SqliteTransaction::End( bool commit, SL sl )ι->AnyVoidTask{
		_ds->EndTransaction( *this, commit, sl );
		co_return;
	}
}