#pragma once
#include "Exports.h"
#include <jde/db/IDataSource.h>
#include <jde/db/generators/Syntax.h>

extern "C" ΓODBC Jde::DB::IDataSource* GetDataSource();
namespace Jde::DB {
	struct IServerMeta;
	struct Sql;
	namespace MsSql { struct MsSqlSchemaProc; }
}
namespace Jde::DB::Odbc{
	struct Session; struct SessionLimit;
	struct OdbcDataSource : IDataSource{
		OdbcDataSource()ι;
		α Select( Sql&& s, RowΛ f, bool outParams, SRCE )ε->uint;
		α InsertSeqSyncUInt( InsertClause&& insert, SRCE )ε->uint override;
		α Query( Sql&& sql, bool outParams, SRCE )ε->QueryAwait override;

		α Syntax()ι->const DB::Syntax& override{ return Syntax::Instance(); }
		α Disconnect()ε->void override;
		α ServerMeta()ι->IServerMeta& override;
		α AtCatalog( sv catalog, SRCE )ε->sp<IDataSource> override;
		α SetConfig( const jobject& config )ε->void override;
		α SetConnectionString( string x )ι->void;
		α TakeSession( SL sl )ε->up<Session>; //OdbcTransaction's.
		α Read( Session& session, Sql&& sql, bool outParams, SL sl )ε->Result; //a transaction's statement, on its session.
	private:
		α NewTransaction( SL sl )ε->sp<ITransaction> override;
		α Execute( Sql&& sql, SL sl, Params params )ε->uint override; //C1: the one primitive; IDataSource implements the sync wrappers over it.
		α Execute( Session& session, Sql&& sql, SL sl, Params params )ε->uint;
		up<MsSql::MsSqlSchemaProc> _schemaProc;
		string _connectionString;
		sp<SessionLimit> _sessions; //the server's:  shared with the data sources AtCatalog makes.
	};
}