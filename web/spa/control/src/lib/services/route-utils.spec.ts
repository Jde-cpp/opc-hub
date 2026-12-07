import { TestBed } from '@angular/core/testing';
import { provideRouter, Router, UrlSerializer } from '@angular/router';
import { inAppUrl, isNotFound, isUnlisted, matchConfig, matchLiterals, segmentDisplay } from './route-utils';

//The breadcrumb fallback for a segment nothing names.  "gateways" sat lowercase between "Applications" and the instance.
describe( 'segmentDisplay', ()=>{
	it( 'title-cases a lowercase segment', ()=>{
		expect( segmentDisplay('gateways') ).toBe( 'Gateways' );
	} );
	it( 'splits a camelCase segment into words', ()=>{
		expect( segmentDisplay('appServers') ).toBe( 'App Servers' );
	} );
	it( 'leaves anything that is not a plain identifier alone', ()=>{
		expect( segmentDisplay('OpcHub.debug') ).toBe( 'OpcHub.debug' );
		expect( segmentDisplay('my-target') ).toBe( 'my-target' );
		expect( segmentDisplay('42') ).toBe( '42' );
		expect( segmentDisplay('Already') ).toBe( 'Already' );
	} );
	it( 'decodes before deciding', ()=>{
		expect( segmentDisplay('a%20b') ).toBe( 'a b' );
	} );
	it( 'names the unsaved row', ()=>{
		expect( segmentDisplay('$new') ).toBe( 'New' );
		expect( segmentDisplay('%24new') ).toBe( 'New' );
	} );
} );

//reviews/m3-closing.md #38:  the site's catch-all not-found route matches every url, so a reader of the route table that took it
//for a page - a crumb, AppResolver's card link, the search's scoring - would find one everywhere.  The node browser's own '**'
//(inside gateways/:gateway/:connection) still matches.
describe( 'matchConfig and matchLiterals skip the not-found catch-all', ()=>{
	const routes = [
		{ path: 'apps' },
		{ path: 'apps/gateways/:instance' },
		{ path: 'gateways/:gateway/:connection', children: [{ path: '**' }] },
		{ path: '**', data: {notFound: true} }
	];
	it( 'recognizes the route by its data', ()=>{
		expect( isNotFound(routes[3]) ).toBe( true );
		expect( isNotFound(routes[2].children![0]) ).toBe( false );
	} );
	it( 'finds no page where only the catch-all would match', ()=>{
		expect( matchConfig(routes, ['apps', 'gateways']) ).toBeUndefined();
		expect( matchConfig(routes, ['nonsense']) ).toBeUndefined();
		expect( matchLiterals(routes, ['nonsense']) ).toBe( -1 );
	} );
	it( "still matches a node browse path through the connection's own '**'", ()=>{
		expect( matchConfig(routes, ['gateways', 'gw', 'cn', '5~pump1']) ).toBe( routes[2].children![0] );
		expect( matchLiterals(routes, ['gateways', 'gw', 'cn', '5~pump1']) ).toBe( 1 );
	} );
} );


//#232:  the No access page is a titled top-level route with no children, as the catch-all is, and as much a place to list.
describe( 'isUnlisted', ()=>{
	it( 'is the sign-in, the catch-all and No access, and no other page', ()=>{
		expect( isUnlisted({ path: 'login' }) ).toBe( true );
		expect( isUnlisted({ path: '**', data: {notFound: true} }) ).toBe( true );
		expect( isUnlisted({ path: 'no-access', data: {noAccess: true} }) ).toBe( true );
		expect( isUnlisted({ path: 'gateways', data: {icon: 'hub'} }) ).toBe( false );
		expect( isUnlisted({ path: '' }) ).toBe( false );
	} );
} );

//#232:  `next` is a query parameter, so anyone's to write.  It is gone on to only as a path of this site's.
describe( 'inAppUrl', ()=>{
	const create = ()=>{
		TestBed.configureTestingModule( {providers: [provideRouter( [] )]} );
		const router = TestBed.inject( Router ), urls = TestBed.inject( UrlSerializer );
		return ( next:string|null|undefined )=>{ const tree = inAppUrl( urls, next ); return tree && router.serializeUrl( tree ); };
	};
	it( 'parses a path of the site, its query and its encoding kept', ()=>{
		const url = create();
		expect( url('/access/users') ).toBe( '/access/users' );
		expect( url('/gateways/gw/cn/5~pump%201?tab=history') ).toBe( '/gateways/gw/cn/5~pump%201?tab=history' );
		expect( url('/') ).toBe( '/' );
	} );
	it.each( [undefined, null, '', 'access/users', '//evil.example/x', '/\\evil.example', 'https://evil.example', 'javascript:alert(1)', '/%E0%A4%A'] )( 'refuses %s', next=>{
		expect( create()(next) ).toBeUndefined();
	} );
	it.each( ['/login', '/login?next=/apps', '/no-access', '/no-access?next=/apps'] )( 'refuses %s, which would only come back', next=>{
		expect( create()(next) ).toBeUndefined();
	} );
	it( 'takes a page that only starts like one of the two', ()=>{
		expect( create()('/logins') ).toBe( '/logins' );
	} );
} );