#pragma once
#include <jde/db/DBException.h>

namespace Jde::DB::Odbc{
	struct DiagnosticRecord{
		int32 Native{};
		EDbError Error{ EDbError::None };
	};

	α HandleDiagnosticRecord( sv functionName, SQLHANDLE hHandle, SQLSMALLINT hType, RETCODE retCode, SRCE, DiagnosticRecord* pFirst=nullptr )ε->string;
	//The classified throw the statement paths share: the diagnostic queue supplies the message, SQLSTATE and native number, the caller the statement.
	[[noreturn]] α ThrowDiagnostic( sv functionName, SQLHANDLE hHandle, RETCODE retCode, Sql&& sql, SRCE )ε->void;
	//The connection string to log:  the value of PWD, or of any key naming a password or a secret, as <set>.
	α Redacted( sv connectionString )ι->string;
	Ξ Call( SQLHANDLE handle, SQLSMALLINT handleType, auto func, sv functionName, SRCE )ε->void{ //auto, not std::function: no allocation per odbc call.
		if( const RETCODE retCode = func(); retCode!=SQL_SUCCESS ){
			string diagnostics = HandleDiagnosticRecord( functionName, handle, handleType, retCode, sl );
			if( retCode==SQL_ERROR ) //was log-and-continue: callers ran on with uninitialized out-params (ssType/count/columnCount/…). SUCCESS_WITH_INFO(1)/NO_DATA(100) still pass.
				throw DBException{ retCode, Sql{}, Ƒ("{} failed: {}", functionName, diagnostics), sl };
		}
	}
	#define CALL( handle, handleType, function, functionName ) Call( handle, handleType, [&](){ return function; }, functionName )
}