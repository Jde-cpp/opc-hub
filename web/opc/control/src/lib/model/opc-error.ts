import { signal } from '@angular/core';
import { nameKey, statusText } from "./status-code";
import { StatusCode } from "./types";

//cause:  why, in words, where the code is only the general one
export class OpcError implements Error{
	constructor( public sc:StatusCode, public name:string, public stack:string, public cause:string|undefined ){
		if( nameKey(sc) && !OpcError.messages.has(nameKey(sc)) )//Good needs no name, as text() says - a {sc: 0} reading made one and asked /ErrorCodes for 0
			OpcError.messages.set( nameKey(sc), null );//null = "pending fetch" sentinel that emptyMessages() collects; undefined would be skipped and never fetched from /ErrorCodes
	}
	get message(){ return this.cause ?? OpcError.messages.get( nameKey(this.sc) ) ?? `sc=${this.sc}`; }
	toString(){ return `[${this.sc.toString(16)}] - ${OpcError.text(this.sc)}`; }//text(), not the map:  an unfetched name rendered "- null"
	static emptyMessages(){
		let empty = [];
		for( const [sc, message] of OpcError.messages ) {
			if( message===null )
				empty.push( sc );
		};
		return empty;
	}
	//the server's name for the code, less its flags - the map is keyed by nameKey, so every InfoBits variant of a code shares one fetch
	static statusCodeText( sc:StatusCode ):string|undefined{
		const y = OpcError.messages.get( nameKey(sc) );
		if( !y && nameKey(sc) )
			OpcError.messages.set( nameKey(sc), null );
		return y ?? undefined;
	}
	//what the screen shows for a reading's quality:  the name with its flags ("UncertainEngineeringUnitsExceeded+High").
	//Asking registers the name as pending, which is what gets it fetched.
	static text( sc:StatusCode ):string{ OpcError.version(); return statusText( sc, nameKey(sc) ? OpcError.statusCodeText(sc) : undefined ); }//Good needs no name, so no fetch
	static setMessages( x:{sc:StatusCode, message:string}[] ){
		x.forEach( e=>OpcError.messages.set(nameKey(e.sc), e.message) );
		OpcError.version.update( n=>n+1 );
	}
	//bumped as names arrive, and read by text():  a template, computed or effect that shows a code repaints with its name.
	//Code that calls text() untracked reads this instead.
	static namesVersion():number{ return OpcError.version(); }

	private static messages:Map<StatusCode,string|null> = new Map<StatusCode,string|null>();
	private static version = signal( 0 );
}