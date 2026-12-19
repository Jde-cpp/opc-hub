//reviews/angular-refactor.md B14:  ProfileStore also kept the browser-local half - a static reader and an instance writer for the
//navbar, and the tab and view indexes under two key schemes, a page's bare key and `<collection>/viewIndex` (since `view`).  LocalPrefs is that
//half on its own, every entry `<owner>/<name>` as JSON.
import { TestBed } from '@angular/core/testing';
import { LocalPrefs, persistedTabIndex } from './local-prefs';

describe( 'LocalPrefs', ()=>{
	const prefs = new LocalPrefs();
	beforeEach( ()=>localStorage.clear() );

	it( 'keeps a value under <owner>/<name> as JSON, and forgets it on null', ()=>{
		expect( prefs.get('navbar', 'showBreadcrumbs', true) ).toBe( true );
		prefs.set( 'navbar', 'showBreadcrumbs', false );
		expect( localStorage.getItem('navbar/showBreadcrumbs') ).toBe( 'false' );
		expect( prefs.get('navbar', 'showBreadcrumbs', true) ).toBe( false );
		prefs.set( 'navbar', 'showBreadcrumbs', null );
		expect( localStorage.getItem('navbar/showBreadcrumbs') ).toBeNull();
	} );

	//a value edited by hand threw in the reader's field initialiser, and the page failed to open (420-clients-live-trend #13)
	it( 'answers the default for a value that is not JSON', ()=>{
		vi.spyOn( console, 'warn' ).mockImplementation( ()=>{} );
		localStorage.setItem( 'gatewayWatch/trendWindow', '10m' );
		expect( prefs.get( 'gatewayWatch', 'trendWindow', 10 ) ).toBe( 10 );
		vi.restoreAllMocks();
	} );
	//views spec *Names*:  the view is remembered by its key, not its place - tabs reorder
	it( 'keeps an owner\'s tab index and view apart, and none of either as no entry', ()=>{
		prefs.setTabIndex( 'users', 2 );
		prefs.setView( 'users', 'night%20shift' );
		expect( localStorage.getItem('users/tabIndex') ).toBe( '2' );
		expect( localStorage.getItem('users/view') ).toBe( '"night%20shift"' );
		expect( [prefs.tabIndex('users'), prefs.view('users')] ).toEqual( [2, 'night%20shift'] );
		prefs.setTabIndex( 'users', 0 );
		prefs.setView( 'users', '' );
		expect( localStorage.getItem('users/tabIndex') ).toBeNull();
		expect( localStorage.getItem('users/view') ).toBeNull();
		expect( [prefs.tabIndex('users'), prefs.view('users')] ).toEqual( [0, ''] );
		localStorage.setItem( 'users/view', '3' );//not a key:  written by hand
		expect( prefs.view('users') ).toBe( '' );
	} );
	//reviews-issue/760-read-only-flow.md #1:  a page whose rows hide a tab keeps the one it was left on by its label
	it( 'keeps a tab label, and none as no entry', ()=>{
		prefs.setTabLabel( 'flow-detail', 'Properties' );
		expect( localStorage.getItem('flow-detail/tabLabel') ).toBe( '"Properties"' );
		expect( prefs.tabLabel('flow-detail') ).toBe( 'Properties' );
		prefs.setTabLabel( 'flow-detail', '' );
		expect( localStorage.getItem('flow-detail/tabLabel') ).toBeNull();
		localStorage.setItem( 'flow-detail/tabLabel', '5' );//an index, not a label
		expect( prefs.tabLabel('flow-detail') ).toBe( '' );
	} );
} );

//reviews/angular-refactor.md A4:  ten pages read the index into a field, forwarded selectedIndexChange into it and wrote it back in
//ngOnDestroy - and node-detail wrote a key per node that nothing ever read.
describe( 'persistedTabIndex', ()=>{
	afterEach( ()=>localStorage.removeItem('somePage/tabIndex') );
	const create = ()=>TestBed.runInInjectionContext( ()=>persistedTabIndex('somePage') );

	it( 'restores the stored index', ()=>{
		localStorage.setItem( 'somePage/tabIndex', '2' );
		expect( create()() ).toBe( 2 );
	} );

	it( 'writes the index back as it changes, and forgets the first tab', ()=>{
		const index = create();
		index.set( 3 );
		TestBed.tick();
		expect( localStorage.getItem('somePage/tabIndex') ).toBe( '3' );
		index.set( 0 );
		TestBed.tick();
		expect( localStorage.getItem('somePage/tabIndex') ).toBeNull();
	} );
} );