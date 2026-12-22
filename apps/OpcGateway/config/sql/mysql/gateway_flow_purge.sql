drop procedure if exists gateway_flow_purge;
go

create procedure gateway_flow_purge( _flow_id int unsigned )
begin
	delete from gateway_flow_contexts where flow_id = _flow_id;
	delete from gateway_flow_runs where flow_id = _flow_id;
	delete from gateway_flow_versions where flow_id = _flow_id;
	delete from gateway_flows where flow_id = _flow_id; -- last:  its count is the call's, and a purge of 0 rows is not published (PurgeAwait, whose transaction this runs in).
end