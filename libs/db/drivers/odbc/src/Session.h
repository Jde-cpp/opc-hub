#pragma once
#include <condition_variable>
#include <list>
#include "Handle.h"

namespace Jde::DB::Odbc{
	//The sessions one server's data sources hold at once.  The driver manager pools the connections (SQL_CP_ONE_PER_HENV)
	//with no limit:  it opens one for each session held, so a burst of statements reached the server's connection limit.
	//Past Max, a statement waits its turn, first come first served.  Max 0 is no limit.
	struct SessionLimit final{
		SessionLimit( uint max, Duration wait )ι:Max{ max }, Wait{ wait }{}
		α Acquire( SL sl )ε->void; //throws a Connection DBException when no session is free within Wait.
		α Release()ι->void;
		const uint Max;
		const Duration Wait;
	private:
		struct Waiter final{ std::condition_variable Released; bool Granted{}; };
		mutex _mutex;
		std::list<Waiter*> _waiters; //only while all Max are held:  a release hands its session to the first.
		uint _held{};
		steady_clock::time_point _nextLog; //the next notice that all Max are held:  once a minute at most.
	};

	//A connected session, counted against its server's limit until it is destroyed:  a statement holds one while it runs,
	//and a transaction holds one across its statements (OdbcTransaction).
	struct Session final : noncopyable{
		Session( sp<SessionLimit> limit, sv connectionString, SL sl )ε;
		operator HDBC()Ι{ return _handle; }
		α SetAutoCommit( bool on, SL sl )ε->void;
		α EndTransaction( bool commit, SL sl )ε->void;
	private:
		struct Slot final : noncopyable{
			Slot( sp<SessionLimit> limit, SL sl )ε;
			~Slot(){ _limit->Release(); }
		private:
			sp<SessionLimit> _limit;
		};
		Slot _slot; //before _handle:  held from before the connect until after the disconnect.
		HandleSession _handle;
	};
}