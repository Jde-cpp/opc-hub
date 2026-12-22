#pragma once
#include <condition_variable>
#include "exports.h"
#include "jde/db/sqlite_api.h"
#include "usings.h"
#include <jde/db/Value.h>
#include <jde/db/IDataSource.h>
#include "SqliteProcs.h"
#include "SqliteSyntax.h"

struct sqlite3;

extern "C" ΓLITE Jde::DB::IDataSource* GetDataSource();

namespace Jde::DB::Sqlite{
	struct SqliteServerMeta; struct SqliteTransaction;
	class SqliteApi;
	struct SqliteDataSource final : IDataSource{
		~SqliteDataSource() override;
		α RequiresSync()ι->bool override{ return _path == ":memory:"; }
		α CompletesInline()Ι->bool override{ return true; } //in-process: Select runs the statement before it returns.
		α Query( Sql&& sql, bool outParams, SRCE )ε->QueryAwait override;

		α ServerMeta()ι->IServerMeta& override;
		α Syntax()ι->const DB::Syntax& override{ return SqliteSyntax::Instance(); }

		α AtSchema( sv schema, SRCE )ε->sp<IDataSource> override; //'main' only; ATTACH could emulate others.  AtCatalog: the base's no-catalogs answer.
		α SchemaNameConfig( SL=SRCE_CUR )ι->string override{ return "main"; }
		α SetConfig( const jobject& config )ε->void override;
		α Disconnect()ε->void override;
		α WithConnection( function<void(sqlite3&)> f, SRCE )ε->void; //f on the connection under _connMutex, so no other statement comes between its own.  f mustn't call back into this data source - the mutex isn't recursive.
		//SqliteTransaction's.
		α BeginTransaction( const SqliteTransaction& transaction, SL sl )ε->void;
		α Execute( const SqliteTransaction& transaction, Sql&& sql, RowΛ& f, SL sl )ε->uint;
		α EndTransaction( const SqliteTransaction& transaction, bool commit, SL sl )ε->void; //rolls back where the commit fails, and does nothing for one that isn't open.
	private:
		α Execute( Sql&& sql, SL sl, Params exeParams )ε->uint override; //C1: the one primitive; IDataSource implements the sync wrappers over it.
		α InsertSeqSyncUInt( DB::InsertClause&& insert, SL sl )ε->uint override;
		α Connection( SL sl )ε->sqlite3&; //lazy open.
		α NewTransaction( SL sl )ε->sp<ITransaction> override;
		α Execute( Sql&& sql, SL sl, Params exeParams, const SqliteTransaction* transaction )ε->uint;
		α ExecuteProc( DB::Sql& sql, SL sl, Params& exeParams )ε->uint; //dispatch to SqliteProcs registry inside a transaction, or a savepoint of the one open.
		α WaitForTransaction( std::unique_lock<std::mutex>& l, str sql, SL sl )ε->void; //until none is open:  a Timeout past _transactionWaitMs.
		struct Close final{ α operator()( sqlite3* db )Ι->void; }; //sqlite3_close_v2, where sqlite3.h is included.
		using DbPtr = up<sqlite3,Close>;

		flat_set<sp<SqliteApi>> _procDlls; //shared with other data sources configured with the same dll - see _dllApis in the .cpp.
		//Single connection, serialized by _connMutex: an in-memory db is per-connection, so a MySql-style
		//session pool would hand each caller its own empty database. For file-backed dbs a pool + WAL is an option.
		DbPtr _db;
		std::mutex _connMutex;
		const SqliteTransaction* _transaction{}; //the open one, under _connMutex.
		std::condition_variable _transactionEnded;
		string _path{ ":memory:" };
		//sqlite defaults to 0 - a concurrent writer makes the next statement fail with SQLITE_BUSY straight away.  Any
		//second connection on the same file (another service, the CLI, a second cluster) hits it; catalog `busyTimeoutMs`
		//overrides, 0 restores sqlite's own behaviour.
		uint32 _busyTimeoutMs{ 5000 };
		uint32 _transactionWaitMs{ 5000 }; //how long a write waits for this data source's open transaction; catalog `transactionWaitMs` overrides.
		up<SqliteServerMeta> _serverMeta;
	};
}