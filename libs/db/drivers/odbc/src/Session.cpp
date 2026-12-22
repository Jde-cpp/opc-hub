#include "Session.h"
#include <sqlext.h>
#include "Utilities.h"

#define let const auto
namespace Jde::DB::Odbc{
	constexpr ELogTags _tags{ ELogTags::Sql };

	α SessionLimit::Acquire( SL sl )ε->void{
		std::unique_lock l{ _mutex };
		if( !Max || _held<Max ){
			++_held;
			return;
		}
		Waiter waiter;
		let position = _waiters.insert( _waiters.end(), &waiter );
		if( let now = steady_clock::now(); now>=_nextLog ){//outside the lock, which every release takes.  A release meanwhile still finds the waiter.
			_nextLog = now+1min;
			l.unlock();
			INFO( "All {} sessions are in use, so a statement waits for one.  The server's maxSessions raises the limit.", Max );
			l.lock();
		}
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

	Ω check( SQLRETURN rc, sv function, sv sql, HDBC session, SL sl )ε->void{
		if( rc==SQL_SUCCESS || rc==SQL_SUCCESS_WITH_INFO )
			return;
		DiagnosticRecord rec;
		let message = HandleDiagnosticRecord( function, session, SQL_HANDLE_DBC, rc, sl, &rec );
		throw DBException{ rec.Error, Sql{string{sql}}, message, {ELogLevel::Error, _tags, (uint32)rec.Native}, sl };
	}
	Session::Session( sp<SessionLimit> limit, sv connectionString, SL sl )ε:
		_slot{ move(limit), sl },
		_handle{ connectionString }{
		SQLUINTEGER autoCommit{ SQL_AUTOCOMMIT_ON };
		check( ::SQLGetConnectAttr(_handle, SQL_ATTR_AUTOCOMMIT, &autoCommit, SQL_IS_UINTEGER, nullptr), "SQLGetConnectAttr", "autocommit", _handle, sl );
		if( autoCommit==SQL_AUTOCOMMIT_OFF ){//pooled by a transaction that could not be ended, or not turn it back on:  rolled back first, as autocommit on would commit it.
			EndTransaction( false, sl );
			SetAutoCommit( true, sl );
		}
	}
	α Session::SetAutoCommit( bool on, SL sl )ε->void{
		check( ::SQLSetConnectAttr(_handle, SQL_ATTR_AUTOCOMMIT, reinterpret_cast<SQLPOINTER>(static_cast<uintptr_t>(on ? SQL_AUTOCOMMIT_ON : SQL_AUTOCOMMIT_OFF)), SQL_IS_UINTEGER), "SQLSetConnectAttr", on ? "autocommit on" : "autocommit off", _handle, sl );
	}
	α Session::EndTransaction( bool commit, SL sl )ε->void{
		check( ::SQLEndTran(SQL_HANDLE_DBC, _handle, commit ? SQL_COMMIT : SQL_ROLLBACK), "SQLEndTran", commit ? "commit" : "rollback", _handle, sl );
	}
}