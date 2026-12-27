import { ComponentFixture, TestBed } from '@angular/core/testing';
import { ProfileStore } from 'jde-spa';
import { SnackbarService } from '../../../shared/snackbar/snackbar-service';
import { IGraphQL } from '../../../services/graphql';
import { LogSettings } from '../log-settings';
import { LogDetail } from './log-detail';
import { Paginator } from '../../../shared/paginator/paginator';
import { Entry, LogView } from '../log-entry';
import { flush, profileStoreStub, screenSize } from 'jde-spa/testing';
import { logEntry, snackbarStub } from 'jde-framework/testing';
import { Guid } from '../../../model/guid';
import { ELogLevel } from 'jde-proto/Log';

//review3 C3: the vestigial subscription machinery is gone - subscribe()/unsubscribe(), currentSubscription, the buffer,
//onStrings, applications, connected, paused, start.  `subscription` was never assigned, so unsubscribe() was a permanent
//no-op and every one of its callers was reachable only from commented-out markup.  These pin what SURVIVED.
describe( 'LogDetail after the subscription cull', ()=>{
	const create = ()=>{
		const store = profileStoreStub();
		const snackbar = snackbarStub();
		const ql = { ql: vi.fn().mockResolvedValue({logs: {entries: [logEntry(0), logEntry(1)], strings: []}}) };
		TestBed.configureTestingModule({ providers: [
			screenSize(),
			{ provide: SnackbarService, useValue: snackbar },
			{ provide: ProfileStore, useValue: store }
		]});
		const fixture = TestBed.createComponent( LogDetail );
		fixture.componentRef.setInput( 'service', <IGraphQL><unknown>ql );
		return { fixture, page: fixture.componentInstance, ql, store, snackbar };
	};

	it( 'loads its first page', async ()=>{
		const { page, ql } = create();
		await page.ngOnInit();
		expect( ql.ql ).toHaveBeenCalledTimes( 1 );
		expect( page.isLoading() ).toBe( false );
		expect( page.data.allEntries.length ).toBe( 2 );
	} );

	it( 'reports a failed load instead of leaving the spinner up forever', async ()=>{
		const { page, ql, snackbar } = create();
		ql.ql.mockRejectedValue( new Error("gateway down") );
		await page.ngOnInit();
		expect( snackbar.exception ).toHaveBeenCalledWith( "Could not load log entries.", expect.any(Error) );
	} );

	it( 're-reads from the top on refresh', async ()=>{
		const { page, ql } = create();
		await page.ngOnInit();
		await page.refresh();
		expect( ql.ql ).toHaveBeenCalledTimes( 2 );
	} );

	//reviews/angular-review4.md #6:  it was written as the tab was left, the read landed or not
	it( 'writes the profile as a setting is changed, to what the server holds, and nothing on the way out', async ()=>{
		const { fixture, page, store } = create();
		fixture.destroy();
		expect( store.save ).not.toHaveBeenCalled();
		await page.ngOnInit();
		const [hidden, other] = ['12345678-1234-5678-1234-567812345678', '87654321-4321-8765-4321-876543218765'].map( id=>new Guid(id) );
		await store.update( "logs", null, ()=>JSON.parse( JSON.stringify({level: ELogLevel.Error, hiddenMessages: [other]}) ) );//another tab
		const saved = ()=>new LogSettings( store.save.mock.lastCall![1] );
		page.onMinLevelChange( ELogLevel.Warning );
		await flush();
		expect( [saved().level, saved().hiddenMessages.length] ).toEqual( [ELogLevel.Warning, 1] );
		Object.assign( page.data.allEntries[0], {selected: true, templateId: hidden} );
		page.hideSelectedMessage();
		await flush();
		expect( [saved().level, saved().hiddenMessages.map( g=>g.toString() )] ).toEqual( [ELogLevel.Warning, [other.toString(), hidden.toString()]] );
		page.clearHiddenMessages();
		await flush();
		expect( [saved().level, saved().hiddenMessages] ).toEqual( [ELogLevel.Warning, []] );
	} );

	it( 'no longer offers the subscription surface', ()=>{
		const page:any = create().page;
		for( const gone of ['subscribe', 'unsubscribe', 'onStrings', 'onChangeApplication', 'onLevelChange', 'startChange'] )
			expect( gone in page ).toBe( false );
	} );
} );

//reviews-issue/231-paging.md #6 and #9:  the table and the pager both follow the data source's startIndex.  A step past what
//is loaded used to read on and then show the page at the READ offset, under a pager still reading the old range;  a sort or
//view change cleared the rows but left the pager's range behind;  and with no total bound, Next never stopped.
describe( 'LogDetail paging', ()=>{
	const tick = ()=>flush( 2 );//past the reads' promise chains, and the table's connect(), which pages to 0 on a timer
	const log = ( count:number )=>Array.from( {length: count}, (_, i)=>logEntry(i) );

	const create = async ( available:any[] )=>{
		const serve = ( q:{vars:{limit:number, skip:number}} )=>({logs: {entries: available.slice(q.vars.skip, q.vars.skip+q.vars.limit).map( e=>({...e}) ), strings: []}});//copies:  LogEntries converts them in place
		const ql = { ql: vi.fn( async ( q:{vars:{limit:number, skip:number}} )=>serve(q) ) };
		TestBed.configureTestingModule({ providers: [
			screenSize(),
			{ provide: SnackbarService, useValue: snackbarStub() },
			{ provide: ProfileStore, useValue: profileStoreStub() }
		]});
		const show = vi.spyOn( Paginator, 'showFirstRow' ).mockImplementation( ()=>{} );//the rows are real, and jsdom has no scrollIntoView
		const fixture = TestBed.createComponent( LogDetail );
		fixture.componentRef.setInput( 'service', <IGraphQL><unknown>ql );
		fixture.detectChanges();//ngOnInit
		await tick();
		fixture.detectChanges();//the table and the pager
		await tick();
		return { fixture, page: fixture.componentInstance, ql, serve, show };
	};
	afterEach( ()=>vi.restoreAllMocks() );
	const shown = ( page:LogDetail )=>( (page.data as any).subject.value as Entry[] ).map( e=>e.line );//what the table was last handed
	const range = ( fixture:ComponentFixture<LogDetail> )=>{
		fixture.detectChanges();
		return ( fixture.nativeElement.querySelector('.mat-mdc-paginator-range-label') as HTMLElement ).textContent!.trim();
	};

	it( 'reads on past what is loaded and shows the page the pager is on', async ()=>{
		const { fixture, page, ql } = await create( log(100) );
		expect( page.data.allEntries ).toHaveLength( 63 );//three pages a read
		page.onPagerChange( {startIndex: 43, pageSize: 21} );//the row step that crosses the end of what is loaded
		await tick();
		expect( ql.ql.mock.calls[1][0].vars.skip ).toBe( 63 );
		expect( shown(page) ).toEqual( Array.from({length: 21}, (_,i)=>43+i) );
		expect( range(fixture) ).toBe( '44 – 64 of 100' );
	} );

	//reviews-issue/231-paging.md #7:  the page used to be shown short - empty, on a page turn - for the whole round trip
	it( 'keeps the rows on screen until the read lands', async ()=>{
		const { fixture, page, ql, serve } = await create( log(100) );
		let land!:()=>void;
		ql.ql.mockImplementationOnce( ( q:any )=>new Promise( r=>land = ()=>r(serve(q)) ) );
		page.onPagerChange( {startIndex: 63, pageSize: 21} );
		expect( shown(page) ).toEqual( Array.from({length: 21}, (_,i)=>i) );
		expect( range(fixture) ).toBe( '64 – 84' );
		land();
		await tick();
		expect( shown(page) ).toEqual( Array.from({length: 21}, (_,i)=>63+i) );
	} );

	it( 'knows the total once a read comes back short, and reads no further', async ()=>{
		const { fixture, page, ql } = await create( log(30) );
		expect( page.data.length() ).toBe( 30 );
		page.onPagerChange( {startIndex: 21, pageSize: 21} );
		expect( ql.ql ).toHaveBeenCalledTimes( 1 );
		expect( range(fixture) ).toBe( '22 – 30 of 30' );
		expect( fixture.nativeElement.querySelector('button[aria-label="Next page"]').disabled ).toBe( true );
	} );

	it( 'puts the pager back on the first page on a sort or a view change', async ()=>{
		const { fixture, page } = await create( log(100) );
		page.onPagerChange( {startIndex: 21, pageSize: 21} );
		expect( range(fixture) ).toBe( '22 – 42' );
		page.onSort( {active: 'level', direction: 'asc'} );
		await tick();
		expect( range(fixture) ).toBe( '1 – 21' );
		page.onPagerChange( {startIndex: 21, pageSize: 21} );
		page.refresh();//a view change:  the toolbar selects the view, and the page re-reads
		await tick();
		expect( range(fixture) ).toBe( '1 – 21' );
	} );

	//reviews/angular-review4.md #19:  two reads mixed, and the next read's offset, the count of what is loaded, passed rows over
	describe( 'a read overtaken by one from the top', ()=>{
		//each read answers when it is told to, as the server would at the time
		const held = async ()=>{
			const p = await create( log(200) );
			const reads:{ skip:number, land:( rows?:any[] )=>void, fail:( e:Error )=>void }[] = [];
			p.ql.ql.mockImplementation( q=>new Promise<any>( (resolve, reject)=>reads.push( {skip: q.vars.skip, land: rows=>resolve( rows ? {logs: {entries: rows, strings: []}} : p.serve(q) ), fail: reject} ) ) );
			return { ...p, reads };
		};
		const lines = ( page:LogDetail )=>page.data.allEntries.map( e=>e.line ).sort( (a, b)=>a-b );
		const through = ( end:number )=>Array.from( {length: end}, (_, i)=>i );

		it( 'adds nothing to the rows read since, landing after them or before', async ()=>{
			for( const late of [true, false] ){
				const { page, reads } = await held();
				page.onPagerChange( {startIndex: 63, pageSize: 21} );
				page.onSort( {active: 'level', direction: 'asc'} );
				expect( reads.map( r=>r.skip ) ).toEqual( [63, 0] );
				for( const read of late ? [reads[1], reads[0]] : [reads[0], reads[1]] ){
					read.land();
					await tick();
				}
				expect( lines(page) ).toEqual( through(63) );
				page.onPagerChange( {startIndex: 63, pageSize: 21} );
				expect( reads[2].skip ).toBe( 63 );
				TestBed.resetTestingModule();//built twice:  the two orders
			}
		} );
		it( 'does not end the log, nor say that it failed', async ()=>{
			const { page, reads } = await held();
			const snackbar = TestBed.inject( SnackbarService );
			page.onMinLevelChange( ELogLevel.Error );
			page.onMinLevelChange( ELogLevel.Warning );
			page.refresh();
			reads[0].fail( new Error('offline') );
			reads[2].land();
			await tick();
			reads[1].land( [] );
			await tick();
			expect( page.data.length() ).toBeUndefined();
			expect( snackbar.exception ).not.toHaveBeenCalled();
			expect( lines(page) ).toEqual( through(63) );
		} );
		it( 'keeps the toolbar refreshing for the last read alone', async ()=>{
			const { page, reads } = await held();
			page.refresh();
			page.refresh();
			reads[1].land();
			await tick();
			expect( page.isRefreshing() ).toBe( false );
			page.refresh();
			reads[0].land();
			await tick();
			expect( page.isRefreshing() ).toBe( true );
			reads[2].land();
			await tick();
			expect( page.isRefreshing() ).toBe( false );
		} );
		it( 'lets a page turned during it land beside it', async ()=>{
			const { page, reads } = await held();
			page.onPagerChange( {startIndex: 63, pageSize: 21} );
			page.onPagerChange( {startIndex: 84, pageSize: 21} );
			reads[0].land();
			await tick();
			expect( [lines(page).length, page.isRefreshing()] ).toEqual( [126, true] );
			reads[1].land();
			await tick();
			expect( [lines(page), page.isRefreshing()] ).toEqual( [through(126), false] );
			expect( shown(page)[0] ).toBe( 84 );
		} );
	} );

	//reviews-issue/329-sticky-table-header.md #6:  from the page shown to the one asked for, which showFirstRow tells from a row step
	it( 'turns the page from the log\'s first row', async ()=>{
		const { fixture, page, show } = await create( log(100) );
		page.onPagerChange( {startIndex: 21, pageSize: 21} );
		page.onPagerChange( {startIndex: 22, pageSize: 21} );
		expect( show.mock.calls.map( c=>c.slice(1) ) ).toEqual( [[0, 21], [21, 22]] );
		expect( show.mock.calls[0][0] ).toBe( fixture.nativeElement );
	} );
} );

//reviews/angular-refactor.md B7:  the hide, next and show-hidden buttons the old toolbar parked, against the row clicked.  Lines
//alternate between two messages unless a test says otherwise.
describe( 'LogDetail message actions', ()=>{
	const other = '00000000000000000000000000000002';
	const tick = ()=>flush( 2 );
	const alternating = ( count:number )=>Array.from( {length: count}, (_, i)=>logEntry(i, i%2 ? {templateId: other} : {}) );

	const create = async ( available:any[], profile?:object )=>{
		const ql = { ql: vi.fn( async ( q:{vars:{limit:number, skip:number}} )=>({logs: {entries: available.slice(q.vars.skip, q.vars.skip+q.vars.limit).map( e=>({...e}) ), strings: []}}) ) };
		const snackbar = snackbarStub();
		TestBed.configureTestingModule({ providers: [
			screenSize(),
			{ provide: SnackbarService, useValue: snackbar },
			{ provide: ProfileStore, useValue: profileStoreStub( profile ? {logs: profile} : {} ) }
		]});
		const fixture = TestBed.createComponent( LogDetail );
		fixture.componentRef.setInput( 'service', <IGraphQL><unknown>ql );
		fixture.detectChanges();
		await tick();
		fixture.detectChanges();
		await tick();
		fixture.detectChanges();
		return { fixture, page: fixture.componentInstance, ql, snackbar };
	};
	afterEach( ()=>vi.restoreAllMocks() );
	const shown = ( page:LogDetail )=>( (page.data as any).subject.value as Entry[] ).map( e=>e.line );
	const selected = ( page:LogDetail )=>page.data.allEntries.filter( e=>e.selected ).map( e=>e.line );
	const button = ( fixture:ComponentFixture<LogDetail>, label:string )=>{
		fixture.detectChanges();
		return fixture.nativeElement.querySelector( `button[aria-label="${label}"]` ) as HTMLButtonElement;
	};
	const row = ( fixture:ComponentFixture<LogDetail>, index:number )=>fixture.nativeElement.querySelectorAll( 'mat-row' )[index] as HTMLElement;

	it( 'hides every row of the selected message, remembers it, and shows them again', async ()=>{
		const { fixture, page } = await create( alternating(10) );
		expect( button(fixture, 'Hide this message').disabled ).toBe( true );
		expect( button(fixture, 'Show hidden messages').disabled ).toBe( true );
		row( fixture, 1 ).click();
		expect( button(fixture, 'Hide this message').disabled ).toBe( false );
		button( fixture, 'Hide this message' ).click();
		expect( shown(page) ).toEqual( [0, 2, 4, 6, 8] );
		expect( page.profile.hiddenMessages.map( g=>g.equals(new Guid(other)) ) ).toEqual( [true] );
		expect( button(fixture, 'Hide this message').disabled ).toBe( true );//the selected row went with its message
		button( fixture, 'Show hidden messages' ).click();
		expect( shown(page) ).toEqual( [0, 1, 2, 3, 4, 5, 6, 7, 8, 9] );
		expect( button(fixture, 'Show hidden messages').disabled ).toBe( true );
	} );

	it( 'keeps the messages hidden last time hidden', async ()=>{
		const { fixture } = await create( alternating(10), JSON.parse(JSON.stringify( {hiddenMessages: [new Guid(other)]} )) );
		expect( shown(fixture.componentInstance) ).toEqual( [0, 2, 4, 6, 8] );
		expect( button(fixture, 'Show hidden messages').disabled ).toBe( false );
	} );

	//#597:  the table is a keyboard grid - Shift+Space selects the row's entry as Enter and a click do, and PageDown turns the pager
	it( 'selects a row from the keyboard, and turns the page on PageDown', async ()=>{
		const { fixture, page } = await create( Array.from( {length: 100}, (_, i)=>logEntry(i) ) );
		const cell = ( index:number )=>row( fixture, index ).firstElementChild as HTMLElement;
		const key = ( index:number, name:string, shiftKey=false )=>cell( index ).dispatchEvent( new KeyboardEvent('keydown', {key: name, shiftKey, bubbles: true, cancelable: true}) );
		expect( [fixture.nativeElement.querySelector( 'mat-table' ).getAttribute( "role" ), row( fixture, 2 ).hasAttribute( "tabindex" )] ).toEqual( ["grid", false] );
		key( 2, " ", true );
		expect( selected(page) ).toEqual( [2] );
		key( 4, "Enter" );
		expect( selected(page) ).toEqual( [4] );
		vi.spyOn( Paginator, 'showFirstRow' ).mockImplementation( ()=>{} );
		key( 4, "PageDown" );
		expect( page.data.startIndex() ).toBe( 21 );
		key( 4, "PageUp" );
		key( 4, "PageUp" );
		expect( page.data.startIndex() ).toBe( 0 );
	} );

	//reviews-issue/597-views-keyboard.md #4:  a turn onto a page not read yet keeps the rows on screen, and Shift+Space takes one of them
	it( 'selects the row on screen on Shift+Space while the page after it is read', async ()=>{
		const { fixture, page, ql } = await create( Array.from( {length: 100}, (_, i)=>logEntry(i) ) );
		vi.spyOn( Paginator, 'showFirstRow' ).mockImplementation( ()=>{} );
		const key = ( index:number, name:string, shiftKey=false )=>row( fixture, index ).firstElementChild!.dispatchEvent( new KeyboardEvent('keydown', {key: name, shiftKey, bubbles: true, cancelable: true}) );
		ql.ql.mockImplementation( ()=>new Promise( ()=>{} ) );//the read stays out
		[0, 1, 2].forEach( ()=>{ key( 0, "PageDown" ); fixture.detectChanges(); } );
		expect( [page.data.startIndex(), shown( page )[2]] ).toEqual( [63, 44] );
		key( 2, " ", true );
		expect( selected(page) ).toEqual( [44] );
	} );

	it( 'steps to the next row of the message, reading on past what is loaded', async ()=>{
		const { fixture, page, ql, snackbar } = await create( Array.from( {length: 100}, (_, i)=>logEntry(i, i==1 || i==80 ? {templateId: other} : {}) ) );
		expect( page.data.allEntries ).toHaveLength( 63 );
		row( fixture, 1 ).firstElementChild!.dispatchEvent( new KeyboardEvent('keydown', {key: 'Enter', bubbles: true}) );
		expect( selected(page) ).toEqual( [1] );
		await page.navigateNext();
		expect( ql.ql.mock.calls[1][0].vars.skip ).toBe( 63 );
		expect( selected(page) ).toEqual( [80] );
		expect( shown(page)[0] ).toBe( 63 );//the page it is on, 21 a page
		expect( snackbar.warn ).not.toHaveBeenCalled();
	} );

	//reviews-issue/web-refactor-review.md #5:  Next read one more read's worth and then said there were no more, with dozens left
	const once = ( count:number, ...lines:number[] )=>Array.from( {length: count}, (_, i)=>logEntry(i, lines.includes( i ) ? {templateId: other} : {}) );
	const skips = ( ql:{ ql:ReturnType<typeof vi.fn> } )=>ql.ql.mock.calls.map( ([q])=>q.vars.skip );
	it( 'reads on read after read to the next row of the message', async ()=>{
		const { fixture, page, ql, snackbar } = await create( once(300, 1, 180) );
		row( fixture, 1 ).click();
		await page.navigateNext();
		expect( skips(ql) ).toEqual( [0, 63, 126] );
		expect( selected(page) ).toEqual( [180] );
		expect( snackbar.warn ).not.toHaveBeenCalled();
	} );
	it( 'reads to the end of the log before it says there are no more', async ()=>{
		const { fixture, page, ql, snackbar } = await create( once(100, 1) );
		row( fixture, 1 ).click();
		await page.navigateNext();
		expect( skips(ql) ).toEqual( [0, 63] );
		expect( snackbar.warn ).toHaveBeenCalledExactlyOnceWith( "No more rows of this message." );
		expect( selected(page) ).toEqual( [1] );
	} );
	it( 'tells the end of a log its last read fills exactly by the empty read after it', async ()=>{
		const { fixture, page, ql, snackbar } = await create( once(126, 1) );
		row( fixture, 1 ).click();
		await page.navigateNext();
		expect( skips(ql) ).toEqual( [0, 63, 126] );
		expect( snackbar.warn ).toHaveBeenCalledExactlyOnceWith( "No more rows of this message." );
	} );
	it( 'stops on a failed read, which says so itself', async ()=>{
		const { fixture, page, ql, snackbar } = await create( once(300, 1) );
		row( fixture, 1 ).click();
		ql.ql.mockRejectedValueOnce( new Error( 'offline' ) );
		await page.navigateNext();
		expect( skips(ql) ).toEqual( [0, 63] );
		expect( snackbar.exception ).toHaveBeenCalledTimes( 1 );
		expect( snackbar.warn ).not.toHaveBeenCalled();
	} );
	it( 'stops reading on once a refresh has cleared the row', async ()=>{
		const { fixture, page, ql, snackbar } = await create( once(300, 1) );
		row( fixture, 1 ).click();
		let land!:()=>void;
		const serve = ql.ql.getMockImplementation()!;
		ql.ql.mockImplementationOnce( ( q:any )=>new Promise( r=>land = ()=>r(serve(q)) ) );
		const next = page.navigateNext();
		page.refresh();
		await tick();
		land();
		await next;
		expect( skips(ql) ).toEqual( [0, 63, 0] );
		expect( snackbar.warn ).not.toHaveBeenCalled();
	} );

	it( 'says so when no later row has the message, and reads no further', async ()=>{
		const { fixture, page, ql, snackbar } = await create( alternating(10) );
		row( fixture, 9 ).click();
		await page.navigateNext();
		expect( snackbar.warn ).toHaveBeenCalledWith( "No more rows of this message." );
		expect( selected(page) ).toEqual( [9] );
		expect( ql.ql ).toHaveBeenCalledTimes( 1 );
	} );
} );

//reviews-issue/web-refactor-review.md #2:  the editor's Sort tab could remove every row, as `No sorting` does now, and the table's [matSortActive]="sort[0].active" - and
//LogDataSource's ordering, which reads sort[0] too - threw on the empty sort;  saved, it threw on every later open.
describe( 'LogDetail sort', ()=>{
	beforeEach( ()=>localStorage.clear() );
	const tick = ()=>flush( 2 );
	const create = async ( saved:object[]=[] )=>{
		const ql = { ql: vi.fn( async ()=>({logs: {entries: [logEntry(1), logEntry(2)], strings: []}}) ) };
		const snackbar = snackbarStub();
		//the saved views as the profile holds them:  a row each, by its name's key, and the index
		const keys = saved.map( view=>LogView.key( (view as {name:string}).name ) );
		const rows:[string,string][] = saved.length ? [["logs/views", JSON.stringify( keys )], ...saved.map( (view, i):[string,string]=>[`logs/views/${keys[i]}`, JSON.stringify( view )] )] : [];
		const profileStore = { ...profileStoreStub(), userKey: 'bob', loadRows: async ()=>new Map( rows ) };//signed in, or no view is written
		TestBed.configureTestingModule({ providers: [
			screenSize(),
			{ provide: SnackbarService, useValue: snackbar },
			{ provide: ProfileStore, useValue: profileStore }
		]});
		const fixture = TestBed.createComponent( LogDetail );
		fixture.componentRef.setInput( 'service', <IGraphQL><unknown>ql );
		fixture.detectChanges();
		await tick();
		fixture.detectChanges();
		await tick();
		return { fixture, page: fixture.componentInstance, snackbar, profileStore, ql };
	};
	const unsorted = ( page:LogDetail )=>{
		const view = LogView.copy( page.view() );
		view.sort = [];
		return view;
	};
	const time = { active: 'time', direction: 'desc' };

	it( 'puts time back in a view shown with no sort', async ()=>{
		const { fixture, page, snackbar } = await create();
		page.viewSet.edit( view=>{ view.sort = []; } );//`No sorting`
		page.onViewChange();
		await tick();
		expect( ()=>fixture.detectChanges() ).not.toThrow();
		expect( page.sort ).toEqual( [time] );
		expect( page.data.allEntries ).toHaveLength( 2 );
		expect( snackbar.exception ).not.toHaveBeenCalled();
	} );
	//review #10:  the view changes at once, and awaiting the writes first left the old rows under its columns
	it( 're-reads as soon as the view is another, once, before its writes are done', async ()=>{
		const { page, profileStore, ql } = await create();
		let written!:()=>void;
		profileStore.save.mockReturnValue( new Promise<void>( done=>{ written = done; } ) );
		const reads = ql.ql.mock.calls.length;
		page.viewSet.edit( view=>view.setSort("level", "asc") );//as a header's menu
		page.onViewChange();
		expect( page.sort ).toEqual( [{active: 'level', direction: 'asc'}, time] );
		expect( ql.ql ).toHaveBeenCalledTimes( reads+1 );
		const saving = page.viewSet.saveDraft( page.view(), ()=>page.onViewChange() );//the toolbar's Save
		written();
		await saving;
		expect( page.view().isAdhoc ).toBe( false );
		expect( ql.ql ).toHaveBeenCalledTimes( reads+1 );
	} );
	//#588 review #5:  a rename cleared every row read and the one selected
	it( 'keeps its rows for a view that shows the rows it did, renamed or copied', async ()=>{
		const { page, ql } = await create();
		const reads = ql.ql.mock.calls.length;
		await page.viewSet.add();//a new view, the one shown under another name
		page.onViewChange();//as the toolbar says of it
		expect( page.view().name ).toBe( 'View 2' );
		expect( ql.ql ).toHaveBeenCalledTimes( reads );
		expect( page.data.allEntries ).toHaveLength( 2 );
	} );
	//#592:  a read brings every column, so one shown, hidden, moved or resized keeps the rows read, and the one selected
	it( 'keeps its rows for a change to the columns', async ()=>{
		const { page, ql } = await create();
		const reads = ql.ql.mock.calls.length;
		page.viewSet.edit( view=>view.setDisplayed("file", true) );
		page.onViewChange();
		page.viewSet.edit( view=>view.setWidth("message", 300) );
		page.onViewChange();
		expect( page.displayedColumns() ).toEqual( ["time", "level", "message", "file"] );
		expect( ql.ql ).toHaveBeenCalledTimes( reads );
		page.viewSet.edit( view=>{ view.limit = 50; } );
		page.onViewChange();
		expect( ql.ql ).toHaveBeenCalledTimes( reads+1 );
	} );
	it( 'saves a view with no sort sorted by time', async ()=>{
		const { fixture, page, profileStore } = await create();
		page.viewSet.edit( view=>{ view.sort = []; view.limit = 50; } );//`No sorting`, and a change to save
		await page.viewSet.saveDraft( page.view() );
		expect( ()=>fixture.detectChanges() ).not.toThrow();
		expect( JSON.parse(profileStore.save.mock.calls.find( ([key])=>key=='logs/views/default' )![1]).sort ).toEqual( [time] );
	} );
	it( 'repairs a view saved with no sort as it loads', async ()=>{
		const { fixture, page, snackbar } = await create( [{...LogView.default().toJson( undefined ), name: 'mine', sort: []}] );
		page.viewSet.select( 0 );//the saved view is the set
		page.refresh();
		await tick();
		expect( ()=>fixture.detectChanges() ).not.toThrow();
		expect( page.view().name ).toBe( 'mine' );
		expect( page.sort ).toEqual( [time] );
		expect( snackbar.exception ).not.toHaveBeenCalled();
	} );
	it( 'keeps time after the sort a draft was left with', async ()=>{
		const { page } = await create();
		const view = unsorted( page );
		view.sort = [{active: 'level', direction: 'asc'}];
		page.viewSet.show( view );
		page.onViewChange();
		await tick();
		expect( page.sort ).toEqual( [{active: 'level', direction: 'asc'}, time] );
	} );
	//reviews-issue/593-views-sort.md #3:  a third click cleared the header's sort, and onSort dropped its column from the view's
	it( 'turns a header the other way on each click, never dropping it from the sort', async ()=>{
		const { fixture, page } = await create();
		const level = [...( fixture.nativeElement as HTMLElement ).querySelectorAll<HTMLElement>( 'mat-header-cell .column-label' )].find( e=>e.textContent!.includes("Level") )!;
		const sorts:string[] = [];
		for( let i=0; i<3; ++i ){
			level.click();
			fixture.detectChanges();
			sorts.push( page.sort.map( s=>`${s.active} ${s.direction}` ).join() );
		}
		expect( sorts ).toEqual( ["level asc,time desc", "level desc,time desc", "level asc,time desc"] );
	} );
	//#593:  the header's menu and `Sort by` offer the columns the rows can be ordered by, and the editor is gone
	it( 'sorts by the columns its rows are ordered by, and renders with no view editor', async ()=>{
		const { fixture, page } = await create();
		const element = fixture.nativeElement as HTMLElement;
		expect( Object.keys( page.columns ).filter( c=>page.view().sortable(c) ) ).toEqual( ["time", "level", "message", "file", "function"] );
		expect( [!!element.querySelector( 'view-toolbar' ), !!element.querySelector( 'mat-table' )] ).toEqual( [true, true] );
		expect( element.querySelector( 'ql-list-settings, button[aria-label="Edit view"]' ) ).toBeNull();
	} );
} );