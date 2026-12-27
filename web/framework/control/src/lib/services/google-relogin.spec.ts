//Silent Google re-login on session expiry (reviews/todo.md §7): GoogleAuthService owns the GIS prompt machinery and
//AuthStore renews a lapsed Google session in place, ProtoService sending the refused request again with the fresh session.
import { TestBed } from '@angular/core/testing';
import { AuthStore } from './auth-store';
import { GoogleAuthService, googleClientIdKey, googleSignedOutKey, googleSignInScript } from './google-auth-service';
import { EProvider, User, UserJson } from 'jde-spa';
import { fakeJwt, flush, silence } from 'jde-spa/testing';
import { sessionServer, SocketProtoService } from 'jde-framework/testing';

const makeJwt = ( email:string )=>fakeJwt( {email, name:'Test User', picture:'p', exp:4102444800, iss:'https://accounts.google.com'} );
const freshJwt = makeJwt( 'fresh@example.com' );

//Google's scripts as loaded:  jsdom fetches none, so a script element would never settle.
class LoadedGoogleAuth extends GoogleAuthService{
	protected override loadScript():Promise<void>{ return Promise.resolve(); }
}

//#484:  index.html carried Google's two scripts, so every page asked Google for them, a site with no Google sign-in included.
//initialize injects the sign-in library, once while it loads or has loaded, and `available` waits on its load.  The platform
//library is gone:  nothing used it.
describe( 'GoogleAuthService scripts', ()=>{
	const create = ()=>{
		const gis = { initialize: vi.fn(), prompt: vi.fn(), renderButton: vi.fn(), disableAutoSelect: vi.fn() };
		const scripts = ()=>[...document.head.querySelectorAll<HTMLScriptElement>( 'script' )].filter( s=>s.src==googleSignInScript );
		//the latest injected settles, and the library defines its global as it loads
		const settle = ( event:'load'|'error' )=>{
			if( event=='load' )
				vi.stubGlobal( 'google', { accounts:{ id:gis } } );
			scripts().at( -1 )!.dispatchEvent( new Event(event) );
		};
		return { service: new GoogleAuthService(), gis, scripts, settle };
	};
	beforeEach( ()=>localStorage.clear() );
	afterEach( ()=>{
		vi.unstubAllGlobals();
		document.head.querySelectorAll( 'script' ).forEach( s=>s.remove() );
	});

	it( 'asks Google for nothing until a client id arrives', async ()=>{
		const { service, scripts } = create();
		expect( service.available ).toBe( false );
		await expect( service.renewCredential() ).resolves.toBeNull();//no client id stored
		await expect( service.initialize('') ).rejects.toThrow( 'no google client id' );
		expect( scripts() ).toEqual( [] );
	});

	it( 'injects the sign-in library once, and is available when it has loaded', async ()=>{
		const { service, gis, scripts, settle } = create();
		const first = service.initialize( 'client-id' );
		const second = service.initialize( 'client-id' );
		expect( scripts().map(s=>s.src) ).toEqual( [googleSignInScript] );
		expect( scripts().every(s=>s.async) ).toBe( true );
		expect( service.available ).toBe( false );
		expect( gis.initialize ).not.toHaveBeenCalled();

		settle( 'load' );
		await Promise.all( [first, second] );
		expect( service.available ).toBe( true );
		expect( gis.initialize ).toHaveBeenCalledTimes( 1 );
		expect( gis.initialize.mock.lastCall![0].client_id ).toBe( 'client-id' );
		expect( localStorage.getItem(googleClientIdKey) ).toBe( 'client-id' );

		await service.initialize( 'client-id' );
		expect( gis.initialize ).toHaveBeenCalledTimes( 1 );
		expect( scripts() ).toHaveLength( 1 );
	});

	it( 'rejects, unavailable, when the sign-in library does not load, and injects it again at the next call', async ()=>{
		const { service, gis, scripts, settle } = create();
		const initialized = service.initialize( 'client-id' );
		settle( 'error' );
		await expect( initialized ).rejects.toThrow( 'did not load' );
		expect( service.available ).toBe( false );
		expect( gis.initialize ).not.toHaveBeenCalled();
		expect( ()=>service.renderButton(null) ).toThrow( 'google not defined' );

		const again = service.initialize( 'client-id' );
		expect( scripts() ).toHaveLength( 2 );
		settle( 'load' );
		await expect( again ).resolves.toBeUndefined();
		expect( service.available ).toBe( true );
		expect( gis.initialize ).toHaveBeenCalledTimes( 1 );
	});

	//auto_select on /login's prompt signs a returning user straight back in until the library hears of the sign-out.
	it( 'tells a loaded library of a sign-out', async ()=>{
		const { service, gis, settle } = create();
		const initialized = service.initialize( 'client-id' );
		settle( 'load' );
		await initialized;
		service.signOut();
		expect( gis.disableAutoSelect ).toHaveBeenCalledTimes( 1 );
		expect( localStorage.getItem(googleSignedOutKey) ).toBeNull();
	});

	it( 'tells the library of a sign-out from a page that never loaded it, once it loads', async ()=>{
		const { service, gis, scripts, settle } = create();
		service.signOut();
		expect( scripts() ).toEqual( [] );
		expect( localStorage.getItem(googleSignedOutKey) ).not.toBeNull();

		const initialized = service.initialize( 'client-id' );
		settle( 'load' );
		await initialized;
		expect( gis.disableAutoSelect ).toHaveBeenCalledTimes( 1 );
		expect( gis.initialize.mock.invocationCallOrder[0] ).toBeLessThan( gis.disableAutoSelect.mock.invocationCallOrder[0] );
		expect( localStorage.getItem(googleSignedOutKey) ).toBeNull();
		await service.initialize( 'client-id' );
		expect( gis.disableAutoSelect ).toHaveBeenCalledTimes( 1 );
	});

	it( 'a renewal with a stored client id loads them, and resolves null when they fail', async ()=>{
		const { service, gis, scripts, settle } = create();
		localStorage.setItem( googleClientIdKey, 'client-id' );
		const warn = silence();
		const renewal = service.renewCredential();
		expect( scripts() ).toHaveLength( 1 );
		settle( 'error' );
		await expect( renewal ).resolves.toBeNull();
		expect( gis.prompt ).not.toHaveBeenCalled();
		warn.mockRestore();
	});
});

describe( 'GoogleAuthService.renewCredential', ()=>{
	//credential and moment:  what GIS calls back with a credential, and with a prompt's outcome - the latest callbacks it was given
	const create = ()=>{
		const gis = { initialize: vi.fn(), prompt: vi.fn(), renderButton: vi.fn() };
		vi.stubGlobal( 'google', { accounts:{ id:gis } } );
		return {
			service: new LoadedGoogleAuth(),
			gis,
			credential: ( r:any )=>gis.initialize.mock.lastCall![0].callback( r ),
			moment: ( m:any )=>gis.prompt.mock.lastCall![0]( m )
		};
	};
	beforeEach( ()=>{
		localStorage.clear();
		localStorage.setItem( googleClientIdKey, 'client-id' );
	});
	afterEach( ()=>vi.unstubAllGlobals() );

	it( 'resolves the credential the prompt produces', async ()=>{
		const { service, gis, credential } = create();
		const p = service.renewCredential();
		await flush();//the scripts' load
		expect( gis.prompt ).toHaveBeenCalledTimes( 1 );
		credential( {credential:'tok'} );
		await expect( p ).resolves.toBe( 'tok' );
	});

	it( 'coalesces concurrent renewals into one prompt', async ()=>{
		const { service, gis, credential } = create();
		const p1 = service.renewCredential();
		const p2 = service.renewCredential();
		expect( p2 ).toBe( p1 );
		await flush();
		expect( gis.prompt ).toHaveBeenCalledTimes( 1 );
		credential( {credential:'tok'} );
		await expect( p2 ).resolves.toBe( 'tok' );
		//settled - the next renewal starts a fresh prompt
		const p3 = service.renewCredential();
		expect( p3 ).not.toBe( p1 );
		await flush();
		expect( gis.prompt ).toHaveBeenCalledTimes( 2 );
		credential( {credential:'tok2'} );
		await expect( p3 ).resolves.toBe( 'tok2' );
	});

	it( 'a skipped moment is a normal null outcome, not an error', async ()=>{
		const { service, moment } = create();
		const p = service.renewCredential();
		await flush();
		moment( {isSkippedMoment:()=>true} );
		await expect( p ).resolves.toBeNull();
	});

	it( 'a dismissal resolves null - except credential_returned, which precedes the credential callback', async ()=>{
		const { service, credential, moment } = create();
		const p = service.renewCredential();
		await flush();
		moment( {isSkippedMoment:()=>false, isDismissedMoment:()=>true, getDismissedReason:()=>'credential_returned'} );
		credential( {credential:'tok'} );//the dismissal must not have settled null first
		await expect( p ).resolves.toBe( 'tok' );

		const p2 = service.renewCredential();
		await flush();
		moment( {isSkippedMoment:()=>false, isDismissedMoment:()=>true, getDismissedReason:()=>'cancel_called'} );
		await expect( p2 ).resolves.toBeNull();
	});

	it( 'resolves null without prompting when the login page has never cached a client id', async ()=>{
		const { service, gis } = create();
		localStorage.removeItem( googleClientIdKey );
		await expect( service.renewCredential() ).resolves.toBeNull();
		expect( gis.prompt ).not.toHaveBeenCalled();
	});

	it( 'the timeout backstop resolves null when no moment callback ever fires', async ()=>{
		const { service } = create();
		vi.useFakeTimers();//the backstop is the service's own timer
		try{
			const p = service.renewCredential();
			vi.advanceTimersByTime( GoogleAuthService.renewalTimeoutMs );
			await expect( p ).resolves.toBeNull();
		}
		finally{ vi.useRealTimers(); }
	});

	it( 'a credential with no pending renewal dispatches to the interactive handler', async ()=>{
		const { service, credential } = create();
		const handler = vi.fn();
		service.credentialHandler = handler;
		await service.initialize( 'client-id' );
		credential( {credential:'tok'} );
		expect( handler ).toHaveBeenCalledWith( 'tok' );
	});
});

//A service before a server whose sessions are `live`, for whoever is stored, and a Google whose prompt gives `renewed`.
const create = ( live:Record<string,boolean>, stored:UserJson[], renewed:string|null=null )=>{
	localStorage.clear();
	const googleAuth = { renewCredential: vi.fn<()=>Promise<string|null>>( async ()=>renewed ) };
	TestBed.configureTestingModule( {providers: [{provide: GoogleAuthService, useValue: googleAuth}]} );
	const authStore = TestBed.inject( AuthStore ), server = sessionServer( {stale: true, ...live} );
	stored.forEach( user=>authStore.append( user ) );
	return { authStore, googleAuth, server, logout: vi.spyOn( authStore, 'logout' ), service: new SocketProtoService( authStore, {http: server.http} ) };
};
const googleUser = [new User( makeJwt('stale@example.com') ), {sessionId: 'stale'}] as UserJson[];
const bob = [{id: 'bob', provider: EProvider.OpcServer, sessionId: 'stale'}] as UserJson[];
//the session was used on this page, then the hub restarted
const restarted = async ( ...args:Parameters<typeof create> )=>{
	const y = create( ...args );
	await y.service.get( 'first' );
	y.server.sessions.delete( 'stale' );
	return y;
};
const since = ( server:ReturnType<typeof sessionServer> )=>server.sent().slice( 2 );//the check and the first request left out

describe( 'ProtoService GET on 401', ()=>{
	beforeEach( ()=>{ silence( 'log' ); silence( 'warn' ); } );
	afterEach( ()=>{ vi.restoreAllMocks(); localStorage.clear(); } );

	it( 'renews a Google session in place and asks again with it', async ()=>{
		const { authStore, googleAuth, logout, server, service } = await restarted( {}, googleUser, freshJwt );
		await expect( service.get('data') ).resolves.toBe( 'data' );
		expect( since( server ) ).toEqual( ['GET data stale', `POST login Bearer ${freshJwt}`, 'GET data opened1'] );
		expect( googleAuth.renewCredential ).toHaveBeenCalledTimes( 1 );
		expect( logout ).not.toHaveBeenCalled();
		expect( authStore.user() ).toMatchObject( {sessionId: 'opened1', jwt: freshJwt} );//identity refreshed alongside the session
	});

	it( 'asks again as nobody where the prompt gave no credential', async ()=>{
		const { googleAuth, logout, server, service } = await restarted( {}, googleUser );
		await expect( service.get('data') ).resolves.toBe( 'data' );
		expect( since( server ) ).toEqual( ['GET data stale', 'GET serverSettings -', 'GET data opened1'] );
		expect( googleAuth.renewCredential ).toHaveBeenCalledTimes( 1 );
		expect( logout ).toHaveBeenCalledTimes( 1 );
	});

	it( 'never prompts for a password user', async ()=>{
		const { authStore, googleAuth, service } = await restarted( {}, bob, freshJwt );
		await expect( service.get('data') ).resolves.toBe( 'data' );
		expect( googleAuth.renewCredential ).not.toHaveBeenCalled();
		expect( authStore.isLoggedIn() ).toBe( false );
	});

	//Each service held its own renewal, so a page's two each signed in and one's session was left behind (reviews/angular-review4.md #21).
	it( 'renews once for the requests refused together, another service\'s included', async ()=>{
		const { authStore, googleAuth, server, service } = await restarted( {}, googleUser );
		const other = new SocketProtoService( authStore, {http: server.http} );
		let resolveCredential!:( c:string|null )=>void;
		googleAuth.renewCredential.mockImplementation( ()=>new Promise<string|null>( r=>resolveCredential=r ) );
		const all = Promise.all( [service.get('a'), service.get('b'), other.get('c')] );
		await flush();//all three 401s in before the credential
		resolveCredential( freshJwt );
		await expect( all ).resolves.toEqual( ['a', 'b', 'c'] );
		expect( googleAuth.renewCredential ).toHaveBeenCalledTimes( 1 );
		expect( server.sent('login') ).toHaveLength( 1 );
	});

	it( 'opens one session for the anonymous requests refused together', async ()=>{
		const { authStore, server, service } = await restarted( {stale: false}, [{sessionId: 'stale'}] );
		const other = new SocketProtoService( authStore, {http: server.http} );
		await expect( Promise.all( [service.get('a'), service.get('b'), other.get('c')] ) ).resolves.toEqual( ['a', 'b', 'c'] );
		expect( since( server ).filter( r=>r.startsWith('GET serverSettings') ) ).toEqual( ['GET serverSettings -'] );
	});

	it( 'signs out on a second 401, with no second prompt, and the last stands', async ()=>{
		const { googleAuth, logout, server, service } = await restarted( {}, googleUser, freshJwt );
		server.answer.mockRejectedValue( {status: 401} );//whatever the session
		await expect( service.get('data') ).rejects.toMatchObject( {status: 401} );
		expect( since( server ) ).toEqual( ['GET data stale', `POST login Bearer ${freshJwt}`, 'GET data opened1', 'GET serverSettings -', 'GET data opened2'] );
		expect( googleAuth.renewCredential ).toHaveBeenCalledTimes( 1 );
		expect( logout ).toHaveBeenCalledTimes( 1 );
	});

	it( 'binds an open socket to the renewed session', async ()=>{
		const { service } = await restarted( {}, googleUser, makeJwt('stale@example.com') );
		service.connect();
		service.acked( 5 );
		await service.answer( 'sessionId' );
		await service.get( 'data' );
		expect( service.wire(1) ).toEqual( [{sessionId: 'stale'}, {sessionId: 'opened1'}] );
	});

	//A hub restart 401s every open window.  One renewed the session they share, and the next, which Google gave nothing, signed
	//both out (tws-reviews/m2-web.md #1).
	it( 'takes the session another window stored while the prompt was up, and signs no one out', async ()=>{
		const { authStore, googleAuth, logout, server, service } = await restarted( {theirs: true}, googleUser );
		googleAuth.renewCredential.mockImplementation( async ()=>{ authStore.append( {sessionId: 'theirs'} ); return null; } );
		await expect( service.get('data') ).resolves.toBe( 'data' );
		expect( server.sent('data') ).toEqual( ['GET data stale', 'GET data theirs'] );
		expect( logout ).not.toHaveBeenCalled();
		expect( authStore.user()?.sessionId ).toBe( 'theirs' );
	});

	it( 'asks Google nothing where the session was replaced before the 401 came', async ()=>{
		const { authStore, googleAuth, server, service } = await restarted( {theirs: true}, googleUser, freshJwt );
		const y = service.get( 'data' );
		await Promise.resolve();//one turn:  the request is out, and its 401, which flush would wait for, is not in
		server.answer.mockResolvedValue( 'data' );
		authStore.append( {sessionId: 'theirs'} );
		await expect( y ).resolves.toBe( 'data' );
		expect( googleAuth.renewCredential ).not.toHaveBeenCalled();
		expect( server.sent('data').at( -1 ) ).toBe( 'GET data theirs' );
	});
});

//reviews/m3-closing.md #22:  a mutation went out with the stored session and a 401 back - the hub restarted, the tab idled past
///http/timeout, the laptop changed network - was only reported:  the stale session stayed, and every Save repeated the 401 until
//some unrelated read happened to renew it.  A POST now takes GET's policy:  renew a Google session and retry once;  an
//anonymous session retries anonymously;  a signed-in user who cannot be renewed is signed out and the mutation is refused,
//never re-run as anonymous.
describe( 'ProtoService POST on 401', ()=>{
	beforeEach( ()=>{ silence( 'log' ); silence( 'warn' ); } );
	afterEach( ()=>{ vi.restoreAllMocks(); localStorage.clear(); } );
	const save = ( service:SocketProtoService )=>service.postRaw( 'graphql', {q: 1} );

	it( 'renews a Google session and sends the mutation once more with it', async ()=>{
		const { server, service } = await restarted( {}, googleUser, makeJwt('stale@example.com') );
		await expect( save(service) ).resolves.toBe( 'graphql' );
		expect( server.sent('graphql') ).toEqual( ['POST graphql stale', 'POST graphql opened1'] );
	});

	it( 'refuses it where Google renewed another account\'s', async ()=>{
		const { server, service } = await restarted( {}, googleUser, freshJwt );
		await expect( save(service) ).rejects.toMatchObject( {status: 401} );
		expect( server.sent('graphql') ).toEqual( ['POST graphql stale'] );
	});

	it( 'sends an anonymous session\'s again as nobody', async ()=>{
		const { authStore, server, service } = await restarted( {stale: false}, [{sessionId: 'stale'}] );
		await expect( save(service) ).resolves.toBe( 'graphql' );
		expect( server.sent('graphql') ).toEqual( ['POST graphql stale', 'POST graphql opened1'] );
		expect( authStore.user()?.sessionId ).toBe( 'opened1' );
	});

	it( 'signs out a user it cannot renew and refuses the mutation', async ()=>{
		const { logout, server, service } = await restarted( {}, bob );
		await expect( save(service) ).rejects.toMatchObject( {status: 401} );
		expect( logout ).toHaveBeenCalledTimes( 1 );
		expect( server.sent('graphql') ).toHaveLength( 1 );//never re-run as anonymous
	});

	//an idle tab's Save, whose session /serverSettings says has ended:  sent on as nobody it would run as nobody
	it( 'never sends as nobody the mutation of a user whose session is found ended before it goes', async ()=>{
		const { authStore, server, service } = create( {}, bob );
		server.sessions.delete( 'stale' );
		await expect( save(service) ).rejects.toMatchObject( {status: 401} );
		expect( server.sent('graphql') ).toEqual( [] );
		expect( authStore.isLoggedIn() ).toBe( false );
	});

	//another window's renewal, sign-in or sign-out, which this one hears of while its POST is out
	const meanwhile = async ( change:( authStore:AuthStore )=>void )=>{
		const y = create( {theirs: true}, bob );
		await y.service.get( 'first' );
		y.server.answer.mockImplementationOnce( async ()=>{ change( y.authStore ); y.logout.mockClear(); throw {status: 401}; } );
		return y;
	};

	it( 'sends it again with the session another window renewed for the same user', async ()=>{
		const { logout, server, service } = await meanwhile( authStore=>authStore.append( {sessionId: 'theirs'} ) );
		await expect( save(service) ).resolves.toBe( 'graphql' );
		expect( server.sent('graphql').at( -1 ) ).toBe( 'POST graphql theirs' );
		expect( logout ).not.toHaveBeenCalled();
	});

	it( 'refuses the mutation where another user signed in meanwhile, and leaves them signed in', async ()=>{
		const { authStore, logout, server, service } = await meanwhile( authStore=>authStore.append( {id: 'alice', sessionId: 'theirs'} ) );
		await expect( save(service) ).rejects.toMatchObject( {status: 401} );
		expect( server.sent('graphql') ).toHaveLength( 1 );
		expect( logout ).not.toHaveBeenCalled();
		expect( authStore.identity() ).toBe( 'alice' );
	});

	it( 'refuses the mutation where the user signed out meanwhile', async ()=>{
		const { server, service } = await meanwhile( authStore=>authStore.logout() );
		await expect( save(service) ).rejects.toMatchObject( {status: 401} );
		expect( server.sent('graphql') ).toHaveLength( 1 );//never re-run as anonymous
	});
});