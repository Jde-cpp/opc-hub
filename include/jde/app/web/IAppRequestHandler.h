#pragma once
#include <jde/app/IApp.h>
#include <jde/web/server/IRequestHandler.h>

namespace Jde::App{
	//An app's handler:  what the web server asks of its handler that takes the app, or its users, to answer.
	struct IAppRequestHandler : Web::Server::IRequestHandler{
		IAppRequestHandler( jobject settings, sp<IApp> app, sp<Web::Server::Sessions> sessions )ι: Web::Server::IRequestHandler{ move(settings), app, move(sessions) }, _app{ move(app) }{}
		α ServerSettings()ε->jobject override;
		α Denial( const Exception& e )ι->string override;//an Access::AccessException's, naming its user.
	private:
		sp<IApp> _app;
	};
}