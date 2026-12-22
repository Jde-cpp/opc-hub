#include "gatewayProcs.h"

//Twin of ../mysql/gateway_oee_floor_purge.sql.
//	params: [0]=_oee_floor_id; no out params.
namespace Jde::DB::Sqlite{
	α GatewayProcs::RegisterGatewayOeeFloorPurge( IProcs& procs )ι->void{
		procs.RegisterProc( "gateway_oee_floor_purge", [&procs]( sqlite3& db, const vector<Value>& params, RowΛ*, SL sl )->uint{
			procs.ExecuteStatement( db, "delete from gateway_oee_floor_shapes where oee_floor_id=?", {params[0]}, nullptr, sl );
			return procs.ExecuteStatement( db, "delete from gateway_oee_floors where oee_floor_id=?", {params[0]}, nullptr, sl );
		}, 1 );
	}
}