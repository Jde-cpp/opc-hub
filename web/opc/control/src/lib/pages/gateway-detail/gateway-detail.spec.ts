import { Component, inject, InjectionToken, input, model, OnInit } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { MAT_TABS_CONFIG } from '@angular/material/tabs';
import { By } from '@angular/platform-browser';
import { DefaultUrlSerializer, PRIMARY_OUTLET } from '@angular/router';
import { BehaviorSubject } from 'rxjs';
import { HeldRights, Rights } from 'jde-access';
import { AppService, CalendarList, InstanceTabs, QLList } from 'jde-framework';
import { GatewayService } from '../../services/gateway-service';
import { GatewayDetail } from './gateway-detail';
import { GatewayFlowList } from './flows/gateway-flow-list';
import { GatewayEndpoint } from './gateway-endpoint/gateway-endpoint';
import { GatewayHistList } from './hist-admin/gateway-hist-list';
import { pageTitleStub, provideRoute, stable } from 'jde-spa/testing';
import { stubLogTabs } from 'jde-framework/testing';
import { rightsStub } from 'jde-opc/testing';

//the list tabs' components, standing in for the real ones (the log tabs' are stubLogTabs').  A blanked QLList
//would still subscribe to the route's data in ngOnInit and read a resolver's results off it.
@Component( {selector: 'ql-list', template: ''} )
class ListStub{ sideNav = model<unknown>(); ql = input<unknown>(); addRefusal = input<string>(); }
type HistListInputs = { gateway:unknown; kind:string|undefined; url:string|undefined };
const HIST_LIST_CREATED = new InjectionToken<( inputs:HistListInputs )=>void>( 'HistListCreated' );//told each list built, with its inputs
@Component( {selector: 'gateway-hist-list', template: ''} )
class HistListStub implements OnInit{
	gateway = input<unknown>(); kind = input<string>(); url = input<string>();
	#created = inject( HIST_LIST_CREATED );
	ngOnInit(){ this.#created( {gateway: this.gateway(), kind: this.kind(), url: this.url()} ); }
}
@Component( {selector: 'gateway-endpoint', template: ''} )
class EndpointStub{ gateway = input<unknown>(); }
@Component( {selector: 'gateway-flow-list', template: ''} )
class FlowListStub{ gateway = input<unknown>(); url = input<string>(); }
@Component( {selector: 'calendar-list', template: ''} )
class CalendarListStub{ url = input<string>(); addRefusal = input<string>(); }

//reviews/m3-closing.md #31:  the router reuses this page from one gateway to the next, and the log tabs loaded once - after a
//switch they kept A's levels and entries under B's title, and a Save sent the edits, diffed against A's, to B's id.
describe( 'GatewayDetail switching gateway', ()=>{
	const gateways:Record<string, object> = { A: {slug: 'A'}, B: {slug: 'B'}, 'My Hub': {slug: 'My Hub'}, Hub: {slug: 'Hub'} };
	const ids:Record<string, number> = { A: 1, B: 2, 'My Hub': 3 };
	const hubIds:Record<string, number> = { Hub: 4 };//registered as an OpcHub, not as a gateway
	const routeData = ( instance:string )=>({ data: {routing: {path: `gateways/${instance}`}} });
	//the page on `tab`, with `go` to switch its gateway and `created`, told each historian list built;  `mine`, the caller's rights
	const open = async ( tab:number, mine:Partial<HeldRights>={} )=>{
		const rights = rightsStub( mine );
		let instance = 'A';
		const down = new Set<string>();//a lookup that rejects:  the gateway's by its name, its instance id's by `<name>#pk`
		const held = new Map<string, Promise<void>>();//a gateway's lookup that waits for the test
		const data = new BehaviorSubject<object>( routeData('A') );
		//the sidenav route's segments, as the router parses them from the url it shows, which percent-encodes the instance
		const parent = { get snapshot(){ return {url: new DefaultUrlSerializer().parse( `/apps/gateways/${encodeURIComponent( instance )}` ).root.children[PRIMARY_OUTLET].segments}; } };
		const created = vi.fn<( inputs:HistListInputs )=>void>();
		TestBed.configureTestingModule({ providers: [
			provideRoute( {data, parent} ),
			pageTitleStub,
			{ provide: AppService, useValue: {instancePKs: async ( name:string, programs:string[] )=>{
				if( down.has(`${name}#pk`) )
					throw new Error( `${name} is not registered` );
				return programs.map( program=>program=="OpcGateway" ? ids[name] : program=="OpcHub" ? hubIds[name] : undefined );
			}} },
			{ provide: GatewayService, useValue: {gateway: async ( name:string )=>{
				await held.get( name );
				if( down.has(name) )
					throw new Error( `${name} is down` );
				return gateways[name];
			}} },
			{ provide: HIST_LIST_CREATED, useValue: created },
			rights.provider,
			{ provide: MAT_TABS_CONFIG, useValue: {animationDuration: '0ms'} }//a tab switch completes in its pass, not on a fallback timer
		]});
		TestBed.overrideComponent( GatewayDetail, {remove: {imports: [QLList, GatewayHistList, GatewayFlowList, GatewayEndpoint, CalendarList]}, add: {imports: [ListStub, HistListStub, FlowListStub, EndpointStub, CalendarListStub]}} );
		const logTabs = stubLogTabs();
		const fixture = TestBed.createComponent( GatewayDetail );
		fixture.componentInstance.tabIndex.set( tab );
		await stable( fixture );
		const go = async ( to:string )=>{ instance = to; data.next( routeData(to) ); await stable( fixture ); };
		const hold = ( name:string )=>{
			let release!:()=>void;
			held.set( name, new Promise<void>( resolve=>release = resolve ) );
			return release;
		};
		return { fixture, go, hold, logTabs, rights: rights.store, created: ()=>created.mock.calls.map( ([c])=>c ), fail: ( lookup:string )=>down.add( lookup ) };
	};

	//the tabs:  Connections, Templates, Groups, Flows, Machines, Lines, Reasons, Endpoint, Watch, Logs, Log Settings (#337 put the two historian tabs beside Connections, #455 the flows' beside Groups, #404 OEE's two after them and #409 Lines between those, #388 the endpoint, #419 the watch list's)
	it( 'builds Log Settings again for the gateway it switched to', async ()=>{
		const { go, logTabs } = await open( 10 );
		await go( 'B' );
		expect( logTabs.settings.mock.calls ).toEqual( [[1], [2]] );
	} );

	it( 'and Logs', async ()=>{
		const { go, logTabs } = await open( 9 );
		await go( 'B' );
		expect( logTabs.logs.mock.calls ).toEqual( [[gateways['A']], [gateways['B']]] );
	} );

	//#388:  the Endpoint tab reads the gateway's own endpoint, so a switch builds it again on the other gateway
	it( 'and the Endpoint tab', async ()=>{
		const { fixture, go } = await open( 7 );
		const endpoint = ()=>fixture.debugElement.queryAll( By.directive(EndpointStub) ).map( e=>e.componentInstance.gateway() );
		expect( endpoint() ).toEqual( [gateways['A']] );
		await go( 'B' );
		expect( endpoint() ).toEqual( [gateways['B']] );
	} );

	//#337:  the Templates and Groups lists are the gateway's own tables, so a switch builds them again too, under the page's url
	it( 'and the Templates list, keyed under the page url', async ()=>{
		const { go, created } = await open( 1 );
		await go( 'B' );
		expect( created().map( c=>c.gateway ) ).toEqual( [gateways['A'], gateways['B']] );
		expect( created()[0] ).toEqual( {gateway: gateways['A'], kind: 'templates', url: 'apps/gateways/A'} );
	} );

	it( 'and the Groups list', async ()=>{
		const { go, created } = await open( 2 );
		await go( 'B' );
		expect( created().map( c=>c.kind ) ).toEqual( ['groups', 'groups'] );
	} );
	//#455:  the Flows tab, beside Groups, with the gateway whose flows it lists and the page's url
	it( 'and the Flows list', async ()=>{
		const { fixture, go } = await open( 3 );
		const flows = ()=>fixture.debugElement.queryAll( By.directive(FlowListStub) ).map( e=>[e.componentInstance.gateway(), e.componentInstance.url()] );
		expect( flows() ).toEqual( [[gateways['A'], 'apps/gateways/A']] );
		await go( 'B' );
		expect( flows() ).toEqual( [[gateways['B'], 'apps/gateways/B']] );
	} );
	//#404, #409:  OEE's Machines, Lines and Reasons lists, the gateway's own tables as the historian's are
	it( 'and the Machines, Lines and Reasons lists', async ()=>{
		const machines = await open( 4 );
		await machines.go( 'B' );
		expect( machines.created() ).toEqual( [{gateway: gateways['A'], kind: 'machines', url: 'apps/gateways/A'}, {gateway: gateways['B'], kind: 'machines', url: 'apps/gateways/B'}] );
		TestBed.resetTestingModule();//the page built a second time, on the other tab
		const lines = await open( 5 );
		expect( lines.created().map( c=>c.kind ) ).toEqual( ['lines'] );
		TestBed.resetTestingModule();
		const reasons = await open( 6 );
		expect( reasons.created().map( c=>c.kind ) ).toEqual( ['reasons'] );
	} );
	//the key is the one the resolvers read the rows back under:  the route's segments, decoded, not router.url's percent-encoding
	it( 'keys the lists under the instance decoded', async ()=>{
		const { go, created } = await open( 1 );
		await go( 'My Hub' );
		expect( created()[1].url ).toBe( 'apps/gateways/My Hub' );
	} );

	//#396:  the shift calendars are the application server's, whose page a hub's is too.  A hub's page has their tab, last, so the
	//others keep a gateway's indexes, keyed under its url as the application server's is;  a stand-alone gateway's has none.
	const labels = ( fixture:{ nativeElement:HTMLElement } )=>[...fixture.nativeElement.querySelectorAll( '.mdc-tab__text-label' )].map( l=>l.textContent!.trim() );
	it( "has the Calendars tab on a hub's page, and not on a gateway's", async ()=>{
		const { fixture, go } = await open( 9 );
		expect( labels(fixture) ).toEqual( ['Connections', 'Templates', 'Groups', 'Flows', 'Machines', 'Lines', 'Reasons', 'Endpoint', 'Watch', 'Logs', 'Log Settings', 'Web Sessions'] );
		await go( 'Hub' );
		expect( labels(fixture) ).toEqual( ['Connections', 'Templates', 'Groups', 'Flows', 'Machines', 'Lines', 'Reasons', 'Endpoint', 'Watch', 'Logs', 'Log Settings', 'Web Sessions', 'Calendars'] );
		expect( fixture.componentInstance.instanceId() ).toBe( 4 );
		expect( fixture.componentInstance.tabIndex() ).toBe( 9 );//still on Logs
		fixture.componentInstance.tabIndex.set( 12 );
		await stable( fixture );
		expect( fixture.debugElement.queryAll( By.directive(CalendarListStub) ).map( e=>e.componentInstance.url() ) ).toEqual( ['apps/gateways/Hub'] );
		await go( 'A' );
		expect( fixture.componentInstance.isHub() ).toBe( false );
		expect( labels(fixture) ).not.toContain( 'Calendars' );
	} );

	//#761:  a reader - the demo's guest - was offered Add on Connections, which the hub refuses
	it( "greys Connections' Add, and the calendars', where the caller lacks Create", async ()=>{
		const { fixture, go, rights } = await open( 0, {table: Rights.Read} );
		expect( rights.refusal ).toHaveBeenCalledWith( 'gateway/serverConnections', undefined, Rights.Create, 'the server connections table' );
		expect( fixture.debugElement.query( By.directive(ListStub) ).componentInstance.addRefusal() ).toBe( 'Needs Create on the server connections table.' );
		await go( 'Hub' );
		fixture.componentInstance.tabIndex.set( 12 );
		await stable( fixture );
		expect( fixture.debugElement.query( By.directive(CalendarListStub) ).componentInstance.addRefusal() ).toBe( 'Needs Create on the calendars table.' );
	} );
	it( 'and offers it to whoever holds Create', async ()=>{
		const { fixture } = await open( 0 );
		expect( fixture.debugElement.query( By.directive(ListStub) ).componentInstance.addRefusal() ).toBeUndefined();
	} );
	//#761:  each list's url - where a detail's breadcrumb, Back and Cancel land - redirects to the page, which opens on the list's tab
	it( "names each list tab's url", async ()=>{
		const { fixture, go } = await open( 0 );
		await go( 'Hub' );
		const tabs = ( fixture.debugElement.query( By.directive(InstanceTabs) ).componentInstance as InstanceTabs ).tabs();
		expect( tabs.filter( t=>t.path() ).map( t=>[t.label(), t.path()] ) ).toEqual( [['Templates', 'templates'], ['Groups', 'groups'], ['Flows', 'flows'], ['Machines', 'machines'], ['Lines', 'lines'], ['Reasons', 'reasons'], ['Calendars', 'calendars']] );
	} );

	//the router reuses the page, so a slow lookup answers after the page has moved on
	it( 'keeps the gateway it switched to when an earlier one answers last', async ()=>{
		const { fixture, go, hold } = await open( 0 );
		const release = hold( 'B' );
		await go( 'B' );
		await go( 'Hub' );
		release();
		await stable( fixture );
		const page = fixture.componentInstance;
		expect( [page.gateway(), page.url(), page.isHub(), page.instanceId()] ).toEqual( [gateways['Hub'], 'apps/gateways/Hub', true, 4] );
	} );
	it( "and says nothing of an earlier one's failure", async ()=>{
		const { fixture, go, hold, fail } = await open( 0 );
		const release = hold( 'B' );
		fail( 'B' );
		await go( 'B' );
		await go( 'A' );
		release();
		await stable( fixture );
		expect( fixture.componentInstance.error() ).toBeUndefined();
	} );

	//reviews-issue/web-refactor-review.md #4:  a rejected lookup went unhandled inside the subscription, and the page stayed blank
	const shown = ( fixture:{ nativeElement:HTMLElement } )=>({ tabs: !!fixture.nativeElement.querySelector( 'instance-tabs' ), text: fixture.nativeElement.textContent!.trim() });
	it( 'says why a gateway cannot be loaded, and drops it on the way back', async ()=>{
		const { fixture, go, fail } = await open( 0 );
		fail( 'B' );
		await go( 'B' );
		expect( shown(fixture) ).toEqual( {tabs: false, text: 'Could not load the gateway.  B is down'} );
		await go( 'A' );
		expect( fixture.componentInstance.error() ).toBeUndefined();
		expect( shown(fixture).tabs ).toBe( true );
	} );
	it( 'and why its instance cannot', async ()=>{
		const { fixture, go, fail } = await open( 0 );
		fail( 'B#pk' );
		await go( 'B' );
		expect( shown(fixture) ).toEqual( {tabs: false, text: 'Could not load the gateway.  B is not registered'} );
	} );
} );