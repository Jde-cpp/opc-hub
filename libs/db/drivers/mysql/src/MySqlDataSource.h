#pragma once
#include "exports.h"
#include "usings.h"
#include <boost/asio/awaitable.hpp>
#include <jde/db/Value.h>
#include <jde/db/IDataSource.h>
#include <jde/db/generators/Syntax.h>
#include "MySqlSyntax.h"

extern "C" ΓMY Jde::DB::IDataSource* GetDataSource();

namespace Jde::DB::MySql{
	struct AsyncSession; struct MySqlServerMeta; struct Session; struct SessionPool;
	struct MySqlDataSource final : IDataSource{
		~MySqlDataSource() override;
		α Query( Sql&& sql, bool outParams, SRCE )ε->QueryAwait override;

		α ServerMeta()ι->IServerMeta& override;
		α Syntax()ι->const DB::Syntax& override{ return MySqlSyntax::Instance(); }

		α AtSchema( sv schema, SRCE )ε->sp<IDataSource> override;
		α SchemaNameConfig( SRCE )ι->string override;
		α SetConfig( const jobject& config )ε->void override;
		α Disconnect()ε->void override;
		α TakeSession( SL sl )ε->asio::awaitable<AsyncSession>; //an awaited statement's, from the server's pool, at this schema.
	private:
		α Execute( Sql&& sql, SL sl, Params exeParams )ε->uint override; //C1: the one primitive; IDataSource implements the sync wrappers over it.
		α NewTransaction( SL sl )ε->sp<ITransaction> override;
		α InsertSeqSyncUInt( DB::InsertClause&& insert, SL sl )ε->uint override;
		α AcquireSession( SL sl )ε->up<Session>; //pooled or fresh connection.
		α ReleaseSession( up<Session>&& session )ι->void;
		up<MySqlServerMeta> _schemaProc;
		mysql::connect_params _cs;
		vector<up<Session>> _idleSessions; mutex _idleSessionsMutex; //the sync statements':  each blocks its caller's thread on a connection with an io_context of its own, where one of the pool's needs an executor thread, which the caller may be.
		sp<SessionPool> _sessions; //the awaited statements', the server's:  shared with the data sources AtSchema makes.
	};
}