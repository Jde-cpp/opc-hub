create or alter proc [dbo].gateway_flow_purge( @flow_id int ) as begin
	set xact_abort on; -- a delete that fails ends the call, and PurgeAwait's transaction, which this runs in.
	delete from gateway_flow_contexts where flow_id = @flow_id;
	delete from gateway_flow_runs where flow_id = @flow_id;
	delete from gateway_flow_versions where flow_id = @flow_id;
	delete from gateway_flows where flow_id = @flow_id;
end