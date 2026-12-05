import { WritableSignal } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { provideRouter, Router } from '@angular/router';
import axe from 'axe-core';
import { IENVIRONMENT } from '../../services/environment/environment';
import { ScreenSize } from '../../services/screen-size';
import { ChatButton } from './chat-button';
import { Blank, screenSize, silence, stable } from 'jde-spa/testing';

const id = '0123456789abcdef0123456789abcdef';
const repository = 'https://github.com/Jde-cpp/opc-hub';
const notice = 'Answers are written by a model and can be wrong. What you type is sent to its maker to answer it.';
const suggestions = ['What am I looking at?', 'How is OEE calculated?'];
const on = { on: true, why: null, notice, suggestions };
const json = ( body:object, status=200 )=>new Response( JSON.stringify(body), {status, headers: {'Content-Type': 'application/json'}} );
const sentences = {
	busy: 'The assistant is busy, so try again in a moment.',
	rate: 'The assistant has taken as many messages from your address as it allows for now, so try again later.',
	length: 'That message is too long for the assistant, so shorten it and send it again.',
	budget: 'The assistant is off until its spending limit renews.',
	refused: 'The assistant declined to answer that.',
	off: 'The assistant is off at the moment.',
	failed: 'The answer could not be written, so try again.',
	turns: 'This conversation has reached its length, and a new conversation is the way on.'
};

//A message's answer:  an event stream the test writes, which ends in an error when the request is aborted, as a fetch's does.
const answer = ( signal:AbortSignal )=>{
	let controller!:ReadableStreamDefaultController<Uint8Array>;
	const body = new ReadableStream<Uint8Array>( {start: c=>{ controller = c; }} );
	signal.addEventListener( 'abort', ()=>controller.error(signal.reason) );
	const wire = ( event:string, data:object )=>new TextEncoder().encode( `event: ${event}\ndata: ${JSON.stringify( data )}\n\n` );
	return {
		response: new Response( body, {status: 200, headers: {'Content-Type': 'text/event-stream'}} ),
		signal,
		wire,
		bytes: ( bytes:Uint8Array )=>controller.enqueue( bytes ),
		event: ( event:string, data:object )=>controller.enqueue( wire(event, data) ),
		close: ()=>controller.close()
	};
};

//The navbar's button over a chat service behind `fetch`, pressed:  the panel in its overlay, with its status asked.  `status` is
//what the service answers each time it is asked, `refuse` an answer of the front's own to the messages, and `width` the window's.
const open = async ( {status=()=>json( on ), refuse, width='wide'}:{ status?:()=>Response, refuse?:()=>Response, width?:'wide'|'small' }={} )=>{
	const answers:ReturnType<typeof answer>[] = [];
	const fetch = vi.fn( async ( url:string, init:RequestInit={} )=>{
		if( url=='/chat/status' )
			return status();
		if( url!='/chat/messages' )
			return new Response( null, {status: 204} );
		if( refuse )
			return refuse();
		answers.push( answer(init.signal!) );
		return answers.at( -1 )!.response;
	} );
	vi.stubGlobal( 'fetch', fetch );
	await import( './chat-panel' );//loaded, so a press waits a turn for the panel and not a read of the disk
	TestBed.configureTestingModule( {providers: [
		provideRouter( [{path: '**', component: Blank}] ),
		screenSize( width ),
		{ provide: IENVIRONMENT, useValue: {get: ( key:string )=>( {chat: '/chat', repository} as Record<string,unknown> )[key]} }
	]} );
	const fixture = TestBed.createComponent( ChatButton );
	await stable( fixture );
	const button = fixture.nativeElement.querySelector( 'button' ) as HTMLButtonElement;
	const settle = ()=>stable( fixture );
	const press = async ()=>{ button.click(); await settle(); };
	await press();
	const panel = ()=>document.querySelector( 'chat-panel' ) as HTMLElement|null;
	const find = <T extends HTMLElement=HTMLElement>( selector:string )=>panel()!.querySelector( selector ) as T|null;
	const texts = ( selector:string )=>[...panel()!.querySelectorAll( selector )].map( e=>e.textContent!.replace( /\s+/g, ' ' ).trim() );
	const box = ()=>find<HTMLTextAreaElement>( 'textarea' )!;
	const type = ( text:string )=>{
		box().value = text;
		box().dispatchEvent( new Event('input') );
	};
	const key = ( key:string, init:KeyboardEventInit={}, target:EventTarget=box() )=>{
		const event = new KeyboardEvent( 'keydown', {key, bubbles: true, cancelable: true, ...init} );
		target.dispatchEvent( event );
		return event;
	};
	//a message typed and sent with Enter:  its answer's stream
	const ask = async ( text:string )=>{
		type( text );
		key( 'Enter' );
		await settle();
		return answers.at( -1 )!;
	};
	const posted = ()=>fetch.mock.calls.filter( ([url])=>url=='/chat/messages' ).map( ([, init])=>JSON.parse(init!.body as string) );
	const asked = ( url:string )=>fetch.mock.calls.filter( call=>call[0]==url ).length;
	return { fixture, button, fetch, answers, settle, press, panel, find, texts, box, type, key, ask, posted, asked, send: ()=>find<HTMLButtonElement>( '.compose button' )! };
};

describe( 'ChatPanel', ()=>{
	beforeEach( ()=>{
		vi.stubGlobal( 'requestAnimationFrame', ( frame:FrameRequestCallback )=>setTimeout(frame) );
		vi.stubGlobal( 'cancelAnimationFrame', ( frame:number )=>clearTimeout(frame) );
	} );
	afterEach( ()=>{
		vi.unstubAllGlobals();
		vi.restoreAllMocks();
	} );

	it( 'asks the status on its first open alone, and shows its notice and its suggestions as given', async ()=>{
		const { fetch, press, panel, find, texts, asked, ask } = await open();
		expect( fetch ).toHaveBeenCalledExactlyOnceWith( '/chat/status', {cache: 'no-store'} );
		expect( find('aside')!.getAttribute('aria-label') ).toBe( 'Assistant' );
		expect( find('.notice')!.textContent ).toBe( notice );
		expect( texts('.suggestions button') ).toEqual( suggestions );

		( await ask('Which machines are running?') ).event( 'end', {left: 19} );
		await press();//closed
		expect( panel() ).toBeNull();
		await press();//and open again, as it was
		expect( asked('/chat/status') ).toBe( 1 );
		expect( texts('.question') ).toEqual( ['You asked: Which machines are running?'] );
		expect( find('.notice')!.textContent ).toBe( notice );
	} );

	it( 'builds the transcript from a stream', async ()=>{
		const { find, texts, box, ask, settle, posted, send } = await open();
		await TestBed.inject( Router ).navigateByUrl( '/apps/gateways/OpcHub/lines/plant/floor?range=shift#top' );
		const first = await ask( '  Which machines are running?  ' );
		expect( posted() ).toEqual( [{text: 'Which machines are running?', route: '/apps/gateways/OpcHub/lines/plant/floor'}] );//no conversation yet, and the page's path alone
		expect( texts('.question') ).toEqual( ['You asked: Which machines are running?'] );
		expect( texts('.reading') ).toEqual( ['Answering'] );
		expect( find('.log')!.getAttribute('aria-busy') ).toBe( 'true' );
		expect( send().getAttribute('aria-label') ).toBe( 'Stop' );
		expect( box().value ).toBe( '' );
		expect( find('.suggestions') ).toBeNull();

		first.event( 'start', {conversation: id} );
		first.event( 'delta', {text: 'All **five** machines are running, at 91.7' } );
		const rest = first.wire( 'delta', {text: ' % - 20 °C.'} ), cut = rest.indexOf( 0xC2 )+1;//inside the degree sign's two bytes
		first.bytes( rest.slice(0, cut) );
		await settle();
		expect( find('.answer .text')!.textContent!.trim() ).toBe( 'All five machines are running, at 91.7' );
		first.bytes( rest.slice(cut) );
		await settle();
		expect( find('.answer .text')!.innerHTML.trim() ).toBe( '<p>All <strong>five</strong> machines are running, at 91.7 % - 20 °C.</p>' );
		expect( texts('.reading') ).toEqual( [] );
		expect( find('.log')!.getAttribute('aria-busy') ).toBe( 'true' );

		first.event( 'end', {left: 19} );
		first.close();
		await settle();
		expect( find('.log')!.getAttribute('aria-busy') ).toBe( 'false' );
		expect( send().getAttribute('aria-label') ).toBe( 'Send' );
		expect( texts('.remark') ).toEqual( [] );

		const second = await ask( 'And the Filler?' );
		expect( posted()[1] ).toEqual( {conversation: id, text: 'And the Filler?', route: '/apps/gateways/OpcHub/lines/plant/floor'} );
		second.event( 'start', {conversation: 'f'.repeat(32)} );//the service no longer held it, and began another
		second.event( 'end', {left: 19} );
		await settle();
		await ask( 'Since when?' );
		expect( posted()[2].conversation ).toBe( 'f'.repeat(32) );
		expect( texts('.question') ).toHaveLength( 3 );
	} );

	it( "shows a read's line in place of what was written before it, and takes it away as the answer begins", async ()=>{
		const { find, texts, ask, settle } = await open();
		const stream = await ask( 'What stopped the Filler?' );
		stream.event( 'delta', {text: 'The slug is likely filler.'} );
		await settle();
		expect( find('.answer .text')!.textContent ).toContain( 'likely filler' );
		stream.event( 'tool', {line: "Reading the Filler's stops"} );
		await settle();
		expect( texts('.reading') ).toEqual( ["Reading the Filler's stops"] );
		expect( find('.answer .text') ).toBeNull();
		stream.event( 'tool', {line: "Reading the Filler's losses"} );
		await settle();
		expect( texts('.reading') ).toEqual( ["Reading the Filler's losses"] );
		stream.event( 'delta', {text: 'One stop, a jam.'} );
		await settle();
		expect( texts('.reading') ).toEqual( [] );
		expect( find('.answer .text')!.textContent!.trim() ).toBe( 'One stop, a jam.' );
		stream.event( 'tool', {line: "Reading the Filler's figures"} );
		stream.event( 'end', {left: 3, cut: true} );
		await settle();
		expect( texts('.reading') ).toEqual( [] );
		expect( texts('.remark') ).toEqual( ['This answer was cut short at its length limit.'] );
	} );

	it( 'draws what has arrived once an animation frame', async ()=>{
		const frame = vi.fn( ( _:FrameRequestCallback )=>1 );
		const { find, ask, settle } = await open();
		const stream = await ask( 'Which machines are running?' );
		vi.stubGlobal( 'requestAnimationFrame', frame );
		stream.event( 'delta', {text: 'All '} );
		stream.event( 'delta', {text: 'five '} );
		stream.event( 'delta', {text: 'machines.'} );
		await settle();
		expect( frame ).toHaveBeenCalledTimes( 1 );
		expect( find('.answer .text') ).toBeNull();
		frame.mock.calls[0][0]( 0 );
		await settle();
		expect( find('.answer .text')!.textContent!.trim() ).toBe( 'All five machines.' );
		stream.event( 'delta', {text: ' Since 05:14.'} );
		stream.event( 'end', {left: 19} );//the end waits for no frame
		await settle();
		expect( find('.answer .text')!.textContent!.trim() ).toBe( 'All five machines. Since 05:14.' );
	} );

	it( "says each error kind's sentence, in place of what was written", async ()=>{
		silence();
		const { texts, ask, settle, find, box, key, posted } = await open();
		for( const kind of ['busy', 'rate', 'length', 'budget', 'refused', 'off', 'failed', 'turns'] as const ){
			const stream = await ask( `A question that ends as ${kind}` );
			stream.event( 'delta', {text: 'Half an answer'} );
			stream.event( 'error', {kind} );
			await settle();
			expect( texts('.failure').at(-1), kind ).toBe( sentences[kind] );
			expect( find('.log')!.getAttribute('aria-busy') ).toBe( 'false' );
		}
		expect( texts('.answer .text') ).toEqual( [] );
		//a conversation at its length takes no more
		expect( box().readOnly ).toBe( true );
		box().value = 'One more';
		key( 'Enter' );
		await settle();
		expect( posted() ).toHaveLength( 8 );
	} );

	it( 'says failed where the stream closes with no end, and where the service did not answer', async ()=>{
		const warn = silence();
		const { fetch, texts, ask, settle, type, key } = await open();
		const stream = await ask( 'Which machines are running?' );
		stream.event( 'delta', {text: 'All'} );
		stream.close();
		await settle();
		expect( texts('.failure') ).toEqual( [sentences.failed] );
		fetch.mockRejectedValueOnce( new TypeError('Failed to fetch') );
		type( 'And now?' );
		key( 'Enter' );
		await settle();
		expect( texts('.failure') ).toEqual( [sentences.failed, sentences.failed] );
		expect( warn ).toHaveBeenCalledTimes( 1 );
	} );

	it.each( [[429, 'rate'], [413, 'length'], [502, 'off'], [503, 'off'], [504, 'off'], [500, 'failed'], [415, 'failed']] as const )( "reads the front's own %i as %s", async ( status, kind )=>{
		const { texts, type, key, settle } = await open( {refuse: ()=>new Response( '<html>', {status, headers: {'Content-Type': 'text/html'}} )} );
		type( 'Which machines are running?' );
		key( 'Enter' );
		await settle();
		expect( texts('.failure') ).toEqual( [sentences[kind]] );
	} );

	it( 'says failed where a page is answered in the stream\'s place', async ()=>{
		const { texts, type, key, settle } = await open( {refuse: ()=>new Response( '<!doctype html>', {status: 200, headers: {'Content-Type': 'text/html'}} )} );
		type( 'Which machines are running?' );
		key( 'Enter' );
		await settle();
		expect( texts('.failure') ).toEqual( [sentences.failed] );
	} );

	it( 'takes no message at the end of the conversation, and says so', async ()=>{
		const { texts, ask, settle, box, send } = await open();
		( await ask('Which machines are running?') ).event( 'end', {left: 0} );
		await settle();
		expect( texts('.log > .remark') ).toEqual( [sentences.turns] );
		expect( box().readOnly ).toBe( true );
		expect( send().getAttribute('aria-disabled') ).toBe( 'true' );
	} );

	it( "says turns' sentence once, in the answer's place, where the answer is turns", async ()=>{
		const { texts, ask, settle, box } = await open();
		( await ask('Which machines are running?') ).event( 'error', {kind: 'turns'} );
		await settle();
		expect( texts('.failure, .remark') ).toEqual( [sentences.turns] );
		expect( box().readOnly ).toBe( true );
	} );

	it.each( [
		['budget', ()=>json( {...on, on: false, why: 'budget'} ), sentences.budget, notice],
		['off', ()=>json( {...on, on: false, why: 'off'} ), sentences.off, notice],
		['a gateway error', ()=>new Response( '', {status: 502} ), sentences.off, undefined],
		['a page in its place', ()=>new Response( '<!doctype html>', {status: 200, headers: {'Content-Type': 'text/html'}} ), sentences.off, undefined]
	] as const )( 'is off where the status says %s', async ( _, status, sentence, noticed )=>{
		silence();
		const { find, texts, box, type, key, settle, posted, send } = await open( {status} );
		expect( texts('.failure') ).toEqual( [sentence] );
		expect( find('.notice')?.textContent ).toBe( noticed );
		expect( find('.suggestions') ).toBeNull();
		expect( box().readOnly ).toBe( true );
		expect( send().getAttribute('aria-disabled') ).toBe( 'true' );
		expect( document.activeElement ).toBe( box() );
		type( 'Which machines are running?' );
		key( 'Enter' );
		send().click();
		await settle();
		expect( posted() ).toEqual( [] );
	} );

	it( 'asks the status again at the next open while it was off', async ()=>{
		const status = vi.fn( ()=>json({...on, on: false, why: 'budget'}) );
		const { texts, press, asked, box } = await open( {status} );
		expect( texts('.failure') ).toEqual( [sentences.budget] );
		status.mockImplementation( ()=>json(on) );
		await press();
		await press();
		expect( asked('/chat/status') ).toBe( 2 );
		expect( texts('.failure') ).toEqual( [] );
		expect( texts('.suggestions button') ).toEqual( suggestions );
		expect( box().readOnly ).toBe( false );
	} );

	it( 'sends on Enter, and not on Shift+Enter, on an empty box or while an answer is written', async ()=>{
		const { box, type, key, settle, posted, texts } = await open();
		expect( key('Enter').defaultPrevented ).toBe( true );
		type( '   ' );
		key( 'Enter' );
		type( 'Which machines' );
		expect( key('Enter', {shiftKey: true}).defaultPrevented ).toBe( false );//the browser's, which breaks the line
		expect( key('Enter', {isComposing: true}).defaultPrevented ).toBe( false );//an input method's
		expect( key('Enter', {keyCode: 229}).defaultPrevented ).toBe( false );//Safari's, once the composition has ended
		await settle();
		expect( posted() ).toEqual( [] );
		expect( key('Enter').defaultPrevented ).toBe( true );
		await settle();
		expect( posted() ).toHaveLength( 1 );
		type( 'And the Filler?' );
		key( 'Enter' );
		await settle();
		expect( posted() ).toHaveLength( 1 );
		expect( box().value ).toBe( 'And the Filler?' );//kept, for when the answer is done
		expect( texts('.question') ).toHaveLength( 1 );
	} );

	it( 'sends a suggestion as it is pressed', async ()=>{
		const { find, settle, posted, box } = await open();
		find( '.suggestions button' )!.click();
		await settle();
		expect( posted() ).toEqual( [{text: suggestions[0], route: '/'}] );
		expect( document.activeElement ).toBe( box() );
	} );

	it( 'aborts the request on Stop, and keeps what was written', async ()=>{
		const { find, texts, ask, settle, send } = await open();
		const stream = await ask( 'Which machines are running?' );
		stream.event( 'start', {conversation: id} );
		stream.event( 'delta', {text: 'All five'} );
		await settle();
		expect( stream.signal.aborted ).toBe( false );
		send().click();
		await settle();
		expect( stream.signal.aborted ).toBe( true );
		expect( find('.answer .text')!.textContent!.trim() ).toBe( 'All five' );
		expect( texts('.remark') ).toEqual( ['Stopped.'] );
		expect( texts('.failure') ).toEqual( [] );
		expect( find('.log')!.getAttribute('aria-busy') ).toBe( 'false' );
		expect( send().getAttribute('aria-label') ).toBe( 'Send' );
	} );

	it( 'aborts the request as the panel closes', async ()=>{
		const { ask, settle, key, press, texts } = await open();
		const stream = await ask( 'Which machines are running?' );
		key( 'Escape' );
		await settle();
		expect( stream.signal.aborted ).toBe( true );
		await press();
		expect( texts('.remark') ).toEqual( ['Stopped.'] );
	} );

	it( 'forgets the conversation at New conversation, and starts another', async ()=>{
		const { fetch, find, texts, ask, settle, posted, box } = await open();
		const fresh = ()=>find<HTMLButtonElement>( 'button[aria-label="New conversation"]' )!;
		expect( fresh().getAttribute('aria-disabled') ).toBe( 'true' );
		const first = await ask( 'Which machines are running?' );
		first.event( 'start', {conversation: id} );
		first.event( 'end', {left: 0} );
		await settle();
		fresh().click();
		await settle();
		expect( fetch ).toHaveBeenCalledWith( `/chat/conversations/${id}`, {method: 'DELETE', keepalive: true} );
		expect( texts('.log > *') ).toEqual( [] );
		expect( texts('.suggestions button') ).toEqual( suggestions );
		expect( document.activeElement ).toBe( box() );
		expect( box().readOnly ).toBe( false );

		const second = await ask( 'How is OEE calculated?' );
		expect( posted()[1] ).toEqual( {text: 'How is OEE calculated?', route: '/'} );
		second.event( 'start', {conversation: 'f'.repeat(32)} );
		second.event( 'delta', {text: 'Availability times'} );
		await settle();
		fresh().click();//while its answer is written:  that request ends, and nothing of it lands on the new transcript
		await settle();
		expect( second.signal.aborted ).toBe( true );
		expect( fetch ).toHaveBeenCalledWith( `/chat/conversations/${'f'.repeat(32)}`, {method: 'DELETE', keepalive: true} );
		expect( texts('.log > *') ).toEqual( [] );
		expect( find('.log')!.getAttribute('aria-busy') ).toBe( 'false' );
	} );

	it( 'takes the focus to the text box on open, and gives it back to the button on Escape or Close', async ()=>{
		const { button, panel, box, key, settle, press, find } = await open();
		expect( button.getAttribute('aria-expanded') ).toBe( 'true' );
		expect( document.activeElement ).toBe( box() );
		key( 'Escape', {}, document.body );//the page's own, which the panel leaves to it
		await settle();
		expect( panel() ).not.toBeNull();
		key( 'Escape' );
		await settle();
		expect( panel() ).toBeNull();
		expect( document.activeElement ).toBe( button );
		expect( button.getAttribute('aria-expanded') ).toBe( 'false' );

		await press();
		expect( document.activeElement ).toBe( box() );
		find( 'button[aria-label="Close"]' )!.click();
		await settle();
		expect( panel() ).toBeNull();
		expect( document.activeElement ).toBe( button );
	} );

	it( 'keeps a message typed and not sent while it is closed', async ()=>{
		const { box, type, key, settle, press, panel } = await open();
		type( 'Which machine has lost the most' );
		key( 'Escape' );
		await settle();
		expect( panel() ).toBeNull();
		await press();
		expect( box().value ).toBe( 'Which machine has lost the most' );
	} );

	it( 'keeps the focus in the panel where it is the whole window alone', async ()=>{
		const { panel, settle } = await open();
		const trapping = ()=>[...panel()!.querySelectorAll( '.cdk-focus-trap-anchor' )].map( anchor=>anchor.getAttribute('tabindex') );//the anchors the trap's Tab lands on
		expect( trapping() ).not.toContain( '0' );//beside the page, which is in use
		( TestBed.inject(ScreenSize).isSmall as WritableSignal<boolean> ).set( true );
		await settle();
		expect( trapping() ).toEqual( ['0', '0'] );
		expect( ( await axe.run( panel()!, {rules: {'color-contrast': {enabled: false}}} ) ).violations ).toEqual( [] );//the anchors are hidden from a screen reader
	} );

	it( "follows an answer's link to a route through the router, the panel staying open, and opens the repository's beside the site", async ()=>{
		const { panel, find, ask, settle } = await open();
		const navigate = vi.spyOn( TestBed.inject(Router), 'navigateByUrl' );
		const opened = vi.spyOn( window, 'open' ).mockImplementation( ()=>null );
		const stream = await ask( 'Where is the Filler?' );
		stream.event( 'delta', {text: `On [its page](/apps/gateways/OpcHub/machines/filler), from [the source](${repository}/releases), not [here](https://elsewhere.example/).`} );
		stream.event( 'end', {left: 19} );
		await settle();
		const links = [...panel()!.querySelectorAll<HTMLAnchorElement>( '.answer a' )];
		expect( links.map( a=>a.getAttribute('href') ) ).toEqual( ['/apps/gateways/OpcHub/machines/filler', `${repository}/releases`] );
		expect( find('.answer .text')!.textContent ).toContain( 'not here.' );

		//whether the panel took the click for its own;  jsdom cannot follow a link the panel leaves to the browser
		const click = ( link:HTMLElement, init:MouseEventInit={} )=>{
			const taken = vi.fn( ( e:Event )=>{
				const prevented = e.defaultPrevented;
				e.preventDefault();
				return prevented;
			} );
			document.addEventListener( 'click', taken, {once: true} );
			link.dispatchEvent( new MouseEvent('click', {bubbles: true, cancelable: true, ...init}) );
			return taken.mock.results[0].value as boolean;
		};
		expect( click(links[0]) ).toBe( true );
		await settle();
		expect( navigate ).toHaveBeenCalledExactlyOnceWith( '/apps/gateways/OpcHub/machines/filler' );
		expect( TestBed.inject(Router).url ).toBe( '/apps/gateways/OpcHub/machines/filler' );
		expect( panel() ).not.toBeNull();
		expect( opened ).not.toHaveBeenCalled();

		expect( click(links[1]) ).toBe( true );
		expect( opened ).toHaveBeenCalledExactlyOnceWith( `${repository}/releases`, '_blank', 'noopener' );
		expect( click(links[0], {ctrlKey: true}) ).toBe( false );//a modified click is the browser's
		expect( navigate ).toHaveBeenCalledTimes( 1 );
	} );

	it( "closes after a link to a route where it is the whole window, the page being under it", async ()=>{
		const { panel, button, ask, settle } = await open( {width: 'small'} );
		const stream = await ask( 'Where is the Filler?' );
		stream.event( 'delta', {text: 'On [its page](/apps/gateways/OpcHub/machines/filler).'} );
		stream.event( 'end', {left: 19} );
		await settle();
		panel()!.querySelector<HTMLAnchorElement>( '.answer a' )!.click();
		await settle();
		expect( TestBed.inject(Router).url ).toBe( '/apps/gateways/OpcHub/machines/filler' );
		expect( panel() ).toBeNull();
		expect( document.activeElement ).toBe( button );
	} );

	it( "renders an answer's markup inert", async ()=>{
		silence();//the sanitizer says what it stripped
		const { panel, find, ask, settle } = await open();
		const stream = await ask( 'Anything' );
		stream.event( 'delta', {text: 'A <script>window.hostile = 1</script> ![pixel](https://elsewhere.example/p.png) <img src=x onerror="window.hostile = 2"> <b onclick="window.hostile = 3">word</b>'} );
		stream.event( 'end', {left: 19} );
		await settle();
		expect( panel()!.querySelector('.answer script, .answer img, .answer b') ).toBeNull();
		expect( find('.answer .text')!.innerHTML ).not.toMatch( /onerror|onclick|elsewhere/ );
		expect( find('.answer .text')!.textContent ).toContain( 'word' );
		expect( (window as any).hostile ).toBeUndefined();
	} );

	it( 'passes AXE, with a conversation and off', async ()=>{
		const check = async ( panel:HTMLElement )=>( await axe.run( panel, {rules: {'color-contrast': {enabled: false}}} ) ).violations.map( v=>`${v.id}: ${v.nodes.map( n=>n.html ).join( ' ' )}` );//jsdom lays nothing out, so it has no colours to compare
		const { panel, ask, settle } = await open();
		expect( await check(panel()!) ).toEqual( [] );
		const first = await ask( 'What stopped the Filler?' );
		first.event( 'delta', {text: '## Stops\n\n| Machine | Stop |\n| --- | --- |\n| [Filler](/machines/filler) | a jam |\n\n- 5 minutes'} );
		first.event( 'end', {left: 19, cut: true} );
		await settle();
		const second = await ask( 'And the Labeler?' );
		second.event( 'tool', {line: "Reading the Labeler's stops"} );
		await settle();
		expect( await check(panel()!) ).toEqual( [] );
		second.event( 'error', {kind: 'failed'} );
		await settle();
		expect( await check(panel()!) ).toEqual( [] );

		TestBed.resetTestingModule();//a second build in the one test:  the off state
		const off = await open( {status: ()=>json( {...on, on: false, why: 'off'} )} );
		expect( await check(off.panel()!) ).toEqual( [] );
	} );
} );

describe( 'ChatButton', ()=>{
	afterEach( ()=>{
		vi.unstubAllGlobals();
		vi.restoreAllMocks();
	} );

	//The button with the panel's chunk refused, as a tab from before an upgrade finds it:  `restore` gives it the import back.
	const configure = async ()=>{
		vi.stubGlobal( 'fetch', vi.fn( async ()=>json(on) ) );
		TestBed.configureTestingModule( {providers: [provideRouter( [] ), screenSize(), { provide: IENVIRONMENT, useValue: {get: ( key:string )=>key=='chat' ? '/chat' : undefined} }]} );
		const fixture = TestBed.createComponent( ChatButton );
		const chat = fixture.componentInstance as any, load = chat.load;
		await load();
		chat.load = ()=>Promise.reject( new TypeError('Failed to fetch dynamically imported module') );
		await stable( fixture );
		return { fixture, button: fixture.nativeElement.querySelector( 'button' ) as HTMLButtonElement, restore: ()=>{ chat.load = load; } };
	};

	it( 'says so where the panel could not be loaded, and loads it at the next press', async ()=>{
		const error = silence( 'error' );
		const { fixture, button, restore } = await configure();
		expect( button.getAttribute('aria-label') ).toBe( 'Assistant' );
		button.click();
		await stable( fixture );
		expect( document.querySelector('chat-panel') ).toBeNull();
		expect( button.getAttribute('aria-label') ).toBe( 'The assistant could not be loaded. Reload the page.' );
		expect( button.getAttribute('aria-expanded') ).toBe( 'false' );
		expect( error ).toHaveBeenCalledTimes( 1 );

		restore();
		button.click();
		await stable( fixture );
		expect( document.querySelector('chat-panel') ).not.toBeNull();
		expect( button.getAttribute('aria-label') ).toBe( 'Assistant' );
	} );
} );