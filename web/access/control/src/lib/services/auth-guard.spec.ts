import { Component, signal } from '@angular/core';
import { Routes, RouterOutlet } from '@angular/router';
import { AUTH_STORE } from 'jde-framework';
import { IENVIRONMENT } from 'jde-spa';
import { Blank, silence } from 'jde-spa/testing';
import { openRoute } from 'jde-framework/testing';
import { Rights } from '../model/permission';
import { Resource } from '../model/resource';
import { AccessService } from './access-service';
import { AuthGuard } from './auth-guard';
import { RightsStore, RouteNeeds } from './rights-store';

@Component( {template: '<router-outlet/>', imports: [RouterOutlet]} ) class Shell{}

const routes:Routes = [
	{ path: '', component: Blank },
	{ path: 'login', component: Blank },
	{ path: 'no-access', component: Blank, data: {noAccess: true} },
	{ path: 'gateways', component: Blank, canActivate: [AuthGuard] },
	{ path: 'access', component: Blank, canActivate: [AuthGuard], data: {viewAny: ['access/users', 'access/roles']} },
	{ path: 'access', component: Shell, canActivate: [AuthGuard], children: [
		{ path: 'users/:slug', component: Blank, canActivate: [AuthGuard], data: {view: ['access/users', 'access/acl']} },
		{ path: ':collectionDisplay', component: Blank, canActivate: [AuthGuard], data: {view: ['access/:collectionDisplay']} }
	] },
	{ path: 'things/:kind', component: Shell, canActivate: [AuthGuard], data: {view: ['gateway/shell']}, children: [
		{ path: '', component: Blank, canActivate: [AuthGuard] },
		{ path: 'rows/:slug', component: Blank, canActivate: [AuthGuard], data: {view: ['gateway/:kind']} }
	] }
];

//#232:  the guard was `true` for everyone, and a visitor met the server's refusals on the page.
describe( 'AuthGuard', ()=>{
	//`refused`:  the resources the visitor may not read
	const open = async ( url:string, {refused=[], signedIn=false, login, from}:{refused?:string[]; signedIn?:boolean; login?:boolean; from?:string}={} )=>{
		const missing = vi.fn( async ( needs:RouteNeeds, _fresh?:boolean )=>RightsStore.missing( needs, {resources: refused.map( key=>new Resource({id: 1, schemaName: key.split('/')[0], slug: key.split('/')[1], allowed: Rights.All, deleted: null}) ), rows: []} ) );
		const y = await openRoute( {routes, url: from, providers: [
			{ provide: RightsStore, useValue: {missing} },
			{ provide: AccessService, useValue: {isLoggedIn: ()=>signedIn} },
			{ provide: IENVIRONMENT, useValue: {get: ( key:string )=>key=='login' ? login : undefined} }
		]} );
		missing.mockClear();
		await y.harness.navigateByUrl( url );
		const landed = y.router.parseUrl( y.router.url );
		return { ...y, missing, path: y.router.url.split( '?' )[0], query: landed.queryParams };
	};

	it( 'asks nothing for a route that names nothing', async ()=>{
		const { path, missing } = await open( '/gateways', {refused: ['gateway/serverConnections']} );
		expect( path ).toBe( '/gateways' );
		expect( missing ).not.toHaveBeenCalled();
	} );
	it( 'opens a page whose resources the visitor reads', async ()=>{
		const { path, missing } = await open( '/access/users/alice' );
		expect( path ).toBe( '/access/users/alice' );
		expect( missing ).toHaveBeenCalledWith( {all: ['access/users', 'access/acl'], any: undefined}, false );
	} );

	it( 'sends who has not signed in to the login page, with the url asked for', async ()=>{
		const { path, query } = await open( '/access/users/alice?tab=rights', {refused: ['access/acl']} );
		expect( path ).toBe( '/login' );
		expect( query ).toEqual( {next: '/access/users/alice?tab=rights'} );
	} );
	it( 'sends who has to the No access page, with what it takes', async ()=>{
		const { path, query } = await open( '/access/users/alice', {refused: ['access/users', 'access/acl'], signedIn: true} );
		expect( path ).toBe( '/no-access' );
		expect( query ).toEqual( {next: '/access/users/alice', needs: 'access/users,access/acl'} );
	} );
	it( 'sends nobody to a login page the site does not offer', async ()=>{
		const { path, query } = await open( '/access/users/alice', {refused: ['access/acl'], login: false} );
		expect( path ).toBe( '/no-access' );
		expect( query ).toEqual( {next: '/access/users/alice', needs: 'access/acl'} );
	} );
	it( 'says one of several would do', async ()=>{
		const { path, query } = await open( '/access', {refused: ['access/users', 'access/roles'], signedIn: true} );
		expect( path ).toBe( '/no-access' );
		expect( query ).toEqual( {next: '/access', needs: 'access/users,access/roles', any: '1'} );
	} );
	it( 'opens a page one of them opens', async ()=>{
		expect( (await open( '/access', {refused: ['access/users']} )).path ).toBe( '/access' );
	} );

	it( "reads a key's :param from the url", async ()=>{
		const { query } = await open( '/access/roles', {refused: ['access/roles'], signedIn: true} );
		expect( query['needs'] ).toBe( 'access/roles' );
	} );
	it( 'so another collection of the same route opens', async ()=>{
		expect( (await open( '/access/groups', {refused: ['access/roles']} )).path ).toBe( '/access/groups' );
	} );
	it( "reads it from a parent's part of the url too", async ()=>{
		const { missing } = await open( '/things/flows/rows/r1' );
		expect( missing.mock.calls.map( c=>c[0].all ) ).toEqual( [['gateway/shell'], ['gateway/flows']] );
	} );
	it( "checks an empty-path child by its own data, not its parent's", async ()=>{
		const { path, missing } = await open( '/things/flows' );
		expect( path ).toBe( '/things/flows' );
		expect( missing.mock.calls.map( c=>c[0].all ) ).toEqual( [['gateway/shell']] );
	} );
	it( 'opens the form of a row not yet saved, which reads nothing', async ()=>{
		const { path, missing } = await open( '/access/users/$new', {refused: ['access/users', 'access/acl']} );
		expect( path ).toBe( '/access/users/$new' );
		expect( missing ).not.toHaveBeenCalled();
	} );

	it( 'has the rights read again for a navigation from the No access page', async ()=>{
		const { missing } = await open( '/access/roles', {from: '/no-access?next=%2Faccess%2Froles'} );
		expect( missing ).toHaveBeenCalledWith( {all: ['access/roles'], any: undefined}, true );
	} );
	it( 'opens the page where the rights can not be read', async ()=>{
		const warn = silence();
		const y = await openRoute( {routes, providers: [
			{ provide: RightsStore, useValue: {missing: vi.fn().mockRejectedValue( new Error('down') )} },
			{ provide: AccessService, useValue: {isLoggedIn: ()=>false} },
			{ provide: IENVIRONMENT, useValue: {get: ()=>undefined} }
		], url: '/access/roles'} );
		expect( y.router.url ).toBe( '/access/roles' );
		expect( y.forget ).not.toHaveBeenCalled();
		expect( warn ).toHaveBeenCalledTimes( 1 );
	} );

	//the issue's own check:  a reload, which is a first navigation with the user as the store kept them
	it( 'keeps the stored user on the page they reload, through the real store', async ()=>{
		const groups = { resource: {id: 1, schemaName: 'access', slug: 'roles', deleted: null}, allowed: Rights.Read, denied: 0, effective: Rights.Read, sources: [] };
		const access = {
			isLoggedIn: ()=>true, changes: signal( 0 ),
			loadResources: vi.fn( async ()=>[new Resource( {id: 1, schemaName: 'access', slug: 'roles', allowed: Rights.All, deleted: null} )] ),
			ownRights: vi.fn( async ()=>[groups] )
		};
		const y = await openRoute( {routes, providers: [{ provide: AccessService, useValue: access }, { provide: AUTH_STORE, useValue: {isLoggedIn: ()=>true, identity: ()=>'opc\\alice'} }, { provide: IENVIRONMENT, useValue: {get: ()=>undefined} }], url: '/access/roles'} );
		expect( y.router.url ).toBe( '/access/roles' );
		expect( access.ownRights ).toHaveBeenCalledTimes( 1 );
	} );
} );