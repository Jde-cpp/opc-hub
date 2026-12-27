import { TestBed } from '@angular/core/testing';
import { RouteItem, RouteStore } from 'jde-spa';
import { GATEWAY_SERVICE } from '../gateway-service';
import { HistAdminResolver } from './hist-admin-resolver';
import { Blank } from 'jde-spa/testing';
import { openRoute, slugQl } from 'jde-framework/testing';

//The rows' pages under a gateway's, as the site routes them:  each list's bare url redirects to the page.
describe( 'HistAdminResolver', ()=>{
	afterEach( ()=>localStorage.clear() );
	const open = async ( url:string, row:unknown=null )=>{
		const gateway = slugQl( vi.fn( async ()=>row ), {collection: 'rows', type: 'Row'} );
		const page = ( path:string, kind:string, suffix?:string )=>({ path, component: Blank, providers: [HistAdminResolver], data: {kind, suffix}, resolve: {pageData: HistAdminResolver} });
		const list = ( path:string )=>({ path, pathMatch: <const>'full', redirectTo: '' });
		const opened = await openRoute( {routes: [{ path: 'apps/gateways/:instance', children: [
			{ path: '', component: Blank },
			list( 'groups' ), list( 'flows' ), list( 'machines' ),
			page( 'groups/:slug', 'groups' ), page( 'flows/:slug', 'flows' ), page( 'machines/:slug', 'machines' ), page( 'machines/:slug/oee', 'machines', 'oee' )
		]}], providers: [{ provide: GATEWAY_SERVICE, useValue: {gateway: async ()=>gateway} }], url,
			before: ()=>TestBed.inject( RouteStore ).setChildren( 'apps/gateways/gw/machines', [{path: 'filler', title: 'Filler'}, {path: 'capper', title: 'Capper'}] )} );
		return { ...opened, querySingle: gateway.querySingle, pageData: opened.leaf().data['pageData'] };
	};

	it( "resolves a row's page, and the page of its figures, with the other rows' same pages beside it", async ()=>{
		const { pageData } = await open( '/apps/gateways/gw/machines/filler/oee', {id: 1, slug: 'filler'} );
		expect( pageData.row.id ).toBe( 1 );
		expect( pageData.routing.title ).toBe( 'Filler' );
		expect( pageData.routing.siblings.map( ( s:RouteItem )=>s.path ) ).toEqual( ['machines/filler/oee', 'machines/capper/oee'] );
	} );
	it( 'opens a new row where the list has an Add', async ()=>{
		const { router, pageData, querySingle } = await open( '/apps/gateways/gw/groups/$new' );
		expect( router.url ).toBe( '/apps/gateways/gw/groups/$new' );
		expect( pageData.row ).toEqual( {} );
		expect( querySingle ).not.toHaveBeenCalled();
	} );
	//reviews/angular-review4.md #23:  each opened its page on a row with no id
	it( 'refuses a new flow, which the list makes with Create or Import', async ()=>{
		const { router, error } = await open( '/apps/gateways/gw/flows/$new' );
		expect( error ).toHaveBeenCalledWith( "There is no Add for flows." );
		expect( router.url ).toBe( '/apps/gateways/gw' );
	} );
	it( "refuses a new row's figures", async ()=>{
		const { router, error } = await open( '/apps/gateways/gw/machines/$new/oee' );
		expect( error ).toHaveBeenCalledWith( "Slug not found:  '$new'" );
		expect( router.url ).toBe( '/apps/gateways/gw' );
	} );
	it( "forgets a row that is gone, and goes back to the gateway's page", async ()=>{
		const { router, error, forget } = await open( '/apps/gateways/gw/machines/gone/oee' );
		expect( error ).toHaveBeenCalledWith( "Slug not found:  'gone'" );
		expect( forget ).toHaveBeenCalledWith( '/apps/gateways/gw/machines/gone/oee' );
		expect( router.url ).toBe( '/apps/gateways/gw' );
	} );
} );