#pragma once
#include <jde/fwk/co/Await.h>
#include "LocalSubscriptions.h"
#include "IQLSession.h"

namespace Jde::Access{ struct Authorize; }
namespace Jde::DB{ struct AppSchema; }
namespace Jde::QL{
	struct Batch; struct TableQL; struct MutationQL;

	struct IQL : std::enable_shared_from_this<IQL>{
		β Authorizer()ε->Access::Authorize& = 0;
		β AuthorizerPtr()ε->sp<Access::Authorize> = 0;
		β CustomQuery( QL::TableQL& ql, Creds executer, SL sl )ι->up<TAwait<jvalue>> = 0;
		β CustomMutation( QL::MutationQL& ql, Creds executer, SL sl )ι->up<TAwait<jvalue>> = 0;
		//A custom mutation as one of a request's several, which land together or not at all (Batch.h, #666):  an await that reads
		//and writes through the batch's transaction alone.  Null for any other mutation, and the engine then refuses one that
		//CustomMutation claims.
		β BatchMutation( QL::MutationQL&, Creds, sp<Batch>, SL )ι->up<TAwait<jvalue>>{ return nullptr; }
		β LogQuery( QL::TableQL&& ql, Creds executer, SRCE )ε->up<TAwait<jvalue>> = 0;
		β LogSettingsQuery( QL::TableQL&& ql, Creds executer, SRCE )ε->up<TAwait<jvalue>> = 0;
		β StatusQuery( QL::TableQL&& ql, Creds executer, SRCE )ε->jobject = 0;
		[[nodiscard]] β Query( string query, jobject vars, UserPK executer, bool returnRaw=true, SRCE )ε->up<TAwait<jvalue>> =0;
		[[nodiscard]] β QueryObject( string query, jobject vars, UserPK executer, bool returnRaw=true, SRCE )ε->up<TAwait<jobject>> =0;
		[[nodiscard]] β QueryArray( string query, jobject vars, UserPK executer, bool returnRaw=true, SRCE )ε->up<TAwait<jarray>> =0;
		β Upsert( string query, jobject vars, UserPK executer )ε->jarray=0;
		β Schemas()Ι->const vector<sp<DB::AppSchema>>& = 0;

		β Unsubscribe( sp<IListener> listener, vector<SubscriptionId> ids, SRCE )ι->void{
			Subscriptions::StopListen( move(listener), move(ids), sl );
		}
		[[nodiscard]] β Subscribe( string&& query, jobject vars, sp<IListener> listener, UserPK executer, SRCE )ε->up<TAwait<vector<SubscriptionId>>> = 0;
	};
}