drop procedure if exists gateway_oee_machine_purge;
go

create procedure gateway_oee_machine_purge( _oee_machine_id int unsigned )
begin
	delete from gateway_oee_intervals where oee_machine_id = _oee_machine_id;
	delete from gateway_oee_stops where oee_machine_id = _oee_machine_id;
	delete from gateway_oee_codings where oee_machine_id = _oee_machine_id;
	delete from gateway_oee_machine_signals where oee_machine_id = _oee_machine_id;
	delete from gateway_oee_floor_shapes where oee_machine_id = _oee_machine_id;
	delete from gateway_oee_line_members where oee_machine_id = _oee_machine_id;
	delete from gateway_oee_machines where oee_machine_id = _oee_machine_id; -- last:  its count is the call's, and a purge of 0 rows is not published (PurgeAwait, whose transaction this runs in).
end