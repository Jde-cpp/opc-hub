#pragma once
#include <jde/app/AppQL.h>

namespace Jde::Opc::Gateway{
	struct GatewayQL;
	α QLPtr()ι->sp<QL::LocalQL>;
	α QL()ι->QL::LocalQL&;
	α ConfigureQL( sp<DB::AppSchema> schema, sp<Access::Authorize> authorizer )ι->void;
	//A host serving the gateway schema from its own QL (OpcHub's HubQL, over access+app+gateway): every QLPtr() consumer -
	//the gateway socket, ClientQuery, the search/opcSessions awaits - then answers from that one.
	α SetQL( sp<QL::LocalQL> ql )ι->void;
	α Schemas()ι->const vector<sp<DB::AppSchema>>&;
	α AddStatusCounts( jobject& status )ι->void;//the gateway's `clients`/`monitoredItems`/`pendingItems` on a status document - GatewayQL's and HubQL's StatusQuery.
	//The gateway's custom arms, which GatewayQL and a host's QL (HubQL) both run after their own.  A mutation asks the QL's own
	//LogSettingsMutation first:  it gates on that QL's log schema.
	α CustomQuery( QL::TableQL& q, QL::Creds creds, SL sl )ι->up<TAwait<jvalue>>;//opcSessions, search, the history groups, anything keyed by `opc`.
	α CustomMutation( QL::MutationQL& m, QL::Creds creds, SL sl )ι->up<TAwait<jvalue>>;//OEE's tables, the history groups and their edits, testConnection, the connection rows, updateVariable, the server's history edits.
	α BatchMutation( QL::MutationQL& m, QL::Creds creds, sp<QL::Batch> batch, SL sl )ι->up<TAwait<jvalue>>;//of those, what joins a request of several mutations (QL::Batch, #666):  a floor's and a shape's.

	struct GatewayQL final: App::AppQL{
		GatewayQL( sp<DB::AppSchema>&& schema, sp<Access::Authorize> authorizer )ι;
		α CustomQuery( QL::TableQL& ql, QL::Creds executer, SL sl )ι->up<TAwait<jvalue>> override;
		α CustomMutation( QL::MutationQL& ql, QL::Creds executer, SL sl )ι->up<TAwait<jvalue>> override;
		α BatchMutation( QL::MutationQL& ql, QL::Creds executer, sp<QL::Batch> batch, SL sl )ι->up<TAwait<jvalue>> override;
		α StatusQuery( QL::TableQL&& ql, QL::Creds executer, SL sl )ε->jobject override;
	};
}