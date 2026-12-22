#include "gatewayProcs.h"

//Twin of ../mysql/gateway_oee_line_purge.sql.
//	params: [0]=_oee_line_id; no out params.
namespace Jde::DB::Sqlite{
	α GatewayProcs::RegisterGatewayOeeLinePurge( IProcs& procs )ι->void{
		procs.RegisterProc( "gateway_oee_line_purge", [&procs]( sqlite3& db, const vector<Value>& params, RowΛ*, SL sl )->uint{
			procs.ExecuteStatement( db, "delete from gateway_oee_floor_shapes where member_line_id=? or oee_floor_id in ( select oee_floor_id from gateway_oee_floors where oee_line_id=? )", {params[0], params[0]}, nullptr, sl );
			procs.ExecuteStatement( db, "delete from gateway_oee_floors where oee_line_id=?", {params[0]}, nullptr, sl );
			procs.ExecuteStatement( db, "delete from gateway_oee_line_members where oee_line_id=? or member_line_id=?", {params[0], params[0]}, nullptr, sl );
			return procs.ExecuteStatement( db, "delete from gateway_oee_lines where oee_line_id=?", {params[0]}, nullptr, sl );
		}, 1 );
	}
}