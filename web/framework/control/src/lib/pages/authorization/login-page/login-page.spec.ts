import { signal } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { provideRouter } from '@angular/router';
import { EProvider, IAUTH, IENVIRONMENT, User } from 'jde-spa';
import { stable } from 'jde-spa/testing';
import { snackbarStub } from 'jde-framework/testing';
import { GoogleAuthService } from '../../../services/google-auth-service';
import { SnackbarService } from '../../../shared/snackbar/snackbar-service';
import { LoginPage } from './login-page';

describe( 'LoginPage', ()=>{
	const create = async ( {password=true, providers=async ()=>[EProvider.Google]}:{password?:boolean; providers?:()=>Promise<EProvider[]>}={} )=>{
		const user = signal<User|undefined>( undefined );
		//the stored user is read before the first await, as ProtoService.get reads it for AppService.
		const googleAuthClientId = vi.fn( ()=>{ user(); return Promise.resolve( 'client-id' ); } );
		const auth = { user, providers, googleAuthClientId, login: vi.fn(), ...(password ? {loginPassword: vi.fn().mockResolvedValue( undefined )} : {}) };
		const google = { credentialHandler: undefined, initialize: vi.fn().mockResolvedValue( undefined ), renderButton: vi.fn(), prompt: vi.fn() };
		TestBed.configureTestingModule( {providers: [
			provideRouter( [] ),
			{ provide: IAUTH, useValue: auth },
			{ provide: IENVIRONMENT, useValue: {get: ()=>undefined} },
			{ provide: GoogleAuthService, useValue: google },
			{ provide: SnackbarService, useValue: snackbarStub() }
		]} );
		const fixture = TestBed.createComponent( LoginPage );
		await stable( fixture );
		const page:HTMLElement = fixture.nativeElement;
		const buttons = ()=>[...page.querySelectorAll( 'button' )].map( b=>b.textContent?.trim() );
		return { fixture, page, buttons, user, google };
	};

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
} );