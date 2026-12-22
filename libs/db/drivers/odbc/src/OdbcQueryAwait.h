#pragma once
#include <absl/functional/any_invocable.h>
#include <jde/fwk/co/Await.h>
#include <jde/db/awaits/QueryAwait.h>

namespace Jde::DB::Odbc{
	//Runs `run`, a statement's, on a thread of its own.
	struct OdbcQueryAwait final : TAwait<Result>{
		using base = TAwait<Result>;
		OdbcQueryAwait( absl::AnyInvocable<Result()> run, SL sl )ι:base{ sl }, _run{ std::move(run) }{}
		α Suspend()ι->void override;
	private:
		absl::AnyInvocable<Result()> _run;
	};
}