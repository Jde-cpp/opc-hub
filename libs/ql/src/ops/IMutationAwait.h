#pragma once
#include <jde/db/ITransaction.h>
#include <jde/ql/LocalSubscriptions.h>
#include <jde/ql/types/MutationQL.h>

namespace Jde::DB{ struct IDataSource; struct Table; }
namespace Jde::QL{
	//What the crud ops (Insert/Update/Purge/AddRemove) share:  the mutation, its table and executer, the refusal await_ready parks
	//before anything suspends, and the one place a result reaches subscribers.  An AnyAwait: any coroutine can await an op, and a
	//refusal - or nothing to do - completes it inside await_ready natively, in _error/_result, with no promise involved.
	//transaction:  the caller's, which the op writes through and leaves open, its event's row read through it and the event queued
	//on the commit.
	struct IMutationAwait : AnyAwait<jvalue>{
		using base=AnyAwait<jvalue>;
		IMutationAwait( sp<DB::Table> table, MutationQL mutation, UserPK userPK, sp<DB::ITransaction> transaction={}, SRCE )ι:
			base{ sl }, _mutation{ move(mutation) }, _table{ move(table) }, _userPK{ userPK }, _transaction{ move(transaction) }{}
		virtual ~IMutationAwait()=0;
	protected:
		//Runs `statements` in the caller's transaction, else, when `atomic`, in one of the op's own, committed or rolled back
		//before this answers, else on the data source, each on its own.
		α Write( DB::IDataSource& ds, bool atomic, function<AnyVoidTask(DB::ISqlRunner&)> statements )ι->AnyVoidTask;
		α Resume( jvalue&& v )ι->void;//publishes, then hands the value to the awaiter - the caller's last use of `this`.
		α Resume( jvalue&& v, jobject row )ι->void;//the same, for an op that knows what it wrote:  `row` is the event, and none of the client's arguments.
		α ResumeSilent( jvalue&& v )ι->void{ base::Resume( move(v) ); }//nothing was written, so nothing is published.
		α Refuse( Exception&& e )ι->void{ _error = e.Move(); }//#25: raised in await_ready (an in-memory acl check needs no suspension), rethrown by the awaiter's co_await.
		α Refused()Ι->bool{ return _error!=nullptr; }

		const MutationQL _mutation;
		sp<DB::Table> _table;
		UserPK _userPK;
		sp<DB::ITransaction> _transaction;
	private:
		Ω IsEvent( const jvalue& v )ι->bool;
		α Publish( jobject&& row )ι->void;//now, or once the caller's transaction commits.
		α ResumeQueued( jvalue v )ι->VoidTask;//Resume in the caller's transaction.
	};
	inline IMutationAwait::~IMutationAwait(){}

	//#47: a statement that matched nothing is not an event.  OnMutation never looked at the result - an integer rowCount is not
	//an object, so `available` was the args alone and the id the client sent went straight to the listeners.  `deleteUser( id:5,
	//name:"nomatch" )` ands the extra arg into the where clause, updates 0 rows, and still had AccessListener mark user 5
	//deleted in memory - "User is deleted" for every later request by 5, until restart, with the row untouched.  The insert
	//half:  its result is one object per statement, and no row means no statement inserted one - publishing `null` told
	//subscribers a row they could not identify had appeared.  (OnMutation reads a non-empty array's first element itself.)
	Ξ IMutationAwait::IsEvent( const jvalue& v )ι->bool{
		return v.is_number() ? v.to_number<uint>()!=0 : !v.is_array() || v.get_array().size();
	}
	Ξ IMutationAwait::Resume( jvalue&& v )ι->void{
		const bool isEvent = IsEvent( v );
		if( isEvent && _transaction ){
			ResumeQueued( move(v) );
			return;
		}
		if( isEvent )
			Subscriptions::OnMutation( _mutation, v );
		base::Resume( move(v) );
	}
	Ξ IMutationAwait::Resume( jvalue&& v, jobject row )ι->void{
		if( IsEvent(v) )
			Publish( move(row) );
		base::Resume( move(v) );
	}
}