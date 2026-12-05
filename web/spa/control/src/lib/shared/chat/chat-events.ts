//The chat service's event stream (docs/chat/spec.md *The wire*), read from text:  the answer to POST <chat>/messages is `event:`
//and `data:` lines, an event ending at a blank one.  No Angular in here, and nothing that fetches.
export const chatErrorKinds = ['busy', 'rate', 'length', 'turns', 'budget', 'refused', 'off', 'failed'] as const;
export type ChatErrorKind = typeof chatErrorKinds[number];
export type ChatEvent =
	{ event:'start', conversation:string } |//the conversation's id, a new one where the service no longer held the one sent
	{ event:'delta', text:string } |
	{ event:'tool', line:string } |//a read of the plant, its line to show in place of any text before it
	{ event:'end', left?:number, cut:boolean } |//the messages the conversation has left, and whether the answer was cut short
	{ event:'error', kind:ChatErrorKind };

//One response's reader:  each call takes the next piece of its text, cut wherever the network cut it, and answers the events
//that piece completed.  A line that is no field, an event of another name and data that is not its event's are passed over.
export function chatEventReader():( chunk:string )=>ChatEvent[]{
	let rest = '';
	return chunk=>{
		const blocks = ( rest+chunk ).split( /\r?\n\r?\n/ );
		rest = blocks.pop()!;//what follows the last blank line is an event still arriving
		return blocks.map( parse ).filter( e=>!!e );
	};
}

function parse( block:string ):ChatEvent|undefined{
	let event = '', data = '';
	for( const line of block.split(/\r?\n/) ){
		const colon = line.indexOf( ':' );
		if( colon<1 )//no field, or a comment
			continue;
		const value = line.substring( line[colon+1]==' ' ? colon+2 : colon+1 );
		if( line.startsWith('event:') )
			event = value;
		else if( line.startsWith('data:') )
			data += ( data ? '\n' : '' )+value;
	}
	let x:any;
	try{
		x = JSON.parse( data );
	}
	catch{
		return undefined;
	}
	if( typeof x!='object' || !x )
		return undefined;
	switch( event ){
		case 'start': return typeof x.conversation=='string' ? { event, conversation: x.conversation } : undefined;
		case 'delta': return typeof x.text=='string' ? { event, text: x.text } : undefined;
		case 'tool': return typeof x.line=='string' ? { event, line: x.line } : undefined;
		case 'end': return { event, left: Number.isInteger(x.left) ? x.left : undefined, cut: x.cut===true };
		case 'error': return { event, kind: chatErrorKinds.includes(x.kind) ? x.kind : 'failed' };//a kind this build does not know is still a failure
	}
	return undefined;
}