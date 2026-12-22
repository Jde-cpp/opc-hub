drop procedure if exists gateway_oee_line_purge;
go

create procedure gateway_oee_line_purge( _oee_line_id int unsigned )
begin
	delete from gateway_oee_floor_shapes where member_line_id = _oee_line_id or oee_floor_id in ( select oee_floor_id from gateway_oee_floors where oee_line_id = _oee_line_id );
	delete from gateway_oee_floors where oee_line_id = _oee_line_id;
	delete from gateway_oee_line_members where oee_line_id = _oee_line_id or member_line_id = _oee_line_id;
	delete from gateway_oee_lines where oee_line_id = _oee_line_id; -- last:  its count is the call's, and a purge of 0 rows is not published (PurgeAwait, whose transaction this runs in).
end