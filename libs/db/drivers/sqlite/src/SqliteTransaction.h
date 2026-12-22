#pragma once
#include <jde/db/ITransaction.h>
#include "SqliteDataSource.h"

namespace Jde::DB::Sqlite{
	//On the data source's one connection, whose other writes wait for its end.
	struct SqliteTransaction final : ITransaction{
		SqliteTransaction( sp<SqliteDataSource> ds )ι:_ds{ move(ds) }{}
		~SqliteTransaction(){ _ds->EndTransaction( *this, false, SRCE_CUR ); } //nothing, once it has ended.
		α CompletesInline()Ι->bool override{ return true; }
		α Query( Sql&& sql, bool outParams, SRCE )ε->QueryAwait override;
		α Syntax()ι->const DB::Syntax& override{ return _ds->Syntax(); }
	private:
		α Start( SL sl )ι->AnyVoidTask override;
		α End( bool commit, SL sl )ι->AnyVoidTask override;
		sp<SqliteDataSource> _ds;
	};
}