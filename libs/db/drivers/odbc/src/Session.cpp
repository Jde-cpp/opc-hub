#include "Session.h"
#include <jde/db/DBException.h>

#define let const auto
namespace Jde::DB::Odbc{
	constexpr ELogTags _tags{ ELogTags::Sql };

	α SessionLimit::Acquire( SL sl )ε->void{
		std::unique_lock l{ _mutex };
		if( _held<Max ){
			++_held;
			return;
		}
		Logging::LogOnce( SRCE_CUR, ELogLevel::Information, _tags, "All {} sessions are in use, so a statement waits for one.  The server's maxSessions raises the limit.", Max );
		Waiter waiter;
		let position = _waiters.insert( _waiters.end(), &waiter );
		if( !waiter.Released.wait_for(l, Wait, [&waiter]{ return waiter.Granted; }) ){
			_waiters.erase( position );
			throw DBException{ EDbError::Connection, Sql{}, Ƒ("No session came free within {}:  all {} are in use.", Chrono::ToString(Wait), Max), {ELogLevel::Error, _tags}, sl };
		}
	}

	α SessionLimit::Release()ι->void{
		lg _{ _mutex };
		if( _waiters.empty() ){
			--_held;
			return;
		}
		auto waiter = _waiters.front();
		_waiters.pop_front();
		waiter->Granted = true;
		waiter->Released.notify_one(); //under the lock:  the waiter, whose stack Released is on, can't wake and return until it is let go.
	}

	Session::Slot::Slot( sp<SessionLimit> limit, SL sl )ε:
		_limit{ move(limit) }{
		_limit->Acquire( sl );
	}

	Session::Session( sp<SessionLimit> limit, sv connectionString, SL sl )ε:
		_slot{ move(limit), sl },
		_handle{ connectionString }
	{}
}