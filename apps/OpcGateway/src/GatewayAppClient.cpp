#include "GatewayAppClient.h"
#include <jde/ql/QLAwait.h>
#include <jde/app/web/SessionGraphQL.h>
#include <jde/calendar/client/Calendars.h>
#include "auth/OpcServerSession.h"
#include "ql/GatewayQL.h"

namespace Jde::Opc{
	static sp<App::Client::IAppClient> _appClient = ms<Gateway::GatewayAppClient>();
	α Gateway::AppClient()ι->sp<App::Client::IAppClient>{ return _appClient; }
	α Gateway::SetAppClient( sp<App::Client::IAppClient> client )ι->void{ _appClient = move(client); }//the displaced client's dtor removes its IShutdown registration.
	//The OPC credentials kept for a session go with it.
	Ω listen( sp<Web::Server::Sessions> sessions )ι->sp<Web::Server::Sessions>{
		sessions->OnEnded( []( const auto& sessionIds ){
			for( const auto id : sessionIds )
				Gateway::Logout( id );
		} );
		return sessions;
	}
	static sp<Web::Server::Sessions> _webSessions = listen( ms<Web::Server::Sessions>() );
	α Gateway::WebSessions()ι->const sp<Web::Server::Sessions>&{ return _webSessions; }
	α Gateway::SetWebSessions( sp<Web::Server::Sessions> sessions )ι->void{ _webSessions = listen( move(sessions) ); }
	static std::atomic<Jde::UserPK::Type> _certificateUser{};//none set:  the app client's login's.
	α Gateway::CertificateUser()ι->Jde::UserPK{
		const auto user = _certificateUser.load();
		return user ? Jde::UserPK{ user } : _appClient->UserPK();
	}
	α Gateway::SetCertificateUser( Jde::UserPK user )ι->void{ _certificateUser = user.Value; }
}
namespace Jde::Opc::Gateway{
	//The instance page's Web Sessions tab (#364):  this socket is the only way to this process's sessions, as the OpcServer's -
	//GatewayQL routes none, since its acl holds no app schema and so no gate it could refuse with.  The AppServer gated the caller.
	α GatewayAppClient::ClientQuery( QL::RequestQL&& q, Jde::UserPK executer, SL sl )ε->up<TAwait<jvalue>>{
		if( App::SessionGraphQL::IsForwarded(q) )
			return App::SessionGraphQL::Forwarded( WebSessions(), AppClient() ).Select( q.Queries().front(), executer, sl );
		return mu<QL::QLAwait<>>( move(q), QL::Creds{executer}, Gateway::QLPtr(), sl );
	}
	α GatewayAppClient::OnSessionsEnded( const flat_set<SessionPK>& sessionIds )ι->void{ WebSessions()->Remove( sessionIds ); }
	//The calendar cache's QL was the old session's and died with it, and the edits made while this process was away raised no
	//event here:  it takes the new session's and reads the calendars again (docs/calendar/spec.md *The client*).
	α GatewayAppClient::OnReconnected()ι->void{
		try{
			Calendar::Client::Calendars::Reload( QLServer() );
		}
		catch( const std::exception& e ){//the new session is gone already:  its close reconnects, and that runs this again.
			WARNT( ELogTags::App, "The calendars were not reloaded on the new session:  {}", e.what() );
		}
	}
}