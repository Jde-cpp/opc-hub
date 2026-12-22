//The ODBC driver, which is built for Windows alone, run on Linux:  its own sources compiled against unixODBC's headers,
//and the ODBC API it calls defined here, scripted to answer as SQL Server's driver does.  Nothing links libodbc and no
//server is reached.  Each statement of a proc without `set nocount on` is one result, and the OUT parameter is written
//once SQLMoreResults has passed the last one.  The comments cite reviews/db-review4.md, whose ODBC findings this pins.
#include <sys/resource.h>
#include <thread>
#include <boost/uuid/string_generator.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <gtest/gtest.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/process/execution.h>
#include <jde/tests/Capture.h>
#include <jde/db/DBException.h>
#include "MsSql/MsSqlSchemaProc.h" //complete, for OdbcDataSource's up<MsSqlSchemaProc> to be destroyed here.
#include "OdbcDataSource.h"
#include "Session.h"
#include "Utilities.h"

namespace fake{
	struct Col{ SQLSMALLINT Type{SQL_BIGINT}; SQLLEN Display{20}; };
	using Cell = std::optional<std::string>; //SQL_BIGINT: decimal text; wide: UTF-8 the fake sends as UTF-16; binary: the bytes.
	struct Step{
		SQLRETURN Rc{SQL_SUCCESS}; SQLSMALLINT Columns{}; SQLLEN Count{-1}; std::vector<int64_t> Rows; std::string State; SQLINTEGER Native{};
		std::vector<Col> Cols; std::vector<std::vector<Cell>> Cells;
	};
	struct Script{
		SQLRETURN ExecRc{ SQL_SUCCESS };
		std::vector<Step> Results;
		std::optional<int64_t> Out;
		bool OutAtExec{}; //nocount on, no results: the driver has the whole stream after SQLExecDirect.
	};
	struct Bound{ SQLSMALLINT CType; void* Buffer; SQLLEN Length; SQLLEN* Indicator; };
	Script script;
	size_t current{}, row{};
	void* outBuffer{}; SQLLEN* outIndicator{};
	std::map<SQLUSMALLINT,Bound> bound;
	SQLUSMALLINT lastGot{}; std::map<SQLUSMALLINT,size_t> offsets;
	std::string diagState; SQLINTEGER diagNative{}; bool diagPending{};
	uint moreCalls{}, getDataCalls{}; size_t maxPiece{};
	std::vector<std::pair<std::string,SQLINTEGER>> connectDiags; //db-review4 #12:  SQLDriverConnect fails with these records.
	std::atomic<int> execDelayMs{}; std::atomic<bool> inExec{}, execDone{}; //db-review4 #10:  a statement held in SQLExecDirect.
	struct Stamp{ SQL_TIMESTAMP_STRUCT* Data; SQLSMALLINT Scale; SQLLEN* Indicator; };
	std::vector<Stamp> stamps; std::vector<SQLUINTEGER> fractions; //timestamp parameters, and the fractions SQLExecDirect took.
	std::vector<std::pair<SQLULEN,std::string>> strings; //input char parameters:  column size and value.
	std::vector<std::string> params; //input varbinary parameters, as SQL Server stores them in a uniqueidentifier:  byte for byte.
	std::mutex connections; std::set<SQLHDBC> connected; size_t peakConnected{}, refused{}; //#733:  the sessions the server holds.
	size_t serverLimit{}; //its connection limit, 0 for none.
	std::vector<std::string> transactionCalls; std::string failTransaction; //#577:  a session's connect, disconnect, autocommit and SQLEndTran calls and its statements, and the one that fails.
	std::atomic<bool> autoCommit{ true }; //the one pooled connection's, which outlives a disconnect.
	SQLRETURN transactionCall( std::string call );

	void writeOut(){
		if( outBuffer && script.Out ){
			*(int64_t*)outBuffer = *script.Out;
			if( outIndicator ) *outIndicator = 8;
		}
	}
	void setDiag( const std::string& state, SQLINTEGER native ){ diagState=state; diagNative=native; diagPending=!state.empty(); }
	void setDiag( const Step& r ){ setDiag( r.State, r.Native ); }
	void reset( Script s ){
		for( auto& step : s.Results ){
			if( step.Cols.empty() && step.Columns ){
				step.Cols = { Col{} };
				for( auto v : step.Rows ) step.Cells.push_back( {std::to_string(v)} );
			}
			step.Columns = (SQLSMALLINT)step.Cols.size();
		}
		peakConnected=refused=serverLimit=0; transactionCalls.clear(); failTransaction.clear(); autoCommit=true;
		script=std::move(s); current=row=0; outBuffer=nullptr; outIndicator=nullptr; diagPending=false; moreCalls=getDataCalls=0; maxPiece=0; inExec=execDone=false; connectDiags.clear(); params.clear(); strings.clear(); stamps.clear(); fractions.clear();
		bound.clear(); lastGot=0; offsets.clear();
	}
	std::string utf16( const std::string& u8 ){ //as bytes, little endian
		std::u16string w;
		for( size_t i=0; i<u8.size(); ){
			char32_t c = (unsigned char)u8[i];
			uint n = c<0x80 ? 0 : c<0xE0 ? 1 : c<0xF0 ? 2 : 3;
			if( n ) c &= (0x3F>>n);
			for( uint j=1; j<=n; ++j ) c = (c<<6) | ((unsigned char)u8[i+j] & 0x3F);
			i += n+1;
			if( c>=0x10000 ){ c-=0x10000; w += (char16_t)(0xD800+(c>>10)); w += (char16_t)(0xDC00+(c&0x3FF)); }
			else w += (char16_t)c;
		}
		return std::string{ (const char*)w.data(), w.size()*2 };
	}
	std::string bytes( SQLSMALLINT cType, const std::string& v ){ return cType==SQL_C_WCHAR ? utf16(v) : v; }
	//uniqueidentifier to SQL_C_GUID:  its 16 stored bytes, Data1-3 little-endian, as cast(0x00112233... as uniqueidentifier) shows 33221100-....
	void guid( const std::string& v, void* p ){
		const auto b = (const unsigned char*)v.data(); auto& g = *(SQLGUID*)p;
		g.Data1 = b[0] | b[1]<<8 | b[2]<<16 | (uint32_t)b[3]<<24;
		g.Data2 = (uint16_t)(b[4] | b[5]<<8);
		g.Data3 = (uint16_t)(b[6] | b[7]<<8);
		memcpy( g.Data4, b+8, 8 );
	}
	//An approximate number:  the column holds a real at single precision, a float at double;  the driver converts to the bound C type.
	bool number( SQLUSMALLINT column, SQLSMALLINT cType, const std::string& v, void* p, SQLLEN* ind ){
		const auto type = script.Results[current].Cols[column-1].Type;
		if( type!=SQL_REAL && type!=SQL_FLOAT && type!=SQL_DOUBLE ) return false;
		const double stored = type==SQL_REAL ? (double)std::stof( v ) : std::stod( v );
		if( cType==SQL_C_FLOAT ){ *(float*)p = (float)stored; *ind=4; }
		else{ *(double*)p = stored; *ind=8; }
		return true;
	}
	SQLRETURN transactionCall( std::string call ){
		transactionCalls.push_back( call );
		if( call!=failTransaction ) return SQL_SUCCESS;
		setDiag( "08S01", 10054 );
		return SQL_ERROR;
	}
	SQLLEN terminator( SQLSMALLINT cType ){ return cType==SQL_C_CHAR ? 1 : cType==SQL_C_WCHAR ? 2 : 0; }
	const Cell& cell( SQLUSMALLINT column ){ return script.Results[current].Cells[row-1][column-1]; }
}
using namespace fake;
extern "C"{
	SQLRETURN SQLAllocHandle( SQLSMALLINT type, SQLHANDLE, SQLHANDLE* out ){ static int h; *out = type==SQL_HANDLE_DBC ? (SQLHANDLE)new int{} : &h; return SQL_SUCCESS; }
	SQLRETURN SQLSetEnvAttr( SQLHENV, SQLINTEGER, SQLPOINTER, SQLINTEGER ){ return SQL_SUCCESS; }
	SQLRETURN SQLDriverConnect( SQLHDBC dbc, SQLHWND, SQLCHAR*, SQLSMALLINT, SQLCHAR* out, SQLSMALLINT, SQLSMALLINT* outLen, SQLUSMALLINT ){
		if( connectDiags.size() ) return SQL_ERROR;
		{
			std::lock_guard _{ connections };
			if( serverLimit && connected.size()>=serverLimit ){ ++refused; return SQL_ERROR; }
			connected.insert( dbc ); peakConnected = std::max( peakConnected, connected.size() );
		}
		strcpy( (char*)out, "DSN=fake" ); *outLen=8; return SQL_SUCCESS; }
	SQLRETURN SQLSetConnectAttr( SQLHDBC, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER ){
		if( attribute!=SQL_ATTR_AUTOCOMMIT ) return SQL_ERROR;
		const bool on = (SQLULEN)value==SQL_AUTOCOMMIT_ON;
		const auto rc = transactionCall( on ? "autocommit on" : "autocommit off" );
		if( rc==SQL_SUCCESS ) autoCommit = on;
		return rc;
	}
	SQLRETURN SQLGetConnectAttr( SQLHDBC, SQLINTEGER attribute, SQLPOINTER value, SQLINTEGER, SQLINTEGER* ){
		if( attribute!=SQL_ATTR_AUTOCOMMIT ) return SQL_ERROR;
		*(SQLUINTEGER*)value = autoCommit ? SQL_AUTOCOMMIT_ON : SQL_AUTOCOMMIT_OFF;
		return SQL_SUCCESS;
	}
	SQLRETURN SQLEndTran( SQLSMALLINT type, SQLHANDLE, SQLSMALLINT completion ){
		return type==SQL_HANDLE_DBC ? transactionCall( completion==SQL_COMMIT ? "commit" : "rollback" ) : SQL_ERROR;
	}
	SQLRETURN SQLDisconnect( SQLHDBC dbc ){ std::lock_guard _{ connections }; transactionCalls.push_back( "disconnect" ); connected.erase( dbc ); return SQL_SUCCESS; }
	SQLRETURN SQLFreeHandle( SQLSMALLINT type, SQLHANDLE h ){ if( type==SQL_HANDLE_DBC ) delete (int*)h; return SQL_SUCCESS; }
	SQLRETURN SQLFreeStmt( SQLHSTMT, SQLUSMALLINT option ){ if( option==SQL_UNBIND ) bound.clear(); return SQL_SUCCESS; }
	SQLRETURN SQLBindParameter( SQLHSTMT, SQLUSMALLINT, SQLSMALLINT io, SQLSMALLINT cType, SQLSMALLINT, SQLULEN columnSize, SQLSMALLINT scale, SQLPOINTER p, SQLLEN, SQLLEN* ind ){
		if( io==SQL_PARAM_OUTPUT ){ outBuffer=p; outIndicator=ind; *(int64_t*)p=0; }
		else if( cType==SQL_C_CHAR ){//SQL Server's drivers, as reported:  a varchar past 8,000 is 0, SQL_SS_LENGTH_UNLIMITED.
			if( columnSize>8'000 ){ setDiag( "HY104", 0 ); return SQL_ERROR; }
			strings.emplace_back( columnSize, *ind>0 ? std::string{(const char*)p, (size_t)*ind} : std::string{} );
		}
		else if( cType==SQL_C_BINARY && *ind>0 ) params.push_back( std::string{(const char*)p, (size_t)*ind} );
		else if( cType==SQL_C_TIMESTAMP || cType==SQL_C_TYPE_TIMESTAMP ) stamps.push_back( Stamp{(SQL_TIMESTAMP_STRUCT*)p, scale, ind} );
		return SQL_SUCCESS;
	}
	SQLRETURN SQLExecDirect( SQLHSTMT, SQLCHAR* text, SQLINTEGER length ){
		inExec = true;
		{ std::lock_guard _{ connections }; transactionCalls.emplace_back( (const char*)text, (size_t)length ); }
		if( execDelayMs ) std::this_thread::sleep_for( std::chrono::milliseconds{execDelayMs.load()} );
		execDone = true;
		for( const auto& stamp : stamps ){//SQL Server's driver:  a fraction finer than the bound scale is refused, not rounded.
			if( *stamp.Indicator==SQL_NULL_DATA ) continue;
			SQLUINTEGER unit{ 1 }; for( auto i=stamp.Scale; i<9; ++i ) unit *= 10;
			if( stamp.Data->fraction%unit ){ setDiag( "22008", 0 ); return SQL_ERROR; }
			fractions.push_back( stamp.Data->fraction );
		}
		if( script.OutAtExec ) writeOut();
		if( script.ExecRc==SQL_ERROR && script.Results.size() ) setDiag( script.Results[0] );
		return script.ExecRc;
	}
	SQLRETURN SQLNumResultCols( SQLHSTMT, SQLSMALLINT* n ){ *n = current<script.Results.size() ? script.Results[current].Columns : 0; return SQL_SUCCESS; }
	SQLRETURN SQLRowCount( SQLHSTMT, SQLLEN* n ){ *n = current<script.Results.size() ? script.Results[current].Count : -1; return SQL_SUCCESS; }
	SQLRETURN SQLMoreResults( SQLHSTMT ){
		++moreCalls;
		if( ++current>=script.Results.size() ){ writeOut(); return SQL_NO_DATA; }
		row = 0;
		const auto& r = script.Results[current];
		setDiag( r );
		return r.Rc;
	}
	SQLRETURN SQLColAttribute( SQLHSTMT, SQLUSMALLINT column, SQLUSMALLINT field, SQLPOINTER, SQLSMALLINT, SQLSMALLINT*, SQLLEN* numeric ){
		const auto& c = script.Results[current].Cols[column-1];
		*numeric = field==SQL_DESC_CONCISE_TYPE ? c.Type : c.Display;
		return SQL_SUCCESS;
	}
	SQLRETURN SQLBindCol( SQLHSTMT, SQLUSMALLINT column, SQLSMALLINT cType, SQLPOINTER p, SQLLEN length, SQLLEN* ind ){ bound[column] = Bound{ cType, p, length, ind }; return SQL_SUCCESS; }
	SQLRETURN SQLFetch( SQLHSTMT ){
		const auto& cells = script.Results[current].Cells;
		if( row>=cells.size() ) return SQL_NO_DATA;
		++row; lastGot=0; offsets.clear();
		for( auto& [column, b] : bound ){
			const auto& v = cell( column );
			if( !v ){ *b.Indicator=SQL_NULL_DATA; continue; }
			if( b.CType==SQL_C_SBIGINT ){ *(int64_t*)b.Buffer = std::stoll(*v); *b.Indicator=8; continue; }
			if( b.CType==SQL_C_GUID ){ guid( *v, b.Buffer ); *b.Indicator=16; continue; }
			if( number(column, b.CType, *v, b.Buffer, b.Indicator) ) continue;
			const auto data = bytes( b.CType, *v );
			const auto n = std::min<SQLLEN>( (SQLLEN)data.size(), b.Length-terminator(b.CType) );
			memcpy( b.Buffer, data.data(), n ); memset( (char*)b.Buffer+n, 0, terminator(b.CType) );
			*b.Indicator = (SQLLEN)data.size();
		}
		return SQL_SUCCESS;
	}
	//SQL Server's rule:  an unbound column only after every bound one, and in increasing order.
	SQLRETURN SQLGetData( SQLHSTMT, SQLUSMALLINT column, SQLSMALLINT cType, SQLPOINTER p, SQLLEN length, SQLLEN* ind ){
		++getDataCalls;
		if( (bound.size() && column<=bound.rbegin()->first) || column<lastGot ){ setDiag( "07009", 0 ); return SQL_ERROR; }
		lastGot = column;
		const auto& v = cell( column );
		if( !v ){ *ind=SQL_NULL_DATA; return SQL_SUCCESS; }
		if( cType==SQL_C_SBIGINT ){ *(int64_t*)p = std::stoll(*v); *ind=8; return SQL_SUCCESS; }
		if( cType==SQL_C_GUID ){ guid( *v, p ); *ind=16; return SQL_SUCCESS; }
		if( number(column, cType, *v, p, ind) ) return SQL_SUCCESS;
		const auto data = bytes( cType, *v );
		auto& offset = offsets[column];
		if( offset && offset>=data.size() ) return SQL_NO_DATA;
		const auto available = (SQLLEN)(data.size()-offset);
		const auto n = std::min<SQLLEN>( available, length-terminator(cType) );
		maxPiece = std::max<size_t>( maxPiece, length );
		memcpy( p, data.data()+offset, n ); memset( (char*)p+n, 0, terminator(cType) );
		*ind = available; offset += n ? n : 1;
		if( n<available ){ setDiag( "01004", 0 ); return SQL_SUCCESS_WITH_INFO; }
		return SQL_SUCCESS;
	}
	SQLRETURN SQLGetDiagRec( SQLSMALLINT, SQLHANDLE, SQLSMALLINT rec, SQLCHAR* state, SQLINTEGER* native, SQLCHAR* msg, SQLSMALLINT, SQLSMALLINT* len ){
		if( connectDiags.size() ){
			if( rec>(SQLSMALLINT)connectDiags.size() ) return SQL_NO_DATA;
			memcpy( state, connectDiags[rec-1].first.c_str(), 6 );
			*native = connectDiags[rec-1].second;
			strcpy( (char*)msg, "connect" ); *len=7;
			return SQL_SUCCESS;
		}
		if( rec!=1 || !diagPending ) return SQL_NO_DATA;
		memcpy( state, diagState.c_str(), 6 );
		*native = diagNative;
		strcpy( (char*)msg, "scripted" ); *len=8;
		diagPending = false;
		return SQL_SUCCESS;
	}
}

namespace Jde{
	α Process::ProductName()ι->sv{ return "Tests.DB.Odbc.Fake"; }
}
namespace Jde::DB::Odbc{
	Ω ds()->sp<IDataSource>{ auto y = ms<OdbcDataSource>(); y->SetConnectionString( "DSN=fake" ); return y; }
	Ω purge()->Sql{ return Sql{ "access_group_purge(?)", {Value{(uint)7}}, true }; }
	Ω count( SQLLEN n, SQLRETURN rc=SQL_SUCCESS )->Step{ return Step{ .Rc=rc, .Count=n }; }

	//access_group_purge for a group with no acl row:  delete acl 0, delete members 0, delete the identity 1.
	TEST( FakeOdbc, PurgeAnswersTheLastStatementsCount ){
		reset( {.Results={ count(0), count(0), count(1) }} );
		EXPECT_EQ( ds()->ExecuteSync(purge()), 1u );
	}
	//The same, with SQLExecDirect reporting the first statement's 0 rows as SQL_NO_DATA.
	TEST( FakeOdbc, PurgeAfterNoDataAnswersTheLastStatementsCount ){
		reset( {.ExecRc=SQL_NO_DATA, .Results={ count(0), count(0), count(1) }} );
		EXPECT_EQ( ds()->ExecuteSync(purge()), 1u );
	}
	//A gateway purge's transaction:  commit sends no count, so the last count is the purged row's.
	TEST( FakeOdbc, PurgeOfNothingAnswersZero ){
		reset( {.Results={ count(3), count(0) }} );
		EXPECT_EQ( ds()->ExecuteSync(purge()), 0u );
	}
	TEST( FakeOdbc, ALaterStatementsErrorThrows ){
		reset( {.Results={ count(2), Step{.Rc=SQL_ERROR, .State="40001", .Native=1205} }} );
		try{
			ds()->ExecuteSync( purge() );
			ADD_FAILURE() << "no throw";
		}
		catch( const DBException& e ){
			EXPECT_EQ( e.Error, EDbError::Deadlock );
		}
	}
	TEST( FakeOdbc, InfoFromALaterStatementIsNotAnError ){
		reset( {.Results={ count(0), Step{.Rc=SQL_SUCCESS_WITH_INFO, .Count=1, .State="01000", .Native=50001} }} );
		EXPECT_EQ( ds()->ExecuteSync(purge()), 1u );
	}
	//An insert proc whose statements report counts:  the OUT parameter arrives after them.
	TEST( FakeOdbc, OutParameterAfterEveryResult ){
		reset( {.Results={ count(1), count(1) }, .Out=42} );
		const auto v = ds()->ExecuteScalerSync( Sql{"p(?,?)", {Value{(uint)1}, Value{(uint)0}}, true}, EValue::UInt64 );
		EXPECT_EQ( v.get_int(), 42 );
	}
	//set nocount on, as the insert procs do:  already worked.
	TEST( FakeOdbc, OutParameterWithNoCount ){
		reset( {.Results={ count(-1) }, .Out=42, .OutAtExec=true} );
		const auto v = ds()->ExecuteScalerSync( Sql{"p(?,?)", {Value{(uint)1}, Value{(uint)0}}, true}, EValue::UInt64 );
		EXPECT_EQ( v.get_int(), 42 );
	}
	TEST( FakeOdbc, RowsAfterACount ){
		reset( {.Results={ count(1), Step{.Columns=1, .Rows={7,8}} }} );
		const auto rows = ds()->Select( Sql{"p(?)", {Value{(uint)1}}, true} );
		ASSERT_EQ( rows.size(), 2u );
		EXPECT_EQ( rows[1][0].get_int(), 8 );
	}
	TEST( FakeOdbc, SelectCountsItsRows ){
		reset( {.Results={ Step{.Columns=1, .Rows={7}}, count(3) }} );
		vector<Row> rows;
		RowΛ f = [&rows]( Row&& r ){ rows.push_back( move(r) ); };
		EXPECT_EQ( ds()->Select(Sql{"select 7"}, f), 1u );
		EXPECT_EQ( rows.size(), 1u );
	}
	//db-review4 #5:  long columns.
	Ω select( std::vector<Col> cols, std::vector<std::vector<Cell>> cells )->vector<Row>{
		reset( {.Results={ Step{.Cols=move(cols), .Cells=move(cells)} }} );
		return ds()->Select( Sql{"select"} );
	}
	TEST( FakeOdbc, TextReadsWhole ){
		const string v = string( 200'000, 'x' )+"end";
		const auto rows = select( {{SQL_LONGVARCHAR, 2147483647}}, {{v}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( rows[0][0].get_string(), v );
		EXPECT_LE( maxPiece, 1u<<16 );
	}
	TEST( FakeOdbc, VarcharMaxReadsWhole ){
		const auto rows = select( {{SQL_VARCHAR, 0}}, {{"hello"}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( rows[0][0].get_string(), "hello" );
	}
	//A surrogate pair split by the first piece's end:  the 32,767th and 32,768th code units.
	TEST( FakeOdbc, NvarcharMaxReadsAcrossPieces ){
		const string v = string( 32'766, 'a' )+"\xF0\x9D\x84\x9E"+"h\xC3\xA9llo \xE2\x82\xAC"+string( 70'000, 'b' );
		const auto rows = select( {{SQL_WVARCHAR, 0}}, {{v}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( rows[0][0].get_string(), v );
	}
	TEST( FakeOdbc, NtextNullThenValue ){
		const auto rows = select( {{SQL_WLONGVARCHAR, 1073741823}}, {{Cell{}}, {"b"}} );
		ASSERT_EQ( rows.size(), 2u );
		EXPECT_EQ( rows[0][0].Type(), EValue::Null );
		EXPECT_EQ( rows[1][0].get_string(), "b" );
	}
	TEST( FakeOdbc, EmptyText ){
		const auto rows = select( {{SQL_LONGVARCHAR, 2147483647}}, {{""}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( rows[0][0].Type(), EValue::String );
		EXPECT_EQ( rows[0][0].get_string(), "" );
	}
	TEST( FakeOdbc, VarbinaryMaxReadsWhole ){
		string v( 70'000, '\0' ); for( uint i=0; i<v.size(); ++i ) v[i]=(char)(i*7);
		const auto rows = select( {{SQL_VARBINARY, 0}}, {{v}} );
		ASSERT_EQ( rows.size(), 1u );
		const auto& b = rows[0][0].get_bytes();
		EXPECT_EQ( string((const char*)b.data(), b.size()), v );
	}
	TEST( FakeOdbc, ImageReads ){
		const auto rows = select( {{SQL_LONGVARBINARY, 2147483647}}, {{string{"\x01\x02\x00\x03", 4}}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( rows[0][0].get_bytes().size(), 4u );
	}
	//Bound columns first; from the long one on, every column is read after the fetch, in order.
	TEST( FakeOdbc, ColumnsAfterALongColumn ){
		const auto rows = select( {{SQL_BIGINT,20}, {SQL_VARCHAR,10}, {SQL_LONGVARCHAR,2147483647}, {SQL_BIGINT,20}, {SQL_VARCHAR,10}},
			{ {"1","ab","long one","2","cd"}, {"3",Cell{},"x","4","e"} } );
		ASSERT_EQ( rows.size(), 2u );
		EXPECT_EQ( rows[0][0].get_int(), 1 ); EXPECT_EQ( rows[0][1].get_string(), "ab" ); EXPECT_EQ( rows[0][2].get_string(), "long one" );
		EXPECT_EQ( rows[0][3].get_int(), 2 ); EXPECT_EQ( rows[0][4].get_string(), "cd" );
		EXPECT_EQ( rows[1][0].get_int(), 3 ); EXPECT_EQ( rows[1][1].Type(), EValue::Null ); EXPECT_EQ( rows[1][2].get_string(), "x" );
		EXPECT_EQ( rows[1][3].get_int(), 4 ); EXPECT_EQ( rows[1][4].get_string(), "e" );
	}
	//No long column:  all bound, as before.
	TEST( FakeOdbc, ShortColumnsStayBound ){
		const auto rows = select( {{SQL_VARCHAR,10}, {SQL_WVARCHAR,10}}, {{"abc","d\xC3\xA9"}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( rows[0][0].get_string(), "abc" );
		EXPECT_EQ( rows[0][1].get_string(), "d\xC3\xA9" );
		EXPECT_EQ( getDataCalls, 0u );
	}
	//db-review4 #6:  a uuid is written as varbinary, and a uniqueidentifier keeps those bytes.
	const string text{ "00112233-4455-6677-8899-aabbccddeeff" };
	Ω stored()->string{
		reset( {.Results={ count(1) }} );
		ds()->ExecuteSync( Sql{"insert into hist_groups(guid) values(?)", {Value{boost::uuids::string_generator{}(text)}}} );
		EXPECT_EQ( params.size(), 1u );
		return params.size() ? params[0] : string{};
	}
	TEST( FakeOdbc, GuidReadsBackAsWritten ){
		const auto bytes = stored();
		const auto rows = select( {{SQL_GUID,36}}, {{bytes}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( boost::uuids::to_string(rows[0][0].get_guid()), text );
	}
	//A filter by the text a client read:  its parameter's bytes are the stored ones.
	TEST( FakeOdbc, GuidFilterMatchesWhatWasRead ){
		const auto bytes = stored();
		const auto read = boost::uuids::to_string( select({{SQL_GUID,36}}, {{bytes}})[0][0].get_guid() );
		reset( {.Results={ count(0) }} );
		ds()->ExecuteSync( Sql{"select 1 from hist_groups where guid=?", {Value{boost::uuids::string_generator{}(read)}}} );
		ASSERT_EQ( params.size(), 1u );
		EXPECT_EQ( params[0], bytes );
	}
	TEST( FakeOdbc, GuidNull ){
		const auto bytes = stored();
		const auto rows = select( {{SQL_GUID,36}}, {{bytes}, {Cell{}}} );
		ASSERT_EQ( rows.size(), 2u );
		EXPECT_EQ( rows[1][0].Type(), EValue::Null );
	}
	//After a long column, read by SQLGetData.
	TEST( FakeOdbc, GuidAfterALongColumn ){
		const auto bytes = stored();
		const auto rows = select( {{SQL_LONGVARCHAR,2147483647}, {SQL_GUID,36}}, {{"t", bytes}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( boost::uuids::to_string(rows[0][1].get_guid()), text );
	}
	//db-review4 #7:  a DateTime parameter, bound at 3 decimal digits.
	const DBTimePoint noon{ std::chrono::sys_days{std::chrono::year{2026}/12/11} + std::chrono::hours{12} };
	Ω insert( DBTimePoint t )->SQLUINTEGER{
		reset( {.Results={ count(1) }} );
		ds()->ExecuteSync( Sql{"insert into flow_versions(deployed) values(?)", {Value{t}}} );
		EXPECT_EQ( fractions.size(), 1u );
		return fractions.size() ? fractions[0] : 1;
	}
	TEST( FakeOdbc, ClockTimeIsCutToMilliseconds ){
		EXPECT_EQ( insert(noon+std::chrono::microseconds{123'456}), 123'000'000u );
		EXPECT_EQ( insert(noon+std::chrono::microseconds{999'999}), 999'000'000u );
	}
	TEST( FakeOdbc, MillisecondsAndSecondsPass ){
		EXPECT_EQ( insert(noon+std::chrono::milliseconds{7}), 7'000'000u );
		EXPECT_EQ( insert(noon), 0u );
	}
	//db-review4 #8:  a string parameter's column size.
	Ω bindString( const string& value )->SQLULEN{
		reset( {.Results={ count(1) }} );
		ds()->ExecuteSync( Sql{"insert into flow_versions(graph) values(?)", {Value{value}}} );
		EXPECT_EQ( strings.size(), 1u );
		if( strings.empty() ) return 1;
		EXPECT_EQ( strings[0].second, value );
		return strings[0].first;
	}
	TEST( FakeOdbc, LongStringBindsAsMax ){
		EXPECT_EQ( bindString(string(8'001, 'g')), 0u );
		EXPECT_EQ( bindString(string(200'000, 'g')), 0u );
	}
	TEST( FakeOdbc, StringUpTo8000KeepsItsLength ){
		EXPECT_EQ( bindString(string(8'000, 'g')), 8'000u );
		EXPECT_EQ( bindString("abc"), 3u );
	}
	//db-review4 #9:  SQL Server's float is SQL_FLOAT, 8 bytes;  real is SQL_REAL, 4.
	TEST( FakeOdbc, FloatReadsAtDoublePrecision ){
		const auto rows = select( {{SQL_FLOAT,24}}, {{"12.7"}, {"0.1"}, {"16777217"}, {Cell{}}} );
		ASSERT_EQ( rows.size(), 4u );
		EXPECT_EQ( rows[0][0].get_double(), 12.7 );
		EXPECT_EQ( rows[1][0].get_double(), 0.1 );
		EXPECT_EQ( rows[2][0].get_double(), 16777217.0 );
		EXPECT_EQ( rows[3][0].Type(), EValue::Null );
	}
	TEST( FakeOdbc, RealReadsAsStored ){
		const auto rows = select( {{SQL_REAL,14}}, {{"12.7"}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( rows[0][0].get_double(), (double)12.7f );
	}
	//After a long column, read by SQLGetData.
	TEST( FakeOdbc, FloatAfterALongColumn ){
		const auto rows = select( {{SQL_LONGVARCHAR,2147483647}, {SQL_FLOAT,24}}, {{"t", "12.7"}} );
		ASSERT_EQ( rows.size(), 1u );
		EXPECT_EQ( rows[0][1].get_double(), 12.7 );
	}
	//db-review4 #11:  the connection string as it is logged.
	TEST( FakeOdbc, RedactedHidesThePassword ){
		EXPECT_EQ( Redacted("DSN=jde;UID=jde_svc;PWD=S3cret!;APP=Jde.Opc.Hub"), "DSN=jde;UID=jde_svc;PWD=<set>;APP=Jde.Opc.Hub" );
		EXPECT_EQ( Redacted("Driver={ODBC Driver 18 for SQL Server};Server=db;pwd=x"), "Driver={ODBC Driver 18 for SQL Server};Server=db;pwd=<set>" );
		EXPECT_EQ( Redacted("Password=x;KeyStoreSecret=y;UID=u;"), "Password=<set>;KeyStoreSecret=<set>;UID=u;" );
	}
	TEST( FakeOdbc, RedactedHidesABracedPassword ){//a ';' and an escaped '}}' inside the braces are the password's.
		EXPECT_EQ( Redacted("UID=u;PWD={a;b}}c=d};APP=x"), "UID=u;PWD=<set>;APP=x" );
		EXPECT_EQ( Redacted("PWD = {a;b} ;UID=u"), "PWD =<set>;UID=u" );
		EXPECT_EQ( Redacted("UID=u;PWD={a;b"), "UID=u;PWD=<set>" ) << "unterminated:  the rest is the password's";
	}
	TEST( FakeOdbc, RedactedKeepsTheRest ){
		EXPECT_EQ( Redacted("Database=jde;DSN=jde;Trusted_Connection=Yes;APP=x"), "Database=jde;DSN=jde;Trusted_Connection=Yes;APP=x" );
		EXPECT_EQ( Redacted("DSN=jde;;flag;PWD=x"), "DSN=jde;;flag;PWD=<set>" );
		EXPECT_EQ( Redacted("Server={a;PWD=b};UID=u"), "Server={a;PWD=b};UID=u" ) << "inside another key's braces";
		EXPECT_EQ( Redacted(""), "" );
	}
	//db-review4 #12:  a failed connect, classified.
	Ω connectFails( std::vector<std::pair<std::string,SQLINTEGER>> diags )->DBException{
		reset( {.Results={ count(1) }} );
		connectDiags = move( diags );
		try{
			ds()->ExecuteSync( Sql{"select 1"} );
		}
		catch( DBException& e ){
			connectDiags.clear();
			return move( e );
		}
		connectDiags.clear();
		ADD_FAILURE() << "no throw";
		return DBException{ 0, Sql{}, "" };
	}
	TEST( FakeOdbc, ServerDownIsAConnectionError ){
		const auto e = connectFails( {{"08001", 53}, {"HYT00", 0}} );
		EXPECT_EQ( e.Error, EDbError::Connection );
		EXPECT_EQ( e.HttpStatus(), EHttpStatus::ServiceUnavailable );
		EXPECT_EQ( e.Level(), ELogLevel::Critical );
		EXPECT_EQ( e.Code(), 53u );
	}
	TEST( FakeOdbc, RefusedLoginIsAPermissionError ){
		const auto e = connectFails( {{"28000", 18456}} );
		EXPECT_EQ( e.Error, EDbError::Permission );
		EXPECT_EQ( e.HttpStatus(), EHttpStatus::Forbidden );
		EXPECT_EQ( e.Code(), 18456u );
	}
	//A warning before the error is not the error.
	TEST( FakeOdbc, ConnectWarningIsPassedOver ){
		const auto e = connectFails( {{"01S00", 0}, {"08001", 53}} );
		EXPECT_EQ( e.Error, EDbError::Connection );
		EXPECT_EQ( e.Code(), 53u );
	}
	//db-review4 #34:  an informational record logs once per message, where a LogOnce over "{}" let the first silence every later one.
	TEST( FakeOdbc, EachInformationalMessageLogsOnce ){
		reset( {} );
		connectDiags = { {"01000", 5701}, {"01000", 50001} };
		Logging::Capture capture{ ELogLevel::Information };
		for( int pass=0; pass<2; ++pass )
			HandleDiagnosticRecord( "SQLExecDirect", (SQLHANDLE)1, SQL_HANDLE_STMT, SQL_SUCCESS_WITH_INFO );
		EXPECT_EQ( capture.Find("[01000] connect 5701").size(), 1u );
		EXPECT_EQ( capture.Find("[01000] connect 50001").size(), 1u ) << "the second message, which the template key dropped";
		connectDiags.clear();
	}
	//db-review4 #10:  an awaited statement runs on a thread of its own.
	TEST( FakeOdbc, QueryResumesWithItsRows ){
		reset( {.Results={ Step{.Columns=1, .Rows={7,8}} }} );
		const auto result = BlockAwait<QueryAwait,Result>( ds()->Query(Sql{"select"}) );
		ASSERT_EQ( result.Rows.size(), 2u );
		EXPECT_EQ( result.Rows[1][0].get_int(), 8 );
	}
	//db-review4 #29:  the QueryAwait carries the caller's location, as BlockAwait's stall log and Any's errors read it.
	TEST( FakeOdbc, QueryKeepsTheCallersLocation ){
		const auto sl = std::source_location::current();
		auto query = ds()->Query( Sql{"select"}, false, sl );
		EXPECT_EQ( query.Source().line(), sl.line() );
		EXPECT_STREQ( query.Source().file_name(), sl.file_name() );
	}
	//No thread to be had, as under a process limit:  the statement fails, not the process.
	TEST( FakeOdbc, NoThreadFailsTheStatement ){
		if( geteuid()==0 )
			GTEST_SKIP() << "RLIMIT_NPROC does not bind root, as in the CI container.";
		reset( {.Results={ Step{.Columns=1, .Rows={7}} }} );
		rlimit was{}; getrlimit( RLIMIT_NPROC, &was );
		rlimit low{ was }; low.rlim_cur = 1;
		ASSERT_EQ( setrlimit(RLIMIT_NPROC, &low), 0 );
		string what;
		try{
			BlockAwait<QueryAwait,Result>( ds()->Query(Sql{"select"}) );
		}
		catch( const std::exception& e ){
			what = e.what();
		}
		setrlimit( RLIMIT_NPROC, &was );
		EXPECT_TRUE( what.contains("No thread for the statement") ) << what;
		EXPECT_FALSE( inExec ) << "nothing ran";
		EXPECT_EQ( (BlockAwait<QueryAwait,Result>(ds()->Query(Sql{"select"}))).Rows.size(), 1u ) << "the next one, with threads again";
	}
	//#733:  the driver manager's pool opens a connection for each session held, so a burst reached the server's limit.
	TEST( FakeOdbc, BurstPastTheServersLimitWaits ){
		reset( {} );
		serverLimit = 4;
		auto limit = ms<SessionLimit>( serverLimit, 1min );
		std::atomic<uint> failed{};
		{
			vector<std::jthread> burst;
			for( uint i=0; i<4*serverLimit; ++i )
				burst.emplace_back( [&]{
					try{
						Session session{ limit, "DSN=fake", SRCE_CUR };
						std::this_thread::sleep_for( 20ms );
					}
					catch( const DBException& ){
						++failed;
					}
				} );
		}
		EXPECT_EQ( failed, 0u );
		EXPECT_EQ( refused, 0u );
		EXPECT_EQ( peakConnected, serverLimit );
	}
	TEST( FakeOdbc, NoSessionWithinTheWaitIsAConnectionError ){
		reset( {} );
		auto limit = ms<SessionLimit>( 1, 50ms );
		optional<Session> held{ std::in_place, limit, "DSN=fake", SRCE_CUR };
		try{
			Session waiting{ limit, "DSN=fake", SRCE_CUR };
			ADD_FAILURE() << "no throw";
		}
		catch( const DBException& e ){
			EXPECT_EQ( e.Error, EDbError::Connection );
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::ServiceUnavailable );
		}
		EXPECT_EQ( connected.size(), 1u ) << "the one that gave up connected nothing";
		held.reset();
		EXPECT_NO_THROW( (Session{limit, "DSN=fake", SRCE_CUR}) ) << "its turn was not kept";
		EXPECT_EQ( connected.size(), 0u );
	}
	//The data source's statements take their sessions from the limit its config sets.
	TEST( FakeOdbc, StatementsWaitForTheConfiguredLimit ){
		reset( {.Results={ Step{.Columns=1, .Rows={7}} }} );
		sp<IDataSource> ds = ms<OdbcDataSource>();
		ds->SetConfig( jobject{{"connectionString", "DSN=fake"}, {"maxSessions", 1}, {"sessionWait", "PT0.1S"}} );
		execDelayMs = 500;
		std::atomic<uint> rows{ 99 };
		std::jthread first{ [&]{
			try{
				rows = BlockAwait<QueryAwait,Result>( ds->Query(Sql{"select"}) ).Rows.size();
			}
			catch( const std::exception& ){}
		} };
		for( const auto until = steady_clock::now()+5s; !inExec && steady_clock::now()<until; )
			std::this_thread::sleep_for( std::chrono::milliseconds{1} );
		ASSERT_TRUE( inExec ) << "the first statement never reached SQLExecDirect";
		EXPECT_THROW( ds->ExecuteSync(Sql{"select 1"}), DBException ) << "the second, while the first holds the one session";
		first.join();
		execDelayMs = 0;
		EXPECT_EQ( rows, 1u );
	}
	//#577:  one session for the whole transaction, given back with autocommit on, which the driver manager's pool doesn't reset.
	using Calls = vector<string>;
	Ω run( ISqlRunner& runner, string sql )->void{ BlockAwait( runner.Execute(Sql{move(sql)}) ); }
	TEST( FakeOdbc, TransactionCommits ){
		reset( {} );
		bool acted{};
		auto transaction = BlockAwait( ds()->Begin() );
		run( *transaction, "a" );
		run( *transaction, "b" );
		transaction->AfterCommit( [&]{ acted = connected.empty(); } );
		BlockAwait( transaction->Commit() );
		EXPECT_TRUE( acted ) << "before the session was given back, or not at all";
		EXPECT_EQ( transactionCalls, (Calls{"autocommit off", "a", "b", "commit", "autocommit on", "disconnect"}) );
	}
	TEST( FakeOdbc, TransactionRollsBackOrIsLetGo ){
		for( const auto explicitly : {true, false} ){
			reset( {} );
			auto transaction = BlockAwait( ds()->Begin() );
			run( *transaction, "a" );
			if( explicitly )
				BlockAwait( transaction->Rollback() );
			transaction = nullptr;
			const auto open = []{ std::lock_guard _{ connections }; return connected.size(); };
			for( const auto until = steady_clock::now()+5s; open() && steady_clock::now()<until; )//the statement's thread may be the last to let go.
				std::this_thread::sleep_for( std::chrono::milliseconds{1} );
			EXPECT_EQ( transactionCalls, (Calls{"autocommit off", "a", "rollback", "autocommit on", "disconnect"}) ) << explicitly;
		}
	}
	//Some errors roll the whole transaction back on the server, and the next statement would start another.
	TEST( FakeOdbc, AFailedStatementEndsTheTransaction ){
		reset( {.ExecRc=SQL_ERROR, .Results={ Step{.State="40001", .Native=1205} }} );
		auto transaction = BlockAwait( ds()->Begin() );
		EXPECT_THROW( run(*transaction, "a"), DBException );
		script.ExecRc = SQL_SUCCESS;
		EXPECT_THROW( run(*transaction, "b"), Exception );
		EXPECT_THROW( BlockAwait(transaction->Commit()), Exception );
		EXPECT_EQ( transactionCalls, (Calls{"autocommit off", "a", "rollback", "autocommit on", "disconnect"}) );
	}
	TEST( FakeOdbc, AFailedCommitRollsBackAndThrows ){
		reset( {} );
		failTransaction = "commit";
		bool acted{};
		auto transaction = BlockAwait( ds()->Begin() );
		transaction->AfterCommit( [&]{ acted = true; } );
		try{
			BlockAwait( transaction->Commit() );
			ADD_FAILURE() << "no throw";
		}
		catch( const DBException& e ){
			EXPECT_EQ( e.Error, EDbError::Connection ) << e.what();
		}
		EXPECT_FALSE( acted );
		EXPECT_EQ( transactionCalls, (Calls{"autocommit off", "commit", "rollback", "autocommit on", "disconnect"}) );
	}
	//Autocommit on would commit what the rollback left open, so whoever takes the connection next rolls it back first.
	TEST( FakeOdbc, AFailedRollbackCommitsNothing ){
		reset( {} );
		failTransaction = "rollback";
		auto transaction = BlockAwait( ds()->Begin() );
		run( *transaction, "a" );
		EXPECT_NO_THROW( BlockAwait(transaction->Rollback()) );
		EXPECT_EQ( transactionCalls, (Calls{"autocommit off", "a", "rollback", "disconnect"}) );

		transactionCalls.clear();
		EXPECT_THROW( ds()->ExecuteSync(Sql{"b"}), DBException ) << "it still can't be rolled back";
		EXPECT_EQ( transactionCalls, (Calls{"rollback", "disconnect"}) );

		transactionCalls.clear(); failTransaction.clear();
		ds()->ExecuteSync( Sql{"c"} );
		EXPECT_EQ( transactionCalls, (Calls{"rollback", "autocommit on", "c", "disconnect"}) );
	}
	//With autocommit left off, a plain statement would report success and never be committed.
	TEST( FakeOdbc, AutocommitLeftOffIsTurnedOnBeforeTheNextStatement ){
		reset( {} );
		failTransaction = "autocommit on";
		auto transaction = BlockAwait( ds()->Begin() );
		run( *transaction, "a" );
		EXPECT_NO_THROW( BlockAwait(transaction->Commit()) ) << "the writes landed";
		EXPECT_EQ( transactionCalls, (Calls{"autocommit off", "a", "commit", "autocommit on", "disconnect"}) );

		transactionCalls.clear();
		EXPECT_THROW( ds()->ExecuteSync(Sql{"b"}), DBException ) << "it still can't be turned on, so b must not run";
		EXPECT_EQ( transactionCalls, (Calls{"rollback", "autocommit on", "disconnect"}) );

		transactionCalls.clear(); failTransaction.clear();
		ds()->ExecuteSync( Sql{"c"} );
		ds()->ExecuteSync( Sql{"d"} );
		EXPECT_EQ( transactionCalls, (Calls{"rollback", "autocommit on", "c", "disconnect", "d", "disconnect"}) );
	}
	TEST( FakeOdbc, ABeginThatFailsGivesItsSessionBack ){
		reset( {} );
		failTransaction = "autocommit off";
		EXPECT_THROW( BlockAwait(ds()->Begin()), DBException );
		EXPECT_TRUE( connected.empty() );
	}
	//Last:  it stops the executor.  A statement in SQLExecDirect at shutdown is waited for.
	TEST( FakeOdbc, ShutdownJoinsAStatementInFlight ){
		reset( {.Results={ Step{.Columns=1, .Rows={7}} }} );
		inExec = execDone = false; execDelayMs = 300;
		std::atomic<uint> rows{ 99 };
		std::jthread waiter{ [&]{ rows = BlockAwait<QueryAwait,Result>( ds()->Query(Sql{"select"}) ).Rows.size(); } };
		while( !inExec ) std::this_thread::sleep_for( std::chrono::milliseconds{1} );
		Execution::Stop( false );
		EXPECT_TRUE( execDone ) << "Stop returned with the statement still in SQLExecDirect";
		waiter.join();
		EXPECT_EQ( rows, 1u );
		execDelayMs = 0;
	}
}
α main( int argc, char **argv )->int{
	::testing::InitGoogleTest( &argc, argv );
	return RUN_ALL_TESTS();
}