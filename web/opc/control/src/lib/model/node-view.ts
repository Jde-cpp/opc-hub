import { compareCells, countSlices, DateUtils, Field, FilterHost, FieldKind, filterPredicate, inSlice, SliceCount, TableSchema, View, ViewFieldSettings, ViewSet, ViewType } from 'jde-framework';
import { LocalPrefs, ProfileStore } from 'jde-spa';
import { ENodeClass, UaNode, Variable } from './node';
import { NodeId } from './node-id';
import { OpcError } from './opc-error';
import { EAccess, ETypes } from './types';
import { valueString } from './value';

//A browsed node list has no GraphQL collection behind it, so - as LogView does for the log stream - the view runs over a
//hand-built schema and applies its filters and sort in the browser rather than through query().
export class NodeView extends View{
	static readonly collectionName = "opcNodes";//the profile rows under `opcNodes/views` and the browser's `opcNodes/view`:  one set of views for every node on every connection, the way a ql-list collection has one
	static columns:Record<string,string> = { id: "ID", name: "Name", class: "Class", dataType: "Data Type", snapshot: "Snapshot", status: "Status", sourceTime: "Source Time", serverTime: "Server Time", access: "Access", refType: "Reference Type", typeDef: "Type Definition", description: "Description" };
	//The columns by what they hold (views spec *The filter box*):  an enum where the values are a small set, which the box suggests
	//from the rows;  a time;  and String for the rest - an id, a snapshot - since an OPC value's type varies by row.  The page
	//draws its own cells, so a type changes no rendering.
	static types:Record<string,{kind:FieldKind, name:string}> = { class: {kind: FieldKind.ENUM, name: "NodeClass"}, dataType: {kind: FieldKind.ENUM, name: "DataType"}, status: {kind: FieldKind.ENUM, name: "StatusCode"}, sourceTime: {kind: FieldKind.SCALAR, name: "DateTime"}, serverTime: {kind: FieldKind.SCALAR, name: "DateTime"} };
	static readonly readColumns:readonly string[] = ["snapshot", "status", "sourceTime", "serverTime"];//those a reading changes
	static schema:TableSchema = new TableSchema( { name: "OpcNode", fields: Object.keys( NodeView.columns ).map( name=>new Field({name, ofType: NodeView.types[name] ?? {kind: FieldKind.SCALAR, name: "String"}}) ) } );
	//The fields in the order of `columns` and under its names, those not `shown` hidden:  the page writes the same headers, and the
	//filter box names a column as its header reads.
	static configColumns( columns:Record<string,string>, shown:string[] ):ViewFieldSettings[]{
		return Object.entries( columns ).map( ([name, displayName])=>({name, displayName, hidden: !shown.includes(name)}) );
	}
	static default():NodeView{
		const view = NodeView.fromConfig( {configColumns: NodeView.configColumns( NodeView.columns, ["id", "name", "snapshot", "description"] ), sort: [{active: "name", direction: "asc"}]}, NodeView.schema );
		view.showSelector = true;//the subscription checkboxes
		view.type = ViewType.System;
		return view;
	}

	get displayedColumns():string[]{ return (this.showSelector ? ["select"] : []).concat( this.fields.filter(f=>f.displayed).map(f=>f.name) ); }

	//the rows in view order:  filtered, then narrowed and sorted
	apply( nodes:readonly UaNode[] ):UaNode[]{ return this.narrowed( this.filtered(nodes) ); }
	filtered( nodes:readonly UaNode[] ):UaNode[]{ return nodes.filter( this.predicate() ); }
	//The rows the filter kept, in view order:  narrowed to the slice's value on a view that carries one (ViewSet.sliced), then sorted
	//by each Sort in turn (the first is primary).  A host that counts the slice's values reads `filtered` once for both.
	narrowed( filtered:readonly UaNode[] ):UaNode[]{
		const by = this.sliceBy, slice = this.slice;
		return this.sortNodes( by && slice!==undefined ? filtered.filter( n=>inSlice(NodeView.cellValue(n, by), slice) ) : filtered );
	}
	//the slice panel's counts:  the rows the filter kept by the slice column's cell
	sliceCounts( filtered:readonly UaNode[] ):SliceCount[]{
		const by = this.sliceBy;
		return by ? countSlices( filtered, n=>NodeView.cellValue(n, by) ) : [];
	}
	//the browser runs the filter, over the cells:  a comparison is read on any column
	override filterHost():FilterHost{ return { ...super.filterHost()!, server: false, enums: undefined }; }
	//The filter's terms as a test of a node (filter-query.ts):  `field:a` is the cell's text exactly, an empty cell matches no
	//comparison, and a day's bounds are written as the time cells are.
	predicate():( node:UaNode )=>boolean{
		return filterPredicate( this.parsedFilter().terms, this.filterHost(), {cell: NodeView.cellValue, time: NodeView.time} );
	}
	//the sort alone, on a copy:  the sidenav takes the siblings through this without the filters (OpcStore.setRoute), so it lists them as the parent's table did
	sortNodes( nodes:readonly UaNode[] ):UaNode[]{
		const rows = [...nodes];
		const sorts = this.ordered.filter( s=>s.active && s.direction );//the group column first
		if( sorts.length ){
			rows.sort( (a,b)=>{
				for( const s of sorts ){
					const c = NodeView.compare( NodeView.cellValue(a, s.active), NodeView.cellValue(b, s.active) );
					if( c )
						return s.direction=="asc" ? c : -c;
				}
				return 0;
			});
		}
		return rows;
	}
	//NodeChildren and NodeResolver both build the group from here, so the table and the sidenav start from the same view
	static viewSet( profileStore:ProfileStore, prefs:LocalPrefs ):ViewSet<NodeView>{
		return new ViewSet( {type: NodeView, key: NodeView.collectionName, profileStore, prefs} );
	}
	//the user's saved views, or the default while there is none, with the remembered selection
	static loadViews( views:ViewSet<NodeView> ):Promise<void>{
		return views.load( [NodeView.default()], NodeView.schema );
	}
	//what a column shows for a node - the filter and sort work on this, so they agree with the screen.  A numeric value stays a number so it sorts and compares as one.
	static cellValue( node:UaNode, column:string ):string|number|undefined{
		const variable = node.isVariable ? node as Variable : undefined;
		switch( column ){
			case "id":          return typeof node.id=="number" ? node.id : node.id?.toString();
			case "name":        return node.name;
			case "class":       return ENodeClass[node.nodeClass];
			case "dataType":    return NodeView.dataType( variable );
			case "snapshot":    return variable?.valueName() ?? ( typeof variable?.value=="number" ? variable.value : variable?.value===undefined ? undefined : valueString( variable?.value ) );
			case "status":      return NodeView.status( variable );
			case "sourceTime":  return NodeView.time( variable?.sourceTime );
			case "serverTime":  return NodeView.time( variable?.serverTime );
			case "access":      return NodeView.access( variable );
			case "refType":     return node.refType?.uaString();//the ids:  the names come with the References tab (clients plan, Phase 4)
			case "typeDef":     return node.typeDef?.uaString();
			case "description": return node.description?.text;
		}
		return undefined;
	}
	//local time to the millisecond, the History tab's format:  fixed width, so the text sorts and compares in time order
	static time( d:Date|undefined ):string|undefined{ return d ? DateUtils.toLocalInput( d ).replace( "T", " " ) : undefined; }
	static dataType( variable:Variable|undefined ):string|undefined{
		if( !variable )
			return undefined;
		const custom = variable.customDataType;
		return custom ? (custom instanceof NodeId ? custom.uaString() : custom.name || custom.id.uaString()) : ETypes[variable.dataType!] ?? `${variable.dataType}`;//the enum's name once resolved; the raw id while (or if) the lookup failed.
	}
	//the reading's quality (OPC 10000-4 7.38) as the Status cell words it - "Good", "BadSensorFailure", "UncertainEngineeringUnitsExceeded+High".
	//Blank where there is no reading to qualify:  an object, a denied read, a variable the browse brought no value for.
	static status( variable:Variable|undefined ):string|undefined{
		return !variable || NodeView.readDenied( variable ) || ( variable.value==null && !variable.sc ) ? undefined : variable.refused || OpcError.text( variable.sc ?? 0 );
	}
	static access( variable:Variable|undefined ):string|undefined{
		return variable ? NodeView.accessList( variable ).join( ", " ) : undefined;
	}
	//the flags the node grants, in flag order:  the Access cell renders one chip each, and access() joins them into the text the filter and sort work on
	//a variable the server reports no Read right on for this user - a row that never had a userAccessLevel is not a denial,
	//and an object has no value to deny.  MVP first-run:  an identity with no role gets userAccessLevel 0 on every node.
	static readDenied( node:UaNode ):boolean{
		const level = node.isVariable ? (node as Variable).userAccessLevel : undefined;
		return level!=undefined && !(level & EAccess.Read);
	}
	static accessList( variable:Variable|undefined ):string[]{
		const level = variable?.userAccessLevel ?? EAccess.None;
		return NodeView.accessNames.filter( ([flag])=>level & flag ).map( ([,name])=>name );
	}
	private static accessNames:[EAccess,string][] = [[EAccess.Read, "Read"], [EAccess.Write, "Write"], [EAccess.HistoryRead, "History Read"], [EAccess.HistoryWrite, "History Write"]];
	private static compare( a:unknown, b:unknown ):number{
		if( a==null || b==null )
			return a==null ? (b==null ? 0 : -1) : 1;//blanks sort first, as a null does
		return compareCells( a, b );
	}
}