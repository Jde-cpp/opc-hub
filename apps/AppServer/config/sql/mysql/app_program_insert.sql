drop procedure if exists app_program_insert;
GO
#DELIMITER $$;
CREATE PROCEDURE app_program_insert( _name varchar(255), out _programId int unsigned )
begin
	#Two registrations of a new program can both miss it in app_connection_insert's select (#732):  the second takes the
	#first's row, LAST_INSERT_ID(program_id) handing it back as though inserted.
	insert into app_programs(name) values(_name) on duplicate key update program_id=LAST_INSERT_ID(program_id);
	select LAST_INSERT_ID() into _programId;
end;
#$$
#DELIMITER ;