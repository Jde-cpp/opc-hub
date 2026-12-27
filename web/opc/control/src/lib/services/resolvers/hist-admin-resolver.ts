import { inject, Injectable } from '@angular/core';
import { ActivatedRouteSnapshot, createUrlTreeFromSnapshot, Resolve, RouterStateSnapshot } from '@angular/router';
import { RouteItem, RouteStore } from 'jde-spa';
import { DetailResolver, DetailRoute, ResolverExit, ResolverExits, SlugNotFoundError } from 'jde-framework';
import { GATEWAY_SERVICE } from '../gateway-service';
import { GatewayDetailData } from './client-resolver';
import { GatewayListKind, gatewayListRoute } from '../../pages/gateway-detail/gateway-list-route';

//A template's or a group's row for its page (#337), a machine's or a reason's (#404) and a flow's (#455), under the gateway page's
//`templates/:slug`, `groups/:slug`, `machines/:slug`, `reasons/:slug` and `flows/:slug` routes, each naming its kind in its data, as
//ClientResolver resolves a connection's:  the gateway is the url's, the row is DetailResolver's query of the gateway's table, and
//the siblings are the rows the page's list put in the RouteStore under `<page url>/<kind>` (GatewayHistList).  The sidenav's
//parent is the page itself ('.'), so a sibling link is `./<kind>/<slug>` from the sidenav's route, which is the page's.  A route
//under a row's own, a machine's `machines/:slug/oee` (#405), names its segment as `data.suffix`, and its siblings are the other
//rows' pages of that segment.
@Injectable()
export class HistAdminResolver implements Resolve<GatewayDetailData<any>>{
	#gatewayService = inject( GATEWAY_SERVICE );
	#routeStore = inject( RouteStore );
	#exits = inject( ResolverExits );

	resolve( route:ActivatedRouteSnapshot, state:RouterStateSnapshot ):Promise<GatewayDetailData<any>>{ return this.#load( route, this.#exits.start(state.url) ); }

	async #load( route:ActivatedRouteSnapshot, exit:ResolverExit ):Promise<GatewayDetailData<any>>{
		const kind = <GatewayListKind>route.data['kind'];
		const slug = route.paramMap.get( 'slug' )!;
		const parent = route.parent!;
		const instance = parent.url[parent.url.length-1].path;
		const parentUrl = parent.url.map( s=>s.path ).join( '/' );
		const suffix = route.data['suffix'] ? `/${route.data['suffix']}` : '';
		try{
			if( suffix && slug=='$new' )
				throw new SlugNotFoundError( slug );//a page of a row's figures, not of the row:  a new one has none (reviews/angular-review4.md #23)
			const gateway = await this.#gatewayService.gateway( instance );
			const list = gatewayListRoute( kind );
			const siblings = this.#routeStore.getChildren( `${parentUrl}/${kind}` ).map( s=>new RouteItem( {path: `${kind}/${s.path}${suffix}`, title: s.title} ) );
			const routing = new DetailRoute( `${kind}/${slug}${suffix}`, siblings.find( s=>s.path==`${kind}/${slug}${suffix}` )?.title, siblings, new RouteItem( {path: '.', title: instance} ) );
			routing.tableSettings = list.tableSettings;
			return { ...await DetailResolver.load( gateway, list.collectionName, slug, routing, null ), gateway };//null vars, as the gateway's other detail sends
		}
		catch( e ){
			return exit.failed( e, `Could not load '${slug}'`, createUrlTreeFromSnapshot(route, suffix ? ['../..'] : ['..']) );//<page>/<kind>, which redirects to the page:  '..' drops one segment, the suffix's under a row's own
		}
	}
}