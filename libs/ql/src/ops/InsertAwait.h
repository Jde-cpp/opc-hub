#pragma once
#include "IMutationAwait.h"
#include <jde/db/meta/Column.h>
#include <jde/db/generators/InsertClause.h>
#include "../qlInternal.h"

namespace Jde::DB{ struct Criteria; struct Table; }
namespace Jde::QL{
	struct InsertAwait final: IMutationAwait{
		using base=IMutationAwait;
		InsertAwait( sp<DB::Table> table, MutationQL m, UserPK executer, bool identityInsert=false, sp<DB::ITransaction> transaction={}, SRCE )ι;//identityInsert: true only from LocalQL::Upsert, which places a row at a caller-chosen pk.
		α await_ready()ι->bool override;
		α Check()ε->void;//the Create right and the statements, built but not run (QL::CheckCreate).
		α Suspend()ι->void override{ Execute(); }
	private:
		α CreateQuery( const DB::Table& table, const jobject& input )ε->void;
		α AddStatement( const DB::Table& table, const jobject& input, optional<DB::Criteria> criteria=nullopt )ε->void;//nothing, where input holds nothing for the table.
		α Authorize()ε->void;
		α HasNothing()Ι->bool;//no statement to run.
		α IsAtomic()Ι->bool;//can write more than one row.
		α Insert( DB::ISqlRunner& runner, jarray& y )ε->AnyVoidTask;//the statements, a result for each.
		α Execute()ι->TAwait<jvalue>::Task;//in a caller's transaction the enum names and the statements' build, then the statements - one coroutine.

		bool _identityInsert;
		EnumMaps _enums;//read through the caller's transaction, empty without one.
		//built by await_ready (CreateQuery), which decides from them whether there is anything to suspend for - so they are members, not Execute's locals.
		vector<DB::InsertClause> _statements;//the row extended, then its own.
		sp<DB::Column> _extensionKey;//the last statement's, which takes the id the first makes.
	};
}