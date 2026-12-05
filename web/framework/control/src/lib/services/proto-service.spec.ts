import { TestBed } from '@angular/core/testing';
import { HttpClient, HttpHeaders, HttpResponse } from '@angular/common/http';
import { of, Subject, throwError } from 'rxjs';
import { User } from 'jde-spa';
import { IError, ProtoService } from './proto-service';
import { AuthStore } from './auth-store';
import { fakeJwt, silence } from 'jde-spa/testing';
import { stubCodec, TestProtoService } from 'jde-framework/testing';

class TestService extends TestProtoService{
	register( requestId:number ):Promise<unknown>{ return new Promise( (resolve,reject)=>this._callbacks.set(requestId, {resolve, reject} as any) ); }
}

describe( 'ProtoService.processError', ()=>{
	const create = ()=>{
		const authStore = { logout: vi.fn() };
		return { authStore, service: new TestService( authStore as unknown as AuthStore ) };
	};

	it( 'maps the wire exception into the rejection, statusCode as httpStatus', async ()=>{
		const { authStore, service } = create();
		const p = service.register( 7 );
		expect( service.processError( {what:'denied', code:0xabc, statusCode:403} as any, 7 ) ).toBe( true );
		const e = await p.catch( x=>x ) as {error:IError};
		expect( e.error ).toEqual( {requestId:7, message:'denied', sc:0xabc, httpStatus:403} );
		expect( authStore.logout ).not.toHaveBeenCalled();
	});

	it( 'a 401 logs the user out even when unhandled, same policy as the http path', ()=>{
		const { authStore, service } = create();
		expect( service.processError( {what:'expired', code:0, statusCode:401} as any, 8 ) ).toBe( false );//no callback registered - the credential is stale regardless.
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

//angular-review3 #6:  the handshake message is the subclass's to build, because the protos disagree - Opc.FromClient
//declares `string session_id`, App.FromClient `uint32 session_id`.  The base used to hard-code the authorization string
//into the field, which threw @bufbuild's assertUInt32 on the App socket;  the catch released the backlog anyway, so the
//socket ran unauthenticated for the rest of its life.
class HandshakeService extends TestProtoService{
	constructor( authStore:AuthStore, private message?:( a:string )=>any ){
		super( authStore, {codec: stubCodec( ()=>({messages:[]}) )} );
	}
	override connect():void{}//no websocket in a unit test
	protected override authorizationMessage( authorization:string ):any|undefined{ return this.message ? this.message( authorization ) : super.authorizationMessage( authorization ); }
	handshake( socketId:number ):Promise<void>{ return this.sendAuthorization( socketId ); }
	get sent():any[]{ return this.backlog.flatMap( q=>q.transmission.messages ); }
	get id():number{ return this.socketId; }
}
const storeFor = ( authorization:string|null )=>({ user: ()=>({authorization}), logout: vi.fn() }) as unknown as AuthStore;

describe( 'ProtoService.sendAuthorization', ()=>{
	//not awaited:  sendPromise settles on the server's reply, and the socketId is released from that continuation.
	it( 'sends what authorizationMessage builds - the base keeps the string form Opc.FromClient declares', ()=>{
		const service = new HandshakeService( storeFor("1a2b") );
		service.handshake( 42 );
		expect( service.sent ).toEqual( [{requestId: 1, sessionId: "1a2b"}] );
		expect( service.id ).toBeFalsy();//the handshake goes out BEFORE the socketId releases the rest of the backlog
	});

	it( 'lets an override change the field - AppService hands over a uint32', ()=>{
		const service = new HandshakeService( storeFor("1a2b"), a=>({sessionId: parseInt(a,16)}) );
		service.handshake( 42 );
		expect( service.sent ).toEqual( [{requestId: 1, sessionId: 0x1a2b}] );
	});

	it( 'sends nothing when the credential cannot authenticate the socket, and still releases the backlog', async ()=>{
		const service = new HandshakeService( storeFor("Bearer ey.j.s"), ()=>undefined );
		await service.handshake( 7 );
		expect( service.sent ).toEqual( [] );
		expect( service.id ).toBe( 7 );
	});

	it( 'sends nothing when there is no authorization at all', async ()=>{
		const service = new HandshakeService( storeFor(null) );
		await service.handshake( 9 );
		expect( service.sent ).toEqual( [] );
		expect( service.id ).toBe( 9 );
	});
});

//A socket lost with its handshake unanswered rejects it, and that released the backlog:  by then the next socket's, whose sends
//went out ahead of its own handshake (tws-reviews/m2-web.md #3).
describe( 'ProtoService and a socket lost in its handshake', ()=>{
	class Reconnecting extends TestProtoService{
		constructor(){ super( storeFor("1a2b"), {codec: stubCodec( ()=>({messages:[]}) )} ); }
		sockets:Subject<Uint8Array>[] = [];
		sentOn = vi.fn<( socket:number )=>void>();
		protected override openSocket(){
			const socket = new Subject<Uint8Array>(), index = this.sockets.push( socket );
			socket.subscribe( {next: ()=>this.sentOn(index), error: ()=>{}} );
			return socket;
		}
		protected override handleConnectionError():void{//as a service does for who still listens
			if( this.sockets.length==1 )
				this.send( {subscribe: {}}, "subscribe" );
		}
		handshake( socketId:number ):Promise<void>{ return this.sendAuthorization( socketId ); }
		get id():number{ return this.socketId; }
	}
	beforeEach( ()=>{ silence( 'log' ); silence( 'error' ); } );
	afterEach( ()=>vi.restoreAllMocks() );

	it( 'holds the next socket\'s sends for its own handshake', async ()=>{
		const service = new Reconnecting();
		service.connect();
		const handshake = service.handshake( 7 );
		expect( service.sentOn.mock.calls ).toEqual( [[1]] );
		service.sockets[0].error( new Error("lost") );
		await handshake;
		expect( service.sockets.length ).toBe( 2 );
		expect( service.sentOn.mock.calls ).toEqual( [[1]] );
		expect( service.id ).toBeFalsy();//the next socket's ack names it
		service.sockets[1].complete();
	} );
} );

//A message the codec refuses - a uint32 field given a larger number - was encoded only as the backlog was flushed, and the throw
//stopped the flush partway:  its request never settled, and those queued after it were never sent (tws-reviews/m4-web.md #4).
describe( 'ProtoService and a message it cannot encode', ()=>{
	class Queueing extends TestProtoService{
		constructor(){
			super( undefined, {codec: {
				create: ()=>({messages: []}),
				encode: ( t:{messages:{requestId:number, id?:number}[]} )=>{
					const big = t.messages.find( m=>( m.id ?? 0 )>0xFFFF_FFFF );
					if( big )
						throw new Error( `invalid uint32: ${big.id}` );//as @bufbuild's assertUInt32
					return { finish: ()=>Uint8Array.from( t.messages.map( m=>m.requestId ) ) };
				}
			}} );
		}
		socket = new Subject<Uint8Array>();
		protected override openSocket(){ return this.socket; }
		acked( socketId:number ){ this.setSocketId( socketId ); }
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
		service.acked( 7 );
		expect( requestIds() ).toEqual( [1, 3] );
		await expect( refused ).rejects.toThrow( "invalid uint32: 99999999999" );
		service.processCommonMessage( {requestId: 1}, 1 );
		service.processCommonMessage( {requestId: 3}, 3 );
		await expect( first ).resolves.toBeNull();
		await expect( last ).resolves.toBeNull();
		service.socket.complete();
	} );

	it( 'rejects it with the socket up, rather than throwing', async ()=>{
		const { service, requestIds } = open();
		service.connect();
		service.acked( 7 );
		let refused!:Promise<unknown>;
		expect( ()=>{ refused = service.sendPromise( {id: 99999999999}, "refused" ); } ).not.toThrow();
		await expect( refused ).rejects.toThrow( "invalid uint32: 99999999999" );
		service.send( {id: 2}, "next" );
		expect( requestIds() ).toEqual( [2] );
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

//A page load asks /serverSettings whether the stored session is `active` - a signed-in one's, or the guest's (#483).  An anonymous
//session never is, and dropping it for that made every refresh of an anonymous page open another.  A first visit has none to ask
//about:  that call is minted one, carried back in its Authorization header as every route's is, and kept.
describe( 'ProtoService.loginWait', ()=>{
	const minted = "0badf00d";
	const load = ( stored:object, active:boolean )=>{
		localStorage.clear();
		const authStore = TestBed.inject( AuthStore );
		if( Object.keys(stored).length )
			authStore.append( stored );
		const get = vi.fn( (url:string, options:any)=>{
			const body = url.endsWith( "serverSettings" ) ? {restSessionTimeout:"P1D", active} : {};
			return of( options?.observe=="response" ? new HttpResponse({body, headers:new HttpHeaders({Authorization:minted})}) : body );
		} );
		const service = new TestProtoService( authStore, {http: {get} as unknown as HttpClient} );
		service.instances = [{host: location.hostname, port: 1967, instanceName: 'hub'} as any];
		const sent = ()=>get.mock.calls.filter( ([url])=>!url.endsWith("serverSettings") ).map( ([,options])=>options?.headers?.Authorization );
		return { authStore, service, sent };
	};

	it( "opens a session on a first visit, with the settings call", async ()=>{
		const { authStore, service, sent } = load( {}, false );
		await service.loginWait( "graphql?query=x" );
		expect( sent() ).toEqual( [minted] );
		expect( authStore.user()?.sessionId ).toBe( minted );
		expect( service.isGuest() ).toBe( false );
	} );

	it( "names the first visit's session the guest's when the server says it is active", async ()=>{
		const { authStore, service } = load( {}, true );
		await service.loginWait( "graphql?query=x" );
		expect( authStore.user()?.sessionId ).toBe( minted );
		expect( service.sessionActive() ).toBe( true );
		expect( service.isGuest() ).toBe( true );
	} );

	it( "keeps an anonymous session", async ()=>{
		const { authStore, service, sent } = load( {sessionId:"a1b2c3d4"}, false );
		await service.loginWait( "graphql?query=x" );
		expect( sent() ).toEqual( ["a1b2c3d4"] );
		expect( authStore.user()?.sessionId ).toBe( "a1b2c3d4" );
		expect( service.isGuest() ).toBe( false );
	} );

	it( "keeps a guest's session, named the guest's", async ()=>{
		const { authStore, service, sent } = load( {sessionId:"a1b2c3d4"}, true );
		await service.loginWait( "graphql?query=x" );
		expect( sent() ).toEqual( ["a1b2c3d4"] );
		expect( authStore.user()?.sessionId ).toBe( "a1b2c3d4" );
		expect( service.isGuest() ).toBe( true );
	} );

	it( "signs a Google user in again when the session is not active", async ()=>{
		const jwt = fakeJwt( {email:"a@b.c", name:"A B", exp:2000000000, iss:"https://accounts.google.com"} );
		const { authStore, service, sent } = load( new User({jwt, sessionId:"a1b2c3d4"}), false );
		await service.loginWait( "graphql?query=x" );
		expect( sent() ).toEqual( [`Bearer ${jwt}`] );
		expect( authStore.user()?.sessionId ).toBe( minted );
	} );

	it( "keeps a signed-in user's active session", async ()=>{
		const jwt = fakeJwt( {email:"a@b.c", name:"A B", exp:2000000000, iss:"https://accounts.google.com"} );
		const { service, sent } = load( new User({jwt, sessionId:"a1b2c3d4"}), true );
		await service.loginWait( "graphql?query=x" );
		expect( sent() ).toEqual( ["a1b2c3d4"] );
		expect( service.isGuest() ).toBe( false );//a signed-in user's, not a guest's
	} );

	//this window's last REST call says nothing of the session another window kept alive
	it( "keeps an active session in a window idle past the timeout", async ()=>{
		const jwt = fakeJwt( {email:"a@b.c", name:"A B", exp:2000000000, iss:"https://accounts.google.com"} );
		const { authStore, service, sent } = load( new User({jwt, sessionId:"a1b2c3d4"}), true );
		service.lastRestCall = new Date( Date.now()-2*86400*1000 );
		await service.loginWait( "graphql?query=x" );
		expect( sent() ).toEqual( ["a1b2c3d4"] );
		expect( authStore.user()?.sessionId ).toBe( "a1b2c3d4" );
	} );

	//another window renewed it while /serverSettings was out:  `active` is the old session's, and dropping the new one signed both out
	it( "keeps the session another window stored since it asked", async ()=>{
		const { authStore, service, sent } = load( {id:"bob", sessionId:"a1b2c3d4"}, false );
		const wait = service.loginWait( "graphql?query=x" );
		authStore.append( {sessionId:"5e6f7a8b"} );
		await wait;
		expect( sent() ).toEqual( ["5e6f7a8b"] );
		expect( authStore.user()?.id ).toBe( "bob" );
	} );

	//483-demo-guest-sessions review #6:  a stored session gone stale - the demo's hour, a hub restart - answers `active:false`, and
	//the 401 that follows mints another, the guest's where the install has one:  `active` is asked of that one.
	const stale = async ( mintedActive:boolean )=>{
		localStorage.clear();
		const authStore = TestBed.inject( AuthStore );
		authStore.append( {sessionId:"a1b2c3d4"} );
		const get = vi.fn( (url:string, options:any)=>{
			const sent = options?.headers?.Authorization;
			if( url.endsWith("serverSettings") )
				return of( {restSessionTimeout:"P1D", active: sent==minted && mintedActive} );
			if( sent=="a1b2c3d4" )
				return throwError( ()=>({status:401, error:"session expired", url}) );
			return of( options?.observe=="response" ? new HttpResponse({body:{}, headers:new HttpHeaders({Authorization:minted})}) : {} );
		} );
		const service = new TestProtoService( authStore, {http: {get} as unknown as HttpClient} );
		service.instances = [{host: location.hostname, port: 1967, instanceName: 'hub'} as any];
		const log = silence( 'log' );
		await service.loginWait( "graphql?query=x" );
		log.mockRestore();
		expect( authStore.user()?.sessionId ).toBe( minted );
		return service;
	};

	it( "names the session a 401 minted the guest's when the server says it is active", async ()=>{
		const service = await stale( true );
		expect( service.sessionActive() ).toBe( true );
		expect( service.isGuest() ).toBe( true );
	} );

	it( "names nobody's the session a 401 minted when the server says it isn't active", async ()=>{
		const service = await stale( false );
		expect( service.isGuest() ).toBe( false );
	} );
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