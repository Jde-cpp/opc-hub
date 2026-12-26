#pragma once
#include <jde/fwk/co/AnyAwait.h>
#include <jde/ql/types/Subscription.h>

namespace Jde::DB{ struct ISqlRunner; }
namespace Jde::QL{ struct MutationQL;}
namespace Jde::QL::Subscriptions{
	α StopListen( sp<IListener> listener, vector<SubscriptionId> ids={}, SRCE )ι->jarray;//returns the ids removed; sl is the unsubscriber's, for the trace.
	α Listen( sp<IListener> listener, vector<Subscription>&& subs )ι->void;//ungated - in-process registration only (the AccessListener, System).
	α Listen( sp<IListener> listener, vector<Subscription>&& subs, UserPK executer, SRCE )ε->void;//everything a client asked for.
	//A subscriber hears the events its arguments let through, a sub-table's tested on the object the event has under its name:
	//`permissionRight{ resource(schemaName:"x") }`.  What the event doesn't say lets it through.
	α OnMutation( const MutationQL& m, jvalue result )ι->void;
	//OnMutation in two steps, for a mutation whose transaction is still open.  ReadRow sets `row` to what its subscribers hear,
	//the row's id read through `runner` as the mutation left it, and OnCommit tells them once the write stands.  A lookup after
	//the commit goes by what the whole transaction left:  a slug a later mutation moved would name no row, or another.
	α ReadRow( const MutationQL& m, jvalue result, sp<DB::ISqlRunner> runner, jobject& row )ι->AnyVoidTask;
	//Its `row` is all they hear, nothing of the mutation's arguments:  an op that knows what it wrote builds the row and calls this alone.
	α OnCommit( const MutationQL& m, jobject row )ι->void;
}