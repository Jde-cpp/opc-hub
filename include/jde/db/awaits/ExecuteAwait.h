#pragma once
#include <jde/fwk/co/Await.h>
#include <jde/db/awaits/QueryAwait.h>
#include <jde/db/generators/Statement.h>

namespace Jde::DB{
	struct ISqlRunner;
	struct ΓDB ExecuteAwait : InlineAwait<uint32,UInt32Await>{
		using base=InlineAwait<uint32,UInt32Await>;
		ExecuteAwait( sp<ISqlRunner> ds, Sql&& s, SL sl )ι: base{ sl }, _ds{ move(ds) }, _sql{ move(s) }{}
		α await_ready()ι->bool override;
		α Suspend()ι->void override{ Execute(); }
		α Execute()ι->QueryAwait::Task;
	private:
		sp<ISqlRunner> _ds;
		Sql _sql;
	};
}