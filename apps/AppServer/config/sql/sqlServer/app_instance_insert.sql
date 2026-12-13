create or alter proc [dbo].app_instance_insert( @programId int, @name varchar(255), @hostName varchar(255), @instanceId int out ) as
	set nocount on;
	declare @host_id int;
	--Concurrent registrations can each miss a new host or instance (#732):  as app_program_insert, one locked statement
	--inserts it if it is still missing, and the row is read back either way.
	insert into [dbo].app_hosts( name ) select @hostName where not exists( select 1 from [dbo].app_hosts with(updlock, holdlock) where name=@hostName );
	select @host_id=host_id from [dbo].app_hosts where name=@hostName;
	insert into [dbo].app_instances(program_id,name,host_id) select @programId, @name, @host_id
		where not exists( select 1 from [dbo].app_instances with(updlock, holdlock) where program_id=@programId and name=@name );
	select @instanceId=instance_id from [dbo].app_instances where program_id=@programId and name=@name;
go