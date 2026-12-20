import { inject, Service } from '@angular/core';
import { httpStatus, IAddRefusal, isRefusal } from 'jde-framework';
import { UserRightsRow } from '../model/effective-right';
import { Rights } from '../model/permission';
import { Resource } from '../model/resource';
import { AccessService } from './access-service';

//What a route takes to open (its data's `view` and `viewAny`), each a resource as `schema/slug`:  Read on every one of
//`all`, and on one of `any`.
export type RouteNeeds = { all?:string[]; any?:string[] };
//What the server said of the caller.  `resources`:  the tables and whether each is enforced;  'refused' where the caller
//may not read the list, undefined where it did not load.  `rows`:  the caller's own rights, [] for a session nobody
//signed in to, undefined where they did not load.
export type OwnRights = { resources:Resource[]|'refused'|undefined; rows:UserRightsRow[]|undefined; at:number };
//a read, and who it was for:  `resources` its answer's, once it settled
type Held = { key:string; settled:boolean; answer:Promise<OwnRights>; resources?:OwnRights['resources'] };

//Whether the caller reads a table, as the server will decide it - false and true only where that is certain, undefined where
//it can not be known from here.
//  A table with no row, or whose row is deleted, is not enforced:  open to everyone, a session nobody signed in to included.
//  An enforced one takes Read, on the table or on a row of it (a historian group's guid, a flow's):  which row is the
//  server's to say, so one is enough to open a page under the table.
//  Where the list of tables is refused, `access/resources` itself is enforced and unread;  another table is known only by the
//  caller's own row on it, which carries its enforcement.
export function canRead( key:string, {resources, rows}:Pick<OwnRights,'resources'|'rows'> ):boolean|undefined{
	const at = key.indexOf( '/' ), schema = key.substring( 0, at ), slug = key.substring( at+1 );
	const mine = rows?.filter( r=>r.resource.schemaName==schema && r.resource.slug==slug ) ?? [];
	const own = mine.find( r=>!r.resource.criteria );
	let enforced:boolean|undefined;
	if( Array.isArray(resources) ){
		const table = resources.find( r=>r.schema==schema && r.slug==slug && !r.criteria );
		enforced = !!table && !table.deleted;
	}
	else if( resources=='refused' && key=='access/resources' )
		enforced = true;
	else if( own )
		enforced = !own.resource.deleted;
	if( enforced===false )
		return true;
	const held = mine.some( r=>(r.effective & Rights.Read)!=0 );
	if( held )
		return true;
	return enforced && rows ? false : undefined;
}

//A table's resource rows, its own and its rows' (a historian group's guid, a flow's), as `resources( schemaName, slug )` answers
//them;  'refused' where the caller may not read them, undefined where they did not load.
export type SlugResources = { criteria?:string|null; deleted?:string|null }[]|'refused'|undefined;
//What the caller holds on a table and on a row of it, by the bits of Rights, and whether they may change the row's grants;  each
//undefined where it can not be known from here.  `row` is the table's where no row is asked.
export type HeldRights = { table:Rights|undefined; row:Rights|undefined; administers:boolean|undefined };

//The resource that answers for a row of the table `key`, as the server's Authorize::Check finds it:  'open' where the table's
//resource is not enforced, behind which no row's is looked at;  else the row's own where it has one enforced, else the table's,
//with the caller's own rights on it, none where they hold nothing there.  undefined where it can not be known.  A caller who may
//not read the table's rows sees a row's own resource only where they hold a grant on it, else the table's answers (#760).
function governing( key:string, criteria:string|undefined, {resources, rows}:Pick<OwnRights,'resources'|'rows'>, slug?:SlugResources ):'open'|{ held?:UserRightsRow }|undefined{
	const at = key.indexOf( '/' ), schema = key.substring( 0, at ), table = key.substring( at+1 );
	const mine = rows?.filter( r=>r.resource.schemaName==schema && r.resource.slug==table ) ?? [];
	const tableRow = mine.find( r=>!r.resource.criteria );
	let enforced:boolean|undefined;
	if( Array.isArray(resources) ){
		const root = resources.find( r=>r.schema==schema && r.slug==table && !r.criteria );
		enforced = !!root && !root.deleted;
	}
	else if( Array.isArray(slug) ){
		const root = slug.find( r=>!r.criteria );
		enforced = !!root && !root.deleted;
	}
	else if( resources=='refused' && key=='access/resources' )
		enforced = true;
	else if( tableRow )
		enforced = !tableRow.resource.deleted;
	if( enforced===false )
		return 'open';
	if( enforced===undefined || !rows )
		return undefined;
	if( criteria ){
		const ownRow = mine.find( r=>r.resource.criteria==criteria );
		const own = Array.isArray(slug) ? slug.find( r=>r.criteria==criteria ) : ownRow?.resource;
		if( !own && slug===undefined )
			return undefined;
		if( own && !own.deleted )
			return { held: ownRow };
	}
	return { held: tableRow };
}
//Whether the caller may change a row's grants, as Authorize::TestAdmin decides it:  Administer on the resource that answers for
//the row, or, where `access/resources` is enforced, Delete there, its Enforced switch, unless the row denies them Administer.
function administers( key:string, criteria:string|undefined, answer:Pick<OwnRights,'resources'|'rows'>, slug?:SlugResources ):boolean|undefined{
	const row = governing( key, criteria, answer, slug );
	if( row===undefined )
		return undefined;
	if( row=='open' )
		return true;
	if( ((row.held?.effective ?? Rights.None) & Rights.Administer)!=0 )
		return true;
	if( ((row.held?.denied ?? Rights.None) & Rights.Administer)!=0 )
		return false;
	const switches = governing( 'access/resources', undefined, answer );
	return switches===undefined ? undefined : switches!='open' && ((switches.held?.effective ?? Rights.None) & Rights.Delete)!=0;
}
//What the caller holds on the table `key` and on its row `criteria` (#760):  every right where nothing enforces it.
export function heldRights( key:string, criteria:string|undefined, answer:Pick<OwnRights,'resources'|'rows'>, slug?:SlugResources ):HeldRights{
	const bits = ( resource:ReturnType<typeof governing> )=>resource===undefined ? undefined : resource=='open' ? Rights.All : resource.held?.effective ?? Rights.None;
	return { table: bits( governing( key, undefined, answer, slug ) ), row: bits( governing( key, criteria, answer, slug ) ), administers: administers( key, criteria, answer, slug ) };
}

//What the signed-in user, the install's guest or a session nobody signed in to may read, for AuthGuard to refuse a page
//before it is opened (#232).  The server stays the gate:  this only says ahead of it what it would, and passes what it can
//not know.
//It reads when a guard asks, never on a change of the user:  a password sign-in signs out and then posts, and a request sent
//between the two opens a session whose answer, arriving late, replaces the one just signed in with.
@Service()
export class RightsStore implements IAddRefusal{
	#access = inject( AccessService );
	static refusalAge = 5_000;//ms - a refusal from an answer older than this is read again before it stands:  the grant may be new
	static passAge = 60_000;//ms - an answer older than this is read again behind the page it let open

	//The resources of `needs` the caller certainly may not read - none, and the page opens.  `fresh`:  read now, whatever is held.
	async missing( needs:RouteNeeds, fresh=false ):Promise<string[]>{
		let answer = await this.#answer( fresh );
		let missing = RightsStore.missing( needs, answer );
		if( missing.length && !fresh && Date.now()-answer.at>RightsStore.refusalAge ){
			answer = await this.#answer( true, false );
			missing = RightsStore.missing( needs, answer );
		}
		else if( !missing.length && Date.now()-answer.at>RightsStore.passAge )
			this.#answer( true, false );
		return missing;
	}
	//What the caller holds on the table `key` and on its row `criteria` (a flow's guid, a historian group's), for a page to offer
	//only what the server would let through (#760):  the server stays the gate.  The table's rows are read for the row's own
	//resource, unless the list of tables was refused, which the same resource guards:  an anonymous session's refusal is a 401.
	async held( key:string, criteria?:string ):Promise<HeldRights>{
		const answer = await this.#answer( false );
		return heldRights( key, criteria, answer, criteria ? await this.#slug( key, answer ) : undefined );
	}
	//Whether the caller holds `right` on the row, or on the table with no `criteria`, as Authorize::Check answers it;  undefined
	//where it can not be known.  A row's grants take held's `administers`.
	async may( key:string, criteria:string|undefined, right:Rights ):Promise<boolean|undefined>{
		const {table, row} = await this.held( key, criteria );
		const bits = criteria ? row : table;
		return bits===undefined ? undefined : (bits & right)==right;
	}
	//Why the caller may not do what `right` allows, as a page greys the action with it:  `Needs <right> on <what>.`  None where it is
	//allowed, or not known here (#761).
	async refusal( key:string, criteria:string|undefined, right:Rights, what:string ):Promise<string|undefined>{
		return await this.may( key, criteria, right )===false ? `Needs ${Rights[right]} on ${what}.` : undefined;
	}
	addRefusal( key:string, what:string ):Promise<string|undefined>{ return this.refusal( key, undefined, Rights.Create, what ); }//ADD_REFUSAL, for jde-framework's lists
	static readonly slugQuery = 'resources( schemaName:$schemaName, slug:$slug ){ criteria deleted }';
	async #slug( key:string, answer:OwnRights ):Promise<SlugResources>{
		if( answer.resources=='refused' )
			return 'refused';
		const at = key.indexOf( '/' );
		try{
			return await this.#access.queryArray<{ criteria?:string|null; deleted?:string|null }>( RightsStore.slugQuery, {schemaName: key.substring( 0, at ), slug: key.substring( at+1 )} );
		}
		catch( e ){
			return isRefusal( e ) ? 'refused' : undefined;
		}
	}
	static missing( needs:RouteNeeds, answer:Pick<OwnRights,'resources'|'rows'> ):string[]{
		const refused = ( key:string )=>canRead( key, answer )===false;
		const all = ( needs.all ?? [] ).filter( refused ), any = needs.any ?? [];
		return any.length && any.every( refused ) ? [...all, ...any] : all;
	}

	//One read at a time, shared by whoever asks while it is out.  It is held for who it was read for and as many mutations as
	//had landed through any AppService:  a sign-in, a sign-out or a grant made on this page, and the next guard reads again.
	//A session nobody signed in to that was refused the list of tables is not asked it again unless `asked`, as Try again does:
	//the refusal is a 401, which signs the session out, clearing the route store, and opens another at the next request.
	#held:Held|undefined;
	#answer( fresh:boolean, asked=fresh ):Promise<OwnRights>{
		const changes = this.#access.changes(), key = this.#key( changes );
		if( this.#held && this.#held.key==key && (!fresh || !this.#held.settled) )
			return this.#held.answer;
		const refused = !asked && this.#held?.key==key && key.startsWith( 'anonymous|' ) && this.#held.resources=='refused';
		const held:Held = { key, settled: false, answer: this.#read( refused ) };
		this.#held = held;
		held.answer.then( answer=>{
			held.settled = true;
			held.resources = answer.resources;
			held.key = this.#key( changes );//the read itself says whose the session is - the guest's, or nobody's;  a mutation landed meanwhile is not in it
		} );
		return held.answer;
	}
	#key( changes=this.#access.changes() ):string{ return `${this.#user() ?? (this.#access.isGuest() ? 'guest' : 'anonymous')}|${changes}`; }
	//as ProfileService.userKey:  never the session's id, which a session nobody signed in to changes at its first 401
	#user():string|undefined{
		const u = this.#access.user();
		return u && ( u.jwt || u.id ) ? ( u.id ?? u.email ) : undefined;
	}
	//The read can itself change who is asking - a session found dead is dropped by the request that finds it - and what it then
	//brought was read half as each:  once more, for who is left.
	async #read( refused:boolean ):Promise<OwnRights>{
		const user = this.#user();
		const answer = await this.#ask( refused );
		return this.#user()==user ? answer : this.#ask( false );
	}
	//The tables first:  the request settles the stored session, so who is signed in is read after it.  Then the rights, only for
	//a session the server knows a user for - signed in, or the guest's, which /serverSettings alone tells from nobody's.  A
	//session nobody signed in to holds none, and asking is a 401 that signs it out and clears the route store behind it.
	//Whatever else fails is not known, and passes:  /serverSettings' too, which is no session nobody signed in to.
	async #ask( refused:boolean ):Promise<OwnRights>{
		let resources:OwnRights['resources'], rows:OwnRights['rows'] = [];
		try{
			resources = refused ? 'refused' : await this.#access.loadResources( true );
		}
		catch( e ){
			resources = isRefusal( e ) ? 'refused' : undefined;
		}
		try{
			const known = this.#access.isLoggedIn() || await this.#access.readActive();
			if( known )
				rows = await this.#access.ownRights();
			else if( known===undefined )
				rows = undefined;
		}
		catch( e ){
			rows = httpStatus( e )==401 ? [] : undefined;
		}
		return { resources, rows, at: Date.now() };
	}
}