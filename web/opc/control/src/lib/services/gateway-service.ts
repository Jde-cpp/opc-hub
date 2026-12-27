import { Injectable, InjectionToken, inject } from '@angular/core';
import { HttpClient, HttpErrorResponse } from '@angular/common/http';
import { Subject,Observable, finalize, Subscriber } from 'rxjs';
import { AppService, AUTH_STORE, AuthStore, Duration, ETransport, Guid, Instance, ProtoService, ProtoUtils, StringUtils, Type } from 'jde-framework';
import { EProvider, User } from 'jde-spa';
import { errorMessage, errorText } from 'jde-framework';


import { OpcError } from '../model/opc-error';

import * as Common from 'jde-proto/Opc.Common';
import * as FromClient from 'jde-proto/Opc.FromClient';
import * as FromServer from 'jde-proto/Opc.FromServer';
import { OPC_STORE, OpcStore } from './opc-store';
import { CnnctnSlug } from "../model/server-cnnctn";
import { NodeKey, NodeId, NodeIdentifier } from '../model/node-id';
import { nodeColumns, NodePlace, UaNode, Variable, variableColumns } from '../model/node';
import { Reference, References, referencesQuery } from '../model/reference';
import { Attribute, attributesOf } from '../model/attribute';
import { CallResult, MethodArguments, toCallResult } from '../model/method';
import { OpcId, scBadUnexpectedError, StatusCode } from '../model/types';
import { ExNodeId } from '../model/ex-node-id';
import { Namespace, namespaceColumns } from '../model/server';
import { ExtensionObject, Reading, shortestFloat, Structure, toReading, toValue, Value, valueJson } from '../model/value';
import { Enum } from '../model/enum';
import { histResumeTime, HistPushedModification, HistPushKind, HistValue, isBoundNotFound, qlTime } from '../model/hist';
import { OeeLiveEvent, toOeeLiveStatus } from '../model/oee-live';
import { FlowLiveEvent, toFlowLiveActivity, toFlowLiveNode } from '../model/flow-live';
import { Revised, WatchParameters } from '../model/watch';
import { baseEventFields, EventFields } from '../model/event';
import { isBad, nameKey } from '../model/status-code';

type Owner = any;

export type GatewaySlug = string;
@Injectable( {providedIn: 'root'} )
export class GatewayService{
	constructor(){
		this.gateways().catch( ()=>{} );//looked up at once;  a failure is logged below, and the next call looks again
	}
	#authStore = inject( AUTH_STORE );
	#opcStore = inject( OPC_STORE );
	//The promise is the cache, so concurrent callers share one lookup.  A failed one is dropped, so a later call looks the
	//instances up again - once nothing settled it, /gateways awaited forever and a Retry could not help (reviews/m3-closing.md #7).
	gateways():Promise<Gateway[]>{
		return this.#lookup ??= this.appService.gatewayInstances().then(
			instances=>{
				if( instances.length==0 )
					console.error("No IotServies running");
				return instances.map( instance=>new Gateway(instance, this.appService.transport, this.http, this.#authStore, this.#opcStore) );
			} )
			.catch( (e:HttpErrorResponse)=>{
				console.error( `Could not get IotServices.  (${e.status})${e.message}` );
				this.#lookup = undefined;
				throw e;
			} );
	} #lookup:Promise<Gateway[]>|undefined;
	//A url segment naming a gateway that is not registered - a stale bookmark, a renamed instance - used to come back as
	//`undefined` behind a `!`, so the miss only surfaced as "cannot read properties of undefined" inside the resolver's
	//first query, with nothing naming the gateway.  Reject, naming it:  a resolver route's caller says so (GatewayResolver's
	//snackbar), and so does a Cards page (its could-not-load state) - a bare rejection reached neither (reviews/m3-closing.md #7).
	async gateway( instanceName:string ):Promise<Gateway>{
		const gateways = await this.gateways();
		const gateway = gateways.find( gateway=>gateway.instances[0].instanceName==instanceName );
		if( !gateway ){
			const known = gateways.map( gateway=>gateway.instances[0].instanceName );
			throw new Error( `No gateway '${instanceName}' is registered.  ${known.length ? `Registered: '${known.join("', '")}'.` : "None are registered."}` );
		}
		return gateway;
	}
	appService = inject(AppService);
	http = inject(HttpClient);
}


export class Gateway extends ProtoService<FromClient.Transmission,FromServer.Message>{
	//an OpcHub serves the app-server and gateway protocols from one port and tells them apart by the upgrade path; a standalone gateway ignores it.
	protected override get socketPath(){ return "/opc"; }
	protected override get product(){ return "Gateway"; }
	constructor( gateway:Instance, transport:ETransport, http: HttpClient, authStore:AuthStore, private store:OpcStore ){
		super( FromClient.Transmission, http, transport, authStore );
		super.instances = [gateway];
		//No connection warm-up here.  The navbar's search box injects SEARCH_PROVIDERS, which instantiates NodeSearchProvider,
		//which injects GATEWAY_SERVICE - so a Gateway is built on EVERY page, and a `serverConnections{…}` in this constructor
		//queried the gateway's whole connection list at bootstrap on /access/resources, /help, everywhere.  The list it cached
		//had exactly one reader, a setRoute() nobody called.  OpcStore.getConnection is the real cache: one connection, on
		//demand, memoized per gateway - which is what NodeResolver already uses.
	}
	//The session is the application server's, which the gateway asked for it.
	async login( domain:string, username:string, password:string ):Promise<void>{
		if( this.log.restRequests )	console.log( `Login( opc='${domain}', username='${username}' )` );
		const sessionId = await this.postLogin( {opc:domain, user:username, password:password} );
		let user = new User();
		user.id = domain ? `${domain}\\${username}` : username;
		user.domain = domain;
		user.name = username;
		user.provider = EProvider.OpcServer;
		this.authStore.signIn( user, sessionId );
	}

	//The socket carried every subscription, so the gateway has forgotten them all.  Each stream stays open, says so once an outage, and
	//is asked for again once the gateway is back.
	protected override handleConnectionError(){
		this.#dropped();
		this.#hist.dropped();
		this.#oee.dropped();
		this.#flows.dropped();
	};
	protected processMessage( buffer:Uint8Array ){
		try{
			const transmission = FromServer.Transmission.decode( buffer );
			for( const message of <FromServer.Message[]>transmission.messages ){
				let requestId = message.requestId;
				if( super.processCommonMessage(message, requestId) )
					continue;
				if( message.nodeValues )
					this.nodeValues( message.nodeValues );
				else if( message.subscriptionAck )
					this.subscriptionAck( requestId, message.subscriptionAck );
				else if( message.unsubscribeAck )
					this.onUnsubscriptionResult( requestId, message.unsubscribeAck );
				else if( message.histSubscribeAck )
					this.#histAck( requestId, message.histSubscribeAck );
				else if( message.histSnapshot )
					this.#histSnapshot( requestId, message.histSnapshot );
				else if( message.histRecords )
					this.#histRecords( requestId, message.histRecords );
				else if( message.oeeSubscribeAck )
					this.#oeeStatus( requestId, message.oeeSubscribeAck.status );
				else if( message.oeeStatus )
					this.#oeeStatus( requestId, message.oeeStatus );
				else if( message.flowSubscribeAck )
					this.#flowAck( requestId, message.flowSubscribeAck );
				else if( message.flowActivity )
					this.#flowActivity( requestId, message.flowActivity );
				else if( message.monitoredItemModified )
					this.#itemModified( message.monitoredItemModified );
				else if( message.eventValues )
					this.#eventValues( message.eventValues );
				else if( message.eventsRestored )
					this.#eventsRestored( message.eventsRestored );
				else if( message.exception ){
					const e = message.exception;
					if( !this.processError( e, requestId ) && !this.#hist.exception( requestId, e ) && !this.#oee.exception( requestId, e ) && !this.#flows.exception( requestId, e ) )//a live subscription's id has no callback:  its exception ends it
						throw e;
				}
				else
					throw new Error( `unknown message:  ${JSON.stringify( message )}` );
			}
		}
		catch( e ){
			if( typeof e=="string" )
				console.error( e );
			else
				console.error( e );
		}
	}
	//protobufjs exposed a virtual `Identifier` getter naming the set oneof field; ts-proto emits the fields as plain
	//optionals, so test for undefined rather than truthiness - id 0 and "" are legitimate values, not absence.
	private static toIdentifier( proto:Common.NodeId ):NodeIdentifier|undefined{
		return proto.numeric!=undefined ? proto.numeric
			: proto.string!=undefined ? proto.string
			: proto.byteString!=undefined ? proto.byteString
			: proto.guid!=undefined ? Gateway.toGuid( proto.guid ) : undefined;
	}
	//The id goes in WITH the namespace.  Both of these built the node from its namespace alone and assigned the id after, and
	//a NodeId with no identifier is what the constructor reports - so every subscription push (one a second, per node) logged
	//"NodeId - unrecognized json" to the console for a node that was fine.  A proto with no identifier still says so.
	private static toNode( proto:Common.NodeId ):NodeId{
		return new NodeId( {ns: proto.namespaceIndex, id: Gateway.toIdentifier(proto)} );
	}
	private static toExpanded( proto:Common.ExpandedNodeId ):ExNodeId{
		return new ExNodeId( {ns: proto.node!.namespaceIndex, id: Gateway.toIdentifier(proto.node!), nsu: proto.namespaceUri!, serverIndex: proto.serverIndex!} );
	}

	private static toProto( nodes:NodeId[] ):Common.NodeId[]{
		let protoNodes = [];
		for( const node of nodes ){
			//Subscribe/Unsubscribe.nodes are plain Proto.NodeId — the previous ExpandedNodeId{node:…} wrapper encoded as an EMPTY node (fields read off the wrapper), so every subscribe failed with BadNodeIdUnknown
			let proto = Common.NodeId.create();//ts-proto codec object, not a constructor
			proto.namespaceIndex = node.ns;
			if( typeof node.id === "number" )
				proto.numeric = node.id;
			else if( typeof node.id === "string" )
				proto.string = node.id;
			else if( node.id instanceof Guid )
				proto.guid = node.id.value;
			else if( node.id instanceof Uint8Array )
				proto.byteString = node.id;
			protoNodes.push( proto );
		}
		return protoNodes;
	}

	//the parameters by position, as the gateway reads them:  each as the model holds it - the shape is the proto's - with an unset
	//filter left out, and a filter's trigger left out for the server's default
	private static toProtoParameters( parameters:WatchParameters[] ):FromClient.MonitoringParameters[]{
		return parameters.map( p=>{
			const y:FromClient.MonitoringParameters = { samplingInterval: p.samplingInterval, queueSize: p.queueSize, discardOldest: p.discardOldest };
			if( p.filter )
				y.filter = { trigger: p.filter.trigger, deadbandType: p.filter.deadbandType, deadbandValue: p.filter.deadbandValue };
			return y;
		} );
	}
	//A node by id as a watch row describes it (spec *Watch list*):  its class, name and page path, a Variable with the columns the children
	//table reads - its data type, the enumeration resolved, and the value - none for a node the connection does not have.
	async nodeById( opcId:CnnctnSlug, id:NodeId ):Promise<{node:UaNode; path:string|null}|undefined>{
		const json = await super.querySingle<any>( `node( opc: $opc, id: $id ){ ${nodeColumns} path ... on Variable{ ${variableColumns} } }`, {opc: opcId, id: id.toJson()} );
		if( json==null || json.nodeClass==undefined )
			return undefined;
		const node = UaNode.fromJson( json );
		if( !node )
			return undefined;
		if( node instanceof Variable )
			await this.resolveEnum( opcId, node );
		return { node, path: typeof json.path=='string' ? json.path : null };
	}

	//Fetches the names of the codes seen so far.  Public:  a status that arrives on the socket has no REST call behind it to
	//bring its name, so the table asks.  One request at a time - a fault holds its code on every push, and each of those
	//would otherwise re-request a name that is already on its way.  Never rejects:  most callers don't await it, and a name
	//is a nicety - the screen falls back to the severity and the code.
	updateErrorCodes():Promise<void>{
		return this.#errorCodes ??= this.#fetchErrorCodes().finally( ()=>this.#errorCodes = undefined );
	}
	#errorCodes:Promise<void>|undefined;
	async #fetchErrorCodes():Promise<void>{
		const asked = new Set<StatusCode>();//a code the server has no row for stays pending, and must not be asked for in a loop
		for( let scs = OpcError.emptyMessages(); scs.length; scs = OpcError.emptyMessages().filter(sc=>!asked.has(sc)) ){//round again for a code that turned up while the request was out - its caller was handed this same promise
			scs.forEach( sc=>asked.add(sc) );
			try{
				const json = await this.get( `ErrorCodes?scs=${scs.join(',')}` ) as any;//this., not super.:  the same method, and one a spec can stand in for
				OpcError.setMessages( json["errorCodes"] );
			}
			catch( e ){
				return console.warn( `Could not fetch the status code names - ${errorText(e)}` );
			}
		}
	}
	async errorCodeText( sc:StatusCode ):Promise<string>{
		let text = OpcError.statusCodeText( sc );
		if( !text ){
			await this.updateErrorCodes();
			text = OpcError.statusCodeText( sc );
		}
		return `(${sc.toString(16)})${text}`;
	}

	//A node's children as the page's rows (clients spec *Address space*, #416):  what hangs under it, its hierarchical references
	//forward, every class kept - so a type node has a page like an object's, a Method row a Call, and a Variable lists its properties
	//and, a structured one, its member variables (HasComponent), which the search index reaches too (reviews-issue/416-address-space.md
	//#4).  The gateway browses `children` and reads each row's attributes.
	public async browseObjectsFolder( cnnctn:CnnctnSlug, parent:UaNode, snapshot:boolean ):Promise<UaNode[]>{
		const vars = { opc: cnnctn, id: parent.nodeId.toJson() };
		const ql = `node(opc:$opc, id:$id){children{${nodeColumns} ... on Variable{${variableColumns}} }}`;
		const children = (await this.query<any>( ql, vars ))["node"]["children"] ?? [];
		const y = new Array<UaNode>();
		for( const ref of children ){
			const child = UaNode.fromJson( ref, parent );
			if( !child ){
				console.error( `browseObjectsFolder - unhandled nodeClass ${ref.nodeClass} for '${ref.name}'` );//was `debugger;` — froze the app whenever a debugger (DevTools/automation) was attached
				continue;
			}
			if( child instanceof Variable )
				await this.resolveEnum( cnnctn, child );
			y.push( child );
		}
		this.store.setNodes( this.slug, cnnctn, parent, y );
		await this.updateErrorCodes();//awaited:  the rows are plain objects, so a name that lands after the first paint repaints nothing
		return y;
	}
	//a node's references in both directions (clients spec *Address space*, #416), each with its type and the target's type definition
	//named from the gateway's per-connection DisplayName cache, and whether there were more than it read:  the References tab
	async references( opcId:CnnctnSlug, node:NodeId ):Promise<References>{
		const y = (await this.query<any>( referencesQuery, {opc: opcId, id: node.toJson()} ))["node"];
		return { rows: (<any[]>(y?.["references"] ?? [])).map( r=>new Reference( r ) ), truncated: y?.["truncated"]===true };
	}
	//a node's attributes (clients spec *Attributes*, #417):  those of its class in one read, each with its status where the server refused
	//it, the Value as the DataValue with both timestamps - the Attributes tab's rows.  The names of the statuses are fetched before the rows
	//are handed over, so they paint named.
	async attributes( opcId:CnnctnSlug, node:UaNode ):Promise<Attribute[]>{
		const defs = attributesOf( node.nodeClass );
		const json = await super.querySingle<any>( `node( opc: $opc, id: $id ){ ${defs.map( d=>d.key ).join( ' ' )} }`, {opc: opcId, id: node.nodeId.toJson()} );
		const rows = defs.map( d=>new Attribute( d, json?.[d.key] ) );
		await this.updateErrorCodes();
		return rows;
	}
	//updateNode( opc, id, attributes ):  the attributes given, written in one Write, each typed by the gateway - a bare string keeps a
	//LocalizedText's locale - the server's first refusal the error;  `columns` are read back and answered
	async updateNode( opcId:CnnctnSlug, id:NodeId, attributes:Record<string,unknown>, columns:string[] ):Promise<any>{
		const q = `updateNode( opc: $opc, id: $id, attributes: $attributes ){ ${columns.join( ' ' )} }`;
		const data:any = await super.postQL<any>( q, {opc: opcId, id: id.toJson(), attributes} );
		this.updateErrorCodes();
		return data?.["updateNode"] ?? data;
	}
	//read and write answer with the Reading - toValue() alone dropped the quality, so a refresh or a write's echo quietly turned an Uncertain row Good
	async read( opcId:CnnctnSlug, n:NodeId ):Promise<Reading>{
		//`id` has to be an OBJECT argument: NodeId::ParseQL (libs/opc/shared/src/uatypes/NodeId.cpp) reads FindPtr<jvalue>("id")
		//and accepts only an object or an array of them, so the flat `ns:…,i:…` qlArgs() form matched nothing, the server
		//answered {"node":{}}, and read() returned undefined for every node - silently blanking the cell on a failed
		//write's restore (NodeChildren.#write).  write() already uses $id;  this is the same shape via variables, which also
		//avoids hand-escaping the literal.
		const v = await super.querySingle<{value:any}>( `node( opc: $opc, id: $id ){value}`, {opc: opcId, id: n.toJson()} );
		return toReading( v["value"] );
	}
	//A Variable's DataType of the server's own as the Enum its row's select offers the values of - a browsed row, and a node page's own
	//Variable however the page was reached (reviews-issue/416-address-space.md #10).  Once:  an Enum already is one.  A type that is no
	//enumeration, or can't be read, stays the NodeId it is.
	async resolveEnum( cnnctn:CnnctnSlug, v:Variable ):Promise<void>{
		if( !v.customDataType || "enumValues" in v.customDataType )
			return;
		try{
			v.customDataType = await this.enumType( cnnctn, v.customDataType );
		}
		catch( e:unknown ){
			console.log( errorMessage(e) );
		}
	}
	//an enumeration of the server's own:  its name and values, read from its DataType node once per connection (EnumTypeCache)
	async enumType( opcId:CnnctnSlug, id:NodeId ):Promise<Enum>{
		return new Enum( id, await super.querySingle<Type>( `__type( opc: ${StringUtils.qlString(opcId)}, ${id.qlArgs()}){ name enumValues{id name description}}` ) );
	}
	//a method's arguments, read from its InputArguments and OutputArguments once per method and kept with the gateway's connection
	//(MethodArgumentCache):  what the call dialog is built from, with the values of each enumeration of the server's own - without
	//them, its editor is the number it is sent as
	async methodArguments( opcId:CnnctnSlug, method:NodeId ):Promise<MethodArguments>{
		const columns = "name dataType baseDataType valueRank description";
		const json = await super.querySingle<any>( `method( opc: $opc, id: $id ){ name inputArguments{ ${columns} } outputArguments{ ${columns} } }`, {opc: opcId, id: method.toJson()} );
		const y = new MethodArguments( json ?? {} );
		await Promise.all( [...y.inputs, ...y.outputs].filter( a=>a.isEnumeration ).map( a=>this.enumType( opcId, a.customDataType! ).then(
			e=>{ a.enum = e; },
			e=>console.warn( `No values for ${a.name}'s ${a.customDataType!.uaString()} - ${errorMessage( e )}` )
		) ) );
		return y;
	}
	//call( opc, object, method, args ) - a system mutation (clients spec *Methods*):  the arguments typed at the gateway from the
	//method's InputArguments, the rights the server's under this session.  The server's answer whatever its status - a refused
	//call is an answer, with a status per argument - so only a failure before the call throws.
	async call( opcId:CnnctnSlug, object:NodeId, method:NodeId, args:Value[] ):Promise<CallResult>{
		const q = `call( opc: $opc, object: $object, method: $method, args: $args ){ statusCode inputArgumentResults outputArguments }`;
		const vars = { opc: opcId, object: object.toJson(), method: method.toJson(), args: args.map( a=>valueJson( a ) ) };
		const data:any = await super.postQL<any>( q, vars );
		return toCallResult( data?.["call"] ?? data );//keyed by command name, as write()'s is;  the caller asks for the codes' names
	}
	//refreshConditions( opc, node ) - a system mutation (clients spec *Alarms and conditions*, #426):  ConditionRefresh called with this
	//connection's own subscription, so every retained condition replays its last event to the events items on it - the Alarms view's on
	//`node` among them, which the gateway requires this client to hold.  The server's status, whatever it is;  a refusal before the
	//call - no events subscription on the node - throws.
	async refreshConditions( opcId:CnnctnSlug, node:NodeId ):Promise<StatusCode>{
		const data:any = await super.postQL<any>( `refreshConditions( opc: $opc, node: $node ){ statusCode }`, {opc: opcId, node: node.toJson()} );
		return Number( ( data?.["refreshConditions"] ?? data )?.statusCode ?? 0 );
	}
	//updateVariable( opc, id, value, indexRange ):  the value typed at the gateway toward the node's DataType (Value::Set), and with
	//`indexRange`, Part 4's "2:4", the array's slice that the value fills (clients spec *Values and writes*);  the answer is the value
	//read back whole
	async write( opcId:CnnctnSlug, n:NodeId, v:Value, indexRange?:string ):Promise<Reading>{
		const q = `updateVariable( opc: $opc, id: $id, value: $value${indexRange ? ", indexRange: $indexRange" : ""} ){ value }`;
		const vars = { opc: opcId, id: n.toJson(), value: valueJson(v), ...(indexRange ? {indexRange} : {}) };
		const data:any = await super.postQL<any>( q, vars );
		this.updateErrorCodes();
		//unwrap first, toValue last - mirroring read().  postQL returns the `data` object and the server keys a mutation payload by command name (QLAwait: `result[commandName]`, skipped only for `raw`, which this never requests), so toValue used to run on the wrapper and `["value"]` off its result was always undefined - blanking the cell.  `?? data` keeps the raw/unkeyed shape working too.
		return toReading( (data?.["updateVariable"] ?? data)?.["value"] );
	}

	private onUnsubscriptionResult( requestId:number, result:FromServer.UnsubscribeAck ){
		result.failures?.forEach( (node)=>console.log(`unsubscribe failed for:  ${JSON.stringify(node)}`) );
		const c = this._callbacks.get( requestId );
		if( c ){
			this._callbacks.delete( requestId );//settled requests must be removed or the map grows for the socket's lifetime
			c.resolve( null );
		}
	}

	private subscriptionAck( requestId:number, ack:FromServer.SubscriptionAck ){
		const c = this._callbacks.get( requestId );
		if( c ){
			this._callbacks.delete( requestId );
			c.resolve( ack.results );
		}
	}

	//A failed subscribe costs the caller only the nodes it asked for.  Two ways it used to cost more:  the per-node failure
	//path `delete`d the whole per-node-key entry, taking every OTHER owner's registration with it - the server kept pushing
	//and nodeValues' `opcSubscriptions.get(node.key)?.forEach` silently no-oped - and the catch called clearOwner, which
	//unsubscribed the owner's already-live nodes server-side and errored the shared Subject, ending subscriptions that had
	//nothing to do with the request.  Now only this owner's registration for the FAILED nodes goes, and the failure is
	//reported the way the server reports a bad reading: an OpcError value on the owner's stream, which stays open.
	//The parameters, one per node at its position, are what the row asks (spec *Watch list*):  none is the gateway's defaults.  The ack's
	//revised values - what the item runs at, the strictest of every listener's asks - reach the owner's stream as a `revised` result per
	//node, where the pages that watch nothing but values ignore them.  `held`:  the nodes the owner had up before this call.
	private async _subscribe( opcId:OpcId, nodes:NodeId[], owner:Owner, held:ReadonlySet<NodeKey>=new Set() ):Promise<void>{
		const opcSubscriptions = this.getOpcSubscriptions( opcId );
		const askOf = ( node:NodeId )=>opcSubscriptions.get( node.key )?.get( owner );//none once unsubscribed, which may have crossed the ack
		const asks = nodes.map( node=>askOf( node )! );
		asks.forEach( ask=>ask.sent = true );
		const parameters = asks.some( ask=>ask.parameters ) ? asks.map( ask=>ask.parameters ?? {} ) : [];
		const request:FromClient.Subscribe = { nodes:Gateway.toProto(nodes), opcId:opcId, parameters: Gateway.toProtoParameters( parameters ) };
		const failed = new Array<{node:NodeId, sc:StatusCode, why?:string}>();
		const revised = new Array<{node:NodeId, revised:Revised}>();
		try{
			const y = await this.sendPromise<FromServer.MonitoredItemCreateResult[]>( {"subscribe":request}, `subscribe opcId: ${opcId}, nodeCount: ${nodes.length}` );
			//Matched on the node each result names:  the gateway answers in NodeId order, never the request's, so blaming results[i]
			//on nodes[i] marked a healthy row Bad - locked, its pushes dropped - and left the node that failed ticked with nothing
			//said (reviews/m3-closing.md #10).  A result naming no node (a gateway older than the field) can be placed only when
			//there is one node to place it on;  otherwise nothing is blamed rather than the wrong row.
			const asked = new Map( nodes.map(node=>[node.key, node]) );
			const single = y.length==1 && nodes.length==1 ? nodes[0] : undefined;
			for( const result of y ){
				const node = result.node ? asked.get( Gateway.toNode(result.node).key ) : single;
				if( !result.statusCode ){
					if( node )
						revised.push( {node, revised: {samplingInterval: result.revisedSamplingInterval, queueSize: result.revisedQueueSize, sc: 0}} );
					continue;
				}
				if( node )
					failed.push( {node, sc: result.statusCode} );
				else
					console.warn( `subscribe opcId: ${opcId} - a failed result (${result.statusCode.toString(16)}) ${result.node ? `names a node that was not asked for: ${JSON.stringify(result.node)}` : "names no node"} - left unplaced.` );
			}
		}
		catch( e:unknown ){
			console.error( `subscribe failed - ${errorText(e)}` );
			const failure = failureOf( e );
			const later = notYet( e );
			//No item was created or changed:  a node this call registered isn't subscribed - the owner's others still are - and one the
			//owner held runs on as it was, so it keeps its registration and hears the failure as a `revised` result (419-watch #4)
			for( const node of nodes ){
				const ask = askOf( node );
				if( !ask?.sent )
					continue;//lost with the socket, which #dropped has said and asks again for
				if( ask.down && later )//one of before a drop, and the gateway is back but not its server, or its session there
					this.#down( ask, later, dropped=>this.#ownerSubscriptions.get( owner )?.next( {opcId, node, dropped} ) );
				else if( held.has( node.key ) )
					revised.push( {node, revised: failure} );
				else
					failed.push( {node, ...failure} );
			}
		}
		const subject = this.#ownerSubscriptions.get( owner );
		for( const {node, revised: r} of revised ){
			const ask = askOf( node );
			if( !ask )
				continue;
			if( !r.sc )
				ask.down = undefined;
			subject?.next( {opcId, node, revised: r} );
		}
		if( !failed.length )
			return;
		for( const {node, sc, why} of failed ){
			this.clearOwnerNode( opcSubscriptions, node.key, owner );//drops the key only when no owner is left on it
			const e = new OpcError( sc, "Subscribe", new Error().stack!, why );
			console.log( `Subscription failed for '${node}' - ${e}` );
			subject?.next( {opcId, node, value: e, sc} );
		}
		this.clearUnusedNodes();//nothing was subscribed server-side, so there is nothing to unsubscribe - only the bookkeeping
	}

	#ownerSubscriptions = new Map<Owner,Subject<SubscriptionResult>>();
	#subscriptions = new Map<OpcId,Map<NodeKey, Map<Owner,ValueAsk>>>();
	private getOpcSubscriptions( opcId:OpcId ):Map<NodeKey, Map<Owner,ValueAsk>>{ return this.#subscriptions.get( opcId ) ?? this.#subscriptions.set( opcId, new Map() ).get( opcId )!; }
	#nodes = new Map<NodeKey, NodeId>();
	private clearUnusedNodes(){
		this.#nodes.forEach( (_, key)=>{
			const keys = [...this.#subscriptions.entries()].filter( ({1:value})=>value.has(key) ).map( ([key])=>key );
			if( !keys.length )
				this.#nodes.delete(key);
		});
	}
	//`parameters` one per node (spec *Watch list*), none the gateway's defaults.  A node this owner already asked for is asked again -
	//with other parameters, that is how a listener changes what it asks - and the ack's revised values follow on the stream.
	public addToSubscription( opcId:OpcId, nodes:NodeId[], owner:Owner, parameters?:WatchParameters[] ){
		const opcSubscriptions = this.getOpcSubscriptions( opcId );
		const held = new Set<NodeKey>();
		nodes.forEach( ( node, i )=>{
			const owners = opcSubscriptions.get( node.key ) ?? opcSubscriptions.set( node.key, new Map() ).get( node.key )!;
			const down = owners.get( owner )?.down;
			if( owners.has( owner ) && !down )
				held.add( node.key );
			owners.set( owner, {parameters: parameters?.[i], sent: false, down} );
			this.#nodes.set( node.key, node );
		} );
		if( !this.#ownerSubscriptions.has(owner) )
			this.#ownerSubscriptions.set( owner, new Subject<SubscriptionResult>() );
		this._subscribe( opcId, nodes, owner, held );
	}
	//An owner's stream:  the readings of every node it asks for, on any connection - addToSubscription adds a connection's nodes
	//to it - and the `revised` results of the ack and of a MonitoredItemModified push.  A drop of the socket is a `dropped` result a
	//node, once an outage:  each is asked for again with its parameters, histRetryDelay later and until the gateway is back, and its
	//`revised` and its reading follow.  Ended by the last observer leaving, which unsubscribes the owner's every node.
	subscribe( opcId:OpcId, nodes:NodeId[], owner:Owner, parameters?:WatchParameters[] ):Observable<SubscriptionResult>{
		this.addToSubscription( opcId, nodes, owner, parameters );
		let subject = this.#ownerSubscriptions.get( owner )!;
		return subject.pipe(
			finalize(() => {//https://stackoverflow.com/questions/62579473/detect-when-a-subject-has-no-more-subscriptions
				if( !subject.observers.length ) {
					this.clearOwner( owner );
				}
			}));
	}

	//The value and event subscriptions' part in a drop, LiveSubscriptions' for the two that a request's ack answers:  each says it
	//went, once an outage, and is asked for again histRetryDelay later, and after each drop or answer of not yet.
	#dropped():void{
		for( const [opcId, opcSubscriptions] of [...this.#subscriptions] ){
			for( const [key, owners] of [...opcSubscriptions] ){
				const node = this.#nodes.get( key )!;
				for( const [owner, ask] of [...owners] )
					this.#down( ask, Gateway.connectionLost, dropped=>this.#ownerSubscriptions.get( owner )?.next( {opcId, node, dropped} ) );
			}
		}
		for( const live of [...this.#events.values()] ){
			live.acked = false;
			this.#down( live, Gateway.connectionLost, dropped=>live.subscriber.next( {opcId: live.opcId, node: live.node, fields: [], dropped} ) );
		}
	}
	//no longer asked of the gateway, `why` said where it wasn't already, and to be asked again
	#down( ask:SocketAsk, why:string, say:( why:string )=>void ):void{
		ask.sent = false;
		this.#retry ??= setTimeout( ()=>{ this.#retry = undefined; this.#askAgain(); }, Gateway.histRetryDelay );
		if( ask.down!=why ){
			ask.down = why;
			say( why );
		}
	}
	#askAgain():void{
		for( const [opcId, opcSubscriptions] of [...this.#subscriptions] ){
			const unsent = new Map<Owner,NodeId[]>();
			for( const [key, owners] of opcSubscriptions ){
				for( const [owner, ask] of owners ){
					if( !ask.sent )
						unsent.set( owner, [...(unsent.get( owner ) ?? []), this.#nodes.get( key )!] );
				}
			}
			for( const [owner, nodes] of unsent )
				this._subscribe( opcId, nodes, owner );
		}
		for( const [owner, live] of [...this.#events] ){
			if( !live.sent )
				this.#sendEvents( live, owner );
		}
	}
	#retry:ReturnType<typeof setTimeout>|undefined;
	static readonly connectionLost = "Connection to the gateway lost.  The subscription resumes once it is back.";

	//A historian subscription (spec *Subscriptions*):  HistSubscribe on this socket, its lifecycle LiveSubscriptions' - so a page
	//or push already on the wire, and the ack the gateway still sends for one unsubscribed while registering, find no
	//subscription and are dropped (historian-live-trend #10).  The stream delivers the ack, the snapshot's pages, then the records
	//as the historian stores them, each record's node by its slot in `args.nodes`, which the ack's statuses follow too.  A dropped
	//socket drops the subscription on the gateway, so after `dropped` this subscribes again from where its nodes' records
	//delivered leave off (histResumeTime) - the snapshot then fills the outage, and each node's bound is a value the caller holds -
	//and the ack and pages follow on the stream, for the caller to merge.  An edit made meanwhile to a record before that isn't
	//delivered:  a modification is pushed, and the snapshot is records.  An exception under the id ends it:  the gateway's NotFound
	//for a group removed, ServiceUnavailable for a historian stopped, or a refusal of the HistSubscribe itself.
	histSubscribe( args:HistSubscribeArgs ):Observable<HistEvent>{
		return new Observable<HistEvent>( subscriber=>this.#hist.open( {args, subscriber, requestId: 0, down: false, latest: new Map()} ) );
	}
	#hist = new LiveSubscriptions<HistLive,HistEvent>( ()=>this.getRequestId(),
		( live, requestId, again )=>{
			const from = again ? histResumeTime( live.latest.values() ) ?? live.args.from : live.args.from;
			const request:FromClient.HistSubscribe = { group: live.args.group, nodes: live.args.nodes.map( n=>Gateway.toExProto(n) ), fromTime: from };
			this.sendWithId( {histSubscribe: request}, requestId, `histSubscribe group: ${live.args.group}, nodeCount: ${live.args.nodes.length}, from: ${from?.toISOString() ?? "now"}` );
		},
		subscription=>this.sendPromise<void>( {histUnsubscribe: <FromClient.HistUnsubscribe>{subscription}}, `histUnsubscribe ${subscription}` ).catch( e=>console.warn( `histUnsubscribe ${subscription} - ${errorText(e)}` ) ) );
	#histAck( requestId:number, ack:FromServer.HistSubscribeAck ){
		this.#hist.acked( requestId )?.subscriber.next( {kind: 'ack', statuses: ack.statuses.map( sc=>sc>>>0 )} );
	}
	#histSnapshot( requestId:number, page:FromServer.HistSnapshot ){
		const live = this.#hist.find( requestId );
		if( live )
			live.subscriber.next( {kind: 'snapshot', values: this.#histValues( live, page.values ), more: page.more} );
	}
	#histRecords( requestId:number, records:FromServer.HistRecords ){
		const live = this.#hist.find( requestId );
		if( !live )
			return;
		const modifications:HistPushedModification[] = [];
		for( const m of records.modifications ){
			const modification = Gateway.toHistModification( m, live.args.nodes );
			if( modification )
				modifications.push( modification );
		}
		live.subscriber.next( {kind: 'records', values: this.#histValues( live, records.values ), modifications} );
	}
	//the values as the model holds them, and each slot's latest source time kept:  where a resubscribe starts from.  A bound of
	//Bad_BoundNotFound, the snapshot's stand-in at fromTime for a node with no record before, is no value:  merged, it drew a
	//flagged gap and listed a row for a node that is only new (historian-live-trend #6).
	#histValues( live:HistLive, protos:FromServer.HistValue[] ):HistValue[]{
		const values:HistValue[] = [];
		for( const proto of protos ){
			const v = Gateway.toHistValue( proto, live.args.nodes );
			if( !v || (v.bound && isBoundNotFound(v.status)) )
				continue;
			values.push( v );
			const held = live.latest.get( proto.node );
			if( v.source && (!held || v.source>held) )
				live.latest.set( proto.node, v.source );
		}
		return values;
	}
	static readonly histRetryDelay = 5_000;//ms after a drop before subscribing again, and between tries while the gateway is down
	//a record of a subscription, its node by slot (spec *Subscriptions*);  one naming a slot the subscribe didn't is dropped
	private static toHistValue( proto:FromServer.HistValue, nodes:NodeId[] ):HistValue|undefined{
		const node = nodes[proto.node];
		if( !node )
			return void console.warn( `A historian record names slot ${proto.node} of ${nodes.length} nodes.` );
		return { node, source: proto.source ?? proto.server ?? null, server: proto.server ?? null, status: proto.sc>>>0, value: proto.value ? Gateway.toValue( proto.value ) : undefined, bound: proto.bound, heartbeat: proto.heartbeat };
	}
	private static toHistModification( proto:FromServer.HistModification, nodes:NodeId[] ):HistPushedModification|undefined{
		const node = nodes[proto.node], kind = Gateway.histPushKinds[proto.type];
		if( !node || !kind || !proto.target )
			return void console.warn( `A historian modification names slot ${proto.node} of ${nodes.length} nodes, type ${proto.type}${proto.target ? "" : ", and no target"}.` );
		const value = proto.value ? Gateway.toHistValue( proto.value, nodes ) : undefined;
		return { node, target: proto.target, kind, value, time: proto.time ?? null, user: proto.user };
	}
	private static readonly histPushKinds:Record<number,HistPushKind> = { 1: 'insert', 2: 'replace', 3: 'update', 4: 'delete' };//Part 11's HistoryUpdateType
	//HistSubscribe.nodes are ExpandedNodeIds, as a read names them:  the server's index, as the page holds the node
	private static toExProto( node:NodeId ):Common.ExpandedNodeId{
		return { node: Gateway.toProto( [node] )[0], namespaceUri: "", serverIndex: 0 };
	}

	//A machine's live OEE (oee spec *Live*, #406):  OeeSubscribe on this socket, its lifecycle LiveSubscriptions' as the
	//historian's is.  The stream delivers the status of the ack, then each the gateway pushes:  at once on a state change, and
	//every /gateway/oee/live at most while anything else of it changes.  After `dropped` the ack's status follows the subscribe
	//again.  An exception under the id ends it:  the machine deleted or purged, OEE stopping, or a refusal of the subscribe itself.
	oeeSubscribe( machine:number ):Observable<OeeLiveEvent>{
		return new Observable<OeeLiveEvent>( subscriber=>this.#oee.open( {machine, line: 0, subscriber, requestId: 0, down: false} ) );
	}
	//A line's (#409):  its machines' counts in the state's place, its shift by its own calendar and its machines' figures over
	//it, pushed when a machine it reaches changes state or closes an interval.  It ends when the line is deleted or purged.
	oeeSubscribeLine( line:number ):Observable<OeeLiveEvent>{
		return new Observable<OeeLiveEvent>( subscriber=>this.#oee.open( {machine: 0, line, subscriber, requestId: 0, down: false} ) );
	}
	#oee = new LiveSubscriptions<OeeLive,OeeLiveEvent>( ()=>this.getRequestId(),
		( live, requestId )=>this.sendWithId( {oeeSubscribe: <FromClient.OeeSubscribe>{machine: live.machine, line: live.line}}, requestId, live.line ? `oeeSubscribe line: ${live.line}` : `oeeSubscribe machine: ${live.machine}` ),
		subscription=>this.sendPromise<void>( {oeeUnsubscribe: <FromClient.OeeUnsubscribe>{subscription}}, `oeeUnsubscribe ${subscription}` ).catch( e=>console.warn( `oeeUnsubscribe ${subscription} - ${errorText(e)}` ) ) );
	//the ack's and each pushed:  one for an ended subscription, already on the wire, finds none
	#oeeStatus( requestId:number, status:FromServer.OeeStatus|undefined ){
		this.#oee.acked( requestId )?.subscriber.next( {kind: 'status', status: toOeeLiveStatus( status )} );
	}

	//A flow's live activity (flows spec *Live*, #456):  FlowSubscribe on this socket, its lifecycle LiveSubscriptions' as OEE's is.
	//The stream delivers the ack, the running version with each node's status and figures since the flow started, again for
	//each run a deploy or a restart puts in its place, then each FlowActivity the gateway pushes, every /gateway/flows/live at
	//most while anything changed:  the nodes' figures since the push before, the wires with a count and their first message,
	//and with `hops` the trace's records since, for the debug panel.  After `dropped` the ack follows the subscribe again.  An
	//exception under the id ends it:  the flow stopped, purged or refused at a re-check, the flows stopping, or a refusal of the
	//subscribe itself - a flow that is not running is refused with its fault.
	flowSubscribe( flow:number, hops=false ):Observable<FlowLiveEvent>{
		return new Observable<FlowLiveEvent>( subscriber=>this.#flows.open( {flow, hops, subscriber, requestId: 0, down: false} ) );
	}
	#flows = new LiveSubscriptions<FlowLive,FlowLiveEvent>( ()=>this.getRequestId(),
		( live, requestId )=>this.sendWithId( {flowSubscribe: <FromClient.FlowSubscribe>{flow: live.flow, hops: live.hops}}, requestId, `flowSubscribe flow: ${live.flow}${live.hops ? ', hops' : ''}` ),
		subscription=>this.sendPromise<void>( {flowUnsubscribe: <FromClient.FlowUnsubscribe>{subscription}}, `flowUnsubscribe ${subscription}` ).catch( e=>console.warn( `flowUnsubscribe ${subscription} - ${errorText(e)}` ) ) );
	#flowAck( requestId:number, ack:FromServer.FlowSubscribeAck ){
		this.#flows.acked( requestId )?.subscriber.next( {kind: 'ack', version: ack.version, nodes: ack.nodes.map( toFlowLiveNode )} );
	}
	#flowActivity( requestId:number, activity:FromServer.FlowActivity ){
		this.#flows.find( requestId )?.subscriber.next( {kind: 'activity', activity: toFlowLiveActivity( activity )} );
	}

	private static toGuid( proto:Uint8Array ):Guid{ let guid = new Guid(); guid.value = proto; return guid; }
	private static toValue( proto:Common.Value ):Value{
		//protobufjs exposed a virtual `of` getter naming the set oneof field; ts-proto emits plain optionals, so each arm
		//tests for undefined rather than truthiness - false, 0 and "" are values, not absence.
		if( proto.boolean!=undefined )      return proto.boolean;
		if( proto.byte!=undefined )         return proto.byte;
		if( proto.byteString!=undefined )   return proto.byteString;
		if( proto.date!=undefined )         return ProtoUtils.fromDate( proto.date )!;//ts-proto decodes google.protobuf.Timestamp to a Date; normalise to the {seconds,nanos} shape the rest of the Value pipeline (GraphQL JSON) uses, so there is one representation
		if( proto.doubleValue!=undefined )  return proto.doubleValue;
		if( proto.duration!=undefined )     return <Duration>proto.duration;
		if( proto.expandedNode!=undefined ) return Gateway.toExpanded( proto.expandedNode );
		if( proto.floatValue!=undefined )   return shortestFloat( proto.floatValue );
		if( proto.guid!=undefined )         return Gateway.toGuid( proto.guid );
		if( proto.int16!=undefined )        return proto.int16;
		if( proto.int32!=undefined )        return proto.int32;
		if( proto.int64!=undefined )        return proto.int64;
		if( proto.node!=undefined )         return Gateway.toNode( proto.node );
		if( proto.sbyte!=undefined )        return proto.sbyte;
		if( proto.statusCode!=undefined )   return proto.statusCode;
		if( proto.stringValue!=undefined )  return proto.stringValue;
		if( proto.uint16!=undefined )       return proto.uint16;
		if( proto.uint32!=undefined )       return proto.uint32;
		if( proto.uint64!=undefined )       return proto.uint64;
		if( proto.xmlElement!=undefined )   return proto.xmlElement;
		if( proto.localizedText!=undefined ) return proto.localizedText.text ?? "";//the text alone, as REST gives it
		if( proto.qualifiedName!=undefined ){ const q = proto.qualifiedName; return <Structure>{ ns: q.namespaceIndex ?? 0, name: q.name ?? "" }; }//{ns, name}, as REST gives it (jsonShape):  the text `ns:name` read an ns-0 `12:00` as namespace 12 (reviews-issue/423-clients-writes.md #10)
		if( proto.extensionObject!=undefined ){
			const x = proto.extensionObject;
			return new ExtensionObject( Gateway.toNode(x.typeId ?? Common.NodeId.create()), x.binary ?? x.xml );
		}
		if( proto.array!=undefined )        return proto.array.values.map( v=>Gateway.toValue(v) );
		if( proto.structure!=undefined )    return Gateway.toStructure( proto.structure );
		return undefined!;
	}
	//a structure's members by name, nested where they are (clients spec *Structures*):  the shape the REST json gives, so the cells share a
	//renderer;  an absent optional member is null, as the json has it
	private static toStructure( proto:Common.Structure ):Structure{
		const y:Structure = {};
		for( const m of proto.members )
			y[m.name] = m.value ? Gateway.toValue( m.value ) : null;
		return y;
	}
	private nodeValues( nodeValues:FromServer.NodeValues ):void{
		let opcSubscriptions = this.#subscriptions.get( nodeValues.opcId! ); if( !opcSubscriptions ){ return console.error(`Could not find opc ${nodeValues.opcId}`);}
		const node = Gateway.toNode( nodeValues.node! );
		const sc = nodeValues.sc ?? 0;//proto3 omits 0/Good from the wire.
		//A Bad push still carries the reading the server holds.  Swapping it for an OpcError here destroyed it, and the table
		//bound the error into its editors;  sc says what the reading is worth.  No member = an empty Variant, undefined rather
		//than the empty array an empty array reading is.
		const value = nodeValues.value ? Gateway.toValue( nodeValues.value ) : undefined;
		//the timestamps as the server sent them - ts-proto decodes google.protobuf.Timestamp to a Date, and absent stays undefined
		[...opcSubscriptions.get( node.key )?.keys() ?? []].forEach( owner=>this.#ownerSubscriptions.get(owner)!.next({opcId:nodeValues.opcId!, node:node, value:value, sc:sc, source:nodeValues.source, server:nodeValues.server}) );
	};
	//A shared item's sampling or queue changed for another listener's join or leave, or the server refused the modify and the item
	//stands as it was (spec *Watch list*, Opc.FromServer.proto):  every owner of the node hears what it runs at, as a `revised` result.
	#itemModified( m:FromServer.MonitoredItemModified ):void{
		if( m.node && isBad( m.statusCode>>>0 ) )
			this.#eventItemRefused( m.opcId, Gateway.toNode( m.node ), m.statusCode>>>0 );
		const opcSubscriptions = this.#subscriptions.get( m.opcId );
		if( !opcSubscriptions || !m.node )
			return console.debug( `[Opc]MonitoredItemModified for ${m.opcId}, which nothing here watches:  ${JSON.stringify(m)}` );
		const node = Gateway.toNode( m.node );
		const revised:Revised = { samplingInterval: m.revisedSamplingInterval, queueSize: m.revisedQueueSize, sc: m.statusCode>>>0 };
		[...opcSubscriptions.get( node.key )?.keys() ?? []].forEach( owner=>this.#ownerSubscriptions.get(owner)?.next( {opcId: m.opcId, node, revised} ) );
	}

	//Forgets the owner's ask for the node:  whether the gateway is to be told, nobody else asking for it.  Not of one dropped with the
	//socket and not asked for since, which would open another just to say so.
	private clearOwnerNode( opcSubscriptions:Map<NodeKey, Map<Owner,ValueAsk>>, key:NodeKey, owner:Owner ):boolean{
		const owners = opcSubscriptions.get( key ), ask = owners?.get( owner );
		if( !ask )
			return false;
		owners!.delete( owner );
		if( owners!.size )
			return false;
		opcSubscriptions.delete( key );
		return ask.sent;
	}
	// remove all subscriptions for owner.
	private clearOwner( owner:Owner ){
		this.#ownerSubscriptions.delete( owner );
		let toDeleteKeys = new Map<OpcId,NodeKey[]>();
		for( const [opcId, opcSubscriptions] of this.#subscriptions.entries() ){
			for( const nodeKey of opcSubscriptions.keys() ){
				if( this.clearOwnerNode(opcSubscriptions, nodeKey, owner) )
				toDeleteKeys.has(opcId) ? toDeleteKeys.get(opcId)!.push(nodeKey) : toDeleteKeys.set( opcId, [nodeKey] );
			}
		}
		let toDeleteNodes = new Map<OpcId,NodeId[]>();
		for( const [opcId,keys] of toDeleteKeys ){
			let nodes = toDeleteNodes.set( opcId, [] ).get( opcId )!;
			keys.forEach( key=>nodes.push( this.#nodes.get(key)! ) );
		}
		if( toDeleteNodes.size ){
			for( const [opcId, nodes] of toDeleteNodes ){
				const request:FromClient.Unsubscribe = { nodes:Gateway.toProto(nodes), opcId:opcId };
				this.sendPromise<void>( {"unsubscribe": request}, `unsubscribe opcId: ${opcId}, nodeCount: ${nodes.length}` );
			}
		}
		this.clearUnusedNodes();
	}
	// Unsuscribe, but keep subscription open.
	async unsubscribe( opcId:string, nodes:NodeId[], owner:Owner ):Promise<void>{
		let opcSubscriptions = this.#subscriptions.get( opcId );
		if( !opcSubscriptions )
			return;//opc not tracked — nothing to unsubscribe
		let toDelete = new Array<NodeId>();
		for( const node of nodes ){
			if( this.clearOwnerNode( opcSubscriptions, node.key, owner ) )
				toDelete.push( node );
		}

		this.clearUnusedNodes();
		if( toDelete.length ){
			const request:FromClient.Unsubscribe = { nodes:Gateway.toProto(toDelete), opcId:opcId };
			return this.sendPromise<void>( {"unsubscribe": request}, `unsubscribe opcId: ${opcId}, nodeCount: ${toDelete.length}` );
		}
		else
			return Promise.resolve();
	}
	//An events subscription (clients spec *Events*, #424):  SubscribeEvents on `node`, an object or view whose EventNotifier has the
	//SubscribeToEvents bit, with the eight base fields and the browse paths `select` names, which the gateway merges into the node's one
	//item with every other listener's.  The stream says when the ack came, `acked`, since a refreshConditions wants the item up (the
	//Alarms view), and `restored` when a rebuild of the server's session put the item back, then delivers each event's fields in that
	//order.  It errors where the server refuses the item, with an OpcError - a node without the bit - or the gateway the request - a
	//field it cannot read.  A dropped socket, or a gateway that can't do it yet, says `dropped`, once for each reason, and the item is
	//asked for again as a value's is, the next `acked` saying it is back.  Ended by its observer leaving, which sends
	//UnsubscribeEvents unless another owner of this gateway still holds the node.  Subscribing the node again, under the same owner,
	//is how a tab changes its list:  the session keeps one list per node.
	subscribeEvents( opcId:OpcId, node:NodeId, select:string[], owner:Owner ):Observable<EventPush>{
		return new Observable<EventPush>( subscriber=>{
			const live:EventLive = { opcId, node, select, subscriber, sent: false };
			this.#events.set( owner, live );
			this.#sendEvents( live, owner );
			return ()=>{
				if( this.#events.get( owner )!==live )
					return;//ended by a refusal, or a later subscribe under the owner
				this.#events.delete( owner );
				if( live.acked && !this.#eventsHeld( opcId, node ) )
					this.#unsubscribeEvents( opcId, node );
			};
		} );
	}
	#eventsHeld( opcId:OpcId, node:NodeId ):boolean{ return [...this.#events.values()].some( l=>l.opcId==opcId && l.node.equals( node ) ); }
	#unsubscribeEvents( opcId:OpcId, node:NodeId ):void{
		const request:FromClient.UnsubscribeEvents = { opcId, node: Gateway.toProto( [node] )[0] };
		this.sendPromise<void>( {unsubscribeEvents: request}, `unsubscribeEvents opcId: ${opcId}, node: ${node.uaString()}` ).catch( e=>console.warn( `unsubscribeEvents ${node.uaString()} - ${errorText(e)}` ) );
	}
	async #sendEvents( live:EventLive, owner:Owner ):Promise<void>{
		live.sent = true;
		const request:FromClient.SubscribeEvents = { opcId: live.opcId, node: Gateway.toProto( [live.node] )[0], select: live.select };
		try{
			const results = await this.sendPromise<FromServer.MonitoredItemCreateResult[]>( {subscribeEvents: request}, `subscribeEvents opcId: ${live.opcId}, node: ${live.node.uaString()}, fields: ${live.select.length}` );
			const sc = results?.[0]?.statusCode ?? 0;
			if( this.#events.get( owner )!==live ){//left before the ack:  the item it made goes, unless another owner holds the node
				if( !sc && !this.#eventsHeld( live.opcId, live.node ) )
					this.#unsubscribeEvents( live.opcId, live.node );
				return;
			}
			if( sc ){
				this.#events.delete( owner );
				live.subscriber.error( new OpcError( sc, "SubscribeEvents", new Error().stack!, undefined ) );
				return;
			}
			live.acked = true;
			live.down = undefined;
			live.subscriber.next( {opcId: live.opcId, node: live.node, fields: [], acked: true} );//the item is up:  a refresh asked now reaches it
		}
		catch( e ){
			if( this.#events.get( owner )!==live || !live.sent )
				return;//left, or lost with the socket, which #dropped has said and asks again for
			const later = notYet( e );
			if( later )
				return this.#down( live, later, dropped=>live.subscriber.next( {opcId: live.opcId, node: live.node, fields: [], dropped} ) );
			this.#events.delete( owner );
			live.subscriber.error( e );
		}
	}
	//an event of a node's item:  to every owner of the node here, each its own list's fields - the gateway projects per session, and a
	//session holds one list per node, so every owner of the node sees the list the last subscribe asked
	#eventValues( e:FromServer.EventValues ):void{
		if( !e.node )
			return;
		const node = Gateway.toNode( e.node );
		const fields:EventFields = e.fields.map( f=>Gateway.toValue( f ) );//a Value with no member, a field the server left empty, is undefined
		let heard = false;
		for( const live of this.#events.values() ){
			if( live.opcId==e.opcId && live.node.equals( node ) && fields.length==baseEventFields.length+live.select.length ){//any other length is the list before a chip change's
				live.subscriber.next( {opcId: e.opcId, node, fields} );
				heard = true;
			}
		}
		if( !heard )
			console.debug( `[Opc]EventValues for ${e.opcId} ${node.uaString()}, which nothing here watches.` );
	}
	//A rebuild put this node's item back on a new subscription:  every owner of the node hears, since what the outage held is gone.
	#eventsRestored( e:FromServer.EventsRestored ):void{
		if( !e.node )
			return;
		const node = Gateway.toNode( e.node );
		for( const live of this.#events.values() ){
			if( live.opcId==e.opcId && live.node.equals( node ) )
				live.subscriber.next( {opcId: e.opcId, node, fields: [], restored: true} );
		}
	}
	//The server refused a filter this node's item was asked to change to:  the item runs on as it was, so the stream does too.
	#eventItemRefused( opcId:OpcId, node:NodeId, refused:StatusCode ):void{
		for( const live of this.#events.values() ){
			if( live.opcId==opcId && live.node.equals( node ) )
				live.subscriber.next( {opcId, node, fields: [], refused} );
		}
	}
	#events = new Map<Owner,EventLive>();
	//historyEvents( opc, node, start, end, select, limit, continuation ){ status continuation events{ fields } } (hist.jsonnet):  a page of
	//the node's event history from `start`, each event the fields a subscription with `select` delivers, in that order, by POST as the
	//group questions go (HistoryService.groups).  The status is the node's, as the server answered it - Bad_HistoryOperationUnsupported
	//from one that keeps no event history, Bad_NotSupported from one with no history service - and the continuation reads on after the last event, opaque to a caller.
	async historyEvents( opc:CnnctnSlug, node:NodeId, args:HistEventsArgs ):Promise<HistEventsPage>{
		const {ql, vars} = Gateway.historyEventsQuery( opc, node, args );
		const data = await this.postQL<any>( ql, vars );
		const y = data?.["historyEvents"];
		return {
			status: (y?.status ?? 0)>>>0,
			continuation: typeof y?.continuation=='string' && y.continuation ? y.continuation : undefined,
			events: ( Array.isArray( y?.events ) ? y.events : [] ).map( ( e:any )=>( Array.isArray( e?.fields ) ? e.fields : [] ).map( ( f:any )=>f==null ? undefined : toValue( f ) ) )
		};
	}
	static historyEventsQuery( opc:CnnctnSlug, node:NodeId, args:HistEventsArgs ):{ql:string; vars:Record<string,unknown>}{
		const vars:Record<string,unknown> = { opc, node: node.toJson(), start: qlTime( args.start ), select: args.select };
		const params = ["opc: $opc", "node: $node", "start: $start", "select: $select"];
		const add = ( name:string, value:unknown )=>{ if( value!==undefined ){ params.push( `${name}: $${name}` ); vars[name] = value; } };
		add( "end", args.end ? qlTime( args.end ) : undefined );
		add( "limit", args.limit );
		add( "continuation", args.continuation );
		return { ql: `historyEvents( ${params.join( ", " )} ){ status continuation events{ fields } }`, vars };
	}
	get name():string{ return this.instances[0].instanceName!; }
	get slug():GatewaySlug{ return this.instances[0].instanceName!; }
}
//what the gateway said, when it answered with an exception (ProtoService.processError):  a lost socket's rejection has no status
export function gatewayAnswer( e:unknown ):{message:string; httpStatus:number}|undefined{
	const error = (<{error?:{message?:string; httpStatus?:number}}>e)?.error;
	return error && 'httpStatus' in error ? { message: error.message ?? "", httpStatus: error.httpStatus ?? 0 } : undefined;
}
//A failed request as a row's status.  An exception's code is one only where the OPC server or the connection to it failed:  Bad,
//with no flags.  Any other's - a right the caller lacks, a connection of no such name - is 0 or a checksum of its text, which reads
//as any status, Good among them, so it is the general Bad with the exception's words.
function failureOf( e:unknown ):{sc:StatusCode; why?:string}{
	const code = (<{error?:{sc?:number}}>e)?.error?.sc ?? 0;
	return isBad( code ) && nameKey( code )==code ? { sc: code } : { sc: scBadUnexpectedError, why: gatewayAnswer( e )?.message || errorText( e ) };
}
//What a subscribe that isn't up yet says, for one to ask again:  the gateway's own failure - a server down, a session with it not
//back.  None for a refusal, which no retry would change.
function notYet( e:unknown ):string|undefined{
	const answer = gatewayAnswer( e );
	return answer && !(answer.httpStatus>=400 && answer.httpStatus<500) ? `The gateway could not subscribe:  ${answer.message}  Trying again.` : undefined;
}
//An event of an events subscription (spec *Events*):  the node's, with the fields of the subscription's list in its order, undefined
//where the server left one empty.
//refused:  no event, the status a change of the item's filter was refused with;  acked:  no event, the subscription's ack came Good;
//restored:  no event, a rebuild of the server's session put the item back;  dropped:  no event, why there are none until the next acked
export type EventPush = { opcId:string; node:NodeId; fields:EventFields; refused?:StatusCode; acked?:boolean; restored?:boolean; dropped?:string };
//A subscription a request's ack answers.  sent:  asked of the gateway on this socket;  down:  why it went, until the ack after
type SocketAsk = { sent:boolean; down?:string };
type ValueAsk = SocketAsk & { parameters?:WatchParameters };
type EventLive = SocketAsk & { opcId:OpcId; node:NodeId; select:string[]; subscriber:Subscriber<EventPush>; acked?:boolean };
//A historyEvents read:  from `start` to `end`, now when left out, the fields `select` adds to the base eight, at most `limit` events,
//and the continuation of the page before.
export type HistEventsArgs = { start:Date; end?:Date; select:string[]; limit?:number; continuation?:string };
export type HistEventsPage = { status:StatusCode; continuation?:string; events:EventFields[] };
//a pushed Reading - Bad keeps the value the server holds, and sc says so.  A subscribe that FAILED is the one OpcError `value`:  a
//refused request, not a reading.  The Reading's `source`/`server` are what the history trend places a push after its read by.
//One with `revised` is no reading:  what the server revised the node's item to, from the ack or a MonitoredItemModified push
//(spec *Watch list*) - a reader of values alone skips it.  Nor is one with `dropped`:  why the node has none until its next, which
//leaves the last one shown stale.
export type SubscriptionResult = Reading & {opcId:string, node:NodeId, revised?:Revised, dropped?:string};
//A historian subscription's arguments (spec *Subscriptions*):  the group by its id, its nodes, and the time the snapshot starts
//from - left out, it is now, and the snapshot is each node's value alone.
export type HistSubscribeArgs = { group:number; nodes:NodeId[]; from?:Date };
//What a historian subscription delivers, in order:  the ack, a status per node asked, Good or Bad_NodeIdUnknown for one the
//group doesn't hold;  the snapshot's pages, `more` until the last, each node's bound first - none for a node with no record
//before `from`, whose Bad_BoundNotFound stand-in is dropped;  then the records as the historian stores them, values and the
//modifications edits make, and `dropped` when the socket went, once until the next ack, whether or not one came before -
//after which the ack and a snapshot from where the records delivered leave off follow, once the gateway is back.
export type HistEvent =
	{ kind:'ack'; statuses:StatusCode[] } |
	{ kind:'snapshot'; values:HistValue[]; more:boolean } |
	{ kind:'records'; values:HistValue[]; modifications:HistPushedModification[] } |
	{ kind:'dropped' };
//down:  dropped and not acked since
type SocketLive<TEvent> = { subscriber:Subscriber<TEvent>; requestId:number; down:boolean; retry?:ReturnType<typeof setTimeout> };
type HistLive = SocketLive<HistEvent> & { args:HistSubscribeArgs; latest:Map<number,Date> };//latest:  by slot
type OeeLive = SocketLive<OeeLiveEvent> & { machine:number; line:number };//one of the two, the other 0
type FlowLive = SocketLive<FlowLiveEvent> & { flow:number; hops:boolean };
//A live subscription's lifecycle on the gateway's socket, the historian's and OEE's.  Its request id names it on the wire.  The
//teardown forgets it as it unsubscribes, so what is still on the wire for it finds no subscription and is dropped:  the ids
//aren't reused, so one unknown is an ended subscription's.  The socket's drop says `dropped` once an outage, from its first drop
//to the next ack - gated by the ack, a drop before the first was silent (historian-live-trend #8) - and subscribes again under a
//new id, Gateway.histRetryDelay later and again on each failure, until the listener goes.  An exception under the id ends it.
class LiveSubscriptions<TLive extends SocketLive<TEvent>, TEvent extends {kind:string}>{
	//`subscribe` sends the request under the id, `again` after a drop;  `unsubscribe` ends the one the id names
	constructor( private readonly requestId:()=>number, private readonly subscribe:( live:TLive, requestId:number, again:boolean )=>void, private readonly unsubscribe:( subscription:number )=>void ){}
	//the subscription's teardown
	open( live:TLive ):()=>void{
		this.#send( live, false );
		return ()=>{
			clearTimeout( live.retry );
			if( this.#live.delete( live.requestId ) )//still the gateway's:  not ended by it, nor waiting out a drop
				this.unsubscribe( live.requestId );
		};
	}
	find( requestId:number ):TLive|undefined{ return this.#live.get( requestId ); }
	//its ack:  a drop after it is said again
	acked( requestId:number ):TLive|undefined{
		const live = this.#live.get( requestId );
		if( live )
			live.down = false;
		return live;
	}
	exception( requestId:number, e:{what:string; code:number; statusCode:number} ):boolean{
		const live = this.#live.get( requestId );
		if( !live )
			return false;
		this.#live.delete( requestId );
		live.subscriber.error( {error: {requestId, message: e.what, sc: e.code, httpStatus: e.statusCode}} );
		return true;
	}
	//The socket went, and every subscription with it.  The retry is set before `dropped` is said, so a listener that goes on
	//hearing it clears it.
	dropped():void{
		for( const live of [...this.#live.values()] ){
			this.#live.delete( live.requestId );
			clearTimeout( live.retry );
			live.retry = setTimeout( ()=>this.#send( live, true ), Gateway.histRetryDelay );
			if( !live.down ){
				live.down = true;
				live.subscriber.next( <TEvent>{kind: 'dropped'} );
			}
		}
	}
	#send( live:TLive, again:boolean ):void{
		if( live.subscriber.closed )
			return;
		const requestId = this.requestId();
		live.requestId = requestId;
		live.retry = undefined;
		this.#live.set( requestId, live );
		this.subscribe( live, requestId, again );
	}
	#live = new Map<number,TLive>();//by request id
}
//angular-review3 C13: a typed token in place of the string one - a typo now fails the build instead of resolving to nothing at runtime, and inject() can take it.
export const GATEWAY_SERVICE = new InjectionToken<GatewayService>( 'GatewayService' );
//A node known by id alone, placed (NodePlace) in one query:  the search's id hits, a References target, a node-access link.  The reader
//is any Gateway - a function, as HistAdminService.rootPaths is, so a test stubs the query alone.
export async function placeNode( reader:Pick<Gateway,'querySingle'>, opc:CnnctnSlug, id:NodeId ):Promise<NodePlace|undefined>{
	return await reader.querySingle<NodePlace|null>( `node( opc:$opc, id:$id ){ name nodeClass path }`, {opc, id: id.toJson()} ) ?? undefined;
}
//The connection's namespace array alone, for an id spelled by URI (ExNodeId.byIndex):  OpcStore.getConnection's describe reads the
//server's description, policy and mode besides, and fails with any of them (reviews-issue/487-demo-ops.md #3).
export async function namespacesOf( reader:Pick<Gateway,'querySingle'>, opc:CnnctnSlug ):Promise<Namespace[]>{
	return await reader.querySingle<Namespace[]|null>( `namespaces( opc:$opc ){ ${namespaceColumns} }`, {opc} ) ?? [];
}