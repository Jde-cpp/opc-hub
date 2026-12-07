import { inject, Injectable } from '@angular/core';
import { ActivatedRouteSnapshot, CanActivate, CanActivateChild, GuardResult, Router, RouterStateSnapshot } from '@angular/router';
import { IENVIRONMENT, isNoAccess, loginPath, noAccessPath } from 'jde-spa';
import { AccessService } from './access-service';
import { RightsStore, RouteNeeds } from './rights-store';

//Whether the visitor may read what a route's page shows (#232).  The route's own data names it:  `view`, the resources it
//takes Read on, each `schema/slug`, and `viewAny`, where one of several does;  a `:param` in one is the url's.  A route that
//names none is open - the login page, the help, and a page that gathers several tables in tiles or tabs and says each one's
//refusal in place.
//Refused, who has not signed in goes to the login page with the url, which comes back to it;  who has, or a site that offers
//no sign-in, to the No access page, which says what it takes.  Nothing here is the gate:  the server refuses what it would
//have, and what can not be known from here - or fails - passes.
@Injectable( {providedIn: 'root'} )
export class AuthGuard implements CanActivate, CanActivateChild{
	#access = inject( AccessService );
	#rights = inject( RightsStore );
	#router = inject( Router );
	#environment = inject( IENVIRONMENT, {optional: true} );

	async canActivate( route:ActivatedRouteSnapshot, state:RouterStateSnapshot ):Promise<GuardResult>{
		try{
			const needs = AuthGuard.needs( route );
			if( !needs )
				return true;
			const missing = await this.#rights.missing( needs, this.#onNoAccess() );
			if( !missing.length )
				return true;
			if( !this.#access.isLoggedIn() && this.#environment?.get<boolean>( 'login' )!==false )//read after the store:  its request drops a session that died
				return this.#router.createUrlTree( ['/'+loginPath], {queryParams: {next: state.url}} );
			const any = !!needs.any?.length && missing.every( key=>needs.any!.includes(key) );
			return this.#router.createUrlTree( ['/'+noAccessPath], {queryParams: {next: state.url, needs: missing.join( ',' ), ...(any ? {any: 1} : {})}} );
		}
		catch( e ){//a throw is a NavigationError, which takes the url out of Recently visited
			console.warn( `Could not check the rights for '${state.url}' - opening it.`, e );
			return true;
		}
	}
	canActivateChild( route:ActivatedRouteSnapshot, state:RouterStateSnapshot ):Promise<GuardResult>{ return this.canActivate( route, state ); }

	//The route's own data, not what an empty-path child inherits of its parent's, and the params of every route above it:  a
	//child's own lack its parent's.  `$new`, the unsaved row a list's Add opens, reads nothing:  who may create and not read
	//keeps the form, and so does a first server connection, added before there is anyone to sign in as.
	static needs( route:ActivatedRouteSnapshot ):RouteNeeds|undefined{
		const data = route.routeConfig?.data;
		const view:string[]|undefined = data?.['view'], viewAny:string[]|undefined = data?.['viewAny'];
		if( !view?.length && !viewAny?.length || Object.values( route.params ).includes('$new') )
			return undefined;
		const params:Record<string,string> = Object.assign( {}, ...route.pathFromRoot.map( r=>r.params ) );
		const fill = ( key:string )=>key.replace( /:(\w+)/g, ( _, name:string )=>params[name] ?? '' );
		return { all: view?.map( fill ), any: viewAny?.map( fill ) };
	}
	//Try again, or a link pressed on the No access page:  the rights are read again, whatever is held.
	#onNoAccess():boolean{
		let route = this.#router.routerState.snapshot.root;
		while( route.firstChild )
			route = route.firstChild;
		return !!route.routeConfig && isNoAccess( route.routeConfig );
	}
}