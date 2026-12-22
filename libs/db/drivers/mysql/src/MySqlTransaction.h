#pragma once
#include <jde/db/ITransaction.h>
#include "MySqlDataSource.h"
#include "MySqlPool.h"

namespace Jde::DB::MySql{
	//Holds one of the pool's sessions.  Let go of while open, the session's reset, as it goes back, rolls it back.
	struct MySqlTransaction final : ITransaction{
		MySqlTransaction( sp<MySqlDataSource> ds )ι:_ds{ move(ds) }{}
		α Query( Sql&& sql, bool outParams, SRCE )ε->QueryAwait override;
		α Syntax()ι->const DB::Syntax& override{ return _ds->Syntax(); }
		//MySqlQueryAwait's, on its strand.
		α Run( const Sql& sql, bool outParams, SL sl )ε->asio::awaitable<Result>;
		α Control( sv sql, SL sl )ε->asio::awaitable<void>; //start transaction, which takes the session, commit or rollback.
	private:
		α Start( SL sl )ι->AnyVoidTask override;
		α End( bool commit, SL sl )ι->AnyVoidTask override;
		α ControlAwait( sv sql, SL sl )ι->QueryAwait;
		sp<MySqlDataSource> _ds;
		optional<AsyncSession> _session;
		flat_map<string,mysql::statement> _statements; //by text, each prepared once:  an op that writes a row per id sends one text.  The session's reset releases them.
	};
}