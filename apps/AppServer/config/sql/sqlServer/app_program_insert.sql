create or alter proc [dbo].app_program_insert( @name varchar(255), @programId int out ) as
	set nocount on;
	--Two registrations of a new program can both miss it in app_connection_insert's select (#732).  One statement, its
	--range locked (updlock, holdlock) until it ends, so the second waits, finds the first's row and inserts nothing.
	insert into [dbo].app_programs(name) select @name where not exists( select 1 from [dbo].app_programs with(updlock, holdlock) where name=@name );
	select @programId=program_id from [dbo].app_programs where name=@name;
go