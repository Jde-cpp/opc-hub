import { TestBed } from '@angular/core/testing';
import { HttpErrorResponse, provideHttpClient } from '@angular/common/http';
import { AppService, AUTH_STORE, AuthStore, ETransport } from 'jde-framework';
import { EProvider } from 'jde-spa';
import { Gateway, GatewayService } from './gateway-service';
import { OPC_STORE, OpcStore } from './opc-store';
import { anonymousAuthStore, sessionServer } from 'jde-framework/testing';
import { TestGateway } from 'jde-opc/testing';
import { ENodeClass, Variable } from '../model/node';
import { NodeId } from '../model/node-id';

const instances = [ {host:'localhost', port:1968, instanceName:'A'}, {host:'localhost', port:1969, instanceName:'B'} ];

//review3 L4: `gateway()` ended in `find(...)!`, so a url segment naming a gateway that is not registered - a stale
//bookmark, a renamed instance - resolved with `undefined`.  The miss only surfaced as "cannot read properties of
//undefined" inside the resolver's first query, with nothing naming the gateway that was asked for.
describe( 'GatewayService.gateway', ()=>{
	const configure = ( gatewayInstances:()=>Promise<any[]> )=>{
		TestBed.configureTestingModule({ providers: [
			provideHttpClient(),
			{ provide: AUTH_STORE, useValue: anonymousAuthStore() },
			{ provide: OPC_STORE, useValue: {} },
			{ provide: AppService, useValue: {transport: ETransport.Unsecure, gatewayInstances} }
		]});
		return TestBed.inject( GatewayService );
	};

	it( 'resolves a registered gateway', async ()=>{
		const service = configure( ()=>Promise.resolve(instances) );
		await service.gateways();
		expect( (await service.gateway('B')).slug ).toBe( 'B' );
	});

	it( 'rejects for an unregistered gateway, naming the ones that are', async ()=>{
		const service = configure( ()=>Promise.resolve(instances) );
		await service.gateways();
		await expect( service.gateway('nosuch') ).rejects.toThrow( /No gateway 'nosuch' is registered.*'A', 'B'/ );
	});

	//the queued path: the same miss, taken before gatewayInstances() has landed, used to resolve its awaiter with undefined.
	it( 'rejects a request queued before the instance lookup landed', async ()=>{
		let land:( instances:any[] )=>void;
		const service = configure( ()=>new Promise<any[]>( resolve=>{ land = resolve; } ) );
		const queued = service.gateway( 'nosuch' );
		land!( instances );
		await expect( queued ).rejects.toThrow( /No gateway 'nosuch' is registered/ );
	});

	//reviews/m3-closing.md #7:  after a failed instance lookup nothing ever settled a later gateway()/gateways() - /gateways
	//awaited forever, and a Retry could not help.  A later call looks the instances up again.
	it( 'looks the instances up again once a lookup has failed', async ()=>{
		const lookup = vi.fn().mockRejectedValueOnce( new HttpErrorResponse({status: 0}) ).mockResolvedValue( instances );
		const service = configure( lookup );
		await expect( service.gateways() ).rejects.toBeTruthy();
		const later = service.gateway( 'B' );
		const gaveUp = new Promise( resolve=>setTimeout(()=>resolve("still waiting"), 500) );//a deadline, not a wait:  the bug left `later` pending for good
		expect( await Promise.race([later.then(g=>g.slug), gaveUp]) ).toBe( 'B' );
		expect( lookup ).toHaveBeenCalledTimes( 2 );
	});

	it( 'still resolves a queued request that does name a registered gateway', async ()=>{
		let land:( instances:any[] )=>void;
		const service = configure( ()=>new Promise<any[]>( resolve=>{ land = resolve; } ) );
		const queued = service.gateway( 'B' );
		land!( instances );
		expect( (await queued).slug ).toBe( 'B' );
	});

	it( 'shares one lookup between the callers waiting on it', async ()=>{
		let land:( instances:any[] )=>void;
		const lookup = vi.fn( ()=>new Promise<any[]>( resolve=>{ land = resolve; } ) );
		const service = configure( lookup );
		const waiting = Promise.all( [service.gateways(), service.gateway('B'), service.gateway('A')] );
		land!( instances );
		const [gateways, b, a] = await waiting;
		expect( lookup ).toHaveBeenCalledTimes( 1 );
		expect( [gateways.length, b.slug, a.slug] ).toEqual( [2, 'B', 'A'] );
	});
});
//The session a password opens is stored with who it is, in one change.  A sign-in the gateway refuses says so, and is no session's 401.
describe( 'Gateway.login', ()=>{
	const create = ()=>{
		localStorage.clear();
		const authStore = TestBed.inject( AuthStore ), server = sessionServer();
		const gateway = new Gateway( {host: location.hostname, port: 1968, instanceName: 'B'} as any, ETransport.Unsecure, server.http, authStore, {} as OpcStore );
		return { authStore, gateway, server };
	};
	afterEach( ()=>localStorage.clear() );

	it( 'stores the user with the session it opened', async ()=>{
		const { authStore, gateway, server } = create();
		const changes:( string|undefined )[] = [];
		authStore.onChange( ()=>changes.push( authStore.identity() ) );
		await gateway.login( 'local', 'operator', 'secret' );
		expect( server.sent() ).toEqual( ['POST login -'] );
		expect( changes ).toEqual( ['local\\operator'] );
		expect( authStore.user() ).toMatchObject( {id: 'local\\operator', domain: 'local', name: 'operator', provider: EProvider.OpcServer, sessionId: 'opened1'} );
	} );
	it( 'rejects a password the server refuses, and asks once', async ()=>{
		const { authStore, gateway, server } = create();
		server.logins = false;
		await expect( gateway.login('local', 'operator', 'wrong') ).rejects.toMatchObject( {status: 401} );
		expect( server.sent() ).toEqual( ['POST login -'] );
		expect( authStore.isLoggedIn() ).toBe( false );
	} );
} );

//reviews-issue/416-address-space.md #4:  a Variable's page browsed `properties`, HasProperty alone, so a structured variable's members
//(HasComponent) were nowhere in the tree, though the search index reaches them.  It browses `children`, as every page does.
describe( 'Gateway.browseObjectsFolder', ()=>{
	class BrowseGateway extends TestGateway{
		queries:string[] = [];
		override async ql<Y>( q?:any ):Promise<Y>{
			this.queries.push( q.text );
			return <Y>{ node: {children: [
				{ns: 2, i: 21, name: 'speed', browse: {ns: 2, name: 'speed'}, nodeClass: ENodeClass.Variable, refType: {ns: 0, i: 47}, value: 3},
				{ns: 2, i: 22, name: 'EURange', browse: {ns: 0, name: 'EURange'}, nodeClass: ENodeClass.Variable, refType: {ns: 0, i: 46}}
			]} };
		}
	}
	it( "lists a Variable's member variables beside its properties", async ()=>{
		const g = new BrowseGateway();
		const motor = new Variable( <any>{ns: 2, i: 20, name: 'motor', browse: {ns: 2, name: 'motor'}} );
		const rows = await g.browseObjectsFolder( 'cn', motor, true );
		expect( g.queries[0] ).toContain( 'children{' );
		expect( g.queries[0] ).not.toContain( 'properties' );
		expect( rows.map( r=>r.name ) ).toEqual( ['speed', 'EURange'] );
		expect( rows.every( r=>r.parent===motor ) ).toBe( true );
	} );
} );

//reviews-issue/416-address-space.md #10:  one step for every Variable whose DataType is the server's own - a browsed row, or a node
//page's own Variable - so a deep link's select offers the values too.
describe( 'Gateway.resolveEnum', ()=>{
	class EnumGateway extends TestGateway{
		queries:string[] = [];
		override async ql<Y>( q?:any ):Promise<Y>{
			this.queries.push( q.text );
			if( q.text.includes( '7000' ) )
				throw new Error( 'BadNodeIdUnknown' );
			return <Y>{ __type: {name: 'DeviceHealthEnumeration', enumValues: [{id: 0, name: 'NORMAL'}, {id: 2, name: 'OFF_SPEC'}]} };
		}
	}
	const mode = ( i:number )=>new Variable( <any>{ns: 2, i: 30, name: 'mode', browse: {ns: 2, name: 'mode'}, dataType: {ns: 2, i}} );
	it( "reads a server's enumeration once, and leaves one it can't read a NodeId", async ()=>{
		const g = new EnumGateway(), v = mode( 6244 ), unknown = mode( 7000 ), plain = new Variable( <any>{ns: 2, i: 31, name: 'rpm', browse: {ns: 2, name: 'rpm'}, dataType: {i: 11}} );
		await g.resolveEnum( 'cn', v );
		expect( (<any>v.customDataType).enumValues.map( ( e:any )=>e.name ) ).toEqual( ['NORMAL', 'OFF_SPEC'] );
		await g.resolveEnum( 'cn', v );
		expect( g.queries ).toHaveLength( 1 );//an Enum already
		const log = vi.spyOn( console, 'log' ).mockImplementation( ()=>{} );
		await g.resolveEnum( 'cn', unknown );
		expect( unknown.customDataType ).toBeInstanceOf( NodeId );
		expect( log ).toHaveBeenCalled();
		await g.resolveEnum( 'cn', plain );//a namespace-0 type:  nothing to read
		expect( g.queries ).toHaveLength( 2 );
	} );
} );