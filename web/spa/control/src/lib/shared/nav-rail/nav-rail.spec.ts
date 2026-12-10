import { TestBed } from '@angular/core/testing';
import { By } from '@angular/platform-browser';
import { MatTooltip } from '@angular/material/tooltip';
import { provideRouter, Router, Routes } from '@angular/router';
import { Provider } from '@angular/core';
import axe from 'axe-core';
import { APP_NAME } from '../../services/document-title';
import { NavOverflow } from './nav-overflow';
import { NavRail } from './nav-rail';
import { Blank, stable } from 'jde-spa/testing';

//#331:  the sections down the left edge of every page, one click from any of them, and under them the favorites the navbar's row
//has no room for.
describe( 'NavRail', ()=>{
	const routes:Routes = [
		{path: '', title: 'Home', component: Blank},
		{path: 'login', title: 'Login', component: Blank},
		{path: 'gateways', title: 'Gateways', component: Blank, data: {icon: 'hub'}},
		{path: 'gateways/:gateway', title: ':gateway', component: Blank},
		{path: 'access', title: 'Access', component: Blank, data: {icon: 'admin_panel_settings'}},
		{path: 'access', children: [{path: ':collection', component: Blank}]},
		{path: 'plain', title: 'Plain', component: Blank},
		{path: 'help', title: 'Help', component: Blank, data: {icon: 'help_outline'}},
		{path: 'no-access', title: 'No access', component: Blank, data: {noAccess: true}},
		{path: '**', title: 'Page not found', component: Blank, data: {notFound: true}}
	];
	const create = async ( {url='/', providers=[]}:{ url?:string, providers?:Provider[] }={} )=>{
		TestBed.configureTestingModule( {providers: [provideRouter( routes ), ...providers]} );
		const router = TestBed.inject( Router );
		await router.navigateByUrl( url );
		const fixture = TestBed.createComponent( NavRail );
		await stable( fixture );
		const rail = fixture.nativeElement as HTMLElement;
		const items = ()=>[...rail.querySelectorAll<HTMLElement>( '.rail-item' )];
		const item = ( name:string )=>items().find( x=>x.getAttribute('aria-label')==name )!;
		return { fixture, rail, router, items, item, overflow: TestBed.inject( NavOverflow ) };
	};
	const names = ( items:HTMLElement[] )=>items.map( x=>x.getAttribute('aria-label') );
	const icon = ( item:HTMLElement )=>item.querySelector( 'mat-icon' )!.textContent;

	it( 'lists the sections of the route table, each by its icon and name, after Home', async ()=>{
		const { items, item } = await create();
		expect( names(items()) ).toEqual( ['Home', 'Gateways', 'Access', 'Plain'] );//no sign-in, no page under a section, no Help - the navbar's ? button - no No access, no catch-all
		expect( items().map( x=>x.getAttribute('href') ) ).toEqual( ['/', '/gateways', '/access', '/plain'] );
		expect( [icon(item('Home')), icon(item('Gateways')), icon(item('Plain'))] ).toEqual( ['home', 'hub', 'link'] );
		expect( item('Access').querySelector('.rail-label')!.textContent ).toBe( 'Access' );
	} );

	it( 'leaves Home to the brand where the site has one', async ()=>{
		const { items } = await create( {providers: [{provide: APP_NAME, useValue: 'OPC Hub'}]} );
		expect( names(items()) ).toEqual( ['Gateways', 'Access', 'Plain'] );
	} );

	it( 'marks the section a page is under, and the one that is the page', async ()=>{
		const { fixture, router, item, rail } = await create( {url: '/access/users'} );
		expect( item('Access').getAttribute('aria-current') ).toBe( 'true' );
		expect( item('Access').classList ).toContain( 'active' );
		expect( rail.querySelectorAll('.active') ).toHaveLength( 1 );//not Home, which every url is under
		await router.navigateByUrl( '/gateways?x=1#top' );
		await stable( fixture );
		expect( item('Gateways').getAttribute('aria-current') ).toBe( 'page' );
		expect( item('Access').getAttribute('aria-current') ).toBeNull();
		await router.navigateByUrl( '/' );
		await stable( fixture );
		expect( item('Home').getAttribute('aria-current') ).toBe( 'page' );
	} );

	it( 'is a navigation landmark of its own name', async ()=>{
		const { rail } = await create();
		expect( rail.querySelector('nav')!.getAttribute('aria-label') ).toBe( 'Sections' );
	} );

	it( 'says it is there while it is, for the navbar to hand it favorites', async ()=>{
		const { fixture, overflow } = await create();
		expect( overflow.hasRail() ).toBe( true );
		fixture.destroy();
		expect( overflow.hasRail() ).toBe( false );
	} );

	it( "draws the favorites the navbar has no room for under the sections, a folder as a menu", async ()=>{
		const { fixture, rail, router, items, item, overflow } = await create( {url: '/gateways/gw'} );
		expect( rail.querySelector('hr') ).toBeNull();
		const link = ( name:string, route:string, icon?:string )=>({ name, route, icon, link: router.parseUrl( route ) });
		overflow.items.set( [link( 'Users', '/access/users', 'person' ), {folderName: 'Plant', items: [link( 'Lamp', '/gateways/gw' )]}, link( 'Access', '/access' )] );
		await stable( fixture );
		expect( names(items()) ).toEqual( ['Home', 'Gateways', 'Access', 'Plain', 'Users', 'Plant', 'Access'] );
		expect( rail.querySelector('hr')!.compareDocumentPosition(item('Users')) & Node.DOCUMENT_POSITION_FOLLOWING ).toBeTruthy();
		const [users, plant, access] = items().slice( 4 );
		expect( [icon(users), icon(plant), icon(access)] ).toEqual( ['person', 'folder', 'star'] );
		plant.click();
		await stable( fixture );
		expect( [...document.querySelectorAll('.mat-mdc-menu-panel a')].map( a=>[a.textContent!.trim(), a.getAttribute('href'), a.getAttribute('aria-current')] ) ).toEqual( [['Lamp', '/gateways/gw', 'page']] );//the open page, marked as in the bar's menu
		await router.navigateByUrl( '/access/users' );
		await stable( fixture );
		expect( users.getAttribute('aria-current') ).toBe( 'page' );
		expect( access.getAttribute('aria-current') ).toBeNull();//a favorite is marked on its own page alone
	} );

	//a phone draws no names, and a long one clips at any width:  a section's title is the site's, and a favorite's the user's
	it( 'gives each item its name as a tooltip', async ()=>{
		const { fixture, overflow, router } = await create();
		overflow.items.set( [{name: 'Users', route: '/access/users', link: router.parseUrl( '/access/users' )}] );
		await stable( fixture );
		const tips = fixture.debugElement.queryAll( By.directive(MatTooltip) ).map( x=>x.injector.get( MatTooltip ) );
		expect( tips.map( x=>[x.message, x.disabled] ) ).toEqual( [['Home', false], ['Gateways', false], ['Access', false], ['Plain', false], ['Users', false]] );
	} );

	it( 'passes axe with favorites and a folder in it', async ()=>{
		const { fixture, rail, router, overflow } = await create( {url: '/access/users'} );
		overflow.items.set( [{name: 'Users', route: '/access/users', link: router.parseUrl( '/access/users' )}, {folderName: 'Plant', items: []}] );
		await stable( fixture );
		expect( ( await axe.run( rail, {rules: {'color-contrast': {enabled: false}}} ) ).violations.map( v=>`${v.id}: ${v.nodes.map( n=>n.html ).join( ' ' )}` ) ).toEqual( [] );//jsdom lays nothing out, so it has no colours to compare
	} );
} );