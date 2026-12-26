#pragma once
#include <condition_variable>
#include <thread>
#include <jde/ql/usings.h>
#include <jde/app/usings.h>
#include <jde/web/server/usings.h>

namespace Jde::QL{ struct Subscription; struct Filter; }
namespace Jde::Web::Server{ struct IWebsocketSession; }
namespace Jde::App::Server{
	struct SessionSubscription;
	//Write only matches an entry against the subscriptions and queues it;  a thread of the logger's own runs each subscriber's
	//Gate test and writes to its session.  Write runs on whatever thread logged, maybe one holding a lock - the Authorize logs
	//under its Mutex - so nothing a delivery does can deadlock on a lock its logging thread holds (325-logs-resource review #8).
	//The subscriptions are a snapshot, replaced whole and never changed.  _mutex is held to copy or replace it and nothing logs
	//under it, since whatever logs comes back into Write:  a subscription is built before it, its levels set after.
	struct SubscribeLog final : Logging::ILogger, noncopyable{
		//Asked once per Add, outside the logger:  throws when the executer may not subscribe, else returns the test each entry's
		//instance must pass.  That test runs on the delivery thread, so it may take a lock held while logging;  what it logs
		//reaches the other loggers but no subscriber.
		using Gate = function<function<bool(ProgInstPK)>( UserPK executer )>;
		SubscribeLog( jobject settings, const uint32& appPK, const ConnectionPK& connectionPK, Gate gate={} )ε;
		α Unsubscribe( Web::Server::SocketId socketId, const vector<QL::SubscriptionId>& ids={} )ι->void;//no ids:  all the socket's.
		α Shutdown( bool terminate, SL sl )ι->void override;
		α Add( sp<Web::Server::IWebsocketSession> session, vector<QL::Subscription>&& subs, UserPK executer )ε->void;
		α Write( const Logging::Record& r )ι->void override;
	private:
		using Subscriptions = vector<sp<const SessionSubscription>>;
		struct Delivery{ Logging::Entry Entry; uint32 AppPK; ConnectionPK ConnectionPK; Subscriptions Matches; };
		α Current()ι->sp<const Subscriptions>{ rl _{ _mutex }; return _subs; }
		α Update( const function<bool(Subscriptions&)>& edit )ι->void;//edit:  whether it changed them.
		α Deliver( std::stop_token stop )ι->void;

		uint32 _appPK;
		ConnectionPK _connectionPK;
		Gate _gate;
		absl::Mutex _mutex;
		sp<const Subscriptions> _subs ABSL_GUARDED_BY(_mutex);
		std::mutex _queueMutex;
		std::condition_variable_any _cv;
		vector<Delivery> _queue;
		std::jthread _thread;//last:  destroyed first, so the thread is joined before what it reads goes.
	};
}