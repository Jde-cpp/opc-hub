import { Component, ElementRef, OnDestroy, computed, inject, signal, viewChild } from '@angular/core';
import { Overlay, OverlayRef } from '@angular/cdk/overlay';
import { ComponentPortal } from '@angular/cdk/portal';
import { MatButtonModule } from '@angular/material/button';
import { MatIconModule } from '@angular/material/icon';
import { MatTooltipModule } from '@angular/material/tooltip';
import { IENVIRONMENT } from '../../services/environment/environment';

//The navbar's Assistant button (docs/chat/spec.md *The panel*), there only where the site's environment names a chat service:
//`chat`, a path on the page's own origin, which the opc site takes from config.json.  A site that names none has no button and
//makes no request.  The panel, its session and marked are a chunk of their own, imported on the first press:  this file is
//all of the assistant that loads with the site, so nothing here imports another file of the folder (`import type` aside).
@Component({
	selector: 'chat-button',
	template: `@if( chat ){
		<button #button matIconButton type="button" [attr.aria-label]="label()" [matTooltip]="label()" [attr.aria-expanded]="open()" (click)="toggle()">
			<mat-icon>{{failed() ? 'error_outline' : 'assistant'}}</mat-icon>
		</button>
	}`,
	imports: [MatButtonModule, MatIconModule, MatTooltipModule]
})
export class ChatButton implements OnDestroy{
	ngOnDestroy(){ this.#dispose(); }

	//Opens the panel in an overlay over the routed page's right edge, with no backdrop and no scroll block, the page staying in
	//use beside it;  pressed again, or the panel's Escape or Close, takes it down and the focus comes back here.
	async toggle():Promise<void>{
		if( this.#overlay )
			return this.close();
		if( this.#loading )
			return;
		this.#loading = true;
		try{
			const { ChatPanel } = await this.load();
			const overlay = this.#overlay = this.#overlays.create( {
				positionStrategy: this.#overlays.position().global().right( '0' ).bottom( '0' ),
				scrollStrategy: this.#overlays.scrollStrategies.noop(),
				panelClass: 'jde-chat-pane'
			} );
			this.#under( overlay.overlayElement );
			overlay.attach( new ComponentPortal(ChatPanel) ).instance.closed.subscribe( ()=>this.close() );
			this.failed.set( false );
			this.open.set( true );
		}
		catch( e ){//a tab from before an upgrade asks for a chunk the new build does not have
			console.error( 'Could not load the assistant.', e );
			this.failed.set( true );
		}
		finally{
			this.#loading = false;
		}
	}
	close():void{
		this.#dispose();
		this.button()?.nativeElement.focus();
	}
	#dispose():void{
		this.#navbar?.disconnect();
		this.#overlay?.dispose();
		this.#navbar = this.#overlay = undefined;
		this.open.set( false );
	}
	//The panel's top is the navbar's foot, wherever a banner, a wrapped search row or the breadcrumbs put it:  --jde-chat-top
	//on the pane, which chat-panel.scss computes the height from.
	#under( pane:HTMLElement ):void{
		const host:HTMLElement = this.#host.nativeElement, navbar = host.closest( 'app-navbar' ) ?? host;
		const place = ()=>pane.style.setProperty( '--jde-chat-top', `${Math.max(0, Math.round(navbar.getBoundingClientRect().bottom))}px` );
		place();
		if( typeof ResizeObserver!='undefined' )
			( this.#navbar = new ResizeObserver(place) ).observe( navbar );
	}

	chat = inject( IENVIRONMENT, {optional: true} )?.get<unknown>( 'chat' );
	open = signal( false );
	failed = signal( false );
	readonly label = computed( ()=>this.failed() ? 'The assistant could not be loaded. Reload the page.' : 'Assistant' );
	button = viewChild( 'button', {read: ElementRef<HTMLButtonElement>} );
	protected load = ()=>import( './chat-panel' );//a spec's to replace
	#overlays = inject( Overlay );
	#host = inject( ElementRef );
	#overlay:OverlayRef|undefined;
	#navbar:ResizeObserver|undefined;
	#loading = false;
}