#include <jde/ql/ops/MutationAwait.h>
#include <jde/db/EnumCache.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/ql/Batch.h>
#include <jde/ql/IQL.h>
#include "AddRemoveAwait.h"
#include "InsertAwait.h"
#include "PurgeAwait.h"
#include "UpdateAwait.h"

#define let const auto
namespace Jde::QL{
	using namespace DB::Names;

	MutationAwait::MutationAwait( MutationQL mutation, QL::Creds creds, sp<IQL> ql, SL sl )ι:
		TAwait<jvalue>{ sl },
		_mutation{ move(mutation) },
		_creds{ move(creds) },
		_ql{ move(ql) }
	{}
	MutationAwait::MutationAwait( MutationQL mutation, QL::Creds creds, sp<IQL> ql, sp<Batch> batch, SL sl )ι:
		TAwait<jvalue>{ sl },
		_mutation{ move(mutation) },
		_creds{ move(creds) },
		_ql{ move(ql) },
		_batch{ move(batch) }
	{}
	MutationAwait::MutationAwait( sp<DB::ITransaction> transaction, MutationQL mutation, QL::Creds creds, SL sl )ι:
		TAwait<jvalue>{ sl },
		_mutation{ move(mutation) },
		_creds{ move(creds) },
		_transaction{ move(transaction) }
	{}

	α MutationAwait::Execute()ι->TAwait<jvalue>::Task{
		try{
			jvalue y;
			up<TAwait<jvalue>> custom;
			if( _batch && _ql ){
				let command = _mutation.CommandName;//a custom mutation's await takes the mutation.
				custom = _ql->BatchMutation( _mutation, _creds, _batch, _sl );
				if( !custom && _ql->CustomMutation(_mutation, _creds, _sl) )
					throw Exception{ _sl, {ELogTags::QL, 0, EHttpStatus::BadRequest}, "'{}' can't be one of a request's several mutations, which land together or not at all:  what it does is outside their transaction.  Send it in a request of its own.", command };
			}
			else if( _ql )
				custom = _ql->CustomMutation( _mutation, _creds, _sl );
			if( custom )
				y = co_await move(*custom);
			else{
				_mutation.CheckVariables( _sl );
				auto table = _mutation.DBTable;
				if( table && table->NoMutation.size() )//whatever the caller's rights.
					throw Exception{ _sl, {ELogTags::QL, 0, EHttpStatus::BadRequest}, "'{}' is refused:  {}", _mutation.CommandName, table->NoMutation };
				if( _batch && table ){
					if( let rights = StockRights(_mutation.Type); rights!=Access::ERights::None )
						table->Authorize( rights, _creds.UserPK(), _sl );//as the op does, here ahead of a connection taken, or waited for.
					co_await _batch->Open( table->Schema->DS(), _sl );
					_transaction = _batch->Transaction();
				}
				using enum EMutationQL;
				//MutationQL leaves DBTable null for system-shaped or empty names ("createStatus", "create"), and the crud ops read
				//through it before they authorize - Table::Authorize dereferences `this`.  Start/Stop/Execute resolve no table and have
				//their own message below, so the guard can not go above the switch.  Mirrors UpdateAwait::await_ready.
				if( let type=_mutation.Type; type!=Start && type!=Stop && type!=Execute )
					THROW_IF( !table, "Table not found for mutation '{}'.", _mutation.ToString() );
				let enumTable = table && (table->IsEnum() || table->IsFlags) ? table : nullptr;//the awaits below take `table`.
				switch( _mutation.Type ){
				case Update:
				case Delete:
				case Restore:
					y = co_await UpdateAwait{ move(table), move(_mutation), _creds.UserPK(), _transaction, _sl };
					break;
				case Add:
				case Remove:
					y = co_await AddRemoveAwait{ move(table), move(_mutation), _creds.UserPK(), _transaction, _sl };
					break;
				case Create:
					y = co_await InsertAwait( move(table), move(_mutation), _creds.UserPK(), false, _transaction, _sl );
					break;
				case Purge:
					y = co_await PurgeAwait{ move(table), move(_mutation), _creds.UserPK(), _transaction, _sl };
					break;
				case Start:
				case Stop:
				case Execute://no table, and nothing stock:  a verb only an IQL's CustomMutation answers (stopApplicationInstance, App::Server).
					throw Exception{ Ƒ("'{}' has no handler:  a start, stop or execute is a custom mutation's.", _mutation.CommandName), {ELogTags::QL}, _sl };
				}
				if( enumTable && _transaction )//after a rollback too:  a read outside may have cached the names uncommitted, sqlite having the one connection.
					_transaction->AfterEnd( [enumTable]{ DB::EnumCache::Clear( *enumTable ); } );
				else if( enumTable )
					DB::EnumCache::Clear( *enumTable );
			}
			Resume( move(y) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}
namespace Jde{
	α QL::CheckCreate( const MutationQL& m, UserPK executer, SL sl )ε->void{
		m.CheckVariables( sl );
		THROW_IFSL( !m.DBTable, "Table not found for mutation '{}'.", m.ToString() );
		InsertAwait{ m.DBTable, m, executer, false, nullptr, sl }.Check();
	}
	α QL::StockRights( EMutationQL type )ι->Access::ERights{
		using enum EMutationQL;
		switch( type ){
		case Create: return Access::ERights::Create;
		case Update: case Add: case Remove: return Access::ERights::Update;
		case Delete: case Restore: return Access::ERights::Delete;
		case Purge: return Access::ERights::Purge;
		default: return Access::ERights::None;
		}
	}
}