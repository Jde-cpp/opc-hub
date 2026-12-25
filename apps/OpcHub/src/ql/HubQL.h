#pragma once
#include <jde/app/AppQL.h>

namespace Jde::Opc::Hub{
	//One QL over access + app + gateway: the AppServer's custom queries/mutations first (they own the app/access names), then
	//the gateway's for what it claims (Gateway::CustomQuery - opcSessions, search, anything keyed by `opc`).  Installed
	//into both apps' QL singletons (App::Server::SetQL, Gateway::SetQL), so every existing QLPtr() consumer - the app socket, the
	//gateway socket, ClientQuery, the search/opcSessions awaits - serves all three schemas from it, and `__schema`
	//lists all three.  `access` stays first:  a table's name is looked up in their order, and DS() is the first's.
	struct HubQL final : App::AppQL{
		HubQL( vector<sp<DB::AppSchema>> schemas, sp<Access::Authorize> authorizer )ι;
		α CustomQuery( QL::TableQL& ql, QL::Creds executer, SL sl )ι->up<TAwait<jvalue>> override;
		α CustomMutation( QL::MutationQL& ql, QL::Creds executer, SL sl )ι->up<TAwait<jvalue>> override;
		α BatchMutation( QL::MutationQL& ql, QL::Creds executer, sp<QL::Batch> batch, SL sl )ι->up<TAwait<jvalue>> override;//the gateway's:  the AppServer's custom mutations join no request of several.
		α StatusQuery( QL::TableQL&& ql, QL::Creds executer, SL sl )ε->jobject override;
	};
}