#pragma once
#include <jde/fwk/co/Await.h>
#include <jde/access/usings.h>
#include <jde/ql/IQLSession.h>
#include <jde/ql/types/MutationQL.h>

namespace Jde::DB{ struct ITransaction; }
namespace Jde::QL{
	struct Batch; struct IQL;
	struct MutationAwait final: TAwait<jvalue>{
		MutationAwait( MutationQL mutation, Creds creds, sp<IQL> ql, SRCE )ι;
		//One of a request's several mutations (Batch.h, #666), `batch` null for one alone:  the stock op writes through the batch's
		//transaction, and of the custom mutations only one the IQL's BatchMutation answers runs.  Any other is refused.
		MutationAwait( MutationQL mutation, Creds creds, sp<IQL> ql, sp<Batch> batch, SL sl )ι;
		//The stock op in the caller's transaction, one step of its several:  its event and the enum cache's clear wait for the
		//commit.  No IQL:  a custom mutation wouldn't write through it.  One that throws leaves the caller to roll back.
		MutationAwait( sp<DB::ITransaction> transaction, MutationQL mutation, Creds creds, SRCE )ι;
	private:
		α Suspend()ι->void override{ Execute(); }
		α Execute()ι->TAwait<jvalue>::Task;
		MutationQL _mutation;
		Creds _creds;
		sp<IQL> _ql;
		sp<DB::ITransaction> _transaction;
		sp<Batch> _batch;
	};
	//The stock create's own refusals, raised without writing:  the variables, the table, the Create right and the statement's (a
	//column with no default, one no create sets, a value that does not convert).  For a custom mutation with a side effect of its
	//own to take before the stock op, so a create the engine refuses never reaches it (the gateway's ServerCnnctnMAwait).
	α CheckCreate( const MutationQL& m, UserPK executer, SRCE )ε->void;
	//The right a stock op asks of a mutation's table:  Create, Update (an add or remove too), Delete (a restore too), Purge;  None
	//for start, stop and execute, which no stock op answers.  A custom mutation that acts ahead of the stock op asks it first.
	α StockRights( EMutationQL type )ι->Access::ERights;
}