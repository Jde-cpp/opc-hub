#include "accessProcs.h"

#define let const auto

//Twin of the *generated* access_identity_insert proc - column order/defaults match TableDdl::InsertProcCreateStatement
//for access_identities: insertable columns in `i` order, created=$now, the sequence column out last.
//	params: [0]=_name, [1]=_provider_id, [2]=_slug, [3]=_attributes, [4]=_description, [5]=_is_group, [6]=_email;
//	out _identity_id returned as the result row.
namespace Jde::DB::Sqlite{
	α AccessProcs::IdentityInsert( IProcs& procs, sqlite3& db, const Value& name, const Value& providerId, const Value& slug, const Value& attributes, const Value& description, const Value& isGroup, const Value& email, SL sl )ε->uint{
		procs.ExecuteStatement( db, "insert into access_identities( name, provider_id, slug, attributes, created, description, is_group, email ) values( ?, ?, ?, ?, unixepoch(), ?, ?, ? )", {name, providerId, slug, attributes, description, isGroup, email}, nullptr, sl );
		return procs.LastInsertRowId( db );
	}

	α AccessProcs::RegisterAccessIdentityInsert( IProcs& procs )ι->void{
		procs.RegisterProc( "access_identity_insert", [&procs]( sqlite3& db, const vector<Value>& params, RowΛ* onRow, SL sl )->uint{
			let identityId = IdentityInsert( procs, db, params[0], params[1], params[2], params[3], params[4], params[5], params[6], sl );
			if( onRow )
				(*onRow)( Row{ {Value{identityId}} } ); //out _identity_id
			return 1; //one row - see ProcΛ.
		}, 7);
	}
}