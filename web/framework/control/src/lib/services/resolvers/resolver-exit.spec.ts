import { inject, Injectable } from '@angular/core';
import { ActivatedRouteSnapshot, createUrlTreeFromSnapshot, Resolve, RouterStateSnapshot } from '@angular/router';
import { ResolverExits, SlugNotFoundError } from './resolver-exit';
import { Blank, flush } from 'jde-spa/testing';
import { openRoute } from 'jde-framework/testing';

//the page's read, which the test settles
@Injectable()
class Reads{
	reject!:( e:Error )=>void;
	readonly read = new Promise<string>( (_, reject)=>this.reject = reject );
}
@Injectable()
class SlowResolver implements Resolve<string>{
	#exits = inject( ResolverExits );
	#reads = inject( Reads );
	async resolve( route:ActivatedRouteSnapshot, state:RouterStateSnapshot ):Promise<string>{
		const exit = this.#exits.start( state.url );
		try{
			return await this.#reads.read;
		}
		catch( e ){
			return exit.failed( e, "Could not load the page.", createUrlTreeFromSnapshot(route, ['..']) );
		}
	}
}
//under way to a page whose read has not come back
async function open(){
	const opened = await openRoute( {routes: [
		{ path: 'home', component: Blank },
		{ path: 'list', component: Blank },
		{ path: 'list/:slug', component: Blank, providers: [SlowResolver], resolve: {pageData: SlowResolver} }
	], providers: [Reads], url: '/home'} );
	const reads = opened.harness.fixture.debugElement.injector.get( Reads );
	const opening = opened.router.navigateByUrl( '/list/a?tab=1' );
	await flush();
	return { ...opened, reads, opening };
}

describe( 'ResolverExit', ()=>{
	it( 'says what failed and goes to the page above', async ()=>{
		const { router, snackbar, forget, reads } = await open(), e = new Error( "(500)server error" );
		reads.reject( e );
		await flush( 3 );
		expect( snackbar.exception.mock.calls ).toEqual( [["Could not load the page.", e]] );
		expect( forget ).not.toHaveBeenCalled();//transient:  the page is still there
		expect( router.url ).toBe( '/list' );
	} );
	it( "says a missing row's own words, and forgets its page", async ()=>{
		const { router, snackbar, forget, reads } = await open();
		reads.reject( new SlugNotFoundError('a') );
		await flush( 3 );
		expect( snackbar.error.mock.calls ).toEqual( [["Slug not found:  'a'"]] );
		expect( snackbar.exception ).not.toHaveBeenCalled();
		expect( forget.mock.calls ).toEqual( [['/list/a']] );
		expect( router.url ).toBe( '/list' );
	} );

	//reviews/angular-review4.md #18:  the router drops a superseded resolver's answer, not its toast or its navigation
	it( 'says nothing and goes nowhere once the user has gone on to another page', async ()=>{
		const { router, snackbar, forget, reads, opening } = await open();
		await router.navigateByUrl( '/home?again=1' );
		expect( await opening ).toBe( false );
		reads.reject( new SlugNotFoundError('a') );
		await flush( 3 );
		expect( snackbar.error ).not.toHaveBeenCalled();
		expect( router.url ).toBe( '/home?again=1' );
		expect( forget.mock.calls ).toEqual( [['/list/a']] );//gone all the same
	} );
	it( 'nor while the page they went on to is still loading', async ()=>{
		const { router, snackbar, reads } = await open();
		router.navigateByUrl( '/list/b' );//the same read, which fails for both
		await flush();
		reads.reject( new Error("(500)server error") );
		await flush( 3 );
		expect( snackbar.exception ).toHaveBeenCalledTimes( 1 );//b's
		expect( router.url ).toBe( '/list' );
	} );
} );