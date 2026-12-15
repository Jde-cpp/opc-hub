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
	constexpr steady_clock::duration ResetTimeout{ 10s }; //a session whose reset has not answered by then is closed.
	constexpr steady_clock::duration ServerLimitHold{ 10s }; //how long a refusal for the server's own limit keeps the pool from asking it for one more.

	//Once a statement has been awaited, the driver stays loaded:  freed with its last data source, it left the executor's
	//io_context services, and a reset under way, in the unloaded image.
	Ω pin()ι->void{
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
		} );
	}

	//The server has no more connections to give:  its limit, or the login's.
	Ω refused( mysql::error_code ec )ι->bool{
		return ec==mysql::common_server_errc::er_con_count_error || ec==mysql::common_server_errc::er_too_many_user_connections;
	}
	//The connection is gone, where a server that still answers has only refused something.
	Ω dropped( mysql::error_code ec )ι->bool{
		return ToDbError( ec )==EDbError::Connection && ec.category()!=mysql::get_common_server_category();
	}

	//A statement waiting its turn, on its own strand:  the timer ends the wait, and is cancelled there when the turn comes.
	struct SessionPool::Waiter final{
		Waiter( asio::any_io_executor executor, steady_clock::time_point until )ι:Timer{ move(executor), until }{}
		Ω Wake( sp<Waiter> waiter )ι->void{
			auto executor = waiter->Timer.get_executor();
			asio::post( executor, [waiter=move(waiter)]{ waiter->Timer.cancel(); } );
		}
		asio::steady_timer Timer;
		Connection Session; //its turn:  a session that came back,
		bool Place{}; //or the place of one that closed, to open another in.
	};

	AsyncSession::~AsyncSession(){
		if( _connection )
			_pool->Return( move(_connection) );
	}

	Ω withoutSchema( mysql::connect_params&& server )ι->mysql::connect_params{
		server.database.clear();
		return move( server );
	}
	SessionPool::SessionPool( mysql::connect_params server, uint max, Duration wait )ι:
		Max{ max },
		Wait{ wait },
		_server{ withoutSchema(move(server)) }
	{}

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
		{
			lg _{ _mutex };
			if( connection->Generation==_generation ){
				if( _waiters.empty() ){
					_idle.push_back( move(connection) );
					return;
				}
				waiter = move( _waiters.front() );
				_waiters.pop_front();
				waiter->Session = move( connection );
			}
		}
		if( !waiter )//opened before a Reset.
			return Gone( move(connection) );
		Waiter::Wake( move(waiter) );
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

	α SessionPool::ResetSession( sp<SessionPool> pool, Connection connection )ι->asio::awaitable<void>{
		mysql::diagnostics diag;
		let [ec] = co_await connection->Value.async_reset_connection( diag, asio::cancel_after(ResetTimeout, asio::as_tuple(asio::deferred)) );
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
		pin();
		auto executor = co_await asio::this_coro::executor;
		//A reset puts the session's character set and time zone back to the server's, and leaves it at the last schema used.
		let setup = Ƒ( "set names utf8mb4 collate utf8mb4_general_ci; {}{}", schema.empty() ? string{} : Ƒ("use `{}`; ", schema), UtcSession );
		let until = steady_clock::now()+Wait;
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
					_waiters.push_back( waiter );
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
					INFO( "mysql {}:{} refused another connection, so a statement waits for one of the pool's sessions.", _server.server_address.hostname(), _server.server_address.port() );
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
			if( open ){
				connection = mu<PoolConnection>( *Executor(), generation );
				mysql::diagnostics diag;
				let [ec] = co_await connection->Value.async_connect( _server, diag, asio::cancel_after(until-steady_clock::now(), asio::as_tuple(asio::deferred)) );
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
						continue;
					Gone( move(connection) );
					if( ec==asio::error::operation_aborted )
						throw DBException{ EDbError::Connection, Sql{}, Ƒ("mysql {}:{} did not answer the connect within {}.", _server.server_address.hostname(), _server.server_address.port(), Chrono::ToString(Wait)), {ELogLevel::Error, _tags}, sl };
					throw mysql::error_with_diagnostics{ ec, diag };
				}
			}
			mysql::results r; mysql::diagnostics diag;
			let [ec] = co_await connection->Value.async_execute( setup, r, diag, asio::as_tuple(asio::deferred) );
			if( !ec )
				co_return AsyncSession{ shared_from_this(), move(connection) };
			if( !dropped(ec) )
				Ready( move(connection) );
			else{
				Gone( move(connection) );
				if( !open ){//nothing of the statement has been sent, so a pooled connection the server dropped costs only another.
					DBG( "A pooled session had been dropped, so the statement takes another:  {}", ec.message() );
					continue;
				}
			}
			throw mysql::error_with_diagnostics{ ec, diag };
		}
	}
}