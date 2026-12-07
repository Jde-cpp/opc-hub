//#232:  the resources the site's routes name for AuthGuard (data.view, data.viewAny).  A key no table has reads to the guard
//as a table nothing enforces - open - so a misspelt one would guard nothing and say nothing.
import { Route } from '@angular/router';
import { AuthGuard } from 'jde-access';
import { routes } from './app.routes';

//the tables' resources the routes may name:  libs/access/config/access-meta.jsonnet, apps/AppServer/config/app-meta.jsonnet
//and apps/OpcGateway/config/opcGateway-meta.jsonnet
const resources = [
	'access/users', 'access/groups', 'access/roles', 'access/resources', 'access/acl',
	'app/instances', 'app/calendars',
	'gateway/serverConnections', 'gateway/histTemplates', 'gateway/histGroups', 'gateway/oeeMachines', 'gateway/oeeLines', 'gateway/oeeFloors', 'gateway/oeeReasons', 'gateway/flows'
];
const flat = ( rs:Route[], parent='' ):{ url:string; route:Route }[]=>rs.flatMap( route=>{
	const url = `${parent}/${route.path}`;
	return [{ url, route }, ...flat( route.children ?? [], url )];
} );
const keys = ( route:Route ):string[]=>[...( route.data?.['view'] ?? [] ), ...( route.data?.['viewAny'] ?? [] )];

describe( "the site routes' rights", ()=>{
	const all = flat( routes );

	it( 'name only resources the server has', ()=>{
		const named = all.flatMap( ({url, route})=>keys( route ).map( key=>({ url, key }) ) );
		expect( named.length ).toBeGreaterThan( 20 );
		expect( named.filter( ({key})=>key!='access/:collectionDisplay' && !resources.includes(key) ) ).toEqual( [] );
	} );
	it( "fill the access lists' key from collections that are each one", ()=>{
		const list = all.find( ({route})=>keys( route ).includes('access/:collectionDisplay') )!.route;
		expect( list.path ).toBe( ':collectionDisplay' );
		expect( (list.data!['collections'] as {path:string}[]).map( c=>`access/${c.path}` ).filter( key=>!resources.includes(key) ) ).toEqual( [] );
	} );
	it( 'are on routes the guard is on', ()=>{
		expect( all.filter( ({route})=>keys( route ).length && !route.canActivate?.includes(AuthGuard) ).map( x=>x.url ) ).toEqual( [] );
	} );
	it( "are named by every page of one table's row", ()=>{
		expect( all.filter( ({route})=>route.path?.includes(':slug') && !keys( route ).length ).map( x=>x.url ) ).toEqual( [] );
	} );
	it( 'leave the login page, the help, No access and Page not found to everyone', ()=>{
		const open = all.filter( ({route})=>!route.canActivate?.includes(AuthGuard) && route.redirectTo===undefined ).map( x=>x.url );
		expect( open ).toEqual( ['/login', '/help', '/help', '/help/:topic', '/help/:topic/:subtopic', '/no-access', '/**'] );
	} );
} );