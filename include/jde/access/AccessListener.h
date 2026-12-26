#pragma once
#include <absl/synchronization/mutex.h>
#include <jde/fwk/co/Timer.h>
#include <jde/ql/usings.h>
#include <jde/ql/IQL.h>
#include "usings.h"

namespace Jde::QL{ struct IQL; }
namespace Jde::Access{
	struct Authorize; struct ConfigureAwait;
	struct AccessListener final : QL::IListener, IShutdown, std::enable_shared_from_this<AccessListener>{
		AccessListener( sp<QL::IQL> qlServer )ι:QL::IListener{"Access"},_qlServer{qlServer}{}
		α OnChange( const jvalue& j, QL::SubscriptionId clientId )ε->void override;
		α Shutdown( bool terminate, SL sl )ι->void override;
		//For what rests on the rights and looks again when they change, a running flow's admission (the gateway's FlowHost):
		//`f` is called after each change a listener of this process has applied to its cache, and after each snapshot a
		//ConfigureAwait loads - a reconnect's reload, which no event reports - on that thread, so it only queues.  A change the
		//cache refused, which OnChange throws, calls none.
		using Observer = function<void()>;
		Ω Observe( Observer f )ι->uint;//its handle, for Unobserve.
		Ω Unobserve( uint handle )ι->void;
		Ω Notify()ι->void;//every observer called:  the cache changed.
		//A host's hook on a user's row (#483):  called after the cache applied the event, on that thread, with what the event
		//carried - the id, and the name and slug where the mutation named them.  The AppServer's guest watches for its user.
		function<void( UserPK, ESubscription, const jobject& )> OnUser;
		sp<QL::IQL> _qlServer;
		//While one stands, what OnChange hears waits;  its end applies that in the order it came.  ConfigureAwait's, over its subscribes
		//and its load:  a change applied meanwhile went to the cache the snapshot was about to replace (#292).
		struct Hold final : noncopyable{
			Hold( sp<AccessListener> listener )ι;
			~Hold();
		private:
			sp<AccessListener> _listener;
		};
		//How to load the cache again, which ConfigureAwait gives it.  A change that didn't apply leaves the cache behind the database,
		//so it asks for that:  one load a second later, for however many ask by then.
		using Loader = function<ConfigureAwait( sp<AccessListener> )>;
		α SetLoader( Loader f )ι->void;
	private:
		α AskLoad( sv why )ι->void;
		Ω LoadAgain( wp<AccessListener> weak )ι->VoidTask;
		α Apply( const jvalue& j, QL::SubscriptionId clientId )ε->void;
		α Authorizer()ι->Access::Authorize&{ return _qlServer->Authorizer(); }
		α AclChanged( ESubscription event, const jobject& o )ε->void;
		α UserChanged( UserPK userPK, ESubscription event, const jobject& o )ι->void;
		α GroupChanged( GroupPK groupPK, ESubscription event, const jobject& o )ε->void;
		α RoleChanged( RolePK rolePK, ESubscription event, const jobject& o )ε->void;
		α ResourceChanged( ResourcePK resourcePK, ESubscription event, const jobject& o )ε->void;
		α PermissionUpdated( PermissionPK pk, const jobject& o )ε->void;

		struct HeldChange final{ jvalue Change; QL::SubscriptionId Id; };
		absl::Mutex _heldMutex;
		uint _holds ABSL_GUARDED_BY(_heldMutex){};
		vector<HeldChange> _held ABSL_GUARDED_BY(_heldMutex);

		absl::Mutex _loadMutex;
		Loader _loader ABSL_GUARDED_BY(_loadMutex);//none before the first load, and once shut down.
		TimerCancel _loadWait ABSL_GUARDED_BY(_loadMutex);
		bool _loadAsked ABSL_GUARDED_BY(_loadMutex){};
		bool _loading ABSL_GUARDED_BY(_loadMutex){};//LoadAgain is running, its wait included.
	};
}