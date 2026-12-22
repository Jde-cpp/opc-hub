#pragma once
#include <jde/db/ITransaction.h>
#include "OdbcDataSource.h"
#include "Session.h"

namespace Jde::DB::Odbc{
	//Holds a session with autocommit off.  Its statements run on threads of their own, as the data source's do.
	struct OdbcTransaction final : ITransaction{
		OdbcTransaction( sp<OdbcDataSource> ds )ι:_ds{ move(ds) }{}
		~OdbcTransaction();
		α Query( Sql&& sql, bool outParams, SRCE )ε->QueryAwait override;
		α Syntax()ι->const DB::Syntax& override{ return _ds->Syntax(); }
	private:
		α Start( SL sl )ι->AnyVoidTask override;
		α End( bool commit, SL sl )ι->AnyVoidTask override;
		α Close( bool commit, SL sl )ε->void; //ends it, and gives the session back.
		sp<OdbcDataSource> _ds;
		up<Session> _session;
	};
}