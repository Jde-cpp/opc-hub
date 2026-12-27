import { inject, Injectable } from '@angular/core';
import { ActivatedRouteSnapshot, Resolve, RouterStateSnapshot } from '@angular/router';
import { RouteItem, RouteStore } from 'jde-spa';
import { ResolverExits, SlugNotFoundError } from 'jde-framework';
import { Resource } from '../model/resource';
import { AccessService } from './access-service';

export type ResourcePageData = { resource:Resource; routing:RouteItem; accessUrl:string/*'/access' - the users/groups/roles pages are under it*/ };

//The resource page's row, under `resources/:schema/:slug`:  a resource's natural key is schema, slug and criteria, and the
//slug alone repeats across schemas (`logs` is app's and every OpcServer's), so the url carries both.  Only the criteria-less
//rows have pages - the Resources list shows no other.  The rights are the page's own query, so a refusal is said on the page
//rather than failing the navigation.  The sidenav lists every table resource, not the RouteStore's rows:  a bookmark opens
//with them, and a name shared across schemas is told apart by its schema.
@Injectable()
export class ResourceResolver implements Resolve<ResourcePageData>{
	#access = inject( AccessService );
	#exits = inject( ResolverExits );
	#routeStore = inject( RouteStore );

	async resolve( route:ActivatedRouteSnapshot, state:RouterStateSnapshot ):Promise<ResourcePageData>{
		const exit = this.#exits.start( state.url );
		const schema = route.paramMap.get( "schema" )!, slug = route.paramMap.get( "slug" )!;
		const accessUrl = `/${route.parent!.url.map( s=>s.path ).join( '/' )}`;
		const listUrl = `${accessUrl}/resources`;
		const find = ( list:Resource[] )=>list.find( r=>r.schema==schema && r.slug==slug );
		let resources:Resource[], resource:Resource|undefined;
		try{
			resources = await this.#access.loadResources();
			if( !(resource = find(resources)) ){//the list is cached for the session:  a resource registered since - a new OpcServer instance's - is not in it
				resources = await this.#access.loadResources( true );
				resource = find( resources );
			}
			if( !resource )
				throw new SlugNotFoundError( slug, `There is no resource '${schema}/${slug}'.` );
		}
		catch( e ){
			return exit.failed( e, `Could not load '${schema}/${slug}'.`, listUrl );//not '..', which takes off one segment - '<list>/<schema>' is no page
		}
		const siblings = ResourceResolver.siblings( resources );
		this.#routeStore.setChildren( listUrl, siblings );//the crumb's name - the list's own entry holds only the page it showed
		const routing = new RouteItem( {path: ResourceResolver.path(resource), title: resource.name, siblings, parent: new RouteItem({path: listUrl, title: "Resources"})} );
		return { resource, routing, accessUrl };
	}
	static path( resource:Resource ):string{ return `${resource.schema}/${resource.slug}`; }
	//the list's order - schema, then name - and a name more than one schema has gets its schema
	static siblings( resources:Resource[] ):RouteItem[]{
		const counts = new Map<string,number>();
		resources.forEach( r=>counts.set(r.name, (counts.get(r.name) ?? 0)+1) );
		return [...resources]
			.sort( (a,b)=>(a.schema ?? '').localeCompare(b.schema ?? '') || (a.name ?? '').localeCompare(b.name ?? '') )
			.map( r=>new RouteItem({path: ResourceResolver.path(r), title: counts.get(r.name)!>1 ? `${r.name} (${r.schema})` : r.name}) );
	}
}