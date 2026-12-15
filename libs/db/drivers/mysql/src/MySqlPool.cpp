#include "MySqlPool.h"
#ifndef _WIN32
	#include <dlfcn.h>
#endif
#include <boost/asio/as_tuple.hpp>
#include <boost/asio/cancel_after.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/detached.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/steady_timer.hpp>
#include <boost/asio/strand.hpp>
#include <jde/fwk/process/execution.h>
#include <jde/db/DBException.h>
#include "field.h"
#include "MySqlException.h"

#define let const auto

namespace Jde::DB::MySql{
	//The least a server is given to answer a connect, and the most to answer a session's setup or its reset:  a session
	//that hasn't answered by then is closed.
	constexpr steady_clock::duration AnswerTimeout{ 10s };
	constexpr steady_clock::duration ServerLimitHold{ 10s }; //how long a refusal for the server's own limit keeps the pool from asking it for one more.

	//The server has no more connections to give:  its limit, or the login's.
	Ω refused( mysql::error_code ec )ι->bool{
		return ec==mysql::common_server_errc::er_con_count_error || ec==mysql::common_server_errc::er_too_many_user_connections;
	}
	//The connection is gone, where a server that still answers has only refused something.
	Ω dropped( mysql::error_code ec )ι->bool{
		return ToDbError( ec )==EDbError::Connection && !refused( ec );
	}

	//The trims' timers, cancelled at shutdown:  one pending would hold the executor's drain until it fired.
	struct Trims final : IShutdown{
		Ω Instance()ι->Trims&{ static Trims instance; return instance; }
		α Add( const sp<asio::steady_timer>& timer )ι->bool{ //false once the executor is stopping:  the trim ends.
			lg _{ _mutex };
			std::erase_if( _timers, []( let& t ){ return t.expired(); } );
			if( !_stopped )
				_timers.push_back( timer );
			return !_stopped;
		}
		α Stopped()ι->bool{ return _stopped; }
		α Shutdown( bool /*terminate*/, SL )ι->void override{
			lg _{ _mutex };
			_stopped = true;
			for( let& weak : _timers ){
				if( auto timer = weak.lock(); timer )//on its strand, where its trim waits on it.
					asio::post( timer->get_executor(), [timer]{ timer->cancel(); } );
			}
			_timers.clear();
		}
	private:
		mutex _mutex;
		vector<wp<asio::steady_timer>> _timers;
		atomic<bool> _stopped;
	};

	//A statement waiting its turn, on its own strand:  the timer ends the wait, and is cancelled there when the turn comes.
	struct SessionPool::Waiter final{
		Waiter( asio::any_io_executor executor, steady_clock::time_point until )ι:Timer{ move(executor), until }, Until{ until }{}
		Ω Wake( sp<Waiter> waiter )ι->void{
			auto executor = waiter->Timer.get_executor();
			asio::post( executor, [waiter=move(waiter)]{ waiter->Timer.cancel(); } );
		}
		asio::steady_timer Timer;
		const steady_clock::time_point Until; //the statement's start plus the pool's Wait, so the order the statements asked in.
		Connection Session; //its turn:  a session that came back,
		bool Place{}; //or the place of one that closed, to open another in.
	};

	AsyncSession::~AsyncSession(){
		if( _connection )
			_pool->Return( move(_connection) );
	}

	//Once a statement has been awaited, the driver stays loaded:  freed with its last data source, it left the executor's
	//io_context services, a reset under way and a trim's timer in the unloaded image.  First, before the statement's strand
	//registers asio's strand service from this image.
	α SessionPool::Pin()ι->void{
		static std::once_flag pinned;
		std::call_once( pinned, []{
			static const char anchor{};
#ifdef _WIN32
			HMODULE module;
			if( !::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&anchor), &module) )
				WARN( "The mysql driver could not be pinned, so unloading it may crash the shutdown:  {}.", ::GetLastError() );
#else
			Dl_info info;
			if( !::dladdr(&anchor, &info) || !::dlopen(info.dli_fname, RTLD_LAZY | RTLD_NODELETE) )
				WARN( "The mysql driver could not be pinned, so unloading it may crash the shutdown." );
#endif
			Execution::AddShutdown( &Trims::Instance() );
		} );
	}

	Ω withoutSchema( mysql::connect_params&& server )ι->mysql::connect_params{
		server.database.clear();
		return move( server );
	}
	SessionPool::SessionPool( mysql::connect_params server, uint max, Duration wait, Duration idle )ι:
		Max{ max },
		Wait{ wait },
		Idle{ idle },
		_server{ withoutSchema(move(server)) }
	{}
	SessionPool::~SessionPool(){
		Reset();
		if( _trimTimer )//its Trim ends, where it would wait for the next session to reach Idle.
			asio::post( _trimTimer->get_executor(), [timer=_trimTimer]{ timer->cancel(); } );
	}

	α SessionPool::Limit()ι->uint{
		constexpr uint none{ std::numeric_limits<uint>::max() };
		return std::min( Max ? Max : none, _serverLimit && steady_clock::now()<_serverLimitUntil ? _serverLimit : none );
	}

	α SessionPool::Reset()ι->void{
		vector<Connection> idle;
		{
			lg _{ _mutex };
			++_generation;
			idle.swap( _idle );
			_open -= idle.size();
		}
	}//closed outside the lock, without a goodbye:  one the server no longer answers would block the caller, at a shutdown its watchdog.

	α SessionPool::Ready( Connection&& connection )ι->void{
		sp<Waiter> waiter;
		bool trim{};
		auto executor = connection->Value.get_executor();
		{
			lg _{ _mutex };
			if( connection->Generation==_generation ){
				if( _waiters.empty() ){
					connection->Idled = steady_clock::now();
					_idle.push_back( move(connection) );
					trim = !std::exchange( _trimming, true );
				}
				else{
					waiter = move( _waiters.front() );
					_waiters.pop_front();
					waiter->Session = move( connection );
				}
			}
		}
		if( waiter )
			Waiter::Wake( move(waiter) );
		else if( connection )//opened before a Reset.
			Gone( move(connection) );
		else if( trim )
			asio::co_spawn( asio::make_strand(move(executor)), Trim(weak_from_this()), asio::detached );
	}

	α SessionPool::Gone( Connection&& connection )ι->void{
		connection = nullptr;
		sp<Waiter> waiter;
		{
			lg _{ _mutex };
			if( _waiters.empty() ){
				--_open;
				return;
			}
			waiter = move( _waiters.front() );
			_waiters.pop_front();
			waiter->Place = true;
		}
		Waiter::Wake( move(waiter) );
	}

	α SessionPool::Trim( wp<SessionPool> weak )ι->asio::awaitable<void>{
		auto timer = ms<asio::steady_timer>( co_await asio::this_coro::executor );
		let running = Trims::Instance().Add( timer );
		for( ;; ){
			auto pool = weak.lock();//not held while it waits:  a pool whose data sources are gone closes its idle sessions as it goes.
			if( !pool )
				co_return;
			vector<Connection> idle;
			bool done{};
			{
				lg _{ pool->_mutex };
				let now = steady_clock::now();
				let first = pool->_idle.begin();
				let last = std::find_if( first, pool->_idle.end(), [&]( let& c ){ return c->Idled+pool->Idle>now; } );
				idle.assign( std::make_move_iterator(first), std::make_move_iterator(last) );
				pool->_idle.erase( first, last );
				pool->_open -= idle.size();
				done = pool->_idle.empty() || !running || Trims::Instance().Stopped();
				if( done ){
					pool->_trimming = false;
					pool->_trimTimer = nullptr;
				}
				else{
					timer->expires_at( pool->_idle.front()->Idled+pool->Idle );
					pool->_trimTimer = timer;
				}
			}
			idle.clear();//closed outside the lock, without a goodbye, as Reset closes them.
			pool = nullptr;
			if( done )
				co_return;
			let [ec] = co_await timer->async_wait( asio::as_tuple(asio::deferred) );
			if( ec ){//the executor is stopping, or the pool has gone.
				if( pool = weak.lock(); pool ){
					lg _{ pool->_mutex };
					pool->_trimming = false;
					pool->_trimTimer = nullptr;
				}
				co_return;
			}
		}
	}

	α SessionPool::ResetSession( sp<SessionPool> pool, Connection connection )ι->asio::awaitable<void>{
		mysql::diagnostics diag;
		let [ec] = co_await connection->Value.async_reset_connection( diag, asio::cancel_after(AnswerTimeout, asio::as_tuple(asio::deferred)) );
		if( ec )
			pool->Gone( move(connection) );
		else
			pool->Ready( move(connection) );
	}

	α SessionPool::Return( Connection&& connection )ι->void{
		if( !Execution::Running() )//nothing can reset it:  the executor has stopped.
			return Gone( move(connection) );
		auto strand = asio::make_strand( connection->Value.get_executor() );//its own:  the reset's timeout is a timer.
		asio::co_spawn( move(strand), ResetSession(shared_from_this(), move(connection)), asio::detached );
	}

	α SessionPool::Take( string schema, SL sl )ε->asio::awaitable<AsyncSession>{
		auto executor = co_await asio::this_coro::executor;
		//A reset puts the session's character set and time zone back to the server's, and leaves it at the last schema used.
		let setup = Ƒ( "set names utf8mb4 collate utf8mb4_general_ci; use `{}`; {}", schema, UtcSession );
		let until = steady_clock::now()+Wait;
		let server = [this]{ return Ƒ( "mysql {}:{}", _server.server_address.hostname(), _server.server_address.port() ); };
		for( ;; ){
			Connection connection;
			sp<Waiter> waiter;
			bool open{}, log{};
			uint limit{}, generation{};
			{
				lg _{ _mutex };
				limit = Limit();
				generation = _generation;
				if( _idle.size() ){
					connection = move( _idle.back() );
					_idle.pop_back();
				}
				else if( _open<limit ){
					++_open;
					open = true;
				}
				else{
					waiter = ms<Waiter>( executor, until );
					//behind those that asked before it:  one that had its turn and lost it goes back to its place.
					_waiters.insert( std::ranges::upper_bound(_waiters, until, {}, []( let& w ){ return w->Until; }), waiter );
					if( let now = steady_clock::now(); now>=_nextLog ){
						_nextLog = now+1min;
						log = true;
					}
				}
			}
			if( waiter ){
				if( log && limit==Max )
					INFO( "All {} sessions are in use, so a statement waits for one.  The server's maxSessions raises the limit.", Max );
				if( log && limit!=Max )
					INFO( "{} refused another connection, so a statement waits for one of the pool's sessions.", server() );
				co_await waiter->Timer.async_wait( asio::as_tuple(asio::deferred) );
				bool timedOut{};
				{
					lg _{ _mutex };
					if( waiter->Session )//whether or not the wait had ended:  the turn is this statement's.
						connection = move( waiter->Session );
					else if( waiter->Place )
						open = true;
					else{
						std::erase( _waiters, waiter );
						timedOut = true;
					}
				}
				if( timedOut )
					throw DBException{ EDbError::Connection, Sql{}, Ƒ("No session came free within {}:  all {} are in use.", Chrono::ToString(Wait), limit), {ELogLevel::Error, _tags}, sl };
			}
			for( ;; ){//a session taken, or a place to open one in.
				if( open ){
					connection = mu<PoolConnection>( *Executor(), generation );
					mysql::diagnostics diag;
					let timeout = std::max( until-steady_clock::now(), AnswerTimeout );
					let [ec] = co_await connection->Value.async_connect( _server, diag, asio::cancel_after(timeout, asio::as_tuple(asio::deferred)) );
					if( ec ){
						bool wait{};
						{
							lg _{ _mutex };
							if( refused(ec) && _open>1 ){//the server's own limit, below Max:  one of the pool's sessions will come free.
								_serverLimit = --_open;
								_serverLimitUntil = steady_clock::now()+ServerLimitHold;
								wait = true;
							}
						}
						if( wait )
							break;
						Gone( move(connection) );
						if( ec==asio::error::operation_aborted )
							throw DBException{ EDbError::Connection, Sql{}, Ƒ("{} did not answer the connect within {}.", server(), Chrono::ToString(duration_cast<milliseconds>(timeout))), {ELogLevel::Error, _tags}, sl };
						throw mysql::error_with_diagnostics{ ec, diag };
					}
				}
				mysql::results r; mysql::diagnostics diag;
				let [ec] = co_await connection->Value.async_execute( setup, r, diag, asio::cancel_after(AnswerTimeout, asio::as_tuple(asio::deferred)) );
				if( !ec )
					co_return AsyncSession{ shared_from_this(), move(connection) };
				if( !open && dropped(ec) ){//nothing of the statement has been sent, so a pooled connection the server or the network dropped costs only another, in its place.
					DBG( "A pooled session had been dropped, so the statement opens another in its place:  {}", ec.message() );
					open = true;
					continue;
				}
				if( dropped(ec) )
					Gone( move(connection) );
				else
					Ready( move(connection) );
				if( ec==asio::error::operation_aborted )
					throw DBException{ EDbError::Connection, Sql{}, Ƒ("{} did not answer a new session's setup within {}.", server(), Chrono::ToString(AnswerTimeout)), {ELogLevel::Error, _tags}, sl };
				throw mysql::error_with_diagnostics{ ec, diag };
			}
		}
	}
}