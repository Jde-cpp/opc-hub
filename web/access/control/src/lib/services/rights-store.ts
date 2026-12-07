import { inject, Service } from '@angular/core';
import { httpStatus, isRefusal } from 'jde-framework';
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

//What the signed-in user, the install's guest or a session nobody signed in to may read, for AuthGuard to refuse a page
//before it is opened (#232).  The server stays the gate:  this only says ahead of it what it would, and passes what it can
//not know.
//It reads when a guard asks, never on a change of the user:  a password sign-in signs out and then posts, and a request sent
//between the two opens a session whose answer, arriving late, replaces the one just signed in with.
@Service()
export class RightsStore{
	#access = inject( AccessService );
	static refusalAge = 5_000;//ms - a refusal from an answer older than this is read again before it stands:  the grant may be new
	static passAge = 60_000;//ms - an answer older than this is read again behind the page it let open

	//The resources of `needs` the caller certainly may not read - none, and the page opens.  `fresh`:  read now, whatever is held.
	async missing( needs:RouteNeeds, fresh=false ):Promise<string[]>{
		let answer = await this.#answer( fresh );
		let missing = RightsStore.missing( needs, answer );
		if( missing.length && !fresh && Date.now()-answer.at>RightsStore.refusalAge ){
			answer = await this.#answer( true );
			missing = RightsStore.missing( needs, answer );
		}
		else if( !missing.length && Date.now()-answer.at>RightsStore.passAge )
			this.#answer( true );
		return missing;
	}
	static missing( needs:RouteNeeds, answer:Pick<OwnRights,'resources'|'rows'> ):string[]{
		const refused = ( key:string )=>canRead( key, answer )===false;
		const all = ( needs.all ?? [] ).filter( refused ), any = needs.any ?? [];
		return any.length && any.every( refused ) ? [...all, ...any] : all;
	}

	//One read at a time, shared by whoever asks while it is out.  It is held for who it was read for and as many mutations as
	//had landed:  a sign-in, a sign-out or a grant made here, and the next guard reads again.
	#held:{ key:string; settled:boolean; answer:Promise<OwnRights> }|undefined;
	#answer( fresh:boolean ):Promise<OwnRights>{
		const changes = this.#access.changes(), key = this.#key( changes );
		if( this.#held && this.#held.key==key && (!fresh || !this.#held.settled) )
			return this.#held.answer;
		const held = { key, settled: false, answer: this.#read() };
		this.#held = held;
		held.answer.then( ()=>{
			held.settled = true;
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
	async #read():Promise<OwnRights>{
		const user = this.#user();
		const answer = await this.#ask();
		return this.#user()==user ? answer : this.#ask();
	}
	//The tables first:  the request settles the stored session, so who is signed in is read after it.  Then the rights, only for
	//a session the server knows a user for - signed in, or the guest's, which /serverSettings alone tells from nobody's.  A
	//session nobody signed in to holds none, and asking is a 401 that signs it out and clears the route store behind it.
	//Whatever else fails is not known, and passes.
	async #ask():Promise<OwnRights>{
		let resources:OwnRights['resources'], rows:OwnRights['rows'] = [];
		try{
			resources = await this.#access.loadResources( true );
		}
		catch( e ){
			resources = isRefusal( e ) ? 'refused' : undefined;
		}
		try{
			if( this.#access.isLoggedIn() || await this.#access.readActive() )
				rows = await this.#access.ownRights();
		}
		catch( e ){
			rows = httpStatus( e )==401 ? [] : undefined;
		}
		return { resources, rows, at: Date.now() };
	}
}