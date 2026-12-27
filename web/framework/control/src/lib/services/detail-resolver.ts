import { ActivatedRouteSnapshot, createUrlTreeFromSnapshot, Resolve, RouterStateSnapshot } from '@angular/router';
import { inject, Injectable } from '@angular/core';
import { TableSchema } from '../model/ql/schema/table-schema';
import { IGRAPHQL, IGraphQL } from './graphql';
import { ListRoute, TableSettings } from './ql-list-resolver';
import { ResolverExit, ResolverExits, SlugNotFoundError } from './resolvers/resolver-exit';
import { MetaObject } from '../model/ql/schema/meta-object';
import { RouteItem, RouteStore } from 'jde-spa';

export class DetailRoute extends RouteItem{
	constructor( slug:string, title:string|undefined, siblings:RouteItem[], parent:RouteItem ){
		super( {path:slug, title:title, siblings:siblings, parent:parent} );
		if( parent instanceof ListRoute )//adopt the collection's settings; was never assigned — `routing.tableSettings.excludedColumns` threw and no detail page could resolve
			this.tableSettings = parent.tableSettings;
	}
	tableSettings: TableSettings = { excludedColumns: [] };
}

export type DetailResolverData<T>={
	row:any;
	schema: TableSchema;
	routing:DetailRoute;
};

@Injectable()
export class DetailResolver<T> implements Resolve<DetailResolverData<T>> {
	#ql = inject( IGRAPHQL );
	#exits = inject( ResolverExits );

	resolve(route: ActivatedRouteSnapshot, state: RouterStateSnapshot):Promise<DetailResolverData<T>>{
		let collectionDisplay = route.url.length>1 ? route.url[route.url.length-2].path : route.data["collectionName"]; //users
		let slug = route.paramMap.get( "slug" )!;
		return this.loadProfile( route, this.#exits.start(state.url), collectionDisplay, slug );
	}
	private async loadProfile( route: ActivatedRouteSnapshot, exit:ResolverExit, collectionDisplay:string, slug:string ):Promise<DetailResolverData<T>>{
		//ComponentNav renders each sibling as parent.path + '/' + sibling.path, so the parent must be the absolute list url
		//('/access/users') and the siblings bare targets — the relative ListRoute path resolved against the sidenav route
		//('/access/users/users/<slug>'), breaking sibling navigation and the routerLinkActive highlight.
		const parent = ListRoute.find( collectionDisplay, route.parent!.routeConfig!.children!.find(x=>x.path==":collectionDisplay")!.data!["collections"] );
		parent.path = `/${[...route.parent!.url.map(s=>s.path), collectionDisplay].join('/')}`;
		const siblings = this.routeStore.getChildren( parent.path ).map( s=>new RouteItem({path: s.path, title: s.title}) );//the list's rows, under its url
		const routing = new DetailRoute( slug, siblings.find(s=>s.path==slug)?.title, siblings, parent );
		try{
			return await DetailResolver.load<T>( this.#ql, this.#ql.toCollectionName(collectionDisplay), slug, routing );//await inside try — without it, async failures skip the catch entirely
		}
		catch( e ){
			return exit.failed( e, `Could not load '${slug}'`, createUrlTreeFromSnapshot(route, ['..']) );
		}
	}

	//`vars` is a parameter only so ClientResolver can share this body without changing what goes on the wire (review3 C1):
	//ql() appends `&variables=` for any TRUTHY vars, so the {} the access pages have always sent is not the same request as
	//the null the gateway has always had, and the two talk to different servers.  Neither behaviour is proven on the other.
	//`excluded`:  columns the row leaves out beside the route's, which stays as it came.
	static async load<T>( ql:IGraphQL, collectionName:string, slug:string, routing:DetailRoute, vars:any={}, excluded:string[]=[] ):Promise<DetailResolverData<T>>{
		if( slug=="$new" && routing.tableSettings.canAdd===false )//a typed or bookmarked '$new' on a list with no Add:  no page of a row can hold it
			throw new SlugNotFoundError( slug, `There is no Add for ${routing.tableSettings.noun ?? collectionName}.` );
		const schema = await ql.schemaWithEnums( MetaObject.toTypeFromCollection(collectionName) );
		let obj:any = {};
		if( slug && slug!="$new" ){//`slug &&`: a missing route param must not query for the row named 'undefined'
			obj = await ql.querySingle( ql.slugQuery(schema, slug, [...(routing.tableSettings.excludedColumns ?? []), ...excluded]), vars );
			if( obj==null )//{"data":{"<singular>":null}} - the row is not there.  Checked before the subQueries loop, whose obj["id"] would otherwise TypeError and hide every other failure behind the same message.
				throw new SlugNotFoundError( slug );
			for( let query of ql.subQueries(schema.type, obj["id"]) ){
				const subRows = await ql.query<any>( query, vars );
				//"acl":[{"role":{"id":33,"name":"Opc Gateway Permissions","deleted":null},"identity":{"id":1}}]}
				let [property, propValue] = Object.entries(subRows)[0];
				if( !obj[property] )
					obj[property] = [...<[]>propValue];
				else
					obj[property] = obj[property].concat( propValue );
			}
		}
		return {
			row: obj,
			schema: schema,
			routing: routing
		};
	}
	routeStore = inject( RouteStore );
}