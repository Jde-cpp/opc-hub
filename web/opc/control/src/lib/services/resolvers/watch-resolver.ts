import { inject, Injectable } from '@angular/core';
import { ActivatedRouteSnapshot, createUrlTreeFromSnapshot, Resolve, RouterStateSnapshot } from '@angular/router';
import { RouteItem } from 'jde-spa';
import { ResolverExits } from 'jde-framework';
import { Gateway, GATEWAY_SERVICE } from '../gateway-service';

//The watch page's data (clients spec *Watch list*, #419), and the OEE dashboard's (#406):  the gateway the url names, and the
//sidenav's routing - the page under the gateway's, as the historian's pages sit (HistAdminResolver), by its route's path and its
//`data.summary`.  The rows are the page's own:  the watch list's the profile store's, the dashboard's the gateway's machines.
export type WatchPageData = { gateway:Gateway; routing:RouteItem };

@Injectable()
export class WatchResolver implements Resolve<WatchPageData>{
	#gatewayService = inject( GATEWAY_SERVICE );
	#exits = inject( ResolverExits );

	async resolve( route:ActivatedRouteSnapshot, state:RouterStateSnapshot ):Promise<WatchPageData>{
		const exit = this.#exits.start( state.url );
		const parent = route.parent!;
		const instance = parent.url[parent.url.length-1].path;
		const path = route.routeConfig!.path!, title:string = route.data['summary'];
		try{
			const gateway = await this.#gatewayService.gateway( instance );
			const self = new RouteItem( {path, title} );
			const routing = new RouteItem( {path, title, siblings: [self], parent: new RouteItem( {path: '.', title: instance} )} );
			return { gateway, routing };
		}
		catch( e ){//no gateway of that name - a stale bookmark - says so and lands on the gateway page, as the historian's pages do
			const label = /^.[a-z]/.test( title ) ? title[0].toLowerCase()+title.slice( 1 ) : title;//an acronym keeps its case
			return exit.failed( e, `Could not open the ${label} of '${instance}'.`, createUrlTreeFromSnapshot(route, ['..']) );
		}
	}
}