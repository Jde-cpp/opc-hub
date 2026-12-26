-- One root, a row with no criteria, per (schema_name, slug), however it is written (access-review4 #13):  nulls all differ to the
-- natural key's unique index.  SQL Server's takes one null, so it has no such script.  A proc, as mysql has no `create index if not exists`.
drop procedure if exists access_resources_root_create;
go

create procedure access_resources_root_create()
begin
	if not exists( select 1 from information_schema.statistics where table_schema=database() and table_name='access_resources' and index_name='access_resources_root' ) then
		create unique index access_resources_root on access_resources( schema_name, slug, (if(criteria is null, 1, null)) );
	end if;
end
go

call access_resources_root_create();
go

drop procedure access_resources_root_create;