import { TestBed } from '@angular/core/testing';
import { AppService } from 'jde-framework';
import { GATEWAY_SERVICE } from './gateway-service';
import { OpcAuthService } from './opc-auth-service';

describe( 'OpcAuthService', ()=>{
	const create = ()=>{
		const gateway = { login: vi.fn( async ()=>{} ) }, app = { login: vi.fn( async ()=>{} ), logout: vi.fn( async ()=>{} ) };
		TestBed.configureTestingModule({ providers: [
			OpcAuthService,
			{ provide: AppService, useValue: app },
			{ provide: GATEWAY_SERVICE, useValue: {gateways: async ()=>[gateway]} }
		]});
		return { auth: TestBed.inject( OpcAuthService ), app, gateway };
	};

	//reviews/angular-review4.md #12:  it went by what the page load had signed into, so after a reload a password user's went elsewhere
	it( 'signs out at the application server, whichever load signed in', async ()=>{
		const { auth, app, gateway } = create();
		await auth.logout();
		expect( app.logout ).toHaveBeenCalledTimes( 1 );
		expect( [...app.login.mock.calls, ...gateway.login.mock.calls] ).toEqual( [] );
	} );

	it( 'ends whoever is signed in before a password signs in', async ()=>{
		const { auth, app, gateway } = create();
		await auth.loginPassword( "operator", "secret", undefined );
		expect( gateway.login.mock.calls ).toEqual( [["", "operator", "secret"]] );
		expect( app.logout ).toHaveBeenCalledTimes( 1 );
		expect( app.logout ).toHaveBeenCalledBefore( gateway.login );
		expect( app.login ).not.toHaveBeenCalled();
	} );
} );