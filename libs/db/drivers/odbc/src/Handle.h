#pragma once
#include <boost/noncopyable.hpp>
#include <jde/fwk/settings.h>

namespace Jde::DB::Odbc{
	struct FetchAwaitable; struct OdbcDataSource; struct ExecuteAwaitable;

	struct HandleSession : noncopyable{
		HandleSession()ε;
		HandleSession( sv connectionString )ε;
		HandleSession( HandleSession&& rhs )ι:_hConnection{rhs._hConnection}{ rhs._hConnection=nullptr; };
		~HandleSession();
		virtual auto Connect( sv connectionString )ε->void;
		operator HDBC()Ι{ return _hConnection; }
	protected:
		HDBC _hConnection{nullptr};
	};
	struct HandleStatement : noncopyable{
		explicit HandleStatement( HDBC session )ε; //on a session the caller holds, and outlives it.
		~HandleStatement();
		operator SQLHSTMT()Ι{ return _hStatement; }
	private:
		SQLHSTMT _hStatement{nullptr};
	};
}