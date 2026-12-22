create or alter proc [dbo].gateway_oee_machine_purge( @oee_machine_id int ) as begin
	set xact_abort on; -- a delete that fails ends the call, and PurgeAwait's transaction, which this runs in.
	delete from gateway_oee_intervals where oee_machine_id = @oee_machine_id;
	delete from gateway_oee_stops where oee_machine_id = @oee_machine_id;
	delete from gateway_oee_codings where oee_machine_id = @oee_machine_id;
	delete from gateway_oee_machine_signals where oee_machine_id = @oee_machine_id;
	delete from gateway_oee_floor_shapes where oee_machine_id = @oee_machine_id;
	delete from gateway_oee_line_members where oee_machine_id = @oee_machine_id;
	delete from gateway_oee_machines where oee_machine_id = @oee_machine_id;
end