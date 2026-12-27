import { TestBed } from '@angular/core/testing';
import { provideRouter, Router, Routes } from '@angular/router';
import { NO_ERRORS_SCHEMA, signal, Provider } from '@angular/core';
import { NavigationFocusService } from '../navigation-focus/navigation-focus-service';
import { SearchService } from '../../services/search/search-service';
import { SearchResult } from '../../services/search/search-provider';
import { Favorite, NavBar } from './navbar';
import { IPROFILE_SERVICE } from '../../services/profile/profile-service';
import { RecentVisits } from '../../services/recent-visits';
import { RouteStore } from '../../services/route-store';
import { HELP_TOPICS, HelpAnchor } from '../../services/help/help-topic';
import { IENVIRONMENT } from '../../services/environment/environment';
import { Authorization } from '../authorization/authorization';
import { ThemePicker } from '../theme-picker/theme-picker';
import { Favorites } from './favorites/favorites-dialog';
import { NavOverflow } from '../nav-rail/nav-overflow';
import { APP_NAME } from '../../services/document-title';
import { Blank, flush, MockProfileService, screenSize, silence, stable } from 'jde-spa/testing';

//The bar over the router `routes` builds, with no search and nothing to focus.
const configure = ( routes:Routes, ...providers:Provider[] )=>{
	TestBed.configureTestingModule({ providers: [
		screenSize(),
		provideRouter( routes ),
		{ provide: NavigationFocusService, useValue: {} },
		{ provide: SearchService, useValue: {search: ()=>Promise.resolve([])} },
		...providers
	]});
};

//review3 L9: onSearch called event.preventDefault() and THEN tested event.defaultPrevented - the flag it had just set - so
//the Enter fallback below it was unreachable and Enter with nothing highlighted did nothing.
describe( 'NavBar.onSearch', ()=>{
	const first:SearchResult = {title:'Alice', route:'/access/users/alice'} as SearchResult;

	//NavBar's searchTrigger/searchInput are viewChild() and searchResults is a read-only toSignal, so a rendered fixture
	//would need the whole autocomplete; the handler under test reads only the four members overridden here.
	class TestNavBar extends NavBar{
		override searchTrigger = signal<any>( undefined );
		override searchResults = signal<SearchResult[]>( [first] );
		override searchInput = signal<any>( {nativeElement: {blur: ()=>{}}} );
		selected = vi.fn<( result:SearchResult )=>void>();
		override onSearchSelected( result:SearchResult ){ this.selected( result ); }
	}

	const create = ()=>{
		configure( [{path: 'x', children: [], title: 'X'}] );
		return TestBed.runInInjectionContext( ()=>new TestNavBar() );//NavigationFocusService is inject()ed since C5
	};

	const enter = ()=>new KeyboardEvent( 'keydown', {key:'Enter', cancelable:true} );

	it( 'navigates to the first result when nothing is highlighted', ()=>{
		const navbar = create();
		const event = enter();
		navbar.onSearch( event );
		expect( navbar.selected ).toHaveBeenCalledExactlyOnceWith( first );
		expect( event.defaultPrevented ).toBe( true );//still swallowed - the input must never submit
	} );

	it( 'leaves the highlighted option to the autocomplete', ()=>{
		const navbar = create();
		navbar.searchTrigger.set( {panelOpen: true, activeOption: {}} );
		navbar.onSearch( enter() );
		expect( navbar.selected ).not.toHaveBeenCalled();
	} );

	it( 'honours an event another handler already consumed', ()=>{
		const navbar = create();
		const event = enter();
		event.preventDefault();//as the autocomplete trigger does once it has selected the active option
		navbar.onSearch( event );
		expect( navbar.selected ).not.toHaveBeenCalled();
	} );

	it( 'does nothing when there are no results', ()=>{
		const navbar = create();
		navbar.searchResults.set( [] );
		navbar.onSearch( enter() );
		expect( navbar.selected ).not.toHaveBeenCalled();
	} );

	//reviews/opc-server-search.md #11:  a disabled notice ("Search is unavailable for …") routes to [] - the app root - if picked.
	const notice:SearchResult = {title:'Search is unavailable for External', route:[], disabled:true, source:'nodes'};
	it( 'skips a disabled notice for the first real result', ()=>{
		const navbar = create();
		navbar.searchResults.set( [notice, first] );
		navbar.onSearch( enter() );
		expect( navbar.selected ).toHaveBeenCalledExactlyOnceWith( first );
	} );

	it( 'does nothing when the only result is a disabled notice', ()=>{
		const navbar = create();
		navbar.searchResults.set( [notice] );
		navbar.onSearch( enter() );
		expect( navbar.selected ).not.toHaveBeenCalled();
	} );
} );

//reviews/m3-closing.md #8:  a favorite's route is the serialized - percent-encoded - url it was saved on, and a string
//routerLink encodes its '%' again, so a favorite saved on a node under a browse name with a space never reopened it.
describe( 'NavBar.favoriteMenus', ()=>{
	it( "links each favorite to the url it was saved on, encoded segments and all", ()=>{
		configure( [{path: 'x', children: [], title: 'X'}] );
		const navbar = TestBed.runInInjectionContext( ()=>new NavBar() );
		const route = '/gateways/gw/kep/Simulation%20Examples/Functions';
		navbar.favorites.set( [{name: 'Functions', route}, {name: 'Lamp', folderName: 'Plant', route: '/gateways/gw/kep/A%2BB'}] );
		const router = TestBed.inject( Router );
		const [top, folder] = navbar.favoriteMenus() as any[];
		expect( top.link && router.serializeUrl(top.link) ).toBe( route );
		expect( top.route ).toBe( route );//the stored string stays what `existing` and onFavoriteChange compare
		expect( folder.items[0].link && router.serializeUrl(folder.items[0].link) ).toBe( '/gateways/gw/kep/A%2BB' );
	} );
} );

//reviews/m3-closing.md #17:  the navbar loaded favorites once per document, so a sign-in, a re-login or another user signing in
//on the same browser kept the list it had - and the next star saved that list over the signed-in user's own.
describe( 'NavBar favorites follow the signed-in user', ()=>{
	const lists:Record<string,Favorite[]> = { alice: [{name: "Alice's", route: "/access/users"}], bob: [{name: "Bob's", route: "/gateways"}] };
	const create = ()=>{
		const userKey = signal<string|undefined>( "alice" );
		const save = vi.fn( async ()=>{} );
		configure( [{path: 'x', children: [], title: 'X'}], { provide: IPROFILE_SERVICE, useValue: {userKey, save, load: async ( key:string )=>key=="favorites" && userKey() ? JSON.stringify(lists[userKey()!]) : null} } );
		const navbar = TestBed.runInInjectionContext( ()=>new NavBar() );
		return { navbar, userKey, save };
	};
	const settle = async ()=>{ TestBed.tick(); await flush(); };

	it( "loads the next user's list when the user changes", async ()=>{
		const { navbar, userKey } = create();
		navbar.ngOnInit();
		await settle();
		expect( navbar.favorites()?.map(f=>f.name) ).toEqual( ["Alice's"] );
		userKey.set( "bob" );
		await settle();
		expect( navbar.favorites()?.map(f=>f.name) ).toEqual( ["Bob's"] );
	} );

	it( "saves a star into the signed-in user's own list, not the one the bar had", async ()=>{
		const { navbar, userKey, save } = create();
		navbar.ngOnInit();
		await settle();
		userKey.set( "bob" );
		navbar.route.set( "/apps" );
		await navbar.onFavoriteChange( {name: "Apps", route: "/apps"} );
		const saved = save.mock.calls.at( -1 ) as unknown as [string, string];
		expect( JSON.parse(saved[1]).map((f:Favorite)=>f.name) ).toEqual( ["Bob's", "Apps"] );
	} );
} );

//reviews/angular-review4.md #6:  the bar came up empty where the favorites could not be read, and the next star saved a list of one
//over them
describe( 'NavBar saves a star into the favorites the server holds', ()=>{
	const favorite = ( name:string ):Favorite=>({ name, route: '/gateways/'+name });
	const create = async ( ...held:Favorite[] )=>{
		const service = new MockProfileService();
		service.rows.set( 'favorites', JSON.stringify( held ) );
		configure( [{path: 'x', children: [], title: 'X'}], { provide: IPROFILE_SERVICE, useValue: service } );
		const navbar = TestBed.runInInjectionContext( ()=>new NavBar() );
		const open = async ()=>{ navbar.ngOnInit(); TestBed.tick(); await flush(); };
		const star = ( name:string, change:Favorite|undefined=favorite(name) )=>{ navbar.route.set( '/gateways/'+name ); return navbar.onFavoriteChange( change! ); };
		const names = ()=>JSON.parse( service.rows.get('favorites')! ).map( (f:Favorite)=>f.name );
		return { service, navbar, open, star, names, shown: ()=>navbar.favorites().map( f=>f.name ) };
	};
	afterEach( ()=>{ vi.restoreAllMocks(); } );

	it( 'after a read of them that failed, and shows them', async ()=>{
		const { service, open, star, names, shown } = await create( favorite('a'), favorite('b') );
		silence();
		service.load.mockRejectedValue( new Error('down') );
		await open();
		expect( shown() ).toEqual( [] );//a new profile's
		service.load.mockReset();
		await star( 'c' );
		expect( names() ).toEqual( ['a', 'b', 'c'] );
		expect( shown() ).toEqual( ['a', 'b', 'c'] );
	} );

	it( 'beside what another tab has starred, renamed or dropped since', async ()=>{
		const { service, open, star, names, shown } = await create( favorite('a'), favorite('b') );
		await open();
		service.rows.set( 'favorites', JSON.stringify([favorite('b'), favorite('other')]) );
		await star( 'c' );
		expect( names() ).toEqual( ['b', 'other', 'c'] );
		await star( 'b', {...favorite('b'), name: 'renamed', folderName: 'Plant'} );
		expect( names() ).toEqual( ['renamed', 'other', 'c'] );
		await star( 'other', null as any );
		expect( names() ).toEqual( ['renamed', 'c'] );
		expect( shown() ).toEqual( ['renamed', 'c'] );
	} );

	it( 'the last of two made together shown', async ()=>{
		const { open, star, names, shown } = await create();
		await open();
		const first = star( 'a' );
		await flush();
		await Promise.all( [first, star( 'b' )] );
		expect( names() ).toEqual( ['a', 'b'] );
		expect( shown() ).toEqual( ['a', 'b'] );
	} );
} );

//Help is the ? button on every page, so it is no favorite a new profile starts with.
describe( 'NavBar and the help route', ()=>{
	const create = ()=>{
		configure( [
			{path: 'z', title: 'Z', component: Blank},
			{path: 'help', title: 'Help', component: Blank}
		] );
		return TestBed.runInInjectionContext( ()=>new NavBar() );
	};
	it( 'leaves it out of the default favorites', ()=>{
		const navbar = create();
		expect( navbar.defaultFavorites.map(f=>f.route) ).toEqual( ['/z'] );
	} );
} );

//reviews/m3-closing.md #38:  the site's not-found catch-all is a titled top-level route with no children, so it passed every
//filter the default favorites use;  and the url that reached it is a mistake, not a page to put on Recently visited.
describe( 'NavBar and the not-found route', ()=>{
	const create = ()=>{
		const visit = vi.fn( async ()=>{} );
		configure( [
			{path: 'x', title: 'X', children: [{path: 'y', component: Blank}]},
			{path: 'z', title: 'Z', component: Blank},
			{path: 'no-access', title: 'No access', component: Blank, data: {noAccess: true}},//#232:  a page, and no place to go either
			{path: '**', title: 'Page not found', component: Blank, data: {notFound: true}}
		], { provide: RecentVisits, useValue: {visit} } );
		return { navbar: TestBed.runInInjectionContext( ()=>new NavBar() ), visit };
	};

	it( 'leaves it out of the default favorites', ()=>{
		const { navbar } = create();
		expect( navbar.defaultFavorites.map(f=>f.route) ).toEqual( ['/z'] );
	} );

	it( 'does not record a not-found url as visited', async ()=>{
		const { navbar, visit } = create();
		navbar.ngOnInit();
		const router = TestBed.inject( Router );
		await router.navigateByUrl( '/x/y' );
		expect( visit ).toHaveBeenCalledTimes( 1 );
		await router.navigateByUrl( '/no/such/page' );
		expect( visit ).toHaveBeenCalledTimes( 1 );
		expect( navbar.crumbs().slice(1).every(c=>!c.path) ).toBe( true );//no crumb links to the catch-all
	} );
} );

//reviews-issue/251-resource-page.md #13:  a crumb is named from the children RouteStore keeps under its parent url, and the bare
//last segment was tried too - so the access schema's `roles` resource took the section's Roles list's name.  Every key is the
//absolute url now (reviews/angular-refactor.md B12), so there is no bare one to try.
describe( 'NavBar crumbs', ()=>{
	const create = ()=>{
		configure( [{path: 'access', children: [
			{path: 'users/:slug', component: Blank},
			{path: 'resources/:schema/:slug', component: Blank},
			{path: ':collectionDisplay', component: Blank}
		]}], { provide: RecentVisits, useValue: {visit: vi.fn( async ()=>{} )} } );
		const store = TestBed.inject( RouteStore );
		store.setChildren( "access", [{path: "users", title: "Users"}, {path: "roles", title: "Roles"}] );
		store.setChildren( "/access/users", [{path: "alice", title: "Alice Ng"}] );//a writer's leading slash is the same key
		store.setChildren( "access/resources", [{path: "access/roles", title: "role table"}] );
		const navbar = TestBed.runInInjectionContext( ()=>new NavBar() );
		navbar.ngOnInit();
		return navbar;
	};
	const titles = ( navbar:NavBar )=>navbar.crumbs().map( c=>c.title );

	it( "names a ':param' segment from a farther parent, not a bare key spelled the same", async ()=>{
		const navbar = create();
		await TestBed.inject( Router ).navigateByUrl( '/access/resources/access/roles' );
		expect( titles(navbar).at(-1) ).toBe( "role table" );
	} );

	it( "names a row from its list's entry, under the list's url", async ()=>{
		const navbar = create();
		await TestBed.inject( Router ).navigateByUrl( '/access/users/alice' );
		expect( titles(navbar).slice(-2) ).toEqual( ["Users", "Alice Ng"] );
	} );
} );

//The ? button opens the section the page names (HelpAnchor) - a section of the url's own topic, never of the help index.
describe( 'NavBar help', ()=>{
	const create = ()=>{
		configure( [], { provide: RecentVisits, useValue: {visit: vi.fn( async ()=>{} )} }, { provide: HELP_TOPICS, multi: true, useValue: [{id: 'gateways', title: 'Gateways', url: 'gateways.md', routes: ['apps/gateways/:instance']}, {id: 'gateways/groups', title: 'Historian groups', url: 'groups.md', routes: ['apps/gateways/:instance/groups']}] } );
		const navbar = TestBed.runInInjectionContext( ()=>new NavBar() );
		TestBed.inject( HelpAnchor ).fragment.set( 'endpoint' );
		return navbar;
	};

	it( "opens the section the page names", ()=>{
		const navbar = create();
		navbar.route.set( '/apps/gateways/OpcHub.debug' );
		expect( navbar.helpRoute() ).toEqual( ['/help', 'gateways'] );
		expect( navbar.helpFragment() ).toBe( 'endpoint' );
	} );

	it( "opens a page split out of another's by its segments", ()=>{
		const navbar = create();
		navbar.route.set( '/apps/gateways/OpcHub.debug/groups/pump0' );
		expect( navbar.helpRoute() ).toEqual( ['/help', 'gateways', 'groups'] );//not 'gateways/groups', which a link carries as %2F
	} );

	it( "names no section on the help index", ()=>{
		const navbar = create();
		navbar.route.set( '/help/gateways' );
		expect( navbar.helpRoute() ).toEqual( ['/help'] );
		expect( navbar.helpFragment() ).toBeUndefined();
	} );
} );

//docs/chat/spec.md *The panel*, #701:  the Assistant button is there only where the site's environment names a chat service, and
//a site that names none - every install - makes no request for it.  With one, nothing is asked until the button is pressed.
describe( 'NavBar assistant', ()=>{
	afterEach( ()=>vi.unstubAllGlobals() );

	//the bar as it is drawn, its own row alone:  the sign-in, the theme picker and the star are not what is asked about
	const create = async ( environment?:Record<string,unknown> )=>{
		const fetch = vi.fn( async ()=>new Response( JSON.stringify({on: true, notice: 'A notice.', suggestions: []}), {status: 200, headers: {'Content-Type': 'application/json'}} ) );
		vi.stubGlobal( 'fetch', fetch );
		configure( [], { provide: RecentVisits, useValue: {visit: vi.fn( async ()=>{} )} }, ...( environment ? [{ provide: IENVIRONMENT, useValue: {get: ( key:string )=>environment[key]} }] : [] ) );
		TestBed.overrideComponent( NavBar, {remove: {imports: [Authorization, ThemePicker, Favorites]}, add: {schemas: [NO_ERRORS_SCHEMA]}} );//not CUSTOM_ELEMENTS_SCHEMA:  `authorization` and `favorites` have no dash
		const fixture = TestBed.createComponent( NavBar );
		await stable( fixture );
		const bar = fixture.nativeElement as HTMLElement;
		return { fixture, fetch, bar, button: bar.querySelector( 'chat-button button' ) as HTMLButtonElement|null };
	};

	it.each( [['no environment', undefined], ['an environment that names no chat', {banner: 'Live demo'}]] as const )( 'has no button and makes no request with %s', async ( _, environment )=>{
		const { fetch, bar, button } = await create( environment );
		expect( bar.querySelector('a[aria-label="Help"]') ).not.toBeNull();
		expect( button ).toBeNull();
		expect( fetch ).not.toHaveBeenCalled();
	} );

	it( 'has the button before Help where the environment names a chat, and asks nothing until it is pressed', async ()=>{
		const { fixture, fetch, bar, button } = await create( {chat: '/chat'} );
		expect( button!.getAttribute('aria-label') ).toBe( 'Assistant' );
		expect( button!.getAttribute('aria-expanded') ).toBe( 'false' );
		const help = bar.querySelector( 'a[aria-label="Help"]' )!;
		expect( button!.compareDocumentPosition(help) & Node.DOCUMENT_POSITION_FOLLOWING ).toBeTruthy();
		expect( document.querySelector('chat-panel') ).toBeNull();
		expect( fetch ).not.toHaveBeenCalled();

		await import( '../chat/chat-panel' );//loaded, so the press waits a turn for it
		button!.click();
		await stable( fixture );
		expect( document.querySelector('chat-panel') ).not.toBeNull();
		expect( fetch ).toHaveBeenCalledExactlyOnceWith( '/chat/status', {cache: 'no-store'} );
	} );
} );

//#331:  beside a rail the sections are the rail's, and so is each favorite the bar's row has no room for, the last first.
describe( 'NavBar beside a rail', ()=>{
	afterEach( ()=>{ vi.unstubAllGlobals(); vi.restoreAllMocks(); } );

	const sections:Routes = [{path: '', title: 'Home', component: Blank}, {path: 'gateways', title: 'Gateways', component: Blank, data: {icon: 'hub'}}, {path: 'gateways/:slug', component: Blank, data: {icon: 'lan'}}, {path: 'access', title: 'Access', component: Blank}];
	const favorites:Favorite[] = ['a', 'b', 'c', 'd', 'e', 'f'].map( name=>({ name, route: '/gateways/'+name }) );

	//the bar as a new object, as the specs above make it, with a rail there or not
	const create = ( rail:boolean, ...providers:Provider[] )=>{
		configure( sections, ...providers );
		const overflow = TestBed.inject( NavOverflow );
		overflow.hasRail.set( rail );
		return { navbar: TestBed.runInInjectionContext( ()=>new NavBar() ), overflow };
	};
	const settle = async ()=>{ TestBed.tick(); await flush(); };

	it.each( [[true, []], [false, ['/', '/gateways', '/access']]] as const )( "starts a new profile with no favorites, the sections being the rail's (rail %s)", async ( rail, routes )=>{
		const { navbar } = create( rail );
		navbar.ngOnInit();
		await settle();
		expect( navbar.favorites().map(f=>f.route) ).toEqual( routes );
	} );

	it.each( [[true, ['Users', 'Plant']], [false, ['Home', 'Gateways', 'Users', 'Plant']]] as const )( 'leaves out a favorite that repeats one of its sections, or home (rail %s)', ( rail, names )=>{
		const { navbar } = create( rail );
		navbar.favorites.set( [{name: 'Home', route: '/'}, {name: 'Gateways', route: '/gateways'}, {name: 'Users', route: '/access/users'}, {name: 'Access', folderName: 'Plant', route: '/access'}] );
		expect( navbar.favoriteMenus().map( (x:any)=>x.folderName ?? x.name ) ).toEqual( names );
	} );

	it( "saves a new favorite with its page's icon, for the rail to draw it by", async ()=>{
		const service = new MockProfileService();
		const { navbar } = create( true, { provide: IPROFILE_SERVICE, useValue: service } );
		navbar.ngOnInit();
		await settle();
		navbar.route.set( '/gateways/gw' );
		await navbar.onFavoriteChange( {name: 'Lamp', route: '/gateways/gw'} );
		navbar.route.set( '/access/users' );
		await navbar.onFavoriteChange( {name: 'Users', route: '/access/users'} );
		expect( JSON.parse(service.rows.get('favorites')!) ).toEqual( [{name: 'Lamp', route: '/gateways/gw', icon: 'lan'}, {name: 'Users', route: '/access/users'}] );
	} );

	//a favorite there would be saved, its star gold, and drawn nowhere (reviews-issue/331-navigation-rail.md #1)
	it.each( [[true, [false, false, false, true]], [false, [true, true, true, true]]] as const )( "has no star on a section's page or home (rail %s)", ( rail, starred )=>{
		const { navbar } = create( rail );
		expect( ['/', '/gateways', '/access', '/gateways/gw'].map( route=>{ navbar.route.set( route ); return navbar.starred(); } ) ).toEqual( starred );
	} );

	//The bar drawn in a row `width` wide with 16 of padding at each end:  the brand's 8 of margin, the favorites at 100 each, the
	//search's 360 and the icons' 200, so `width`-600 for the favorites.  jsdom lays nothing out and reads a sheet as its version
	//does, so every size and style the bar reads is given here.
	const draw = async ( {rail=true, width=1010, screen='wide'}:{ rail?:boolean, width?:number, screen?:'wide'|'small'|'extra-small' }={} )=>{
		const row = { width };
		const resized:ResizeObserverCallback[] = [];
		vi.stubGlobal( 'ResizeObserver', class{
			constructor( callback:ResizeObserverCallback ){ resized.push( callback ); }
			observe(){}
			disconnect(){}
		} );
		const computed = globalThis.getComputedStyle;
		vi.spyOn( globalThis, 'getComputedStyle' ).mockImplementation( ( element:Element, pseudo?:string|null )=>
			element.classList.contains( 'docs-navbar-header' ) ? { paddingLeft: '16px', paddingRight: '16px', getPropertyValue: ( name:string )=>name=='--jde-navbar-search-min' ? '360px' : '' } as CSSStyleDeclaration
			: element.classList.contains( 'brand' ) ? { marginRight: '8px' } as CSSStyleDeclaration
			: computed( element, pseudo ) );
		vi.spyOn( Element.prototype, 'clientWidth', 'get' ).mockImplementation( function( this:Element ){ return this.classList.contains( 'docs-navbar-header' ) ? row.width : 0; } );
		vi.spyOn( Element.prototype, 'getBoundingClientRect' ).mockImplementation( function( this:Element ){
			const width = this.classList.contains( 'pin' ) ? 100 : 0;
			const left = this.parentElement?.classList.contains( 'nav-right' ) && !this.nextElementSibling ? 200 : 0;//the icons run from 0 to their last one's right edge
			return { left, right: left+width, width, top: 0, bottom: 0, height: 0, x: left, y: 0, toJSON: ()=>({}) };
		} );
		TestBed.configureTestingModule( {providers: [
			screenSize( screen ),
			provideRouter( sections ),
			{ provide: NavigationFocusService, useValue: {} },
			{ provide: SearchService, useValue: {search: ()=>Promise.resolve([])} },
			{ provide: RecentVisits, useValue: {visit: vi.fn( async ()=>{} )} },
			{ provide: APP_NAME, useValue: 'OPC Hub' }
		]} );
		TestBed.overrideComponent( NavBar, {remove: {imports: [Authorization, ThemePicker, Favorites]}, add: {schemas: [NO_ERRORS_SCHEMA]}} );
		const overflow = TestBed.inject( NavOverflow );
		overflow.hasRail.set( rail );
		const fixture = TestBed.createComponent( NavBar );
		await stable( fixture );
		fixture.componentInstance.favorites.set( favorites );
		await stable( fixture );
		const bar = fixture.nativeElement as HTMLElement;
		const text = ( selector:string )=>[...bar.querySelectorAll( selector )].map( x=>x.textContent!.trim() );
		return {
			fixture, overflow,
			shown: ()=>text( '.pin:not(.overflowed)' ),
			kept: ()=>text( '.pin.overflowed' ),
			handed: ()=>overflow.items().map( (x:any)=>x.name ),
			resize: async ( width:number )=>{
				row.width = width;
				resized.forEach( callback=>callback( [], null as any ) );
				await stable( fixture );
			}
		};
	};

	it( 'hands the rail the favorites its row has no room for, the last first', async ()=>{
		const { shown, kept, handed } = await draw( {width: 1010} );//410 for the favorites
		expect( shown() ).toEqual( ['a', 'b', 'c', 'd'] );
		expect( handed() ).toEqual( ['e', 'f'] );
		expect( kept() ).toEqual( ['e', 'f'] );//still in the bar, unseen, for their width
	} );

	it( 'takes them back, and hands over more, as the row changes size', async ()=>{
		const { shown, handed, resize } = await draw( {width: 1010} );
		await resize( 1201 );
		expect( shown() ).toEqual( ['a', 'b', 'c', 'd', 'e', 'f'] );
		expect( handed() ).toEqual( [] );
		await resize( 1200 );//a hair too full wraps the search:  the last pixel is not counted
		expect( handed() ).toEqual( ['f'] );
		await resize( 700 );
		expect( shown() ).toEqual( [] );
		expect( handed() ).toEqual( ['a', 'b', 'c', 'd', 'e', 'f'] );
	} );

	it( 'leaves the search no room below the small breakpoint, where it has a row of its own', async ()=>{
		const { shown, handed } = await draw( {width: 650, screen: 'small'} );//650 less the padding, the brand's margin and the icons:  410
		expect( shown() ).toEqual( ['a', 'b', 'c', 'd'] );
		expect( handed() ).toEqual( ['e', 'f'] );
	} );

	it( "hands it every one on a phone, whose bar hides them", async ()=>{
		const { shown, handed } = await draw( {width: 2000, screen: 'extra-small'} );
		expect( shown() ).toEqual( [] );
		expect( handed() ).toEqual( ['a', 'b', 'c', 'd', 'e', 'f'] );
	} );

	it( 'keeps every favorite in the bar of a site with no rail', async ()=>{
		const { shown, handed, resize } = await draw( {rail: false, width: 700} );
		expect( shown() ).toEqual( ['a', 'b', 'c', 'd', 'e', 'f'] );
		await resize( 100 );
		expect( shown() ).toEqual( ['a', 'b', 'c', 'd', 'e', 'f'] );
		expect( handed() ).toEqual( [] );
	} );

	it( 'takes its favorites back from the rail when it goes', async ()=>{
		const { fixture, overflow, handed } = await draw( {width: 700} );
		expect( handed() ).toHaveLength( 6 );
		fixture.destroy();
		expect( overflow.items() ).toEqual( [] );
	} );
} );