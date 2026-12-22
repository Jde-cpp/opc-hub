#include "OdbcTransaction.h"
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
		let attempt = [&failed]( auto&& f )ι{
			try{
				f();
			}
			catch( ... ){
				if( !failed )
					failed = std::current_exception();
			}
		};
		if( commit )
			attempt( [&]{ session->EndTransaction(true, sl); } );
		if( !commit || failed )
			attempt( [&]{ session->EndTransaction(false, sl); } );//where a trigger has rolled it back, nothing is left to do, and it succeeds.
		//The driver manager pools the connection as it is.  One this fails on is dead, which the driver manager doesn't pool.
		try{
			session->SetAutoCommit( true, sl );
		}
		catch( const std::exception& e ){
			WARN( "Autocommit could not be turned back on:  {}", e.what() );//a commit before it stands.
		}
		session = nullptr;
		if( failed && commit )//a rollback fails with its connection, and the server rolls back for it.
			std::rethrow_exception( failed );
	}
}