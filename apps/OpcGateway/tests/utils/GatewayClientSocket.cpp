#include "GatewayClientSocket.h"
#include <absl/synchronization/mutex.h>
#include <jde/app/proto/common.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/opc/proto/opc.Common.h>
#include <jde/opc/UAException.h>
#include "../../src/types/proto/opc.FromClient.h"
#include "jde/fwk/process/process.h"
#include <jde/fwk/process/execution.h>

#define let const auto

namespace Jde::Opc::Gateway::Tests{
	α GatewayErrorResponse::Throw()->void{ throw move(*this); }
	GatewayClientSocket::GatewayClientSocket( sp<net::io_context> ioc, optional<ssl::context>& ctx )ι:
		base{ ioc, ctx }
	{}

	α GatewayClientSocket::OnAck( uint32 serverSocketId )ι->void{
		SetId( serverSocketId );
		INFOT( ELogTags::SocketClientRead, "[{}]{} GatewayClientSocket created: {}.", Id(), IsSsl() ? "Ssl" : "Plain", Host() );
	}

	α GatewayClientSocket::registerHist( RequestId subscription, sp<IHistListener> listener, bool duplicate )ι->void{
		lg _{ _histMutex };
		_histListeners.emplace( subscription, move(listener) );
		if( duplicate )
			_histDuplicates.emplace( subscription );
		_lastHistSubscription = subscription;
	}
	α GatewayClientSocket::HistSubscribe( uint32 group, const vector<ExNodeId>& nodes, optional<TimePoint> from, sp<IHistListener> listener, SL sl )ι->await<vector<StatusCode>>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]HistSubscribe: group {}.", hex(requestId), group );
		registerHist( requestId, move(listener) );
		return await<vector<StatusCode>>{ FromClientUtils::HistSubscription(group, nodes, from, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::HistSubscribeTwice( uint32 group, const vector<ExNodeId>& nodes, optional<TimePoint> from, sp<IHistListener> listener, SL sl )ι->await<vector<StatusCode>>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]HistSubscribe twice: group {}.", hex(requestId), group );
		auto t = Protobuf::Deserialize<FromClient::Transmission>( FromClientUtils::HistSubscription(group, nodes, from, requestId) );
		t.add_messages()->CopyFrom( t.messages(0) );
		registerHist( requestId, move(listener), true );
		return await<vector<StatusCode>>{ t, requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::HistSubscribeUnsubscribe( uint32 group, const vector<ExNodeId>& nodes, optional<TimePoint> from, sp<IHistListener> listener, SL sl )ι->await<bool>{
		let subscription = NextRequestId();
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]HistSubscribe: group {}, and [{}]HistUnsubscribe.", hex(subscription), group, hex(requestId) );
		auto t = Protobuf::Deserialize<FromClient::Transmission>( FromClientUtils::HistSubscription(group, nodes, from, subscription) );
		t.add_messages()->CopyFrom( Protobuf::Deserialize<FromClient::Transmission>(FromClientUtils::HistUnsubscription(subscription, requestId)).messages(0) );
		registerHist( subscription, move(listener) );
		return await<bool>{ t, requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::HistUnsubscribe( RequestId subscription, SL sl )ι->await<bool>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]HistUnsubscribe: {}.", hex(requestId), hex(subscription) );
		{
			lg _{ _histMutex };
			_histUnsubscribes.emplace( requestId, subscription );
		}
		return await<bool>{ FromClientUtils::HistUnsubscription(subscription, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::OeeSubscribe( uint32 machine, sp<IOeeListener> listener, SL sl )ι->await<FromServer::OeeStatus>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]OeeSubscribe: machine {}.", hex(requestId), machine );
		{
			lg _{ _histMutex };
			_oeeListeners.emplace( requestId, move(listener) );
			_lastOeeSubscription = requestId;
		}
		return await<FromServer::OeeStatus>{ FromClientUtils::OeeSubscription(machine, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::OeeSubscribeLine( uint32 line, sp<IOeeListener> listener, SL sl )ι->await<FromServer::OeeStatus>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]OeeSubscribe: line {}.", hex(requestId), line );
		{
			lg _{ _histMutex };
			_oeeListeners.emplace( requestId, move(listener) );
			_lastOeeSubscription = requestId;
		}
		return await<FromServer::OeeStatus>{ FromClientUtils::OeeLineSubscription(line, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::OeeUnsubscribe( RequestId subscription, SL sl )ι->await<bool>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]OeeUnsubscribe: {}.", hex(requestId), hex(subscription) );
		{
			lg _{ _histMutex };
			_oeeUnsubscribes.emplace( requestId, subscription );
		}
		return await<bool>{ FromClientUtils::OeeUnsubscription(subscription, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::OeeSubscribeAs( RequestId requestId, uint32 machine, SL sl )ι->await<FromServer::OeeStatus>{
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]OeeSubscribe as a live subscription's id: machine {}.", hex(requestId), machine );
		{
			lg _{ _histMutex };
			_probes.emplace( requestId );
		}
		return await<FromServer::OeeStatus>{ FromClientUtils::OeeSubscription(machine, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::HistSubscribeAs( RequestId requestId, uint32 group, const vector<ExNodeId>& nodes, SL sl )ι->await<vector<StatusCode>>{
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]HistSubscribe as a live subscription's id: group {}.", hex(requestId), group );
		{
			lg _{ _histMutex };
			_probes.emplace( requestId );
		}
		return await<vector<StatusCode>>{ FromClientUtils::HistSubscription(group, nodes, nullopt, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::FlowSubscribe( uint32 flow, bool hops, sp<IFlowListener> listener, SL sl )ι->await<FromServer::FlowSubscribeAck>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]FlowSubscribe: flow {}, hops {}.", hex(requestId), flow, hops );
		{
			lg _{ _histMutex };
			_flowListeners.emplace( requestId, move(listener) );
			_lastFlowSubscription = requestId;
		}
		return await<FromServer::FlowSubscribeAck>{ FromClientUtils::FlowSubscription(flow, hops, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::FlowUnsubscribe( RequestId subscription, SL sl )ι->await<bool>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]FlowUnsubscribe: {}.", hex(requestId), hex(subscription) );
		{
			lg _{ _histMutex };
			_flowUnsubscribes.emplace( requestId, subscription );
		}
		return await<bool>{ FromClientUtils::FlowUnsubscription(subscription, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::FlowSubscribeAs( RequestId requestId, uint32 flow, SL sl )ι->await<FromServer::FlowSubscribeAck>{
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]FlowSubscribe as a live subscription's id: flow {}.", hex(requestId), flow );
		{
			lg _{ _histMutex };
			_probes.emplace( requestId );
		}
		return await<FromServer::FlowSubscribeAck>{ FromClientUtils::FlowSubscription(flow, false, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::OnRead( FromServer::Transmission&& transmission )ι->void{
		auto histListener = [this]( RequestId requestId )->sp<IHistListener> {
			lg _{ _histMutex };
			auto p = _histListeners.find( requestId );
			return p==_histListeners.end() ? nullptr : p->second;
		};
		auto stray = [this]( RequestId requestId ){//a page or push of a subscription its HistUnsubscribe's ack ended.
			lg _{ _histMutex };
			if( !_histEnded.contains(requestId) )
				return;
			++_histStrays;
			WARNT( ELogTags::SocketClientRead, "[{}]A historian subscription's message after its HistUnsubscribe's ack.", hex(requestId) );
		};
		auto unsubscribed = [this]( RequestId requestId, bool ended ){//a HistUnsubscribe answered:  its subscription's listener goes.
			lg _{ _histMutex };
			if( auto p = _histUnsubscribes.find(requestId); p!=_histUnsubscribes.end() ){
				_histListeners.erase( p->second );
				if( ended )
					_histEnded.emplace( p->second );
				_histUnsubscribes.erase( p );
			}
			if( auto p = _oeeUnsubscribes.find(requestId); p!=_oeeUnsubscribes.end() ){
				_oeeListeners.erase( p->second );
				if( ended )
					_oeeEnded.emplace( p->second );
				_oeeUnsubscribes.erase( p );
			}
			if( auto p = _flowUnsubscribes.find(requestId); p!=_flowUnsubscribes.end() ){
				_flowListeners.erase( p->second );
				if( ended )
					_flowEnded.emplace( p->second );
				_flowUnsubscribes.erase( p );
			}
		};
		auto flowListener = [this]( RequestId requestId )->sp<IFlowListener>{//a subscription's, or none, counted a stray past its end.
			lg _{ _histMutex };
			if( auto p = _flowListeners.find(requestId); p!=_flowListeners.end() )
				return p->second;
			if( _flowEnded.contains(requestId) ){
				++_flowStrays;
				WARNT( ELogTags::SocketClientRead, "[{}]A flow subscription's message after its end.", hex(requestId) );
			}
			return nullptr;
		};
		auto flowEnded = [this]( RequestId requestId, string what )->bool{//a live subscription's exception:  the gateway ended it.
			sp<IFlowListener> listener;
			{
				lg _{ _histMutex };
				if( auto p = _flowListeners.find(requestId); p!=_flowListeners.end() ){
					listener = move( p->second );
					_flowListeners.erase( p );
					_flowEnded.emplace( requestId );
				}
			}
			if( listener )
				listener->OnError( move(what) );
			return listener!=nullptr;
		};
		auto oeeEnded = [this]( RequestId requestId, string what )->bool{//a live subscription's exception:  the gateway ended it.
			sp<IOeeListener> listener;
			{
				lg _{ _histMutex };
				if( auto p = _oeeListeners.find(requestId); p!=_oeeListeners.end() ){
					listener = move( p->second );
					_oeeListeners.erase( p );
					_oeeEnded.emplace( requestId );
				}
			}
			if( listener )
				listener->OnError( move(what) );
			return listener!=nullptr;
		};
		auto histEnded = [this]( RequestId requestId, string what )->bool{//a live subscription's exception:  the gateway ended it.
			sp<IHistListener> listener;
			{
				lg _{ _histMutex };
				if( auto p = _histListeners.find(requestId); p!=_histListeners.end() ){
					listener = move( p->second );
					_histListeners.erase( p );
					_histEnded.emplace( requestId );
				}
			}
			if( listener )
				listener->OnError( move(what) );
			return listener!=nullptr;
		};
		auto duplicateRefused = [this]( RequestId requestId, string what )->bool {
			lg _{ _histMutex };
			if( !_histDuplicates.erase(requestId) )
				return false;
			++_histRefusals;
			_lastHistRefusal = move( what );
			return true;
		};
		auto size = transmission.messages_size();
		for( auto i=0; i<size; ++i ){
			auto m = transmission.mutable_messages( i );
			using enum FromServer::Message::ValueCase;
			let requestId = m->request_id();
			switch( m->Value_case() ){
			case kAck:
				OnAck( m->ack() );
				break;
			case kNodeValues:
				onNodeValues( move(*m->mutable_node_values()) );
				break;
			case kMonitoredItemModified:
				onModified( m->monitored_item_modified() );
				break;
			case kEventValues:
				onEvent( m->event_values() );
				break;
			case kEventsRestored:
				onEventsRestored( m->events_restored() );
				break;
			case kException:{
				if( duplicateRefused(requestId, m->exception().what()) )
					break;
				bool probe;
				{
					lg _{ _histMutex };
					probe = _probes.erase( requestId );
				}
				if( probe ){
					let& e = m->exception();
					if( auto task = PopTask(requestId); task.Fail )
						task.Fail( GatewayErrorResponse{e.what(), ExceptionArgs{DefaultExceptionLevel, ELogTags::Exception, e.code(), (EHttpStatus)e.status_code()}} );
					break;
				}
				auto task = requestId==0 ? Web::Client::PendingTask{} : PopTask( requestId );
				forgetRequest( requestId );//answered with an error, so no ack is coming to take its record out.  An unsubscribe's listeners stay: the server still pushes.
				let& e = m->exception();
				if( !task.Fail && (histEnded(requestId, e.what()) || oeeEnded(requestId, e.what()) || flowEnded(requestId, e.what())) )
					break;
				{ lg _{ _histMutex }; _histListeners.erase( requestId ); _oeeListeners.erase( requestId ); _flowListeners.erase( requestId ); }
				unsubscribed( requestId, false );
				if( task.Fail )
					task.Fail( GatewayErrorResponse{e.what(), ExceptionArgs{DefaultExceptionLevel, ELogTags::Exception, e.code(), (EHttpStatus)e.status_code()}} );//the one place the gateway answered - see GatewayErrorResponse.  SetExp stores e.Move(), so the type survives, and the status with it.
				else
					WARNT( ELogTags::SocketClientRead, "Failed to process incoming exception '{}'.", e.what() );
				break;}
			case kQuery:{
				auto task = IClientSocketSession::PopTask( requestId );
				auto h = std::any_cast<await<jvalue>::Handle>( &task.Handle );
				if( !h )
					break;
				try{
					(*h).promise().Resume( parse(move(*m->mutable_query())), *h );
				}
				catch( runtime_error& e ){
					(*h).promise().ResumeExp( move(e), *h );
				}
				break;}
			case kSubscriptionAck:{
				auto& result = *m->mutable_subscription_ack();
				let sc = onSubscriptionAck( requestId, result );
				auto task = IClientSocketSession::PopTask( requestId );
				auto h = std::any_cast<await<FromServer::SubscriptionAck>::Handle>( &task.Handle );
				if( h && sc )
					(*h).promise().ResumeExp( UAException{sc}, *h );
				else if( h )
					(*h).promise().Resume( move(result), *h );
				break;}
			case kUnsubscribeAck:{
				onUnsubscribeAck( requestId );
				auto task = IClientSocketSession::PopTask( requestId );
				if( auto h = std::any_cast<await<FromServer::UnsubscribeAck>::Handle>(&task.Handle); h )
					(*h).promise().Resume( move(*m->mutable_unsubscribe_ack()), *h );
				break;}
			case kHistSubscribeAck:{
				auto task = IClientSocketSession::PopTask( requestId );
				if( auto h = std::any_cast<await<vector<StatusCode>>::Handle>(&task.Handle); h ){
					vector<StatusCode> statuses;
					for( let status : m->hist_subscribe_ack().statuses() )
						statuses.push_back( status );
					(*h).promise().Resume( move(statuses), *h );
				}
				else if( auto listener = histListener(requestId); listener )
					listener->OnAck( m->hist_subscribe_ack() );
				break;}
			case kHistSnapshot:
				stray( requestId );
				if( auto listener = histListener(requestId); listener )
					listener->OnSnapshot( m->hist_snapshot() );
				break;
			case kHistRecords:
				stray( requestId );
				if( auto listener = histListener(requestId); listener )
					listener->OnRecords( m->hist_records() );
				break;
			case kOeeSubscribeAck:{
				auto task = IClientSocketSession::PopTask( requestId );
				if( auto h = std::any_cast<await<FromServer::OeeStatus>::Handle>(&task.Handle); h )
					(*h).promise().Resume( move(*m->mutable_oee_subscribe_ack()->mutable_status()), *h );
				break;}
			case kOeeStatus:{
				sp<IOeeListener> listener;
				{
					lg _{ _histMutex };
					if( auto p = _oeeListeners.find(requestId); p!=_oeeListeners.end() )
						listener = p->second;
					else if( _oeeEnded.contains(requestId) ){
						++_oeeStrays;
						WARNT( ELogTags::SocketClientRead, "[{}]A live OEE subscription's push after its end.", hex(requestId) );
					}
				}
				if( listener )
					listener->OnStatus( m->oee_status() );
				break;}
			case kFlowSubscribeAck:{
				auto task = IClientSocketSession::PopTask( requestId );
				if( auto h = std::any_cast<await<FromServer::FlowSubscribeAck>::Handle>(&task.Handle); h )
					(*h).promise().Resume( move(*m->mutable_flow_subscribe_ack()), *h );
				else if( auto listener = flowListener(requestId); listener )
					listener->OnAck( m->flow_subscribe_ack() );
				break;}
			case kFlowActivity:
				if( auto listener = flowListener(requestId); listener )
					listener->OnActivity( m->flow_activity() );
				break;
			case VALUE_NOT_SET:{//a connect's completion, or a HistUnsubscribe's, an OeeUnsubscribe's or a FlowUnsubscribe's.
				unsubscribed( requestId, true );
				auto task = IClientSocketSession::PopTask( requestId );
				if( auto h = std::any_cast<await<uint32>::Handle>(&task.Handle); h )
					(*h).promise().Resume( Id(), *h );
				else if( auto done = std::any_cast<await<bool>::Handle>(&task.Handle); done )
					(*done).promise().Resume( true, *done );
			break;}
			default:
				BREAK;
			}
		}
	}
	α GatewayClientSocket::Connect( SessionPK sessionId, SL sl )ι->await<uint32>{
		Process::AddShutdown( this );
		let requestId = NextRequestId();
		return await<uint32>{ FromClientUtils::Connection(sessionId, requestId), requestId, shared_from_this(), sl };
	}

	α GatewayClientSocket::forgetRequest( RequestId requestId )ι->void{
		if( !requestId )
			return;
		ul _{ _subscriptionRequestMutex };
		_subscriptionRequests.erase( requestId );
		_unsubscribeRequests.erase( requestId );
	}
	α GatewayClientSocket::PendingSubscriptionRecords()Ι->uint{
		rl _{ _subscriptionRequestMutex };
		return _subscriptionRequests.size()+_unsubscribeRequests.size();
	}
	α GatewayClientSocket::Open( string host, PortType port, optional<SessionPK> session, string path )ε->sp<GatewayClientSocket>{
		optional<ssl::context> ctx;
		auto y = ms<GatewayClientSocket>( Executor(), ctx );
		BlockAwait( y->RunSession(move(host), port, move(path)) );
		if( session )
			BlockAwait<await<uint32>,uint32>( y->Connect(*session) );
		return y;
	}
	α GatewayClientSocket::Query( string&& query, jobject variables, bool returnRaw, SL sl )ι->await<jvalue>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]'{}', variables: {}.", hex(requestId), query, serialize(variables) );
		return await<jvalue>{ FromClientUtils::Query(move(query), move(variables), returnRaw, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::QuerySync( string&& query, jobject variables, bool returnRaw )ε->jvalue{
		return BlockAwait<await<jvalue>,jvalue>( Query(move(query), move(variables), returnRaw) );
	}
	α GatewayClientSocket::Subscribe( ServerCnnctnNK slug, const vector<NodeId>& nodes, sp<IListener> listener, SL sl )ε->await<FromServer::SubscriptionAck>{
		return Subscribe( move(slug), nodes, {}, move(listener), sl );
	}
	α GatewayClientSocket::Subscribe( ServerCnnctnNK slug, const vector<NodeId>& nodes, const vector<MonitoringParameters>& parameters, sp<IListener> listener, SL sl )ε->await<FromServer::SubscriptionAck>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]Subscribe: '{}'.", hex(requestId), slug );
		ul _{ _subscriptionRequestMutex };
		_subscriptionRequests.emplace( requestId, make_tuple(slug, nodes, move(listener)) );
		return await<FromServer::SubscriptionAck>{ FromClientUtils::Subscription(move(slug), nodes, requestId, parameters), requestId, shared_from_this(), sl };
	}

	α GatewayClientSocket::SubscribeEvents( ServerCnnctnNK slug, const NodeId& node, const vector<string>& select, sp<IListener> listener, SL sl )ε->await<FromServer::SubscriptionAck>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]SubscribeEvents: '{}' {}.", hex(requestId), slug, node.ToString() );
		ul _{ _subscriptionRequestMutex };
		_subscriptionRequests.emplace( requestId, make_tuple(slug, vector<NodeId>{node}, move(listener)) );//one node, one result:  the ack is read as a Subscribe's.
		return await<FromServer::SubscriptionAck>{ FromClientUtils::EventSubscription(move(slug), node, select, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::UnsubscribeEvents( ServerCnnctnNK slug, const NodeId& node, SL sl )ε->await<FromServer::UnsubscribeAck>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]UnsubscribeEvents: '{}' {}.", hex(requestId), slug, node.ToString() );
		{ ul _{ _subscriptionRequestMutex }; _unsubscribeRequests.emplace( requestId, make_tuple(slug, vector<NodeId>{node}) ); }
		return await<FromServer::UnsubscribeAck>{ FromClientUtils::EventUnsubscription(move(slug), node, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::onEvent( const FromServer::EventValues& event )ι->void{
		rl _{ _subscriptionsMutex };
		let nodeId = ProtoUtils::ToNodeId( event.node() );
		if( auto slugNodes = _subscriptions.find(event.opc_id()); slugNodes!=_subscriptions.end() ){
			if( auto listeners = slugNodes->second.find(nodeId); listeners!=slugNodes->second.end() ){
				for( let& listener : listeners->second )
					listener->OnEvent( event );
				return;
			}
		}
		DBGT( ELogTags::SocketClientRead, "[{},{}]An EventValues for a node nothing here watches.", event.opc_id(), nodeId.ToString() );
	}

	α GatewayClientSocket::onEventsRestored( const FromServer::EventsRestored& restored )ι->void{
		rl _{ _subscriptionsMutex };
		if( auto slugNodes = _subscriptions.find(restored.opc_id()); slugNodes!=_subscriptions.end() ){
			if( auto listeners = slugNodes->second.find(ProtoUtils::ToNodeId(restored.node())); listeners!=slugNodes->second.end() ){
				for( let& listener : listeners->second )
					listener->OnEventsRestored();
			}
		}
	}

	α GatewayClientSocket::Unsubscribe( ServerCnnctnNK slug, const vector<NodeId>& nodeIds, SL sl )ε->await<FromServer::UnsubscribeAck>{
		let requestId = NextRequestId();
		LOGSL( ELogLevel::Trace, sl, ELogTags::SocketClientWrite, "[{}]Unsubscribe: '{}'.", hex(requestId), slug );
		{ ul _{ _subscriptionRequestMutex }; _unsubscribeRequests.emplace( requestId, make_tuple(slug, nodeIds) ); }
		return await<FromServer::UnsubscribeAck>{ FromClientUtils::Unsubscription(move(slug), nodeIds, requestId), requestId, shared_from_this(), sl };
	}
	α GatewayClientSocket::onUnsubscribeAck( RequestId requestId )ι->void{
		ul _{ _subscriptionRequestMutex };
		auto it = _unsubscribeRequests.find( requestId );
		if( it==_unsubscribeRequests.end() ){
			CRITICALT( ELogTags::SocketClientRead, "[{}]No unsubscribe request found.", hex(requestId) );
			return;
		}
		auto& [slug, nodes] = it->second;
		{
			ul _2{ _subscriptionsMutex };
			if( auto slugNodes = _subscriptions.find(slug); slugNodes!=_subscriptions.end() ){
				for( let& nodeId : nodes )
					slugNodes->second.erase( nodeId );
			}
		}
		_unsubscribeRequests.erase( it );
	}

	α GatewayClientSocket::onSubscriptionAck( RequestId requestId, const FromServer::SubscriptionAck& result )ι->StatusCode{
		ul _{ _subscriptionRequestMutex };
		auto it = _subscriptionRequests.find( requestId );
		if( it==_subscriptionRequests.end() ){
			CRITICALT( ELogTags::SocketClientRead, "[{}]No subscription request found.", hex(requestId) );
			return UA_STATUSCODE_BADINTERNALERROR;
		}
		auto& [slug, nodes, listener] = it->second;
		ul _2{ _subscriptionsMutex };
		auto& slugNodes = _subscriptions[slug];
		uint resultsSize = result.results_size();
		ASSERT( nodes.size()==resultsSize );
		bool added{};
		StatusCode sc{};
		for( uint i=0; i<std::min(resultsSize, nodes.size()); ++i ){
			let& res = result.results( i );
			auto& nodeId = nodes[i];
			if( res.status_code() ){
				sc = res.status_code();
				DBGT( ELogTags::SocketClientRead, "[{}]Subscription for node '{}' failed with status code {}.", hex(requestId), nodeId.ToString(), sc );
			}
			else{
				slugNodes[nodeId].emplace( listener );
				added = true;
			}
		}
		_subscriptionRequests.erase( it );
		return added ? UA_STATUSCODE_GOOD : sc;
	}

	α GatewayClientSocket::onNodeValues( FromServer::NodeValues&& nodeValues )ι->void{
		rl _{ _subscriptionsMutex };
		let& opcId = nodeValues.opc_id();
		auto slugNodes = _subscriptions.find( opcId );
		if( slugNodes==_subscriptions.end() ){
			DBGT( ELogTags::SocketClientRead, "No subscriptions for opcId '{}'.", opcId );
			return;
		}
		let nodeId = ProtoUtils::ToNodeId( nodeValues.node() );
		let& listeners = slugNodes->second.find( nodeId );
		if( listeners==slugNodes->second.end() ){
			DBGT( ELogTags::SocketClientRead, "[{},{}]No subscriptions.", opcId, nodeId.ToString() );
			return;
		}
		for( let& listener : listeners->second ){
			listener->OnPush( nodeValues );
			listener->OnData( opcId, nodeId, nodeValues.value() );
		}
	}

	α GatewayClientSocket::onModified( const FromServer::MonitoredItemModified& modified )ι->void{
		rl _{ _subscriptionsMutex };
		let nodeId = ProtoUtils::ToNodeId( modified.node() );
		if( auto slugNodes = _subscriptions.find(modified.opc_id()); slugNodes!=_subscriptions.end() ){
			if( auto listeners = slugNodes->second.find(nodeId); listeners!=slugNodes->second.end() ){
				for( let& listener : listeners->second )
					listener->OnModified( modified );
				return;
			}
		}
		DBGT( ELogTags::SocketClientRead, "[{},{}]A MonitoredItemModified for a node nothing here watches.", modified.opc_id(), nodeId.ToString() );
	}

	α GatewayClientSocket::CloseTasks( beast::error_code ec )ι->void{
		//The base fails the tasks with a CodeException, never a GatewayErrorResponse:  every transport failure ends here - the
		//socket closing, a write on a closed stream, a request timing out (AddTimeout -> CloseOnError) - and the soak's reconnect
		//keys on the difference.  Stamping these as answered made every dead socket reset the soak's failure count, so it never
		//reconnected (subscription-disconnect #1).
		{//what this socket still has pending goes with its tasks (#15):  no ack can come over a dead socket.
			ul _{ _subscriptionRequestMutex };
			_subscriptionRequests.clear();
			_unsubscribeRequests.clear();
		}
		base::CloseTasks( ec );
	}
}