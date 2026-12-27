import { webSocket } from 'rxjs/webSocket';
import { firstValueFrom, Subject } from 'rxjs';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { FieldKind } from '../model/ql/schema/field';
import { fromIsoDuration, verify } from '../utils/utils';
import { TableSchema } from '../model/ql/schema/table-schema';
import { EnumValue, Query } from './graphql';
import { Instance, resolveInstance } from './app/app-service-types';
import { Exception as IException } from 'jde-proto/Common';
import { AuthStore, ISessionServer, SessionSettings } from './auth-store';
import { errorText, httpStatus, isCredentialRefused } from '../utils/errors';
import { Mutation } from '../model/ql/mutation';
import { Signal } from '@angular/core';
import { EProvider, User } from 'jde-spa';
import { StringUtils } from '../utils/string-utils';

export interface IError{ requestId?:number; message: string; sc?:number; httpStatus?:number; }//sc is the proto `code`; httpStatus avoids the opc StatusCode collision.

type Resolve = (x:any)=>void;
type Reject = ( e:{error:IError} )=>void;
export type RequestId = number;
export enum ETransport{ Unsecure, Secure };
//A page reaches its servers the way it was browsed:  an https page may not call http or ws (mixed content), and the hub answers
//TLS and plain alike on its one port (Web::Server detectSession), so the page's protocol is the whole decision.
export function pageTransport():ETransport{ return typeof location!="undefined" && location.protocol=="https:" ? ETransport.Secure : ETransport.Unsecure; }

//status-0/"Failed to fetch" errors are deliberately opaque - the browser hides whether CORS, DNS, or the connection failed.  A no-cors probe reaches the server regardless of its CORS headers, so reachable-but-blocked (a policy problem) can be told apart from unreachable.
export async function describeFetchError( url:string, e:unknown ):Promise<string>{
	const isNetworkError = e instanceof TypeError || (e instanceof HttpErrorResponse && e.status==0);
	if( !isNetworkError || typeof location=="undefined" )
		return e instanceof Error || e instanceof HttpErrorResponse ? e.message : `${e}`;
	const target = new URL( url, location.href );
	try{
		await fetch( target, {mode:"no-cors", cache:"no-store"} );
	}
	catch{
		return `'${target.host}' is unreachable - server down, wrong port, or the hostname doesn't resolve.`;
	}
	return target.hostname==location.hostname
		? `'${target.host}' is reachable but the response was blocked - likely a CORS policy problem on the server.`
		: `'${target.host}' answered but withheld CORS approval for origin '${location.origin}' - with allowOrigin 'sameHost' the page's host must match the server's; pin http/accessControl/allowOrigin to '${location.origin}' or browse the app via '${target.hostname}'.`;
}

class RequestPromise<ResultMessage>{
	constructor( public resolve:Resolve, public reject:Reject )
	{}
}

//ts-proto emits a per-message interface plus a codec object, not a class, so the transport is handed the codec rather
//than a constructor - `new Transmission()` no longer exists.  The codec also encodes, which retires the abstract
//encode() hook each subclass used to implement identically.
export interface MessageCodec<T>{
	create( base?:any ):T;
	encode( message:T ):{ finish():Uint8Array };
}

//`session_id` IS the credential the socket authenticates with, and `jwt` is the Google id token - neither belongs in a
//console anyone can screenshot or paste into an issue.  JSON.stringify walks the whole transmission, so the replacer has
//to catch them wherever in the message tree they sit.
const redactCredentials = ( key:string, value:any ):any=>key=="sessionId" || key=="jwt" ? "<redacted>" : value;

//A service's open socket, a new one each connect:  unbound until the server takes a handshake, then bound to `sessionId` as the
//user in `as`.  Only a bound one is sent a request;  the rest wait in the backlog.
type Connection = {
	wire:Subject<Uint8Array>;
	sessionId?:string;//none until bound, nor while it is bound again to a session renewed
	as?:User;//who it was first bound as:  what was asked on it was allowed them, so another user takes another socket
	binding?:boolean;
	forget?:()=>void;//stops the store's word of its changes
};
const sameUser = ( a:User|undefined, b:User|undefined ):boolean=>a?.id==b?.id && a?.email==b?.email;

export abstract class ProtoService<Transmission,ResultMessage> implements ISessionServer{
	constructor( private TCreator: MessageCodec<Transmission>, protected http: HttpClient, public readonly transport:ETransport, protected authStore:AuthStore )
	{}

	connect():void{
		ProtoService.#listenToPageCache();
		const socket:Connection = this.#socket = { wire: this.openSocket() };
		ProtoService.#open.add( this );
		const down = ( why:unknown )=>{ if( this.#socket===socket ) this.socketDown( why ); };//else one #close has done with
		socket.wire.subscribe( {error: down, complete: ()=>down( "the server closed the connection" )} );//the deserializer handles each message;  a clean close strands pending requests exactly like an error does
	}
	//the websocket, each message to onMessage - a spec's is a Subject of its own
	protected openSocket():Subject<Uint8Array>{
		return webSocket<Uint8Array>( {url: this.socketUrl, deserializer: msg => this.onMessage(msg), serializer: msg=>msg, binaryType:"arraybuffer"} );
	}
	//Chrome's back/forward cache kept a page left by a full load alive with its socket open:  the server kept the page's subscriptions,
	//and their asks on items other pages share, until the page came back - to a socket Chrome closed then, and rows that no longer
	//updated (reviews-issue/419-watch.md W1).  So a page going into the cache closes its sockets, and comes back as a reload.  An
	//unload needs neither:  the browser closes the sockets itself.  A page with no socket open keeps the cache's quick return.
	static #listenToPageCache():void{
		if( ProtoService.#listening )
			return;
		ProtoService.#listening = true;
		window.addEventListener( 'pagehide', ( e:PageTransitionEvent )=>{
			if( e.persisted )
				[...ProtoService.#open].forEach( s=>s.#leaveForCache() );
		} );
		window.addEventListener( 'pageshow', ( e:PageTransitionEvent )=>{
			const closed = ProtoService.#closedForCache;
			ProtoService.#closedForCache = false;
			if( e.persisted && closed )
				ProtoService.reloadPage();
		} );
	}
	#leaveForCache():void{
		if( !this.#socket )
			return;
		ProtoService.#closedForCache = true;
		this.#socket.wire.complete();//a close frame:  the server's OnClose drops what it holds for this socket
	}
	static reloadPage = ()=>location.reload();//a spec's spy stands in
	static #listening = false;
	static #closedForCache = false;
	static #open = new Set<ProtoService<unknown,unknown>>();//the services with a socket

	toCollectionName( collectionDisplay:string ):string{ return collectionDisplay; }
	subQueries( typeName: string, id: number ):string[]{ return []; }
	slugQuery( schema: TableSchema, slug: string, excludedColumns:string[] ):string{
		let fields = this.fieldColumns( schema, excludedColumns );
		return `${schema.singular}( slug:${StringUtils.qlString(slug)} ){ ${fields.join(" ")} }`;
	}
	protected fieldColumns( schema: TableSchema, excludedColumns:string[] ):string[]{
		let columns = [];
		let filtered = schema.fields.filter( (x)=>!excludedColumns.includes(x.name) );//deleted included:  it is what turns Delete into Restore
		for( const field of filtered ){
			if( field.type.underlyingKind==FieldKind.UNION )
				columns.push( `${field.name}{id}` );
			else if( field.type.underlyingKind==FieldKind.OBJECT )
				columns.push( `${field.name}{id name}` );
			else
				columns.push( field.name );
		}
		return columns;
	}

	//a socket that is gone can never answer what was already sent or queued, so both teardown paths must settle everything: an unsettled promise is an await that never returns.
	private socketDown( why:unknown ):void{
		console.log( "No longer connected to Server.", why );
		this.#socket?.forget?.();
		this.#socket = undefined;//drop the dead socket so the next send reconnects
		ProtoService.#open.delete( this );
		this.rejectPending();
		this.handleConnectionError( why );
	}
	//This end's close, a drop to all who use the socket.  Done with before the close is, so what they send next opens another.
	#close( why:unknown ):void{
		const wire = this.#socket?.wire;
		this.socketDown( why );
		wire?.complete();
	}
	get #serverName():string{ return this.instances?.length ? `'${this.socketUrl}'` : "the server"; }//socketUrl throws with no instances, and this is read in the socket's complete:  an uncaught throw there
	protected rejectPending():void{
		const message = `Connection to ${this.#serverName} was lost.`;
		this.backlog.length = 0;//sendPromise registers its callback whether or not the message actually went out, so the backlog's promises are in _callbacks and reject below - resending them after a reconnect would arrive with no callback left to take the answer
		const pending = [...this._callbacks];
		this._callbacks.clear();//clear before rejecting: a reject handler may send again and register new callbacks
		for( const [requestId, c] of pending )
			c.reject( {error:{requestId, message}} );
	}
	//Was an unconditional, unredacted, untruncated dump of every outgoing transmission - so the handshake printed the
	//session id on every socket open, past the log.sockRequests gate the rest of this class honours.
	sendTransmission( t:Transmission ){
		this.#transmit( t, this.TCreator.encode(t).finish() );
	}
	#transmit( t:Transmission, bytes:Uint8Array ):void{
		if( this.log.sockRequests ) console.log( JSON.stringify(t, redactCredentials).substring(0, this.log.maxLength) );
		this.#socket?.wire.next( bytes );
	}
	send( m:any, log:string ):RequestId{
		const requestId = this.getRequestId();
		this.sendWithId( m, requestId, log );
		return requestId;
	}
	protected sendWithId( m:any, requestId:RequestId, log:string ):void{
		let t = this.TCreator.create() as any;
		if( this.log.subRequest ) console.log( `[${requestId}]${log.substring(0, this.log.maxLength)}` );
		t["messages"].push( {requestId:requestId,...m} );
		//Encoded before it is queued, so a message the codec refuses - a uint32 field given a larger number - throws here, to its own
		//caller, as it does with the socket up.  The backlog was encoded as it was flushed, and a throw there stopped the flush
		//partway:  the request never settled, and every one queued after it stayed unsent (tws-reviews/m4-web.md #4).
		const bytes = this.TCreator.encode( t ).finish();
		const isAuthorization = Object.hasOwn( m, 'sessionId' );//the handshake, which binds the socket and so releases the backlog
		if( this.#socket && (this.#socket.sessionId || isAuthorization) )
			this.#transmit( t, bytes );
		else{
			this.backlog.push( {transmission: t, bytes} );
			if( !this.#socket )//open exactly one socket; sends before it is bound queue rather than each opening a new connection
				this.connect();
		}
	}

	//The handshake message for THIS proto, or undefined when the session in hand cannot make one.  Opc.FromClient declares
	//`string session_id`, so the base sends it as it stands;  App.FromClient declares `uint32 session_id` and AppService overrides.
	protected authorizationMessage( sessionId:string ):any|undefined{ return {sessionId}; }

	//The server's first message on a socket, naming it by its id there - 0 is one, the first since the server began.  The socket is
	//then bound, and again to a session stored later.
	#acked( socketId:number ):void{
		console.log( `Connected to ${this.#serverName}, socketId: ${socketId}` );//to match with the server's logs
		const socket = this.#socket;
		if( !socket )
			return;
		socket.forget = this.authStore.onChange( ()=>this.#onStored( socket ) );
		this.#bind( socket );
	}
	//The stored user changed, by a renewal, a sign-in or a sign-out, here or in another window.  The same user's new session is bound
	//on the socket as it is;  another user's takes a new one, as what this one carries was asked as the last.  A session cleared is
	//waited out:  the call that cleared it stores the next.
	#onStored( socket:Connection ):void{
		const user = this.user();
		if( !socket.as )
			return;//not bound yet:  #bind ends on what is stored by then
		if( !sameUser(socket.as, user) )
			this.#close( "the user changed" );
		else if( user?.sessionId && user.sessionId!=socket.sessionId && this.authorizationMessage(user.sessionId) )
			this.#bind( socket );
	}
	//Binds the socket to the stored session, then releases what waits for it.  With none stored one is opened over http, which tells
	//the page its id as a handshake does not.  A session the server refuses, as a restart ends every one, is replaced as a REST 401's
	//is, once.  A socket that can't be bound - the server could not check the session, say - is closed and the session kept:
	//the requests waiting are rejected, and whoever wants the socket still opens the next.  It used to release the backlog all the
	//same, and every subscribe in it was refused for want of a session (reviews/angular-review4.md #2).
	async #bind( socket:Connection ):Promise<void>{
		if( socket.binding )
			return;
		socket.binding = true;
		socket.sessionId = undefined;
		try{
			let bound:string|undefined, refused = false;
			while( this.#socket===socket && (!bound || bound!=this.user()?.sessionId) ){//the store read again after each step:  another window, or a REST call's renewal, may have changed it
				const sessionId = this.user()?.sessionId;
				const message = sessionId ? this.authorizationMessage( sessionId ) : undefined;
				try{
					if( message ){
						await this.sendPromise( message, "sessionId" );
						bound = sessionId!;
					}
					else
						await this.#ensureSession();
				}
				catch( e ){
					if( this.#socket!==socket )
						return;//lost meanwhile:  the handshake was rejected with the rest
					if( !sessionId || refused || !isCredentialRefused(e) )
						throw e;
					refused = true;
					await this.authStore.replace( sessionId );
				}
			}
			if( this.#socket!==socket )
				return;
			socket.as ??= this.user();
			socket.sessionId = bound;
			for( const {transmission, bytes} of this.backlog.splice(0) )
				this.#transmit( transmission, bytes );
		}
		catch( e ){
			console.error( `Could not bind the socket to a session:  ${errorText(e)}` );
			if( this.#socket===socket )
				this.#close( e );
		}
		finally{ socket.binding = false; }
	}
	//a session where none is stored:  a jwt's, or for nobody the one the server opens for a call without
	async #ensureSession():Promise<void>{
		await this.authStore.settled();
		const opened = this.user()?.sessionId;
		if( !opened || !this.authorizationMessage(opened) )
			throw new Error( "The server opened no session." );
	}

	//A message that cannot be sent rejects the promise, not throws:  a caller that only `.catch`es it, as an unsubscribe does, would
	//miss a throw.
	sendPromise<TResult>( m:any, log:string ):Promise<TResult>{
		let requestId:RequestId;
		try{
			requestId = this.send( m, log );
		}
		catch( e ){
			return Promise.reject( e );
		}
		return new Promise<TResult>( ( resolve, reject )=>{
			this._callbacks.set( requestId, new RequestPromise(resolve, reject) );
		});
	}

	async initWait():Promise<void>{
		let p = new Promise<void>( (resolve,reject)=>this.#initCallbacks.push({resolve:resolve,reject:reject}) );
		await p;
	}

	urlWithTarget( suffix:string ):string{ return `${this.restUrl}/${suffix}`; }

	//ISessionServer, for AuthStore
	async sessionSettings( sessionId?:string ):Promise<SessionSettings & { opened?:string }>{
		const url = this.urlWithTarget( "serverSettings" );
		if( this.log.restRequests ) console.log( `get: ${url}` );
		const response = await firstValueFrom( this.http.get<any>(url, {observe: "response", ...(sessionId ? {headers: {Authorization: sessionId}} : {})}) );
		if( this.log.restResults ) console.log( JSON.stringify(response.body) );
		return { active: !!response.body["active"], timeout: fromIsoDuration( response.body["restSessionTimeout"] ), opened: response.headers.get( "Authorization" ) ?? undefined };
	}
	openSession( jwt:string ):Promise<string>{ return this.postLogin( null, {Authorization: `Bearer ${jwt}`} ); }
	//A sign-in:  the session it opens is in the answer's Authorization header, its body only says when it ends.
	protected async postLogin( body:any, headers:Record<string,string>={} ):Promise<string>{
		if( !this.#instances )
			await this.initWait();
		const response = await firstValueFrom( this.http.post<any>(this.urlWithTarget( "login" ), body, {observe: "response", headers}) );
		const sessionId = response.headers.get( "Authorization" );
		if( !sessionId )
			throw new Error( "The server opened no session." );
		return sessionId;
	}

	//Sends a request with the stored session, and again with what replaced one the server refused (AuthStore.replace):  a hub restart,
	//an idle past /http/timeout and a changed client address each end one.  Each request settles by itself, whatever another's comes to.
	//One sent again as nobody stands refused, as there is no identity left to lose.  `asCaller`:  a mutation, sent only as whoever
	//made it, never as nobody once their session is found ended, nor as another who signed in meanwhile (reviews/m3-closing.md #22).
	async #send<Y>( url:string, request:( headers:Record<string,string> )=>Promise<Y>, asCaller=false ):Promise<Y>{
		const caller = this.user(), isCaller = ()=>!asCaller || sameUser( caller, this.user() );
		for( let renew = true, last = false;; ){
			await this.authStore.settled();
			if( !isCaller() )
				throw new HttpErrorResponse( {status: 401, url, error: {message: "Your session has ended.  Sign in and try again."}} );
			const authorization = this.user()?.authorization;
			try{
				const y = await request( authorization ? {Authorization: authorization} : {} );
				if( authorization )
					this.authStore.used( authorization );
				return y;
			}
			catch( e ){
				const status = httpStatus( e );
				if( status==0 )
					describeFetchError( url, e ).then( m=>console.log(m) );//async probe; the rethrow keeps the original error for callers
				if( status!=401 || !authorization || last )
					throw e;
				console.log( `(401)${errorText(e)}` );
				renew = await this.authStore.replace( authorization, renew );
				if( !isCaller() )
					throw e;
				last = !this.isLoggedIn();
			}
		}
	}

	async get<Y>( target:string ):Promise<Y>{
		if( target.indexOf("undefined")>=0 )
			console.error( `get - target contains 'undefined': ${target}` );
		if( !this.#instances )
			await this.initWait();
		if( this.log.restRequests )	console.log( `get: ${decodeURIComponent(target).substring(0,this.log.maxLength)}` );
		const url = this.urlWithTarget( target );
		const y = await this.#send( url, headers=>firstValueFrom( this.http.get<Y>(url, {headers}) ) );
		if( this.log.restResults ) console.log( JSON.stringify(y).substring(0,this.log.maxLength) );
		return y;
	}

	async postRaw<Y>( target:string, body:any ):Promise<Y>{
		if( !this.#instances )
			await this.initWait();
		const url = this.urlWithTarget( target );
		return await this.#send( url, headers=>firstValueFrom( this.http.post<Y>(url, body, {headers}) ), true );
	}

	async postQL<Y>( q:string, vars?:any ):Promise<Y>{
		let args:any = {query: q};
		if( vars )
			args["variables"] = vars;
		if( this.log.restRequests ) console.log( `post: graphql/${JSON.stringify(args).substring(0,this.log.maxLength)}` );
		const y = await this.postRaw<any>( `graphql`, args );
		if( this.log.restResults ) console.log( JSON.stringify(y).substring(0,this.log.maxLength) );
		return y ? y["data"] : null as unknown as Y;
	}
	async ql<Y>( q:Query ):Promise<Y>{
		let target = `graphql?query=${encodeURIComponent( `{${q.text}}` )}`;//a slug or a NodeId spliced into the text may hold a `#`, `&`, `+` or `%`
		if( q.vars )
			target += `&variables=${encodeURIComponent( JSON.stringify(q.vars))}`;
		const y:any = await this.get( target );
		return y ? y["data"] as Y : null as unknown as Y;
	}

	async providers():Promise<EProvider[]>{
		const ql = `__type(name: "Provider") { enumValues { id name } }`;
		const data:any = await this.query( ql );
		//ql() hands back null when the request fails, and GraphQL introspection answers `__type:null` for a type the schema
		//does not have - both used to TypeError here rather than say what went wrong.
		const enumValues:EnumValue[]|undefined = data?.["__type"]?.["enumValues"];
		if( !enumValues )
			console.warn( `providers: no Provider enum in the schema (${JSON.stringify(data)}) - offering no login providers.` );
		return enumValues?.map( (x:EnumValue)=>x.id ) ?? [];
	}
	async query<Y>( ql:string, vars?:any ):Promise<Y>{
		return await this.ql( {text: ql, vars:vars} );
	}
	async querySingle<Y>( ql:string, vars?:any ):Promise<Y>{
		const y = await this.query<any>( ql, vars );
		return y[Object.keys(y)[0]];
	}
	async queryArray<Y>( ql:string, vars?:any ):Promise<Y[]>{
		const inputIndex = ql.indexOf('(');
		const fieldIndex = ql.indexOf('{');
		const index = inputIndex<0 ? fieldIndex : fieldIndex<0 ? inputIndex : Math.min( inputIndex, fieldIndex );
		const member = ql.substring( 0, index ).trim();
		const result:any = await this.ql( {text: ql, vars:vars} );
		if( !result.hasOwnProperty(member) )
			throw new Error( `'${member}' not found in ${JSON.stringify(result)}.` );
		const y = result[member];
		if( !Array.isArray(y) )
			throw new Error( `'${member}' is not an array in ${JSON.stringify(y)}.` );
		return y;
	}

	async querySetting( target:string ):Promise<string>{
		const queryResult = await this.querySingle<{value:string}>( `setting(target:$target){value}`, {target: target} );
		return queryResult.value;
	}

	async mutate<Y>( ql: string|Mutation|Mutation[] ):Promise<Y>{
		if( Array.isArray(ql) ){
			let y = [];
			for( let m of <Mutation[]>ql )
				y.push( await this.mutate(m) );
			return <Y>y;
		}
		let query = ql instanceof Mutation ? ql.toString() : ql;
		let vars = ql instanceof Mutation ? ql.variables : undefined;
		verify( query );
		return await this.postQL<Y>( `mutation ${query}`, vars );
	}

	async schemaWithEnums( type:string ):Promise<TableSchema>{
		verify( type[0]==type[0].toUpperCase() );
		let schema = ( await this.schema([type]) )[0];
		if( !schema.enums ){
			schema.enums = new Map<string, EnumValue[]>();
			for( const field of schema.fields.filter((x)=>x.type.underlyingKind==FieldKind.ENUM) ){
				const type = field.type.underlyingName;//a NON_NULL column's type has no name;  its ofType does
				if( schema.enums.has(type) )
					continue;//dedup by enum-type name (was `!enums.has(x.name)` — the field name — checked before the loop populated the map, so same-type fields each re-fetched)
				let enumResult = await this.query<{__type: {enumValues: Array<EnumValue>;}}>(
					`__type(name: $type) { enumValues { id name } }`,
					{ type }
				);
				let values:Array<EnumValue>  = enumResult.__type["enumValues"];
				schema.enums.set( type, values );
			}
		}
		return schema;
	}
	async schema( types:string[] ):Promise<TableSchema[]>{
		let results = new Array<TableSchema>();
		let queries =  new Array<string>();
		for( let type of types ){
			if( this.#tables.has(type) )
				results.push(this.#tables.get(type)!);
			else
				queries.push(type);
		};
		for( let type of queries ){
			const ql = `__type(name: $type) { fields { name type { name kind ofType{name kind} } } }`;
			const data:any = await this.query( ql, {type:type} );
			if( !data?.["__type"] )//`__type` is an object for a valid type, null for a missing one — `.length` threw on null (and was always undefined!=0 for the object)
				throw new Error( `no such type: '${type}'` );
			const schema = new TableSchema( { ...data["__type"], name: type } );//keep the requested canonical type — the server may alias internal names (e.g. User → "UsersQl"), which broke collectionName/singular conventions downstream
			this.#tables.set( type, schema );
			results.push( schema );
		}
		return results;
	}

	getRequestId():RequestId{ return ++this.#requestId;} #requestId:RequestId=0;

	private onMessage( event:MessageEvent ):Uint8Array{
		const m = new Uint8Array( event.data );
		this.processMessage( m );
		return m;
	}

	//What every protocol's messages share:  the socket's ack, and the answer to a request that carries none of the subclass's own.
	processCommonMessage( m:any, requestId:RequestId ):boolean{
		if( m["ack"]!==undefined ){//not its truth:  the first socket of a server's run is 0
			this.#acked( m["ack"] );
			return true;
		}
		let handled = true;
		let c = this._callbacks.get( requestId );
		if( c ){
			//`m.Value` was protobufjs's virtual oneof discriminator - a getter naming the set field.  ts-proto emits the oneof
			//members as plain optionals with no such getter, so `!m.Value` was true for EVERY message and every pending
			//request resolved with null (subscribe's ack among them, which then died on `y.length`).  requestId is the only
			//non-oneof field, so "carries a payload" is "some other key is set" - and it must test `!==undefined`, because
			//ts-proto's decode seeds every optional member as an explicit undefined key.
			const payload = Object.keys(m).find( k=>k!="requestId" && m[k]!==undefined );
			if( !payload ){//bare response (no oneof payload), e.g. the authorization ack
				this._callbacks.delete( requestId );//settled requests must be removed or the map grows for the socket's lifetime
				c.resolve( null );
			}
			else if( m["graphQl"] ){
				this._callbacks.delete( requestId );
				const json = m["graphQl"]["json"];//payload keyed by its field — Object.entries(m)[0][1] assumed decode order
				c.resolve( json );
			}
			else
				handled = false;//payload is for a subclass handler (subscriptionAck etc.) — leave the callback for it
		}
		else
			handled = false;
		return handled;
	}
	processError( e:IException, requestId:RequestId ):boolean{
		const handled = this._callbacks.has( requestId );
		if( e.statusCode==401 && !this.#socket?.binding ){//a handshake's is #bind's to answer
			const refused = this.#socket?.sessionId ?? this.user()?.sessionId;
			if( refused )
				this.authStore.replace( refused );//as an http 401's:  the credential is stale, and a retry with it can only repeat the 401.
		}
		if( handled ){
			let p:RequestPromise<ResultMessage> = this._callbacks.get( requestId )!;
			p.reject( {error: {requestId:requestId, message:e.what as string, sc:e.code as number, httpStatus:e.statusCode as number}} );
			this._callbacks.delete( requestId );
		}
		return handled;
	}
	protected abstract processMessage( bytearray:Uint8Array ):void;

	//what a subclass holds beyond _callbacks, which rejectPending has already settled when this runs
	protected handleConnectionError( _err:unknown ):void{}

	protected backlog:{transmission:Transmission, bytes:Uint8Array}[] = [];//as encoded when sent, so the flush cannot fail on one
	//Off in every build:  turn one on here, or from the debugger, to log each request.  DevTools anchors the lines at this file;
	//ignore-list it (see snackbar-service.ts) to see the caller instead.
	protected log = { sockRequests:false, restRequests:false, restResults:false, subRequest:false, maxLength:255 };
	protected get product():string{ return "Server"; }//what the host-mismatch warning calls it
	get instances(){return this.#instances;} set instances(x){
		this.#instances = x.map( instance=>resolveInstance(instance) );//an empty or loopback host is the page's - resolveInstanceHost (install-issues #2)
		//what is left is a split deployment's own name, and a page served from another host fails the server's allowOrigin 'sameHost' check
		for( const instance of this.#instances )
			if( typeof location!="undefined" && instance.host!=location.hostname )
				console.warn( `${this.product}${instance.instanceName ? ` '${instance.instanceName}'` : ""} is registered at host '${instance.host}' but the app is served from '${location.hostname}' - requests will be CORS-blocked unless http/accessControl/allowOrigin is pinned or the app is browsed via '${instance.host}'.` );
		for( let callback of this.#initCallbacks ){
			if( x.length )
				callback.resolve();
			else
				callback.reject( {error:{sc:0,message:"no server instances found."}} );
		}
	} #instances!:Instance[];
	#initCallbacks:{resolve:()=>void, reject:Reject}[]=[];

	//abstract get queryId():number;
	#socket:Connection|undefined;
	protected _callbacks = new Map<number, RequestPromise<ResultMessage>>();
	#tables = new Map<string,TableSchema>();
	private get url(){
		if( !this.instances?.length ) throw new Error( "no instances" );
		return `${this.instances[0].host}:${this.instances[0].port}`;
	}
	//the websocket's request path: "" for the app server (its socket is the root), a service whose protocol a host routes by path overrides it (Gateway: "/opc" on an OpcHub; the standalone gateway ignores it).
	protected get socketPath():string{ return ""; }
	protected get socketUrl(){ return `${this.transport==ETransport.Secure ? "wss" : "ws"}://${this.url}${this.socketPath}`; }
	private get restUrl(){ return `${this.transport==ETransport.Secure ? "https" : "http"}://${this.url}`; }

	get isLoggedIn():Signal<boolean>{ return this.authStore.isLoggedIn; }
	get isGuest():Signal<boolean>{ return this.authStore.isGuest; }
	get user():Signal<User|undefined>{return this.authStore.user; }
}