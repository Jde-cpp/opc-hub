#pragma once
#include <jde/app/client/IAppClient.h>
#include <jde/web/server/Sessions.h>

namespace Jde::Opc::Gateway{
	α AppClient()ι->sp<App::Client::IAppClient>;
	//Replace the default socket client before Startup captures it - OpcHub installs its in-process subclass this way.
	α SetAppClient( sp<App::Client::IAppClient> client )ι->void;
	//The gateway's own web sessions, or its host's:  OpcHub's one listener serves the gateway too, so it sets the AppServer's before Configure.
	α WebSessions()ι->const sp<Web::Server::Sessions>&;
	α SetWebSessions( sp<Web::Server::Sessions> sessions )ι->void;
	//The user the process's own pair logs in as, which a driver row's server opens the collector's sessions as (DriverServer):
	//the hub's, its certificate's enrolled user, set before Gateway::Connect (hubStartup.cpp);  a standalone gateway's, the app
	//client's own login's, UserPK.
	α CertificateUser()ι->Jde::UserPK;
	α SetCertificateUser( Jde::UserPK user )ι->void;

	struct GatewayAppClient : App::Client::IAppClient{
		α ClientQuery( QL::RequestQL&& q, Jde::UserPK executer, SL sl )ε->up<TAwait<jvalue>> override;
		α OnReconnected()ι->void override;//the calendars, read again on the new session.
		α OnSessionsEnded( const flat_set<SessionPK>& sessionIds )ι->void override;
	};
}