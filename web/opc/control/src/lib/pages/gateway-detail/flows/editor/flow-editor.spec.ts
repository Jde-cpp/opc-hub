import { TestBed } from '@angular/core/testing';
import { MatDialog } from '@angular/material/dialog';
import { MatTooltip } from '@angular/material/tooltip';
import { By } from '@angular/platform-browser';
import { HttpErrorResponse } from '@angular/common/http';
import { SnackbarService } from 'jde-framework';
import { dialogStub, snackbarStub } from 'jde-framework/testing';
import { ConfirmDialog } from 'jde-framework';
import { stable } from 'jde-spa/testing';
import { Flow, FlowDeployed, FlowGraph, FlowVersion } from '../../../../model/flow';
import { normalizeFlowGraph } from '../../../../model/flow-nodes';
import { FlowRefusals } from '../../../../model/flow-rights';
import { flowBlocksLoader, FlowBlocksStub } from 'jde-opc/testing';
import { FlowService } from '../../../../services/flow-service';
import { FlowBlocksLoader } from '../blocks/flow-blocks-loader';
import { FlowCanvas } from '../canvas/flow-canvas';//here ahead of the editor's own import of it, which then waits for nothing
import { FlowDeployDialog } from './flow-deploy-dialog';
import { FlowEditor, FlowEditorSource } from './flow-editor';

const node = ( id:string, type:string, more:object={} )=>({ id, type, name: '', x: 0, y: 0, props: {}, wires: <string[][]>[], ...more });
const deployed = ():FlowGraph=>normalizeFlowGraph( {nodes: [node( 'in', 'inject', {wires: [['fn']]} ), node( 'fn', 'function', {name: 'Scale', x: 220, props: {code: 'return msg;'}, wires: [['out']]} ), node( 'out', 'debug', {x: 440} )]} );
const row = ( more:object={} )=>new Flow( {id: 7, name: 'Pump', slug: 'pump', guid: 'g', enabled: true, version: 2, ...more} );

const create = async ( {flow=row(), source={deployed: deployed(), version: 2}, refusals}:{flow?:Flow; source?:FlowEditorSource; refusals?:FlowRefusals}={} )=>{
	const answer:FlowDeployed = { version: 3, userName: 'ann', running: true, dropped: 0 };
	const flows = { deploy: vi.fn( async ( ..._args:unknown[] )=>answer ), setEnabled: vi.fn( async ( ..._args:unknown[] )=>{} ), inject: vi.fn( async ( ..._args:unknown[] )=>{} ) };
	const dialog = dialogStub( 'the comment' ), snackbar = snackbarStub(), gateway = { postQL: vi.fn() };
	dialog.answers.set( ConfirmDialog, true );//what the canvas holds may go
	TestBed.configureTestingModule( {providers: [{ provide: FlowService, useValue: flows }, { provide: MatDialog, useValue: dialog }, { provide: SnackbarService, useValue: snackbar }, { provide: FlowBlocksLoader, useValue: flowBlocksLoader() }]} );
	const fixture = TestBed.createComponent( FlowEditor ), editor = fixture.componentInstance;
	fixture.componentRef.setInput( 'gateway', gateway );
	fixture.componentRef.setInput( 'flow', flow );
	fixture.componentRef.setInput( 'source', source );
	if( refusals )
		fixture.componentRef.setInput( 'refusals', refusals );
	const deploys:FlowDeployed[] = [], enabled:boolean[] = [], outdated = vi.fn(), opened = vi.fn();
	editor.deployed.subscribe( d=>deploys.push( d ) );
	editor.enabledChange.subscribe( e=>enabled.push( e ) );
	editor.outdated.subscribe( outdated );
	editor.open.subscribe( opened );
	for( let i=0; i<100 && !editor.ready(); ++i )//the canvas is imported once the editor is shown
		await stable( fixture, 1 );
	expect( fixture.debugElement.query( By.directive( FlowCanvas ) ) ).not.toBeNull();
	await stable( fixture );
	const element = <HTMLElement>fixture.nativeElement;
	const asked = ()=><{version:number; enabled:boolean; fault?:string; newer?:string}>dialog.open.mock.lastCall![1]!.data;
	return { fixture, editor, element, flows, dialog, snackbar, gateway, deploys, enabled, outdated, opened, asked };
};

describe( 'FlowEditor', ()=>{
	beforeEach( ()=>vi.stubGlobal( 'ResizeObserver', class{ observe(){} unobserve(){} disconnect(){} } ) );
	afterEach( ()=>vi.unstubAllGlobals() );

	it( 'opens the version deployed, with nothing to deploy', async ()=>{
		const { editor, element } = await create();
		expect( element.querySelectorAll( 'flow-node-view' ).length ).toBe( 3 );
		expect( editor.graph() ).toEqual( deployed() );
		expect( [editor.dirty(), editor.canDeploy()] ).toEqual( [false, false] );
		expect( element.querySelector( '.state' )!.textContent!.replace( /\s+/g, ' ' ).trim() ).toBe( 'Version 2, enabled' );
		expect( element.querySelector( 'flow-node-form' ) ).toBeNull();
	} );
	//an import's graph, or a version opened from Versions:  on the canvas, over the one deployed, for Deploy to send
	it( 'opens a draft over the version deployed', async ()=>{
		const draft = { nodes: [node( 'in', 'inject', {wires: [[]]} )] };
		const { editor, element, fixture } = await create( {source: {deployed: deployed(), draft}} );
		expect( editor.graph() ).toEqual( draft );
		expect( [editor.dirty(), editor.canDeploy()] ).toEqual( [true, true] );
		expect( element.querySelector( '.dirty' )!.textContent ).toContain( 'changes not deployed' );
		await editor.revert();
		await stable( fixture );
		expect( [editor.graph(), editor.dirty()] ).toEqual( [deployed(), false] );
		fixture.componentRef.setInput( 'source', {deployed: {nodes: []}} );//another flow, with nothing deployed
		fixture.componentRef.setInput( 'flow', row( {id: 8, version: undefined} ) );
		await stable( fixture );
		expect( [editor.graph().nodes.length, editor.dirty(), editor.canDeploy()] ).toEqual( [0, false, true] );//a first deploy, of whatever is drawn
	} );
	//a load begins the history again, so what isn't deployed goes only once it is confirmed (reviews-issue/455-flows-web-editor.md #3)
	it( 'asks before Revert replaces what is not deployed', async ()=>{
		const draft = { nodes: [node( 'in', 'inject', {wires: [[]]} )] };
		const { editor, dialog, fixture } = await create( {source: {deployed: deployed(), draft}} );
		dialog.answers.set( ConfirmDialog, false );
		await editor.revert();
		await stable( fixture );
		expect( (<{title:string}>dialog.open.mock.lastCall![1]!.data).title ).toBe( 'Revert to the version deployed?' );
		expect( [editor.graph(), editor.dirty()] ).toEqual( [draft, true] );
		dialog.answers.set( ConfirmDialog, true );
		await editor.revert();
		await stable( fixture );
		expect( [editor.graph(), editor.dirty()] ).toEqual( [deployed(), false] );
		dialog.open.mockClear();
		expect( await editor.mayReplace( 'x' ) ).toBe( true );//nothing to lose:  nothing asked
		expect( dialog.open ).not.toHaveBeenCalled();
	} );
	it( 'shows the selected node its form, whose edits go to the canvas', async ()=>{
		const { editor, element, fixture } = await create();
		editor.show( 'fn' );
		await stable( fixture );
		expect( editor.selectedNode()?.id ).toBe( 'fn' );
		expect( element.querySelector( 'flow-node-form header h3' )!.textContent ).toBe( 'function' );
		editor.patch( 'fn', {props: {code: 'return msg;', outputs: 150}} );
		await stable( fixture );
		expect( editor.dirty() ).toBe( true );
		expect( [...editor.faults()] ).toEqual( [['fn', '`outputs` must be a whole number, 100 at most.']] );
		expect( element.querySelector( 'flow-node-form .fault' )!.textContent ).toContain( '100 at most' );
		expect( element.querySelector( '[data-f-node-id="fn"]' )!.classList.contains( 'faulty' ) ).toBe( true );
	} );
	//A Function node's block editor (#458) takes the canvas's room and the form's:  its Done is the node's blocks and the code
	//they wrote, one step of the canvas's history, and until then nothing deploys.
	it( "builds a Function node's body from blocks", async ()=>{
		const { editor, element, fixture } = await create();
		editor.show( 'fn' );
		await stable( fixture );
		const blocks = ()=>fixture.debugElement.query( By.directive( FlowBlocksStub ) ), layer = <HTMLElement>element.querySelector( '.work > .blocks' );
		expect( [blocks(), layer.hidden] ).toEqual( [null, true] );
		(<HTMLButtonElement>element.querySelector( '.form .edit-blocks' )).click();//a new node's body:  nothing to ask
		await stable( fixture );
		expect( [editor.blocksOf(), layer.hidden, (<HTMLElement>element.querySelector( '.canvas' )).inert] ).toEqual( ['fn', false, true] );
		expect( (<FlowBlocksStub>blocks().componentInstance).title() ).toBe( 'Scale' );
		editor.patch( 'fn', {name: 'x'} );
		await stable( fixture );
		expect( [editor.dirty(), editor.canDeploy()] ).toEqual( [true, false] );//what the blocks hold is not yet the graph's
		(<FlowBlocksStub>blocks().componentInstance).closed.emit();//Cancel
		await stable( fixture );
		expect( [blocks(), editor.blocksOf(), editor.canDeploy(), editor.selectedNode()!.props] ).toEqual( [null, undefined, true, {code: 'return msg;'}] );
		expect( document.activeElement ).toBe( element.querySelector( '.form .edit-blocks' ) );
		await editor.openBlocks( editor.selectedNode()! );
		await stable( fixture );
		const built = {blocks: {languageVersion: 0, blocks: [{type: 'flow_return', id: 'r'}]}};
		(<FlowBlocksStub>blocks().componentInstance).done.emit( {blocks: built, code: "__block('r');\nreturn null;"} );
		await stable( fixture );
		expect( editor.selectedNode()!.props ).toEqual( {code: "__block('r');\nreturn null;", blocks: built} );
		expect( [blocks(), layer.hidden] ).toEqual( [null, true] );
		expect( (<HTMLTextAreaElement>element.querySelector( '.form .code textarea' )).readOnly ).toBe( true );
		expect( element.querySelector( '.form .edit-blocks' )!.textContent ).toContain( 'Edit blocks' );
		await editor.openBlocks( editor.selectedNode()! );//the workspace it kept
		await stable( fixture );
		expect( (<FlowBlocksStub>blocks().componentInstance).blocks() ).toEqual( built );
		await editor.revert();//not while the blocks are open
		expect( editor.blocksOf() ).toBe( 'fn' );
		fixture.componentRef.setInput( 'source', {deployed: deployed()} );//another graph on the canvas:  the editor goes with the node
		await stable( fixture );
		expect( [blocks(), editor.blocksOf()] ).toEqual( [null, undefined] );
	} );
	it( 'deploys the canvas with the comment given', async ()=>{
		const { editor, flows, dialog, deploys, snackbar, gateway, asked, fixture } = await create();
		editor.patch( 'fn', {name: 'Scale up'} );
		await stable( fixture );
		await editor.deploy();
		expect( dialog.open.mock.lastCall![0] ).toBe( FlowDeployDialog );
		expect( asked() ).toEqual( {name: 'Pump', version: 3, enabled: true, fault: undefined, newer: undefined} );
		expect( flows.deploy ).toHaveBeenCalledWith( gateway, 7, editor.graph(), 2, 'the comment' );
		expect( editor.graph().nodes[1].name ).toBe( 'Scale up' );
		expect( [editor.dirty(), editor.refusal()] ).toEqual( [false, undefined] );
		expect( deploys ).toEqual( [{version: 3, userName: 'ann', running: true, dropped: 0}] );
		expect( snackbar.info ).toHaveBeenCalledWith( 'Version 3 deployed, and running.' );
	} );
	it( 'sends nothing where the dialog is cancelled', async ()=>{
		const { editor, flows, dialog, fixture } = await create();
		editor.patch( 'fn', {name: 'x'} );
		await stable( fixture );
		dialog.answer = undefined;
		await editor.deploy();
		expect( flows.deploy ).not.toHaveBeenCalled();
		expect( editor.dirty() ).toBe( true );
	} );
	//the editor's own rules say a fault ahead of the deploy, and the gateway's answer is the one that counts:  its refusal
	//names the node, which the canvas marks and selects
	it( 'marks the node a refusal names', async ()=>{
		const { editor, flows, element, asked, fixture, deploys } = await create();
		editor.patch( 'fn', {props: {}} );
		await stable( fixture );
		flows.deploy.mockRejectedValue( new Error( "(400)Node 'fn':  `code` must be text, the body." ) );
		await editor.deploy();
		await stable( fixture );
		expect( asked().fault ).toBe( "Node 'Scale':  `code` must be text, the body." );//what the editor found, said in the dialog
		expect( editor.refusal() ).toEqual( {node: 'fn', message: '`code` must be text, the body.'} );
		expect( element.querySelector( '.refusal' )!.textContent ).toContain( "Node 'Scale':  `code` must be text, the body." );
		expect( element.querySelector( '[data-f-node-id="fn"]' )!.classList.contains( 'refused' ) ).toBe( true );
		expect( editor.selected() ).toBe( 'fn' );
		expect( [editor.dirty(), deploys] ).toEqual( [true, []] );//nothing was written
		flows.deploy.mockRejectedValue( new Error( '(403)The deployer may not update the flow.' ) );
		await editor.deploy();
		expect( editor.refusal() ).toEqual( {message: 'The deployer may not update the flow.'} );
	} );
	//reviews/angular-review4.md #11:  the graph went with no word of the version it was drawn over, and took another's deploy away
	it( 'has the versions read again where the gateway refuses a deploy over a newer one', async ()=>{
		const { editor, flows, fixture, deploys, outdated } = await create();
		editor.patch( 'fn', {name: 'x'} );
		await stable( fixture );
		flows.deploy.mockRejectedValue( new HttpErrorResponse( {status: 400, error: {message: "(400)Node 'fn':  no."}} ) );
		await editor.deploy();
		expect( outdated ).not.toHaveBeenCalled();
		flows.deploy.mockRejectedValue( new HttpErrorResponse( {status: 409, error: {message: "(409)Flow 'Pump' has been deployed since it was read, at version 2:  it is at version 3."}} ) );
		await editor.deploy();
		expect( outdated ).toHaveBeenCalledOnce();
		expect( editor.refusal() ).toEqual( {message: "Flow 'Pump' has been deployed since it was read, at version 2:  it is at version 3."} );
		expect( [editor.dirty(), deploys] ).toEqual( [true, []] );
	} );
	it( 'says who deployed a version since the canvas was opened, offers it, and deploys over it once that is said', async ()=>{
		const { editor, element, flows, fixture, gateway, asked, opened } = await create();
		const theirs:FlowVersion = { id: 3, version: 3, graph: normalizeFlowGraph( {nodes: [node( 'theirs', 'inject', {wires: [[]]} )]} ), identityId: 4, userName: 'bo' };
		const bar = ()=>element.querySelector( '.newer' );
		editor.patch( 'fn', {name: 'x'} );
		await stable( fixture );
		expect( bar() ).toBeNull();
		fixture.componentRef.setInput( 'versions', [theirs] );//the page's read, and the row it took from it
		fixture.componentRef.setInput( 'flow', row( {version: 3} ) );
		await stable( fixture );
		expect( bar()!.textContent ).toContain( 'bo deployed version 3 after this canvas was opened on version 2.' );
		expect( [...editor.injectable()] ).toEqual( ['theirs'] );//the version running
		(<HTMLButtonElement>bar()!.querySelector( 'button' )).click();
		expect( opened ).toHaveBeenCalledWith( theirs );
		await editor.deploy();
		await stable( fixture );
		expect( asked() ).toMatchObject( {version: 4, newer: 'bo deployed version 3 after this canvas was opened on version 2.'} );
		expect( flows.deploy ).toHaveBeenCalledWith( gateway, 7, editor.graph(), 3, 'the comment' );
		expect( editor.from() ).toBe( 3 );//what the stub answers it wrote
		expect( bar() ).toBeNull();
	} );
	//the version the dialog named is the one sent, whatever the page has read behind it
	it( 'sends the version its dialog was opened on', async ()=>{
		const { editor, flows, dialog, fixture } = await create();
		editor.patch( 'fn', {name: 'x'} );
		await stable( fixture );
		let close!:( comment:string )=>void;
		const open = vi.spyOn( FlowDeployDialog, 'open' ).mockReturnValue( new Promise( resolve=>close = resolve ) );
		const deploy = editor.deploy();
		fixture.componentRef.setInput( 'flow', row( {version: 3} ) );
		await stable( fixture );
		close( 'mine' );
		await deploy;
		open.mockRestore();
		expect( dialog.open ).not.toHaveBeenCalled();
		expect( flows.deploy.mock.lastCall!.slice( 3 ) ).toEqual( [2, 'mine'] );
	} );
	it( 'puts back the version the canvas was opened on, and says which', async ()=>{
		const { editor, dialog, fixture } = await create();
		editor.patch( 'fn', {name: 'x'} );
		fixture.componentRef.setInput( 'versions', [{ id: 3, version: 3, graph: {nodes: []}, identityId: 4, userName: 'bo' }] );
		fixture.componentRef.setInput( 'flow', row( {version: 3} ) );
		await stable( fixture );
		await editor.revert();
		await stable( fixture );
		expect( (<{title:string}>dialog.open.mock.lastCall![1]!.data).title ).toBe( 'Revert to version 2?' );
		expect( [editor.graph(), editor.dirty(), editor.newer()?.version] ).toEqual( [deployed(), false, 3] );
	} );
	it( 'says why a version deployed did not start', async ()=>{
		const { editor, flows, snackbar, fixture } = await create();
		editor.patch( 'fn', {name: 'x'} );
		await stable( fixture );
		flows.deploy.mockResolvedValue( {version: 3, userName: 'ann', running: false, dropped: 2, fault: {node: 'out', message: 'The flow server is not running.'}} );
		await editor.deploy();
		expect( editor.refusal() ).toEqual( {node: 'out', message: 'The flow server is not running.'} );
		expect( editor.dirty() ).toBe( false );//the version is written
		expect( snackbar.info ).toHaveBeenCalledWith( 'Version 3 deployed, and did not start.  2 messages of the run before dropped.' );
	} );
	it( 'enables and disables the flow, and injects through the nodes of the version running', async ()=>{
		const { editor, flows, enabled, gateway, element, snackbar } = await create();
		await editor.setEnabled( false );
		expect( flows.setEnabled ).toHaveBeenCalledWith( gateway, 7, false );
		expect( enabled ).toEqual( [false] );
		expect( [...editor.injectable()] ).toEqual( ['in'] );
		(<HTMLButtonElement>element.querySelector( '[data-f-node-id="in"] .inject' )).click();
		expect( flows.inject ).toHaveBeenCalledWith( gateway, 7, 'in' );
		flows.setEnabled.mockRejectedValue( new Error( 'no' ) );
		await editor.setEnabled( true );
		expect( enabled ).toEqual( [false] );
		expect( snackbar.exception ).toHaveBeenCalledWith( 'Could not enable the flow.', expect.anything() );
	} );
	it( 'offers no inject for a flow that is disabled, or not deployed', async ()=>{
		const disabled = await create( {flow: row( {enabled: false} )} );
		expect( [...disabled.editor.injectable()] ).toEqual( [] );
		TestBed.resetTestingModule();//a second editor, on a flow with no version
		const fresh = await create( {flow: row( {version: undefined} ), source: {deployed: {nodes: []}, draft: deployed()}} );
		expect( [...fresh.editor.injectable()] ).toEqual( [] );
	} );
	//#760:  a reader sees the flow and changes nothing - the canvas and the form locked, each action greyed with the right it lacks,
	//and a press of one sending nothing
	it( 'locks the flow for a reader, each action greyed with the right it lacks', async ()=>{
		const refusals:FlowRefusals = { deploy: 'Needs Update on the flow.', update: 'Needs Update on the flows table.', administers: false };
		const { editor, element, fixture, flows, dialog } = await create( {refusals, source: {deployed: deployed(), draft: {nodes: [node( 'in', 'inject', {wires: [[]]} )]}}} );
		expect( [editor.dirty(), editor.canDeploy()] ).toEqual( [true, false] );//a version opened from Versions, to read
		const tip = ( text:string )=>{
			const button = fixture.debugElement.queryAll( By.css( '.actions button' ) ).find( b=>(<HTMLElement>b.nativeElement).textContent!.includes( text ) )!;
			return [button.nativeElement.getAttribute( 'aria-disabled' ), button.injector.get( MatTooltip ).message];
		};
		expect( [tip( 'Deploy' ), tip( 'Disable' )] ).toEqual( [['true', 'Needs Update on the flow.'], ['true', 'Needs Update on the flows table.']] );
		expect( tip( 'Revert' )[0] ).toBeNull();//the canvas back to the version deployed:  a read
		await editor.deploy();
		await editor.setEnabled( false );
		await editor.inject( 'in' );
		expect( [dialog.open.mock.calls.length, flows.deploy.mock.calls.length, flows.setEnabled.mock.calls.length, flows.inject.mock.calls.length] ).toEqual( [0, 0, 0, 0] );
		const canvas = <FlowCanvas>fixture.debugElement.query( By.directive( FlowCanvas ) ).componentInstance;
		expect( [canvas.refusal(), canvas.locked()] ).toEqual( ['Needs Update on the flow.', true] );
		const items = element.querySelectorAll( '.palette .item' );
		expect( items.length ).toBeGreaterThan( 0 );
		expect( element.querySelectorAll( '.palette .item[aria-disabled=true]' ).length ).toBe( items.length );
		canvas.add( 'debug' );
		expect( canvas.state.nodes().length ).toBe( 1 );
		expect( element.querySelector( 'flow-node-view button.inject' )!.getAttribute( 'aria-disabled' ) ).toBe( 'true' );
		fixture.componentRef.setInput( 'source', {deployed: deployed()} );
		await stable( fixture );
		editor.show( 'fn' );
		await stable( fixture );
		expect( editor.selectedNode()?.id ).toBe( 'fn' );//the form shows its node, read-only
		expect( (<HTMLInputElement>element.querySelector( 'flow-node-form input' )).readOnly ).toBe( true );
		expect( (<HTMLTextAreaElement>element.querySelector( 'flow-node-form textarea' )).readOnly ).toBe( true );
		editor.patch( 'fn', {name: 'Changed'} );
		await stable( fixture );
		expect( [editor.selectedNode()?.name, editor.dirty()] ).toEqual( ['Scale', false] );
	} );
	//#777:  a node built from blocks shows a reader its workspace, to be read as the history shows one, with no message behind
	//it;  a node with a typed body shows none
	it( "shows a reader a built node's blocks, and changes nothing in the graph", async ()=>{
		const refusals:FlowRefusals = { deploy: 'Needs Update on the flow.', update: 'Needs Update on the flows table.', administers: false };
		const built = {blocks: {languageVersion: 0, blocks: [{type: 'flow_return', id: 'r'}]}}, code = "__block('r');\nreturn null;";
		const graph = normalizeFlowGraph( {nodes: [node( 'fn', 'function', {name: 'Scale', props: {code, blocks: built}, wires: [['typed']]} ), node( 'typed', 'function', {x: 220, props: {code: 'return msg;'}, wires: [[]]} )]} );
		const { editor, element, fixture } = await create( {refusals, source: {deployed: graph}} );
		const blocks = ()=>fixture.debugElement.query( By.directive( FlowBlocksStub ) ), layer = <HTMLElement>element.querySelector( '.work > .blocks' );
		const button = ()=><HTMLButtonElement>element.querySelector( '.form .edit-blocks' );
		editor.show( 'fn' );
		await stable( fixture );
		expect( [button().textContent!.trim(), button().disabled] ).toEqual( ['extensionView blocks', false] );
		button().click();
		await stable( fixture );
		const view = <FlowBlocksStub>blocks().componentInstance;
		expect( [editor.blocksOf(), layer.hidden, (<HTMLElement>element.querySelector( '.canvas' )).inert] ).toEqual( ['fn', false, true] );
		expect( [view.title(), view.readonly(), view.lit(), view.code(), view.blocks()] ).toEqual( ['Scale', true, undefined, code, built] );
		view.done.emit( {blocks: {}, code: 'return 1;'} );//a workspace to be read has no Done, and one would write nothing
		await stable( fixture );
		expect( [blocks(), editor.blocksOf(), editor.dirty(), editor.selectedNode()!.props] ).toEqual( [null, undefined, false, {code, blocks: built}] );
		button().click();
		await stable( fixture );
		(<FlowBlocksStub>blocks().componentInstance).closed.emit();//Close
		await stable( fixture );
		expect( [blocks(), editor.blocksOf(), layer.hidden] ).toEqual( [null, undefined, true] );
		expect( document.activeElement ).toBe( button() );
		editor.show( 'typed' );
		await stable( fixture );
		expect( [button().textContent!.trim(), button().disabled] ).toEqual( ['extensionBuild from blocks', true] );
		await editor.openBlocks( editor.selectedNode()! );
		await stable( fixture );
		expect( [blocks(), editor.blocksOf()] ).toEqual( [null, undefined] );
	} );
} );