#pragma once
#include <deque>
#include <boost/asio/awaitable.hpp>

namespace Jde::DB::MySql{
	struct SessionPool;
	//A pooled connection, and the count of its pool's Resets when it was opened:  one opened before a Reset closes as it comes back.
	struct PoolConnection final{
		PoolConnection( asio::io_context& ctx, uint generation )ι:Value{ ctx }, Generation{ generation }{}
		mysql::any_connection Value;
		const uint Generation;
		steady_clock::time_point Idled; //when it last went idle.
	};
	//A session an awaited statement holds while it runs, at its schema and in UTC, and a transaction holds across its
	//statements (MySqlTransaction).  It goes back to its server's pool when this is destroyed, and is reset on the way:  its prepared
	//statements, its variables and an open transaction go with that.
	struct AsyncSession final{
		AsyncSession( sp<SessionPool> pool, up<PoolConnection> connection )ι:_pool{ move(pool) }, _connection{ move(connection) }{}
		AsyncSession( AsyncSession&& )ι=default;
		~AsyncSession();
		α Connection()ι->mysql::any_connection&{ return _connection->Value; }
	private:
		sp<SessionPool> _pool;
		up<PoolConnection> _connection;
	};

	//One server's sessions for the awaited statements, shared with the data sources AtSchema makes.  Each statement opened a
	//connection of its own, with a TLS handshake, so a burst of them reached the server's connection limit.  The pool holds
	//Max connections at most, 0 for no limit, and past that a statement waits its turn, first come first served:  a session
	//that comes back goes to the statement that has waited longest.  boost's connection_pool gives one to whichever asks
	//next, and under a steady load at its limit a statement that waited was passed over for as long as the load lasted.
	//The connections carry no schema:  a session is put at its data source's as it is taken, which also finds a connection
	//the server dropped, and that one is replaced.  A session idle for Idle is closed, on a timer the executor's shutdown
	//cancels, so an idle pool holds no executor's drain.
	struct SessionPool final : std::enable_shared_from_this<SessionPool>{
		SessionPool( mysql::connect_params server, uint max, Duration wait, Duration idle )ι;
		~SessionPool();
		Ω Pin()ι->void; //an awaited statement's first act:  the driver stays loaded, and its pools' timers stop at shutdown.
		α Take( string schema, SL sl )ε->asio::awaitable<AsyncSession>; //a Connection DBException when none comes free within Wait, or the server doesn't answer the connect or the session's setup.
		α Reset()ι->void; //Disconnect's:  the idle connections close, and one in use as it comes back.
		const uint Max;
		const Duration Wait;
		const Duration Idle;
	private:
		friend struct AsyncSession;
		using Connection = up<PoolConnection>;
		struct Waiter;
		Ω ResetSession( sp<SessionPool> pool, Connection connection )ι->asio::awaitable<void>;
		Ω Trim( wp<SessionPool> weak )ι->asio::awaitable<void>; //closes each idle session as it reaches Idle, while any is idle and the pool lives.
		α Return( Connection&& connection )ι->void; //reset off the statement's path, then Ready.
		α Ready( Connection&& connection )ι->void; //to the statement that has waited longest, else idle.
		α Gone( Connection&& connection )ι->void; //closed:  its place goes to the statement that has waited longest, to open one in.
		α Limit()ι->uint;
		const mysql::connect_params _server;
		mutex _mutex;
		vector<Connection> _idle; //the longest idle first.
		std::deque<sp<Waiter>> _waiters; //only while every place is taken, in the order the statements asked.
		uint _open{}; //connections idle, in use, being reset or being opened:  Limit at most.
		uint _generation{};
		uint _serverLimit{}; //what the server allowed when it last refused one more, until _serverLimitUntil.
		steady_clock::time_point _serverLimitUntil;
		steady_clock::time_point _nextLog; //the next notice that a statement waits:  once a minute at most.
		bool _trimming{}; //a Trim runs:  one at most.
		sp<asio::steady_timer> _trimTimer; //the running Trim's, cancelled as the pool goes.
	};
}