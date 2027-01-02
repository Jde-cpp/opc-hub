#pragma once
#include <jde/fwk/co/Await.h>
#include <jde/ql/types/TableQL.h>
#include <jde/app/log/ArchiveQuery.h>

namespace Jde::App{
	struct ProtoLog;
	//logs{...}:  today's log - ProtoLog's buffer and daily file - and the day archives, read until the page is settled.
	//hidden:  instances whose forwarded lines are left out (ArchiveQuery).
	struct LogQLAwait final : TAwaitEx<jvalue,TAwait<jvalue>::Task>{
		using base = TAwaitEx<jvalue,TAwait<jvalue>::Task>;
		LogQLAwait( QL::TableQL&& ql, flat_set<ProgInstPK> hidden={}, SRCE )ι:base{sl}, _ql{move(ql)}, _hidden{move(hidden)}{}
		LogQLAwait( QL::TableQL&& ql, ProtoLog& log, SRCE )ι:base{sl}, _ql{move(ql)}, _log{&log}{}//a log other than the process's.
		α Execute()ι->TAwait<jvalue>::Task;
	private:
		QL::TableQL _ql;
		flat_set<ProgInstPK> _hidden;
		ProtoLog* _log{};
	};
}