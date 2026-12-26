#include "accessProcs.h"

//Twin of the *generated* access_resource_insert proc - column order/defaults match TableDdl::InsertProcCreateStatement
//for access_resources: insertable columns in `i` order, created=$now, the sequence column out last.
//	params: [0]=_schema_name, [1]=_name, [2]=_slug, [3]=_attributes, [4]=_description, [5]=_criteria, [6]=_allowed;
//	out _resource_id returned as the result row.
namespace Jde::DB::Sqlite{
	α AccessProcs::RegisterAccessResourceInsert( IProcs& procs )ι->void{
		RegisterInsertProc( procs, "access_resource_insert", "insert into access_resources( schema_name, name, slug, attributes, created, description, criteria, allowed ) values( ?, ?, ?, ?, unixepoch(), ?, ?, ? )", 7 );
	}
}