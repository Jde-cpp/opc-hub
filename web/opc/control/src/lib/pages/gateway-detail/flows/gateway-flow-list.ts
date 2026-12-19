import { Component, inject, input, signal } from '@angular/core';
import { ActivatedRoute, Router } from '@angular/router';
import { MatButtonModule } from '@angular/material/button';
import { MatDialog } from '@angular/material/dialog';
import { MatIconModule } from '@angular/material/icon';
import { MatTooltipModule } from '@angular/material/tooltip';
import { Rights, RightsStore } from 'jde-access';
import { SnackbarService } from 'jde-framework';
import { flowsResource } from '../../../model/flow-rights';
import { Gateway } from '../../../services/gateway-service';
import { FlowService } from '../../../services/flow-service';
import { GatewayHistList } from '../hist-admin/gateway-hist-list';
import { FlowCreateDialog } from './flow-create-dialog';
import { FlowDrafts } from './flow-drafts';

//The Flows tab of a gateway's page (#455), beside Groups:  the flows as a list on the historian lists' shape (GatewayHistList), a
//row opening `flows/<slug>` under the page, with Create and Import above it.  Either makes the flow's row and opens its page;  an
//import's graph goes with it as the editor's draft (FlowDrafts), undeployed.  Both take Create on the flows table, and are greyed
//with that where the caller lacks it (#760).
@Component({
	selector: 'gateway-flow-list',
	template: `
		<div class="actions">
			<button matButton="filled" type="button" (click)="create(false)" [disabled]="busy() || !!refusal()" [disabledInteractive]="!!refusal()" [matTooltip]="refusal() ?? ''"><mat-icon>add</mat-icon>Create</button>
			<button matButton="outlined" type="button" (click)="create(true)" [disabled]="busy() || !!refusal()" [disabledInteractive]="!!refusal()" [matTooltip]="refusal() ?? ''"><mat-icon>upload_file</mat-icon>Import</button>
		</div>
		<gateway-hist-list [gateway]="gateway()" kind="flows" [url]="url()"></gateway-hist-list>`,
	styles: ':host{ display: block; } .actions{ display: flex; gap: 8px; padding: 12px 24px 0; }',
	imports: [MatButtonModule, MatIconModule, MatTooltipModule, GatewayHistList]
})
export class GatewayFlowList{
	gateway = input.required<Gateway>();
	url = input.required<string>();//the page's url, apps/gateways/<instance>
	busy = signal( false );
	refusal = signal<string|undefined>( undefined );//why the caller may not make a flow:  none until known
	#flows = inject( FlowService );
	#drafts = inject( FlowDrafts );
	#dialog = inject( MatDialog );
	#router = inject( Router );
	#route = inject( ActivatedRoute );
	#snackbar = inject( SnackbarService );
	#rights = inject( RightsStore );

	constructor(){
		this.#rights.may( flowsResource, undefined, Rights.Create ).then( may=>this.refusal.set( may===false ? 'Needs Create on the flows table.' : undefined ), ()=>{} );
	}
	async create( imported:boolean ):Promise<void>{
		if( this.refusal() )//disabledInteractive:  the disabled button still takes clicks
			return;
		const made = await FlowCreateDialog.open( this.#dialog, {import: imported} );
		if( !made )
			return;
		this.busy.set( true );
		try{
			const flow = await this.#flows.create( this.gateway(), made );
			if( made.graph && flow.guid )
				this.#drafts.put( flow.guid, made.graph );
			await this.#router.navigate( ['flows', made.slug], {relativeTo: this.#route} );
		}
		catch( e ){
			this.#snackbar.exception( `Could not ${imported ? 'import' : 'create'} '${made.name}'.`, e );
		}
		finally{
			this.busy.set( false );
		}
	}
}