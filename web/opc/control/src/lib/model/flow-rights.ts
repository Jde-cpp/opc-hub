import { HeldRights, Rights } from 'jde-access';

//The flows table's resource, as the gateway tests it:  Acl()->Test( "gateway", "flows", <flow guid>, … ) (FlowMAwait)
export const flowsResource = 'gateway/flows';
//What the caller may not do on a flow's page (#760), as FlowMAwait's gates answer each mutation:  why each is refused, nothing where
//it is offered - allowed, or not known here, which the gateway then decides.  updateFlow (Save, Enable, Disable), deleteFlow and
//restoreFlow (Delete) and purgeFlow take the right on the flows table and then on the flow (Table::Authorize, then the guid's
//test);  deployFlow, injectFlow, replayFlow, cancelFlowRun and the flow's and its nodes' context take Update on the flow alone,
//its own resource where it has one enforced, else the table's;  the gateway's context, the table's.  `administers`:  whether the
//caller may change the flow's grants, which the Access tab is for.
export type FlowRefusals = { update?:string; deploy?:string; delete?:string; purge?:string; global?:string; administers:boolean };
//everything offered until the rights are known, but the Access tab, which waits for them:  shown first, it was the tab a reader's
//saved index opened, and its reads went (reviews-issue/760-read-only-flow.md #1)
export const flowOffers:FlowRefusals = { administers: false };
export function flowRefusals( held:HeldRights ):FlowRefusals{
	const lacks = ( bits:Rights|undefined, right:Rights )=>bits!==undefined && (bits & right)!=right;
	const onFlow = ( right:Rights )=>lacks( held.row, right ) ? `Needs ${Rights[right]} on the flow.` : undefined;
	const onTable = ( right:Rights )=>lacks( held.table, right ) ? `Needs ${Rights[right]} on the flows table.` : undefined;
	const stock = ( right:Rights )=>onTable( right ) ?? onFlow( right );
	return { update: stock( Rights.Update ), deploy: onFlow( Rights.Update ), delete: stock( Rights.Delete ), purge: stock( Rights.Purge ), global: onTable( Rights.Update ), administers: held.administers!==false };
}