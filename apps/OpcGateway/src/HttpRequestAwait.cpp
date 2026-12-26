#include "HttpRequestAwait.h"
#include <jde/ql/IQL.h>
#include <jde/app/client/IAppClient.h>
#include "GatewayAppClient.h"
#include "UAClient.h"
#include "auth/PasswordAwait.h"
#include "jde/fwk/exceptions/Exception.h"
#include "jde/fwk/str.h"
#include "ql/GatewayQL.h"

#define let const auto

namespace Jde::Opc::Gateway{
	HttpRequestAwait::HttpRequestAwait( HttpRequest&& req, SL sl )ι:
		base{ move(req), sl }
	{}

	α HttpRequestAwait::await_ready()ι->bool{
		if( _request.IsGet("/ErrorCodes") ){
			vector<StatusCode> scs;
			string scsString = _request["scs"];
			auto strings = Str::Split( scsString );
			jarray j;
			for( let s : strings ){
				if( let sc = Str::TryTo<StatusCode>(s); sc )
					j.push_back( UAException::ToJson(*sc, true) );
			}
			_readyResult = mu<jvalue>( jobject{{"errorCodes", j}} );
		}
		return _readyResult!=nullptr;
	}
	α HttpRequestAwait::Login( str endpoint )ι->TAwait<optional<Web::FromServer::SessionInfo>>::Task{
		try{
			let& body = _request.Body();
			auto domain = Json::FindString( body, "opc" );
			if( !domain )
				throw RestException{ EHttpStatus::BadRequest, SRCE_CUR, move(_request), "opc server not specified" };
			auto user = Json::FindString( body, "user" );
			if( !user )
				throw RestException{ EHttpStatus::BadRequest, SRCE_CUR, move(_request), "user not specified" };
			auto password = Json::AsString( body, "password" );
			_request.LogRead( Ƒ("(opc: {}, user: {})", *domain, *user) );
			THROW_IFX( !_request.SessionInfo, RestException(EHttpStatus::Unauthorized, SRCE_CUR, move(_request), "No session.") ); // no use case
			let sessionInfo = co_await PasswordAwait{ move(*user), move(password), move(*domain), endpoint, false, _request.SessionInfo->SessionId };
			if( auto session = sessionInfo ? WebSessions()->Find(sessionInfo->session_id()) : nullptr; session ){//in place of the login page's own, which stays under its id.
				_request.SessionInfo = move( session );
				_request.SessionInfo->IsInitialRequest = true;
			}
			Resume( move(_request) );
		}
		catch( RestException& e ){
			ResumeExp( move(e) );
		}
		catch( runtime_error& e ){
			auto p = Exception::From( move(e) );
			p->SetHttpStatus( CredentialStatus(*p) );
			ResumeExp( move(*p) );
		}
	}
	α HttpRequestAwait::Logout()ι->TAwait<jvalue>::Task{
		WebSessions()->Remove( _request.SessionId() );
		try{
			auto appClient = AppClient();
			co_await *( appClient->QLServer()->Query(Ƒ("purgeSession(id:\"{:x}\")", _request.SessionId()), {}, appClient->UserPK()) );
			Resume( move(_request) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	α HttpRequestAwait::Suspend()ι->void{
 		if( _request.IsPost("/login") ) //used with user/password on Opc Server.
			Login( _request.UserEndpoint.address().to_string() );
		else if( _request.IsPost("/logout") )
			Logout();
		else{
			_request.LogRead();
			let target = string{ _request.Target() };
			ResumeExp( RestException{ EHttpStatus::NotFound, SRCE_CUR, move(_request), "Unknown target '{}'", target } );
		}
	}
}