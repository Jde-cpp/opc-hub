import { Service, computed, inject, signal } from '@angular/core';
import { Router } from '@angular/router';
import { ChatClient, ChatStatus } from './chat-client';
import { ChatErrorKind } from './chat-events';

//A line of the transcript:  the visitor's question, or the assistant's answer to it.  An answer has its text so far, the read of
//the plant under way, and how it ended where that was not whole:  an error's kind in place of its text, cut short at the
//service's cap, or stopped by the visitor.
export type ChatEntry = { question:boolean, text:string, tool?:string, error?:ChatErrorKind, cut?:boolean, stopped?:boolean };

//The conversation with the chat service (docs/chat/spec.md *The panel*):  its id, its transcript and its state, kept while the
//page lives, so the panel closed and opened again shows what it showed.  Nothing is written to the visitor's device.
@Service()
export class ChatSession{
	#client = inject( ChatClient );
	#router = inject( Router );

	readonly status = signal<ChatStatus|undefined>( undefined );//undefined until the service has been asked
	readonly entries = signal<readonly ChatEntry[]>( [] );
	readonly writing = signal( false );//an answer is being written
	readonly left = signal<number|undefined>( undefined );//the messages the conversation has left, once an answer has said
	readonly draft = signal( {text: ''} );//the text box's, which outlives the panel as the transcript does
	//why the assistant takes no message, where the service said it is not on or did not answer
	readonly off = computed<ChatErrorKind|undefined>( ()=>{
		const status = this.status();
		return !status || status.on ? undefined : status.why=='budget' ? 'budget' : 'off';
	});
	readonly ended = computed( ()=>this.left()===0 );//the conversation is at its length:  a new one is the way on
	readonly ready = computed( ()=>this.status()?.on===true && !this.ended() );//a message may be typed
	readonly canSend = computed( ()=>this.ready() && !this.writing() );

	//The panel opened.  The status is asked on the first open, and on a later one only while the assistant was not on.
	async open():Promise<void>{
		if( this.status()?.on || this.#asking )
			return;
		this.#asking = true;
		try{
			this.status.set( await this.#client.status() );
		}
		catch( e ){
			console.warn( 'The chat service did not answer its status:  the assistant is shown as off.', e );
			this.status.set( {on: false, why: 'off', notice: this.status()?.notice ?? '', suggestions: []} );
		}
		finally{
			this.#asking = false;
		}
	}

	//The visitor's message, and its answer as it is written.  Text arrives in pieces far faster than it can be drawn, so what
	//has arrived joins the transcript once an animation frame.
	async send( text:string ):Promise<void>{
		text = text.trim();
		if( !text || !this.canSend() )
			return;
		const turn = this.#turn = { abort: new AbortController(), pending: '', frame: 0 };
		const mine = ()=>this.#turn===turn;//not once New conversation has cleared it
		const flush = ()=>{
			cancelAnimationFrame( turn.frame );
			turn.frame = 0;
			if( turn.pending && mine() )
				this.#amend( {text: this.entries().at(-1)!.text+turn.pending, tool: undefined} );
			turn.pending = '';
		};
		const fail = ( kind:ChatErrorKind )=>{
			turn.pending = '';
			flush();
			this.#amend( {text: '', tool: undefined, error: kind} );
			if( kind=='turns' )
				this.left.set( 0 );
		};
		this.entries.update( entries=>[...entries, {question: true, text}, {question: false, text: ''}] );
		this.writing.set( true );
		let ended = false;
		try{
			const message = { conversation: this.#conversation, text, route: this.#router.url.split( /[?#]/ )[0] };
			for await( const e of this.#client.send(message, turn.abort.signal) ){
				if( !mine() )
					return;
				if( e.event=='start' )
					this.#conversation = e.conversation;
				else if( e.event=='delta' ){
					turn.pending += e.text;
					turn.frame ||= requestAnimationFrame( flush );
				}
				else if( e.event=='tool' ){//what was written before a read is no part of the answer
					turn.pending = '';
					flush();
					this.#amend( {text: '', tool: e.line} );
				}
				else{//the answer's last event, whenever the service then closes the stream
					ended = true;
					if( e.event=='end' ){
						flush();
						this.#amend( {tool: undefined, cut: e.cut || undefined} );
						this.left.set( e.left );
					}
					else
						fail( e.kind );
					break;
				}
			}
			if( !ended && mine() )//the stream closed with no end
				fail( 'failed' );
		}
		catch( e ){
			if( !mine() )
				return;
			if( turn.abort.signal.aborted ){
				flush();
				this.#amend( {tool: undefined, stopped: true} );
			}
			else{
				console.warn( 'The chat service did not answer the message.', e );
				fail( 'failed' );
			}
		}
		finally{
			cancelAnimationFrame( turn.frame );
			if( mine() ){
				this.#turn = undefined;
				this.writing.set( false );
			}
		}
	}

	//Ends the request for the answer being written, which ends the service's call to the model.
	stop():void{
		this.#turn?.abort.abort();
	}

	//New conversation:  an empty transcript, and the service told to forget the one it held.
	reset():void{
		const conversation = this.#conversation, turn = this.#turn;
		this.#conversation = this.#turn = undefined;
		turn?.abort.abort();
		this.entries.set( [] );
		this.left.set( undefined );
		this.writing.set( false );
		if( conversation )
			this.#client.forget( conversation ).catch( e=>console.warn('The chat service was not told to forget the conversation, which it does by itself once idle.', e) );
	}

	//the answer being written is the transcript's last line
	#amend( change:Partial<ChatEntry> ):void{
		this.entries.update( entries=>[...entries.slice(0, -1), {...entries.at(-1)!, ...change}] );
	}
	#conversation:string|undefined;
	#turn:{ abort:AbortController, pending:string, frame:number }|undefined;
	#asking = false;
}