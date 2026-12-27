import { afterNextRender, Component, ComponentRef, computed, effect, ElementRef, inject, Injector, input, output, signal, untracked, viewChild, ViewContainerRef } from '@angular/core';
import { MatButtonModule } from '@angular/material/button';
import { MatDialog } from '@angular/material/dialog';
import { MatIconModule } from '@angular/material/icon';
import { MatProgressBarModule } from '@angular/material/progress-bar';
import { MatTooltipModule } from '@angular/material/tooltip';
import { confirm, errorMessage, httpStatus, saveFile, SnackbarService } from 'jde-framework';
import { exportFlow, Flow, FlowDeployed, FlowFault, flowFaultText, FlowGraph, FlowNode, FlowVersion, sameFlowGraph, toFlowFault } from '../../../../model/flow';
import { flowGraphFault, flowNodeFaults, FlowNodePatch, isFlowBlocks, normalizeFlowGraph } from '../../../../model/flow-nodes';
import { flowOffers, FlowRefusals } from '../../../../model/flow-rights';
import { FlowService } from '../../../../services/flow-service';
import { HistPoster } from '../../../../services/history-service';
import type { FlowBlockEditor } from '../blocks/flow-block-editor';
import { FlowBlocksLoader } from '../blocks/flow-blocks-loader';
import type { FlowCanvas } from '../canvas/flow-canvas';
import { FlowDeployDialog } from './flow-deploy-dialog';
import { FlowNodeForm } from './flow-node-form';

//What the editor opens with:  the graph deployed and its version, none before the first deploy, and a draft over it where there is
//one, an import's or a version opened from Versions.  A new object is another load.
export type FlowEditorSource = { deployed:FlowGraph; version?:number; draft?:FlowGraph };

//A flow's Editor tab (#455, docs/flows/spec.md *Web*):  the canvas with its palette, the selected node's side form, and the
//flow's own actions - Deploy with a comment, which stores the graph as the next version and marks the node a refusal names,
//Revert to the version deployed, Enable and Disable, an inject node's button, and Export.  The canvas and its library are
//imported once the tab is shown (FlowCanvas), as marked is by the help page:  behind the page's loader alone they would sit in
//its chunk, which every tab preloads.  A Function node's block editor (#458) loads the same way once its form asks for it, and
//takes the canvas's room and the form's until its Done or Cancel:  the node's props are one step of the canvas's history at
//Done, and a deploy waits for it, since what the blocks hold is not yet the graph's.  A caller without Update on the flow reads
//it (#760):  the canvas and the form locked, the palette, Deploy and Inject greyed with that reason, Enable and Disable with
//theirs;  Revert and Export stay, the one only putting back the version deployed and the other a read.  A node built from
//blocks shows that caller its workspace (#777), to be read as the history shows it, with no block lit.
//A deploy names the flow's version as the page has it, and the gateway refuses one over a version deployed since, for which the page
//reads the versions again (outdated).  Once it has another's, the editor says so over the canvas and offers it, and Deploy's dialog
//names what it would take out of the flow.
@Component({
	selector: 'flow-editor',
	templateUrl: './flow-editor.html',
	styleUrl: './flow-editor.scss',
	imports: [MatButtonModule, MatIconModule, MatProgressBarModule, MatTooltipModule, FlowNodeForm]
})
export class FlowEditor{
	gateway = input.required<HistPoster>();
	flow = input.required<Flow>();
	source = input.required<FlowEditorSource>();
	versions = input<FlowVersion[]>( [] );//as the page last read them
	refusals = input<FlowRefusals>( flowOffers );//what the caller may not do, and why
	deployed = output<FlowDeployed>();
	enabledChange = output<boolean>();
	outdated = output<void>();//a deploy refused for a version the page hasn't read
	open = output<FlowVersion>();//onto the canvas, once what it holds may go
	slot = viewChild.required( 'slot', {read: ViewContainerRef} );
	blocksSlot = viewChild.required( 'blocksSlot', {read: ViewContainerRef} );

	graph = signal<FlowGraph>( {nodes: []} );//what the canvas holds
	base = signal<FlowGraph>( {nodes: []} );//what is deployed, or was when the canvas was opened
	from = signal<number|undefined>( undefined );//base's version
	//the version deployed after the canvas was opened, by another
	newer = computed<FlowVersion|undefined>( ()=>{ const now = this.flow().version ?? 0; return now>(this.from() ?? 0) ? this.versions().find( v=>v.version==now ) : undefined; } );
	newerText = computed( ()=>{ const v = this.newer(), from = this.from(); return v ? `${v.userName || 'Someone'} deployed version ${v.version} after this canvas was opened${from ? ` on version ${from}` : ''}.` : undefined; } );
	revertTo = computed( ()=>!this.newer() ? 'the version deployed' : this.from() ? `version ${this.from()}` : 'an empty canvas' );
	selected = signal<string|undefined>( undefined );
	refusal = signal<FlowFault|undefined>( undefined );//the last deploy's, or why the version it wrote did not start
	busy = signal( false );
	loadError = signal<string|undefined>( undefined );//the canvas could not be imported
	ready = signal( false );
	blocksOf = signal<string|undefined>( undefined );//the node whose block editor is open
	dirty = computed( ()=>!sameFlowGraph( this.graph(), this.base() ) );
	faults = computed( ()=>flowNodeFaults( this.graph() ) );
	selectedNode = computed( ()=>this.graph().nodes.find( n=>n.id==this.selected() ) );
	//the inject nodes of the version running:  one drawn since is not there to send
	injectable = computed( ()=>new Set( this.flow().enabled && this.flow().version ? (this.newer()?.graph ?? this.base()).nodes.filter( n=>n.type=='inject' ).map( n=>n.id ) : [] ) );
	canDeploy = computed( ()=>this.ready() && !this.busy() && !this.blocksOf() && (this.dirty() || !this.flow().version) && !this.refusals().deploy );
	#canvas?:ComponentRef<FlowCanvas>;
	#blocks?:ComponentRef<FlowBlockEditor>;
	#blocksLoader = inject( FlowBlocksLoader );
	#element = inject<ElementRef<HTMLElement>>( ElementRef );
	#injector = inject( Injector );
	#flows = inject( FlowService );
	#dialog = inject( MatDialog );
	#snackbar = inject( SnackbarService );

	constructor(){
		afterNextRender( ()=>this.#import() );
		effect( ()=>{//another flow, or another graph asked onto the canvas
			const source = this.source();
			untracked( ()=>this.#open( source ) );
		} );
		effect( ()=>{
			const faults = this.faults(), refused = this.refusal()?.node, injectable = this.injectable(), locked = this.refusals().deploy;
			if( this.ready() )
				untracked( ()=>{
					this.#canvas!.setInput( 'faults', faults );
					this.#canvas!.setInput( 'refused', refused );
					this.#canvas!.setInput( 'injectable', injectable );
					this.#canvas!.setInput( 'refusal', locked );
				} );
		} );
	}
	async #import():Promise<void>{
		try{
			const { FlowCanvas } = await import( '../canvas/flow-canvas' );
			const canvas = this.slot().createComponent( FlowCanvas );
			canvas.instance.graphChange.subscribe( graph=>this.graph.set( graph ) );
			canvas.instance.selectedChange.subscribe( id=>this.selected.set( id ) );
			canvas.instance.inject.subscribe( id=>this.inject( id ) );
			this.#canvas = canvas;
			canvas.instance.load( this.graph() );
			this.ready.set( true );
		}
		catch( e ){
			this.loadError.set( errorMessage( e, 'Could not load the canvas.' ) );
		}
	}
	#open( source:FlowEditorSource ):void{
		this.base.set( normalizeFlowGraph( source.deployed ) );
		this.from.set( source.version );
		this.#load( source.draft ? normalizeFlowGraph( source.draft ) : this.base() );
		this.refusal.set( undefined );
	}
	#load( graph:FlowGraph ):void{
		this.closeBlocks();
		this.graph.set( graph );
		this.selected.set( undefined );
		this.#canvas?.instance.load( graph );
	}

	patch( id:string, patch:FlowNodePatch ):void{
		if( !this.refusals().deploy )
			this.#canvas?.instance.patch( id, patch );
	}
	//The block editor of a Function node's body, over the canvas and the form:  its Done is the node's `blocks` and the `code`
	//they wrote, together.  A reader has the workspace of a body built from blocks to read, and nothing of one typed.
	async openBlocks( node:FlowNode ):Promise<void>{
		const reading = !!this.refusals().deploy;
		if( this.blocksOf() || reading && !isFlowBlocks( node.props['blocks'] ) )
			return;
		this.blocksOf.set( node.id );
		try{
			const view = await this.#blocksLoader.load( this.blocksSlot() );
			if( this.blocksOf()!=node.id )//let go while it loaded
				return view.destroy();
			view.setInput( 'title', node.name || node.type );
			view.setInput( 'blocks', node.props['blocks'] );
			if( reading ){
				view.setInput( 'code', typeof node.props['code']=='string' ? node.props['code'] : '' );
				view.setInput( 'readonly', true );
			}
			view.instance.done.subscribe( y=>{
				const now = this.graph().nodes.find( n=>n.id==node.id );
				if( now )
					this.patch( node.id, {props: {...now.props, blocks: y.blocks, code: y.code}} );
				this.closeBlocks();
			} );
			view.instance.closed.subscribe( ()=>this.closeBlocks() );
			this.#blocks = view;
		}
		catch( e ){
			this.blocksOf.set( undefined );
			this.#snackbar.exception( 'Could not load the block editor.', e );
		}
	}
	//the editor gone, and the keyboard back at the form's button for it
	closeBlocks():void{
		if( !this.blocksOf() )
			return;
		this.#blocks?.destroy();
		this.#blocks = undefined;
		this.blocksOf.set( undefined );
		afterNextRender( ()=>this.#element.nativeElement.querySelector<HTMLElement>( '.form .edit-blocks' )?.focus(), {injector: this.#injector} );
	}
	show( id:string ):void{ this.#canvas?.instance.select( id ); }
	//Whether what is on the canvas may go, asked where it is not what is deployed:  a load begins the history again, so no Undo
	//brings it back.
	async mayReplace( title:string ):Promise<boolean>{
		return !this.dirty() || confirm( this.#dialog, {title, message: "What is on the canvas isn't deployed, and Undo won't bring it back.", confirm: 'Replace', destructive: true} );
	}
	async revert():Promise<void>{
		if( this.blocksOf() || !await this.mayReplace( `Revert to ${this.revertTo()}?` ) )
			return;
		this.#load( this.base() );
		this.refusal.set( undefined );
	}
	//deployFlow:  the graph as the flow's next version, over the one the dialog was opened on.  A refusal names its node, which the
	//canvas marks and selects.
	async deploy():Promise<void>{
		if( !this.canDeploy() )//disabledInteractive for a refusal:  the disabled button still takes clicks
			return;
		const flow = this.flow(), graph = this.graph();
		const fault = flowGraphFault( graph );
		const comment = await FlowDeployDialog.open( this.#dialog, { name: flow.name, version: (flow.version ?? 0)+1, enabled: flow.enabled, fault: fault ? flowFaultText( fault, graph ) : undefined, newer: this.newerText() } );
		if( comment===undefined )
			return;
		this.busy.set( true );
		try{
			const y = await this.#flows.deploy( this.gateway(), flow.id, graph, flow.version, comment );
			this.base.set( graph );
			this.from.set( y.version );
			this.refusal.set( y.fault );
			if( y.fault?.node )
				this.show( y.fault.node );
			this.#snackbar.info( `Version ${y.version} deployed${y.running ? ', and running' : y.fault ? ', and did not start' : ':  the flow is disabled'}.${y.dropped ? `  ${y.dropped} ${y.dropped==1 ? 'message' : 'messages'} of the run before dropped.` : ''}` );
			this.deployed.emit( y );
		}
		catch( e ){
			const refusal = toFlowFault( errorMessage( e ) );
			this.refusal.set( refusal );
			if( refusal.node )
				this.show( refusal.node );
			if( httpStatus( e )==409 )
				this.outdated.emit();
		}
		finally{
			this.busy.set( false );
		}
	}
	async setEnabled( enabled:boolean ):Promise<void>{
		if( this.busy() || this.refusals().update )
			return;
		this.busy.set( true );
		try{
			await this.#flows.setEnabled( this.gateway(), this.flow().id, enabled );
			this.enabledChange.emit( enabled );
		}
		catch( e ){
			this.#snackbar.exception( `Could not ${enabled ? 'enable' : 'disable'} the flow.`, e );
		}
		finally{
			this.busy.set( false );
		}
	}
	async inject( node:string ):Promise<void>{
		if( this.refusals().deploy )
			return;
		try{
			await this.#flows.inject( this.gateway(), this.flow().id, node );
			this.#snackbar.info( 'Injected.' );
		}
		catch( e ){
			this.#snackbar.exception( 'Could not inject.', e );
		}
	}
	//the canvas as a file, which Import reads
	export():void{
		const flow = this.flow();
		saveFile( `${flow.slug}.json`, exportFlow( flow, this.graph() ) );
	}
	refusalText = computed( ()=>{ const r = this.refusal(); return r ? flowFaultText( r, this.graph() ) : undefined; } );
}