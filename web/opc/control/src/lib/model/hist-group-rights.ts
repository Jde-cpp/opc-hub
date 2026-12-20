import { HeldRights, Rights } from 'jde-access';

//The tables a historian group's page writes, as the gateway tests them:  the group's row, and its members' (HistGroupMAwait)
export const histGroupsResource = 'gateway/histGroups';
export const histGroupNodesResource = 'gateway/histGroupNodes';
//What the caller may not do on a historian group's page (#761), as HistGroupMAwait answers each mutation:  why each is refused, nothing
//where it is offered - allowed, or not known here, which the gateway then decides.  createHistGroup (Save on a new group),
//updateHistGroup (Save), deleteHistGroup and restoreHistGroup (Delete) and purgeHistGroup take the right on the groups table
//(Table::Authorize), and an update that changes the retention Delete on the group too;  resolveHistory takes Update on the group, its
//own resource where it has one enforced, else the table's;  a member added or removed, Create or Purge on the members table.  The
//Thresholds dialog asks the gateway itself whether it offers overrides (histGroupThresholds' `update`), so it stays open to a reader.
export type HistGroupRefusals = { create?:string; update?:string; retention?:string; delete?:string; purge?:string; resolve?:string; addNode?:string; removeNode?:string };
export function histGroupRefusals( group:HeldRights, members:HeldRights ):HistGroupRefusals{
	const lacks = ( bits:Rights|undefined, right:Rights )=>bits!==undefined && (bits & right)!=right;
	const groups = ( right:Rights )=>lacks( group.table, right ) ? `Needs ${Rights[right]} on the groups table.` : undefined;
	const onGroup = ( right:Rights )=>lacks( group.row, right ) ? `Needs ${Rights[right]} on the group.` : undefined;
	const nodes = ( right:Rights )=>lacks( members.table, right ) ? `Needs ${Rights[right]} on the group members table.` : undefined;
	return { create: groups( Rights.Create ), update: groups( Rights.Update ), retention: onGroup( Rights.Delete ), delete: groups( Rights.Delete ), purge: groups( Rights.Purge ),
		resolve: onGroup( Rights.Update ), addNode: nodes( Rights.Create ), removeNode: nodes( Rights.Purge ) };
}