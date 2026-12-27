import { TestBed } from '@angular/core/testing';
import { DetailRoute, SnackbarService, SlugNotFoundError } from 'jde-framework';
import { Gateway, GATEWAY_SERVICE } from '../gateway-service';
import { OpcStore } from '../opc-store';
import { ClientResolver } from './client-resolver';
import { Blank } from 'jde-spa/testing';
import { openRoute, slugQl, snackbarStub } from 'jde-framework/testing';

//review3 L14: ClientResolver.load drifted from DetailResolver.load - it never got the null guard.  The server answers
//{"data":{"serverConnection":null}} for a slug it does not have, and the null then TypeError'd on obj["id"] in the
//subQueries loop, so a missing row and a malformed query arrived at the catch as the same throw.
describe( 'ClientResolver.load', ()=>{
	const routing = new DetailRoute( 'plc1', undefined, [], <any>{path:'.', title:'gw'} );
	const snackbar = snackbarStub() as unknown as SnackbarService;
	const opcStore = { getConnection: async ()=>({}) } as unknown as OpcStore;

	const gateway = ( querySingle:()=>Promise<any> )=>(<unknown>slugQl( querySingle, {collection: 'serverConnections', type: 'ServerConnection', subQueries: ()=>['opcSessions{count}'], query: async ()=>({opcSessions: []})} )) as Gateway;

	it( 'throws SlugNotFoundError for a row the server does not have', async ()=>{
		const ql = gateway( async ()=>null );
		await expect( ClientResolver.load(ql, opcStore, 'plc1', routing, snackbar) ).rejects.toBeInstanceOf( SlugNotFoundError );
	} );

	it( 'lets a real query failure through as itself', async ()=>{
		const ql = gateway( async ()=>{ throw new Error("(500)malformed query"); } );
		//the point of the guard: this must NOT be reported as "slug not found"
		await expect( ClientResolver.load(ql, opcStore, 'plc1', routing, snackbar) ).rejects.not.toBeInstanceOf( SlugNotFoundError );
	} );

	it( 'still resolves a row that exists', async ()=>{
		const ql = gateway( async ()=>({id: 4, slug: 'plc1'}) );
		const data = await ClientResolver.load( ql, opcStore, 'plc1', routing, snackbar );
		expect( data.row.id ).toBe( 4 );
		expect( data.row.opcSessions ).toEqual( [] );
	} );

	it( 'skips the query for $new', async ()=>{
		const querySingle = vi.fn();
		const data = await ClientResolver.load( gateway(querySingle as any), opcStore, '$new', routing, snackbar );
		expect( querySingle ).not.toHaveBeenCalled();
		expect( data.row ).toEqual( {} );
	} );
} );

//review3 C1: the body is DetailResolver.load now.  These pin what delegating must NOT have changed - the gateway query
//still carries no `variables` param, and the opcStore fetch is still Client-specific and still non-fatal.
describe( 'ClientResolver.load delegation', ()=>{
	const routing = new DetailRoute( 'plc1', undefined, [], <any>{path:'.', title:'gw'} );
	const snackbar = snackbarStub() as unknown as SnackbarService;

	const row = ()=>vi.fn( async ( _ql:string, _vars:any )=>({id: 4, slug:'plc1'}) );
	const spyGateway = ( querySingle = row() )=>(<unknown>slugQl( querySingle,
		{collection: 'serverConnections', type: 'ServerConnection', slugQuery: ( _s:any, slug:string )=>`serverConnection(slug:"${slug}")`, query: async ()=>({})} )) as Gateway;

	it( 'sends no variables, as the gateway query always has', async ()=>{
		const querySingle = row();
		await ClientResolver.load( spyGateway(querySingle), {getConnection: async ()=>({})} as unknown as OpcStore, 'plc1', routing, snackbar );
		expect( querySingle ).toHaveBeenCalledTimes( 1 );
		expect( querySingle.mock.calls[0][1] ).toBeNull();//NOT DetailResolver's default {} - ql() appends `&variables=` for anything truthy
	} );

	//the caller's client takes gateway/sessions Read, and the demo's visitor was refused the whole row for it
	//(reviews-issue/487-demo-ops.md #5):  left out of the query, the route's settings as they came
	it( 'asks the row without the caller\'s client, however often it loads', async ()=>{
		const slugQuery = vi.fn( ( _s:any, slug:string, _excluded:string[] )=>`serverConnection(slug:"${slug}")` );
		const ql = (<unknown>slugQl( row(), {collection: 'serverConnections', type: 'ServerConnection', slugQuery, query: async ()=>({})} )) as Gateway;
		const own = new DetailRoute( 'plc1', undefined, [], <any>{path:'.', title:'gw'} );
		const store = {getConnection: async ()=>({})} as unknown as OpcStore;
		await ClientResolver.load( ql, store, 'plc1', own, snackbar );
		await ClientResolver.load( ql, store, 'plc1', own, snackbar );
		expect( slugQuery.mock.calls.map( c=>c[2] ) ).toEqual( [["clientDiagnostics"], ["clientDiagnostics"]] );
		expect( own.tableSettings.excludedColumns ).toEqual( [] );
	} );

	it( 'resolves the row even when the server connection cannot be reached', async ()=>{
		const failing = { getConnection: async ()=>{ throw new Error("no route to host"); } } as unknown as OpcStore;
		const exception = vi.fn();
		const data = await ClientResolver.load( spyGateway(), failing, 'plc1', routing, {exception, error: vi.fn()} as unknown as SnackbarService );
		expect( data.row.id ).toBe( 4 );//a page that cannot reach the OPC server still has its connection row
		expect( data.row.server ).toBeUndefined();
		expect( data.row.serverError ).toBe( "no route to host" );//the Connection tab's not-connected state shows it after the toast has gone
		expect( exception ).toHaveBeenCalledWith( "Could not connect to server.", expect.any(Error) );
	} );

	it( 'never asks the opcStore for $new', async ()=>{
		const getConnection = vi.fn();
		await ClientResolver.load( spyGateway(), {getConnection} as unknown as OpcStore, '$new', routing, snackbar );
		expect( getConnection ).not.toHaveBeenCalled();
	} );
} );

//reviews/m3-closing.md #5:  the Connection tab answered from OpcStore's memoized describe, so after one success it never
//showed "Not connected" again - a server stopped since then still listed its old Application Name, Policy and Mode.  The
//tab describes fresh, with the real store, and a failure leaves the row's server unset and says why.
describe( 'ClientResolver.load on a connection described before', ()=>{
	const routing = new DetailRoute( 'plc1', undefined, [], <any>{path:'.', title:'gw'} );
	const describe = { connection: {id: 4, slug: 'plc1', name: 'PLC 1', url: 'opc.tcp://plc:4840', certificateUri: '', defaultBrowseNs: 1}, desc: {}, policy: '', mode: 'None', namespaces: [] };
	const gateway = ( serverUp:()=>boolean )=>(<unknown>slugQl( async ()=>({id: 4, slug: 'plc1'}), {collection: 'serverConnections', type: 'ServerConnection', slug: 'gw',
		query: async ( ql:string )=>{
			if( !ql.includes("serverDescription") )
				return {};
			if( !serverUp() )
				throw new Error( "BadServerNotConnected" );
			return describe;
		}
	} )) as Gateway;

	it( 'shows the server down rather than the last describe', async ()=>{
		const snackbar = snackbarStub() as unknown as SnackbarService;
		const store = TestBed.inject( OpcStore );
		let up = true;
		const ql = gateway( ()=>up );
		expect( (await ClientResolver.load(ql, store, 'plc1', routing, snackbar)).row.server ).toBeDefined();
		up = false;
		const data = await ClientResolver.load( ql, store, 'plc1', routing, snackbar );
		expect( data.row.server ).toBeUndefined();
		expect( data.row.serverError ).toContain( "BadServerNotConnected" );
	} );
} );

//reviews/m3-closing.md #25:  a removed connection's Recently visited tile stayed - the resolver redirects on failure, which the
//router reports as a NavigationCancel, not the NavigationError RecentVisits drops a page on.  It forgets the page itself, for
//a connection the gateway does not have;  a failed query is transient.
describe( 'ClientResolver on a connection that is gone', ()=>{
	const open = ( querySingle:()=>Promise<unknown>, gatewayDown=false )=>openRoute( {routes: [{ path: 'gateways/:gateway', children: [
		{ path: ':connection', component: Blank, providers: [ClientResolver], resolve: {pageData: ClientResolver} },
		{ path: '', component: Blank }
	]}], providers: [
		{ provide: GATEWAY_SERVICE, useValue: {gateway: async ()=>{ if( gatewayDown ) throw new Error( "Failed to fetch" ); return slugQl( querySingle, {collection: 'serverConnections', type: 'ServerConnection', slug: 'gw', query: async ()=>({})} ); }} },
		{ provide: OpcStore, useValue: {getConnection: async ()=>({})} }
	], url: '/gateways/gw/plc1'} );

	it( "forgets a removed connection's page, and still goes back to the gateway", async ()=>{
		const { router, forget } = await open( async ()=>null );
		expect( forget ).toHaveBeenCalledWith( '/gateways/gw/plc1' );
		expect( router.url ).toBe( '/gateways/gw' );
	} );

	it( 'keeps the page when the query merely failed', async ()=>{
		const { forget } = await open( async ()=>{ throw new Error( "(500)gateway error" ); } );
		expect( forget ).not.toHaveBeenCalled();
	} );
	//reviews/angular-review4.md #22:  the gateway was looked up ahead of the `try`, so the click did nothing, and as a
	//NavigationError it took the page off Recently visited
	it( 'says so when the gateway does not answer, and goes back to its page', async ()=>{
		const { router, forget, snackbar } = await open( async ()=>null, true );
		expect( snackbar.exception ).toHaveBeenCalledWith( "Could not load 'plc1'", expect.any(Error) );
		expect( forget ).not.toHaveBeenCalled();
		expect( router.url ).toBe( '/gateways/gw' );
	} );
} );