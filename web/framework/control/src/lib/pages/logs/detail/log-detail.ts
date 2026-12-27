import { Component, ElementRef, OnInit, input, signal, inject, computed, viewChild } from '@angular/core';
import { DatePipe } from '@angular/common';
import { MatTableModule } from '@angular/material/table';
import {MatSortModule, Sort} from '@angular/material/sort';
import { MatTabNavPanel } from '@angular/material/tabs';
import { LogDataSource } from '../log-data-source';
import {LogSettings} from '../log-settings';
import {SnackbarService} from '../../../shared/snackbar/snackbar-service';


import { ELogLevel } from 'jde-proto/Log';
import { MatFormFieldModule } from '@angular/material/form-field';
import { MatChip } from '@angular/material/chips';
import {MatSelectModule} from '@angular/material/select';
import { PageEvent, Paginator } from '../../../shared/paginator/paginator';
import { KeyGrid } from '../../../shared/key-grid/key-grid';
import { ViewColumnCell, ViewColumnHeader, ViewColumns } from '../../../shared/view-columns/view-columns';
import { ViewToolbar } from '../../../shared/view-toolbar/view-toolbar';
import { Latest, LocalPrefs, ProfileStore } from 'jde-spa';
import { IGraphQL } from '../../../services/graphql';
import { ViewSet } from '../../../model/ql/view-set';
import { Entry,LogEntries, LogEntriesRest, LogView } from '../log-entry';
import { logLevel, logLevels } from '../log-levels';
import { MatButtonModule } from '@angular/material/button';
import { MatIconModule } from '@angular/material/icon';
import { MatTooltipModule } from '@angular/material/tooltip';

@Component({
	selector: 'log-detail',
	templateUrl: './log-detail.html',
	styleUrls: ['./log-detail.scss'],
	imports: [DatePipe, MatButtonModule, MatChip, MatFormFieldModule, MatIconModule, MatTableModule, MatSelectModule, MatSortModule, MatTabNavPanel, MatTooltipModule, KeyGrid, Paginator, ViewColumnCell, ViewColumnHeader, ViewColumns, ViewToolbar]
})
export class LogDetail implements OnInit{
	#snackBar = inject( SnackbarService );
	#el = inject( ElementRef );

	async ngOnInit(){
		this.data = new LogDataSource( this.view );
		this.profile = new LogSettings( await this.profileStore.load<LogSettings>("logs", new LogSettings()) );
		this.data.filter = { messageIds: this.profile.hiddenMessages, level: this.profile.level };//assigned straight in, so the level setter did not run;  the messages hidden last time stay hidden
		await this.viewSet.load( [LogView.default()], LogView.schema );
		this.#read = this.view();
		await this.load();//load() sends the profile's level, so the first page already matches the combo
	}
	//as the user changes it, and to what the server holds:  on the way out, a tab left before its load landed wrote what it did not
	//have over the row (reviews/angular-review4.md #6)
	#saveProfile( change:( settings:LogSettings )=>Partial<LogSettings> ){
		this.profileStore.update<LogSettings>( "logs", new LogSettings(), held=>{ const settings = new LogSettings( held ); return {...settings, ...change( settings )}; } )
			.catch( e=>this.#snackBar.exception("Could not save the log settings.", e) );
	}

	//Reads on from `skip`, an offset into everything loaded, and re-shows the page the pager is on.  A read overtaken by one from the
	//top lands nowhere:  its rows are another sort's or level's, and among this one's they moved the offset the next read starts
	//from (reviews/angular-review4.md #19).
	async load( skip:number=0 ){
		const ticket = this.#reads.current;
		this.#loads.update( n=>n+1 );
		try{
			const query = this.view().query( skip, this.level );
			const entries = ( await this.service().ql<{logs: LogEntriesRest}>( query ) ).logs;
			if( !this.#reads.is(ticket) )
				return;
			const read = entries?.entries?.length ?? 0;
			if( read )//was Object.keys(entries).length, always >=2 ({entries,strings}); check the actual entry count
				this.push( new LogEntries(entries) );
			if( read<query.vars.limit )
				this.data.endReached();
			this.data.setPage( this.data.startIndex() );
			this.isLoading.set( false );
		}
		catch(e){
			if( this.#reads.is(ticket) )
				this.#snackBar.exception( "Could not load log entries.", e );
		}
		finally{
			if( this.#reads.is(ticket) )
				this.#loads.update( n=>n-1 );
		}
	}

	push( entries:LogEntries ){
		this.data.addLoadedEntries( entries );
	}
	//re-read from the top.  clear() puts the data source - and the pager bound to it - back on the first page.
	refresh(){
		this.#reads.next();
		this.#loads.set( 0 );//what is still out is not waited for
		this.#read = this.view();
		this.data.clear();
		this.load();
	}
	//The view on screen is another:  its rows, unless they are those shown - the view renamed, a copy of it, or its columns changed,
	//since a read brings every column.  At once, not once it is written, or the table keeps the last view's rows under this one's
	//columns.
	onViewChange(){
		const query = ( view:LogView|undefined )=>JSON.stringify( view?.query(0, this.level) );
		if( query(this.view())!=query(this.#read) )
			this.refresh();
	}
	//minimum level to show - the level goes into the query, so re-read instead of filtering what is loaded.
	onMinLevelChange( level:ELogLevel ){
		this.level = level;
		this.#saveProfile( ()=>({level}) );
		this.refresh();
	}
	levels = logLevels;

	//a header's click:  matSortDisableClear, so it only ever turns a column the other way, as on every list
	onSort( sort:Sort ){
		this.viewSet.sort( sort );
		this.refresh();
	}
	onPagerChange( event:PageEvent ){
		Paginator.showFirstRow( this.#el.nativeElement, this.data.startIndex(), event.startIndex );
		if( this.data.turnTo(event.startIndex) )
			this.load( this.data.allEntries.length );
	}
	//Shift+Space (KeyGrid):  the row's entry selected, as its click - the row on screen, though the pager is on a page being read
	onRowSelect( index:number ){
		const entry = this.data.shown[index];
		if( entry )
			this.cellClick( entry );
	}
	cellClick( entry:Entry ){
		let current =	this.selectedEntry;
		if( current != entry )
			entry.selected = true;
		if( current )
			current.selected = false;
	}
	hideSelectedMessage(){
		//the two `profile.level` writes that used to bracket this push were leftover experiment code: they clobbered the level
		//the user picked (the profile keeps it) and, by assigning the field directly, bypassed the `level` setter that keeps
		//data.filter.level in step — so the combo and the row filter disagreed until the next filterData().
		const id = this.selectedEntry!.templateId;
		this.profile.hiddenMessages.push( id );
		this.#saveProfile( ({hiddenMessages})=>({hiddenMessages: hiddenMessages.some( m=>m.equals(id) ) ? hiddenMessages : [...hiddenMessages, id]}) );
		this.filterData();
	}
	clearHiddenMessages(){
		this.profile.hiddenMessages.length=0;
		this.#saveProfile( ()=>({hiddenMessages: []}) );
		this.filterData();
	}
	filterData(){
		if( this.data.filterData({messageIds: this.profile.hiddenMessages, level: this.level}) && this.data.length()===undefined )
			this.load( this.data.allEntries.length );
	}
	//The next row of the selected one's message, read on for while the log has more.  It read one more read's worth and then said
	//there were no more (reviews-issue/web-refactor-review.md #5).  A read that comes back empty is what tells the end of a log
	//that fills its last read exactly, so the loop asks length() again rather than stopping on it.
	async navigateNext(){
		const entry = this.selectedEntry;
		while( entry && !this.data.selectNext() ){
			if( this.data.length()!==undefined ){
				this.#snackBar.warn( "No more rows of this message." );
				return;
			}
			const loaded = this.data.allEntries.length;
			await this.load( loaded );
			if( this.selectedEntry!==entry )//a refresh, a sort or a click has moved on:  reading on would read to the end of the log
				return;
			if( this.data.allEntries.length==loaded && this.data.length()===undefined )//a failed read, which load() has reported
				return;
		}
	}
	hiddenTooltip():string{
		const count = this.profile.hiddenMessages.length;
		return count ? `Show the ${count==1 ? "hidden message" : `${count} hidden messages`} again` : "No message is hidden";
	}
	get sort(){return this.view().sort;}
	service = input.required<IGraphQL>();
	profile!:LogSettings;
	data!: LogDataSource;
	displayedColumns = computed( () => {
		return this.view().fields.filter(f=>f.displayed).map( (f)=>f.name );
	} );
	//configuration = { displayHeader:true }

	toLevel( level:ELogLevel ):string{ return logLevel( level )?.short ?? ""; }
	//lands on the level chip, not the cell - the "table-row" it used to carry was redundant, mat-row is already given it
	levelClass( row:Entry ):string{ return logLevel( row.level )?.cssClass ?? ""; }
	message(entry:Entry):string{
		return this.data.message(entry);
	}

	//same order the settings page spells a combined tag in, so the transport leads - the cell clips its tail, and the
	//leading chip is the one worth keeping
	tags(entry:Entry):string[]{
		return LogEntries.orderTags( entry.tags ?? [] );
	}
	tagName(tag:string):string{
		return LogEntries.tagName( tag );
	}
	//the chips are clipped rather than wrapped, so the whole set goes on the cell's tooltip
	tagList(entry:Entry):string{
		return this.tags(entry).map( t=>LogEntries.tagName(t) ).join( ", " );
	}

	fileName(entry:Entry):string{
		return this.data.file(entry) ?? "";
	}
	functionName(entry:Entry):string{
		return this.data.function(entry) ?? "";
	}
	//measured on hover, before the browser's tooltip delay elapses, so only clipped text gets a tooltip.
	overflowTitle( event:Event ){
		const el = event.currentTarget as HTMLElement;
		el.title = el.scrollWidth>el.clientWidth ? el.innerText.trim() : "";
	}

	get columns():Record<string,string>{ return LogEntries.columns; }
	isLoading = signal<boolean>( true );
	#reads = new Latest();//a ticket each time the log is read from the top, which a page turn's read joins
	#loads = signal<number>( 0 );//the ticket's reads still out:  a page turn can read on while a refresh is
	isRefreshing = computed<boolean>( ()=>this.#loads()>0 );
	//push() hides arriving rows below data.filter.level, so the setter writes both.  otherwise widening the combo
	//re-reads the lower levels and they are hidden on arrival against the level that was in force before.
	get level():ELogLevel{ return this.profile.level; } set level( value:ELogLevel ){ this.profile.level=value; this.data.filter.level=value; }
	pager = viewChild( Paginator );
	get selectedEntry(){ return this.data.allEntries.find( (e)=>e.selected ); }
	profileStore = inject(ProfileStore);
	viewSet = new ViewSet( {type: LogView, key: "logs", profileStore: this.profileStore, prefs: inject(LocalPrefs)} );
	view = this.viewSet.current;
	#read:LogView|undefined;//the view the rows shown were read under, or are being read
}