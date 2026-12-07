import { signal } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { convertToParamMap, provideRouter, Router } from '@angular/router';
import { EProvider, IAUTH, IENVIRONMENT, User } from 'jde-spa';
import { Blank, fakeJwt, provideRoute, stable } from 'jde-spa/testing';
import { snackbarStub } from 'jde-framework/testing';
import { GoogleAuthService } from '../../../services/google-auth-service';
import { SnackbarService } from '../../../shared/snackbar/snackbar-service';
import { LoginPage } from './login-page';

describe( 'LoginPage', ()=>{
	//`next`:  the url the page was opened with, as jde-access' AuthGuard carries the one it refused (#232)
	const create = async ( {password=true, providers=async ()=>[EProvider.Google], next}:{password?:boolean; providers?:()=>Promise<EProvider[]>; next?:string}={} )=>{
		const user = signal<User|undefined>( undefined );
		//the stored user is read before the first await, as ProtoService.get reads it for AppService.
		const googleAuthClientId = vi.fn( ()=>{ user(); return Promise.resolve( 'client-id' ); } );
		const auth = { user, providers, googleAuthClientId, login: vi.fn(), ...(password ? {loginPassword: vi.fn().mockResolvedValue( undefined )} : {}) };
		const google = { credentialHandler: undefined as ((credential:string)=>void)|undefined, initialize: vi.fn().mockResolvedValue( undefined ), renderButton: vi.fn(), prompt: vi.fn() };
		TestBed.configureTestingModule( {providers: [
			provideRouter( [{ path: '**', component: Blank }] ),
			...(next===undefined ? [] : [provideRoute( {snapshot: {queryParamMap: convertToParamMap( {next} )}} )]),
			{ provide: IAUTH, useValue: auth },
			{ provide: IENVIRONMENT, useValue: {get: ()=>undefined} },
			{ provide: GoogleAuthService, useValue: google },
			{ provide: SnackbarService, useValue: snackbarStub() }
		]} );
		const fixture = TestBed.createComponent( LoginPage );
		await stable( fixture );
		const page:HTMLElement = fixture.nativeElement;
		const buttons = ()=>[...page.querySelectorAll( 'button' )].map( b=>b.textContent?.trim() );
		const router = TestBed.inject( Router );
		const signIn = {
			password: async ()=>{ fixture.componentInstance.form.setValue( {username: 'opc\\alice', password: 'secret'} ); await fixture.componentInstance.onLogin(); await stable( fixture ); },
			Google: async ()=>{ google.credentialHandler!( fakeJwt({email: 'alice@example.com', exp: 1, iss: 'https://accounts.google.com'}) ); await stable( fixture ); }
		};
		return { fixture, page, buttons, user, google, auth, router, signIn, navigate: vi.spyOn( router, 'navigate' ), navigateByUrl: vi.spyOn( router, 'navigateByUrl' ) };
	};
	afterEach( ()=>localStorage.clear() );//the Google sign-in keeps its hint there

	it( "shows the password form where the site's IAuth signs in by password", async ()=>{
		const { page, buttons, google } = await create();
		expect( page.querySelector('form') ).not.toBeNull();
		expect( buttons() ).toEqual( ['Home', 'Login'] );
		expect( google.renderButton ).toHaveBeenCalledTimes( 1 );
	} );

	it( 'shows no form and no Login button where it signs nobody in by password', async ()=>{
		const { page, buttons, google } = await create( {password: false} );
		expect( page.querySelector('form') ).toBeNull();
		expect( buttons() ).toEqual( ['Home'] );
		expect( google.renderButton ).toHaveBeenCalledTimes( 1 );
		expect( page.querySelector('[role=alert]') ).toBeNull();
	} );

	it( 'says so where there is no form and no Google sign-in either', async ()=>{
		const { page, google } = await create( {password: false, providers: async ()=>[]} );
		expect( page.querySelector('[role=alert]')?.textContent ).toContain( 'no Google sign-in' );
		expect( google.renderButton ).not.toHaveBeenCalled();
	} );

	it( "says the server didn't answer where there is no form and the providers don't load", async ()=>{
		const { page } = await create( {password: false, providers: async ()=>{ throw new Error( 'down' ); }} );
		expect( page.querySelector('[role=alert]')?.textContent ).toContain( "didn't answer" );
	} );

	it( 'keeps the form, and says nothing, with no Google sign-in', async ()=>{
		const { page } = await create( {providers: async ()=>[]} );
		expect( page.querySelector('form') ).not.toBeNull();
		expect( page.querySelector('[role=alert]') ).toBeNull();
	} );

	it( 'shows the Google sign-in once, however the stored user changes', async ()=>{
		const { fixture, user, google } = await create( {password: false} );
		user.set( new User() );//a sign-in stores the session, then the identity
		await stable( fixture );
		user.set( new User() );
		await stable( fixture );
		expect( google.renderButton ).toHaveBeenCalledTimes( 1 );
		expect( google.prompt ).toHaveBeenCalledTimes( 1 );
	} );

	//#232:  who has not signed in is sent here with the url they asked for, and signing in is how they get to it.
	describe.each( ['password', 'Google'] as const )( 'after a %s sign-in', how=>{
		it( 'goes on to the url the page was opened with, in its own place in the history', async ()=>{
			const { router, signIn, navigateByUrl } = await create( {next: '/apps/gateways/hub/groups/line%201?tab=nodes'} );
			await signIn[how]();
			expect( router.url ).toBe( '/apps/gateways/hub/groups/line%201?tab=nodes' );
			expect( navigateByUrl ).toHaveBeenCalledWith( expect.anything(), {replaceUrl: true} );
		} );
		it( 'goes home where it was opened with none', async ()=>{
			const { signIn, navigate, navigateByUrl } = await create();
			await signIn[how]();
			expect( navigate ).toHaveBeenCalledWith( [''] );
			expect( navigateByUrl ).not.toHaveBeenCalledWith( expect.anything(), {replaceUrl: true} );
		} );
		it.each( ['//evil.example/x', 'https://evil.example', '/login?next=/apps', '/no-access?next=/apps'] )( "goes home for %s, no page of the site's to go on to", async next=>{
			const { signIn, navigate, navigateByUrl } = await create( {next} );
			await signIn[how]();
			expect( navigate ).toHaveBeenCalledWith( [''] );
			expect( navigateByUrl ).not.toHaveBeenCalledWith( expect.anything(), {replaceUrl: true} );
		} );
	} );
} );