//Spec helpers, imported as `jde-framework/testing` - see jde-spa/testing.
import { HttpClient, HttpErrorResponse, HttpHeaders, HttpResponse, provideHttpClient } from '@angular/common/http';
import { Component, EnvironmentProviders, inject, InjectionToken, input, OnInit, Provider } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { ActivatedRoute, provideRouter, Router, Routes } from '@angular/router';
import { RouterTestingHarness } from '@angular/router/testing';
import { BehaviorSubject, defer, Observable, of, Subject } from 'rxjs';
import { IENVIRONMENT, RecentVisits } from 'jde-spa';
import { flush, pageTitleStub, routerStub } from 'jde-spa/testing';
import { TableSchema } from '../lib/model/ql/schema/table-schema';
import { SlugRow } from '../lib/model/ql/slug-row';
import { InstanceTabs } from '../lib/pages/apps/instance-tabs/instance-tabs';
import { LogDetail } from '../lib/pages/logs/detail/log-detail';
import { LogSettingsPanel } from '../lib/pages/logs/settings/log-settings-panel';
import { AUTH_STORE, AuthStore } from '../lib/services/auth-store';
import { ETransport, MessageCodec, ProtoService } from '../lib/services/proto-service';
import { SnackbarService } from '../lib/shared/snackbar/snackbar-service';
import { HighchartsLoader } from '../lib/services/highcharts-loader';

//SnackbarService, every level recorded.
export const snackbarStub = ()=>({ exception: vi.fn(), error: vi.fn(), warn: vi.fn(), info: vi.fn() });

//MatDialog:  open() records the component and its config, and the ref's afterClosed() answers `answer` - or `answers.get( component )`
//for a component named there - the way a MatDialogRef does, once.  Set either between steps to change what the next dialog says.
export function dialogStub( answer?:unknown ){
	const dialog = {
		answer,
		answers: new Map<unknown,unknown>(),
		open: vi.fn( ( component:unknown, _config?:{data?:unknown} )=>({ afterClosed: ()=>of( dialog.answers.has(component) ? dialog.answers.get(component) : dialog.answer ) }) )
	};
	return dialog;
}

//A DetailPage on `row`:  the route's data is a BehaviorSubject of the resolver's pageData - next() opens another row on the page, as
//the router reusing it does - or `data` as given.  Configures TestBed with the page's providers and `providers` after them.
export function configureDetailPage( row:unknown, {gateway, data, providers=[]}:{gateway?:unknown; data?:Observable<unknown>; providers?:Provider[]}={} ){
	const pageData = new BehaviorSubject<any>( {pageData: {row, routing: {}, schema: {enums: new Map()}, gateway}} );
	const snackbar = snackbarStub(), router = routerStub();
	TestBed.configureTestingModule({ providers: [
		{ provide: ActivatedRoute, useValue: {data: data ?? pageData} },
		{ provide: Router, useValue: router },
		pageTitleStub,
		{ provide: SnackbarService, useValue: snackbar },
		...providers
	]});
	return { data: pageData, snackbar, router };
}

//A ProtoService with no socket and no http, for the base class's own logic.
export const stubCodec = ( create:()=>object = ()=>({}) ):MessageCodec<any>=>({ create, encode: ()=>({finish: ()=>new Uint8Array()}) } as unknown as MessageCodec<any>);
//An AuthStore nobody signed in to, whose session is always as it should be.
export const anonymousAuthStore = ()=>({ user: ()=>undefined, isLoggedIn: ()=>false, isGuest: ()=>false, identity: ()=>undefined, isActive: async ()=>false,
	sessionsFrom: ()=>{}, settled: async ()=>{}, used: ()=>{}, replace: vi.fn( async ()=>false ), signIn: vi.fn(), logout: vi.fn(), onChange: ()=>()=>{} }) as unknown as AuthStore;
export class TestProtoService extends ProtoService<any,any>{
	constructor( authStore:AuthStore=anonymousAuthStore(), {http={} as HttpClient, codec=stubCodec()}:{http?:HttpClient; codec?:MessageCodec<any>}={} ){
		super( codec, http, ETransport.Unsecure, authStore );
		authStore.sessionsFrom( this );
	}
	protected override processMessage():void{}
}
//A ProtoService on sockets a test holds in the server's place:  `wire( n )` is what was put on the nth, in order and without the
//request ids;  `acked` is the server's first message on the latest, and `answer` and `refuse` its reply to the last request sent
//with that field;  `downs` is told each time one is lost.
export class SocketProtoService extends TestProtoService{
	constructor( authStore?:AuthStore, options:{http?:HttpClient}={} ){
		super( authStore, {...options, codec: { create: ()=>({messages: []}), encode: t=>({finish: ()=>new TextEncoder().encode( JSON.stringify(t) )}) } as MessageCodec<any>} );
		this.instances = [{host: 'hub', port: 1} as any];
	}
	sockets:Subject<Uint8Array>[] = [];
	#sent:{socket:number; m:any}[] = [];
	protected override openSocket():Subject<Uint8Array>{
		const wire = new Subject<Uint8Array>(), socket = this.sockets.push( wire );
		wire.subscribe( {next: bytes=>this.#sent.push( ...JSON.parse( new TextDecoder().decode(bytes) ).messages.map( ( m:any )=>({socket, m}) ) ), error: ()=>{}} );//an error is the service's to hear
		return wire;
	}
	wire( socket:number ):any[]{ return this.#sent.filter( s=>s.socket==socket ).map( ( {m: {requestId, ...m}} )=>m ); }
	#requestOf( field:string ):number{ return this.#sent.filter( s=>field in s.m ).at( -1 )!.m.requestId; }
	acked( socketId:number ):void{ this.processCommonMessage( {requestId: 0, ack: socketId}, 0 ); }
	async answer( field:string ):Promise<void>{ const requestId = this.#requestOf( field ); this.processCommonMessage( {requestId}, requestId ); await flush(); }
	async refuse( field:string, statusCode:number ):Promise<void>{ this.processError( {what: 'refused', code: 0, statusCode} as any, this.#requestOf( field ) ); await flush(); }
	downs = vi.fn<()=>void>();
	protected override handleConnectionError():void{ this.downs(); }
}
//HttpClient before a server that holds sessions:  `live`, each with whether it knows a user for it.  It opens one for a /serverSettings
//that gives none, the guest's where `guest`, and one for each /login that `logins` does not refuse, named opened1, opened2, ….  Any other
//request is refused with a 401 for a session it does not hold, else is `answer`'s, by default its path.  `sent` is each request in
//order, as `<method> <path> <authorization>`, or those to one path.
export function sessionServer( live:Record<string,boolean>={}, guest=false ){
	const sessions = new Map( Object.entries(live) ), requests:{path:string; text:string}[] = [];
	let opened = 0;
	const open = ( active:boolean )=>{ const id = `opened${++opened}`; sessions.set( id, active ); return id; };
	const refused = ( status:number, path:string )=>new HttpErrorResponse( {status, error: "refused", url: path} );
	const server = {
		sessions, logins: true, answer: vi.fn( async ( path:string, _authorization?:string ):Promise<unknown>=>path ),
		sent: ( path?:string )=>requests.filter( r=>!path || r.path==path ).map( r=>r.text ),
		http: {} as HttpClient
	};
	const request = ( method:string, url:string, options?:{headers?:Record<string,string>; observe?:string} )=>defer( async ()=>{
		const path = new URL( url ).pathname.substring( 1 ), authorization = options?.headers?.['Authorization'];
		requests.push( {path, text: `${method} ${path} ${authorization ?? '-'}`} );
		let body:unknown, session:string|undefined;
		if( path=='serverSettings' ){
			session = authorization ? undefined : open( guest );
			body = { restSessionTimeout: "PT30M", active: sessions.get( session ?? authorization! )===true };
		}
		else if( path=='login' ){
			if( !server.logins )
				throw refused( 401, path );
			session = open( true );
		}
		else if( authorization && !sessions.has(authorization) )
			throw refused( 401, path );
		else
			body = await server.answer( path, authorization );
		return options?.observe=='response' ? new HttpResponse( {body, headers: new HttpHeaders( session ? {Authorization: session} : {} )} ) : body;
	} );
	server.http = <any>{ get: ( url:string, options?:any )=>request( 'GET', url, options ), post: ( url:string, _body:unknown, options?:any )=>request( 'POST', url, options ) };
	return server;
}
//What a service built on ProtoService injects:  http, no environment settings and no one signed in.
export const protoServiceProviders = ():(Provider|EnvironmentProviders)[]=>[
	provideHttpClient(),
	{ provide: IENVIRONMENT, useValue: {get: ()=>undefined} },
	{ provide: AUTH_STORE, useValue: anonymousAuthStore() }
];

//The charts' add-on, which the installed site serves by URL, here the package itself:  bundled into the test alone.  jsdom lays out
//no SVG and has no getBBox, so Highcharts measured every label as NaN:  a plot NaN wide, which a chart of one point turned into a
//NaN tick interval and a RangeError on its next draw (420-clients-live-trend N1).  A box by the text's length stands in.
export class BundledHighcharts extends HighchartsLoader{
	constructor(){
		super();
		const svg = <any>SVGElement.prototype;
		svg.getBBox ??= function( this:SVGElement ){ return { x: 0, y: 0, width: 7*(this.textContent?.length ?? 0), height: 12 }; };
	}
	protected override importFile( file:string ):Promise<any>{ return file=='highstock.js' ? import('highcharts/esm/highstock') : file=='modules/xrange.js' ? import('highcharts/esm/modules/xrange') : import('highcharts/esm/modules/accessibility'); }
}
//fetch, for the loader's add-on probe:  `answer` gives every url's response - fetchAnswer one with a status and a content type.
//vi.unstubAllGlobals() puts the real one back.
export const fetchAnswer = ( status:number, type='text/plain' )=>async ( _url?:string )=>({ status, ok: status>=200 && status<300, headers: {get: ( name:string )=>name.toLowerCase()=='content-type' ? type : null} });
export function stubFetch( answer:( url:string )=>Promise<unknown> ){
	const fetch = vi.fn( answer );
	vi.stubGlobal( 'fetch', fetch );
	return fetch;
}

//An instance page's two log tabs.  stubLogTabs() puts them in InstanceTabs and returns what each was created for:  `settings`
//is called with the instance id and `logs` with the service, once a tab is built.
type LogTabs = { settings:ReturnType<typeof vi.fn<( instanceId:number|undefined )=>void>>, logs:ReturnType<typeof vi.fn<( service:unknown )=>void>> };
const LOG_TABS = new InjectionToken<LogTabs>( 'LogTabs', {factory: ()=>({settings: vi.fn(), logs: vi.fn()})} );
@Component( {selector: 'log-settings', template: ''} )
class LogSettingsStub implements OnInit{
	service = input<unknown>(); instanceId = input<number>();
	#created = inject( LOG_TABS ).settings;
	ngOnInit(){ this.#created( this.instanceId() ); }
}
@Component( {selector: 'log-detail', template: ''} )
class LogDetailStub implements OnInit{
	service = input<unknown>();
	#created = inject( LOG_TABS ).logs;
	ngOnInit(){ this.#created( this.service() ); }
}
export function stubLogTabs():LogTabs{
	const tabs:LogTabs = { settings: vi.fn(), logs: vi.fn() };
	TestBed.overrideProvider( LOG_TABS, {useValue: tabs} );
	TestBed.overrideComponent( InstanceTabs, {remove: {imports: [LogDetail, LogSettingsPanel]}, add: {imports: [LogSettingsStub, LogDetailStub]}} );
	return tabs;
}

//A router test:  `routes` behind a RouterTestingHarness, the snackbar recorded and RecentVisits.forget a spy, `providers` after them.
//`url` is opened - once `before` has set up what the navigation reads - and waited past a resolver's redirect, which is a second
//navigation;  `leaf()` is the snapshot of the route it landed on.
export async function openRoute( {routes, providers=[], url, before}:{routes:Routes; providers?:Provider[]; url?:string; before?:()=>void} ){
	const snackbar = snackbarStub(), forget = vi.fn();
	TestBed.configureTestingModule( {providers: [
		provideRouter( routes ),
		{ provide: SnackbarService, useValue: snackbar },
		{ provide: RecentVisits, useValue: {forget} },
		...providers
	]} );
	const harness = await RouterTestingHarness.create();
	const router = TestBed.inject( Router );
	const leaf = ()=>{
		let route = router.routerState.snapshot.root;
		while( route.firstChild )
			route = route.firstChild;
		return route;
	};
	before?.();
	if( url ){
		await harness.navigateByUrl( url );
		await new Promise( r=>setTimeout(r, 20) );
	}
	return { harness, router, leaf, forget, snackbar, error: snackbar.error };
}

//The IGraphQL a DetailResolver reads one row through:  `collection`'s schema, its slug query and no sub-queries, and querySingle
//answering the row.
export const slugQl = ( querySingle:( ...args:any[] )=>Promise<unknown>, {collection='roles', type='Role', ...overrides}:{collection?:string; type?:string; [member:string]:unknown}={} )=>({
	toCollectionName: ( s:string )=>s,
	schemaWithEnums: async ()=>({collectionName: collection, type, fields: []}),
	slugQuery: ()=>`${type.toLowerCase()}(slug:"temp")`,
	subQueries: ()=>[],
	querySingle,
	...overrides
});

//A query/queryArray that answers from `table` as the server would:  the collection the text opens with, every `field:null` filter it
//names (deleted, criteria) and its skip/limit.  The texts are its calls.  `unwrapped` answers the rows alone, as queryArray does.
export function qlAnswering( table:Record<string, unknown>, {unwrapped=false}:{unwrapped?:boolean}={} ){
	return vi.fn( async ( text:string, _vars?:unknown ):Promise<any>=>{
		const [, collection, args=''] = /(\w+)\s*(?:\(([^)]*)\))?\s*\{/.exec( text )!;
		let rows = table[collection];
		if( Array.isArray(rows) ){
			const flat = args.replace( /\s/g, '' );
			for( const [, field] of flat.matchAll(/(\w+):null/g) )
				rows = (rows as Record<string,unknown>[]).filter( r=>r[field]==null );
			const skip = +(/skip:(\d+)/.exec(flat)?.[1] ?? 0), limit = /limit:(\d+)/.exec( flat );
			rows = (rows as unknown[]).slice( skip, limit ? skip + +limit[1] : undefined );
		}
		return unwrapped ? rows ?? [] : {[collection]: rows};
	} );
}

//Introspected fields, for a TableSchema built in a spec.
export type FieldJson = { name:string; type:object };
export const id = ( name='id' ):FieldJson=>({ name, type: {kind: "NON_NULL", name: null, ofType: {kind: "SCALAR", name: "ID"}} });
export const scalar = ( name:string, type="String" ):FieldJson=>({ name, type: {kind: "SCALAR", name: type} });
export const required = ( name:string, type="String" ):FieldJson=>({ name, type: {kind: "NON_NULL", name: null, ofType: {kind: "SCALAR", name: type}} });
export const object = ( name:string, type:string ):FieldJson=>({ name, type: {kind: "OBJECT", name: type} });
export const schemaOf = ( name:string, ...fields:FieldJson[] )=>new TableSchema( {name, enums: new Map(), fields} );
//A slug table:  id, a required name and slug, then `more`.
export const slugSchema = ( name:string, ...more:FieldJson[] )=>schemaOf( name, id(), required("name"), required("slug"), ...more );
//The gateway's ServerConnection:  introspected columns plus the grafted opcSessions object (config/introspection/serverConnection.jsonnet).
export const serverConnectionSchema = ()=>slugSchema( "ServerConnection", scalar("url"), scalar("deleted", "DateTime"), scalar("description"), object("provider", "Provider"), object("opcSessions", "OpcSessions") );

//`n` rows of a slug table numbered on from `from`, named for `noun`:  new objects every call, as every query builds.
export const slugRows = ( n:number, from=0, noun='row' )=>Array.from( {length: n}, (_, i)=>({id: from+i+1, name: `${noun} ${from+i+1}`, slug: `${noun}${from+i+1}`}) );

//A slug row that keeps whatever else it is given, for a page or a form to edit.
export class Widget extends SlugRow<Widget>{
	constructor( obj:any ){
		super( "Widget", obj ?? {} );
		for( const [key, value] of Object.entries(obj ?? {}) ){
			if( !(key in this) )
				this[key] = value;
		}
	}
	get properties():Partial<Widget>{ return new Widget( this ); }
	[key:string]:any;
}

//A log entry as the logs query answers it, `line` seconds before 2026-01-01 - newest first, as the default view sorts.
export const logTemplate = '00000000000000000000000000000001';
export const logEntry = ( line:number, extra:object={} )=>({ templateId: logTemplate, args: [], level: 'Information', tags: [], line, time: new Date(Date.UTC(2026, 0, 1)-line*1000).toISOString(), userId: 0, fileId: logTemplate, functionId: logTemplate, ...extra });