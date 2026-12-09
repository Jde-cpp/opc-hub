import { computed, signal } from '@angular/core';
import { Sort } from '@angular/material/sort';
import { LocalPrefs, ProfileStore } from 'jde-spa';
import type { TableSettings } from '../../services/ql-list-resolver';//type-only: ql-list-resolver imports this file
import { verify } from '../../utils/utils';
import { TableSchema } from './schema/table-schema';
import { SliceValue } from './slice';
import { View, ViewSerializedArgs, ViewType, ViewClass } from './view';

//State of the moment of a set's views, kept in the browser beside the drafts under `name`:  by the view's key, with the column
//it is of, which it holds for.  `reads` tells a stored value from what a hand, or an older build, left there.
type Kept<T> = { field:string, value:T };
class Beside<T>{
	constructor( readonly name:string, readonly reads:( value:unknown )=>boolean ){}
	readonly all = signal<ReadonlyMap<string,Kept<T>>>( new Map() );
	//the view's, where it is of `field`
	of( id:string, field:string|undefined ):T|undefined{
		const kept = this.all().get( id );
		return kept && field && kept.field==field ? kept.value : undefined;
	}
	set( id:string, kept:Kept<T>|undefined ):void{
		const all = new Map( this.all() );
		if( kept )
			all.set( id, kept );
		else
			all.delete( id );
		this.all.set( all );
	}
	clear():void{
		if( this.all().size )
			this.all.set( new Map() );
	}
}
const isSliceValue = ( value:unknown ):boolean=>value===null || ["string", "number", "boolean"].includes( typeof value );
const isKeys = ( value:unknown ):boolean=>Array.isArray( value ) && value.every( k=>typeof k=="string" );
const noKeys:ReadonlySet<string> = new Set();
const lone = "";//what the fallback's draft is kept under, here alone:  no view's key, which is never empty
const lengthOf = ( name:string ):number=>[...name].length;//a name's length in characters, not UTF-16 units:  an emoji is one

export type ViewSetOptions<V extends View> = {
	type:ViewClass<V>;//every view is re-made as this, so a subclass keeps its query()/apply() whatever class it is handed
	key:string;//the LocalPrefs owner of the selected view's key and, under the user's key, of the drafts
	viewsKey?:string;//the profile row of the index, a view's row under it as `/<its key>` - `<key>/views` when unset
	profileStore:ProfileStore;
	prefs:LocalPrefs;
	settings?:TableSettings;//the route's, which toJson leaves out of a saved view
	offered?:( view:View )=>boolean;//false for a view this host does not show - a pick list's, of deleted rows.  It stays in the set, and in what is written.  Asked of a view as saved:  its draft shows wherever it does.  Over View, not V:  on V a ViewSet<NodeView> would be no ViewSet<View>, which the toolbar takes.
};

//The views a list offers, and the rules QLList, LogDetail, NodeChildren and the watch list share for them.
//They are the user's saved views, in the user's order, or - while none is saved - the route's own, a starting set:  the first
//change saved, an edit, a rename, a move or a deletion, keeps the whole set as the user's, and deleting the last shows the route's
//again.  A view is known by its key, its name folded (View.key, views spec *Names*):  a name is one view's within the set,
//whatever its case, so a rename to another's is refused, and a copy takes the next free one.
//A control changes a view by replacing it with its draft, an Adhoc twin under its key that takes the view's place among the
//views:  one a view at most, kept when its tab is left, written over its view by a Save and dropped by a Discard, or by a change
//that leaves it showing what its view does.  The drafts are the
//browser's:  a draft changed is written to LocalPrefs under the user's key and the set's, by its view's key and without the name,
//which is the view's, the entry's other keys left as another tab or a pick list wrote them;  a Save or a Delete takes the draft out of it
//once the profile holds the change, so a failed write leaves it for a reload.  A read of the profile puts back those whose view is
//still there and that show something else.  LocalPrefs names no user, and on a shared station one user's draft must not open on
//another's view of its name.  Signed out, or the profile unread, a draft is kept here alone.  The drafts are the user's they
//were made for:  another user's are off screen from the moment that user signs in, and go with the next change.
//The profile holds a row per view, `<viewsKey>/<its key>`, and the index, the keys in tab order, at `<viewsKey>`.  A change
//writes the rows it changed, then the index, then deletes the rows it removed, so the index never names a row that is not there:
//a rename to another key is a row written and a row deleted, and one that changes the name's case alone its one row written.
//A row the read found the index did not name, which another tab's rename or deletion left, is deleted after the next change's
//writes, once a fresh read of the index names it no more.  A change's writes wait for the last change's, and say what the set
//is by then, so two changes made together leave the two agreeing.
//Where the profile could not be read the route's views show, and every change is refused with the read's error until a read
//succeeds, which the next change tries first:  a first save writes every row, and must not write them over a set it has not seen.
//So too for a read made for another:  someone signed in since, the next change reads for them first.  Signed out, a change is made
//here alone, and the next one signed in writes it too.
//The array is only ever replaced, so whatever reads current() sees the change, and the host re-queries or, where its rows are a
//computed of current(), does nothing.  A change takes `shown`, called where it puts another view on screen:  at once, or - the
//profile still to be read - once the read lands, so a tab picked in the meantime is not taken for it.  The selected view's key
//is kept in LocalPrefs, per browser, as it is picked.
//The slice (views spec *Slice by*):  the column is the view's, saved with it as any change is, and the value the rows are narrowed
//to is the browser's - kept beside the drafts, under the same key and by the view's key with the column it is a value of, and
//never in a view's row.  It holds while the view is sliced by that column, and goes with its view.
//The groups (views spec *Group by*):  the group column and the sums are the view's, and the groups collapsed are the browser's, kept
//as the slice's value is, by the view's key with the column they are values of.  A rename moves a view's draft and what is kept
//beside it to its new key:  in the browser under the new key at once, and out from under the old once the profile holds the
//change, so a reload finds them under whichever key the profile holds.
export class ViewSet<V extends View>{
	constructor( options:ViewSetOptions<V> ){
		this.#type = options.type;
		this.#key = options.key;
		this.#viewsKey = options.viewsKey ?? `${options.key}/views`;
		this.#profileStore = options.profileStore;
		this.#prefs = options.prefs;
		this.#settings = options.settings;
		this.#offered = options.offered;
		this.canSlice = options.settings?.canSlice ?? true;
	}
	//The route's views and the profile's over them, once the profile is read - nothing shows before.  A failed read is not a
	//failed load:  the list opens on the route's views.
	async load( route:V[], schema:TableSchema ):Promise<void>{
		const read = this.#profileStore.loadRows( this.#viewsKey );
		await read.catch( ()=>{} );
		this.reset( route, schema );
		try{
			this.#take( await read );
		}
		catch( e ){
			console.warn( `The views of '${this.#key}' could not be read - the list's own are shown.`, e );
		}
	}
	//the route's views alone, on the remembered one, the profile unread:  a change reads it first
	reset( route:V[], schema:TableSchema ){
		const repeated = route.find( (view, i)=>route.findIndex( v=>v.key==view.key )!=i );//a config error, as a filter the route cannot read
		verify( !repeated, `The views of '${this.#key}' have two named '${repeated?.name}'.` );
		this.#route = route;
		this.#schema = schema;
		this.#members = route;
		this.#saved = this.#known = false;
		this.#fallback = undefined;
		this.#drafts.clear();
		this.#clearBeside();
		this.#draftsFor.set( this.#profileStore.userKey );
		this.#selected = this.#prefs.view( this.#key );
		this.#publish();
	}

	//the view's draft:  `view` in its place, under its view's name.  One that shows what its view does is no draft.
	show( view:View ){
		this.#claim();
		const id = this.#id( view );
		const twin = this.#type.copy( view );
		twin.type = ViewType.Adhoc;
		const of = id==lone ? this.#fallback : this.#members.find( v=>v.key==id );
		if( of )
			twin.name = of.name;
		if( of && View.alike(twin, of) )
			this.#drafts.delete( id );
		else
			this.#drafts.set( id, twin );
		this.#selected = id;
		this.#publish();
		this.#store( [id] );
	}
	//the view shown, changed on its draft
	edit( change:( draft:V )=>void ){
		const view = this.#type.copy( this.current() );
		change( view );
		this.show( view );
	}
	sort( sort:Sort ){
		this.edit( view=>view.sortFirst(sort) );
	}
	//the view as it was saved, its draft dropped.  false where it has none.
	discard( view:View ):boolean{
		this.#claim();
		const id = this.#id( view );
		if( !this.#drafts.delete(id) )
			return false;
		this.#publish();
		this.#store( [id] );
		return true;
	}
	//The value the view shown is narrowed to, of its slice column:  undefined for none, null for the rows with no value.  Another
	//user's is off screen, as the drafts are.
	readonly slice = computed<SliceValue|undefined>( ()=>{
		const view = this.current();
		return view && this.#ownsDrafts() ? this.#held.of( this.#id(view), view.sliceBy ) : undefined;
	} );
	//the drafts, and what is kept beside them, are whoever is signed in's, or nobody's
	#ownsDrafts():boolean{
		const owner = this.#draftsFor();
		return owner===undefined || owner==this.#profileStore.userKey;
	}
	//the panel's click:  nothing where the view is not sliced
	setSlice( value:SliceValue|undefined ):void{
		const view = this.current();
		if( !view?.sliceBy )
			return;
		this.#claim();
		this.#held.set( this.#id(view), value===undefined ? undefined : {field: view.sliceBy, value} );
		this.#storeBeside( this.#held, this.#id(view) );
	}
	//The view shown as a host reads its rows with it:  itself, or - narrowed - a copy that carries the value (View.slice).  The one
	//way a value reaches the rows, whether a host queries them or holds them.
	readonly sliced = computed<V>( ()=>{
		const view = this.current(), value = this.slice();
		if( value===undefined )
			return view;
		const y = this.#type.copy( view );
		y.slice = value;
		return y;
	} );
	//The view shown sliced by `name`, or by none, on its draft:  `Slice by`, the panel's column and `Slice by this field`.  false
	//where it already is.
	setSliceBy( name:string|undefined ):boolean{
		if( name==this.current().sliceBy )
			return false;
		this.edit( view=>{ view.sliceBy = name; } );
		return true;
	}
	//The view shown grouped by `name`, or by none, on its draft:  `Group by` and `Group by this field`.  false where it already is.
	setGroupBy( name:string|undefined ):boolean{
		if( name==this.current().groupBy )
			return false;
		this.edit( view=>view.setGroupBy(name) );
		return true;
	}
	//the groups of the view shown that are collapsed, by their keys (GroupHeader.key):  another user's are off screen, as the drafts are
	readonly collapsed = computed<ReadonlySet<string>>( ()=>{
		const view = this.current();
		const keys = view && this.#ownsDrafts() ? this.#folded.of( this.#id(view), view.groupBy ) : undefined;
		return keys ? new Set( keys ) : noKeys;
	} );
	//a group's chevron:  nothing where the view is not grouped
	toggleGroup( key:string ):void{
		const view = this.current();
		if( !view?.groupBy )
			return;
		this.#claim();
		const keys = this.collapsed().has( key ) ? [...this.collapsed()].filter( k=>k!=key ) : [...this.collapsed(), key];
		this.#folded.set( this.#id(view), keys.length ? {field: view.groupBy, value: keys} : undefined );
		this.#storeBeside( this.#folded, this.#id(view) );
	}
	//false for an index that is not there
	select( index:number ):boolean{
		const selected = this.views()[index];
		if( !selected )
			return false;
		this.#selected = this.#id( selected );
		this.#publish();
		this.#remember();
		return true;
	}
	//The toolbar's Save:  the view's draft over it, as the draft stands once the change is made - the profile may be read first, and
	//the draft changed meanwhile.  Nothing where it has none by then.  A pick list's fallback, which is no view of the set, is added
	//after the last, under its name or - the set having it - the next free.  The returned promise is the profile's writes;  the views
	//have changed when it is returned, unless the profile is still to be read.
	saveDraft( view:View, shown?:()=>void ):Promise<void>{
		const id = this.#id( view );
		let added:string|undefined;
		return this.#change( shown, ()=>{
			const draft = this.#drafts.get( id );
			if( !draft )
				return;
			const saved = this.#type.copy( draft );
			saved.type = ViewType.User;
			this.#drafts.delete( id );
			const views = [...this.#members];
			const at = views.findIndex( v=>v.key==id );
			if( at<0 ){
				if( this.#has(saved.key) )
					saved.name = this.#numbered( ViewSet.#stem(saved.name), 2 );
				added = saved.key;
				this.#moveBeside( id, added );
				views.push( saved );
			}
			else
				views[at] = saved;
			this.#selected = saved.key;
			this.#set( views );
		}, ()=>{
			this.#store( [id] );
			if( added!==undefined )
				this.#storeBesides( [added] );
		} );
	}
	//A copy of the view as the user's, after it and shown, under its name less a number that ends it and the lowest from 2 that is
	//free:  the menu's Duplicate.  The view as saved, not its draft, which stays its view's.
	duplicate( view:View, shown?:()=>void ):Promise<void>{
		const id = this.#id( view );
		return this.#change( shown, ()=>{
			const at = this.#members.findIndex( v=>v.key==id );
			const copy = this.#type.copy( this.#members[at] ?? view );
			copy.name = this.#numbered( ViewSet.#stem(copy.name), 2 );
			this.#insert( copy, at<0 ? this.#members.length : at+1 );
		} );
	}
	//`+ New view`:  a copy of the view shown, its draft's changes included, after the last and named *View N*, N the number of views
	//and one more, raised until the name is free.  The draft stays its view's.
	add( shown?:()=>void ):Promise<void>{
		return this.#change( shown, ()=>{
			const copy = this.#type.copy( this.current() );
			copy.name = this.#numbered( "View", this.#members.length+1 );
			this.#insert( copy, this.#members.length );
		} );
	}
	//Delete has a view to take:  one of the set, its draft with it, and not the one view of a set that is still the route's, which
	//would come straight back.
	canRemove( view:View ):boolean{
		return this.#has( this.#id(view) ) && ( this.#saved || this.#members.length>1 );
	}
	//Why the view cannot be named `name`:  it is blank or too long, or another view of the set has it, whatever its case.
	//Undefined where it can.
	refusal( view:View, name:string ):string|undefined{
		name = name.trim();
		if( !name )
			return "A view needs a name.";
		if( lengthOf(name)>View.maxName )
			return `A view's name is at most ${View.maxName} characters.`;
		if( this.#tooLong(name) )
			return "That name is too long to save.";
		const other = this.#members.find( v=>v.key==View.key(name) );
		return other && other.key!=view.key ? `A view named "${other.name}" is already here.` : undefined;
	}
	//The view and its draft, which has no name of its own, as `name`:  THROWS where it is refused.  Under another key, what the
	//browser keeps of the view is written under it at once and taken from the old once the profile holds the change:  a write
	//that fails part way may have left the profile holding either.
	rename( view:View, name:string, shown?:()=>void ):Promise<void>{
		const from = this.#id( view );
		name = name.trim();
		const to = View.key( name );
		return this.#change( shown, ()=>{
			const at = this.#members.findIndex( v=>v.key==from );
			if( at<0 )
				return;
			const why = this.refusal( this.#members[at], name );
			if( why )
				throw new Error( why );
			const named = ( v:V )=>{ const y = this.#type.copy( v ); y.name = name; return y; };
			const views = [...this.#members];
			views[at] = named( views[at] );
			const draft = this.#drafts.get( from );
			if( draft ){
				this.#drafts.delete( from );
				this.#drafts.set( to, named(draft) );
			}
			if( to!=from ){
				this.#moveBeside( from, to );
				if( this.#selected==from )
					this.#selected = to;
			}
			this.#set( views );
			if( to!=from ){
				this.#store( [to] );
				this.#storeBesides( [to] );
			}
		}, ()=>{
			if( to!=from ){
				this.#store( [from, to] );
				this.#storeBesides( [from, to] );
			}
		} );
	}
	//to the place `to` among the set's views
	move( view:View, to:number, shown?:()=>void ):Promise<void>{
		const id = this.#id( view );
		return this.#change( shown, ()=>{
			const from = this.#members.findIndex( v=>v.key==id );
			to = Math.max( 0, Math.min(to, this.#members.length-1) );
			if( from<0 || from==to )
				return;
			const views = [...this.#members];
			views.splice( to, 0, ...views.splice(from, 1) );
			this.#set( views );
		} );
	}
	//The view and its draft, at once:  the next copy can take the name.  The selection stays where it survived, and the last view
	//taken shows the route's again.
	remove( view:View, shown?:()=>void ):Promise<void>{
		const id = this.#id( view );
		return this.#change( shown, ()=>{
			if( !this.#has(id) )
				return;
			this.#drafts.delete( id );
			this.#moveBeside( id, undefined );
			this.#set( this.#members.filter( v=>v.key!=id ) );
		}, ()=>{
			this.#store( [id] );
			this.#storeBesides( [id] );//as its draft:  a failed write leaves it for a reload
		} );
	}

	//A change to the set:  made at once, and its writes queued, `landed` called once they are done.  Where the profile is still to
	//be read the read comes first, and the change is made once it succeeds - unless it found the user's own views, since the change
	//was made to the route's, which puts those on screen.  A change that throws - a rename refused - is not made, and rejects.
	#change( shown:( ()=>void )|undefined, change:()=>void, landed?:()=>void ):Promise<void>{
		const known = this.#isRead, generation = this.#generation;
		const make = ()=>{
			const before = this.current();
			change();
			if( this.current()!==before )
				shown?.();
		};
		if( known ){
			try{
				make();
			}
			catch( e ){
				return Promise.reject( e );
			}
		}
		const turn = this.#queue.catch( ()=>{} ).then( async ()=>{
			if( !known ){
				if( !this.#isRead )
					await this.#read();
				if( this.#generation!=generation ){
					shown?.();
					throw new Error( "Your saved views have been read:  make the change again." );
				}
				make();
			}
			await this.#write();
			landed?.();
		} );
		this.#queue = turn;
		return turn;
	}
	//Read for whoever is signed in.  Signed out there is nobody to read for, and a read would answer no rows.
	get #isRead():boolean{
		const user = this.#profileStore.userKey;
		return this.#known && ( !user || user==this.#reader );
	}
	//THROWS where the read fails or a row cannot be made a view of:  the set is then not known, and nothing is written over it
	async #read():Promise<void>{
		this.#take( await this.#profileStore.loadRows( this.#viewsKey ) );
	}
	//The profile's rows:  the views the index names that have a row, in its order.  A row the index does not name is a stray, and
	//one whose name is an earlier row's, which only a hand wrote, is left out:  the next change deletes both.
	#take( rows:Map<string,string> ):void{
		const index = rows.get( this.#viewsKey );
		const keys:unknown = index ? JSON.parse( index ) : [];
		const saved:V[] = [], read = new Set<string>();
		for( const key of new Set( Array.isArray(keys) ? keys.filter( k=>typeof k=="string" && k ) as string[] : [] ) ){
			const json = rows.get( this.#rowKey(key) );
			if( json===undefined )
				continue;
			read.add( key );
			const view = this.#type.fromJson( JSON.parse(json), this.#schema, this.#route[0] );
			if( !saved.some( v=>v.key==view.key ) )
				saved.push( view );
		}
		const reader = this.#profileStore.userKey, replaced = saved.length>0 || this.#saved, owner = this.#draftsFor();
		if( replaced || ( owner!==undefined && owner!=reader ) ){//of the set replaced, or another user's.  One made signed out, or before the read, is kept.
			this.#drafts.clear();
			this.#clearBeside();
		}
		this.#draftsFor.set( reader );
		this.#known = true;
		this.#reader = reader;
		this.#written = read;
		const under = `${this.#viewsKey}/`;
		this.#strays = new Set( [...rows.keys()].filter( url=>url.startsWith(under) ).map( url=>url.slice(under.length) ).filter( key=>!read.has(key) ) );
		if( replaced ){
			++this.#generation;
			this.#saved = saved.length>0;
			this.#members = this.#saved ? saved : this.#route;//none saved, over a set that was:  the last user's, not this one's
			this.#selected = this.#prefs.view( this.#key );
		}
		this.#restoreDrafts();
		for( const kept of this.#beside )
			this.#restoreBeside( kept );
		this.#publish();
	}
	//The drafts are the user's they were made for, or nobody's, made signed out, which whoever signs in takes.  Another user's go
	//before a draft is changed:  `views` has kept them off screen since that user signed in.
	#claim():void{
		const user = this.#profileStore.userKey, owner = this.#draftsFor();
		if( owner!==undefined && owner!=user ){
			this.#clearBeside();
			if( this.#drafts.size ){
				this.#drafts.clear();
				this.#publish();
			}
		}
		this.#draftsFor.set( user );
	}
	//the browser's entry of the drafts:  none signed out, or while the profile is unread, when a draft's name may be another set's
	get #draftsKey():string|undefined{
		const user = this.#reader;
		return this.#known && user && user==this.#profileStore.userKey ? `${user}/${this.#key}` : undefined;
	}
	//The browser's drafts of the set's views, under those made here, which are written to it.  One whose view is gone, that can no
	//longer be made a view of, or that shows what its view does, is dropped, here and there.  It is written only where that changed it.
	#restoreDrafts():void{
		const owner = this.#draftsKey;
		if( !owner )
			return;
		const stored = this.#prefs.get<Record<string,unknown>>( owner, ViewSet.#draftsName, {} ) ?? {};//a JSON null, which get() returns as it is, written in by hand
		const restored = new Set<string>(), dropped:string[] = [];
		for( const [key, json] of Object.entries(stored) ){
			if( this.#drafts.has(key) )
				continue;
			const of = this.#members.find( v=>v.key==key );
			const draft = of && this.#readDraft( json, of );
			if( draft ){
				this.#drafts.set( key, draft );
				restored.add( key );
			}
			else
				dropped.push( key );
		}
		const unstored = [...this.#drafts.keys()].filter( k=>!restored.has(k) );
		if( dropped.length || unstored.some( k=>k!=lone ) )
			this.#store( [...dropped, ...unstored] );
	}
	//the stored draft of `of`, undefined where it is none:  unreadable, or showing what its view does
	#readDraft( json:unknown, of:V ):V|undefined{
		try{
			const draft = this.#type.fromJson( json as ViewSerializedArgs, this.#schema, this.#route[0] );
			draft.name = of.name;
			draft.type = ViewType.Adhoc;
			return View.alike( draft, of ) ? undefined : draft;
		}
		catch( e ){
			console.warn( `A draft of '${this.#key}' could not be read - dropped.`, e );
			return undefined;
		}
	}
	//The drafts of the views of `ids` as they are here, into the browser's entry:  the others as it holds them, which another tab,
	//or a pick list of the set's, may have written since this one read it.
	#store( ids:string[] ):void{
		const owner = this.#draftsKey;
		if( !owner )
			return;
		const stored = { ...this.#prefs.get<Record<string,unknown>>( owner, ViewSet.#draftsName, {} ) };
		for( const id of ids.filter( k=>k!=lone ) ){//not the fallback's, which is no view's
			const draft = this.#drafts.get( id );
			if( draft )
				stored[id] = {...draft.toJson(this.#settings), name: undefined};
			else
				delete stored[id];
		}
		this.#prefs.set( owner, ViewSet.#draftsName, Object.keys(stored).length ? stored : null );
	}
	//The browser's entry of `kept` for the set's views, under what was chosen here, which is written to it.  One whose view is gone,
	//or that is no column and value, is dropped.  It is written only where that changed it.
	#restoreBeside<T>( kept:Beside<T> ):void{
		const owner = this.#draftsKey;
		if( !owner )
			return;
		const stored = this.#prefs.get<Record<string,unknown>>( owner, kept.name, {} ) ?? {};
		const all = new Map( kept.all() );
		for( const [key, json] of Object.entries(stored) ){
			const entry = json as Partial<Kept<T>>|null;
			if( typeof entry?.field=="string" && kept.reads( entry.value ) && !all.has(key) && this.#has(key) )
				all.set( key, {field: entry.field, value: entry.value!} );
		}
		kept.all.set( all );
		const written = Object.fromEntries( [...all].filter( ([id])=>id!=lone ) );
		if( JSON.stringify(written)!=JSON.stringify(stored) )
			this.#prefs.set( owner, kept.name, Object.keys(written).length ? written : null );
	}
	//`kept` of the view of `id` as it is here, into the browser's entry, the others as it holds them
	#storeBeside<T>( kept:Beside<T>, id:string ):void{
		const owner = this.#draftsKey;
		if( !owner || id==lone )//not the fallback's, which is no view's
			return;
		const stored = { ...this.#prefs.get<Record<string,unknown>>( owner, kept.name, {} ) };
		const entry = kept.all().get( id );
		if( entry )
			stored[id] = entry;
		else
			delete stored[id];
		this.#prefs.set( owner, kept.name, Object.keys(stored).length ? stored : null );
	}
	//what is kept of `from` as `to`'s, or - `to` undefined - dropped, here alone:  #storeBesides writes it to the browser
	#moveBeside( from:string, to:string|undefined ):void{
		for( const kept of this.#beside ){
			const entry = kept.all().get( from );
			if( !entry )
				continue;
			kept.set( from, undefined );
			if( to!==undefined )
				kept.set( to, entry );
		}
	}
	#storeBesides( ids:string[] ):void{
		for( const kept of this.#beside )
			ids.forEach( id=>this.#storeBeside(kept, id) );
	}
	#clearBeside():void{ this.#beside.forEach( kept=>kept.clear() ); }
	//The set as this turn starts:  its rows, then the index, then the rows no longer in it, ProfileStore skipping what it already
	//holds.  A later change's view is named only by the index of its own turn, which has written its row.  A failed write leaves the
	//store not knowing what the server holds, so the next change makes it again.
	async #write():Promise<void>{
		if( this.#profileStore.userKey!=this.#reader )//signed out since the read
			return;
		const rows = new Map<string,string>( this.#saved ? this.#members.map( v=>[v.key, this.#json(v)] ) : [] );
		for( const key of rows.keys() )
			this.#written.add( key );//before the write:  one that failed may have landed
		await Promise.all( [...rows].map( ([key, json])=>this.#profileStore.save(this.#rowKey(key), json) ) );
		await this.#profileStore.save( this.#viewsKey, rows.size ? JSON.stringify( [...rows.keys()] ) : null );//none saved:  no index row
		await Promise.all( [...this.#written].filter( key=>!rows.has(key) ).map( async key=>{
			await this.#profileStore.save( this.#rowKey(key), null );
			this.#written.delete( key );
		} ) );
		await this.#sweep( rows );
	}
	//The strays, but those the set has a row for now:  deleted where a fresh read of the index does not name them, so a row another
	//tab has written and whose index it has written since stays.  With no index the rows may be another tab's first save's.
	async #sweep( rows:Map<string,string> ):Promise<void>{
		for( const key of rows.keys() )
			this.#strays.delete( key );
		if( !this.#strays.size )
			return;
		const index = await this.#profileStore.load<unknown>( this.#viewsKey, undefined, true );
		if( !Array.isArray(index) )
			return;
		await Promise.all( [...this.#strays].map( async key=>{
			if( !index.includes(key) )
				await this.#profileStore.save( this.#rowKey(key), null );
			this.#strays.delete( key );
		} ) );
	}
	#rowKey( key:string ):string{ return `${this.#viewsKey}/${key}`; }
	#json( view:V ):string{ return JSON.stringify( view.toJson(this.#settings) ); }
	//what the set knows `view` by:  its key, or - the fallback, which is no view of the set - none
	#id( view:View ):string{ return this.#lone ? lone : view.key; }
	#has( key:string ):boolean{ return this.#members.some( v=>v.key==key ); }
	#tooLong( name:string ):boolean{ return lengthOf(name)>View.maxName || this.#rowKey( View.key(name) ).length>ViewSet.#maxRowKey; }
	//a name less the number that ends it:  what a copy of its view is numbered from
	static #stem( name:string ):string{ return name.replace( /\s+\d+$/, "" ) || name; }
	//`stem` and the lowest number from `from` that make a name no view of the set has, the stem cut where the name would be too long
	#numbered( stem:string, from:number ):string{
		for( let n = from; ; ++n ){
			const letters = [...stem];
			let name = `${stem} ${n}`;
			while( letters.length>1 && this.#tooLong(name) ){
				letters.pop();
				name = `${letters.join( "" ).trimEnd()} ${n}`;
			}
			if( !this.#has( View.key(name) ) )
				return name;
		}
	}
	#insert( copy:V, at:number ):void{
		copy.type = ViewType.User;
		const views = [...this.#members];
		views.splice( at, 0, copy );
		this.#selected = copy.key;
		this.#set( views );
	}
	//The set replaced, and so the user's - or the route's again where none is left.  A view the change left alone is the object it
	//was, so a host re-reads its rows only where the view on screen is another.
	#set( views:V[] ){
		this.#saved = views.length>0;
		this.#members = this.#saved ? views : this.#route;
		this.#publish();
		this.#remember();
	}
	//The views shown:  the set's the host offers, each under its draft, on the selected one or else the first.  A draft is not asked
	//about:  the filter box shows what it holds, and a pick list's fixed terms keep the deleted rows out whatever it filters on.  Where
	//the host offers none of them it is the route's default view alone, the fallback, which is no view of the set, so a Save adds it.
	#publish(){
		let views = this.#offered ? this.#members.filter( this.#offered ) : [...this.#members];
		this.#lone = !views.length && this.#route.length>0;
		if( this.#lone ){
			this.#fallback ??= this.#type.copy( this.#route[0] );
			views = [this.#fallback];
		}
		const index = Math.max( views.findIndex( v=>this.#id(v)==this.#selected ), 0 );
		this.#bare.set( views );
		this.#shown.set( views.map( v=>this.#drafts.get( this.#id(v) ) ?? v ) );
		this.#index.set( index );
		this.#selected = views[index] ? this.#id( views[index] ) : lone;
	}
	#remember(){
		if( this.#selected!=lone )//not the fallback:  a pick list that offers none of the set leaves the list's own memory alone
			this.#prefs.setView( this.#key, this.#selected );
	}

	#shown = signal<V[]>( [] );//the views, each under its draft
	#bare = signal<V[]>( [] );//the views as saved:  shown while the drafts are another user's
	#index = signal<number>( 0 );
	readonly views = computed<V[]>( ()=>{
		const owner = this.#draftsFor();
		return owner===undefined || owner==this.#profileStore.userKey ? this.#shown() : this.#bare();
	} );
	readonly index = this.#index.asReadonly();
	readonly current = computed<V>( ()=>this.views()[this.#index()] );
	//the route's default view - what a view's filters are compared with to say they narrowed the list, whichever tab is first
	get routeDefault():V|undefined{ return this.#route[0]; }
	#route:V[] = [];
	#schema!:TableSchema;
	#members:V[] = [];//the set in tab order, the views not offered among them:  the user's, or the route's while none is saved
	#saved = false;//the set is the user's
	#drafts = new Map<string,V>();//by its view's key, the fallback's under none
	#draftsFor = signal<string|undefined>( undefined );//whose they are:  undefined made signed out
	static readonly #draftsName = "drafts";
	#held = new Beside<SliceValue>( "slices", isSliceValue );//the values the views are narrowed to
	#folded = new Beside<string[]>( "collapsed", isKeys );//the groups collapsed, by their keys
	#beside:Beside<any>[] = [this.#held, this.#folded];
	readonly canSlice:boolean;//the host's list can be sliced (TableSettings.canSlice)
	#fallback:V|undefined;
	#lone = false;//the fallback is what shows
	#selected = lone;//the key of the view shown
	#known = false;//the profile's rows were read
	#reader:string|undefined;//for whom:  undefined signed out
	#generation = 0;//of the set a read put in the route's place
	#written = new Set<string>();//the keys whose rows the profile may hold, which a removal deletes.  A row the read found no index entry for is not among them.
	#strays = new Set<string>();//the keys of the rows under the index that the read found it did not name, which #sweep deletes
	static readonly #maxRowKey = 256;//`profiles.url`'s length
	#queue:Promise<void> = Promise.resolve();
	readonly #type:ViewSetOptions<V>["type"];
	readonly #key:string;
	readonly #viewsKey:string;
	readonly #profileStore:ProfileStore;
	readonly #prefs:LocalPrefs;
	readonly #settings:TableSettings|undefined;
	readonly #offered:ViewSetOptions<V>["offered"];
}