#include "MySqlQueryAwait.h"
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/post.hpp>
#include <boost/asio/strand.hpp>
#include <jde/db/generators/Functions.h>
#include "field.h"
#include "MySqlException.h"
#include "MySqlPool.h"
#include "MySqlRow.h"
#include "MySqlTransaction.h"
#include "../../../src/DBLog.h"

#define let const auto

namespace Jde::DB::MySql{
	MySqlQueryAwait::MySqlQueryAwait( sp<MySqlDataSource> ds, Sql&& s, bool outParams, SL sl, sp<MySqlTransaction> transaction, bool control )ι:
		TAwait<Result>{ sl },
		_ctx{ Executor() },
		_ds{ ds },
		_outParams{ outParams },
		_sql{ move(s) },
		_transaction{ move(transaction) },
		_control{ control }
	{}

	α MySqlQueryAwait::Main()ε->asio::awaitable<Result>{
		CallText( _sql );
		DB::Log( _sql, _sl );
		if( _control ){
			co_await _transaction->Control( _sql.Text, _sl );
			co_return Result{};
		}
		if( _transaction )
			co_return co_await _transaction->Run( _sql, _outParams, _sl );
		let params = ToFields( _sql, _outParams, _sl );

		auto session = co_await _ds->TakeSession( _sl );
		auto& conn = session.Connection();
		auto stmt = co_await conn.async_prepare_statement( _sql.Text );//not closed:  the session's reset, as it goes back, releases it.
		mysql::results mySqlResult;
		co_await conn.async_execute( stmt.bind(params.begin(), params.end()), mySqlResult );
		auto result = ToResult( mySqlResult, _outParams );
		if( mySqlResult.has_value() ){
			TRACET( ELogTags::Sql, "MySqlQueryAwait::Main: RowsAffected: {} rows: {}.", result.RowsAffected, result.Rows.size() );
		}else
			TRACET( ELogTags::Sql, "MySqlQueryAwait::Main: No rows affected." );
		co_return result;//the statement ran, and nothing after it can fail it:  the session goes back as the frame goes.
	}

	//On a strand of its own:  the wait for a session, and for its connect, has a timer.  The awaiter resumes in a handler of
	//its own, since it may block, and asio keeps what a handler's thread has completed for the handler's end.
	α MySqlQueryAwait::Suspend()ι->void{
		SessionPool::Pin();
		asio::co_spawn(
			asio::make_strand( *_ctx ),
			[this]{ return Main(); },
			[this]( std::exception_ptr e, Result result ){
				asio::post( *_ctx, [this, e, result=move(result)]()mutable{
					if( !e )
						return Resume( move(result) );
					try{
						std::rethrow_exception( e );
					}
					catch( mysql::error_with_diagnostics& e ){
						ResumeExp( MySqlException{move(_sql), move(e), _sl} );
					}
					catch( DBException& e ){//the pool's, which has no statement:  no session came free, or the connect did not answer.
						if( e.Sql.Text.empty() )
							e.Sql = move( _sql );
						ResumeExp( move(e) );
					}
					catch( runtime_error& e ){
						ResumeExp( move(e) );
					}
					catch( ... ){
						ResumeExp( move(*Exception::FromPtr(e, _sl)) );
					}
				} );
			}
		);
	}
}