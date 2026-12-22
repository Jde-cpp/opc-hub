#pragma once
#include "awaits/ExecuteAwait.h"
#include "awaits/QueryAwait.h"

namespace Jde::DB{
	struct Syntax;
	//What runs a statement:  a data source, each statement on its own, or an open transaction, on its connection.  A write that
	//takes either takes this.
	struct ΓDB ISqlRunner{
		virtual ~ISqlRunner()=default;
		//True when a query completes on the calling thread - sqlite is in-process, there is no socket to await.  The
		//awaitables use it to finish in await_ready instead of suspending and resuming inline, which would leave the
		//caller's frame under the resumed continuation and nest one level per await.
		β CompletesInline()Ι->bool{ return false; }
		β Query( Sql&& sql, bool outParams=false, SRCE )ε->QueryAwait=0;
		[[nodiscard]] α Execute( Sql&& sql, SRCE )ε->ExecuteAwait{ return ExecuteAwait{ Self(), move(sql), sl }; }
		β Syntax()ι->const DB::Syntax& = 0;
	protected:
		β Self()ι->sp<ISqlRunner> =0; //an awaitable holds its runner.
	};
}