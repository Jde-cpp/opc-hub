import { signal } from '@angular/core';
import { Subscription } from 'rxjs';
import { errorMessage } from 'jde-framework';
import { EventFields } from '../../model/event';
import { UaNode } from '../../model/node';
import { OpcError } from '../../model/opc-error';
import { scHex } from '../../model/status-code';
import { StatusCode } from '../../model/types';
import { EventPush, Gateway, gatewayAnswer } from '../../services/gateway-service';

//What a tab of a node's events gives its EventStream.  `select` is the fields asked at each open, and `onUp` is told each time the item
//is up:  the ack, the ack after a lost socket, or a rebuild of the server's session.
export type EventStreamHost = {
	gateway:()=>Gateway;
	connection:()=>string;
	select:()=>string[];
	owner:string;
	onEvent:( fields:EventFields )=>void;
	onUp?:()=>void;
};
//The events subscription the Events and Alarms tabs share (clients spec *Events*):  a refusal shows its status, and a connection lost
//says so until the gateway service has the item up again.
export class EventStream{
	constructor( host:EventStreamHost ){ this.#host = host; }
	readonly #host:EventStreamHost;
	readonly live = signal( false );//the subscription is up:  its ack came and nothing ended it
	readonly error = signal<string|undefined>( undefined );//a refusal's status, or why the subscription ended
	open( node:UaNode ){
		const host = this.#host;
		this.error.set( undefined );
		this.#dropped = false;
		this.#subscription = host.gateway().subscribeEvents( host.connection(), node.nodeId, host.select(), host.owner ).subscribe( {
			next: e=>this.#push( e ),
			error: ( e:unknown )=>this.#ended( e )
		} );
	}
	close(){
		this.#subscription?.unsubscribe();
		this.#subscription = undefined;
		this.live.set( false );
	}
	destroy(){ this.#destroyed = true; this.close(); }
	showRefused( sc:StatusCode, what:string ){
		const text = ()=>`The server refused ${what}:  ${scHex( sc )} ${OpcError.text( sc )}.`;
		this.error.set( text() );
		this.nameOf( sc, ()=>{ if( this.error() ) this.error.set( text() ); } );
	}
	//the code's name fetched where this browser lacks it, then `shown` again
	nameOf( sc:StatusCode, shown:()=>void ){
		if( !OpcError.statusCodeText( sc ) )
			this.#host.gateway().updateErrorCodes().then( ()=>{ if( !this.#destroyed ) shown(); } );
	}
	#push( e:EventPush ){
		if( e.refused )
			return this.showRefused( e.refused, "the field list" );
		if( e.dropped ){
			this.live.set( false );
			this.#dropped = true;
			return this.error.set( e.dropped );
		}
		if( e.acked ){
			this.live.set( true );
			if( this.#dropped )
				this.error.set( undefined );
			this.#dropped = false;
		}
		if( e.acked || e.restored )
			return this.#host.onUp?.();
		this.#host.onEvent( e.fields );
	}
	#ended( e:unknown ){
		this.#subscription = undefined;
		this.live.set( false );
		const answer = gatewayAnswer( e );
		if( e instanceof OpcError )//refused:  the node, or a field, as the server read it - no retry would change it
			this.showRefused( e.sc, "the subscription" );
		else//a field the gateway cannot read, likewise
			this.error.set( answer ? `The gateway refused the subscription:  ${answer.message}` : `The subscription ended:  ${errorMessage( e )}` );
	}
	#subscription:Subscription|undefined;
	#dropped = false;//`error` says the connection was lost
	#destroyed = false;
}