#include <jde/app/proto/app.FromClient.h>
#include <boost/uuid/uuid_io.hpp>
#include <jde/fwk/chrono.h>
#include <jde/fwk/io/protobuf.h>
#include <jde/app/proto/common.h>
#include <jde/fwk/settings.h>
#include <jde/web/Jwt.h>
#include <jde/app/proto/LogProto.h>
#include "Log.pb.h"

namespace Jde::App::FromClient{
	Ω setMessage( RequestId requestId, auto&& set )ι->PFromClient::Transmission{ return ProtoUtils::SingleMessage<PFromClient::Transmission>( requestId, FWD(set) ); }
}
namespace Jde::App{
	α FromClient::AddSession( str domain, str loginName, Access::ProviderPK providerPK, str userEndPoint, bool isSocket, RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){
			auto& s = *m.mutable_add_session();
			s.set_domain( domain );
			s.set_login_name( loginName );
			s.set_provider_pk( providerPK );
			s.set_user_endpoint( userEndPoint );
			s.set_is_socket( isSocket );
		} );
	}

	α FromClient::Exception( runtime_error&& e, RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){ *m.mutable_exception() = ProtoUtils::ToException( e ); } );
	}
	α FromClient::Exception( string&& e, RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){
			auto& request = *m.mutable_exception();
			request.set_what( move(e) );
		} );
	}

	α FromClient::Instance( str application, str instanceName, SessionPK sessionId, RequestId requestId, str authResource )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){
			auto& i = *m.mutable_instance();
			i.set_application( application );
			i.set_instance_name( instanceName );
			i.set_session_id( sessionId );
			i.set_host( Settings::FindString("/http/host").value_or(Process::HostName()) );//advertised web host - browsers reach the web endpoint by this name, and sameHost CORS requires it to match the page's host.  A loopback name is rewritten by the page to its own host (web: resolveInstanceHost), so the configs' "localhost" serves every browser that reaches the page; the machine name is kept as sent.
			i.set_pid( Process::ProcessId() );
			*i.mutable_start_time() = Jde::Protobuf::ToTimestamp( Process::StartTime() );
			i.set_web_port( Settings::FindNumber<PortType>("/http/port").value_or(0) );
			i.set_auth_resource( authResource );//M10: field 10, never set until now, so the AppServer's delegated-admin registration never ran.
		});
	}
	α FromClient::Query( string query, jobject variables, RequestId requestId, bool returnRaw )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){ *m.mutable_query() = ProtoUtils::ToQuery( move(query), move(variables), returnRaw ); } );
	}

	α FromClient::QueryResult( string&& result, RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){
			*m.mutable_query_result() = move( result );
		} );
	}

	α FromClient::Jwt( RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){m.set_request_type(Proto::FromClient::ERequestType::Jwt);} );
	}

	α FromClient::Login( Web::Jwt&& jwt, RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){
			*m.mutable_jwt() = move(jwt.Payload());
		} );
	}
	α FromClient::Session( SessionPK sessionId, bool hasSocket, RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){
			auto& ask = *m.mutable_session_info();
			ask.set_session_id( sessionId );
			ask.set_has_socket( hasSocket );
		});
	}

	α FromClient::Subscription( string&& query, jobject variables, RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){ *m.mutable_subscription() = ProtoUtils::ToQuery( move(query), move(variables), false ); } );
	}
	α FromClient::Unsubscription( const vector<QL::SubscriptionId>& ids, RequestId requestId )ι->PFromClient::Transmission{
		return setMessage( requestId, [&](auto& m){
			auto& u = *m.mutable_unsubscription();
			for( const auto id : ids )
				u.add_request_ids( id );
		});
	}
	α FromClient::LogBatch( Log::Proto::ClientBatch&& batch )ι->PFromClient::Transmission{
		PFromClient::Transmission t;
		*t.add_messages()->mutable_log_batch() = move( batch );
		return t;
	}
}