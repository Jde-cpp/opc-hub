import { ActivatedRouteSnapshot, createUrlTreeFromSnapshot, Resolve, RouterStateSnapshot } from '@angular/router';
import { inject, Injectable } from '@angular/core';
import { RouteItem, RouteStore } from 'jde-spa';
import { DetailResolver, DetailResolverData, DetailRoute, errorMessage, ResolverExit, ResolverExits, SnackbarService } from 'jde-framework';
import { Gateway, GATEWAY_SERVICE } from '../gateway-service';
import { ServerCnnctn } from '../../model/server-cnnctn';
import { OpcStore } from '../opc-store';

//A gateway's detail row with the gateway it was read from.  The page takes its gateway from here in onRow rather than once from the url:
//the router reuses the page when another gateway's row opens, and a row id means nothing on another gateway.
export type GatewayDetailData<T> = DetailResolverData<T> & { gateway:Gateway };

@Injectable()
export class ClientResolver implements Resolve<GatewayDetailData<ServerCnnctn>> {
	#exits = inject( ResolverExits );
	#gatewayService = inject( GATEWAY_SERVICE );

	resolve(route: ActivatedRouteSnapshot, state: RouterStateSnapshot):Promise<GatewayDetailData<ServerCnnctn>>{
		return this.loadProfile( route, this.#exits.start(state.url), route.paramMap.get("connection")! );
	}

	//The route is the only input:  everything user-facing calls one of these rows a connection ("Connections" tab,
	//"<name> - Connection" title, the serverConnections collection), and the sibling titles come from the RouteStore, so
	//there was nothing for the collection-display name this used to carry to feed.
	private async loadProfile( route: ActivatedRouteSnapshot, exit:ResolverExit, slug:string ):Promise<GatewayDetailData<ServerCnnctn>>{
		const parent = route.parent!;
		let gatewaySlug = parent.url[parent.url.length-1].path;
		let siblings = this.routeStore.getChildren( parent.url ).map( s=>new RouteItem({path:`${s.path}`, title:s.title}) );
		const routing = new DetailRoute(
			slug,
			siblings.find(s=>s.path==slug)?.title,
			siblings,
			new RouteItem({path:'.', title:parent.params["instance"]})
		);
		try{
			const ql = await this.#gatewayService.gateway( gatewaySlug );
			return { ...await ClientResolver.load( ql, this.opcStore, slug, routing, exit ), gateway: ql };//await inside try — without it, async failures skip the catch entirely
		}
		catch( e:unknown ){
			return exit.failed( e, `Could not load '${slug}'`, createUrlTreeFromSnapshot(route, ['..']) );
		}
	}

	//Delegates to DetailResolver.load instead of copying it (review3 C1).  The copy had already drifted - L14's null guard
	//had to be written here a second time - and the opcStore fetch below is the only part that was ever Client-specific.
	//`null` vars, not the default {}: that is what this query has always sent to the gateway.
	//The row leaves out the caller's client, which takes gateway/sessions Read beyond the connection's own and is refused without
	//it:  the demo's visitor had no connection's page.  The Server tab reads it by a query of its own (ServerDiagnostics).
	static async load( ql:Gateway, opcStore:OpcStore, slug:string, routing:DetailRoute, snackbar:Pick<SnackbarService,'exception'> ):Promise<DetailResolverData<ServerCnnctn>>{//snackbar:  the resolver's exit, so a connect that times out after the user went on says nothing
		const y = await DetailResolver.load<ServerCnnctn>( ql, "serverConnections", slug, routing, null, ["clientDiagnostics"] );
		if( slug && slug!="$new" ){
			try{
				y.row["server"] = await opcStore.getConnection( ql, slug, {fresh: true} );//the tab is where a user checks the connection:  never the page's memo of an earlier describe
			}
			catch( e ){ //can't connect, maybe bad settings.  The toast goes by; the row keeps the reason for the Connection tab's not-connected state.
				y.row["serverError"] = errorMessage( e );
				snackbar.exception( "Could not connect to server.", e );
			}
		}
		return y;
	}
	opcStore = inject( OpcStore );
	routeStore = inject( RouteStore );
}