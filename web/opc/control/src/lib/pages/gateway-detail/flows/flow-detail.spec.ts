import { Component, forwardRef, input, output } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { MatDialog } from '@angular/material/dialog';
import { By } from '@angular/platform-browser';
import { HeldRights, Rights } from 'jde-access';
import { DetailActions, Mutation, Properties } from 'jde-framework';
import { configureDetailPage, dialogStub } from 'jde-framework/testing';
import { rightsStub } from 'jde-opc/testing';
import { flush, stable } from 'jde-spa/testing';
import { FlowRefusals } from '../../../model/flow-rights';
import { Flow, FlowGraph, FlowRun, FlowVersion } from '../../../model/flow';
import { FlowService } from '../../../services/flow-service';
import { HistGroupAccess } from '../hist-admin/hist-group-access';
import { FlowActivity } from './activity/flow-activity';
import { FlowEditor } from './editor/flow-editor';
import { FlowContext } from './flow-context';
import { flowAccessSubject, FlowDetail } from './flow-detail';
import { FlowDrafts } from './flow-drafts';
import { FlowVersions } from './flow-versions';
import { FlowHistory } from './history/flow-history';

//the tabs' components, standing in for the real ones:  the page is what gives each its inputs.  The editor's is the page's query
//of the editor, which asks it whether the canvas may be replaced.
@Component( {selector: 'flow-editor', template: '', providers: [{ provide: FlowEditor, useExisting: forwardRef( ()=>EditorStub ) }]} )
class EditorStub{ gateway = input<unknown>(); flow = input<Flow>(); source = input<unknown>(); versions = input<unknown>(); outdated = output<void>(); open = output<FlowVersion>(); refusals = input<FlowRefusals>(); deployed = output<unknown>(); enabledChange = output<boolean>(); mayReplace = vi.fn( async ( _title:string )=>true ); }
@Component( {selector: 'flow-activity', template: ''} )
class ActivityStub{ gateway = input<unknown>(); flow = input<unknown>(); versions = input<unknown>(); active = input<boolean>(); refresh = output<void>(); }
@Component( {selector: 'flow-history', template: ''} )
class HistoryStub{ gateway = input<unknown>(); flow = input<unknown>(); versions = input<unknown>(); request = input<unknown>(); }
@Component( {selector: 'flow-versions', template: ''} )
class VersionsStub{ gateway = input<unknown>(); flow = input<unknown>(); versions = input<unknown>(); loading = input<boolean>(); refusal = input<string>(); open = output<unknown>(); openRun = output<FlowRun>(); refresh = output<void>(); }
@Component( {selector: 'flow-context', template: ''} )
class ContextStub{ gateway = input<unknown>(); flow = input<unknown>(); nodes = input<unknown>(); refusal = input<string>(); globalRefusal = input<string>(); }
@Component( {selector: 'hist-group-access', template: ''} )
class AccessStub{ group = input<unknown>(); subject = input<unknown>(); }

//a tab switched to:  its content is made as the bodies' slide starts and ends, which jsdom never says, so each is told it did
const shown = async ( fixture:{ detectChanges():void; whenStable():Promise<unknown>; nativeElement:HTMLElement } )=>{
	await stable( fixture );
	for( const type of ['transitionstart', 'transitionend'] )
		fixture.nativeElement.querySelectorAll( '.mat-mdc-tab-body-content' ).forEach( e=>e.dispatchEvent( new Event( type, {bubbles: true} ) ) );
	await stable( fixture );
};
const labels = ( fixture:{ nativeElement:HTMLElement } )=>Array.from( fixture.nativeElement.querySelectorAll( '.mdc-tab__text-label' ), e=>e.textContent!.trim() );
const graph = ( ...ids:string[] ):FlowGraph=>({ nodes: ids.map( id=>({id, type: 'debug', name: '', x: 0, y: 0, props: {}, wires: []}) ) });
const version = ( n:number, g:FlowGraph ):FlowVersion=>({ id: n, version: n, graph: g, identityId: 1, userName: 'ann' });
const row = { id: 7, name: 'Pump', slug: 'pump', guid: 'g-7', enabled: true, version: 2, trace: 'counts' };

const create = async ( pageRow:object=row, {versions=[version( 2, graph( 'a', 'b' ) ), version( 1, graph( 'a' ) )], draft, held}:{versions?:FlowVersion[]|Error; draft?:FlowGraph; held?:Partial<HeldRights>}={} )=>{
	const rights = rightsStub( held );
	const gateway = { slug: 'g', mutate: vi.fn( async ( _m:Mutation[]|string )=>{} ) };
	const flows = { versions: vi.fn( async ( ..._args:unknown[] )=>{ if( versions instanceof Error ) throw versions; return versions; } ) };
	const dialog = dialogStub( true );//a delete's confirmation
	const {data, snackbar, router} = configureDetailPage( pageRow, {gateway, providers: [{ provide: FlowService, useValue: flows }, { provide: MatDialog, useValue: dialog }, rights.provider]} );
	TestBed.overrideComponent( Properties, {set: {template: '', imports: []}} );//the form reads a whole schema
	TestBed.overrideComponent( FlowDetail, {remove: {imports: [FlowEditor, FlowActivity, FlowHistory, FlowVersions, FlowContext, HistGroupAccess]}, add: {imports: [EditorStub, ActivityStub, HistoryStub, VersionsStub, ContextStub, AccessStub]}} );
	if( draft )
		TestBed.inject( FlowDrafts ).put( (<{guid:string}>pageRow).guid, draft );
	const fixture = TestBed.createComponent( FlowDetail ), page = fixture.componentInstance;
	fixture.detectChanges();//its first change detection runs ngOnInit
	await flush( 3 );
	const mutations = ()=>gateway.mutate.mock.calls.flatMap( ( [m] )=>Array.isArray( m ) ? m.map( x=>x.toString()! ) : [m] );
	return { page, fixture, gateway, flows, snackbar, router, data, dialog, mutations, rights: rights.store };
};

describe( 'FlowDetail', ()=>{
	afterEach( ()=>localStorage.clear() );//the tab a page was left on
	//the editor opens with the current version's graph, once the versions are read
	it( "opens the editor on the current version's graph", async ()=>{
		const d = await create();
		expect( d.flows.versions ).toHaveBeenCalledWith( d.gateway, 7 );
		expect( d.page.source() ).toEqual( {deployed: graph( 'a', 'b' ), version: 2, draft: undefined} );
		expect( d.page.nodes().map( n=>n.id ) ).toEqual( ['a', 'b'] );
		expect( d.page.versions().map( v=>v.version ) ).toEqual( [2, 1] );
	} );
	it( 'opens a flow with nothing deployed on an empty canvas, on the Editor tab', async ()=>{
		const d = await create( {...row, version: null}, {versions: []} );
		d.page.tabIndex.set( 3 );
		d.data.next( {pageData: {row: {...row, id: 8, guid: 'g-8', version: null}, routing: {}, schema: {enums: new Map()}, gateway: d.gateway}} );
		await flush( 3 );
		expect( d.page.source() ).toEqual( {deployed: {nodes: []}, draft: undefined} );
		expect( d.page.tabIndex() ).toBe( 0 );
	} );
	//an import's graph, handed over by the flow's guid, is the editor's draft:  taken once
	it( "opens an import's graph as the editor's draft", async ()=>{
		const d = await create( {...row, version: null}, {versions: [], draft: graph( 'x' )} );
		expect( d.page.source() ).toEqual( {deployed: {nodes: []}, draft: graph( 'x' )} );
		expect( TestBed.inject( FlowDrafts ).take( 'g-7' ) ).toBeUndefined();
	} );
	//an empty canvas would deploy over a version it never showed
	it( 'opens no editor where the versions could not be read', async ()=>{
		const d = await create( row, {versions: new Error( 'the gateway is down' )} );
		expect( d.page.source() ).toBeUndefined();
		expect( d.page.versionsError() ).toContain( 'the gateway is down' );
		d.flows.versions.mockResolvedValue( [version( 2, graph( 'a' ) )] );
		d.page.retry();
		await flush( 3 );
		expect( d.page.source() ).toEqual( {deployed: graph( 'a' ), version: 2, draft: undefined} );
		expect( d.page.versionsError() ).toBeUndefined();
	} );
	//the draft is the page's until the editor has it (reviews-issue/455-flows-web-editor.md #2)
	it( "keeps an import's draft for a Retry", async ()=>{
		const d = await create( {...row, version: null}, {versions: new Error( 'the gateway is down' ), draft: graph( 'x' )} );
		expect( d.page.source() ).toBeUndefined();
		d.flows.versions.mockResolvedValue( [] );
		d.page.retry();
		await flush( 3 );
		expect( d.page.source() ).toEqual( {deployed: {nodes: []}, draft: graph( 'x' )} );
	} );
	//a Refresh answered after the deploy's read is not the versions (reviews-issue/455-flows-web-editor.md #7)
	it( 'takes the newest read of the versions, whatever order the answers come in', async ()=>{
		const d = await create();
		let late!:( v:FlowVersion[] )=>void;
		d.flows.versions.mockImplementationOnce( ()=>new Promise<FlowVersion[]>( resolve=>late = resolve ) );
		d.page.refreshVersions();
		d.flows.versions.mockResolvedValueOnce( [version( 3, graph( 'a', 'b', 'c' ) ), version( 2, graph( 'a', 'b' ) )] );
		d.page.onDeployed( {version: 3, userName: 'ann', running: true, dropped: 0} );
		await flush( 3 );
		expect( [d.page.versions().map( v=>v.version ), d.page.versionsLoading()] ).toEqual( [[3, 2], false] );
		late( [version( 2, graph( 'a', 'b' ) ), version( 1, graph( 'a' ) )] );
		await flush( 3 );
		expect( [d.page.versions().map( v=>v.version ), d.page.versionsLoading()] ).toEqual( [[3, 2], false] );
		expect( d.page.nodes().map( n=>n.id ) ).toEqual( ['a', 'b', 'c'] );
	} );
	it( 'takes a deploy and an enable onto the row, and reads the versions again', async ()=>{
		const d = await create();
		const source = d.page.source();
		d.page.properties.set( new Flow( {...d.page.properties(), name: 'Pump 1'} ) );//typed, not saved
		d.flows.versions.mockResolvedValue( [version( 3, graph( 'a', 'b', 'c' ) ), version( 2, graph( 'a', 'b' ) )] );
		d.page.onDeployed( {version: 3, userName: 'ann', running: true, dropped: 0} );
		d.page.onEnabled( false );
		await flush( 3 );
		expect( [d.page.row.version, d.page.row.enabled, d.page.row.name] ).toEqual( [3, false, 'Pump'] );
		expect( d.page.properties().name ).toBe( 'Pump 1' );//the form keeps what is typed in it
		expect( d.page.versions().map( v=>v.version ) ).toEqual( [3, 2] );
		expect( d.page.source() ).toBe( source );//the canvas is not loaded again:  it holds what was deployed
		expect( d.page.nodes().map( n=>n.id ) ).toEqual( ['a', 'b', 'c'] );
	} );
	//reviews/angular-review4.md #11:  the editor deploys over the version the row has, so the row follows what the page reads
	it( "takes another's deploy onto the row as it is read, and opens it over the canvas", async ()=>{
		const d = await create();
		await stable( d.fixture );
		const editor = <EditorStub>d.fixture.debugElement.query( By.directive( EditorStub ) ).componentInstance, source = d.page.source();
		const theirs = version( 3, graph( 'a', 'theirs' ) );
		d.flows.versions.mockResolvedValue( [theirs, version( 2, graph( 'a', 'b' ) )] );
		editor.outdated.emit();
		await stable( d.fixture );
		expect( [editor.flow()!.version, editor.versions(), d.page.properties().version] ).toEqual( [3, d.page.versions(), 3] );
		expect( d.page.source() ).toBe( source );//what the canvas holds stays
		expect( d.page.nodes().map( n=>n.id ) ).toEqual( ['a', 'theirs'] );
		editor.open.emit( theirs );
		await stable( d.fixture );
		expect( editor.source() ).toEqual( {deployed: graph( 'a', 'theirs' ), version: 3, draft: undefined} );
		d.flows.versions.mockResolvedValue( [version( 2, graph( 'a', 'b' ) )] );//read ahead of it
		await d.page.refreshVersions();
		expect( d.page.row.version ).toBe( 3 );
	} );
	it( 'opens the version deployed since the row was read', async ()=>{
		const d = await create( row, {versions: [version( 3, graph( 'c' ) ), version( 2, graph( 'a', 'b' ) )]} );
		expect( d.page.source() ).toEqual( {deployed: graph( 'c' ), version: 3, draft: undefined} );
	} );
	it( "puts a version's graph back on the canvas", async ()=>{
		const d = await create();
		d.page.tabIndex.set( 1 );
		await d.page.openVersion( d.page.versions()[1] );
		expect( d.page.source() ).toEqual( {deployed: graph( 'a', 'b' ), version: 2, draft: graph( 'a' )} );
		expect( d.page.tabIndex() ).toBe( 0 );
		expect( d.snackbar.info ).toHaveBeenCalledWith( 'Version 1 is on the canvas, not deployed:  Deploy makes it the next version.' );
		await d.page.openVersion( d.page.versions()[0] );//the current one:  no draft
		expect( d.page.source() ).toEqual( {deployed: graph( 'a', 'b' ), version: 2, draft: undefined} );
	} );
	//a load begins the canvas's history again, so the editor asks first where it holds what isn't deployed (reviews-issue/455-flows-web-editor.md #3)
	it( 'opens a version only once the editor lets what it holds go', async ()=>{
		const d = await create();
		await stable( d.fixture );
		const editor = <EditorStub>d.fixture.debugElement.query( By.directive( EditorStub ) ).componentInstance;
		const source = d.page.source();
		editor.mayReplace.mockResolvedValue( false );
		await d.page.openVersion( d.page.versions()[1] );
		expect( editor.mayReplace ).toHaveBeenCalledWith( 'Open version 1 on the canvas?' );
		expect( d.page.source() ).toBe( source );
		editor.mayReplace.mockResolvedValue( true );
		await d.page.openVersion( d.page.versions()[1] );
		expect( d.page.source() ).toEqual( {deployed: graph( 'a', 'b' ), version: 2, draft: graph( 'a' )} );
	} );
	//the Activity tab is live while it is the one shown;  a replay opened from Versions goes to History with it (#456)
	it( 'subscribes the Activity tab while shown, and opens a replay in History', async ()=>{
		const d = await create();
		await stable( d.fixture );
		expect( d.fixture.debugElement.query( By.directive( ActivityStub ) ) ).toBeNull();//a tab's content is made once it is shown
		d.page.tabIndex.set( 1 );
		await shown( d.fixture );
		const activity = <ActivityStub>d.fixture.debugElement.query( By.directive( ActivityStub ) ).componentInstance;
		expect( activity.active() ).toBe( true );
		const run:FlowRun = { id: 5, version: 2, mode: 'dry', userName: 'ann', status: 'completed' };
		d.page.openRun( run );
		await shown( d.fixture );
		expect( [d.page.tabIndex(), activity.active()] ).toEqual( [2, false] );
		const history = <HistoryStub>d.fixture.debugElement.query( By.directive( HistoryStub ) ).componentInstance;
		expect( history.request() ).toEqual( {run, n: 1} );
		d.page.openRun( run );
		expect( d.page.historyRequest() ).toEqual( {run, n: 2} );//the same run asked twice is taken twice
	} );
	//the row's own form:  its name, description and trace level.  A save, a cancel and a delete go to the list, `<page>/flows`,
	//which redirects to the gateway's page
	it( "saves the row's form and goes back to the list", async ()=>{
		const d = await create();
		d.page.properties.set( new Flow( {...d.page.properties(), name: 'Pump 1', trace: null} ) );
		await d.page.onSubmitClick();
		expect( d.mutations() ).toEqual( ['updateFlow( id:7, name:"Pump 1", trace:null )'] );
		expect( d.router.navigate.mock.lastCall![0] ).toEqual( ['..'] );
		d.page.onCancelClick();
		expect( d.router.navigate.mock.lastCall![0] ).toEqual( ['..'] );
		await d.page.onDeleteClick();
		expect( (<{message:string}>d.dialog.open.mock.lastCall![1]!.data).message ).toContain( 'The flow stops.' );
		expect( d.mutations().at( -1 ) ).toBe( 'deleteFlow(id:7)' );
	} );
	//#760:  a reader is offered nothing the gateway would refuse, each greyed with the right it lacks, and Access, which they could
	//neither read nor change, is not a tab of theirs
	it( 'greys what a reader may not do, and shows Access only to whoever may grant', async ()=>{
		const d = await create( row, {held: {table: Rights.Read, row: Rights.Read, administers: false}} );
		expect( d.rights.held ).toHaveBeenCalledWith( 'gateway/flows', 'g-7' );
		expect( d.page.refusals() ).toEqual( {update: 'Needs Update on the flows table.', deploy: 'Needs Update on the flow.', delete: 'Needs Delete on the flows table.', purge: 'Needs Purge on the flows table.', global: 'Needs Update on the flows table.', administers: false} );
		d.page.tabIndex.set( 0 );//not the tab a test before left saved
		await shown( d.fixture );
		expect( labels( d.fixture ) ).toEqual( ['Editor', 'Activity', 'History', 'Versions', 'Context', 'Properties'] );
		expect( (<EditorStub>d.fixture.debugElement.query( By.directive( EditorStub ) ).componentInstance).refusals() ).toBe( d.page.refusals() );
		d.page.tabIndex.set( 3 );
		await shown( d.fixture );
		expect( (<VersionsStub>d.fixture.debugElement.query( By.directive( VersionsStub ) ).componentInstance).refusal() ).toBe( 'Needs Update on the flow.' );
		d.page.tabIndex.set( 4 );
		await shown( d.fixture );
		const context = <ContextStub>d.fixture.debugElement.query( By.directive( ContextStub ) ).componentInstance;
		expect( [context.refusal(), context.globalRefusal()] ).toEqual( ['Needs Update on the flow.', 'Needs Update on the flows table.'] );
		d.page.tabIndex.set( 5 );
		await shown( d.fixture );
		expect( d.page.readonlyFields() ).toEqual( ['slug', 'name', 'description', 'trace'] );
		const actions = <DetailActions>d.fixture.debugElement.query( By.directive( DetailActions ) ).componentInstance;
		expect( [actions.saveRefusal(), actions.deleteRefusal(), actions.purgeRefusal()] ).toEqual( ['Needs Update on the flows table.', 'Needs Delete on the flows table.', 'Needs Purge on the flows table.'] );
		await d.page.openVersion( d.page.versions()[1] );
		expect( d.snackbar.info ).toHaveBeenCalledWith( 'Version 1 is on the canvas.' );//not a deploy's first step, for them
	} );
	//a flow's own row may grant what the table holds back:  a deploy is the row's alone, an edit of the row the table's as well
	it( "takes a flow's own row for a deploy, and the table's too for an edit of the row", async ()=>{
		const d = await create( row, {held: {table: Rights.Read, row: Rights.Read | Rights.Update | Rights.Administer, administers: true}} );
		expect( d.page.refusals() ).toEqual( {update: 'Needs Update on the flows table.', delete: 'Needs Delete on the flows table.', purge: 'Needs Purge on the flows table.', global: 'Needs Update on the flows table.', administers: true} );
		expect( d.page.readonlyFields() ).toEqual( ['slug', 'name', 'description', 'trace'] );
		await stable( d.fixture );
		expect( labels( d.fixture ) ).toContain( 'Access' );
	} );
	//nothing is greyed that isn't known:  the gateway decides
	it( 'offers everything until the rights are known, and asks them of each flow', async ()=>{
		const d = await create( row, {held: {table: undefined, row: undefined, administers: undefined}} );
		expect( d.page.refusals() ).toEqual( {administers: true} );
		expect( d.page.readonlyFields() ).toEqual( ['slug'] );
		d.rights.held.mockResolvedValue( {table: Rights.All, row: Rights.Read, administers: false} );
		d.data.next( {pageData: {row: {...row, id: 8, guid: 'g-8'}, routing: {}, schema: {enums: new Map()}, gateway: d.gateway}} );
		await flush( 3 );
		expect( d.rights.held ).toHaveBeenLastCalledWith( 'gateway/flows', 'g-8' );
		expect( [d.page.refusals().deploy, d.page.refusals().update, d.page.refusals().administers] ).toEqual( ['Needs Update on the flow.', 'Needs Update on the flow.', false] );
	} );
	//reviews-issue/760-read-only-flow.md #1:  Access hides from a reader, so the index the page kept named another tab on the next flow,
	//and Access showed until the rights were read, a reader's saved index on it:  the page keeps the tab's label
	it( 'opens each flow on the tab the last was left on, Access shown or not', async ()=>{
		const reader:HeldRights = { table: Rights.Read, row: Rights.Read, administers: false }, admin:HeldRights = { table: Rights.All, row: Rights.All, administers: true };
		const d = await create( row, {held: reader} );
		const active = ()=>d.fixture.nativeElement.querySelector( '.mdc-tab--active' ).textContent.trim();
		const open = async ( id:number, held:HeldRights )=>{
			d.rights.held.mockResolvedValue( held );
			d.data.next( {pageData: {row: {...row, id, guid: `g-${id}`}, routing: {}, schema: {enums: new Map()}, gateway: d.gateway}} );
			await shown( d.fixture );
			return active();
		};
		d.page.tabIndex.set( 5 );
		await shown( d.fixture );
		expect( active() ).toBe( 'Properties' );
		expect( await open( 8, admin ) ).toBe( 'Properties' );
		d.page.tabIndex.set( 5 );
		await shown( d.fixture );
		expect( active() ).toBe( 'Access' );
		expect( await open( 9, reader ) ).toBe( 'Editor' );//the first, for the one the flow hides
		expect( d.fixture.debugElement.query( By.directive( AccessStub ) ) ).toBeNull();
		expect( await open( 10, admin ) ).toBe( 'Access' );//kept through the reader's flow
	} );
	it( 'shows Access once the rights say so, and where they could not be read', async ()=>{
		const d = await create();
		let answer!:( held:HeldRights )=>void;
		d.rights.held.mockReturnValue( new Promise<HeldRights>( r=>answer = r ) );
		d.data.next( {pageData: {row: {...row, id: 8, guid: 'g-8'}, routing: {}, schema: {enums: new Map()}, gateway: d.gateway}} );
		await stable( d.fixture );
		expect( labels( d.fixture ) ).not.toContain( 'Access' );
		answer( {table: Rights.All, row: Rights.All, administers: true} );
		await stable( d.fixture );
		expect( labels( d.fixture ) ).toContain( 'Access' );
		d.rights.held.mockRejectedValue( new Error( 'down' ) );
		d.data.next( {pageData: {row: {...row, id: 9, guid: 'g-9'}, routing: {}, schema: {enums: new Map()}, gateway: d.gateway}} );
		await stable( d.fixture );
		expect( d.page.refusals() ).toEqual( {administers: true} );//the gateway decides
		expect( labels( d.fixture ) ).toContain( 'Access' );
	} );
	it( "grants on the flow's own resource, as a group's tab does", ()=>{
		expect( flowAccessSubject.key ).toEqual( {schemaName: 'gateway', slug: 'flows'} );
		expect( Object.values( flowAccessSubject.rights ) ).toEqual( ['None', 'Read', 'Update', 'Delete', 'Purge', 'Administer'] );
		expect( flowAccessSubject.held( 'Pump' ) ).toBe( 'read Pump, change it, deploy it or delete it' );
	} );
} );