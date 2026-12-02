import { Component, computed, input, model, output } from '@angular/core';
import { DatePipe } from '@angular/common';
import { SelectionModel } from '@angular/cdk/collections';
import { MatTableModule } from '@angular/material/table';
import { MatSortModule, Sort } from '@angular/material/sort';
import {FieldKind} from '../../../model/ql/schema/field';
import { serverHasField } from '../../../model/ql/filter-query';
import { MatCheckbox } from '@angular/material/checkbox';
import { MatChipsModule } from '@angular/material/chips';
import { MatIcon } from '@angular/material/icon';
import { MatIconButton } from '@angular/material/button';
import { MatTooltip } from '@angular/material/tooltip';
import { Style, View, ViewField } from '../../../model/ql/view';
import { ViewSet } from '../../../model/ql/view-set';
import { ViewColumnCell, ViewColumnHeader, ViewColumns } from '../../../shared/view-columns/view-columns';
import { QLRow } from '../../../model/ql/slug-row';
import { groupColumns, GroupHeader, Grouping, groupRows, isGroupHeader, isGroupRow, trackGroupRow } from '../../../model/ql/group';
import { GroupHeaderCell } from '../../../shared/group-header/group-header';
import { KeyGrid } from '../../../shared/key-grid/key-grid';
import { Paginator } from '../../../shared/paginator/paginator';
import { capitalize } from 'jde-spa';

//A host's text for a text or a number cell in place of the row's value, or undefined to show the value:  a group's root by its browse
//path, a calendar's day start as a time of day.  One that reads a signal redraws the cell when the signal changes.
export type CellText = ( column:string, row:QLRow )=>string|undefined;

@Component({
	selector: 'ql-table',
	styleUrls: ['./graphql-table.scss'],
	templateUrl: './graphql-table.html',
	imports: [DatePipe, GroupHeaderCell, KeyGrid, MatCheckbox, MatChipsModule, MatIcon, MatIconButton, MatTableModule, MatSortModule, MatTooltip, ViewColumnCell, ViewColumnHeader, ViewColumns]
})
export class GraphQLTable{

	checkboxLabel( row?: QLRow ): string{
		return row
			? `${this.selections().isSelected(row) ? 'deselect' : 'select'} row ${row.name}`
			: `${this.isAllSelected() ? 'select' : 'deselect'} all`;
	}
	toggle( row: QLRow ){ this.selections.set( GraphQLTable.toggled(this.selections(), row) ); }
	//`row` ticked or unticked in a new model:  rows, not ids - the row click path, the highlight and ql-list's selection() all key off the row object
	static toggled( selections:SelectionModel<QLRow>, row:QLRow ):SelectionModel<QLRow>{
		const rows = selections.isSelected(row) ? selections.selected.filter( (x)=>x!=row ) : selections.selected.concat( row );
		return new SelectionModel<QLRow>( selections.isMultipleSelection(), rows );
	}

	//The rows on screen, all ticked or all off:  a collapsed group's are left as they were (reviews-issue/596-views-group-by.md #7).
	toggleAll(){
		const shown = new Set( this.shownRows() );
		const kept = this.selections().selected.filter( r=>!shown.has(r) && this.dataSource().includes(r) );
		this.selections.set( new SelectionModel<QLRow>(this.selections().isMultipleSelection(), this.isAllSelected() ? kept : [...kept, ...shown]) );
	}

	cellClick( row:QLRow ){
		const isSelected = this.selections().isSelected( row );
		const multi = this.selections().isMultipleSelection();
		let selections = [];
		if( multi )
			selections = isSelected ? this.selections().selected.filter( (x)=>x!=row ) : this.selections().selected.concat( row );
		else
			selections = isSelected ? [] : [row];
		this.selections.set( new SelectionModel<QLRow>(multi, selections) );
		this.onRowActivate.emit( row );
	}

	//Shift+Space on a table with no checkboxes (KeyGrid):  the row selected or let go, and not opened as a click's is
	onRowSelect( index:number ){
		const row = this.rows()[index];
		if( !row || isGroupHeader(row) )
			return;
		this.selections.set( new SelectionModel<QLRow>(this.selections().isMultipleSelection(), this.selections().isSelected(row) ? [] : [row]) );
	}

	isAllSelected(){ return this.shownRows().every( r=>this.selections().isSelected(r) ); }
	isSelected( row:QLRow ){ return this.selections().isSelected(row); }
	columnName( colName:string ){ return this.columns().get( colName )?.field.displayName ?? capitalize(colName); }
	//Applied to the header cell and the data cell from the one setting, so the two cannot drift apart.  Its width is viewColumn's
	//where the table has views:  the draft's, as the header's menu and drag set it.
	columnStyle( colName:string ):Record<string,string>{ return this.columns().get( colName )?.style ?? noStyle; }
	objectValue( obj: unknown ): string{
		if( obj==null )
			return '';
		if( typeof obj === 'string' )
			return obj;
		if( typeof obj!=='object' )
			return '';//as before: a scalar has no values to show, and the named/one-value rules below are for objects
		const named = (obj as {name?:unknown}).name;
		if( named!=undefined )
			return `${named}`;
		const values = Object.values( obj ).filter( v=>v!=null );//no `name` - a single remaining property is the display value, e.g. opcSessions{count}.
		return values.length==1 ? `${values[0]}` : '';
	}
	stringValue( column:string, row:QLRow ):unknown{ return this.cellText()?.( column, row ) ?? row[column]; }
	//View.sortable's test, for a table given no views:  orderBy on a column the server lacks is an error
	sortable( colName:string ){
		const field = this.columns().get( colName )?.field;
		return !field || serverHasField( field.qlField );
	}

	//A live-toggle cell (ViewFieldSettings.liveToggle).  Deliberately an icon button and not a mat-slide-toggle:  a slide
	//toggle keeps its own checked state, so a mutation that FAILS would leave the switch showing the state the row never
	//reached.  An icon renders straight off the row, so there is nothing to desync - the cell only ever shows what the
	//server confirmed.
	isLive( column:string, row:QLRow ):boolean{ return row[column]==null; }
	//The verb for the direction a click would take this row - what the tooltip, the aria-label and the confirmation all read.
	liveToggleLabel( column:string, row:QLRow ):string{
		const settings = this.columns().get( column )?.field.liveToggle;
		return (this.isLive(column,row) ? settings?.disable : settings?.enable) ?? "";
	}

	//The tone class for a chip cell.  The column names the tones, the stylesheet owns the colours (_general.scss), so a value the
	//column did not list simply gets the theme's default chip rather than the wrong colour.
	chipClass( colName:string, row:QLRow ):string{
		const tones = this.columns().get( colName )?.field.chip;
		const tone = tones?.[ this.objectValue(row[colName]) ];
		return tone ? `chip-${tone}` : "";
	}

	dataSource=input.required<QLRow[]>();//the page's rows:  the table draws `rows`, the groups' headers among them
	//What the rows are grouped by (views spec *Group by*), none for a plain table:  each value's rows under a header row, a second
	//row definition, whose chevron collapses it in the list's views.
	grouping = input<Grouping>();
	rows = computed<(QLRow|GroupHeader)[]>( ()=>{
		const grouping = this.grouping();
		return grouping ? groupRows( this.dataSource(), grouping, ( row, column )=>row[column], this.views()?.collapsed() ) : this.dataSource();
	} );
	shownRows = computed<QLRow[]>( ()=>this.rows().filter( (r):r is QLRow=>!isGroupHeader(r) ) );//those on screen, which select-all reads
	readonly isGroup = isGroupRow;
	readonly groupColumns = groupColumns;
	readonly trackRow = trackGroupRow;
	displayedFields = input.required<ViewField[]>();
	selections=model.required<SelectionModel<QLRow>>();
	//showDeleted = input<boolean>( false );
	sort = model<Sort>();
	pendingLive = input<unknown[]>( [] );//row ids whose live-toggle mutation is in flight - the switch is disabled until the server answers
	cellText = input<CellText>();
	pager = input<Paginator>();//the list's, whose pages PageDown and PageUp turn
	onSortChange = output<Sort>();
	onRowActivate = output<QLRow>();
	onToggleLive = output<QLRow>();
	//The chip columns whose chips are click targets, each with the values the list's filter holds (QLList.chipFilters):  a chip
	//there is a button, pressed where the filter holds its value.  None by default, and a column that is not among them draws
	//a plain chip.
	chipFilters = input<ReadonlyMap<string,ReadonlySet<string>>>( new Map() );
	onChipClick = output<{column:string, value:string}>();
	//The list's views, where its headers change them (ViewColumns):  a column hidden, moved, resized, sorted or filtered by is a
	//change to the draft, said by `columnsChange`.  None, and the headers only sort.
	views = input<ViewSet<View>>();
	columnsChange = output<void>();
	filterValues = input<Record<string,readonly unknown[]>>( {} );//the rows' values by column, for a header's `Filter by…`

	//a field of a type with no cell (columnKind) is left out:  named in a row with no matColumnDef, mat-table throws and draws no row at all
	displayedColumnNames = computed( ()=>(this.selections().isMultipleSelection() ? ["select"] : []).concat( this.displayedFields().filter((x)=>x.displayed && this.columns().get(x.name)?.kind).map((x)=>x.name) ) );
	//each field's cell, classified once per change of fields rather than once per change-detection pass and per cell
	columns = computed( ()=>{
		const width = !this.views();
		return new Map( this.displayedFields().map( f=>[f.name, {field: f, kind: columnKind( f ), style: cellStyle( f.style, width )}] ) );
	} );
	//the matColumnDef lists, one per kind:  a field is in one at most, or its column is declared twice and mat-table throws
	columnNames = computed( ()=>{
		const y:Record<ColumnKind,string[]> = { chip: [], liveToggle: [], string: [], object: [], list: [], date: [], bool: [], number: [] };
		for( const {field, kind} of this.columns().values() ){
			if( kind )
				y[kind].push( field.name );
		}
		return y;
	} );
}
type ColumnKind = "chip"|"liveToggle"|"string"|"object"|"list"|"date"|"bool"|"number";
//A chip or a switch column is whatever type it always was - it just renders as a chip or a switch (`deleted` is a DateTime).
function columnKind( x:ViewField ):ColumnKind|undefined{
	const type = x.type;
	if( x.chip )
		return "chip";
	if( x.liveToggle )
		return "liveToggle";
	if( type.underlyingKind==FieldKind.LIST )
		return "list";
	if( type.underlyingKind==FieldKind.OBJECT )
		return "object";
	if( type.underlyingKind==FieldKind.ENUM || (type.underlyingKind==FieldKind.SCALAR && ["String", "Char"].includes(type.underlyingName)) )
		return "string";
	if( type.underlyingName=="DateTime" )
		return "date";
	if( type.underlyingName=="Boolean" )
		return "bool";
	if( ["UInt", "ID", "Int", "Float"].includes(type.underlyingName) )//each number ColumnQL::QLType names:  a reason's code is an Int
		return "number";
	return undefined;
}
//`align` is expanded rather than passed through: it is not a CSS property, and a mat-cell is a flex container - text-align on
//its own leaves the content wherever justify-content put it.  `width`:  the flex too.
function cellStyle( style:Style|undefined, width:boolean ):Record<string,string>{
	if( !style )
		return noStyle;
	const y:Record<string,string> = {};
	for( const [key,value] of Object.entries(style) ){
		if( value==null || (key=="flex" && !width) )
			continue;
		if( key=="align" ){
			y["justifyContent"] = value=="right" ? "flex-end" : value=="center" ? "center" : "flex-start";
			y["textAlign"] = `${value}`;
		}
		else
			y[key] = `${value}`;
	}
	return y;
}
const noStyle:Record<string,string> = {};