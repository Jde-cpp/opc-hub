//ProfileService: the 'IProfileService' implementation ProfileStore persists through - exact QL
//strings against a mocked AppService, and the logged-in predicate behind userKey.

import { TestBed } from '@angular/core/testing';
import { AppService } from './app/app-service';
import { AUTH_STORE, AuthStore } from './auth-store';
import { ProfileService } from './profile-service';
import { fakeJwt } from 'jde-spa/testing';

describe( 'ProfileService', ()=>{
	const create = ()=>{
		localStorage.clear();
		const app = { querySingle: vi.fn(), queryArray: vi.fn(), postQL: vi.fn() };
		TestBed.configureTestingModule( { providers: [{provide: AppService, useValue: app}, {provide: AUTH_STORE, useExisting: AuthStore}, ProfileService] } );
		return { app, authStore: TestBed.inject( AuthStore ), service: TestBed.inject( ProfileService ) };
	};

	it( 'userKey is undefined until a jwt or id marks the user logged in', ()=>{
		const { authStore, service } = create();
		expect( service.userKey() ).toBeUndefined();
		authStore.append( {sessionId:'anon'} );//anonymous REST session: not logged in
		expect( service.userKey() ).toBeUndefined();
		authStore.signIn( {id:'bob'}, 'a1' );
		expect( service.userKey() ).toBe( 'bob' );
		authStore.signIn( {jwt: fakeJwt( {email:'g@x.com', exp:2000000000} )}, 'b2' );//Google login without an id
		expect( service.userKey() ).toBe( 'g@x.com' );
	});

	it( 'load queries profile by url and unwraps value', async ()=>{
		const { app, service } = create();
		app.querySingle.mockResolvedValue( {value:'{"a":1}'} );
		await expect( service.load('qlList/users/views') ).resolves.toBe( '{"a":1}' );
		expect( app.querySingle ).toHaveBeenCalledWith( 'profile( url:$url ){ value }', {url: 'qlList/users/views'} );//a variable, which the url encodes:  a node page's key is its NodeId, `#` and `+` included (reviews/angular-review4.md #8)
	});

	it( 'load returns null when the server has no row', async ()=>{
		const { app, service } = create();
		app.querySingle.mockResolvedValue( null );
		await expect( service.load('k') ).resolves.toBeNull();
	});

	//#587:  a list's index and its views' rows in one read
	it( 'loadRows globs the prefix and keys each value by its url', async ()=>{
		const { app, service } = create();
		app.queryArray.mockResolvedValue( [{url: 'qlList/users/views', value: '[2,1]'}, {url: 'qlList/users/views/1', value: '{"a":1}'}] );
		const rows = await service.loadRows( 'qlList/users/views' );
		expect( app.queryArray ).toHaveBeenCalledWith( 'profiles( url:{glob:$glob} ){ url value }', {glob: 'qlList/users/views*'} );
		expect( [...rows] ).toEqual( [['qlList/users/views', '[2,1]'], ['qlList/users/views/1', '{"a":1}']] );
	});

	it( 'save mutates updateProfile with the escaped value', async ()=>{
		const { app, service } = create();
		await service.save( 'favorites', '[{"name":"a b"}]' );
		expect( app.postQL.mock.calls ).toEqual( [['mutation updateProfile( url:"favorites", value:"[{\\"name\\":\\"a b\\"}]" )']] );
	});

	it( 'save with null deletes the row', async ()=>{
		const { app, service } = create();
		await service.save( 'k', null );
		expect( app.postQL.mock.calls ).toEqual( [['mutation updateProfile( url:"k", value:null )']] );
	});
});