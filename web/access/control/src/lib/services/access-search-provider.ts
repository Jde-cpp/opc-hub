import { inject, Injectable, untracked } from '@angular/core';
import { Router } from '@angular/router';
import { ISearchProvider, matchConfig, searchRank, SearchResult } from 'jde-spa';
import { AUTH_STORE } from 'jde-framework';
import { AccessService } from './access-service';

type Kind = 'user'|'group'|'role'|'resource';
type Entity = { kind:Kind; name:string; slug:string; summary?:string; schema?:string };
type Row = { id:number; name:string; slug:string };

const icons:Record<Kind,string> = { user: 'person', group: 'group', role: 'badge', resource: 'lock' };//app.routes.ts' collection icons.
const collections:Record<Kind,string> = { user: 'users', group: 'groups', role: 'roles', resource: 'resources' };

//Users, groups, roles and resources for the navbar search, rendered and scoped as `user:alice` etc.  The four tables are small
//and the server's only portable filter (glob) is case-sensitive on sqlite, so they are fetched once and matched here.
//A resource's page is at its schema and slug - its slug alone repeats across schemas.
@Injectable({ providedIn: 'root' })
export class AccessSearchProvider implements ISearchProvider{
	readonly name = 'access';
	readonly prefixes:Kind[] = [ 'user', 'group', 'role', 'resource' ];
	#access = inject( AccessService );
	#router = inject( Router );
	#identity = inject( AUTH_STORE ).identity;
	#entities?:Promise<Entity[]>;
	#loadedAt = 0;
	#loadedFor?:string;//whose rows they are:  another who signs in, or nobody after a sign-out, has the server asked again
	static readonly ttl = 60_000;//ms - re-fetch after this so additions show up without a reload.

	async search( text:string, scope:string|undefined, limit:number ):Promise<SearchResult[]>{
		if( !text.length && !scope || !matchConfig(this.#router.config, ['access']) )//a site with no Access section has no page for a result, and its visitor no right to the rows
			return [];
		const entities = await this.#load();
		return entities
			.filter( e=>!scope || e.kind==scope )
			.map( e=>({ entity: e, rank: text.length ? searchRank(text, e.name, e.summary) : 0 }) )
			.filter( x=>x.rank<3 )
			.sort( (a,b)=>a.rank-b.rank || a.entity.name.localeCompare(b.entity.name) )
			.slice( 0, limit )
			.map( ({entity, rank})=>({
				title: entity.name,
				prefix: entity.kind,
				route: entity.kind=='resource' ? [ '/access', collections.resource, entity.schema!, entity.slug ] : [ '/access', collections[entity.kind], entity.slug ],
				icon: icons[entity.kind],
				summary: entity.summary,
				rank,
				source: this.name
			}) );
	}
	invalidate():void{ this.#entities = undefined; }

	#load():Promise<Entity[]>{
		const identity = untracked( this.#identity );
		if( this.#entities && this.#loadedFor==identity && Date.now()-this.#loadedAt<AccessSearchProvider.ttl )
			return this.#entities;
		this.#loadedAt = Date.now();
		this.#loadedFor = identity;
		const entities:Promise<Entity[]> = this.#query().catch( e=>{
			if( this.#entities===entities )
				this.#entities = undefined;//never cache a failure.
			throw e;
		} );
		return this.#entities = entities;
	}
	async #query():Promise<Entity[]>{
		const list = async ( kind:Kind )=>(await this.#access.queryArray<Row>( `${collections[kind]}(deleted:null){ id name slug }` )).map( r=>({ kind, name: r.name, slug: r.slug }) as Entity );
		const [users, groups, roles, resources] = await Promise.all( [ list('user'), list('group'), list('role'), this.#access.loadResources() ] );
		return [ ...users, ...groups, ...roles, ...resources.map( r=>({ kind: 'resource', name: r.name, slug: r.slug, summary: r.schema, schema: r.schema }) as Entity ) ];
	}
}