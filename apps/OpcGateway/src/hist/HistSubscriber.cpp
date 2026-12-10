#include "HistSubscriber.h"
#include <jde/fwk/process/execution.h>
#include <jde/access/Authorize.h>
#include <jde/app/client/IAppClient.h>
#include <jde/opc/uatypes/DateTime.h>
#include <jde/opc/proto/opc.Common.h>
#include "../GatewayAppClient.h"
#include "../UAClient.h"
#include "../types/proto/opc.FromServer.h"
#include "HistHost.h"
#include "../async/ExecutorAwait.h"

#define let const auto

namespace Jde::Opc::Gateway{
	HistSubscriber::HistSubscriber( wp<GatewaySocketSession> session, Jde::RequestId requestId, wp<HistGroupHost> host, flat_map<Hist::NodeIndex,uint32> slots, vector<Hist::NodeIndex> members, UA_DateTime from, bool guest )ι:
		_session{ move(session) }, _requestId{ requestId }, _host{ move(host) }, _slots{ move(slots) }, _members{ move(members) }, _from{ from }, _guest{ guest }
	{}
	α HistSubscriber::Register( const sp<HistSubscriber>& self, SL sl )ε->void{
		auto subscription = Host( sl )->Group()->Subscribe( self, move(_members), _from, sl );
		lg _{ _pageMutex };
		if( _ended )//a HistUnsubscribe or the close came first, and End found nothing to end.
			subscription->End();
		else
			_subscription = move( subscription );
	}
	α HistSubscriber::Next( uint limit, SL sl )ε->Hist::ReadResult{
		lg _{ _pageMutex };
		return _ended || !_subscription ? Hist::ReadResult{} : _subscription->Next( limit, sl );
	}
	α HistSubscriber::End()ι->void{
		_ended = true;
		lg _{ _pageMutex };
		if( _subscription )
			_subscription->End();
	}
	α HistSubscriber::Host( SL sl )Ε->sp<HistGroupHost>{
		auto host = _host.lock();
		THROW_IFSL( !host, "The group is no longer one this gateway historizes." );
		return host;
	}
	α HistSubscriber::Slot( Hist::NodeIndex index )Ι->optional<uint32>{
		auto p = _slots.find( index );
		return p==_slots.end() ? optional<uint32>{} : p->second;
	}
	α HistSubscriber::Types()Ι->sp<TypeRegistry>{
		auto host = _host.lock();
		return host ? UAClient::FindTypes( host->Slug() ) : nullptr;
	}
	α HistSubscriber::Page( Hist::ReadResult&& result, bool more )Ι->FromServer::HistSnapshot{
		FromServer::HistSnapshot y;
		let types = Types();
		for( let& v : result.Values ){
			if( let slot = Slot(v.Value.node_index()); slot )
				*y.add_values() = FromServer::ToProto( v.Value, *slot, v.Bound, types.get() );
		}
		y.set_more( more );
		return y;
	}
	α HistSubscriber::Live()ι->void{
		lg _{ _queueMutex };
		if( _ended )
			return;
		_live = true;
		if( !_queued.empty() )
			Send( std::exchange(_queued, {}) );
	}
	α HistSubscriber::OnRecords( vector<Hist::Proto::HistoryRecord>&& records )ι->void{
		if( _ended )
			return;
		lg _{ _queueMutex };
		if( _live )
			Send( move(records) );
		else
			std::ranges::move( records, std::back_inserter(_queued) );
	}
	α HistSubscriber::Acked()ι->void{
		optional<Hist::ESubscriptionEnd> end;
		{
			lg _{ _queueMutex };
			_acked = true;
			end = std::exchange( _end, nullopt );
		}
		if( end )
			Ending( *end );
	}
	α HistSubscriber::OnEnded( Hist::ESubscriptionEnd why )ι->void{
		{
			lg _{ _queueMutex };
			if( !_acked ){//the ack isn't written:  the end follows it.
				_end = why;
				return;
			}
		}
		Ending( why );
	}
	α HistSubscriber::Ending( Hist::ESubscriptionEnd why )ι->void{
		if( auto session = _session.lock(); session )
			session->HistEnded( shared_from_this(), why );
	}
	α HistSubscriber::Send( vector<Hist::Proto::HistoryRecord>&& records )ι->void{
		if( auto session = _session.lock(); session )
			session->WriteHist( shared_from_this(), move(records) );
	}
	α HistSubscriber::Records( const vector<Hist::Proto::HistoryRecord>& records )Ι->FromServer::Transmission{
		FromServer::HistRecords y;
		let types = Types();
		for( let& r : records ){
			if( r.has_modification() ){
				if( let slot = Slot(r.modification().node_index()); slot ){
					auto& modification = *y.add_modifications() = FromServer::ToProto( r.modification(), *slot, types.get() );
					if( _guest )
						modification.clear_user();
				}
			}
			else if( let slot = Slot(r.value().node_index()); slot )
				*y.add_values() = FromServer::ToProto( r.value(), *slot, false, types.get() );
		}
		return FromServer::HistRecordsTrans( move(y), _requestId );
	}

	α GatewaySocketSession::HistSubscribe( FromClient::HistSubscribe&& request, Jde::RequestId requestId )ι->void{
		try{
			LogRead( Ƒ("HistSubscribe: group: {}, nodeCount: {}", request.group(), request.nodes_size()), requestId );
			if( !Session() ){
				WriteException( Exception{"Send sessionId before subscribing."}, requestId );
				return;
			}
			auto& hist = HistHost::Instance();
			auto host = hist.Gate( request.group(), Access::ERights::Read, false, UserPK(), SRCE_CUR );
			let historian = hist.Historian();//once:  Stop takes it.
			if( !historian )
				throw Exception{ SRCE_CUR, ExceptionArgs{EHttpStatus::ServiceUnavailable}, "The gateway's historian has stopped." };
			vector<ExNodeId> nodes; nodes.reserve( request.nodes_size() );
			for( let& node : request.nodes() )
				nodes.push_back( ProtoUtils::ToExNodeId(node) );
			if( nodes.empty() )
				throw Exception{ SRCE_CUR, ExceptionArgs{EHttpStatus::BadRequest}, "HistSubscribe names no nodes." };
			let indexes = host->Indexes( nodes, SRCE_CUR );
			FromServer::HistSubscribeAck ack;
			vector<Hist::NodeIndex> members;
			flat_map<Hist::NodeIndex,uint32> slots;
			for( uint32 i=0; i<indexes.size(); ++i ){
				ack.add_statuses( indexes[i] ? UA_STATUSCODE_GOOD : UA_STATUSCODE_BADNODEIDUNKNOWN );
				if( indexes[i] ){
					slots.emplace( *indexes[i], i );
					members.push_back( *indexes[i] );
				}
			}
			let from = request.has_from_time() ? UADateTime{ request.from_time() }.UA() : UADateTime{ historian->Time().Now() }.UA();
			auto subscriber = ms<HistSubscriber>( SharedFromThis(), requestId, move(host), move(slots), move(members), from, Session()->IsGuest );
			{//claimed here, on the strand, so a second HistSubscribe with the id is refused before either registers.
				lg _{ _histMutex };
				if( _closed )
					return;
				if( Holds(requestId) )
					throw Exception{ SRCE_CUR, ExceptionArgs{EHttpStatus::BadRequest}, "Subscription {} is live:  a HistSubscribe's request id names it.", hex(requestId) };
				_histSubscriptions.emplace( requestId, subscriber );
			}
			HistSubscribing( move(subscriber), move(ack), historian->Config().ReadLimit );
		}
		catch( runtime_error& e ){
			WriteException( move(e), requestId );
		}
	}
	α GatewaySocketSession::HistSubscribing( sp<HistSubscriber> subscriber, FromServer::HistSubscribeAck ack, uint limit )ι->VoidTask{
		auto self = SharedFromThis();//keep alive
		let requestId = subscriber->Request();
		try{
			if( subscriber->HasMembers() )//the registration and its snapshot on the executor:  the group's locks, and the files the snapshot opens under them, aren't the socket strand's to wait on.
				co_await ExecutorAwait<void>{ [&]{ subscriber->Register( subscriber, SRCE_CUR ); } };
			Write( FromServer::HistSubscribeAckTrans(move(ack), requestId) );//answers the HistSubscribe even once it has ended:  nothing follows it then.
			subscriber->Acked();
			for( bool more{ true }; more && !subscriber->Ended(); ){
				auto page = co_await ExecutorAwait<Hist::ReadResult>{ [&]{ return subscriber->Next( limit, SRCE_CUR ); } };//a page of the snapshot, read on the executor as a group's QL reads are.
				more = !page.Continuation.empty();
				WriteHist( subscriber, FromServer::HistSnapshotTrans(subscriber->Page(move(page), more), requestId) );
			}
			subscriber->Live();
		}
		catch( runtime_error& e ){
			RemoveHist( requestId, subscriber.get() );//a HistUnsubscribe may have ended it already, and a later HistSubscribe claimed the id.
			WriteException( move(e), requestId );//after the end, so no page or push follows it.
		}
	}
	α GatewaySocketSession::WriteHist( sp<HistSubscriber> subscriber, FromServer::Transmission&& message )ι->void{
		Dispatch( [this, self=SharedFromThis(), subscriber=move(subscriber), message=move(message)]()mutable{
			if( !subscriber->Ended() )
				Write( move(message) );
		} );
	}
	α GatewaySocketSession::WriteHist( sp<HistSubscriber> subscriber, vector<Hist::Proto::HistoryRecord>&& records )ι->void{
		Dispatch( [this, self=SharedFromThis(), subscriber=move(subscriber), records=move(records)]{
			if( !subscriber->Ended() )
				Write( subscriber->Records(records) );
		} );
	}
	α GatewaySocketSession::HistEnded( sp<HistSubscriber> subscriber, Hist::ESubscriptionEnd why )ι->void{
		Dispatch( [this, self=SharedFromThis(), subscriber=move(subscriber), why]{
			if( subscriber->Ended() )
				return;
			let requestId = subscriber->Request();
			RemoveHist( requestId, subscriber.get() );
			if( why==Hist::ESubscriptionEnd::Removed )
				WriteException( Exception{SRCE_CUR, ExceptionArgs{EHttpStatus::NotFound}, "The group was removed, which ends the subscription."}, requestId );
			else
				WriteException( Exception{SRCE_CUR, ExceptionArgs{EHttpStatus::ServiceUnavailable}, "The historian stopped, which ends the subscription."}, requestId );
		} );
	}
	α GatewaySocketSession::RemoveHist( Jde::RequestId subscription, const HistSubscriber* only )ι->sp<HistSubscriber>{
		sp<HistSubscriber> subscriber;
		{
			lg _{ _histMutex };
			if( auto p = _histSubscriptions.find(subscription); p!=_histSubscriptions.end() && (!only || p->second.get()==only) ){
				subscriber = move( p->second );
				_histSubscriptions.erase( p );
			}
		}
		if( subscriber )
			subscriber->End();
		return subscriber;
	}
	α GatewaySocketSession::HistUnsubscribe( Jde::RequestId subscription, Jde::RequestId requestId )ι->void{
		LogRead( Ƒ("HistUnsubscribe: {:x}", subscription), requestId );
		if( RemoveHist(subscription) )
			WriteComplete( requestId );
		else
			WriteException( Ƒ("No subscription {:x}.", subscription), requestId, SRCE_CUR );
	}
}