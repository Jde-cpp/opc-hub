import { TestBed } from '@angular/core/testing';
import { RouteItem, RouteStore, User, UserJson } from 'jde-spa';
import { fakeJwt, silence } from 'jde-spa/testing';
import { AuthStore, ISessionServer } from './auth-store';
import { GoogleAuthService } from './google-auth-service';

const google = ( email:string )=>fakeJwt( {email, name: "A B", exp: 2000000000, iss: "https://accounts.google.com"} );
const otherWindow = ( key:string|null, newValue:string|null )=>window.dispatchEvent( new StorageEvent('storage', {key, newValue}) );

//angular-review3 L3, reviews/angular-review4.md #16:  RouteStore caches the NAMES of the rows the last user browsed, which only a
//sign-out dropped:  a session that ended, another window's sign-out and a sign-in over the last left them to whoever came next.
describe( 'AuthStore drops the browsed route names', ()=>{
	beforeEach( ()=>localStorage.clear() );
	const browsed = ( ...stored:UserJson[] )=>{
		const authStore = TestBed.inject( AuthStore ), routeStore = TestBed.inject( RouteStore );
		stored.forEach( user=>authStore.append( user ) );
		routeStore.setChildren( 'users', [new RouteItem({title:'Alice', path:'alice', icon:''})] );
		return { authStore, kept: ()=>localStorage.getItem( 'users' )!==null && routeStore.entries().size==1 };
	};

	it( 'as their user signs out', ()=>{
		const { authStore, kept } = browsed( {id: 'bob', sessionId: 'a1'} );
		expect( kept() ).toBe( true );
		authStore.logout();
		expect( kept() ).toBe( false );
	} );
	it( 'as another window signs out, or signs somebody else in', ()=>{
		const { kept } = browsed( {id: 'bob', sessionId: 'a1'} );
		otherWindow( 'user', JSON.stringify( new User({id: 'alice', sessionId: 'b2'}) ) );
		expect( kept() ).toBe( false );
	} );
	it( 'as somebody else signs in over them, none of whose fields stay', ()=>{
		const { authStore, kept } = browsed( {id: 'opc\\bob', domain: 'opc', name: 'bob', sessionId: 'a1'} );
		authStore.signIn( new User(google('a@b.c')), 'b2' );
		expect( kept() ).toBe( false );
		expect( authStore.identity() ).toBe( 'a@b.c' );
		expect( authStore.user()?.domain ).toBeUndefined();
	} );
	it( 'not as the same user\'s session is renewed', ()=>{
		const { authStore, kept } = browsed( new User(google('a@b.c')), {sessionId: 'a1'} );
		authStore.signIn( new User(google('a@b.c')), 'b2' );
		expect( kept() ).toBe( true );
	} );
	it( 'not as a session nobody signed in to is replaced', ()=>{
		const { authStore, kept } = browsed( {sessionId: 'a1'} );
		authStore.logout();
		expect( kept() ).toBe( true );
	} );
} );

//Every request waits for the one session, which one of them checks or opens for the page (reviews/angular-review4.md #14, #21).  A
//page load asks /serverSettings whether the stored one is `active` - a signed-in one's, or the guest's (#483).  An anonymous session
//never is, and dropping it for that made every refresh of an anonymous page open another.
describe( 'AuthStore.settled', ()=>{
	const create = ( live:Record<string,boolean>, stored?:UserJson, {guest=false, renewed=null}:{guest?:boolean; renewed?:string|null}={} )=>{
		const googleAuth = { renewCredential: vi.fn( async ()=>renewed ) };
		TestBed.configureTestingModule( {providers: [{provide: GoogleAuthService, useValue: googleAuth}]} );
		const authStore = TestBed.inject( AuthStore );
		if( stored )
			authStore.append( stored );
		const sessions = new Map( Object.entries(live) );
		let opened = 0;
		const open = ( active:boolean )=>{ const id = `opened${++opened}`; sessions.set( id, active ); return id; };
		const server = {
			sessionSettings: vi.fn<ISessionServer['sessionSettings']>( async sessionId=>{
				const id = sessionId ?? open( guest );
				return { active: sessions.get( id )===true, timeout: 1800, opened: sessionId ? undefined : id };
			} ),
			openSession: vi.fn<ISessionServer['openSession']>( async ()=>open( true ) )
		};
		authStore.sessionsFrom( server );
		return { authStore, googleAuth, server };
	};
	beforeEach( ()=>{ localStorage.clear(); silence( 'log' ); silence( 'warn' ); } );
	afterEach( ()=>vi.restoreAllMocks() );

	it( 'opens one session on a first visit, for everyone waiting', async ()=>{
		const { authStore, server } = create( {} );
		await Promise.all( [authStore.settled(), authStore.settled()] );
		await authStore.settled();
		expect( server.sessionSettings.mock.calls ).toEqual( [[]] );
		expect( authStore.user()?.sessionId ).toBe( 'opened1' );
		expect( authStore.isGuest() ).toBe( false );
		expect( await authStore.isActive() ).toBe( false );
	} );
	it( 'names the first visit\'s session the guest\'s where the server says it is active', async ()=>{
		const { authStore } = create( {}, undefined, {guest: true} );
		await authStore.settled();
		expect( authStore.isGuest() ).toBe( true );
		expect( await authStore.isActive() ).toBe( true );
	} );
	it.each( [[false, 'an anonymous'], [true, 'a guest\'s']] )( 'keeps a session nobody signed in to, active %s', async active=>{
		const { authStore, server } = create( {a1: active}, {sessionId: 'a1'} );
		await authStore.settled();
		await authStore.settled();
		expect( server.sessionSettings.mock.calls ).toEqual( [['a1']] );
		expect( authStore.user()?.sessionId ).toBe( 'a1' );
		expect( authStore.isGuest() ).toBe( active );
	} );
	it( 'keeps a signed-in user\'s live session, which is no guest\'s', async ()=>{
		const { authStore } = create( {a1: true}, {id: 'bob', sessionId: 'a1'} );
		await authStore.settled();
		expect( authStore.user() ).toMatchObject( {id: 'bob', sessionId: 'a1'} );
		expect( authStore.isGuest() ).toBe( false );
	} );
	it( 'signs a Google user in again, with no prompt, where theirs has ended', async ()=>{
		const jwt = google( 'a@b.c' ), { authStore, googleAuth, server } = create( {}, new User({jwt, sessionId: 'a1'}) );
		await authStore.settled();
		expect( server.openSession.mock.calls ).toEqual( [[jwt]] );
		expect( authStore.user() ).toMatchObject( {email: 'a@b.c', sessionId: 'opened1'} );
		expect( googleAuth.renewCredential ).not.toHaveBeenCalled();
	} );
	it( 'has Google renew one whose jwt the server refuses too', async ()=>{
		const { authStore, server } = create( {}, new User({jwt: google( 'a@b.c' ), sessionId: 'a1'}), {renewed: google( 'a@b.c' )} );
		server.openSession.mockRejectedValueOnce( {status: 401} );
		await authStore.settled();
		expect( authStore.user() ).toMatchObject( {email: 'a@b.c', sessionId: 'opened1'} );
	} );
	it( 'signs out a password user whose session has ended, and goes on as nobody', async ()=>{
		const { authStore } = create( {}, {id: 'bob', sessionId: 'a1'} );
		await authStore.settled();
		expect( authStore.identity() ).toBeUndefined();
		expect( authStore.user()?.sessionId ).toBe( 'opened1' );
	} );
	it( 'asks again of a session unused past its timeout, and of one another window stored', async ()=>{
		const { authStore, server } = create( {a1: true, b2: true}, {id: 'bob', sessionId: 'a1'} );
		await authStore.settled();
		const now = Date.now();
		vi.spyOn( Date, 'now' ).mockReturnValue( now+1700*1000 );
		authStore.used( 'a1' );
		vi.spyOn( Date, 'now' ).mockReturnValue( now+3400*1000 );
		await authStore.settled();
		expect( server.sessionSettings ).toHaveBeenCalledTimes( 1 );
		vi.spyOn( Date, 'now' ).mockReturnValue( now+3600*1000 );
		await authStore.settled();
		otherWindow( 'user', JSON.stringify( new User({id: 'bob', sessionId: 'b2'}) ) );
		await authStore.settled();
		expect( server.sessionSettings.mock.calls ).toEqual( [['a1'], ['a1'], ['b2']] );
		expect( authStore.identity() ).toBe( 'bob' );
	} );
	//another window renewed it while /serverSettings was out:  the answer is the old session's, and dropping the new one signed both out
	it( 'keeps what was stored while it asked', async ()=>{
		const { authStore } = create( {b2: true}, {id: 'bob', sessionId: 'a1'} );
		const settled = authStore.settled();
		authStore.append( {sessionId: 'b2'} );
		await settled;
		expect( authStore.user() ).toMatchObject( {id: 'bob', sessionId: 'b2'} );
	} );
	it( 'keeps who signed in while it opened a session for nobody', async ()=>{
		const { authStore } = create( {b2: true} );
		const settled = authStore.settled();
		authStore.signIn( {id: 'bob'}, 'b2' );
		await settled;
		expect( authStore.user() ).toMatchObject( {id: 'bob', sessionId: 'b2'} );
	} );
	it( 'lets a stored session go as it is where the server does not say, and asks again for the next', async ()=>{
		const { authStore, server } = create( {a1: true}, {id: 'bob', sessionId: 'a1'} );
		server.sessionSettings.mockRejectedValueOnce( {status: 0} );
		expect( await authStore.isActive() ).toBeUndefined();
		expect( authStore.identity() ).toBe( 'bob' );
		expect( await authStore.isActive() ).toBe( true );
	} );
	it( 'rejects where no session could be opened, and opens one for the next to ask', async ()=>{
		const { authStore, server } = create( {} );
		server.sessionSettings.mockRejectedValueOnce( {status: 0} );
		await expect( authStore.settled() ).rejects.toMatchObject( {status: 0} );
		await authStore.settled();
		expect( authStore.user()?.sessionId ).toBe( 'opened1' );
	} );
} );

describe( 'AuthStore load', ()=>{
	beforeEach( ()=>localStorage.clear() );

	//a refresh signed a Google user in again with the stored jwt:  the constructor dropped the stored session.
	it( "keeps a Google user's session across a refresh", ()=>{
		const jwt = google( 'a@b.c' );
		const before = TestBed.inject( AuthStore );
		before.append( new User(jwt) );
		before.append( {sessionId:'92d9ab0b'} );

		const after = TestBed.runInInjectionContext( ()=>new AuthStore() );
		expect( after.user()?.sessionId ).toBe( '92d9ab0b' );
		expect( after.user()?.authorization ).toBe( '92d9ab0b' );
	} );
} );

//Each window read the stored user once, at load:  one renewed its session and the other kept the stale one.
describe( 'AuthStore across windows', ()=>{
	beforeEach( ()=>localStorage.clear() );

	it( "takes another window's session", ()=>{
		const jwt = google( 'a@b.c' );
		const authStore = TestBed.inject( AuthStore );
		authStore.append( new User({jwt, sessionId:'a1b2c3d4'}) );
		otherWindow( 'user', JSON.stringify(new User({jwt, sessionId:'0badf00d'})) );
		expect( authStore.user()?.sessionId ).toBe( '0badf00d' );
		expect( authStore.user()?.email ).toBe( 'a@b.c' );
	} );

	it( "follows another window's logout", ()=>{
		const authStore = TestBed.inject( AuthStore );
		authStore.append( {sessionId:'a1b2c3d4'} );
		otherWindow( 'user', null );
		expect( authStore.user() ).toBeUndefined();
	} );

	it( "tells who asked of each change, this window's and another's, until they leave", ()=>{
		const authStore = TestBed.inject( AuthStore );
		const seen:(string|undefined)[] = [];
		const forget = authStore.onChange( ()=>seen.push( authStore.user()?.sessionId ) );
		authStore.append( {sessionId:'a1b2c3d4'} );
		otherWindow( 'user', JSON.stringify(new User({sessionId:'0badf00d'})) );
		authStore.logout();
		forget();
		authStore.append( {sessionId:'a1b2c3d4'} );
		expect( seen ).toEqual( ['a1b2c3d4', '0badf00d', undefined] );
	} );

	it( "ignores another key", ()=>{
		const authStore = TestBed.inject( AuthStore );
		authStore.append( {sessionId:'a1b2c3d4'} );
		otherWindow( 'theme', 'dark' );
		expect( authStore.user()?.sessionId ).toBe( 'a1b2c3d4' );
	} );
} );