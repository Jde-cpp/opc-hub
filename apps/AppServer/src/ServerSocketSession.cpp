#include "ServerSocketSession.h"
#include <jde/db/meta/AppSchema.h>
#include <jde/access/Authorize.h>
#include <jde/app/proto/app.FromServer.h>
#include <jde/app/proto/app.FromClient.h>
#include <jde/app/proto/common.h>
#include <jde/app/server/LocalClient.h>
#include <jde/app/server/WebServer.h>
#include <jde/app/server/awaits/AddSessionAwait.h>
#include "awaits/ForwardExecutionAwait.h"
#include "SubscribeLog.h"
#define let const auto

namespace Jde::App::Server{
	constexpr uint8 _maxExecuteDepth{ 4 };//how many times a kExecute payload may nest another Transmission.
	constexpr uint8 _maxFailedAdoptions{ 5 };//consecutive failed session-id adoptions on an unauthenticated socket before it's dropped.
	ServerSocketSession::ServerSocketSession( sp<ISocketStream> stream, TRequestType&& request, tcp::endpoint&& userEndpoint, uint32 connectionIndex )ι:
		base{ move(stream), move(request), move(userEndpoint), connectionIndex }
	{}
	α ServerSocketSession::AddInstance( Proto::FromClient::Instance instance, RequestId requestId )ι->Web::SessionTask{
		try{
			auto info = co_await Adopt( instance.session_id() );
			//A registration speaks for an application and becomes its admin oracle, evicts a prior registration of the same
			//host/port (RemoveExisting) and unlocks the server-to-server arms (Execute/AddSession/SessionInfo) above - so it needs
			//a real signed-in principal, the certificate-enrolled user an app logs in as.  The guest session /serverSettings hands
			//any visitor, or an anonymous one, is neither:  on the demo's public app socket it would otherwise register a fake
			//`Jde.OpcGateway` into /opcGateways and knock out the real one (appserver-review3 #4/#5,
			//reviews-issue/demo-0.4-preauth.md).  Endpoint possession (Adopt) is not identity.
			THROW_IF( !info->UserPK || info->IsGuest, "Instance registration requires a signed-in (non-guest) session." );
			//Signed in is not enough:  anyone with a Google account is, and AddSession then mints any user's session.  Create on
			//app/registration is the grant (release roles opc-server-instance and gateway-instance), so an enforced install admits
			//only the accounts it was given to (reviews-issue/pre-auth-pass.md #1).
			Authorizer()->Test( AppSchema()->Name, "registration", Access::ERights::Create, info->UserPK );
			SetSessionInfo( info );
			_instanceSessionId = info->SessionId;
			info->Held = true;
			let claim = Server::ClaimInstance( Id(), instance );//held to the end of this block, past the publish below
			let schema = App::RegistrationSchema( instance.application(), instance.instance_name(), instance.auth_resource(), UserPK() );
			let [appPK,instancePK,connectionPK] = App::AddConnection( instance.application(), instance.instance_name(), instance.host(), instance.pid(), schema, false );
			//The `hosts` re-load after the insert, awaited:  it used to be AddConnection's synchronous LoadEnum - a BlockAwait on
			//this executor thread over a MySQL query co_spawned onto the same pool.  With executor.threads:2, two instances
			//re-registering in the same instant (every AppServer bounce with two apps alive) parked both threads with their
			//queries queued behind them - neither registration completed and the OpcServer died on its startup timeout
			//(emulator-review W1).
			co_await App::ReloadHosts();
			INFOT( ELogTags::SocketServerRead, "[{}.{}]Adding application app:{}@{}:{} pid:{}, instancePK:{}, connectionPK:{}, sessionId: {}, endpoint: '{}'", hex(Id()), hex(requestId), instance.application(), instance.host(), instance.web_port(), instance.pid(), hex(instancePK), hex(connectionPK), hex(instance.session_id()), _userEndpoint.address().to_string() );
			Server::RemoveExisting( instance.host(), instance.web_port() );
			optional<bool> authResult;
			auto& resource = *instance.mutable_auth_resource();
			if( instance.auth_resource().size() ){
				try{
				 	Authorizer()->TestSchemaAdmin( resource, UserPK() );//Administer on each of the schema's active root resources;  a schema with no active root is a no-op, not a denial
					INFOT( ELogTags::Access, "[{}.{}]Instance '{}' authorizor with resource '{}'", hex(Id()), hex(requestId), instance.instance_name(), resource );
					Authorizer()->AddAdminAuthorizer( resource, std::dynamic_pointer_cast<Access::IAdminAcl>(shared_from_this()), UserPK() );
					authResult = true;
				}
				catch( runtime_error& e ){
					INFOT( ELogTags::Access, "[{}.{}]Instance '{}' denied authorizor with resource '{}': {} - grant its user Administer on the schema's root resources and reconnect; until then the flat rule applies.", hex(Id()), hex(requestId), instance.instance_name(), resource, e.what() );
					authResult = false;
				}
			}

			//Publish the whole registration in one critical section: a _sessions visitor on another thread sees all of it or
			//none of it.  The pks used to be three plain stores above this lock, so a forward could match on ProgramPK and
			//read ConnectionPK 0 from before the write (appserver-review3 #14).
			{ lg _{_registrationMutex}; _pks = {appPK, instancePK, connectionPK}; _instance = move( instance ); }
			Write( FromServer::ConnectionInfo(appPK, instancePK, connectionPK, requestId, AppClient()->PublicKey(), Web::Server::ToProto(*info), authResult) );
		}
		catch( runtime_error& e ){
			WriteFailedAdoption( move(e), requestId );
		}
	}
	α ServerSocketSession::AddSession( Proto::FromClient::AddSession m, RequestId requestId, SL sl )ι->Web::SessionTask{
		try{
			LogRead( Ƒ("AddSession user: '{}', endpoint: '{}', provider: {}, is_socket: {}", m.domain()+"/"+m.login_name(), m.user_endpoint(), m.provider_pk(), m.is_socket()), requestId );
			Authorizer()->Test( AppSchema()->Name, "registration", Access::ERights::Create, UserPK() );//again at each mint:  a registration outlives a grant taken away after it.
			auto info = co_await AddSessionAwait{ move(*m.mutable_domain()), move(*m.mutable_login_name()), m.provider_pk(), move(*m.mutable_user_endpoint()), m.is_socket(), UserPK(), sl };
			LogWrite( Ƒ("AddSession id: {:x}", info.session_id()), requestId );
			Write( FromServer::Session(move(info), requestId) );
		}
		catch( runtime_error& e ){
			WriteException( move(e), requestId );
		}
	}
	α ServerSocketSession::Execute( string&& bytes, optional<Jde::UserPK> userPK, RequestId clientRequestId, uint8 depth )ι->void{
		try{
			//kExecute carries a Transmission inside a bytes field, so every level is a fresh ParseFromString starting at depth 0 - protobuf's own recursion guard never sees the nesting.  Without this cap one frame can drive ProcessTransmission thousands of levels deep and overflow the stack.
			THROW_IF( depth>_maxExecuteDepth, "Execute nesting depth {} exceeds the maximum of {}.", depth, _maxExecuteDepth );
			auto t = Protobuf::Deserialize<Proto::FromClient::Transmission>( move(bytes) );
			ProcessTransmission( move(t), userPK, clientRequestId, depth );
		}
		catch( runtime_error& e ){
			WriteException( move(e), clientRequestId );
		}
	}

	α ServerSocketSession::ForwardExecution( Proto::FromClient::ForwardExecution&& m, bool anonymous, RequestId requestId, SL sl )ι->Web::SessionTask{
		sv functionSuffix = anonymous ? "Anonymous" : "";
		LogRead( Ƒ("ForwardExecution{} appPK: {}, appInstancePK: {:x}, size: {:10L}", functionSuffix, m.app_pk(), m.app_instance_pk(), m.execution_transmission().size()), requestId );
		try{
			THROW_IF( !Session(), "A forwarded execution requires an authenticated session." );
			//Anonymous means "forward with no creds" - pass UserPK{0} so ExecuteRequest emits kExecuteAnonymous; otherwise the target runs under the caller's identity.  Mirrors the kExecuteAnonymous path.
			string result = co_await ForwardExecutionAwait{ anonymous ? Jde::UserPK{0} : UserPK(), move(m), SharedFromThis(), sl };
			LogWrite( Ƒ("ForwardExecution{} size: {:10L}", functionSuffix, result.size()), requestId );
			Write( FromServer::Execute(move(result), requestId) );
		}
		catch( runtime_error& e ){
			WriteException( move(e), requestId );
		}
	}
	α ServerSocketSession::GraphQL( string&& query, jobject vars, bool returnRaw, RequestId requestId, optional<Jde::UserPK> executer )ι->Web::SessionTask{
		try{
			LogRead( Ƒ("GraphQL{}: {}", returnRaw ? "*" : "", query), requestId );
			auto ql = QL::Parse( move(query), move(vars), Server::Schemas(), returnRaw );
			let session = Session();
			let guest = executer && session && session->IsGuest && executer->Value==session->UserPK.Value;//the socket's own guest session's
			auto j = co_await QL::QLAwait( move(ql), QL::Creds{executer.value_or(Jde::UserPK{0}), guest}, LocalQL() );//run as the on-behalf-of user threaded through ProcessTransmission (a forwarded request carries the end-user's pk), not the sending session's identity.
			auto y = serialize( move(j) );
			LogWrite( Ƒ("GraphQL: {}", y.substr(0,100)), requestId );
			Write( FromServer::GraphQL(move(y), requestId) );
		}
		catch( runtime_error& e ){
			WriteException( move(e), requestId );
		}
	}
	α ServerSocketSession::LocalQL()Ι->sp<QL::IQL>{
		return QLPtr();
	}

	α ServerSocketSession::SaveLogBatch( Log::Proto::ClientBatch&& batch, RequestId requestId )ι->uint{
		LogProto::ReceivedStrings::Entries read;
		try{
			read = _logStrings.Read( move(batch) );//first:  a later batch can name the Strings this one sent.
		}
		catch( runtime_error& e ){
			WriteException( move(e), requestId );
			return 0;
		}
		if( read.Unresolved )
			WARNT( ELogTags::SocketServerRead, "[{:x}]Dropped {} log entries naming strings this session wasn't sent.", Id(), read.Unresolved );
		let pks = Pks();
		if( !pks.Program || !pks.Instance ){
			WriteException( Exception{"ApplicationId or InstanceId not set.", ELogLevel::Warning}, requestId );
			return 0;
		}
		for( let& entry : read.Built )
			Logging::Log( {entry, pks.Program, pks.Instance} );
		return read.Built.size();
	}
	α ServerSocketSession::SendAck( uint32 id )ι->void{
		Write( FromServer::Ack(id) );
	}

	α ServerSocketSession::SessionInfo( const Proto::FromClient::SessionRequest& ask, RequestId requestId )ι->void{
		let sessionId = ask.session_id();
		LogRead( Ƒ("SessionInfo={}", hex(sessionId)), requestId );
		//A registered app instance asks about a session because a user is acting through it - the OpcServer's UAAccess
		//renewal when its expiry snapshot lapses, the gateway's once a minute for a copy in use (Sessions::Ask) - so the ask slides the
		//session (Sessions::Extend).  That is what keeps an OPC session alive whose browser reaches this server through
		//nothing but the gateway:  sessions used to slide only on requests received here, so such a session expired after
		///http/socketTimeout, the renewal then got NotFound, and the subscription was denied (web-review2 "S2 remainder";
		//owner ruling 2026-09-04 "issued token: renew", shape (a) in post-mvp.md).  The cost is that a session stays alive as
		//long as something is still asking about it - a dead browser's, for the life of its OPC subscription.  Only a registered
		//instance may ask:  answered to any socket, this was an existence-and-owner oracle over the 32-bit id space that the
		//failed-adoption cap does not throttle (appserver-review3 #8, reachable once this socket faces the internet,
		//reviews-issue/demo-0.4-preauth.md).  An expired session is answered NotFound (Extend), never revived.
		if( !InstancePK() ){//this function is noexcept - answer, do not throw.  Same opaque status as a miss:  no existence oracle.
			WriteException( Exception{Ƒ("[{}] Session not found.", hex(sessionId)), ExceptionArgs{EHttpStatus::NotFound}}, requestId );
			return;
		}
		auto info = WebSessions()->Extend( sessionId, ask.has_socket() );
		if( info ){
			LogWrite( Ƒ("SessionInfo userPK: {}, endpoint: {}, hasSocket: {}", info->UserPK.Value, info->UserEndpoint, info->HasSocket), requestId );
			Write( FromServer::Session(Web::Server::ToProto(*info), requestId) );
		}else//NotFound, not the default 500 - the status is the only thing that survives the wire to tell a caller "no such session" from "could not ask", and the gateway caches an anonymous user for the first but must not for the second.
			WriteException( Exception{Ƒ("[{}] Session not found.", hex(sessionId)), ExceptionArgs{EHttpStatus::NotFound}}, requestId );
	}
	α ServerSocketSession::WriteSessionsEnded( const flat_set<SessionPK>& sessionIds )ι->void{
		LogWrite( Ƒ("SessionsEnded: {}", sessionIds.size()), 0 );
		Write( FromServer::SessionsEnded(sessionIds) );
	}
	α ServerSocketSession::SetSessionId( SessionPK sessionId, RequestId requestId )ι->Web::SessionTask{
		try{
			LogRead( Ƒ("SetSessionId={:x}", sessionId), requestId );
			SetSessionInfo( co_await Adopt(sessionId) );
			Write( FromServer::Complete(requestId) );
		}
		catch( runtime_error& e ){
			WriteFailedAdoption( move(e), requestId );
		}
	}
	α ServerSocketSession::Adopt( SessionPK sessionId, SL sl )ι->Web::Server::Sessions::UpsertAwait{
		return Web::Server::Sessions::UpsertAwait{ WebSessions(), Ƒ("{:x}", sessionId), _userEndpoint.address().to_string(), true, nullptr, true, sl };
	}
	α ServerSocketSession::WriteFailedAdoption( runtime_error&& e, RequestId requestId )ι->void{
		WriteException( move(e), requestId );
		//Signed in as AddInstance has it, not merely holding a session:  a visitor adopts its own guest or anonymous one first, and
		//then guessed unthrottled at any session minted for its address (reviews-issue/pre-auth-pass.md #5).
		let session = Session();
		let signedIn = InstancePK() || ( session && session->UserPK && !session->IsGuest );
		if( signedIn || ++_failedAdoptions<_maxFailedAdoptions )//a legitimate client adopts once, so only a visitor's guessing accumulates.
			return;
		WARNT( ELogTags::SocketServerRead, "[{}]Closing socket after {} failed session-id adoptions.", hex(Id()), _failedAdoptions );
		Close();
	}
	//The remote admin check as an awaitable any coroutine can co_await. Suspend launches a glue coroutine of
	//QueryClientAwait's task type; the strand stays free to deliver the reply. The BlockAwait this replaces
	//deadlocked the self-registration case - the reply only arrives on the strand the block was holding
	//(reviews/todo.md §12), recovered only by the QueryClient timeout as a wrongful denial.
	//The answer comes from the OpcServer (OpcServerQL's adminCheck → OpcAuthorize::TestAdminNode) - it alone knows which
	//resource governs a node.  Its exception, "not ready" during its startup included, resumes as a denial:  an admin check never
	//guesses.  Two identities travel here:  _userPK is the user under test, the executer is the session's own (the OpcServer's).
	struct TestAdminAwait final : AnyVoidAwait{
		TestAdminAwait( sp<IWebsocketSession> session, string resource, string criteria, Jde::UserPK userPK, SL sl )ι:
			AnyVoidAwait{sl}, _session{move(session)}, _resource{move(resource)}, _criteria{move(criteria)}, _userPK{userPK}{}
		α Suspend()ι->void override{ Execute(); }
	private:
		α Execute()ι->QueryClientAwait::Task;
		sp<IWebsocketSession> _session;
		string _resource, _criteria;
		Jde::UserPK _userPK;
	};
	α TestAdminAwait::Execute()ι->QueryClientAwait::Task{
		try{
			string q = "adminCheck( user:$user ){isAdmin resource( resource:$resource, criteria:$criteria )}";//adminCheck, not permissionRight:  the client parses this schemaless, and only a registered system table - one no schema owns - passes QL::Parse.
			auto ql = QL::ParseQuery( move(q), jobject{{"user", _userPK.Value}, {"resource", _resource}, {"criteria", _criteria}}, {}, true, Source() );
			let result = co_await _session->QueryClient( move(ql), _session->UserPK(), Source() );
			if( result.at("adminCheck").at("isAdmin").as_bool() )
				Resume();
			else
				ResumeExp( Exception{Source(), {}, "User {} is not admin for resource '{}' with criteria '{}'.", _userPK.Value, _resource, _criteria} );//plain {}:  an Exception keeps its arguments as strings, so a numeric spec is a bad format
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
	α ServerSocketSession::TestAdmin( str resource, str criteria, Jde::UserPK userPK, SL sl )ι->up<AnyVoidAwait>{
		return mu<TestAdminAwait>( shared_from_this(), resource, criteria, userPK, sl );
	}

	α ServerSocketSession::OnRead( Proto::FromClient::Transmission&& t )ι->void{
		ProcessTransmission( move(t), UserPK() ? optional<Jde::UserPK>{UserPK()} : nullopt, nullopt, 0 );
	}

	α ServerSocketSession::GetJwt( Jde::RequestId requestId )ι->Web::SessionTask{
		try{
			let session = Session();
			THROW_IF( !session, "Not logged in to system." );
			THROW_IF( session->IsGuest, "A guest session gets no jwt." );//every visitor holds one (reviews-issue/pre-auth-pass.md #2).
			jobject vars{ {"id", session->UserPK.Value} };
			let user = co_await QL::QLAwait<jobject>( "user(id:$id, deleted:null){name slug}", move(vars), {UserPK::System}, QLPtr() );
			let expiration = Chrono::ToClock<Clock,steady_clock>( session->Expiration.load() );
			Write( FromServer::Jwt(MintJwt(session->UserPK, string{user.at("name").as_string()}, string{user.at("slug").as_string()}, _userEndpoint.address().to_string(), session->SessionId, expiration, {}), requestId) );
		}
		catch( runtime_error& e ){
			WriteException( move(e), requestId );
		}
	}
	//kJwt is a *delegated* validation, not an adoption: a gateway's Sessions::UpsertAwait relays a browser's token over its
	//own registered app socket to ask who it belongs to.  So the answer is echoed back and nothing is installed
	//here - binding it would silently re-identify a registered server-side socket as whichever user logged in last.
	α ServerSocketSession::Login( string&& jwt, RequestId requestId )ι->Web::SessionTask{
		try{
			let session = co_await Sessions::UpsertAwait( WebSessions(), "Bearer " + move(jwt), _userEndpoint.address().to_string(), true, Server::AppClient() );
			session->MintedBy = UserPK();//a Bearer upsert always mints, and the id has gone to no one yet - as AddSession.
			Write( FromServer::Session(Web::Server::ToProto(*session), requestId) );
		}
		catch( runtime_error& e ){
			WriteException( move(e), requestId );
		}
	}

	Ω parseVariables( string&& variables )ε->jobject{ return variables.empty() ? jobject{} : Json::Parse( move(variables) ); }
	α ServerSocketSession::ProcessTransmission( Proto::FromClient::Transmission&& transmission, optional<Jde::UserPK> userPK, optional<RequestId> clientRequestId, uint8 depth )ι->void{
		uint cLog{};
		if( transmission.messages_size()==0 )
			LogRead( "No messages in transmission.", 0, ELogLevel::Error );

		for( auto i=0; i<transmission.messages_size(); ++i ){
			auto& m = *transmission.mutable_messages( i );
			using enum Proto::FromClient::Message::ValueCase;
			let requestId = clientRequestId.value_or( m.request_id() );
			try{
				switch( m.value_case() ){
				[[unlikely]]case kInstance:
					AddInstance( move(*m.mutable_instance()), requestId );
					break;
				[[likely]] case kAddSession:{
					//Only a registered server-side instance (the gateway's PasswordAwait, after it has verified an OPC credential)
					//records a session with no credential of its own on this hop.  An unregistered socket - any public visitor on
					//the demo's app socket - naming a login name would otherwise be minted that user's session (appserver-review3 #2,
					//reachable once nginx proxies this socket to the internet, reviews-issue/demo-0.4-preauth.md).
					THROW_IF( !InstancePK(), "AddSession is for a registered application instance; this socket has registered none." );
					AddSession( move(*m.mutable_add_session()), requestId, SRCE_CUR );
					break;}
				case kException:
					if( !requestId ){
						DBGT( ELogTags::SocketServerRead | ELogTags::Exception, "[{:x}.{:x}]Exception - {}", Id(), 0, m.exception().what() );
					}else{
						auto e = ProtoUtils::ToException( move(*m.mutable_exception()) );//keeps status/category - Exception{what} dropped them.
						auto what = e->What();
						//Both routers key on an id this session was given, and both draw from its NextRequestId counter, so an id can
						//only be pending in one of them (finding #12).  QueryClient first: its map is this session's own.
						if( !ResumeQueryException(requestId, move(*e)) && !ForwardExecutionAwait::ResumeExp(move(*e), requestId, ConnectionPK()) )
							LogRead( Ƒ("Exception not handled - {}", what), requestId, ELogLevel::Critical );
					}
					break;
				case kExecute:
				case kExecuteAnonymous:{
					bool isAnonymous = m.value_case()==kExecuteAnonymous;
					auto bytes = isAnonymous ? move( *m.mutable_execute_anonymous() ) : move( *m.mutable_execute()->mutable_transmission() );
					//Only a registered server-side instance runs a nested transmission here, and it runs under the socket's own
					//identity - never the user_pk the envelope asserts.  Taken from the message, an unregistered public socket could
					//name UserPK::System (every right) or any user and have the nested query run as it (appserver-review3 #1,
					//reachable once this socket faces the internet, reviews-issue/demo-0.4-preauth.md).
					THROW_IF( !InstancePK(), "Execute is for a registered application instance; this socket has registered none." );
					optional<Jde::UserPK> executor = isAnonymous ? nullopt : optional<Jde::UserPK>{ UserPK() };
					LogRead( Ƒ("Execute{} size: {:10L}", isAnonymous ? "Anonymous" : "", bytes.size()), requestId );
					Execute( move(bytes), executor, requestId, uint8(depth+1) );
					break;}
				case kExecuteResponse:
					if( !ForwardExecutionAwait::Resume(move(*m.mutable_execute_response()), requestId, ConnectionPK()) )
						LogRead( Ƒ("ExecuteResponse requestId:{} not found.", requestId), requestId, ELogLevel::Critical );
					break;
				case kForwardExecution:
				case kForwardExecutionAnonymous:{
					let anonymous = m.value_case()==kForwardExecutionAnonymous;
					auto forward = anonymous ? m.mutable_forward_execution_anonymous() : m.mutable_forward_execution();
					ForwardExecution( move(*forward), anonymous, requestId );
					break;}
				case kJwt:
					//Only a registered instance relays a token (Login's comment).  Open, a visitor signed in at socket speed, past
					//nginx's per-request limit, each token a session and an unknown kid a JWKS fetch (reviews-issue/pre-auth-pass.md #3).
					THROW_IF( !InstancePK(), "Jwt is for a registered application instance; this socket has registered none." );
					Login( move(*m.mutable_jwt()), requestId );
					break;
				[[likely]]case kQuery:{
					auto& query = *m.mutable_query();
					GraphQL( move(*query.mutable_text()), parseVariables(move(*query.mutable_variables())), query.return_raw(), requestId, userPK );
					break;}
				case kQueryResult:
					QueryClientResults( move(*m.mutable_query_result()), requestId );
					break;
				[[likely]]case kLogBatch:
					cLog += SaveLogBatch( move(*m.mutable_log_batch()), requestId );
					break;
				case kRequestType:
					if( m.request_type()==Proto::FromClient::ERequestType::Jwt )
						GetJwt( requestId );
					else
						WriteException( Exception{SRCE_CUR, {}, "RequestType: '{}' not implemented.", (uint32)m.request_type()}, requestId );
					break;
				case kSessionId:
					if( !m.session_id() )
						WriteException( Exception{"SessionId not set."}, requestId );
					else
						SetSessionId( m.session_id(), requestId );
				break;
				case kSessionInfo:
					SessionInfo( m.session_info(), requestId );
					break;
				case kSubscription:{
					auto& s = *m.mutable_subscription();
					auto& ql = *s.mutable_text();
					auto vars = parseVariables( move(*s.mutable_variables()) );
					LogRead( Ƒ("Subscription - {}", ql.substr(0, Web::MaxLogLength())), requestId, ELogLevel::Trace, ELogTags::SocketClientReadSub );
					THROW_IF( !userPK, "A subscription requires an authenticated session." );
					Write( FromServer::SubscriptionAck(AddSubscription(move(ql), move(vars), requestId, *userPK), requestId) );
					break;}
				case kUnsubscription:{
					auto& v = *m.mutable_unsubscription();
					LogRead( Ƒ("Unsubscription - {}", v.request_ids().size()), requestId );
					vector<QL::SubscriptionId> subIds;
					for_each( v.request_ids(), [&](auto id){subIds.emplace_back(id);} );
					RemoveSubscription( move(subIds), requestId );
					break;}
				default:
					LogRead( Ƒ("Unknown message type '{}'", underlying(m.value_case())), requestId, ELogLevel::Critical );
				}
			}
			catch( runtime_error& e ){
				WriteException( move(e), requestId );
			}
		}
		if( cLog )
			TRACET( ELogTags::SocketServerRead, "[{}]Log entries received: {}.", hex(Id()), cLog );
	}

	α ServerSocketSession::SendQueryClient( QL::TableQL&& query, Jde::UserPK executer, RequestId requestId )ι->void{
		auto q = query.ToString();
		LogWrite( Ƒ("QueryClient: {}", q.substr(0,100)), requestId );
		Write( FromServer::QueryClient(move(q), move(query.Variables), executer, query.ReturnRaw, requestId) );
	}
	α ServerSocketSession::OnClose()ι->void{
		LogRead( "OnClose", 0 );
		Server::OnSessionDisconnect( SharedFromThis() );
		base::OnClose();
		//An instance's session is its own:  ConnectAwait's /login minted it for this connection, and a reconnect logs in again,
		//so nothing holds it once the socket is gone.  Left in the map, each restart of an instance listed another session for
		//a day.  After base::OnClose, which unlists this socket - Remove closes the sockets still bound to the id.
		if( _instanceSessionId )
			WebSessions()->Remove( *_instanceSessionId );
	}
	α ServerSocketSession::SubscribeLogs( vector<QL::Subscription>&& subs, Jde::UserPK executer )ε->void{
		Logging::GetLogger<SubscribeLog>().Add( shared_from_this(), move(subs), executer );
	}
	α ServerSocketSession::UnsubscribeLogs( const vector<QL::SubscriptionId>& ids )ι->void{
		if( auto log = Logging::FindLogger<SubscribeLog>(); log )
			log->Unsubscribe( Id(), ids );
	}

	α ServerSocketSession::WriteComplete( RequestId requestId )ι->void{
		LogWrite( "Complete", requestId );
		Write( FromServer::Complete(requestId) );
	}
	α ServerSocketSession::WriteException( runtime_error&& e, RequestId requestId, SL sl )ι->void{
		LogWriteException( e, requestId, ELogLevel::Debug, sl );
		Write( FromServer::Exception(move(e), requestId) );
	}
	α ServerSocketSession::WriteException( std::string&& e, Jde::RequestId requestId, SL sl )ι->void{
		LogWriteException( e, requestId, ELogLevel::Debug, sl );
		Write( FromServer::Exception(move(e), requestId) );
	}
	α ServerSocketSession::WriteSubscriptionAck( flat_set<QL::SubscriptionId>&& subscriptionIds, RequestId requestId )ι->void{
		Write( FromServer::SubscriptionAck(move(subscriptionIds), requestId) );
	}
	α ServerSocketSession::WriteSubscription( const jvalue& j, RequestId requestId )ι->void{
		auto serialized = serialize( j );
		LogWrite( Ƒ("Subscription: {}", serialized.substr(0,100)), requestId );
		Write( FromServer::Subscription(move(serialized), requestId) );
	}
	α ServerSocketSession::WriteSubscription( App::ProgramPK appPK, App::ProgInstPK instancePK, const Logging::Entry& e, const QL::Subscription& sub )ι->void{
		LogWrite( Ƒ("Subscription: {}", e.Text()), 0 );
		Write( FromServer::LogSubscription(appPK, instancePK, e, sub) );
	}
}