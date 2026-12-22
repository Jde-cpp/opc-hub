#include "SqliteDataSource.h"
#include "jde/fwk/exceptions/Exception.h"
#include "jde/fwk/process/dll.h"
#include <jde/db/DBException.h>
#include <jde/db/generators/Functions.h>
#include "SqliteException.h"
#include "SqliteProcs.h"
#include "SqliteQueryAwait.h"
#include "SqliteRow.h"
#include "SqliteServerMeta.h"
#include "SqliteTransaction.h"
#include "../../../src/DBLog.h"

#define let const auto

namespace Jde::DB::Sqlite{
	//`p( ?, ? )` -> `p` - the bare form the generators emit; only the mysql and odbc drivers prepend their `call`.  Both
	//the dispatch in ExecuteProc and the error message in InsertSeqSyncUInt spell this, and they have to agree - the second
	//is naming the proc the first failed to find.
	α procName( const DB::Sql& sql )ι->sv{ return Str::RTrim( sv{sql.Text}.substr(0, sql.Text.find('(')) ); }

	//A loaded proc dll. Extends ProcRegistry so the dll registers through us; we record the names it registers and
	//unregister them in the destructor - before _dll unloads - so their ProcΛ std::functions (bodies in the dll)
	//aren't destroyed after dlclose (which would fault during the registry's static teardown at exit).
	class SqliteApi final : public ProcRegistry{
		DllHelper _dll;
		vector<string> _procNames;
	public:
		SqliteApi( const fs::path& path ): _dll{ path }{
			decltype(RegisterProcs)* registerProcs{ _dll["RegisterProcs"] };
			registerProcs( *this );
		}
		~SqliteApi(){ UnregisterProcs( _procNames, this ); } //while _dll is still mapped (destroyed after this body).  `this`: only the entries still ours - see UnregisterProcs.

		α RegisterProc( string name, ProcΛ proc, uint minParams )ι->void override{
			_procNames.push_back( name );
			Sqlite::RegisterProc( move(name), move(proc), minParams, this ); //not ProcRegistry::, which registers anonymously - this dll owns what it registers.
		}
	};

	//One SqliteApi per dll, shared process-wide: the proc registry is global, so two data sources configured with the
	//same dll register the same names - a per-data-source SqliteApi would unregister them when either was destroyed,
	//stripping procs the survivor still dispatches. Weak entries so the dll still unloads with its last data source.
	DllApiCache<SqliteApi> _dllApis;

	SqliteDataSource::~SqliteDataSource()=default;
	α SqliteDataSource::Close::operator()( sqlite3* db )Ι->void{ sqlite3_close_v2( db ); }

	α SqliteDataSource::SetConfig( const jobject& config )ε->void{
		for( auto&& [catalogName, vcatalog] : Json::AsObject(config, "catalogs") ){
			let& catalog = Json::AsObject( vcatalog );
			if( let path = Json::FindSV(catalog, "path") )
				_path = *path; //defaults to ':memory:' when no catalog supplies a path.
			if( let busyMs = Json::FindNumber<uint32>(catalog, "busyTimeoutMs") )
				_busyTimeoutMs = *busyMs;
			if( let waitMs = Json::FindNumber<uint32>(catalog, "transactionWaitMs") )
				_transactionWaitMs = *waitMs;
			for( auto&& [dbSchemaName, dbSchema] : Json::AsObject(catalog, "schemas") ){
				if( dbSchemaName.starts_with('_') ) //internal schema, not a real db schema.
					continue;
				for( auto&& [appSchemaName, vappSchema] : Json::AsObject(dbSchema) ){
					//An explicit null says "this schema has no native procs" (the OpcServer's, since its address space moved
					//to NodeSet2 xml);  the key missing altogether is still the configuration error it always was.
					let jlib = Json::AsObject(vappSchema).if_contains( "dynamicLib" );
					THROW_IFX( !jlib, Exception(SRCE_CUR, {ELogLevel::Critical, ELogTags::App}, "No dynamicLib for {}.{}.{}", catalogName, dbSchemaName, appSchemaName) );
					if( jlib->is_null() )
						continue;
					_procDlls.insert( _dllApis.Get(fs::path{Json::AsSV(*jlib)}) ); //the first Get of a dll loads it and registers its procs.
				}
			}
		}
	}

	α SqliteDataSource::Connection( SL sl )ε->sqlite3&{
		if( !_db ){
			//SQLITE_OPEN_FULLMUTEX (serialized) as a backstop; _connMutex is the real serialization.
			sqlite3* opened{};
			let rc = sqlite3_open_v2( _path.c_str(), &opened, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr );
			//open_v2 allocates a handle even when it fails.  Kept local until configured:  a failed or half-configured connection is
			//closed, not cached - a retry would skip the open and the pragmas.
			DbPtr db{ opened };
			THROW_IFX( rc, SqliteException(sl, rc, Sql{}, "sqlite3_open_v2('{}'): {}", _path, db ? sqlite3_errmsg(db.get()) : sqlite3_errstr(rc)) );
			sqlite3_extended_result_codes( db.get(), 1 ); //ToDbError needs SQLITE_CONSTRAINT_UNIQUE etc; the base SQLITE_CONSTRAINT cannot tell unique from fk/not-null.
			//Without this sqlite's busy handler is absent and a locked db fails the statement immediately; there is no
			//retry on EDbError::Timeout anywhere above, so the caller just sees the error.  Harmless for ':memory:',
			//which no second connection can reach - it is set unconditionally so the two paths cannot drift.
			sqlite3_busy_timeout( db.get(), (int)_busyTimeoutMs );
			//exec succeeds even when fks are compiled out (the pragma no-ops) - read the setting back instead of trusting rc.
			ExecuteStatement( *db, "pragma foreign_keys=on", {}, nullptr, sl );
			THROW_IFSL( ScalarUInt(*db, "pragma foreign_keys", {}, sl).value_or(0)!=1, "Could not enable foreign_keys on '{}' - fks would go unenforced.", _path );
			if( _path!=":memory:" ){
				string mode; //journal_mode=wal reports the resulting mode - stays on the prior journal if wal can't be used (e.g. network fs).
				RowΛ f = [&mode]( Row&& r ){ mode = r.GetString(0); };
				ExecuteStatement( *db, "pragma journal_mode=wal", {}, &f, sl );
				if( mode!="wal" )
					WARN( "('{}') journal_mode=wal not applied - using '{}'.", _path, mode );
			}
			_db = move( db );
		}
		return *_db;
	}

	α SqliteDataSource::Disconnect()ε->void{
		lg l{ _connMutex };
		_db.reset();
	}

	//sqlite auto-rolls-back on SQLITE_FULL/IOERR/NOMEM/INTERRUPT (and some BUSY), and `rollback` is then itself an
	//error - "cannot rollback - no transaction is active" - so get_autocommit is asked first whether the transaction is still
	//there.  Never throws:  the caller has the failure that led here to report.
	Ω rollback( sqlite3& db, sv sql, sv what, SL sl )ι->void{
		if( sqlite3_get_autocommit(&db) )
			return;
		try{
			ExecuteStatement( db, sql, {}, nullptr, sl );
		}
		catch( const std::exception& e ){
			ERR( "rollback after a failed '{}' failed: {}", what, e.what() );
		}
	}
	//A transaction's statement would commit on its own once sqlite had rolled the transaction back, or Disconnect had closed it.
	Ω checkOpen( sqlite3& db, sv sql, SL sl )ε->void{
		if( sqlite3_get_autocommit(&db) )
			throw SqliteException{ sl, SQLITE_ABORT, Sql{string{sql}}, "The transaction is no longer open:  sqlite rolled it back." };
	}
	//Whether any statement of the text writes.  One that doesn't compile answers for those before it:  its run reports it.
	Ω writes( sqlite3& db, sv sql )ι->bool{
		let end{ sql.data()+sql.size() };
		for( const char* p{ sql.data() }; p<end; ){
			sqlite3_stmt* stmt{}; const char* tail{ p };
			if( sqlite3_prepare_v2(&db, p, (int)(end-p), &stmt, &tail)!=SQLITE_OK || tail<=p )
				break;
			let write = stmt && !sqlite3_stmt_readonly( stmt );
			sqlite3_finalize( stmt );
			if( write )
				return true;
			p = tail;
		}
		return false;
	}

	//"call app_instance_insert( ?, ?, ?, ? )" never reaches the server - there is none. Dispatch to the
	//native twin registered in SqliteProcs, wrapped in a transaction so multi-statement procs stay atomic.
	α SqliteDataSource::ExecuteProc( DB::Sql& sql, SL sl, Params& exeParams )ε->uint{
		let name = procName( sql );
		let proc = FindProc( name );
		THROW_IFSL( !proc, "No native proc registered for '{}'.", name );
		//Before `begin immediate`, so there is nothing to roll back: the slice below drops the trailing out placeholder,
		//and with no params at all `end()-1` is a transposed range - std::length_error on libc++, a debug-iterator abort
		//on the MS STL.  Either way it is a logic_error, which every catch( runtime_error& ) in the driver and the awaits
		//lets through.  MySql asserts the same precondition (MySqlDataSource.cpp); this throws it, and SQLITE_MISUSE maps
		//to EDbError::None - a caller fault, 500 - as it does for #40's placeholder-count check.
		if( exeParams.HasOut() && sql.Params.empty() )
			throw SqliteException{ sl, SQLITE_MISUSE, DB::Sql{sql}, "'{}' was called with an out value but no params - the out param is the last placeholder.", name };
		auto& db = Connection( sl );
		let nested = !sqlite3_get_autocommit( &db );//in a transaction, which `begin` refuses.
		ExecuteStatement( db, nested ? "savepoint native_proc" : "begin immediate", {}, nullptr, sl );
		try{
			//MySql passes out params as trailing placeholders; the native proc returns them as a row instead - drop them here.
			vector<Value> params{ sql.Params.begin(), sql.Params.end()-(exeParams.HasOut() ? 1 : 0) };
			let y = (*proc)( db, params, exeParams.Function, sl );
			ExecuteStatement( db, nested ? "release native_proc" : "commit", {}, nullptr, sl );
			return y;
		}
		catch( ... ){
			rollback( db, nested ? "rollback to native_proc; release native_proc" : "rollback", name, sl );
			throw;
		}
	}

	α SqliteDataSource::WaitForTransaction( std::unique_lock<std::mutex>& l, str sql, SL sl )ε->void{
		if( !_transactionEnded.wait_for(l, milliseconds{_transactionWaitMs}, [this]{ return !_transaction; }) )
			throw SqliteException{ sl, SQLITE_BUSY, Sql{sql}, "database is locked:  the open transaction did not end within {} ms.", _transactionWaitMs };
	}

	α SqliteDataSource::NewTransaction( SL )ε->sp<ITransaction>{
		return ms<SqliteTransaction>( static_pointer_cast<SqliteDataSource>(shared_from_this()) );
	}

	α SqliteDataSource::BeginTransaction( const SqliteTransaction& transaction, SL sl )ε->void{
		constexpr sv sql{ "begin immediate" };
		std::unique_lock l{ _connMutex };
		WaitForTransaction( l, string{sql}, sl );
		ExecuteStatement( Connection(sl), sql, {}, nullptr, sl );
		_transaction = &transaction;
	}

	α SqliteDataSource::EndTransaction( const SqliteTransaction& transaction, bool commit, SL sl )ε->void{
		std::exception_ptr failed;
		{
			lg _{ _connMutex };
			if( _transaction!=&transaction )
				return;
			try{
				if( commit ){
					auto& db = Connection( sl );
					checkOpen( db, "commit", sl );
					ExecuteStatement( db, "commit", {}, nullptr, sl );
				}
			}
			catch( ... ){
				failed = std::current_exception();
			}
			if( _db && (!commit || failed) )
				rollback( *_db, "rollback", "transaction", sl );
			_transaction = nullptr;
		}
		_transactionEnded.notify_all();
		if( failed )
			std::rethrow_exception( failed );
	}

	α SqliteDataSource::WithConnection( function<void(sqlite3&)> f, SL sl )ε->void{
		std::unique_lock l{ _connMutex };
		WaitForTransaction( l, {}, sl );
		f( Connection(sl) );
	}

	α SqliteDataSource::Execute( Sql&& sql, SL sl, Params exeParams )ε->uint{
		return Execute( move(sql), sl, exeParams, nullptr );
	}
	α SqliteDataSource::Execute( const SqliteTransaction& transaction, Sql&& sql, RowΛ& f, SL sl )ε->uint{
		return Execute( move(sql), sl, {.Function=&f}, &transaction );
	}
	//A write outside the open transaction waits for its end;  a read doesn't, and sees what it has written (#577).
	α SqliteDataSource::Execute( Sql&& sql, SL sl, Params exeParams, const SqliteTransaction* transaction )ε->uint{
		if( exeParams.Log )
			DB::Log( sql, sl );
		if( sql.IsProc ){
			//The proc path keeps the callback inside the lock on purpose: its RowΛ carries the out-param row and has to
			//run within the transaction, so that a callback which throws still reaches ExecuteProc's rollback.
			std::unique_lock l{ _connMutex };
			if( transaction )
				checkOpen( Connection(sl), sql.Text, sl );
			else
				WaitForTransaction( l, sql.Text, sl );
			return ExecuteProc( sql, sl, exeParams );
		}
		//Rows are collected under the lock and handed to the caller's RowΛ after it is released.  _connMutex is a plain
		//std::mutex and Disconnect() takes it too, so a callback that queried this data source from inside the step loop
		//deadlocked against itself - where the same callback on MySQL simply takes another pooled session, because that
		//driver iterates result.rows() after execute with no lock held.  One virtual owes its callers one contract.
		vector<Row> rows;
		RowΛ collect = [&rows]( Row&& r ){ rows.push_back( move(r) ); };
		uint y;
		{
			std::unique_lock l{ _connMutex };
			if( transaction )
				checkOpen( Connection(sl), sql.Text, sl );
			else if( _transaction && writes(Connection(sl), sql.Text) )
				WaitForTransaction( l, sql.Text, sl );
			auto& db = Connection( sl );//after the wait, in which a Disconnect may have closed it.
			y = ExecuteStatement( db, sql.Text, sql.Params, exeParams.Function ? &collect : nullptr, sl );
			if( exeParams.Sequence )
				y = (uint)sqlite3_last_insert_rowid( &db );
		}
		if( exeParams.Function )
			for( auto& row : rows )
				(*exeParams.Function)( move(row) );
		return y;
	}


	α SqliteDataSource::InsertSeqSyncUInt( DB::InsertClause&& insert, SL sl )ε->uint{
		auto sql = insert.Move();
		//Plain inserts: last_insert_rowid covers it - no out param needed, unlike MySql.
		if( !sql.IsProc )
			return Execute( move(sql), sl, {.Sequence=true} );
		//Proc twins return the sequence as their out row - the native equivalent of the generated mysql proc's OUT
		//param - so capture that rather than last_insert_rowid: a multi-statement twin's *last* insert needn't be the
		//sequence table (app_instance_insert inserts app_hosts first).  Execute's Sequence path can't see it: it
		//returns ExecuteProc's rows-affected before reaching the last_insert_rowid line.
		optional<uint> sequence;
		RowΛ f = [&sequence]( Row&& r ){
			if( !sequence && r.Size() )
				sequence = r.Get<uint>( 0 );
		};
		let name = string{ procName(sql) }; //owned - sql is moved below.
		Execute( move(sql), sl, {.Function=&f} );
		THROW_IFSL( !sequence, "Proc '{}' returned no out row - its twin must emit the sequence column.", name );
		return *sequence;
	}


	α SqliteDataSource::Query( Sql&& sql, bool /*outParams*/, SL sl )ε->QueryAwait{
		return QueryAwait{ mu<SqliteQueryAwait>([ds=shared_from_this()]( Sql&& sql, RowΛ& f, SL sl ){ return ds->Select( move(sql), f, sl ); }, move(sql), sl), sl };
	}

	α SqliteDataSource::AtSchema( sv schema, SL sl )ε->sp<IDataSource>{
		THROW_IFSL( schema!="main", "Sqlite schema '{}' not supported - only 'main'.", schema ); //TODO: ATTACH DATABASE if multiple schemas needed.
		return shared_from_this();
	}

	α SqliteDataSource::ServerMeta()ι->IServerMeta&{
		if( !_serverMeta )
			_serverMeta = mu<SqliteServerMeta>( *this );
		return *_serverMeta;
	}
}
Jde::DB::IDataSource* GetDataSource(){
	return new Jde::DB::Sqlite::SqliteDataSource();
}