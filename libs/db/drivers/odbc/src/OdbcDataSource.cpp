#include "OdbcDataSource.h"
#include <jde/db/DBException.h>
#include "../../../src/DBLog.h"
#include "MsSql/MsSqlSchemaProc.h"
#include "OdbcQueryAwait.h"
#include "OdbcRow.h"
#include "OdbcTransaction.h"
#include "Session.h"
#include "Utilities.h"

#define let const auto
Jde::DB::IDataSource* GetDataSource(){
	return new Jde::DB::Odbc::OdbcDataSource();
}

namespace Jde::DB::Odbc{
	constexpr ELogTags _tags = ELogTags::Sql;
	constexpr uint DefaultMaxSessions{ 32 };
	constexpr Duration DefaultSessionWait{ 1min };
	OdbcDataSource::OdbcDataSource()ι:
		_sessions{ ms<SessionLimit>(DefaultMaxSessions, DefaultSessionWait) }
	{}
	α OdbcDataSource::Disconnect()ε->void{}//holds no connection:  each statement's Session connects and disconnects its own, pooled by the driver manager.
	struct ResultColumns{ vector<up<Binding>> Bindings; uint Unbound; }; //Bindings[Unbound..] are read after each fetch.
	α AllocateBindings( const HandleStatement& statement,  SQLSMALLINT columnCount )ε->ResultColumns;
	α OdbcDataSource::AtCatalog( sv catalog, SL /*sl*/ )ε->sp<IDataSource>{
		string catalogName;
		try{
			catalogName = CatalogName();
		}
		catch( const DBException& e ){//assume can't connect on current schema, unless the server can't be reached or no session came free:  a data source on another catalog would fare no better.
			if( e.Error==EDbError::Connection )
				throw;
		}
		sp<OdbcDataSource> ds;
		if( catalog==catalogName )
			ds = dynamic_pointer_cast<OdbcDataSource>( shared_from_this() );
		else{
			ds = sp<OdbcDataSource>( (OdbcDataSource*)GetDataSource() );
			//Bake Database=<catalog> into a *distinct* connection string so this ds gets its own pool that opens directly on <catalog>.
			//The old shared-string + per-statement `use <catalog>` landed on an arbitrary pooled connection and didn't stick for later statements.
			//SQL Server uses the first occurrence of a duplicated keyword, so prepending wins over any Database= already in _connectionString.
			ds->SetConnectionString( Ƒ("Database={};{}", catalog, _connectionString) );
			ds->_sessions = _sessions;
		}
		return ds;
	}
	Ω info( sv functionName, const HandleStatement& statement, SQLRETURN retCode, Sql& sql, SL sl )ε->void{
		try{
			HandleDiagnosticRecord( functionName, statement, SQL_HANDLE_STMT, retCode, sl );
		}
		catch( DBException& e ){
			e.Sql = move(sql);
			throw;
		}
	}
	Ω moreResults( const HandleStatement& statement, Sql& sql, SL sl )ε->bool{
		let retCode = ::SQLMoreResults( statement );
		if( retCode==SQL_NO_DATA )
			return false;
		if( retCode==SQL_SUCCESS_WITH_INFO )
			info( "SQLMoreResults", statement, retCode, sql, sl );
		else if( retCode!=SQL_SUCCESS )
			ThrowDiagnostic( "SQLMoreResults", statement, retCode, move(sql), sl );
		return true;
	}
	//A failure to take a session names the statement that waited for it.
	Ω takeSession( const sp<SessionLimit>& limit, sv connectionString, Sql& sql, SL sl )ε->Session{
		try{
			return Session{ limit, connectionString, sl };
		}
		catch( DBException& e ){
			e.Sql = move( sql );
			throw;
		}
	}
	α OdbcDataSource::Execute( Sql&& sql, SL sl, Params params )ε->uint{
		//The rows reach the caller's RowΛ after the session is given back, so a callback may run a statement on this server (#44).
		vector<Row> rows;
		RowΛ collect = [&rows]( Row&& r ){ rows.push_back( move(r) ); };
		let f = params.Function;
		if( f )
			params.Function = &collect;
		uint y;
		{
			Session session = takeSession( _sessions, _connectionString, sql, sl );
			y = Execute( session, move(sql), sl, params );
		}
		for( auto& row : rows )
			(*f)( move(row) );
		return y;
	}
	α OdbcDataSource::Execute( Session& session, Sql&& sql, SL sl, Params params )ε->uint{
		HandleStatement statement{ session };
		vector<SQLUSMALLINT> paramStatusArray;
		vector<up<Binding>> parameters; parameters.reserve( sql.Params.size() ); //keepalive
		for( let& param : sql.Params ){
			auto binding = Binding::Create( param );
			void* pData = binding->Data();
			let size = std::max<SQLLEN>(binding->Size(),0);
			let bufferLength = binding->BufferLength();
			let decimals = binding->DecimalDigits();
			let paramType = params.HasOut() && parameters.size()+1==sql.Params.size() ? SQL_PARAM_OUTPUT : SQL_PARAM_INPUT;
			let dbType = binding->DBType();
			let result = ::SQLBindParameter( statement, parameters.size()+1, paramType, binding->CodeType, dbType, size, decimals, pData, bufferLength, &binding->Output );
			THROW_IFX( result < 0, DBException(result, move(sql), HandleDiagnosticRecord("SQLBindParameter", statement, SQL_HANDLE_STMT, result, sl), sl) );
			parameters.push_back( move(binding) );
		}

		if( sql.IsProc )
			sql.Text = Ƒ( "{{ call {} }}", move(sql.Text) );
		if( params.Log )
			DB::Log( sql, sl );
		let retCode = ::SQLExecDirect( statement, (SQLCHAR*)sql.Text.data(), static_cast<SQLINTEGER>(sql.Text.size()) );
		switch( retCode ){
		case SQL_NO_DATA://update with no records effected...
			DBG( "noData={}", sql.Text );
		case SQL_SUCCESS_WITH_INFO:
			info( "SQLExecDirect", statement, retCode, sql, sl );
		case SQL_SUCCESS:
			break;
		case SQL_INVALID_HANDLE:
			throw DBException( retCode, move(sql), "SQL_INVALID_HANDLE" );
		case SQL_ERROR: //the RETCODE (-1) was the exception's code - the native number and SQLSTATE only reached the message.
			ThrowDiagnostic( "SQLExecDirect", statement, retCode, move(sql), sl );
		default:
			throw DBException( retCode, move(sql), "Unknown error" );
		}
		//A proc without `set nocount on` answers a result per statement:  the count is the last statement's, a later
		//statement's error comes only from SQLMoreResults, and the OUT parameter is sent after every result.
		uint rows{};
		bool hasColumns{};
		SQLLEN count{ -1 }; //-1 when unavailable (e.g. selects).
		do{
			SQLSMALLINT columnCount{};
			if( params.Function )
				CALL( statement, SQL_HANDLE_STMT, SQLNumResultCols(statement,&columnCount), "SQLNumResultCols" );
			if( columnCount>0 ){
				hasColumns = true;
				let columns = AllocateBindings( statement, columnCount );
				for( SQLRETURN fetch; (fetch=::SQLFetch(statement))!=SQL_NO_DATA_FOUND; ){
					if( fetch!=SQL_SUCCESS && fetch!=SQL_SUCCESS_WITH_INFO ) //SQL_ERROR/SQL_INVALID_HANDLE: was an infinite loop feeding garbage rows to the callback.
						ThrowDiagnostic( "SQLFetch", statement, fetch, move(sql), sl );
					for( auto i=columns.Unbound; i<columns.Bindings.size(); ++i ){
						if( let rc = columns.Bindings[i]->GetData(statement, (SQLUSMALLINT)(i+1)); rc<0 )
							ThrowDiagnostic( "SQLGetData", statement, rc, move(sql), sl );
					}
					(*params.Function)( ToRow(columns.Bindings) );
					++rows;
				}
				CALL( statement, SQL_HANDLE_STMT, SQLFreeStmt(statement,SQL_UNBIND), "SQLFreeStmt" ); //bindings' buffers go with this scope.
			}
			else{
				SQLLEN statementCount;
				CALL( statement, SQL_HANDLE_STMT, SQLRowCount(statement,&statementCount), "SQLRowCount" );
				if( statementCount>=0 )
					count = statementCount;
			}
		}while( moreResults(statement, sql, sl) );
		if( params.HasOut() && params.Function )
			( *params.Function )( Row{{(*parameters.rbegin())->GetValue()}} );
		return hasColumns ? rows : static_cast<uint>( std::max<SQLLEN>(count, 0) );
	}

	void OdbcDataSource::SetConnectionString( string x )ι{
		_connectionString = Ƒ( "{};APP={}", move(x), Process::AppName() );
		DBG( "connectionString={}", Redacted(_connectionString) );
	}

	//A column longer than this is read in pieces, unbound:  no non-max SQL Server column is, varbinary(8000) showing 16,000 hex digits.
	constexpr SQLLEN maxBound{ 1<<14 };
	α AllocateBindings( const HandleStatement& statement,  SQLSMALLINT columnCount )ε->ResultColumns{
		ResultColumns columns{ .Unbound=(uint)columnCount };
		columns.Bindings.reserve( columnCount );
		for( SQLSMALLINT iCol = 1; iCol <= columnCount; ++iCol ){
			SQLLEN ssType;
			CALL( statement, SQL_HANDLE_STMT, ::SQLColAttribute(statement, iCol, SQL_DESC_CONCISE_TYPE, NULL, 0, NULL, &ssType), "SQLColAttribute::Concise" );

			let wide = ssType==SQL_WCHAR || ssType==SQL_WVARCHAR || ssType==SQL_WLONGVARCHAR;//Unicode: bind SQL_C_WCHAR + decode UTF-16, else non-ANSI comes back as '?'.
			let binary = ssType==SQL_VARBINARY || ssType==SQL_LONGVARBINARY;
			let index = (uint)iCol-1;
			SQLLEN bufferSize = 0;
			up<Binding> binding;
			if( wide || binary || ssType==SQL_CHAR || ssType==SQL_VARCHAR || ssType==SQL_LONGVARCHAR ){
				CALL( statement, SQL_HANDLE_STMT, ::SQLColAttribute(statement, iCol, SQL_DESC_DISPLAY_SIZE, NULL, 0, NULL, &bufferSize), "SQLColAttribute::Display" );//characters, 0 for a (max) type.
				if( ssType==SQL_LONGVARCHAR || ssType==SQL_WLONGVARCHAR || ssType==SQL_LONGVARBINARY || bufferSize==0 || bufferSize>maxBound )
					columns.Unbound = std::min( columns.Unbound, index );
				if( index>=columns.Unbound )
					binding = mu<BindingLong>( (SQLSMALLINT)ssType, wide ? SQL_C_WCHAR : binary ? SQL_C_BINARY : SQL_C_CHAR );
				else if( binary )
					binding = mu<BindingBinary>( ++bufferSize );
				else if( wide ){
					binding = mu<BindingWString>( (SQLSMALLINT)ssType, ++bufferSize );//+1 code unit for the null terminator.
					bufferSize *= (SQLLEN)sizeof(char16_t);//SQLBindCol BufferLength is in BYTES for SQL_C_WCHAR.
				}
				else
					binding = mu<BindingString>( (SQLSMALLINT)ssType, ++bufferSize );
			}
			else
				binding = Binding::GetBinding( (SQLSMALLINT)ssType );
			if( index<columns.Unbound )//SQL Server's driver gets an unbound column only after the bound ones, in order.
				CALL( statement, SQL_HANDLE_STMT, ::SQLBindCol(statement, iCol, (SQLSMALLINT)binding->CodeType, binding->Data(), bufferSize, &binding->Output), "SQLBindCol" );
			columns.Bindings.push_back( move(binding) );
		}
		return columns;
	}


	α OdbcDataSource::ServerMeta()ι->IServerMeta&{
		if( !_schemaProc )
			_schemaProc = mu<MsSql::MsSqlSchemaProc>( *this );
		return *_schemaProc;
	}

	α OdbcDataSource::Select( Sql&& s, RowΛ f, bool outParams, SL sl )ε->uint{
		return Execute( move(s), sl, {.Function=&f, .OutValue=outParams ? EValue::UInt64 : EValue::Null} );
	}



	α OdbcDataSource::SetConfig( const jobject& config )ε->void{
		SetConnectionString( Json::AsString( config, "connectionString") );
		let max = Json::FindNumber<uint>( config, "maxSessions" );
		if( !max && config.contains("maxSessions") )
			WARN( "Ignoring maxSessions {}, not a count of sessions:  using {}.", serialize(config.at("maxSessions")), DefaultMaxSessions );
		let wait = Json::FindDuration( config, "sessionWait" );
		if( !wait && config.contains("sessionWait") )
			WARN( "Ignoring sessionWait {}, not an ISO 8601 duration:  using {}.", serialize(config.at("sessionWait")), Chrono::ToString(DefaultSessionWait) );
		_sessions = ms<SessionLimit>( max.value_or(DefaultMaxSessions), wait.value_or(DefaultSessionWait) );
	}

	α OdbcDataSource::Query( Sql&& sql, bool outParams, SL sl )ε->QueryAwait {
		return QueryAwait{ mu<OdbcQueryAwait>([ds=dynamic_pointer_cast<OdbcDataSource>(shared_from_this()), sql=move(sql), outParams, sl]()mutable{
			Result y;
			y.RowsAffected = ds->Select( move(sql), [&y]( Row&& r ){ y.Rows.push_back( move(r) ); }, outParams, sl );
			return y;
		}, sl), sl };
	}
	α OdbcDataSource::NewTransaction( SL )ε->sp<ITransaction>{
		return ms<OdbcTransaction>( dynamic_pointer_cast<OdbcDataSource>(shared_from_this()) );
	}
	α OdbcDataSource::TakeSession( SL sl )ε->up<Session>{
		return mu<Session>( _sessions, _connectionString, sl );
	}
	α OdbcDataSource::Read( Session& session, Sql&& sql, bool outParams, SL sl )ε->Result{
		Result y;
		RowΛ f = [&y]( Row&& r ){ y.Rows.push_back( move(r) ); };
		y.RowsAffected = Execute( session, move(sql), sl, {.Function=&f, .OutValue=outParams ? EValue::UInt64 : EValue::Null} );
		return y;
	}

	α OdbcDataSource::InsertSeqSyncUInt( InsertClause&& insert, SL sl )ε->uint{
		insert.Add( (uint)0 );
		uint newId;
		RowΛ f = [&newId]( Row&& r ){ newId=r[0].get_number<uint>(); };
		Execute( insert.Move(), sl, {&f,EValue::UInt64} );
		return newId;
	}
}