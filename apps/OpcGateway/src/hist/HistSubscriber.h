#pragma once
#include <jde/historian/Group.h>
#include "../GatewaySocketSession.h"

namespace Jde::Opc::Gateway{
	struct HistGroupHost; struct TypeRegistry;
	//One HistSubscribe on the gateway's socket (spec *Subscriptions*):  the group's registration and snapshot, and what the
	//group pushes, queued until the snapshot's pages are written and sent at once after.  The group delivers on the thread that
	//stored the record, so OnRecords only hands the records to the socket's strand, which converts them.  The page reads and the end
	//take one lock, the queue another, so a push never waits on a page.  It holds neither the session nor the group's host:
	//the group holds it through its registration, and an owning pointer back would make a cycle that outlived them both.
	//The session's side, HistSubscribe to RemoveHist, is defined with it in HistSubscriber.cpp.
	struct HistSubscriber final : Hist::ISubscriber, std::enable_shared_from_this<HistSubscriber>{
		HistSubscriber( wp<GatewaySocketSession> session, Jde::RequestId requestId, wp<HistGroupHost> host, flat_map<Hist::NodeIndex,uint32> slots, vector<Hist::NodeIndex> members, UA_DateTime from, bool guest )ι;
		α HasMembers()Ι->bool{ return !_members.empty(); }//a HistSubscribe naming only nodes the group doesn't hold registers nothing.
		α Register( const sp<HistSubscriber>& self, SL sl )ε->void;//with the group, which takes the snapshot:  under its locks, so on the executor.
		α Next( uint limit, SL sl )ε->Hist::ReadResult;
		α End()ι->void;
		α Ended()Ι->bool{ return _ended; }
		α Request()Ι->Jde::RequestId{ return _requestId; }
		α Host( SL sl )Ε->sp<HistGroupHost>;
		α Types()Ι->sp<TypeRegistry>;//the connection's registry as it stands, which a page's and a push's stored bodies decode by (clients spec *Structures*);  none once the group is gone.
		//The node's place in the HistSubscribe's nodes:  none for one the subscription doesn't name, which the group never sends.
		α Slot( Hist::NodeIndex index )Ι->optional<uint32>;
		α Page( Hist::ReadResult&& result, bool more )Ι->FromServer::HistSnapshot;
		α Records( const vector<Hist::Proto::HistoryRecord>& records )Ι->FromServer::Transmission;//a push as its message, the stored bodies decoded:  on the socket's strand.
		α Acked()ι->void;//the ack is written:  an end the group sent before it goes now.
		α Live()ι->void;//the snapshot is written:  what queued goes, and each push from here on goes as it comes.
		α OnRecords( vector<Hist::Proto::HistoryRecord>&& records )ι->void override;
		α OnEnded( Hist::ESubscriptionEnd why )ι->void override;
	private:
		α Send( vector<Hist::Proto::HistoryRecord>&& records )ι->void;
		α Ending( Hist::ESubscriptionEnd why )ι->void;
		wp<GatewaySocketSession> _session;
		const Jde::RequestId _requestId;
		const wp<HistGroupHost> _host;
		const flat_map<Hist::NodeIndex,uint32> _slots;
		vector<Hist::NodeIndex> _members;//until Register.
		const UA_DateTime _from;
		const bool _guest;//the session's a guest's:  an edit's user, a person's name, is pushed empty (#725).
		std::mutex _pageMutex;
		up<Hist::Subscription> _subscription;
		std::atomic<bool> _ended{};
		std::mutex _queueMutex;
		bool _acked{}, _live{};
		vector<Hist::Proto::HistoryRecord> _queued;
		optional<Hist::ESubscriptionEnd> _end;//the group's, before the ack.
	};
}