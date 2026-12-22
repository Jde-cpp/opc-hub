#include "MySqlTransaction.h"
#include "field.h"
#include "MySqlQueryAwait.h"
#include "MySqlRow.h"

#define let const auto

namespace Jde::DB::MySql{
	α MySqlTransaction::Query( Sql&& sql, bool outParams, SL sl )ε->QueryAwait{
		CheckOpen( sl );
		return QueryAwait{ mu<MySqlQueryAwait>(_ds, move(sql), outParams, sl, static_pointer_cast<MySqlTransaction>(shared_from_this())), sl };
	}
	α MySqlTransaction::Run( const Sql& sql, bool outParams, SL sl )ε->asio::awaitable<Result>{
		try{
			let params = ToFields( sql, outParams, sl );
			auto& conn = _session->Connection();
			auto stmt = _statements.find( sql.Text );
			if( stmt==_statements.end() )
				stmt = _statements.emplace( sql.Text, co_await conn.async_prepare_statement(sql.Text) ).first;
			mysql::results result;
			co_await conn.async_execute( stmt->second.bind(params.begin(), params.end()), result );
			co_return ToResult( result, outParams );
		}
		catch( ... ){
			Fail();
			throw;
		}
	}

	α MySqlTransaction::Control( sv sql, SL sl )ε->asio::awaitable<void>{
		if( !_session )
			_session.emplace( co_await _ds->TakeSession(sl) );
		mysql::results result;
		co_await _session->Connection().async_execute( sql, result );//as text:  a `start transaction` can't be prepared.
	}
	α MySqlTransaction::ControlAwait( sv sql, SL sl )ι->QueryAwait{
		return QueryAwait{ mu<MySqlQueryAwait>(_ds, Sql{string{sql}}, false, sl, static_pointer_cast<MySqlTransaction>(shared_from_this()), true), sl };
	}
	α MySqlTransaction::Start( SL sl )ι->AnyVoidTask{
		co_await Any( ControlAwait("start transaction", sl) );
	}
	α MySqlTransaction::End( bool commit, SL sl )ι->AnyVoidTask{
		std::exception_ptr failed;
		try{
			co_await Any( ControlAwait(commit ? "commit" : "rollback", sl) );
		}
		catch( ... ){
			failed = std::current_exception();
		}
		_statements.clear();
		_session.reset();
		if( failed && commit )//a rollback that fails has lost its connection, or its session's reset is the rollback.
			std::rethrow_exception( failed );
	}
}