-- The role's own permissions - the is_role=0 members access_role_add minted for it - go with it.  A member that is
-- itself a role is shared and keeps its acl grants, rights and other memberships:  only this role's membership row goes
-- (the old `permission_id in ( members )` deletes stripped every direct grant of every child role).  The same courtesy
-- goes to a bare member something else still references - another role's membership, an acl row.  The owned members are
-- collected first:  the membership rows must go before the permission rows can (fk), and would take the list with them.
-- Every statement is for a role only:  the id comes from purgeRole, but direct grants share access_permissions, and this would
-- otherwise take a user's grant (access-review4 #9).
create or alter proc [dbo].access_role_purge( @role_id int )as begin
	declare @members table( permission_id int primary key );
	if exists( select 1 from access_permissions where permission_id=@role_id and is_role=1 ) begin
		insert into @members
		select m.member_id
		from access_role_members m
			join access_permissions p on p.permission_id=m.member_id
		where m.role_id=@role_id
			and p.is_role=0
			and not exists( select 1 from access_role_members o where o.member_id=m.member_id and o.role_id<>@role_id )
			and not exists( select 1 from access_acl a where a.permission_id=m.member_id );

		delete from access_acl where permission_id=@role_id;
		delete from access_role_members where role_id=@role_id or member_id=@role_id;
		delete from access_permission_rights where permission_id=@role_id or permission_id in ( select permission_id from @members );
		delete from access_roles where role_id=@role_id;
	end
	delete from access_permissions where ( permission_id=@role_id and is_role=1 ) or permission_id in ( select permission_id from @members );
end