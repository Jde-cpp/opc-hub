#pragma once
#include <boost/asio/awaitable.hpp>
#include <jde/fwk/process/execution.h>
#include <jde/db/awaits/QueryAwait.h>
#include "MySqlDataSource.h"

namespace Jde::DB::MySql{
	struct MySqlTransaction;
	struct MySqlQueryAwait final : TAwait<Result>{
		MySqlQueryAwait( sp<MySqlDataSource> ds, Sql&& s, bool outParams, SL sl, sp<MySqlTransaction> transaction={}, bool control=false )ι; //control:  the transaction's own start, commit or rollback.
	private:
		α Suspend()ι->void override;
		α Main()ε->asio::awaitable<Result>;
	private:
		sp<boost::asio::io_context> _ctx;
		sp<MySqlDataSource> _ds;
		bool _outParams;
		Sql _sql;
		sp<MySqlTransaction> _transaction;
		bool _control;
	};
}