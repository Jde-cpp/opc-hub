import { Provider } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { AUTH_STORE, AuthStore } from 'jde-framework';
import { appConfig } from './app.config';

describe( "the site's providers", ()=>{
	it( 'give AUTH_STORE and AuthStore the one store, which holds the one session of the page', ()=>{
		const provider = appConfig.providers.find( p=>'provide' in p && p.provide===AUTH_STORE ) as Provider;
		TestBed.configureTestingModule( {providers: [provider]} );
		expect( TestBed.inject( AUTH_STORE ) ).toBe( TestBed.inject( AuthStore ) );
	} );
} );