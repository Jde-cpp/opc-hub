import { Service, WritableSignal, effect, inject, signal } from '@angular/core';

//Per-browser preferences, never the server's - the navbar's breadcrumb switch and the tab and view a page was left on.  Each is
//`<owner>/<name>` in localStorage, as JSON.  What follows the user between browsers is ProfileStore's.
@Service()
export class LocalPrefs{
	//the default for a value that isn't JSON - one edited by hand, or written by something else - not a throw that fails the page (420 #13)
	get<T>( owner:string, name:string, defaultValue:T ):T{
		const item = localStorage.getItem( this.#key(owner, name) );
		if( item==null )
			return defaultValue;
		try{
			return JSON.parse( item ) as T;
		}
		catch{
			console.warn( `localStorage '${this.#key(owner, name)}' is not JSON:  the default is used.` );
			return defaultValue;
		}
	}
	//null removes it
	set<T>( owner:string, name:string, value:T|null ):void{
		const key = this.#key( owner, name );
		if( value==null )
			localStorage.removeItem( key );
		else
			localStorage.setItem( key, JSON.stringify(value) );
	}
	tabIndex( owner:string ):number{ return this.get( owner, "tabIndex", 0 ); }
	setTabIndex( owner:string, index:number ):void{ this.set( owner, "tabIndex", index || null ); }
	//the tab a page was left on by its label, for one whose rows hide some of its tabs (DetailPage.tabs).  "", and no entry, for none.
	tabLabel( owner:string ):string{
		const label = this.get<unknown>( owner, "tabLabel", "" );
		return typeof label=="string" ? label : "";
	}
	setTabLabel( owner:string, label:string ):void{ this.set( owner, "tabLabel", label || null ); }
	//the view a list was left on, by its key (View.key), since tabs reorder.  "", and no entry, for none.
	view( owner:string ):string{
		const key = this.get<unknown>( owner, "view", "" );
		return typeof key=="string" ? key : "";
	}
	setView( owner:string, key:string ):void{ this.set( owner, "view", key || null ); }

	#key( owner:string, name:string ):string{ return `${owner}/${name}`; }
}

//A tab group's selected index, restored from LocalPrefs under `owner` and written back as it changes - bound
//`[(selectedIndex)]="tabIndex"`.  An effect does the writing, so this is called in an injection context:  a field
//initialiser or a constructor.
export function persistedTabIndex( owner:string ):WritableSignal<number>{
	const prefs = inject( LocalPrefs );
	const index = signal<number>( prefs.tabIndex(owner) );
	effect( ()=>prefs.setTabIndex(owner, index()) );
	return index;
}