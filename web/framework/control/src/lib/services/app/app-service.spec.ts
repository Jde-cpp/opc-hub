import { TestBed } from '@angular/core/testing';
import { HttpClient, provideHttpClient } from '@angular/common/http';
import { Observable, of, throwError } from 'rxjs';
import { AUTH_STORE, AuthStore } from '../auth-store';
import { GoogleAuthService } from '../google-auth-service';
import { EProvider, IENVIRONMENT } from 'jde-spa';
import { ETransport } from '../proto-service';
import { AppService } from './app-service';
import { ProfileService } from '../profile-service';
import { anonymousAuthStore } from 'jde-framework/testing';
import { silence } from 'jde-spa/testing';

const create = ( env:Record<string,any> = {} )=>{
	const values = { applicationServer: {host:'localhost', port:1967}, ...env };
	TestBed.configureTestingModule({ providers: [
		provideHttpClient(),
		{ provide: IENVIRONMENT, useValue: { get: ( key:string )=>(<any>values)[key] } },
		{ provide: AUTH_STORE, useValue: anonymousAuthStore() }
	]});
	return TestBed.runInInjectionContext( ()=>new AppService() );
};

//install-issues #2: the production environment leaves the host empty, and the service reaches the app server by the host the
//page was served from - so the installed site, served by IIS from any name, calls that name's 1967 rather than the browser's
//own localhost.  A loopback host resolves the same way (the development environment's); a registry name is kept.
describe( 'AppService host', ()=>{
	const pageHost = typeof location=="undefined" ? "localhost" : location.hostname;
	it( 'reaches the app server by the page host when the environment leaves it empty', ()=>{
		const service = create( {applicationServer:{host:"", port:1967}} );
		expect( service.instances[0].host ).toBe( pageHost );
		expect( service.instances[0].port ).toBe( 1967 );
	} );
	it( 'resolves the development environment\'s localhost the same way', ()=>{
		const service = create();
		expect( service.instances[0].host ).toBe( pageHost );
	} );
	it( 'keeps a host that names another machine', ()=>{
		const service = create( {applicationServer:{host:"hub", port:1967}} );
		expect( service.instances[0].host ).toBe( "hub" );
	} );
} );

//#484:  a null port is the page's own - a front answers for the hub there (config.json's applicationServer.port) - and the
//instances the hub names on a loopback host at its listener's port, the build's, its own process, are reached on it too.
//Another process on the box, an OpcServer at 1970, keeps its own, and so do the services built on what these answer.
describe( 'AppService port', ()=>{
	afterEach( ()=>vi.unstubAllGlobals() );
	const servers = [{host: 'localhost', port: 1967}, {host: 'gateway2', port: 1968}, {host: 'localhost', port: 1970}];
	const gateways = async ( applicationServer:Record<string,any> )=>{
		vi.stubGlobal( 'location', {protocol: 'https:', hostname: 'demo', host: 'demo', port: ''} );
		const service = create( {applicationServer} );
		(service as any).get = async ()=>({ servers });
		return { service, gateways: await service.gatewayInstances(), opcServers: await service.opcServerInstances() };
	};
	it( 'takes the page\'s port for a null one, for the hub and each instance of its process', async ()=>{
		const { service, gateways: found, opcServers } = await gateways( {host: "", port: null, listenerPort: 1967} );
		expect( service.instances[0] ).toEqual( {host: 'demo', port: 443} );
		expect( found ).toEqual( [{host: 'demo', port: 443}, {host: 'gateway2', port: 1968}, {host: 'demo', port: 1970}] );
		expect( opcServers ).toEqual( found );
		service.instances = [servers[2]];//a service's own setter, as an OpcServer's page sets it
		expect( service.instances[0] ).toEqual( {host: 'demo', port: 1970} );
		service.instances = [servers[0]];
		expect( service.instances[0] ).toEqual( {host: 'demo', port: 443} );
	} );
	it( 'takes a null port\'s listener as 1967 where the environment names none', async ()=>{
		const { service, gateways: found } = await gateways( {host: "", port: null} );
		expect( service.instances[0] ).toEqual( {host: 'demo', port: 443} );
		expect( found[0] ).toEqual( {host: 'demo', port: 443} );
	} );
	it( 'keeps a port the environment names, and the instances theirs', async ()=>{
		const { service, gateways: found } = await gateways( {host: "", port: 1967} );
		expect( service.instances[0] ).toEqual( {host: 'demo', port: 1967} );
		expect( found ).toEqual( [{host: 'demo', port: 1967}, {host: 'gateway2', port: 1968}, {host: 'demo', port: 1970}] );
	} );
} );

//The application server holds every session, and the gateway of a password's sign-in hears from it that one ended, so the sign-out
//goes to it whoever signed in, on this page load or another (reviews/angular-review4.md #12).
describe( 'AppService.logout', ()=>{
	const logout = async ( provider:EProvider, post:()=>Observable<unknown> = ()=>of( {} ) )=>{
		localStorage.clear();
		const signOut = vi.fn(), http = { post: vi.fn( ( _url:string, _body:unknown, _options:unknown )=>post() ) };
		TestBed.configureTestingModule({ providers: [
			{ provide: HttpClient, useValue: http },
			{ provide: IENVIRONMENT, useValue: { get: ( key:string )=>key=='applicationServer' ? {host: 'localhost', port: 1967} : undefined } },
			{ provide: AUTH_STORE, useExisting: AuthStore },
			{ provide: GoogleAuthService, useValue: { signOut } }
		]});
		const authStore = TestBed.inject( AuthStore );
		authStore.append( {id: 'bob', provider, sessionId: 'a1b2'} );//as a page load finds it stored
		await TestBed.inject( AppService ).logout();
		expect( http.post.mock.calls ).toEqual( [['http://localhost:1967/logout', {}, {headers: {Authorization: 'a1b2'}}]] );
		expect( authStore.user()?.authorization ).toBeNull();
		expect( authStore.isLoggedIn() ).toBe( false );
		return signOut;
	};
	//#484:  /login's prompt signs a Google user straight back in until Google's library hears of the sign-out.
	it( 'tells Google of a Google user\'s', async ()=>{
		expect( await logout(EProvider.Google) ).toHaveBeenCalledTimes( 1 );
	} );
	it( 'leaves Google alone for another provider\'s', async ()=>{
		expect( await logout(EProvider.OpcServer) ).not.toHaveBeenCalled();
	} );
	//review3 C12/L8: a logout whose round trip fails still has to drop the local session - the user was left logged in with
	//no feedback and no way out.
	it( 'clears the local session even when the server round trip rejects', async ()=>{
		const spy = silence( 'log' );
		await logout( EProvider.OpcServer, ()=>throwError( ()=>new Error('502') ) );
		expect( spy.mock.calls.some( ([m])=>String(m).includes('logout failed') && String(m).includes('502') ) ).toBe( true );
		spy.mockRestore();
	} );
} );

//The environment's `httpTransport` was Unsecure in both builds, so a page browsed as https://<hub>:1967 loaded and then
//called the hub over http and ws, which the browser blocks as mixed content.  The page's own protocol decides now.
describe( 'AppService transport', ()=>{
	afterEach( ()=>vi.unstubAllGlobals() );

	it( 'is plain for a page browsed over http', ()=>{
		const service = create();
		expect( service.transport ).toBe( ETransport.Unsecure );
		expect( service.urlWithTarget('graphql') ).toBe( 'http://localhost:1967/graphql' );
	} );

	it( 'is TLS for a page browsed over https, the REST calls and the socket alike', ()=>{
		vi.stubGlobal( 'location', {protocol: 'https:', hostname: 'localhost', host: 'localhost'} );
		const service = create();
		expect( service.transport ).toBe( ETransport.Secure );
		expect( service.urlWithTarget('graphql') ).toBe( 'https://localhost:1967/graphql' );
		expect( (service as any).socketUrl ).toBe( 'wss://localhost:1967' );
	} );
} );

//a hub registers under its own program name, so a gateway's page asks for both
describe( 'AppService.instancePKs', ()=>{
	it( 'answers each program from the one read', async ()=>{
		const service = create();
		const read = vi.fn( async ()=>[{instanceId: 3, instanceName: 'Hub', programName: 'Jde.OpcHub'}, {id: 4, instanceName: 'Other', programName: 'OpcGateway'}] );
		(service as any).queryArray = read;
		expect( await service.instancePKs( 'Hub', ['OpcGateway', 'OpcHub'] ) ).toEqual( [undefined, 3] );
		expect( read ).toHaveBeenCalledTimes( 1 );
		expect( await service.instancePK( 'Other', 'OpcGateway' ) ).toBe( 4 );
	} );
} );
//#232:  AccessService is an AppService of its own, and the historian and node Access tabs grant through the plain one, so
//jde-access' RightsStore reads one count of them all.
describe( 'AppService.changes', ()=>{
	const answering = ( service:AppService, post:()=>Promise<unknown> )=>{ (service as any).postQL = vi.fn( post ); return service; };
	it( 'counts a mutation landed through any instance', async ()=>{
		const service = answering( create(), async ()=>({}) ), other = answering( TestBed.runInInjectionContext( ()=>new AppService() ), async ()=>({}) );
		await other.mutate( 'restoreResource( id:1 )' );
		expect( [service.changes(), other.changes()] ).toEqual( [1, 1] );
		await service.mutate( 'deleteResource( id:1 )' );
		expect( other.changes() ).toBe( 2 );
	} );
	it( 'counts none that failed', async ()=>{
		const service = answering( create(), async ()=>{ throw new Error( 'refused' ); } );
		await expect( service.mutate( 'deleteResource( id:1 )' ) ).rejects.toThrow( 'refused' );
		expect( service.changes() ).toBe( 0 );
	} );
	//reviews/angular-review4.md #26:  each page visited writes one, and the next guard read the rights again for it
	it( "counts no write of the user's profile, which changes no right", async ()=>{
		create();
		const app = answering( TestBed.inject( AppService ), async ()=>({}) );
		await TestBed.inject( ProfileService ).save( 'recentVisits', '[]' );
		expect( app.postQL ).toHaveBeenCalledTimes( 1 );
		expect( app.changes() ).toBe( 0 );
	} );
} );