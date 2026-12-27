import { TestBed } from '@angular/core/testing';
import { SnackbarService } from 'jde-framework';
import { ProfileStore } from 'jde-spa';
import { flush, profileStoreStub } from 'jde-spa/testing';
import { snackbarStub } from 'jde-framework/testing';
import { ACCESS_SERVICE } from '../../services/access-service';
import { PermissionTable } from './permission-table';

//reviews/angular-review4.md #6:  the sort was written as the table went, the user's own read or not
describe( "PermissionTable's sort", ()=>{
	const create = ()=>{
		const store = profileStoreStub(), snackbar = snackbarStub();
		TestBed.configureTestingModule( {providers: [
			{ provide: ProfileStore, useValue: store },
			{ provide: SnackbarService, useValue: snackbar },
			{ provide: ACCESS_SERVICE, useValue: {loadResources: async ()=>[]} }
		]} );
		const fixture = TestBed.createComponent( PermissionTable );
		fixture.componentRef.setInput( 'permissions', [] );
		return { fixture, page: fixture.componentInstance, store, snackbar };
	};

	it( 'is saved as it is clicked, and not as the table goes', async ()=>{
		const { fixture, page, store } = create();
		page.sortData( {active: 'slug', direction: 'desc'} );
		await flush();
		expect( store.save ).toHaveBeenCalledExactlyOnceWith( 'permissionTable', {sort: {active: 'slug', direction: 'desc'}} );
		fixture.destroy();
		await flush();
		expect( store.save ).toHaveBeenCalledTimes( 1 );
	} );

	it( 'says so where it could not be saved', async ()=>{
		const { page, store, snackbar } = create();
		store.save.mockRejectedValueOnce( new Error('down') );
		page.sortData( {active: 'slug', direction: 'desc'} );
		await flush();
		expect( snackbar.exception ).toHaveBeenCalledWith( "Could not save the permission table's sort.", expect.any(Error) );
	} );
} );