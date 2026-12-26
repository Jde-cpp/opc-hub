#pragma once
#include <jde/fwk/co/Timer.h>
#include <jde/fwk/process/process.h>
#include <jde/web/server/usings.h>
#include <jde/web/server/Sessions.h>
#include <jde/web/SessionTask.h>
#include <jde/fwk/io/protobuf.h>
#include <jde/ql/usings.h>
#include <jde/ql/QLAwait.h>
#include "QueryClientAwait.h"

namespace Jde::DB{ struct AppSchema; }
namespace Jde::QL{ struct Subscription; }

namespace Jde::Web::Server{
	struct ISocketStream; template<class TStream> struct SocketStream;
	struct IWebsocketSession : std::enable_shared_from_this<IWebsocketSession>{
		IWebsocketSession( sp<ISocketStream>&& stream, TRequestType request, tcp::endpoint&& userEndpoint, uint32 connectionIndex )ι;
		α Run( const sp<Sessions>& sessions )ι->void;//sessions:  the listener's, which the socket is registered with first.
		α Id()Ι->SocketId{ return _id; }
		//The one counter for every request this server sends *this* session, whatever kind - QueryClient below and the
		//AppServer's forwarded executions both draw from it, so the id in a reply can only belong to one of them (finding
		//#12 of appserver-review3).  Per-session, so an id is only unique together with the connection it was sent to.
		α NextRequestId()ι->RequestId{ return ++_requestId; }
		α QueryClient( QL::TableQL query, Jde::UserPK executer, SRCE )ι->QueryClientAwait{ return QueryClientAwait{move(query), executer, shared_from_this(), sl}; }
		α AddSubscription( string&& query, jobject variables, RequestId requestId, Jde::UserPK executer, SRCE )ε->flat_set<QL::SubscriptionId>;
		α LogWrite( string&& what, RequestId requestId, ELogLevel level=ELogLevel::Trace, SRCE )ι->void;
		α RemoveSubscription( vector<QL::SubscriptionId>&& ids, RequestId requestId, SRCE )ι->void;
		β WriteSubscription( const jvalue& j, RequestId requestId )ι->void=0;
		β WriteSubscription( uint32 appPK, uint32 appInstancePK, const Logging::Entry& e, const QL::Subscription& sub )ι->void=0;
		β WriteSubscriptionAck( flat_set<QL::SubscriptionId>&& subscriptionIds, RequestId requestId )ι->void=0;
		β WriteComplete( RequestId requestId )ι->void=0;
		β WriteException( runtime_error&& e, RequestId requestId, SRCE )ι->void=0;
		β WriteException( string&& e, RequestId requestId, SL sl )ι->void=0;
		β UserPK()Ι->Jde::UserPK=0;
		α Strand()ι->optional<executor_type>;//the socket's:  none once closed.
		α IsOpen()ι->bool{ return StreamPtr()!=nullptr; }//OnClose nulls _stream, so this is the one place that knows the socket behind a registration is gone.
		α SessionId()Ι->optional<SessionPK>{ auto p = Session(); return p ? p->SessionId : optional<SessionPK>{}; }//public: Sessions::End has to find the sockets bound to an ended id (#5).
		β Close()ι->void;
	protected:
		α StreamPtr()ι->sp<ISocketStream>{ lg _{ _mutex }; return _stream; }//_stream is written by OnClose on the strand & read from other threads (Write/Close) - always copy through here outside the strand.
		tcp::endpoint _userEndpoint;
		β OnClose()ι->void;//strand.  Once, however the socket ended:  an override adds to it.
		//A subscription of `logs`, which is a logger's to serve and not QL's:  here none is.
		β SubscribeLogs( vector<QL::Subscription>&& subs, Jde::UserPK executer )ε->void;
		β UnsubscribeLogs( const vector<QL::SubscriptionId>& /*ids*/={} )ι->void{}//no ids:  all the socket's.
		β OnRead( const char* p, uint size )ι->void=0;
		β SendAck( uint32 id )ι->void=0;

		α LogRead( string&& what, RequestId requestId, ELogLevel level=ELogLevel::Trace, ELogTags tags=ELogTags::SocketServerRead, SRCE )ι->void;
		α LogWriteException( const runtime_error& e, RequestId requestId, ELogLevel level=ELogLevel::Debug, SRCE )ι->void;
		α LogWriteException( str e, RequestId requestId, ELogLevel level=ELogLevel::Debug, SRCE )ι->void;
		α QueryClientResults( string&& queryResult, RequestId requestId )ι->void;
		α ResumeQueryException( RequestId requestId, Exception&& e )ι->bool;//fails a pending QueryClient; false if requestId isn't one of ours, so the caller can try another router (e.g. a forwarded execution).
		α Schemas()Ι->const vector<sp<DB::AppSchema>>&{ return LocalQL()->Schemas(); }
		α Session()Ι->sp<SessionInfo>{ lg _{ _mutex }; return _sessionInfo; }//what the socket last adopted, by any thread:  a push reads it off the strand.
		α UseSession()ι->bool;//the adopted session's Sessions::Use, true with none adopted.  One that has ended closes the socket.
		α WebSessions()Ι->const sp<Sessions>&{ return _registration->Owner; }//from Run on.
		α SetSessionInfo( sp<SessionInfo> sessionInfo )ι->void{ lg _{ _mutex }; _sessionInfo.swap( sessionInfo ); }
		α Write( string&& m )ι->void;//dropped where the session has ended.
		α Dispatch( function<void()>&& f )ι->void;//on the strand, after what is queued there and never inline, so a caller may hold a lock `f` takes:  dropped once the socket has closed.

	private:
		//QueryClientAwait's.  Registered, `h` may be resumed by any thread, ending the awaitable that called us:  everything is taken by value.
		Ω Send( sp<IWebsocketSession> session, QL::TableQL query, Jde::UserPK executer, QueryClientAwait::Handle h, SL sl )ι->void;
		α AddTimeout( RequestId requestId, QueryClientAwait::Handle h, Duration timeout, SL sl )ι->SessionTask;
		α TakePending( RequestId requestId, bool erase=false )ι->optional<QueryClientAwait::Handle>;
		β OnAccept( beast::error_code ec )ι->void;

		α OnRun()ι->void;
		β SendQueryClient( QL::TableQL&& query, Jde::UserPK executer, RequestId requestId )ε->void=0;//the wire write - Send above registers the request first.
		β LocalQL()Ι->sp<QL::IQL> = 0;

		const SocketId _id{}; // index starts at 0 for each app start.
		mutable mutex _mutex;//guards _stream and _sessionInfo only - everything else session-related runs on the stream's strand.
		sp<ISocketStream> _stream;
		TRequestType _initialRequest;
		sp<QL::IListener> _listener;
		flat_map<RequestId, std::pair<QueryClientAwait::Handle, TimerCancel>> _pendingQueries; mutex _pendingQueriesMutex;
		atomic<RequestId> _requestId;
		sp<SessionInfo> _sessionInfo;
		optional<SocketRegistration> _registration;
		template<class> friend struct SocketStream; friend struct QueryClientAwait;
	};

	template<class TFromServer, class TFromClient>
	struct TWebsocketSession /*abstract*/ : IWebsocketSession{
		TWebsocketSession( sp<ISocketStream>&& stream, TRequestType request, tcp::endpoint userEndpoint, uint32 connectionIndex )ι :
			IWebsocketSession{ move(stream), move(request), move(userEndpoint), connectionIndex }{}

		α OnRead( const char* p, uint size )ι->void;
		β OnRead( TFromClient&& transmission )ι->void = 0;
		α Write( TFromServer&& message )ι->void;
	};

#define $ template<class TFromServer, class TFromClient> auto TWebsocketSession<TFromServer,TFromClient>
	$::OnRead( const char* p, uint size )ι->void{
		if( !UseSession() )
			return;
		try{
			auto t = Protobuf::Deserialize<TFromClient>( (const google::protobuf::uint8*)p, size );
			OnRead( move(t) );
		}
		catch( runtime_error& e ){
			WriteException( move(e), RequestId{0} );
		}
	}

	$::Write( TFromServer&& message )ι->void{
		IWebsocketSession::Write( message.SerializeAsString() );
	}
}
#undef $