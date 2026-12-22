drop procedure if exists gateway_oee_floor_purge;
go

create procedure gateway_oee_floor_purge( _oee_floor_id int unsigned )
begin
	delete from gateway_oee_floor_shapes where oee_floor_id = _oee_floor_id;
	delete from gateway_oee_floors where oee_floor_id = _oee_floor_id; -- last:  its count is the call's, and a purge of 0 rows is not published (PurgeAwait, whose transaction this runs in).
end