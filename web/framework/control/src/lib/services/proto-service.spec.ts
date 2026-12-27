import { TestBed } from '@angular/core/testing';
import { HttpErrorResponse, HttpHeaders, HttpResponse } from '@angular/common/http';
import { of, Subject } from 'rxjs';
import { User, UserJson } from 'jde-spa';
import { IError, ProtoService } from './proto-service';
import { AuthStore } from './auth-store';
import { GoogleAuthService } from './google-auth-service';
import { fakeJwt, flush, silence } from 'jde-spa/testing';
import { anonymousAuthStore, sessionServer, SocketProtoService, TestProtoService } from 'jde-framework/testing';

class TestService extends TestProtoService{
	register( requestId:number ):Promise<unknown>{ return new Promise( (resolve,reject)=>this._callbacks.set(requestId, {resolve, reject} as any) ); }
}

describe( 'ProtoService.processError', ()=>{
	const create = ()=>{
		localStorage.clear();
		const authStore = TestBed.inject( AuthStore );
		authStore.append( {id: 'bob', sessionId: '1a2b'} );
		vi.spyOn( authStore, 'logout' );
		return { authStore, service: new TestService( authStore ) };
	};

	it( 'maps the wire exception into the rejection, statusCode as httpStatus', async ()=>{
		const { authStore, service } = create();
		const p = service.register( 7 );
		expect( service.processError( {what:'denied', code:0xabc, statusCode:403} as any, 7 ) ).toBe( true );
		const e = await p.catch( x=>x ) as {error:IError};
		expect( e.error ).toEqual( {requestId:7, message:'denied', sc:0xabc, httpStatus:403} );
		expect( authStore.logout ).not.toHaveBeenCalled();
	});

	it( 'a 401 logs the user out even when unhandled, same policy as the http path', async ()=>{
		const { authStore, service } = create();
		expect( service.processError( {what:'expired', code:0, statusCode:401} as any, 8 ) ).toBe( false );//no callback registered - the credential is stale regardless.
		await flush();//a Google session would be renewed first
		expect( authStore.logout ).toHaveBeenCalled();
	});

	//access-review3 #17: a denial is 403 now, not 401 - the server used to answer 401 for "lacks Administer" and this policy
	//logged the user out.  The complement of the case above: a 403 is a permission error, handled or not, never a logout.
	it( 'a 403 never logs the user out, even when unhandled', ()=>{
		const { authStore, service } = create();
		expect( service.processError( {what:'denied', code:0, statusCode:403} as any, 9 ) ).toBe( false );//no callback registered.
		expect( authStore.logout ).not.toHaveBeenCalled();
	});
});

//reviews/angular-review4.md #2, #3:  the socket is bound to a session, and only then sent what waits for it.  It used to be sent
//whatever the handshake came to, so a hub's restart left every subscribe refused for want of a session;  a socket the server
//numbered 0 was never bound at all;  and one bound as a guest stayed the guest's once somebody signed in.
describe( 'ProtoService binding its socket', ()=>{
	const google = ( email:string )=>new User( fakeJwt( {email, name: 'n', picture: 'p', exp: 4102444800, iss: 'https://accounts.google.com'} ) );
	const opened = ( sessionId:string )=>of( new HttpResponse( {body: {restSessionTimeout: "PT30M", active: false}, headers: new HttpHeaders( {Authorization: sessionId} )} ) );
	//a service with one request waiting on its first socket, for whoever `stored` is;  `renewed`:  the credential Google gives, if any
	const open = ( stored:UserJson|null={sessionId: '1a2b'}, {renewed=null, service: Service=SocketProtoService}:{renewed?:string|null; service?:typeof SocketProtoService}={} )=>{
		localStorage.clear();
		const googleAuth = { renewCredential: vi.fn( async ()=>renewed ) };
		TestBed.configureTestingModule( {providers: [{provide: GoogleAuthService, useValue: googleAuth}]} );
		const authStore = TestBed.inject( AuthStore );
		if( stored )
			authStore.append( stored );
		const http = { get: vi.fn( ()=>opened( 'minted' ) ), post: vi.fn( ()=>opened( 'fresh' ) ) };
		const service = new Service( authStore, {http: <any>http} );
		const waiting = service.sendPromise( {subscribe: 1}, "subscribe" );
		waiting.catch( ()=>{} );
		return { authStore, http, googleAuth, service, waiting };
	};
	const subscribe = { subscribe: 1 };
	beforeEach( ()=>{ silence( 'log' ); silence( 'error' ); } );
	afterEach( ()=>{ vi.restoreAllMocks(); localStorage.clear(); } );

	it( 'sends the handshake at the ack, and what waits once the server has taken it', async ()=>{
		const { service, waiting } = open();
		expect( service.wire( 1 ) ).toEqual( [] );
		service.acked( 7 );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: '1a2b'}] );
		await service.answer( 'sessionId' );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: '1a2b'}, subscribe] );
		await service.answer( 'subscribe' );
		await expect( waiting ).resolves.toBeNull();
		service.send( {next: 1}, "next" );
		expect( service.wire( 1 ).at( -1 ) ).toEqual( {next: 1} );//bound:  nothing waits
	} );

	it( 'binds the socket the server numbers 0, the first of its run', async ()=>{
		const { service } = open();
		service.acked( 0 );
		await service.answer( 'sessionId' );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: '1a2b'}, subscribe] );
	} );

	//angular-review3 #6:  the handshake is the subclass's to build, because the protos disagree - Opc.FromClient declares `string
	//session_id`, App.FromClient `uint32 session_id`
	it( 'lets a subclass build the handshake, and opens a session for a jwt first', async ()=>{
		class Numbered extends SocketProtoService{
			protected override authorizationMessage( id:string ){ return { sessionId: parseInt( id, 16 ) }; }
		}
		const { http, service } = open( google( 'a@x.com' ), {service: Numbered} );
		http.post.mockReturnValue( opened( '3c4d' ) );
		service.acked( 7 );
		await flush();
		expect( http.post.mock.calls.map( ( [url]:any[] )=>url ) ).toEqual( ['http://hub:1/login'] );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: 0x3c4d}] );
	} );

	it( 'opens a session over http where none is stored, which the page then holds', async ()=>{
		const { authStore, http, service } = open( null );
		service.acked( 7 );
		await flush();
		expect( ( <any[]>http.get.mock.calls[0] )[0] ).toBe( 'http://hub:1/serverSettings' );
		expect( authStore.user()?.sessionId ).toBe( 'minted' );
		await service.answer( 'sessionId' );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: 'minted'}, subscribe] );
	} );

	it( 'replaces an anonymous session the server no longer has', async ()=>{
		const { service } = open();
		service.acked( 7 );
		await service.refuse( 'sessionId', 404 );
		await flush();
		await service.answer( 'sessionId' );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: '1a2b'}, {sessionId: 'minted'}, subscribe] );
	} );

	it.each( [404, 401] )( 'renews a Google user\'s, who stays signed in, on a %i', async status=>{
		const user = google( 'a@x.com' );
		const { authStore, googleAuth, service } = open( {...user, sessionId: 'dead'}, {renewed: user.jwt} );
		service.acked( 7 );
		await service.refuse( 'sessionId', status );
		await flush();
		await service.answer( 'sessionId' );
		expect( googleAuth.renewCredential ).toHaveBeenCalledTimes( 1 );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: 'dead'}, {sessionId: 'fresh'}, subscribe] );
		expect( authStore.user() ).toMatchObject( {email: 'a@x.com', sessionId: 'fresh'} );
	} );

	it( 'signs out a user whose session can\'t be renewed, and goes on as nobody', async ()=>{
		const { authStore, service } = open( {id: 'bob', sessionId: 'dead'} );
		service.acked( 7 );
		await service.refuse( 'sessionId', 404 );
		await flush();
		await service.answer( 'sessionId' );
		expect( authStore.user()?.id ).toBeUndefined();
		expect( service.wire( 1 ) ).toEqual( [{sessionId: 'dead'}, {sessionId: 'minted'}, subscribe] );
	} );

	it( 'takes the session another window stored in the refused one\'s place, and signs no one out', async ()=>{
		const { authStore, service } = open( {id: 'bob', sessionId: 'dead'} );
		service.acked( 7 );
		authStore.append( {sessionId: 'theirs'} );
		await service.refuse( 'sessionId', 404 );
		await flush();
		await service.answer( 'sessionId' );
		expect( authStore.user()?.id ).toBe( 'bob' );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: 'dead'}, {sessionId: 'theirs'}, subscribe] );
	} );

	it( 'closes a socket whose session the server could not check, and keeps the session', async ()=>{
		const { authStore, service, waiting } = open( {id: 'bob', sessionId: '1a2b'} );
		service.acked( 7 );
		await service.refuse( 'sessionId', 503 );
		await expect( waiting ).rejects.toMatchObject( {error: {message: expect.stringContaining( "was lost" )}} );
		expect( service.sockets[0].isStopped ).toBe( true );
		expect( service.downs ).toHaveBeenCalledTimes( 1 );
		expect( authStore.user() ).toMatchObject( {id: 'bob', sessionId: '1a2b'} );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: '1a2b'}] );//never the subscribe
	} );

	it( 'closes a socket whose replaced session is refused too, rather than ask for ever', async ()=>{
		const { http, service, waiting } = open();
		service.acked( 7 );
		await service.refuse( 'sessionId', 404 );
		await flush();
		await service.refuse( 'sessionId', 404 );
		await expect( waiting ).rejects.toBeDefined();
		expect( service.downs ).toHaveBeenCalledTimes( 1 );
		expect( http.get ).toHaveBeenCalledTimes( 1 );//the one that opened it
	} );

	const bound = async ( stored?:UserJson, options={} )=>{
		const y = open( stored, options );
		y.service.acked( 7 );
		await y.service.answer( 'sessionId' );
		return y;
	};
	it( 'binds the same user\'s new session on the socket as it is, and holds what is sent meanwhile', async ()=>{
		const { authStore, service } = await bound( {id: 'bob', sessionId: '1a2b'} );
		authStore.append( {sessionId: '3c4d'} );
		service.send( {next: 1}, "next" );
		expect( service.wire( 1 ).slice( 2 ) ).toEqual( [{sessionId: '3c4d'}] );
		await service.answer( 'sessionId' );
		expect( service.wire( 1 ).slice( 2 ) ).toEqual( [{sessionId: '3c4d'}, {next: 1}] );
		expect( service.downs ).not.toHaveBeenCalled();
	} );

	it( 'takes a new socket for another user', async ()=>{
		const { authStore, service } = await bound();
		authStore.append( {id: 'bob', sessionId: '3c4d'} );
		expect( service.downs ).toHaveBeenCalledTimes( 1 );
		expect( service.sockets[0].isStopped ).toBe( true );
		service.send( {next: 1}, "next" );
		service.acked( 8 );
		await service.answer( 'sessionId' );
		expect( service.wire( 2 ) ).toEqual( [{sessionId: '3c4d'}, {next: 1}] );
	} );

	it( 'closes a user\'s socket as they sign out', async ()=>{
		const { authStore, service } = await bound( {id: 'bob', sessionId: '1a2b'} );
		authStore.logout();
		expect( service.downs ).toHaveBeenCalledTimes( 1 );
		expect( service.sockets[0].isStopped ).toBe( true );
		authStore.append( {id: 'bob', sessionId: '3c4d'} );//with no socket open, nothing to bind
		expect( service.sockets ).toHaveLength( 1 );
	} );

	//an anonymous 401:  the session is dropped, then the retry's answer stores the next
	it( 'waits out an anonymous session dropped, for the one stored next', async ()=>{
		const { authStore, http, service } = await bound();
		authStore.logout();
		await flush();
		expect( http.get ).not.toHaveBeenCalled();
		expect( service.wire( 1 ) ).toHaveLength( 2 );
		authStore.append( {sessionId: '3c4d'} );
		expect( service.wire( 1 ).at( -1 ) ).toEqual( {sessionId: '3c4d'} );
		expect( service.downs ).not.toHaveBeenCalled();
	} );

	it( 'renews a Google session a request on the socket is refused for', async ()=>{
		const user = google( 'a@x.com' );
		const { authStore, service, waiting } = await bound( {...user, sessionId: '1a2b'}, {renewed: user.jwt} );
		await service.refuse( 'subscribe', 401 );
		await expect( waiting ).rejects.toMatchObject( {error: {httpStatus: 401}} );
		await flush();
		expect( authStore.user() ).toMatchObject( {email: 'a@x.com', sessionId: 'fresh'} );
		expect( service.wire( 1 ).at( -1 ) ).toEqual( {sessionId: 'fresh'} );
	} );

	//A socket lost with its handshake unanswered rejects it, and that released the backlog:  by then the next socket's, whose sends
	//went out ahead of its own handshake (tws-reviews/m2-web.md #3).
	it( 'holds the next socket\'s sends for its own handshake where one is lost in its', async ()=>{
		const { service } = open();
		service.downs.mockImplementationOnce( ()=>service.send( {again: 1}, "again" ) );//as a service does for who still listens
		service.acked( 7 );
		service.sockets[0].error( new Error( "lost" ) );
		await flush();
		expect( service.sockets ).toHaveLength( 2 );
		expect( service.wire( 1 ) ).toEqual( [{sessionId: '1a2b'}] );
		expect( service.wire( 2 ) ).toEqual( [] );
		service.acked( 8 );
		await service.answer( 'sessionId' );
		expect( service.wire( 2 ) ).toEqual( [{sessionId: '1a2b'}, {again: 1}] );
	} );
} );

//A message the codec refuses - a uint32 field given a larger number - was encoded only as the backlog was flushed, and the throw
//stopped the flush partway:  its request never settled, and those queued after it were never sent (tws-reviews/m4-web.md #4).
describe( 'ProtoService and a message it cannot encode', ()=>{
	class Queueing extends TestProtoService{
		constructor(){
			super( Object.assign( anonymousAuthStore(), {user: ()=>({sessionId: '1a2b'})} ) as unknown as AuthStore, {codec: {
				create: ()=>({messages: []}),
				encode: ( t:{messages:{requestId:number, id?:number, sessionId?:string}[]} )=>{
					const big = t.messages.find( m=>( m.id ?? 0 )>0xFFFF_FFFF );
					if( big )
						throw new Error( `invalid uint32: ${big.id}` );//as @bufbuild's assertUInt32
					return { finish: ()=>Uint8Array.from( t.messages.filter( m=>!m.sessionId ).map( m=>m.requestId ) ) };
				}
			}} );
		}
		socket = new Subject<Uint8Array>();
		protected override openSocket(){ return this.socket; }
		//the server's ack, and its answer to the handshake
		async bound(){
			this.processCommonMessage( {requestId: 0, ack: 7}, 0 );
			const handshake = [...this._callbacks.keys()].at( -1 )!;
			this.processCommonMessage( {requestId: handshake}, handshake );
			await flush();
		}
	}
	const open = ()=>{
		const service = new Queueing(), sent = vi.fn<( bytes:Uint8Array )=>void>();
		service.socket.subscribe( sent );
		return { service, requestIds: ()=>sent.mock.calls.flatMap( ([bytes])=>[...bytes] ) };
	};
	beforeEach( ()=>silence( 'log' ) );
	afterEach( ()=>vi.restoreAllMocks() );

	it( 'rejects it before the socket is up, and sends those queued after it once it is', async ()=>{
		const { service, requestIds } = open();
		const first = service.sendPromise( {id: 1}, "first" );
		const refused = service.sendPromise( {id: 99999999999}, "refused" );
		const last = service.sendPromise( {id: 2}, "last" );
		expect( requestIds() ).toEqual( [] );//queued for the socket's ack
		await expect( refused ).rejects.toThrow( "invalid uint32: 99999999999" );
		await service.bound();
		expect( requestIds() ).toEqual( [1, 3] );
		service.processCommonMessage( {requestId: 1}, 1 );
		service.processCommonMessage( {requestId: 3}, 3 );
		await expect( first ).resolves.toBeNull();
		await expect( last ).resolves.toBeNull();
		service.socket.complete();
	} );

	it( 'rejects it with the socket up, rather than throwing', async ()=>{
		const { service, requestIds } = open();
		service.connect();
		await service.bound();
		let refused!:Promise<unknown>;
		expect( ()=>{ refused = service.sendPromise( {id: 99999999999}, "refused" ); } ).not.toThrow();
		await expect( refused ).rejects.toThrow( "invalid uint32: 99999999999" );
		service.send( {id: 2}, "next" );
		expect( requestIds() ).toEqual( [3] );//the handshake was 1
		service.socket.complete();
	} );
} );

//review3 L12: sendTransmission dumped every outgoing transmission with an unconditional console.log - so the handshake
//printed the session id, the credential the socket authenticates with, past the log.sockRequests gate the rest of the
//class honours.
describe( 'ProtoService.sendTransmission logging', ()=>{
	class LogService extends TestProtoService{
		setLog( sockRequests:boolean ){ this.log.sockRequests = sockRequests; }
		get flags(){ return this.log; }
	}
	const handshake = { messages: [{requestId: 1, sessionId: "deadbeefcafe"}, {requestId: 2, jwt: "ey.token.sig"}] };
	const logged = ()=>vi.mocked( console.log ).mock.calls.map( ([m])=>String(m) );
	beforeEach( ()=>silence( 'log' ) );
	afterEach( ()=>vi.restoreAllMocks() );

	it( 'never puts the session id or the jwt on the console', ()=>{
		const service = new LogService();
		service.setLog( true );//the redaction, whatever the build's default
		service.sendTransmission( handshake );
		expect( logged().join('\n') ).not.toContain( "deadbeefcafe" );
		expect( logged().join('\n') ).not.toContain( "ey.token.sig" );
		expect( logged().join('\n') ).toContain( "<redacted>" );
	} );

	it( 'honours log.sockRequests', ()=>{
		const service = new LogService();
		service.setLog( false );
		service.sendTransmission( handshake );
		expect( logged() ).toEqual( [] );
	} );

	//reviews/angular-refactor.md B15:  every build logged every request
	it( 'logs no request in a release build', ()=>{
		vi.stubGlobal( 'ngDevMode', false );
		try{
			const service = new LogService();
			expect( service.flags ).toMatchObject( {sockRequests: false, restRequests: false, restResults: false, subRequest: false} );
			service.sendTransmission( handshake );
			expect( logged() ).toEqual( [] );
		}
		finally{ vi.unstubAllGlobals(); }
	} );
} );


//A17:  the host-mismatch warning is the setter's, once for every product - it was the Gateway's and OpcServer's constructors' twice.
describe( 'ProtoService.instances', ()=>{
	class Named extends TestService{ protected override get product(){ return "Gateway"; } }
	it( 'warns of a host other than the page\'s, naming the product, and not of a loopback one', ()=>{
		const warn = silence();
		const service = new Named();
		service.instances = [{host: location.hostname, port: 1968, instanceName: 'here'}, {host: 'localhost', port: 1969, instanceName: 'loop'}];
		expect( warn ).not.toHaveBeenCalled();
		service.instances = [{host: 'plc7.example', port: 1968, instanceName: 'far'}];
		expect( warn ).toHaveBeenCalledTimes( 1 );
		expect( warn.mock.calls[0][0] ).toMatch( /^Gateway 'far' is registered at host 'plc7\.example' but the app is served from / );
		warn.mockRestore();
	} );
} );

//reviews/angular-review4.md #14:  a page's first requests waited in one queue, sent one after another, and the first to fail failed
//those behind it, never sent - a watch list's rows of a server that was up, behind one that was down.
it( 'ProtoService.get sends a page\'s first requests together, and each settles by itself', async ()=>{
	localStorage.clear();
	const server = sessionServer( {a1b2: false} ), authStore = TestBed.inject( AuthStore );
	authStore.append( {sessionId: 'a1b2'} );
	const service = new TestProtoService( authStore, {http: server.http} );
	service.instances = [{host: location.hostname, port: 1967} as any];
	let fail!:( e:unknown )=>void;
	server.answer.mockImplementation( async path=>path=='down' ? new Promise( (_,reject)=>fail=reject ) : path );
	const down = service.get( 'down' ), up = service.get( 'up' );
	await expect( up ).resolves.toBe( 'up' );//with the first still out
	fail( new HttpErrorResponse( {status: 504} ) );
	await expect( down ).rejects.toMatchObject( {status: 504} );
	expect( server.sent() ).toEqual( ['GET serverSettings a1b2', 'GET down a1b2', 'GET up a1b2'] );
	localStorage.clear();
} );

//reviews/angular-review4.md #8:  a `#` in a slug or a NodeId cut the query short, a `&` ended it, and a `+` was read as a space
it( "ProtoService.ql sends the text's every character", async ()=>{
	const service = new TestProtoService(), get = vi.spyOn( service, 'get' ).mockResolvedValue( {data: {}} );
	const text = `group( slug:${JSON.stringify( 'A+1#2&3%41 "é"\\' )} ){ id }`, vars = {id: 'ns=2;s=A+1#2&3%41'};
	await service.ql( {text, vars} );
	const sent = new URL( get.mock.calls[0][0], 'http://hub/' );
	expect( [...sent.searchParams] ).toEqual( [['query', `{${text}}`], ['variables', JSON.stringify( vars )]] );
	expect( sent.hash ).toBe( '' );
} );

//A required enum column's type is NON_NULL and nameless, its enum the ofType:  its values were asked for and kept under that
//missing name, and a second required enum of another type was skipped as though already read.
describe( 'ProtoService.schemaWithEnums', ()=>{
	it( 'reads each enum once, under its own name, a required column\'s as a nullable one\'s', async ()=>{
		const values = ( ...names:string[] )=>names.map( (name, id)=>({id, name}) );
		const answer = vi.fn( ( _ql:string, vars:{type:string} ):unknown=>vars.type=="Widget"
			? {__type: {fields: [
				{name: 'provider', type: {kind: 'NON_NULL', name: null, ofType: {kind: 'ENUM', name: 'Provider'}}},
				{name: 'fallback', type: {kind: 'ENUM', name: 'Provider'}},
				{name: 'state', type: {kind: 'NON_NULL', name: null, ofType: {kind: 'ENUM', name: 'State'}}},
				{name: 'name', type: {kind: 'SCALAR', name: 'String'}}
			]}}
			: {__type: {enumValues: vars.type=="Provider" ? values( 'Google', 'Key' ) : values( 'On', 'Off' )}} );
		class Service extends TestProtoService{
			override async query<Y>( ql:string, vars?:any ):Promise<Y>{ return answer( ql, vars ) as Y; }
		}
		const schema = await new Service().schemaWithEnums( 'Widget' );
		expect( answer.mock.calls.map( ([, vars])=>vars.type ) ).toEqual( ['Widget', 'Provider', 'State'] );
		expect( Object.fromEntries( [...schema.enums].map( ([type, v])=>[type, v.map( e=>e.name )] ) ) ).toEqual( {Provider: ['Google', 'Key'], State: ['On', 'Off']} );
	} );
} );

//Chrome's back/forward cache kept a page left by a full load alive with its socket open:  the gateway kept its subscriptions, and
//their asks on items other pages share, until the page came back to a socket Chrome closed then (reviews-issue/419-watch.md W1).
describe( 'ProtoService and the back/forward cache', ()=>{
	class SocketService extends TestProtoService{
		socket = new Subject<Uint8Array>();
		protected override openSocket(){ return this.socket; }
	}
	const transition = ( type:'pagehide'|'pageshow', persisted:boolean )=>window.dispatchEvent( Object.assign( new Event(type), {persisted} ) );
	beforeEach( ()=>silence( 'log' ) );
	afterEach( ()=>vi.restoreAllMocks() );

	it( 'closes an open socket as the page goes into the cache, and reloads the page it comes back as', ()=>{
		const reload = vi.spyOn( ProtoService, 'reloadPage' ).mockImplementation( ()=>{} );
		const service = new SocketService();
		service.connect();
		transition( 'pagehide', false );//an unload:  the browser closes the socket itself
		expect( service.socket.isStopped ).toBe( false );
		transition( 'pagehide', true );
		expect( service.socket.isStopped ).toBe( true );
		transition( 'pageshow', true );
		expect( reload ).toHaveBeenCalledTimes( 1 );
	} );

	it( 'keeps the quick return of a page that had no socket open, or one already closed', ()=>{
		const reload = vi.spyOn( ProtoService, 'reloadPage' ).mockImplementation( ()=>{} );
		new SocketService();
		transition( 'pagehide', true );
		transition( 'pageshow', true );
		const closed = new SocketService();
		closed.connect();
		closed.socket.error( new Error( "lost" ) );
		transition( 'pagehide', true );
		transition( 'pageshow', true );
		transition( 'pageshow', false );//a first load
		expect( reload ).not.toHaveBeenCalled();
	} );
} );