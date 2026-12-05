import { Component, ElementRef, OnDestroy, ViewEncapsulation, afterNextRender, afterRenderEffect, computed, inject, output, signal, viewChild } from '@angular/core';
import { CdkTrapFocus } from '@angular/cdk/a11y';
import { form, FormField, readonly } from '@angular/forms/signals';
import { MatButtonModule } from '@angular/material/button';
import { MatIconModule } from '@angular/material/icon';
import { MatTooltipModule } from '@angular/material/tooltip';
import { Router } from '@angular/router';
import { IENVIRONMENT } from '../../services/environment/environment';
import { ScreenSize } from '../../services/screen-size';
import { ChatErrorKind } from './chat-events';
import { ChatMarkdown, chatMarkdown } from './chat-markdown';
import { ChatEntry, ChatSession } from './chat-session';

//The assistant's panel (docs/chat/spec.md *The panel*):  the service's notice, the transcript, its suggestions while that is
//empty, and the text box.  ChatButton imports this file on its first press and creates the panel in an overlay beside the page,
//which stays in use:  no backdrop, no focus trap, and Escape closes only from inside.  Below the small breakpoint the panel is
//the whole window, with nothing beside it, and the focus is kept in it.  Nothing else may import it, or
//chat-session, chat-client, chat-events or chat-markdown, statically (web/CLAUDE.md, "The assistant's panel").
@Component({
	selector: 'chat-panel',
	templateUrl: './chat-panel.html',
	styleUrl: './chat-panel.scss',
	encapsulation: ViewEncapsulation.None,//an answer's elements are marked's own, so every rule sits under chat-panel
	imports: [CdkTrapFocus, FormField, MatButtonModule, MatIconModule, MatTooltipModule]
})
export class ChatPanel implements OnDestroy{
	constructor(){
		this.session.open();
		chatMarkdown( inject(IENVIRONMENT).get<string>('repository') ).then( render=>this.render.set(render) )
			.catch( e=>console.warn('Could not load the markdown renderer:  the answers are shown as they were written.', e) );
		afterNextRender( ()=>this.focus() );
		//the transcript follows the answer down while its end is in view, and stays where the visitor scrolled it otherwise
		afterRenderEffect( ()=>{
			this.session.entries();
			this.render();
			const log = this.log().nativeElement;
			if( this.#pinned )
				log.scrollTop = log.scrollHeight;
		});
	}
	ngOnDestroy(){ this.session.stop(); }//closed:  the request ends, and the service's call to the model with it

	//One sentence for each of the wire's error kinds.
	readonly sentences:Record<ChatErrorKind,string> = {
		busy: 'The assistant is busy, so try again in a moment.',
		rate: 'The assistant has taken as many messages from your address as it allows for now, so try again later.',
		length: 'That message is too long for the assistant, so shorten it and send it again.',
		turns: 'This conversation has reached its length, and a new conversation is the way on.',
		budget: 'The assistant is off until its spending limit renews.',
		refused: 'The assistant declined to answer that.',
		off: 'The assistant is off at the moment.',
		failed: 'The answer could not be written, so try again.'
	};

	//An answer's text as HTML, rendered once for each text it has had:  a growing answer is a new entry once an animation frame.
	html( entry:ChatEntry ):string{
		let html = this.#html.get( entry );
		if( html===undefined )
			this.#html.set( entry, html = this.render()!(entry.text) );
		return html;
	}

	//Enter sends;  Shift+Enter, which never reaches here, breaks the line.
	onEnter( event:Event ):void{
		const key = event as KeyboardEvent;
		if( key.isComposing || key.keyCode==229 )//an input method's own Enter, which Safari sends once the composition has ended
			return;
		event.preventDefault();
		this.send();
	}
	send():void{
		const text = this.session.draft().text;
		if( !text.trim() || !this.session.canSend() )
			return;
		this.draft().reset( {text: ''} );//the box with it, which a set alone leaves as typed where nothing was drawn since the last key
		this.ask( text );
	}
	ask( text:string ):void{
		this.#pinned = true;
		this.session.send( text );
		this.focus();
	}
	onNew():void{
		this.session.reset();
		this.focus();
	}
	close():void{ this.closed.emit(); }
	focus():void{ this.box().nativeElement.focus(); }
	onScroll():void{
		const log = this.log().nativeElement;
		this.#pinned = log.scrollHeight-log.scrollTop-log.clientHeight<32;
	}
	//A link in an answer, which is a route of the site or the repository's address alone (chat-markdown):  a route goes through
	//the router, the page staying loaded and the panel open where the page is beside it, and the repository's opens beside the
	//site.  A modified click is the browser's.
	onClick( event:MouseEvent ):void{
		const anchor = ( event.target as HTMLElement ).closest?.( 'a[href]' ) as HTMLAnchorElement|null;
		if( !anchor || event.button!=0 || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey )
			return;
		const href = anchor.getAttribute( 'href' ) ?? '';
		event.preventDefault();
		if( href.startsWith('/') ){
			this.#router.navigateByUrl( href );
			if( this.small() )//the page is under the panel
				this.close();
		}
		else
			window.open( href, '_blank', 'noopener' );
	}

	session = inject( ChatSession );
	closed = output<void>();//Escape or Close:  ChatButton takes the panel down and the focus back
	render = signal<ChatMarkdown|undefined>( undefined );//until marked has loaded an answer is shown as plain text
	box = viewChild.required<ElementRef<HTMLTextAreaElement>>( 'box' );
	log = viewChild.required<ElementRef<HTMLElement>>( 'log' );
	readonly sendLabel = computed( ()=>this.session.writing() ? 'Stop' : 'Send' );
	small = inject( ScreenSize ).isSmall;//the panel is the whole window
	//readonly, not disabled, while no message may be typed:  the box takes the focus on open, before the status has answered
	draft = form( this.session.draft, path=>readonly(path.text, {when: ()=>!this.session.ready()}) );
	#html = new WeakMap<ChatEntry,string>();
	#pinned = true;
	#router = inject( Router );
}