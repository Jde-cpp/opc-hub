#pragma once
#include <jde/fwk/co/Await.h>

namespace Jde::QL{ struct TableQL; }
namespace Jde::App{
	struct IApp;
	//A server setting a client asks for by name: restSessionTimeout, serverConnection (this connection's pk), else /http/clientSettings/<target> - null if unset.
	//The one answer behind QL's setting(target:…) and GET /serverSettings (where the pk is `connectionId`).
	α ServerSetting( sv target, const IApp& appClient )ε->jvalue;
	//setting(target:…){ target value }.  Answers without suspending.
	α SettingQL( QL::TableQL query, sp<IApp> appClient, SL sl )ι->up<TAwait<jvalue>>;
}