#include <jde/access/awaits/EventsSubscribeAwait.h>
#include <jde/db/names.h>
#include <jde/ql/IQL.h>
#include <jde/access/AccessListener.h>
#include "../accessInternal.h"


#define let const auto
namespace Jde::Access{
	constexpr sv format{ "subscription {0}{2}{{ {1}{2}(subscriptionId:$id{4}){{{3}}} }}" }; //subscription UserCreated{ userCreated(subscriptionId:129){id} }
	α EventTypeSubscribeAwait::Subscribe()ι->TAwait<vector<QL::SubscriptionId>>::Task{
		using enum ESubscription;
		static constexpr array<std::pair<ESubscription,sv>,7> events{ {{Created,"Created"}, {Deleted,"Deleted"}, {Restored,"Restored"}, {Purged,"Purged"}, {Added,"Added"}, {Removed,"Removed"}, {Updated,"Updated"}} };
		let capitalized = DB::Names::Capitalize( _name );
		auto vars = [&]( ESubscription event )->jobject {
			jobject vars = _vars;
			vars["id"] = underlying( _type | event );
			return vars;
		};
		try{
			for( let& [event, eventName] : events ){
				if( !empty(_events & event) )
					co_await *_qlServer->Subscribe( Ƒ(format, capitalized, _name, eventName, _cols, _args), vars(event), _listener, _executer );
			}
			Resume();
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	α EventsSubscribeAwait::Execute()ι->EventTypeSubscribeAwait::Task{
		using enum ESubscription;
		//No schemas = every schema, and then no predicate and no variable at all:  an empty array binds as an In filter matching
		//nothing, and an unbound $schemas extrapolates to null, which no schema equals.
		let all = _schemas.empty();
		jobject vars;
		if( !all )
			vars["schemas"] = boost::json::value_from( _schemas );
		const string byArg = all ? "" : ", schemaName:$schemas";
		const string byName = all ? "" : "(schemaName:$schemas)";
		try{
			co_await EventTypeSubscribeAwait{ _qlServer, "user", User, "id name slug", {}, Created | Updated | Deleted | Restored | Purged, {}, _executer, _listener };//name: Authorize::UserName, which history edits store - on the events whose args carry one;  slug:  the AppServer's guest (#483), likewise.
			co_await EventTypeSubscribeAwait{ _qlServer, "group", Group, "id", {}, Created | Deleted | Restored | Purged, {}, _executer, _listener };
			co_await EventTypeSubscribeAwait{ _qlServer, "group", Group, "id memberId", {}, Added | Removed, {}, _executer, _listener };
			co_await EventTypeSubscribeAwait{ _qlServer, "role", Role, "id", {}, Deleted | Restored | Purged, {}, _executer, _listener };
			co_await EventTypeSubscribeAwait{ _qlServer, "role", Role, Ƒ("id permissionRight{{id allowed denied resource{}{{id slug schemaName slug criteria deleted}}}} role{{id}}", byName), {}, Added | Removed, vars, _executer, _listener };
			co_await EventTypeSubscribeAwait{ _qlServer, "resources", Resources, "id schemaName slug criteria deleted", byArg, Created, vars, _executer, _listener };
			co_await EventTypeSubscribeAwait{ _qlServer, "resources", Resources, "id schemaName slug criteria", {}, Updated, {}, _executer, _listener };//every schema's:  an update says the one a row moves to, and not the one it leaves.
			co_await EventTypeSubscribeAwait{ _qlServer, "resources", Resources, "id schemaName slug criteria", byArg, Deleted | Restored | Purged, vars, _executer, _listener }; //schemaName, as Created above and every producer spell it (access-review3 #23) - `schema` was no column, so an id-less delete could never be resolved by name.  Purged:  a purged row left cached as deleted shadowed a live one with its slug (#364).
			co_await EventTypeSubscribeAwait{ _qlServer, "permissionRight", Permission, Ƒ("id allowed denied resource{}", byName), {}, Updated, vars, _executer, _listener };
			co_await EventTypeSubscribeAwait{ _qlServer, "acl", Acl, Ƒ("identity{{id}} permissionRight{{id allowed denied resource{}{{id}}}} role{{id}}", byName), {}, Created, vars, _executer, _listener };
			co_await EventTypeSubscribeAwait{ _qlServer, "acl", Acl, Ƒ("identity{{id}} permissionRight{{id resource{}}} role{{id}}", byName), {}, Purged, vars, _executer, _listener };
			Resume();
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}