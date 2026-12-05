import { Service, inject } from '@angular/core';
import { IENVIRONMENT } from '../../services/environment/environment';
import { ChatErrorKind, ChatEvent, chatEventReader } from './chat-events';

export type ChatStatus = { on:boolean, why?:'off'|'budget', notice:string, suggestions:string[] };
export type ChatMessage = { conversation?:string, text:string, route:string };

//The chat service's three routes (docs/chat/spec.md *The wire*) under the environment's `chat`, a path on the page's own origin.
@Service()
export class ChatClient{
	#base = inject( IENVIRONMENT ).get<string>( 'chat' );

	//Whether the assistant is on, its notice and its suggestions.  Throws where the service did not answer them.
	async status():Promise<ChatStatus>{
		const response = await fetch( `${this.#base}/status`, {cache: 'no-store'} );
		if( !response.ok )
			throw new Error( `${response.status}` );
		const x = await response.json();//a page answered in the service's place throws here
		if( typeof x!='object' || !x )
			throw new Error( 'not a status' );
		return {
			on: x.on===true,
			why: x.why=='budget' ? 'budget' : x.on===true ? undefined : 'off',
			notice: typeof x.notice=='string' ? x.notice : '',
			suggestions: Array.isArray( x.suggestions ) ? x.suggestions.filter( ( s:unknown )=>typeof s=='string' ) : []
		};
	}

	//A message's answer, as its events arrive.  An answer that is not the service's is the front's own, and is one `error`:  a
	//rate limit's 429, a body's 413, and a 502 to 504 where nothing listens behind it.  A page answered in the stream's place
	//holds no event, which the caller reads as a stream that never ended.  `signal` ends the request, and the read throws.
	async *send( message:ChatMessage, signal:AbortSignal ):AsyncGenerator<ChatEvent>{
		const response = await fetch( `${this.#base}/messages`, {method: 'POST', headers: {'Content-Type': 'application/json'}, body: JSON.stringify(message), signal} );
		if( !response.ok || !response.body ){
			yield { event: 'error', kind: refusal(response.status) };
			return;
		}
		const read = chatEventReader(), decoder = new TextDecoder(), reader = response.body.getReader();
		try{
			for( ;; ){
				const { done, value } = await reader.read();
				if( done )
					break;
				yield* read( decoder.decode(value, {stream: true}) );//a character cut by a chunk's edge waits for its rest
			}
		}
		finally{//the caller's early leave ends the request too
			reader.cancel().catch( ()=>{} );
		}
	}

	//The service forgets the conversation.
	async forget( conversation:string ):Promise<void>{
		await fetch( `${this.#base}/conversations/${encodeURIComponent(conversation)}`, {method: 'DELETE', keepalive: true} );
	}
}

const refusal = ( status:number ):ChatErrorKind=>status==429 ? 'rate' : status==413 ? 'length' : status>=502 && status<=504 ? 'off' : 'failed';