import { ChatEvent, chatEventReader } from './chat-events';

//The chat service's event stream (docs/chat/spec.md *The wire*), cut wherever the network cuts it.
describe( 'chatEventReader', ()=>{
	const id = '0123456789abcdef0123456789abcdef';
	const wire = ( event:string, data:object )=>`event: ${event}\ndata: ${JSON.stringify( data )}\n\n`;
	const start = wire( 'start', {conversation: id} ), delta = wire( 'delta', {text: 'All five machines are running.'} );
	const read = ( ...chunks:string[] )=>{
		const reader = chatEventReader();
		return chunks.flatMap( chunk=>reader(chunk) );
	};

	it( 'reads an event split across chunks, wherever the split falls', ()=>{
		const text = start+delta;
		for( let at = 1; at<text.length; ++at ){
			expect( read(text.substring(0, at), text.substring(at)), `split at ${at}` )
				.toEqual( [{event: 'start', conversation: id}, {event: 'delta', text: 'All five machines are running.'}] );
		}
	} );

	it( 'answers an event with the chunk that ends it, and not before', ()=>{
		const reader = chatEventReader();
		expect( reader(start.substring(0, start.length-1)) ).toEqual( [] );//its blank line still to come
		expect( reader('\n') ).toEqual( [{event: 'start', conversation: id}] );
		expect( reader(delta.trimEnd()) ).toEqual( [] );//a stream that closes here never ended the event
	} );

	it( 'reads two events in one chunk', ()=>{
		expect( read(wire('tool', {line: "Reading the Filler's stops"})+wire('end', {left: 19})) )
			.toEqual( [{event: 'tool', line: "Reading the Filler's stops"}, {event: 'end', left: 19, cut: false}] );
	} );

	it( 'passes over a line that is no event', ()=>{
		const others = [
			': keep-alive\n\n',//a comment
			'retry: 1000\n\n',//a field that is neither
			'event: ping\ndata: {}\n\n',//an event of another name
			'event: delta\ndata: All five\n\n',//data that is not JSON
			'event: delta\ndata: {"line":"All five"}\n\n',//nor its event's
			'event: start\ndata: null\n\n',
			'data: {"text":"All five"}\n\n'//no event named
		];
		expect( read(others.join('')) ).toEqual( [] );
		expect( read(others[0]+delta+others[1], `: again\n${start}`) ).toEqual( [{event: 'delta', text: 'All five machines are running.'}, {event: 'start', conversation: id}] );
	} );

	it( "reads each event's own data", ()=>{
		const events:[string, object, ChatEvent][] = [
			['end', {left: 0, cut: true}, {event: 'end', left: 0, cut: true}],
			['end', {}, {event: 'end', left: undefined, cut: false}],
			['error', {kind: 'budget'}, {event: 'error', kind: 'budget'}],
			['error', {kind: 'unheard-of'}, {event: 'error', kind: 'failed'}],//a kind this build has no sentence for is a failure all the same
			['delta', {text: 'a\nb: "c"'}, {event: 'delta', text: 'a\nb: "c"'}]
		];
		for( const [event, data, expected] of events )
			expect( read(wire(event, data)), event ).toEqual( [expected] );
	} );

	it( 'reads lines that end in a carriage return and a line feed', ()=>{
		expect( read(start.replace(/\n/g, '\r\n')) ).toEqual( [{event: 'start', conversation: id}] );
	} );
} );