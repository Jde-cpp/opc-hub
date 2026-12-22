#include "OdbcTransaction.h"
#include <jde/db/DBException.h>
#include "OdbcQueryAwait.h"

#define let const auto

namespace Jde::DB::Odbc{
	constexpr ELogTags _tags{ ELogTags::Sql };

	OdbcTransaction::~OdbcTransaction(){
		if( !_session )
			return;
		try{
			Close( false, SRCE_CUR );
		}
		catch( const std::exception& e ){
			ERR( "The rollback of a transaction let go of failed:  {}", e.what() );
		}
	}
	α OdbcTransaction::Query( Sql&& sql, bool outParams, SL sl )ε->QueryAwait{
		CheckOpen( sl );
		return QueryAwait{ mu<OdbcQueryAwait>([this, self=shared_from_this(), sql=move(sql), outParams, sl]()mutable->Result{
			try{
				return _ds->Read( *_session, move(sql), outParams, sl );
			}
			catch( ... ){
				Fail();
				throw;
			}
		}, sl), sl };
	}
	α OdbcTransaction::Start( SL sl )ι->AnyVoidTask{
		co_await Any( QueryAwait{mu<OdbcQueryAwait>([this, sl]{
			auto session = _ds->TakeSession( sl );
			session->SetAutoCommit( false, sl );
			_session = move( session );
			return Result{};
		}, sl), sl} );
	}
	α OdbcTransaction::End( bool commit, SL sl )ι->AnyVoidTask{
		co_await Any( QueryAwait{mu<OdbcQueryAwait>([this, commit, sl]{
			Close( commit, sl );
			return Result{};
		}, sl), sl} );
	}
	α OdbcTransaction::Close( bool commit, SL sl )ε->void{
		auto session = move( _session );
		std::exception_ptr failed;
		bool ended{};
		let end = [&]( bool commit )ι{
			try{
				session->EndTransaction( commit, sl );
				ended = true;
			}
			catch( const DBException& e ){
				if( !commit )
					ERR( "A transaction could not be rolled back, so its session is let go of with autocommit off:  {}", e.what() );
				if( !failed )
					failed = std::current_exception();
			}
		};
		if( commit )
			end( true );
		if( !ended )
			end( false );//where a trigger has rolled it back, nothing is left to do, and it succeeds.
		//The driver manager pools the connection as it is.  Autocommit on commits an open transaction, so one that didn't
		//end keeps it off, and Session's constructor rolls it back if the pool hands the connection out again.
		if( ended ){
			try{
				session->SetAutoCommit( true, sl );
			}
			catch( const DBException& e ){
				ERR( "Autocommit could not be turned back on:  {}", e.what() );//a commit before it stands, and Session's constructor tries again.
			}
		}
		session = nullptr;
		if( failed && commit )//a rollback fails with its connection, and the server rolls back for it.
			std::rethrow_exception( failed );
	}
}