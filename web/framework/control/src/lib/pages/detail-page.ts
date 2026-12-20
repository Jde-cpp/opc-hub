import { Directive, effect, inject, linkedSignal, model, OnInit, signal, untracked, WritableSignal } from '@angular/core';
import { ActivatedRoute, Router } from '@angular/router';
import { MatDialog } from '@angular/material/dialog';
import { ComponentPageTitle, LocalPrefs, RouteItem } from 'jde-spa';
import { SnackbarService } from '../shared/snackbar/snackbar-service';
import { DetailResolverData } from '../services/detail-resolver';
import { IGraphQL } from '../services/graphql';
import { SlugRow } from '../model/ql/slug-row';
import { confirm } from '../shared/confirm/confirm-dialog';

//The skeleton user-detail, role-detail, group-detail and client-detail each carried a copy of (review3 C2).  The copies
//had already drifted twice: L2's `$new` tab-index clamp existed in ONE of the four, and each page had reinvented the
//dirty-check effect, the route.data subscription and the save/cancel pair.  What is left in a subclass is what actually
//differs - the child collections it owns, and the row it builds to save.
//@Directive() rather than a bare class: Angular refuses to inherit `model()`/`input()` from an undecorated base.
@Directive()
export abstract class DetailPage<T extends SlugRow<T> & {properties:Partial<T>}> implements OnInit{
	constructor( tabKey:string ){
		this.#tabKey = tabKey;
		this.#tabLabel = signal( this.#prefs.tabLabel(tabKey) );
		this.tabIndex = linkedSignal( ()=>this.#storedTab() );//a page with `tabs` follows them, as a row hides or shows one
		//persistedTabIndex's write-back, but never a new record's:  its only tab is Properties, and storing that 0 removed the tab an
		//existing record was left on (reviews-issue/web-refactor-review.md #7)
		effect( ()=>{
			const index = this.tabIndex(), tabs = this.tabs;
			if( !this.row || this.onlyPropertiesTab )
				return;
			if( !tabs )
				this.#prefs.setTabIndex( tabKey, index );
			else if( tabs[index]!==undefined && (index>0 || tabs.includes(untracked(this.#tabLabel))) )//the first tab stands in for one the row hides, and is no choice
				this.#keepTab( tabs[index] );
		} );
		effect( ()=>{
			const edited = this.properties();
			if( !edited )
				return;
			if( !edited.canSave )
				this.isChanged.set( false );
			else if( !(<T>edited).equals(<any>this.row.properties) )//`any`: ServerCnnctn.equals is declared over ISlugRow, the others over Partial<T>
				this.isChanged.set( true );
		});
	}

	//Subscribed HERE, not in the constructor:  a subclass's own fields - its SelectionModels - initialise only after
	//super() returns, and route.data emits synchronously, so onRow() would have run against fields that did not exist yet.
	ngOnInit(){
		this.route.data.subscribe( (data)=>this.#load(data) );
	}

	#load( data:any ):void{
		this.pageData = data["pageData"];
		const clamped = this.row && this.onlyPropertiesTab;//the last row was new, and its 0 was never stored
		this.row = new (this.ctor)( this.pageData.row );
		if( this.onlyPropertiesTab )
			this.tabIndex.set( 0 );//review3 L2: every tab past Properties sits behind an @if a new record fails, and mat-tab-group hard-loops on an index it cannot resolve
		else if( clamped )
			this.tabIndex.set( this.#storedTab() );
		this.pageData.row = null;
		this.properties.set( this.row.properties );
		this.sideNav.set( this.pageData.routing );
		this.componentPageTitle.title = this.title;
		this.onRow();
		this.isChanged.set( false );//a NEW row, and the router reuses this page across ':slug' - an edit abandoned on the
		//previous one left Save live over values nobody had touched.  Safe here: the dirty-check effects only run after
		//#load returns, and they raise the flag again if the freshly loaded row really does differ from what is on screen.
		this.isLoading.set( false );
	}

	async onSubmitClick(){
		try{
			const answer = await this.ql.mutate<unknown>( this.upsert().mutation(this.row) );
			this.afterMutate();
			this.saved( answer );
			this.router.navigate( ['..'], {relativeTo: this.route} );
		}
		catch( e ){
			this.saveFailed( e );
		}
	}
	onCancelClick(){ this.router.navigate( ['..'], {relativeTo: this.route} ); }

	//The soft delete every page under a ql collection gets for free:  the generic `delete<Type>`/`restore<Type>` mutations
	//(Introspection.cpp advertises them per table), which stamp/clear `deleted` rather than removing the row.  Up here for
	//the same reason as the save/cancel pair - user-detail and client-detail each carried a copy of it, and the pages that
	//had no copy had no Delete at all.  A page opts in by putting the button in its template.
	async onDeleteClick(){
		const restore = this.isDeleted;
		const warning = restore ? undefined : this.deleteWarning;
		if( warning && !await confirm(this.dialog, {title: `Delete ${this.row.name ?? this.row.slug}?`, message: warning, confirm: "Delete", destructive: true}) )
			return;
		try{
			await this.ql.mutate( `${restore ? "restore" : "delete"}${this.row.type}(id:${this.row.id})` );
			this.afterMutate();
			this.router.navigate( ['..'], { relativeTo: this.route } );
		}catch( e ){
			this.snackbar.exception( `${restore ? "Restore" : "Delete"} failed.`, e );
		}
	}
	get isDeleted():boolean{ return this.row?.deleted!=null; }//only populated when show-deleted is on - the query drops the column otherwise
	get isNew():boolean{ return !this.row?.id; }//nothing to delete until the row has been saved

	//Purge is the hard delete `delete` is not:  the row is gone, with no `deleted` stamp to restore from.  Offered only on a
	//row that is ALREADY soft-deleted - reaching it means passing through Delete and the show-deleted view first, so nothing
	//live is one click from destruction - and behind a confirmation naming the row.  A page opts in via its template.
	async onPurgeClick(){
		const name = this.row.name ?? this.row.slug;
		if( !await confirm(this.dialog, {title: `Purge ${name}?`, message: `${name} will be permanently removed. This cannot be undone - a purged row has no Restore.${this.purgeWarning ? `  ${this.purgeWarning}` : ""}`, confirm: "Purge", destructive: true}) )
			return;
		try{
			await this.ql.mutate( `purge${this.row.type}(id:${this.row.id})` );
			this.afterMutate();
			this.router.navigate( ['..'], { relativeTo: this.route } );
		}catch( e ){
			this.snackbar.exception( "Purge failed.", e );
		}
	}

	protected abstract get ctor():new (item:any)=>T;//a constructor cannot be reached through T, and a subclass field would initialise too late for #load
	protected abstract upsert():T;//the edited row to save - the one thing every page assembles differently
	protected abstract onRow():void;//per-page state off the freshly loaded `row`
	protected saveFailed( e:unknown ):void{ this.snackbar.exception( "Save failed.", e ); }//a page that says a refusal on its form (CalendarDetail)
	protected saved( _answer:unknown ):void{}//the save's answer, for a page whose server says more than the row (OeeMachineDetail's warnings)
	protected get deleteWarning():string|undefined{ return undefined; }//what a Delete costs beyond the row, which it then confirms with:  none, and a Delete is one click, as a Restore undoes it
	protected get purgeWarning():string{ return ""; }//the same for the Purge's confirmation, after its own words
	protected afterMutate():void{}//a save, delete, restore or purge landed - for a page whose row something else caches (ClientDetail, reviews/m3-closing.md #5)
	protected get onlyPropertiesTab():boolean{ return !this.row.id; }
	//The labels of the tabs the row shows, in order, for a page whose rows hide some:  it keeps the tab it was left on by its label,
	//as an index names another tab on a row that hides one before it (reviews-issue/760-read-only-flow.md #1), and opens the first
	//where the row hides that one.  It reads signals alone, so the tab follows as one shows or goes.  Undefined keeps the index.
	protected get tabs():readonly string[]|undefined{ return undefined; }
	//shows a tab of `tabs` by its label, kept as a click's is
	protected selectTab( label:string ):void{
		this.#keepTab( label );
		const index = this.tabs?.indexOf( label ) ?? -1;
		if( index>=0 )
			this.tabIndex.set( index );
	}
	#keepTab( label:string ):void{
		this.#tabLabel.set( label );
		if( this.row && !this.onlyPropertiesTab )
			this.#prefs.setTabLabel( this.#tabKey, label );
	}
	#storedTab():number{
		const tabs = this.tabs;
		return tabs ? Math.max( 0, tabs.indexOf(this.#tabLabel()) ) : untracked( ()=>this.#prefs.tabIndex(this.#tabKey) );
	}
	protected get title():string{ return this.row.name; }

	//A signal behind the accessor:  the router reuses a page across ':slug', and in this zoneless app a tab's template that
	//reads a plain field - Effective rights' [holder]="{groupId: group.id}" - was never checked again, so a sibling's page
	//kept the last record's rights (found walking reviews-issue/252-effective-rights-group.md #6).
	get row():T{ return this.#row(); }
	set row( row:T ){ this.#row.set( row ); }
	#row = signal<T>( undefined as any );
	pageData!:DetailResolverData<T>;
	get schema(){ return this.pageData.schema; }
	get id(){ return this.row.id; }
	isChanged = signal<boolean>( false );
	isLoading = signal<boolean>( true );
	properties = signal<Partial<T>>( null as any );
	sideNav = model.required<RouteItem>();
	readonly tabIndex:WritableSignal<number>;
	readonly #tabKey:string;
	readonly #tabLabel:WritableSignal<string>;
	#prefs = inject( LocalPrefs );
	abstract ql:IGraphQL;

	protected route = inject( ActivatedRoute );
	protected router = inject( Router );
	protected componentPageTitle = inject( ComponentPageTitle );
	protected snackbar = inject( SnackbarService );
	protected dialog = inject( MatDialog );
}