import { signal } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { provideRouter, Router } from '@angular/router';
import { RouterTestingHarness } from '@angular/router/testing';
import { IAUTH, User } from '../../services/authorization/auth';
import { IENVIRONMENT } from '../../services/environment/environment';
import { NoAccess } from './no-access';
import { Blank, stable } from 'jde-spa/testing';

//#232:  where AuthGuard sends a visitor it refuses and cannot send to sign in.
describe( 'NoAccess', ()=>{
	//`open`:  whether the page asked for opens, standing in for the guard - refused, it comes back here, as the guard's redirect does
	const create = async ( url:string, {login, user, open=false}:{login?:boolean; user?:Partial<User>; open?:boolean}={} )=>{
		const auth = { user: signal<User|undefined>( user as User|undefined ), logout: vi.fn().mockResolvedValue( undefined ) };
		TestBed.configureTestingModule( {providers: [
			provideRouter( [
				{ path: 'no-access', component: NoAccess, data: {noAccess: true} },
				{ path: 'login', component: Blank },
				{ path: 'access/users', component: Blank, canActivate: [()=>open || TestBed.inject( Router ).parseUrl( url )] }
			] ),
			{ provide: IAUTH, useValue: auth },
			{ provide: IENVIRONMENT, useValue: {get: ( key:string )=>key=='login' ? login : undefined} }
		]} );
		const harness = await RouterTestingHarness.create( url );
		await stable( harness.fixture );
		const page:HTMLElement = harness.routeNativeElement!;
		const text = ()=>page.querySelector( '.detail' )!.textContent!.replace( /\s+/g, ' ' ).trim();
		const button = ( label:string )=>[...page.querySelectorAll<HTMLElement>( 'button, a' )].find( b=>b.textContent!.includes(label) );
		const press = async ( label:string )=>{ button( label )!.click(); await stable( harness.fixture ); };
		return { harness, router: TestBed.inject( Router ), auth, page, text, button, press, status: ()=>page.querySelector( '[role=status]' )!.textContent };
	};

	it( 'names the url and every resource it takes', async ()=>{
		const { text, page } = await create( '/no-access?next=%2Faccess%2Fusers&needs=access%2Fusers,access%2Facl' );
		expect( page.querySelector('h1')?.textContent ).toBe( 'No access' );
		expect( text() ).toBe( 'Opening /access/users takes Read on access/users, access/acl.' );
	} );
	it( 'says one of them would do', async ()=>{
		const { text } = await create( '/no-access?next=%2Faccess&needs=access%2Fusers,access%2Froles&any=1' );
		expect( text() ).toBe( 'Opening /access takes Read on one of access/users, access/roles.' );
	} );
	it( 'shows no url, and offers no retry, for a next that is not a path of the site', async ()=>{
		const { text, button } = await create( '/no-access?next=%2F%2Fevil.example&needs=access%2Fusers' );
		expect( text() ).toBe( 'Opening that page takes Read on access/users.' );
		expect( button('Try again') ).toBeUndefined();
		expect( button('Home') ).toBeDefined();
	} );
	it( 'still says so with nothing in the query', async ()=>{
		const { text } = await create( '/no-access' );
		expect( text() ).toBe( 'You have no access to that page.' );
	} );

	it( 'opens the page on Try again where it now may', async ()=>{
		const { router, press } = await create( '/no-access?next=%2Faccess%2Fusers&needs=access%2Fusers', {open: true} );
		await press( 'Try again' );
		expect( router.url ).toBe( '/access/users' );
	} );
	it( 'says the second refusal, which lands on the url already shown', async ()=>{
		const { router, press, status } = await create( '/no-access?next=%2Faccess%2Fusers&needs=access%2Fusers' );
		expect( status() ).toBe( '' );
		await press( 'Try again' );
		expect( router.url ).toBe( '/no-access?next=%2Faccess%2Fusers&needs=access%2Fusers' );
		expect( status() ).toBe( 'Still no access.' );
	} );

	it( 'offers no sign-in where the site has none', async ()=>{
		const { button } = await create( '/no-access?next=%2Faccess%2Fusers', {login: false} );
		expect( button('Sign in') ).toBeUndefined();
	} );
	it( 'signs the user out first, and carries the url to the login page', async ()=>{
		const { router, auth, press } = await create( '/no-access?next=%2Faccess%2Fusers', {user: {id: 'opc\\alice'}} );
		await press( 'Sign in as another user' );
		expect( auth.logout ).toHaveBeenCalledTimes( 1 );
		expect( router.url ).toBe( '/login?next=%2Faccess%2Fusers' );
	} );
	it( 'signs nobody out where nobody is signed in', async ()=>{
		const { router, auth, button, press } = await create( '/no-access?next=%2Faccess%2Fusers' );
		expect( button('Sign in as another user') ).toBeUndefined();
		await press( 'Sign in' );
		expect( auth.logout ).not.toHaveBeenCalled();
		expect( router.url ).toBe( '/login?next=%2Faccess%2Fusers' );
	} );
} );