import { Injector, runInInjectionContext } from '@angular/core';
import { IPROFILE_SERVICE, LocalPrefs, ProfileStore } from 'jde-spa';
import { View, ViewType } from './view';
import { ViewSet, ViewSetOptions } from './view-set';
import { id, required, scalar, schemaOf } from 'jde-framework/testing';
import { flush, MockProfileService, silence } from 'jde-spa/testing';

//reviews/angular-refactor.md A1:  QLList, LogDetail and NodeChildren each kept their own copy of these rules, and each had fixed
//a different subset of the same bugs.
//#587:  the profile holds a row a view and the index, and the route's views are a starting set.  A view is known by its key, its
//name folded (views spec *Names*).  #589:  a control changes a view on its draft, one a view, kept in the browser under the user's
//key.  `A*` is view A under a draft.
const schema = schemaOf( "Thing", id(), required("name"), scalar("kind"), scalar("deleted", "DateTime") );
class ThingView extends View{}//a host's subclass - LogView, NodeView

describe( 'ViewSet', ()=>{
	const make = ( name:string|undefined, sort="name" )=>ThingView.fromConfig( {name, configColumns: ["name", "kind"], sort: [{active: sort, direction: "asc"}]}, schema );
	const route = ()=>[make( undefined ), make( "Users" )];
	//a view that lists deleted rows, and a pick list's test for the views it offers
	const trash = ()=>{
		const view = make( "Trash" );
		view.filter = "has:deleted";
		return view;
	};
	const offered = ( view:ThingView )=>!view.parsedFilter().terms.some( t=>t.field=="deleted" );
	//the profile rows of a saved set:  the views by key, and the index in their order unless it is given
	const stored = ( views:ThingView[], index:unknown[]=views.map( v=>v.key ) )=>
			Object.fromEntries( [["things/views", index], ...views.map( view=>[`things/views/${view.key}`, view.toJson(undefined)] )] );
	//a set over the profile, by a store of its own, as a tab has
	const over = ( service:MockProfileService, options:Partial<ViewSetOptions<ThingView>>={} )=>{
		const profileStore = runInInjectionContext( Injector.create({providers: [{provide: IPROFILE_SERVICE, useValue: service}]}), ()=>new ProfileStore() );
		return new ViewSet( {type: ThingView, key: "things", profileStore, prefs: new LocalPrefs(), ...options} );
	};
	//A set over a profile holding `rows`.  writes:  the keys written since it was last asked, in order, a deletion as `-key`.
	//held:  the index and the keys that have a row.
	const create = ( rows:Record<string,unknown>={}, options:Partial<ViewSetOptions<ThingView>>={} )=>{
		const service = new MockProfileService();
		for( const [key, value] of Object.entries(rows) )
			service.rows.set( key, JSON.stringify(value) );
		const set = over( service, options );
		const writes = ()=>{
			const keys = service.save.mock.calls.map( ([key, value])=>value==null ? `-${key}` : key );
			service.save.mockClear();
			return keys;
		};
		const held = ()=>({
			index: JSON.parse( service.rows.get("things/views") ?? "null" ) as string[]|null,
			rows: [...service.rows.keys()].filter( key=>key.startsWith("things/views/") ).map( key=>key.slice(13) ).sort()
		});
		return { set, service, writes, held };
	};
	//loaded:  the route's two views over a profile holding `rows`
	const load = async ( rows:Record<string,unknown>={}, options:Partial<ViewSetOptions<ThingView>>={} )=>{
		const made = create( rows, options );
		await made.set.load( route(), schema );
		return made;
	};
	const names = ( set:ViewSet<ThingView> )=>set.views().map( v=>`${v.name}${v.isAdhoc ? "*" : ""}` );
	//a view that is none of the set's:  a copy under a name none of them has
	const stranger = ( set:ViewSet<ThingView>, name:string )=>{
		const view = View.copy( set.current() );
		view.name = name;
		return view;
	};
	const remembered = ()=>JSON.parse( localStorage.getItem("things/view") ?? "null" ) as string|null;
	const remember = ( key:string )=>localStorage.setItem( "things/view", JSON.stringify(key) );
	beforeEach( ()=>localStorage.clear() );

	describe( 'load', ()=>{
		it( "shows the route's views while none is saved", async ()=>{
			const { set, service, writes } = await load();
			expect( names(set) ).toEqual( ["Default", "Users"] );
			expect( set.views().every( v=>v.isSystem ) ).toBe( true );
			expect( service.loadRows ).toHaveBeenCalledWith( "things/views" );
			expect( writes() ).toEqual( [] );
		} );

		it( "shows the saved views in the index's order, as its type, in place of the route's", async ()=>{
			const { set } = await load( stored([make("B"), make("A")], ["a", "b"]) );
			expect( names(set) ).toEqual( ["A", "B"] );
			expect( set.current() ).toBeInstanceOf( ThingView );
			expect( set.views().every( v=>v.isUser ) ).toBe( true );
			expect( set.routeDefault!.name ).toBe( "Default" );//the route's are kept
		} );

		it( 'opens on the remembered view, on the first where it is gone, and writes neither', async ()=>{
			remember( "a" );
			expect( (await load( stored([make("B"), make("A")]) )).set.current().name ).toBe( "A" );
			remember( "gone" );
			expect( (await load( stored([make("B"), make("A")]) )).set.current().name ).toBe( "B" );
			expect( remembered() ).toBe( "gone" );
		} );

		//reviews-issue/views-by-name.md #9:  a rename in another tab left the old key's row, which nothing deleted
		it( 'ignores a row the index does not name and an index entry that is no key, repeats one or has no row, and deletes the row with the next change', async ()=>{
			const { set, writes, held } = await load( {...stored([make("A"), make("C"), make("Orphan")], ["a", 7, "gone", "a", "c"])} );
			expect( names(set) ).toEqual( ["A", "C"] );
			expect( writes() ).toEqual( [] );
			await set.move( set.views()[1], 0 );//the next change writes the index as the set has it
			expect( held() ).toEqual( {index: ["c", "a"], rows: ["a", "c"]} );
		} );

		it( "leaves a row the index did not name where the index names it by the next change:  another tab's, its index written since", async ()=>{
			const { set, service, held } = await load( {...stored([make("A")]), "things/views/b": make("B").toJson(undefined)} );
			service.rows.set( "things/views", JSON.stringify(["a", "b"]) );
			set.sort( {active: "kind", direction: "asc"} );
			await set.saveDraft( set.current() );//the index as this tab holds it, which the store has and does not write
			expect( held() ).toEqual( {index: ["a", "b"], rows: ["a", "b"]} );
		} );

		it( "shows the route's views where the index names no row that is there", async ()=>{
			const { set } = await load( {"things/views": ["gone"], "things/views/orphan": make("Orphan").toJson(undefined)} );
			expect( names(set) ).toEqual( ["Default", "Users"] );
		} );
	} );

	describe( 'names', ()=>{
		it( 'finds, saves over and removes a view by its key', async ()=>{
			const { set, writes } = await load( stored([make("One"), make("Two")]) );
			set.select( 1 );
			set.sort( {active: "kind", direction: "desc"} );
			const saving = set.saveDraft( set.current() );
			expect( names(set) ).toEqual( ["One", "Two"] );//the views have changed when it returns
			expect( set.views().map( v=>v.sort[0].active ) ).toEqual( ["name", "kind"] );
			expect( set.current().key ).toBe( "two" );
			await saving;
			expect( writes() ).toEqual( ["things/views/two"] );
			await set.remove( set.views()[0] );
			expect( names(set) ).toEqual( ["Two"] );
			expect( set.current().sort[0].active ).toBe( "kind" );
		} );

		it( 'adds a view after the last, named for the tabs and one more, and shows it', async ()=>{
			const { set, writes, held } = await load( stored([make("A"), make("B")]) );
			await set.add();
			expect( names(set) ).toEqual( ["A", "B", "View 3"] );
			expect( set.current() ).toBeInstanceOf( ThingView );
			expect( remembered() ).toBe( "view%203" );
			expect( writes() ).toEqual( ["things/views/view%203", "things/views"] );//the row, then the index that names it
			expect( held() ).toEqual( {index: ["a", "b", "view%203"], rows: ["a", "b", "view%203"]} );
		} );

		it( "raises a new view's number until its name is free", async ()=>{
			const { set } = await load( stored([make("A"), make("view 3")]) );
			await set.add();
			expect( names(set) ).toEqual( ["A", "view 3", "View 4"] );
		} );

		it( 'names a duplicate after its original, less a number that ends it, with the lowest from 2 that is free', async ()=>{
			const { set } = await load( stored([make("Users"), make("Users 2")]) );
			await set.duplicate( set.views()[0] );
			expect( names(set) ).toEqual( ["Users", "Users 3", "Users 2"] );
			await set.duplicate( set.views()[2] );
			expect( names(set) ).toEqual( ["Users", "Users 3", "Users 2", "Users 4"] );
		} );

		it( "cuts a copy's name where it would be too long", async ()=>{
			const { set } = await load( stored([make("x".repeat(64))]) );
			await set.duplicate( set.current() );
			expect( set.current().name ).toBe( `${"x".repeat(62)} 2` );
			expect( set.refusal( set.current(), set.current().name ) ).toBeUndefined();
		} );

		it( "refuses a rename to another view's name, whatever its case, and writes nothing", async ()=>{
			const { set, writes } = await load( stored([make("A"), make("B")]) );
			expect( set.refusal( set.views()[1], " a " ) ).toBe( 'A view named "A" is already here.' );
			await expect( set.rename( set.views()[1], "a" ) ).rejects.toThrow( 'A view named "A" is already here.' );
			expect( names(set) ).toEqual( ["A", "B"] );
			expect( writes() ).toEqual( [] );
		} );

		it( 'refuses a blank name and one too long, by its length or by its key', async ()=>{
			const { set } = await load( stored([make("A")]) );
			const view = set.current();
			expect( set.refusal( view, "  " ) ).toBe( "A view needs a name." );
			expect( set.refusal( view, "x".repeat(65) ) ).toBe( "A view's name is at most 64 characters." );
			expect( set.refusal( view, "x".repeat(64) ) ).toBeUndefined();
			expect( set.refusal( view, "\u00e9".repeat(64) ) ).toBe( "That name is too long to save." );//six characters each in the row's key
		} );

		//reviews-issue/views-by-name.md #4:  the length was counted in UTF-16 units, two an emoji
		it( "counts a name's length in characters", async ()=>{
			const { set } = await load( stored([make("A")]) );
			const view = set.current();
			expect( set.refusal( view, `${"x".repeat(60)}${"\u{1F600}".repeat(4)}` ) ).toBeUndefined();
			expect( set.refusal( view, "\u{1F600}".repeat(33) ) ).toBe( "That name is too long to save." );//twelve characters each in the row's key
		} );

		//reviews-issue/views-by-name.md #3:  a name that was no string threw at every read, and a blank one was the fallback's key
		it( 'reads a name that is blank or no string as Default', async ()=>{
			expect( [make( "" ).name, make( "  " ).name] ).toEqual( ["Default", "Default"] );
			const { set, held } = await load( {...stored([make("B")], ["x", "b"]), "things/views/x": {...make("A").toJson(undefined), name: 5}} );
			expect( names(set) ).toEqual( ["Default", "B"] );
			await set.add();
			expect( held() ).toEqual( {index: ["default", "b", "view%203"], rows: ["b", "default", "view%203"]} );
		} );

		it( "takes a rename that changes the name's case alone, and writes its one row", async ()=>{
			const { set, service, writes, held } = await load( stored([make("A"), make("B")]) );
			expect( set.refusal( set.views()[1], "b" ) ).toBeUndefined();
			await set.rename( set.views()[1], "b" );
			expect( names(set) ).toEqual( ["A", "b"] );
			expect( writes() ).toEqual( ["things/views/b"] );
			expect( JSON.parse(service.rows.get("things/views/b")!).name ).toBe( "b" );
			expect( held() ).toEqual( {index: ["a", "b"], rows: ["a", "b"]} );
		} );

		it( "moves a renamed view's row to its new key:  the row, the index, then the old row deleted, the selection with it", async ()=>{
			const { set, writes, held } = await load( stored([make("A"), make("B")]) );
			await set.rename( set.current(), "Night shift" );
			expect( names(set) ).toEqual( ["Night shift", "B"] );
			expect( set.current().name ).toBe( "Night shift" );
			expect( remembered() ).toBe( "night%20shift" );
			expect( writes() ).toEqual( ["things/views/night%20shift", "things/views", "-things/views/a"] );
			expect( held() ).toEqual( {index: ["night%20shift", "b"], rows: ["b", "night%20shift"]} );
		} );

		it( "leaves out a row whose name is an earlier row's, and deletes it with the next change", async ()=>{
			const { set, held } = await load( {"things/views": ["a", "b"], "things/views/a": make("A").toJson(undefined), "things/views/b": make("a").toJson(undefined)} );
			expect( names(set) ).toEqual( ["A"] );
			await set.add();
			expect( held() ).toEqual( {index: ["a", "view%202"], rows: ["a", "view%202"]} );
		} );

		it( 'refuses a route two of whose views have one name', ()=>{
			const { set } = create();
			expect( ()=>set.reset( [make("Users"), make("users")], schema ) ).toThrow( "two named 'users'" );
		} );
	} );

	describe( 'the starting set', ()=>{
		it( "keeps the whole set as the user's on the first save, every row and then the index", async ()=>{
			const { set, writes, held } = await load();
			set.select( 1 );
			set.sort( {active: "kind", direction: "asc"} );
			await set.saveDraft( set.current() );
			expect( names(set) ).toEqual( ["Default", "Users"] );//the twin went over its view
			expect( set.current().isUser ).toBe( true );
			expect( set.current().sort[0].active ).toBe( "kind" );
			expect( writes() ).toEqual( ["things/views/default", "things/views/users", "things/views"] );
			expect( held() ).toEqual( {index: ["default", "users"], rows: ["default", "users"]} );
			set.sort( {active: "name", direction: "desc"} );
			await set.saveDraft( set.current() );
			expect( writes() ).toEqual( ["things/views/users"] );//saved now:  a changed view's row alone
		} );

		it( 'saves the set without a view deleted from it', async ()=>{
			const { set, writes, held } = await load();
			const kept = set.views()[1];
			await set.remove( set.views()[0] );
			expect( names(set) ).toEqual( ["Users"] );
			expect( set.current() ).toBe( kept );//a view the change left alone is the object it was
			expect( writes() ).toEqual( ["things/views/users", "things/views"] );
			expect( held() ).toEqual( {index: ["users"], rows: ["users"]} );
		} );

		it( "reads a saved set back in place of the route's, whatever the route has become", async ()=>{
			const first = await load();
			await first.set.rename( first.set.views()[1], "People" );
			const again = create();
			again.service.rows = first.service.rows;
			await again.set.load( [make(undefined), make("Users"), make("New in this release")], schema );
			expect( names(again.set) ).toEqual( ["Default", "People"] );
		} );

		it( 'leaves out of a saved view what the route already says', async ()=>{
			const { set, service } = create( {}, {viewsKey: "qlList/things/views", settings: {columns: ["name", "kind"], sort: [{active: "name", direction: "asc"}]}} );
			await set.load( route(), schema );
			await set.add();
			expect( JSON.parse(service.rows.get("qlList/things/views")!) ).toEqual( ["default", "users", "view%203"] );
			expect( JSON.parse(service.rows.get("qlList/things/views/view%203")!).sort ).toBeUndefined();//the route's own sort is not repeated
		} );
	} );

	describe( 'the last view deleted', ()=>{
		it( "shows the route's views at once, and deletes the index and then the row", async ()=>{
			const { set, writes, held } = await load( stored([make("A")]) );
			const removing = set.remove( set.current() );
			expect( names(set) ).toEqual( ["Default", "Users"] );
			expect( set.current().isSystem ).toBe( true );
			await removing;
			expect( writes() ).toEqual( ["-things/views", "-things/views/a"] );
			expect( held() ).toEqual( {index: null, rows: []} );
		} );

		//reviews-issue/web-refactor-review.md #9:  the last view taken read views[0] of [], a throw out of remove() no host's .catch saw
		it( 'leaves a starting set of one as it is, and writes nothing', async ()=>{
			const { set, writes } = create();
			await set.load( [make(undefined)], schema );
			const only = set.current();
			await set.remove( only );
			expect( set.current() ).toBe( only );
			expect( writes() ).toEqual( [] );
		} );
	} );

	describe( 'a change', ()=>{
		it( 'writes a reorder as the index alone, and leaves the selection on its view', async ()=>{
			const { set, writes, held } = await load( stored([make("A"), make("B"), make("C")]) );
			await set.move( set.views()[2], 0 );
			expect( names(set) ).toEqual( ["C", "A", "B"] );
			expect( set.current().name ).toBe( "A" );
			expect( writes() ).toEqual( ["things/views"] );
			expect( held().index ).toEqual( ["c", "a", "b"] );
			await set.move( set.views()[0], 0 );//where it is
			expect( writes() ).toEqual( [] );
		} );

		it( "writes a deletion's index before its row, and keeps the selection where it survived", async ()=>{
			const { set, writes } = await load( stored([make("A"), make("B"), make("C")]) );
			set.select( 2 );
			await set.remove( set.views()[1] );
			expect( names(set) ).toEqual( ["A", "C"] );
			expect( set.current().name ).toBe( "C" );
			expect( remembered() ).toBe( "c" );//by key:  its place moved
			expect( writes() ).toEqual( ["things/views", "-things/views/b"] );
			await set.remove( set.current() );
			expect( set.current().name ).toBe( "A" );
			expect( remembered() ).toBe( "a" );
		} );

		it( "renames a view and its draft, and writes the row as it was saved, under the name's key", async ()=>{
			const { set, service, writes } = await load( stored([make("A")]) );
			set.sort( {active: "kind", direction: "asc"} );
			await set.rename( set.current(), "Z" );
			expect( names(set) ).toEqual( ["Z*"] );
			expect( set.current().isAdhoc ).toBe( true );
			expect( writes() ).toEqual( ["things/views/z", "things/views", "-things/views/a"] );
			expect( JSON.parse(service.rows.get("things/views/z")!) ).toMatchObject( {name: "Z", sort: [{active: "name"}]} );//not the draft's sort
		} );

		it( "duplicates a view after it, under its name and the next free number, and shows the copy as the user's", async ()=>{
			const { set, writes, held } = await load( stored([make("A"), make("B")]) );
			set.sort( {active: "kind", direction: "asc"} );//a draft, which stays its view's
			await set.duplicate( set.views()[0] );
			expect( names(set) ).toEqual( ["A*", "A 2", "B"] );
			expect( set.current().key ).toBe( "a%202" );
			expect( set.current().isUser ).toBe( true );
			expect( set.current().sort[0].active ).toBe( "name" );//the view's, not its draft's
			expect( remembered() ).toBe( "a%202" );
			expect( writes() ).toEqual( ["things/views/a%202", "things/views"] );
			expect( held() ).toEqual( {index: ["a", "a%202", "b"], rows: ["a", "a%202", "b"]} );
		} );

		//#588 review #6:  the toolbar's Duplicate passes the view on screen, which on an edited tab is the draft
		it( 'duplicates the view under a draft, not the draft, which its view keeps', async ()=>{
			const { set } = await load( stored([make("A")]) );
			set.sort( {active: "kind", direction: "asc"} );
			await set.duplicate( set.current() );
			expect( names(set) ).toEqual( ["A*", "A 2"] );
			expect( set.current().sort[0].active ).toBe( "name" );
		} );

		//#588 review #4:  the host re-reads on it
		it( 'tells the host at once of a change that puts another view on screen, and of none that leaves it there', async ()=>{
			const { set } = await load( stored([make("A"), make("B")]) );
			const shown = vi.fn();
			await set.move( set.current(), 1, shown );
			expect( shown ).not.toHaveBeenCalled();
			const renamed = set.rename( set.current(), "Z", shown );
			expect( shown ).toHaveBeenCalledTimes( 1 );//before its write
			await renamed;
			expect( shown ).toHaveBeenCalledTimes( 1 );
		} );

		it( "adds a copy of the view shown, its draft's changes with it, named for the tabs and one more, after the last", async ()=>{
			const { set, writes, held } = await load();
			set.sort( {active: "kind", direction: "asc"} );
			await set.add();
			expect( names(set) ).toEqual( ["Default*", "Users", "View 3"] );//the draft stays its view's
			expect( set.current().sort[0].active ).toBe( "kind" );
			expect( set.current().isUser ).toBe( true );
			expect( writes() ).toEqual( ["things/views/default", "things/views/users", "things/views/view%203", "things/views"] );//a first save:  the whole set
			expect( held() ).toEqual( {index: ["default", "users", "view%203"], rows: ["default", "users", "view%203"]} );
		} );

		it( 'writes nothing for a view that is not in the set', async ()=>{
			const { set, writes } = await load( stored([make("A")]) );
			const other = stranger( set, "Stranger" );
			await Promise.all( [set.remove( other ), set.rename( other, "x" ), set.move( other, 0 )] );
			expect( names(set) ).toEqual( ["A"] );
			expect( writes() ).toEqual( [] );
		} );
	} );

	//ProfileStore orders the writes of one key alone:  a change's writes wait for the last change's, and say what the set is by then
	describe( 'two changes in one turn', ()=>{
		//the next write held on its way:  the function returned lets it land
		const holdNext = ( service:MockProfileService )=>{
			let release!:()=>void;
			service.save.mockImplementationOnce( ( key:string, value:string|null )=>new Promise<void>( done=>{ release = ()=>{ service.rows.set( key, value! ); done(); }; } ) );
			return ()=>release();
		};

		it( "holds the second's writes until the first's are done, and leaves the index and the rows agreeing", async ()=>{
			const { set, service, writes, held } = await load( stored([make("A"), make("B")]) );
			const release = holdNext( service );
			const added = set.add(), moved = set.move( set.current(), 0 );
			expect( names(set) ).toEqual( ["View 3", "A", "B"] );
			await flush();
			expect( held() ).toEqual( {index: ["a", "b"], rows: ["a", "b"]} );//the new row is on its way, and the index does not name it yet
			release();
			await Promise.all( [added, moved] );
			expect( writes() ).toEqual( ["things/views/view%203", "things/views"] );
			expect( held() ).toEqual( {index: ["view%203", "a", "b"], rows: ["a", "b", "view%203"]} );
		} );

		it( 'writes nothing for a new view deleted at once', async ()=>{
			const { set, writes, held } = await load( stored([make("A")]) );
			const added = set.add(), removed = set.remove( set.current() );
			await Promise.all( [added, removed] );
			expect( names(set) ).toEqual( ["A"] );
			expect( writes() ).toEqual( [] );
			expect( held() ).toEqual( {index: ["a"], rows: ["a"]} );
		} );

		it( 'makes a failed write again with the next change, the index after the row it names', async ()=>{
			const { set, service, writes, held } = await load( stored([make("A"), make("B")]) );
			service.save.mockRejectedValueOnce( new Error('down') );
			await expect( set.add() ).rejects.toThrow( 'down' );
			expect( names(set) ).toEqual( ["A", "B", "View 3"] );
			expect( writes() ).toEqual( ["things/views/view%203"] );
			expect( held() ).toEqual( {index: ["a", "b"], rows: ["a", "b"]} );//the index never named the row that is not there
			await set.move( set.views()[0], 1 );
			expect( writes() ).toEqual( ["things/views/view%203", "things/views"] );//the others are as the profile, read again, has them
			expect( held() ).toEqual( {index: ["b", "a", "view%203"], rows: ["a", "b", "view%203"]} );
		} );

		//review #2:  the index came from the set as it stood after the row writes, so it named a view whose row was still to come
		it( "names in a change's index no view added while its rows were written", async ()=>{
			const { set, service, writes, held } = await load( stored([make("A")]) );
			const release = holdNext( service );
			const renamed = set.rename( set.current(), "Z" );
			await flush();
			const added = set.add();
			release();
			await renamed;
			expect( held() ).toEqual( {index: ["z"], rows: ["z"]} );
			await added;
			expect( writes() ).toEqual( ["things/views/z", "things/views", "-things/views/a", "things/views/view%202", "things/views"] );
			expect( held() ).toEqual( {index: ["z", "view%202"], rows: ["view%202", "z"]} );
		} );

		//review #13:  one round trip a row, on a page that shows nothing until they finish
		it( 'writes the rows together, and then the index', async ()=>{
			const { set, service, writes } = await load();
			const release = holdNext( service );
			const renamed = set.rename( set.views()[1], "Mine" );
			await flush();
			expect( service.save.mock.calls.map( ([key])=>key ) ).toEqual( ["things/views/default", "things/views/mine"] );//the first is still on its way
			release();
			await renamed;
			expect( writes() ).toEqual( ["things/views/default", "things/views/mine", "things/views"] );
		} );
	} );

	//reviews/angular-review4.md #27:  a change wrote the set as its tab had read it, over what another had written since
	describe( 'another tab', ()=>{
		//two tabs that have read a profile holding `rows`
		const tabs = async ( rows:Record<string,unknown>={} )=>{
			const made = await load( rows ), other = over( made.service );
			await other.load( route(), schema );
			return { ...made, other };
		};
		const at = ( set:ViewSet<ThingView>, name:string )=>set.views().find( v=>v.name==name )!;
		//`change` saved as the view `name`'s
		const save = ( set:ViewSet<ThingView>, name:string, change:( view:ThingView )=>void, shown?:()=>void )=>{
			set.select( set.views().indexOf( at(set, name) ) );
			set.edit( change );
			return set.saveDraft( set.current(), shown );
		};
		const limits = ( set:ViewSet<ThingView> )=>set.views().map( v=>v.limit );

		it( 'keeps the view it added, and shows it', async ()=>{
			const { set, other, writes, held } = await tabs( stored([make("A"), make("B")]) );
			await other.add();
			writes();
			await save( set, "A", v=>{ v.limit = 50; } );
			expect( names(set) ).toEqual( ["A", "B", "View 3"] );
			expect( writes() ).toEqual( ["things/views/a"] );
			expect( held() ).toEqual( {index: ["a", "b", "view%203"], rows: ["a", "b", "view%203"]} );
		} );

		it( 'does not bring back the view it deleted, or the one it renamed', async ()=>{
			const { set, other, held } = await tabs( stored([make("A"), make("B"), make("C")]) );
			set.select( 1 );
			await other.remove( at(other, "B") );
			await other.rename( at(other, "C"), "Z" );
			const shown = vi.fn();
			await set.move( at(set, "C"), 0, shown );
			expect( names(set) ).toEqual( ["A", "Z"] );
			expect( set.current().name ).toBe( "A" );//the one on screen is gone
			expect( shown ).toHaveBeenCalledTimes( 1 );
			expect( held() ).toEqual( {index: ["a", "z"], rows: ["a", "z"]} );
		} );

		it( 'shows a view as it saved it, the host told where that is the one on screen', async ()=>{
			const { set, other } = await tabs( stored([make("A"), make("B")]) );
			const a = at( set, "A" );
			await save( other, "B", v=>{ v.limit = 50; } );
			set.select( 1 );
			const shown = vi.fn();
			await set.move( a, 1, shown );
			expect( names(set) ).toEqual( ["B", "A"] );
			expect( limits(set) ).toEqual( [50, 25] );
			expect( set.current().name ).toBe( "B" );
			expect( shown ).toHaveBeenCalledTimes( 1 );
			expect( at(set, "A") ).toBe( a );//no other tab's:  the object it was
			await set.move( a, 0, shown );
			expect( shown ).toHaveBeenCalledTimes( 1 );
		} );

		//its row reads back without them, and read as another tab's change it would have the host read its rows again
		it( 'is not taken to have changed a view whose row reads back as other than was written', async ()=>{
			const { set } = await load( stored([make("A"), make("B")]) );
			await save( set, "A", v=>{ v.sums = ["name"]; } );//no number to add up
			const a = set.current(), shown = vi.fn();
			await set.move( at(set, "B"), 0, shown );
			expect( set.current() ).toBe( a );
			expect( shown ).not.toHaveBeenCalled();
		} );

		it( 'stands beside it where each saved a view, and as the later has it where both saved the one', async ()=>{
			const { set, other, service } = await tabs( stored([make("A"), make("B")]) );
			await save( other, "A", v=>{ v.limit = 50; } );
			await save( set, "B", v=>{ v.limit = 75; } );
			expect( limits(set) ).toEqual( [50, 75] );
			await save( other, "B", v=>{ v.filter = "x"; } );
			expect( limits(other) ).toEqual( [50, 25] );
			expect( JSON.parse(service.rows.get("things/views/b")!) ).toMatchObject( {filter: "x", limit: 25} );
		} );

		it( 'keeps a view changed here that it deleted', async ()=>{
			const { set, other, held } = await tabs( stored([make("A"), make("B"), make("C")]) );
			await other.remove( at(other, "B") );
			await save( set, "B", v=>{ v.limit = 50; } );
			expect( names(set) ).toEqual( ["A", "B", "C"] );
			expect( held() ).toEqual( {index: ["a", "b", "c"], rows: ["a", "b", "c"]} );
		} );

		it( 'keeps the order it left, but where a view was moved here', async ()=>{
			const { set, other, held } = await tabs( stored([make("A"), make("B"), make("C")]) );
			await other.move( at(other, "C"), 0 );
			await set.duplicate( at(set, "A") );
			expect( held().index ).toEqual( ["c", "a", "a%202", "b"] );
			await other.duplicate( at(other, "C") );
			expect( names(other) ).toEqual( ["C", "C 2", "A", "A 2", "B"] );
			await set.move( at(set, "B"), 0 );
			expect( names(set) ).toEqual( ["B", "C", "C 2", "A", "A 2"] );
		} );

		//both named it View 3, one row, and the later write won
		it( 'names a new view of this one apart from its of the same name, with its draft and what is kept beside it', async ()=>{
			const { set, other, service, held } = await tabs( stored([make("A"), make("B")]) );
			other.select( 1 );
			other.edit( v=>{ v.limit = 50; } );
			await other.add();
			set.edit( v=>{ v.sliceBy = "kind"; } );
			const adding = set.add();
			set.setSlice( "x" );
			set.edit( v=>{ v.limit = 75; } );
			await adding;
			expect( names(set) ).toEqual( ["A*", "B", "View 3", "View 4*"] );
			expect( [set.current().name, set.current().limit, set.slice()] ).toEqual( ["View 4", 75, "x"] );
			expect( held() ).toEqual( {index: ["a", "b", "view%203", "view%204"], rows: ["a", "b", "view%203", "view%204"]} );
			expect( JSON.parse(service.rows.get("things/views/view%203")!).limit ).toBe( 50 );
			expect( Object.keys( JSON.parse(localStorage.getItem("u1/things/drafts")!) ).sort() ).toEqual( ["a", "b", "view%204"] );
			expect( Object.keys( JSON.parse(localStorage.getItem("u1/things/slices")!) ) ).toEqual( ["view%204"] );
			expect( remembered() ).toBe( "view%204" );
		} );

		it( 'takes a view of its own, whose write failed and landed all the same, for its own', async ()=>{
			const { set, service, held } = await load( stored([make("A")]) );
			const write = service.save.getMockImplementation()!;
			service.save.mockImplementationOnce( write ).mockImplementationOnce( async ( key:string, value:string|null )=>{ await write( key, value );  throw new Error( 'down' ); } );
			await expect( set.add() ).rejects.toThrow( 'down' );
			await save( set, "View 2", v=>{ v.limit = 50; } );
			expect( names(set) ).toEqual( ["A", "View 2"] );
			expect( held() ).toEqual( {index: ["a", "view%202"], rows: ["a", "view%202"]} );
			expect( JSON.parse(service.rows.get("things/views/view%202")!).limit ).toBe( 50 );
		} );

		it( "adds to its first save, and leaves out the route's view it deleted", async ()=>{
			const { set, other, held } = await tabs();
			await other.rename( at(other, "Users"), "Mine" );
			await set.add();
			expect( names(set) ).toEqual( ["Default", "Mine", "View 3"] );
			expect( held() ).toEqual( {index: ["default", "mine", "view%203"], rows: ["default", "mine", "view%203"]} );
		} );

		it( "shows its views where the last was deleted here, and the route's where it deleted them all", async ()=>{
			const { set, other, held } = await tabs( stored([make("A")]) );
			await other.add();
			await set.remove( at(set, "A") );
			expect( names(set) ).toEqual( ["View 2"] );
			expect( held() ).toEqual( {index: ["view%202"], rows: ["view%202"]} );
			await set.remove( set.current() );
			expect( held() ).toEqual( {index: null, rows: []} );
			await other.move( at(other, "A"), 1 );
			expect( names(other) ).toEqual( ["Default", "Users"] );
			expect( held() ).toEqual( {index: null, rows: []} );
		} );

		it( 'keeps the draft of a view it changed, and drops that of one it deleted and what is kept beside it', async ()=>{
			const { set, other } = await tabs( stored([make("A"), make("B"), make("C")]) );
			await save( other, "A", v=>{ v.limit = 75; } );
			set.edit( v=>{ v.limit = 50; } );
			set.select( 1 );
			set.edit( v=>{ v.sliceBy = "kind"; } );
			set.setSlice( "x" );
			const browser = { ...localStorage };
			await other.remove( at(other, "B") );
			for( const [key, value] of Object.entries(browser) )//deleted in another browser, which leaves this one's as it was
				localStorage.setItem( key, value );
			await set.move( at(set, "C"), 0 );
			expect( names(set) ).toEqual( ["C", "A*"] );
			expect( Object.keys( JSON.parse(localStorage.getItem("u1/things/drafts")!) ) ).toEqual( ["a"] );
			expect( localStorage.getItem("u1/things/slices") ).toBeNull();
			set.discard( at(set, "A") );
			expect( limits(set) ).toEqual( [25, 75] );
		} );

		it( 'does not have the view it added and then deleted back, where the write that followed the read of it failed', async ()=>{
			const { set, other, service, held } = await tabs( stored([make("A"), make("B")]) );
			await other.add();
			service.save.mockRejectedValueOnce( new Error('down') );
			await expect( save( set, "A", v=>{ v.limit = 50; } ) ).rejects.toThrow( 'down' );
			expect( names(set) ).toEqual( ["A", "B", "View 3"] );
			await other.remove( at(other, "View 3") );
			await set.move( at(set, "B"), 0 );
			expect( names(set) ).toEqual( ["B", "A"] );
			expect( limits(set) ).toEqual( [25, 50] );
			expect( held() ).toEqual( {index: ["b", "a"], rows: ["a", "b"]} );
		} );

		it( 'may have written what a failed read keeps this one from seeing, so nothing is written until the next change reads', async ()=>{
			const { set, other, service, writes, held } = await tabs( stored([make("A")]) );
			await other.rename( at(other, "A"), "Z" );
			writes();
			service.loadRows.mockRejectedValueOnce( new Error('down') );
			await expect( set.duplicate( at(set, "A") ) ).rejects.toThrow( 'down' );
			expect( names(set) ).toEqual( ["A", "A 2"] );
			expect( writes() ).toEqual( [] );
			await save( set, "A 2", v=>{ v.limit = 50; } );
			expect( names(set) ).toEqual( ["Z", "A 2"] );
			expect( held() ).toEqual( {index: ["z", "a%202"], rows: ["a%202", "z"]} );
		} );
	} );

	//review #1 and #5:  signed out, a read answers no rows and a write goes nowhere, and neither may pass for the profile
	describe( 'signing in and out', ()=>{
		it( "reads for whoever signed in since, and shows their views in place of the route's", async ()=>{
			const { set, service, writes, held } = create( stored([make("Mine")]) );
			service.setUser( undefined );
			await set.load( route(), schema );
			expect( names(set) ).toEqual( ["Default", "Users"] );
			service.setUser( 'u1' );
			await expect( set.remove( set.views()[1] ) ).rejects.toThrow( 'make the change again' );
			expect( names(set) ).toEqual( ["Mine"] );
			expect( writes() ).toEqual( [] );
			expect( held() ).toEqual( {index: ["mine"], rows: ["mine"]} );
		} );

		it( "makes the change for one who signed in with no views saved", async ()=>{
			const { set, service, writes } = create();
			service.setUser( undefined );
			await set.load( route(), schema );
			service.setUser( 'u1' );
			await set.rename( set.views()[1], "Mine" );
			expect( names(set) ).toEqual( ["Default", "Mine"] );
			expect( writes() ).toEqual( ["things/views/default", "things/views/mine", "things/views"] );
		} );

		it( 'keeps a change made signed out here, and writes it with the next one signed in', async ()=>{
			const { set, service, writes, held } = await load( stored([make("A"), make("B")]) );
			service.setUser( undefined );
			await set.add();
			await set.remove( set.views()[0] );
			expect( names(set) ).toEqual( ["B", "View 3"] );
			expect( writes() ).toEqual( [] );
			service.setUser( 'u1' );
			await set.move( set.views()[1], 0 );
			expect( names(set) ).toEqual( ["View 3", "B"] );
			expect( held() ).toEqual( {index: ["view%203", "b"], rows: ["b", "view%203"]} );
			expect( service.loadRows ).toHaveBeenCalledTimes( 2 );//the same user's:  no read but the one its writes are made over
		} );

		it( "does not carry one user's views over to another who has none", async ()=>{
			const { set, service, writes } = await load( stored([make("A")]) );
			service.rows.clear();
			service.setUser( 'u2' );
			await expect( set.rename( set.current(), "x" ) ).rejects.toThrow( 'make the change again' );
			expect( names(set) ).toEqual( ["Default", "Users"] );
			expect( writes() ).toEqual( [] );
		} );
	} );

	describe( 'canRemove', ()=>{
		it( 'takes a view of a saved set, the last of them too', async ()=>{
			const { set } = await load( stored([make("A")]) );
			expect( set.canRemove( set.current() ) ).toBe( true );
		} );

		it( "takes one of a route's several", async ()=>{
			const { set } = await load();
			expect( set.canRemove( set.views()[1] ) ).toBe( true );
		} );

		//review #7:  it would come straight back
		it( "does not take the route's only view", async ()=>{
			const { set } = create();
			await set.load( [make(undefined)], schema );
			expect( set.canRemove( set.current() ) ).toBe( false );
		} );

		//#589:  Discard drops the changes alone, so Delete takes the view with them
		it( 'takes a view under its draft', async ()=>{
			const { set } = await load( stored([make("A"), make("B")]) );
			set.sort( {active: "kind", direction: "asc"} );
			expect( set.current().isAdhoc ).toBe( true );
			expect( set.canRemove( set.current() ) ).toBe( true );
			expect( set.canRemove( View.copy(set.current()) ) ).toBe( true );//the copy the settings panel edits
		} );

		it( 'does not take the fallback a pick list shows which is no view of the set', async ()=>{
			const { set } = await load( stored([trash()]), {offered} );
			expect( names(set) ).toEqual( ["Default"] );
			expect( set.canRemove( set.current() ) ).toBe( false );
		} );
	} );

	//no rows and a failed read must not look alike:  the first save of a starting set writes every row
	describe( 'a failed read', ()=>{
		afterEach( ()=>vi.restoreAllMocks() );
		const failing = async ( rows:Record<string,unknown>={} )=>{
			const made = create( rows );
			made.service.loadRows.mockRejectedValueOnce( new Error('down') );
			const warn = silence();
			await made.set.load( route(), schema );
			expect( warn ).toHaveBeenCalled();
			return made;
		};

		it( "shows the route's views, and refuses every change with the read's error until a read succeeds", async ()=>{
			const { set, service, writes } = await failing();
			expect( names(set) ).toEqual( ["Default", "Users"] );
			for( const change of [()=>set.add(), ()=>set.rename( set.current(), "x" ), ()=>set.move( set.current(), 1 ), ()=>set.remove( set.current() )] ){
				service.loadRows.mockRejectedValueOnce( new Error('still down') );
				await expect( change() ).rejects.toThrow( 'still down' );
			}
			expect( names(set) ).toEqual( ["Default", "Users"] );
			expect( writes() ).toEqual( [] );
		} );

		it( 'tries the read again with the next change, and makes the change once it succeeds', async ()=>{
			const { set, writes } = await failing();
			const renamed = set.rename( set.views()[1], "Mine" ), moved = set.move( set.views()[0], 1 );
			expect( names(set) ).toEqual( ["Default", "Users"] );//not before the read
			await Promise.all( [renamed, moved] );
			expect( names(set) ).toEqual( ["Mine", "Default"] );
			expect( writes() ).toEqual( ["things/views/default", "things/views/mine", "things/views", "things/views"] );//each made in its turn:  the first save, then the new order
			const again = set.rename( set.views()[0], "Ours" );
			expect( names(set) ).toEqual( ["Ours", "Default"] );//read now:  at once
			await again;
		} );

		it( "shows the saved views the retry finds, and refuses the change made to the route's", async ()=>{
			const { set, writes, held } = await failing( stored([make("Mine")]) );
			await expect( set.remove( set.views()[1] ) ).rejects.toThrow( 'make the change again' );//the route's Users, which the saved view is not
			expect( names(set) ).toEqual( ["Mine"] );
			expect( writes() ).toEqual( [] );
			expect( held() ).toEqual( {index: ["mine"], rows: ["mine"]} );
			await set.rename( set.current(), "Ours" );
			expect( writes() ).toEqual( ["things/views/ours", "things/views", "-things/views/mine"] );
		} );

		//#588 review #4:  the host told once the change is made, not of what the user did while the read was out
		it( 'tells the host of the view a change puts on screen once the read lands, and of no tab picked meanwhile', async ()=>{
			const { set } = await failing();
			const shown = vi.fn();
			const moved = set.move( set.views()[1], 0, shown );
			set.select( 1 );//the user's, while the read is out
			await moved;
			expect( shown ).not.toHaveBeenCalled();
			expect( names(set) ).toEqual( ["Users", "Default"] );
			const unread = await failing();
			const added = unread.set.add( shown );
			expect( shown ).not.toHaveBeenCalled();
			await added;
			expect( shown ).toHaveBeenCalledTimes( 1 );
			expect( unread.set.current().name ).toBe( "View 3" );
		} );

		it( "tells the host of the saved views the read puts on screen in the route's place", async ()=>{
			const { set } = await failing( stored([make("Mine")]) );
			const shown = vi.fn();
			await expect( set.remove( set.views()[1], shown ) ).rejects.toThrow( 'make the change again' );
			expect( shown ).toHaveBeenCalledTimes( 1 );
		} );

		//reviews-issue/589-views-draft.md #12:  the toolbar's Save took the draft at the click, and then dropped the one changed while
		//the read was out
		it( "saves a view's draft as it stands once the read lands", async ()=>{
			const { set, service } = await failing();
			set.sort( {active: "kind", direction: "asc"} );
			const saving = set.saveDraft( set.current() );
			set.edit( view=>{ view.limit = 100; } );
			await saving;
			expect( names(set) ).toEqual( ["Default", "Users"] );
			const row = JSON.parse( service.rows.get("things/views/default")! );
			expect( [row.sort[0].active, row.limit] ).toEqual( ["kind", 100] );
		} );
	} );

	//a pick list offers no view of the deleted rows, on a set that is the list page's too
	describe( 'a view the host does not offer', ()=>{
		it( 'stays out of the views, and in what a first save writes', async ()=>{
			const { set, writes, held } = create( {}, {offered} );
			await set.load( [make(undefined), trash()], schema );
			expect( names(set) ).toEqual( ["Default"] );
			set.sort( {active: "kind", direction: "asc"} );
			await set.saveDraft( set.current() );
			expect( names(set) ).toEqual( ["Default"] );
			expect( writes() ).toEqual( ["things/views/default", "things/views/trash", "things/views"] );
			expect( held() ).toEqual( {index: ["default", "trash"], rows: ["default", "trash"]} );
		} );

		it( 'opens on the first that is offered where the remembered view is not, without writing the selection', async ()=>{
			remember( "trash" );
			const { set } = await load( stored([trash(), make("A"), make("B")]), {offered} );
			expect( names(set) ).toEqual( ["A", "B"] );
			expect( set.current().name ).toBe( "A" );
			set.sort( {active: "kind", direction: "asc"} );
			expect( remembered() ).toBe( "trash" );
			set.select( 1 );
			expect( remembered() ).toBe( "b" );//a pick is the user's word
		} );

		it( "shows the route's default view alone where none is offered, and a Save adds it to the set", async ()=>{
			const { set, writes, held } = await load( stored([trash()]), {offered} );
			expect( names(set) ).toEqual( ["Default"] );
			set.select( 0 );
			expect( remembered() ).toBeNull();
			await set.remove( set.current() );//not the set's
			expect( writes() ).toEqual( [] );
			set.sort( {active: "kind", direction: "asc"} );
			await set.saveDraft( set.current() );
			expect( names(set) ).toEqual( ["Default"] );
			expect( writes() ).toEqual( ["things/views/default", "things/views"] );
			expect( held() ).toEqual( {index: ["trash", "default"], rows: ["default", "trash"]} );
		} );

		it( "saves the fallback under the next free name where the set has its own", async ()=>{
			const hidden = trash();
			hidden.name = "Default";
			const { set, held } = await load( stored([hidden]), {offered} );
			set.sort( {active: "kind", direction: "asc"} );
			await set.saveDraft( set.current() );
			expect( names(set) ).toEqual( ["Default 2"] );
			expect( held() ).toEqual( {index: ["default", "default%202"], rows: ["default", "default%202"]} );
		} );

		//reviews-issue/589-views-draft.md #9 hid the list page's draft of a view, filtered on the deleted rows, from a pick list.  #591:
		//the pick list's own terms keep those rows out, and its box has to show the filter it runs under
		it( "shows a view under its draft though the draft is one it would not offer as a view", async ()=>{
			const page = await load( stored([make("A"), make("B")]) );
			page.set.edit( view=>{ view.filter = trash().filter; } );
			const { set } = await load( stored([make("A"), make("B")]), {offered} );
			expect( names(set) ).toEqual( ["A*", "B"] );
			expect( set.current().filter ).toBe( "has:deleted" );
		} );
	} );

	//a draft needs no read:  the route's views alone
	const unread = ()=>{
		const { set } = create();
		set.reset( route(), schema );
		return set;
	};
	const kindFirst = ( view:View )=>{
		const copy = View.copy( view );
		copy.sort = [{active: "kind", direction: "desc"}];
		return copy;
	};

	describe( 'show', ()=>{
		it( "puts an Adhoc draft in its view's place, under its name, and replaces it on the next show", ()=>{
			const set = unread();
			set.select( 1 );
			const shown = kindFirst( set.current() );
			set.show( shown );
			expect( names(set) ).toEqual( ["Default", "Users*"] );
			expect( set.current() ).toBeInstanceOf( ThingView );//a host may hand it a base View
			expect( shown.type ).toBe( ViewType.System );//the caller's copy is left alone
			const again = View.copy( set.current() );
			again.limit = 50;
			set.show( again );
			expect( names(set) ).toEqual( ["Default", "Users*"] );
			expect( [set.current().limit, set.current().sort[0].active] ).toEqual( [50, "kind"] );
		} );

		it( 'makes no draft of a view shown as it is, and drops one changed back', ()=>{
			const set = unread();
			const view = set.current();
			set.show( view );
			expect( set.current() ).toBe( view );
			set.show( kindFirst(view) );
			expect( set.current().isAdhoc ).toBe( true );
			set.show( View.copy(view) );
			expect( set.current() ).toBe( view );
		} );

		it( 'leaves the remembered view as it was', ()=>{
			const set = unread();
			set.show( kindFirst(set.current()) );
			expect( set.index() ).toBe( 0 );
			expect( remembered() ).toBeNull();//a Show is not a pick
		} );
	} );

	it( 'sorts on a draft, the column first and the rest kept', ()=>{
		const set = unread();
		set.current().sort = [{active: "name", direction: "asc"}, {active: "kind", direction: "asc"}];
		set.sort( {active: "kind", direction: "desc"} );
		expect( set.current().isAdhoc ).toBe( true );
		expect( set.current().sort ).toEqual( [{active: "kind", direction: "desc"}, {active: "name", direction: "asc"}] );
		expect( set.routeDefault!.sort[0].active ).toBe( "name" );//the view it came from is untouched
	} );

	it( 'edits the view shown on its draft', ()=>{
		const set = unread();
		set.edit( view=>{ view.limit = 100; } );
		expect( [set.current().limit, set.current().isAdhoc] ).toEqual( [100, true] );
		expect( set.routeDefault!.limit ).toBe( 25 );
	} );

	describe( 'select', ()=>{
		it( 'remembers the view by its key, and keeps the draft of the tab left', ()=>{
			const set = unread();
			set.sort( {active: "kind", direction: "asc"} );
			expect( set.select( 1 ) ).toBe( true );
			expect( names(set) ).toEqual( ["Default*", "Users"] );
			expect( set.current().name ).toBe( "Users" );
			expect( remembered() ).toBe( "users" );
			set.select( 0 );
			expect( [set.current().isAdhoc, set.current().sort[0].active] ).toEqual( [true, "kind"] );
		} );

		it( 'does nothing for an index that is not there', ()=>{
			const set = unread();
			expect( set.select( 3 ) ).toBe( false );
			expect( set.current().name ).toBe( "Default" );
		} );
	} );

	describe( 'drafts', ()=>{
		const kind = {active: "kind", direction: "asc"} as const;
		const drafts = ( user="u1" )=>JSON.parse( localStorage.getItem(`${user}/things/drafts`) ?? "null" ) as Record<string,{name?:string, sort:{active:string}[], limit:number}>|null;
		const two = ()=>stored( [make("A"), make("B")] );
		afterEach( ()=>vi.restoreAllMocks() );

		it( 'keeps one a view, each in its own tab', async ()=>{
			const { set, writes } = await load( two() );
			set.sort( kind );
			set.select( 1 );
			set.edit( view=>{ view.limit = 50; } );
			expect( names(set) ).toEqual( ["A*", "B*"] );
			expect( [set.views()[0].sort[0].active, set.views()[0].limit, set.views()[1].sort[0].active, set.views()[1].limit] ).toEqual( ["kind", 25, "name", 50] );
			expect( writes() ).toEqual( [] );//the browser's, not the profile's
		} );

		it( "writes each change to the browser under the user's key and the set's, by the view's key and without the name", async ()=>{
			const { set } = await load( two() );
			set.sort( kind );
			set.select( 1 );
			set.edit( view=>{ view.limit = 50; } );
			expect( Object.keys(drafts()!) ).toEqual( ["a", "b"] );
			expect( drafts()!["a"].sort[0].active ).toBe( "kind" );
			expect( drafts()!["b"].limit ).toBe( 50 );
			expect( "name" in drafts()!["a"] ).toBe( false );
		} );

		it( "saves one over its view, the others kept", async ()=>{
			const { set, service, writes } = await load( two() );
			set.sort( kind );
			set.select( 1 );
			set.edit( view=>{ view.limit = 50; } );
			await set.saveDraft( set.current() );
			expect( names(set) ).toEqual( ["A*", "B"] );
			expect( [set.current().isUser, set.current().limit] ).toEqual( [true, 50] );
			expect( writes() ).toEqual( ["things/views/b"] );
			expect( JSON.parse(service.rows.get("things/views/b")!).limit ).toBe( 50 );
			expect( Object.keys(drafts()!) ).toEqual( ["a"] );
		} );

		it( "saves the whole set as the user's on a built-in view's Save, with that view changed", async ()=>{
			const { set, service, writes } = await load();
			set.select( 1 );
			set.sort( kind );
			await set.saveDraft( set.current() );
			expect( names(set) ).toEqual( ["Default", "Users"] );
			expect( writes() ).toEqual( ["things/views/default", "things/views/users", "things/views"] );
			expect( JSON.parse(service.rows.get("things/views/users")!).sort[0].active ).toBe( "kind" );
			expect( drafts() ).toBeNull();
		} );

		it( 'discards one, the view as saved shown again, and says where there was none', async ()=>{
			const { set, writes } = await load( two() );
			const saved = set.current();
			set.sort( kind );
			expect( set.discard( set.current() ) ).toBe( true );
			expect( set.current() ).toBe( saved );
			expect( drafts() ).toBeNull();
			expect( set.discard( set.current() ) ).toBe( false );
			expect( writes() ).toEqual( [] );
		} );

		it( "rebuilds every tab's draft on a reload, on the remembered view", async ()=>{
			const first = await load( two() );
			first.set.sort( kind );
			first.set.select( 1 );
			first.set.edit( view=>{ view.limit = 50; } );
			const { set } = await load( two() );
			expect( names(set) ).toEqual( ["A*", "B*"] );
			expect( set.current() ).toBeInstanceOf( ThingView );
			expect( [set.current().key, set.current().limit, set.views()[0].sort[0].active] ).toEqual( ["b", 50, "kind"] );
			await set.saveDraft( set.views()[0] );//a draft read back saves as one made here
			expect( names(set) ).toEqual( ["A", "B*"] );
		} );

		it( 'drops the draft of a view deleted, at once, so a view that takes its name has none', async ()=>{
			const { set } = await load( two() );
			set.select( 1 );
			set.sort( kind );
			await set.remove( set.current() );
			expect( drafts() ).toBeNull();
			await set.add();
			expect( names(set) ).toEqual( ["A", "View 2"] );
			await set.rename( set.current(), "B" );
			expect( names(set) ).toEqual( ["A", "B"] );
		} );

		it( 'drops one whose view is gone when it is read back, there too', async ()=>{
			localStorage.setItem( "u1/things/drafts", JSON.stringify({a: kindFirst( make("A") ).toJson(undefined), gone: make("Gone").toJson(undefined)}) );
			const { set } = await load( two() );
			expect( names(set) ).toEqual( ["A*", "B"] );
			expect( Object.keys(drafts()!) ).toEqual( ["a"] );
		} );

		it( 'drops one that can no longer be made a view of', async ()=>{
			localStorage.setItem( "u1/things/drafts", JSON.stringify({a: {fields: 5}}) );
			const warn = silence();
			const { set } = await load( two() );
			expect( warn ).toHaveBeenCalled();
			expect( names(set) ).toEqual( ["A", "B"] );
			expect( drafts() ).toBeNull();
		} );

		it( 'renames the view under a draft, so that neither a reload nor a Save puts the old name back', async ()=>{
			const first = await load( two() );
			first.set.sort( kind );
			await first.set.rename( first.set.current(), "Z" );
			const rows = Object.fromEntries( [...first.service.rows].map( ([key, value])=>[key, JSON.parse(value)] ) );
			const { set, service } = await load( rows );
			expect( names(set) ).toEqual( ["Z*", "B"] );
			await set.saveDraft( set.current() );
			const row = JSON.parse( service.rows.get("things/views/z")! );
			expect( [row.name, row.sort[0].active] ).toEqual( ["Z", "kind"] );
		} );

		//reviews-issue/views-by-name.md #2:  the browser moved them only once the whole write landed, so a rename whose old row was
		//not deleted left them under a key the profile no longer named
		it( "keeps a renamed view's under whichever key the profile holds after a write that fails part way", async ()=>{
			const reload = async ( service:MockProfileService )=>load( Object.fromEntries( [...service.rows].map( ([key, value])=>[key, JSON.parse(value)] ) ) );
			const first = await load( two() );
			first.set.sort( kind );
			const save = first.service.save.getMockImplementation()!;
			first.service.save.mockImplementation( async ( key:string, value:string|null )=>{
				if( value==null )
					throw new Error( 'offline' );
				return save( key, value );
			} );
			await expect( first.set.rename( first.set.current(), "Z" ) ).rejects.toThrow( 'offline' );//the row and the index, not the deletion
			expect( names( (await reload( first.service )).set ) ).toEqual( ["Z*", "B"] );
			const second = await load( two() );
			second.set.sort( kind );
			second.service.save.mockRejectedValueOnce( new Error('offline') );
			await expect( second.set.rename( second.set.current(), "Y" ) ).rejects.toThrow( 'offline' );//none of it
			expect( names( (await reload( second.service )).set ) ).toEqual( ["A*", "B"] );
		} );

		it( "keeps a second user's apart", async ()=>{
			const first = await load( two() );
			first.set.sort( kind );
			const second = create( two() );
			second.service.setUser( 'u2' );
			await second.set.load( route(), schema );
			expect( names(second.set) ).toEqual( ["A", "B"] );
			second.set.select( 1 );
			second.set.edit( view=>{ view.limit = 50; } );
			expect( Object.keys(drafts("u2")!) ).toEqual( ["b"] );
			expect( Object.keys(drafts()!) ).toEqual( ["a"] );
		} );

		it( 'does not carry them over to one who signs in on the page', async ()=>{
			const { set, service } = await load();
			set.sort( kind );
			service.setUser( 'u2' );
			await set.rename( set.views()[1], "Mine" );//reads for u2, who has saved none:  the route's views stay
			expect( names(set) ).toEqual( ["Default", "Mine"] );
			expect( drafts("u2") ).toBeNull();
			expect( Object.keys(drafts()!) ).toEqual( ["default"] );
		} );

		it( 'keeps one made signed out, or before the profile is read, here alone', async ()=>{
			const { set, service } = await load();
			service.setUser( undefined );
			set.sort( kind );
			expect( set.current().isAdhoc ).toBe( true );
			const unreadSet = unread();
			unreadSet.sort( kind );
			expect( unreadSet.current().isAdhoc ).toBe( true );
			expect( localStorage.length ).toBe( 0 );
		} );

		it( 'writes one made before the read once it lands, where the set is the one it was made on', async ()=>{
			const { set } = create();
			set.reset( route(), schema );
			set.sort( kind );
			await set.move( set.views()[1], 0 );
			expect( names(set) ).toEqual( ["Users", "Default*"] );
			expect( Object.keys(drafts()!) ).toEqual( ["default"] );
		} );

		it( "leaves a pick list's fallback's out of the browser", async ()=>{
			const { set } = await load( stored([trash()]), {offered} );
			set.sort( kind );
			expect( names(set) ).toEqual( ["Default*"] );
			expect( drafts() ).toBeNull();
			set.discard( set.current() );
			expect( names(set) ).toEqual( ["Default"] );
		} );

		//reviews-issue/589-views-draft.md #1:  toJson leaves out the route's name for a column, and the draft came back under the
		//schema's
		it( "reads one back under the route's names for its columns", async ()=>{
			const columns = ["name", {name: "kind", displayName: "Type"}];
			const route = ()=>[undefined, "Users"].map( name=>ThingView.fromConfig( {name, configColumns: columns, sort: [{active: "name", direction: "asc"}]}, schema ) );
			const settings = {settings: {columns, sort: [{active: "name", direction: "asc"} as const]}};
			const first = create( {}, settings );
			await first.set.load( route(), schema );
			first.set.sort( kind );
			const { set } = create( {}, settings );
			await set.load( route(), schema );
			expect( names(set) ).toEqual( ["Default*", "Users"] );
			expect( set.current().fields.find( f=>f.name=="kind" )!.displayName ).toBe( "Type" );
		} );

		//reviews-issue/589-views-draft.md #2:  a failed write had already taken the draft out of the browser, so a reload lost it
		it( 'keeps one in the browser until the profile holds its Save or its Delete', async ()=>{
			const { set, service } = await load( two() );
			set.sort( kind );
			set.select( 1 );
			set.sort( kind );
			service.save.mockRejectedValueOnce( new Error('offline') );
			await expect( set.saveDraft( set.current() ) ).rejects.toThrow( 'offline' );
			service.save.mockRejectedValueOnce( new Error('offline') );
			await expect( set.remove( set.views()[0] ) ).rejects.toThrow( 'offline' );
			expect( names(set) ).toEqual( ["B"] );
			expect( Object.keys(drafts()!) ).toEqual( ["a", "b"] );
			const reloaded = await load( two() );//the profile as it was:  neither write landed
			expect( names(reloaded.set) ).toEqual( ["A*", "B*"] );
		} );

		//reviews-issue/589-views-draft.md #4:  each tab wrote the whole entry from its own drafts, over the other's
		it( 'leaves those another tab wrote as they are', async ()=>{
			const one = await load( two() ), other = await load( two() );
			one.set.sort( kind );
			other.set.select( 1 );
			other.set.sort( kind );
			expect( Object.keys(drafts()!) ).toEqual( ["a", "b"] );
			other.set.discard( other.set.current() );
			expect( Object.keys(drafts()!) ).toEqual( ["a"] );
		} );

		//reviews-issue/589-views-draft.md #7:  one equal to its view, written by a tab that had not seen the view saved, showed the dot
		it( 'drops one that shows what its view does when it is read back', async ()=>{
			localStorage.setItem( "u1/things/drafts", JSON.stringify({a: make("A").toJson(undefined), b: kindFirst( make("B") ).toJson(undefined)}) );
			const { set } = await load( two() );
			expect( names(set) ).toEqual( ["A", "B*"] );
			expect( Object.keys(drafts()!) ).toEqual( ["b"] );
		} );

		//reviews-issue/589-views-draft.md #11:  the last user's stayed on screen until a change read for the new one, and that read
		//dropped the new one's too
		it( "takes the last user's off the screen as another signs in on the page, and keeps the new one's", async ()=>{
			const { set, service } = await load();
			set.sort( kind );
			service.setUser( 'u2' );
			expect( names(set) ).toEqual( ["Default", "Users"] );
			set.select( 1 );
			set.sort( kind );
			expect( names(set) ).toEqual( ["Default", "Users*"] );
			await set.rename( set.views()[0], "Mine" );
			expect( names(set) ).toEqual( ["Mine", "Users*"] );
			expect( Object.keys(drafts("u2")!) ).toEqual( ["users"] );
			expect( Object.keys(drafts()!) ).toEqual( ["default"] );
		} );

		//reviews-issue/589-views-draft.md #15:  every load wrote the entry, changed or not
		it( 'writes nothing to the browser at a load that changes no draft', async ()=>{
			const first = await load( two() );
			first.set.sort( kind );
			const setItem = vi.spyOn( Storage.prototype, 'setItem' );
			await load( two() );
			expect( setItem.mock.calls.filter( ([key])=>key.endsWith("/drafts") ) ).toEqual( [] );
		} );
	} );
} );
//#595:  the slice's column is a change to the view, and its value the browser's, kept beside the drafts
describe( 'ViewSet slice', ()=>{
	const schema = schemaOf( "Thing", id(), required("name"), {name: "kind", type: {kind: "ENUM", name: "Kind"}}, scalar("size", "UInt") );
	const route = ( sliceBy?:string )=>[View.fromConfig( {configColumns: ["name", "kind"], sort: [], sliceBy}, schema ), View.fromConfig( {name: "Other", configColumns: ["name"], sort: [], sliceBy}, schema )];
	const load = async ( service=new MockProfileService(), sliceBy="kind", options:Partial<ViewSetOptions<View>>={} )=>{
		const profileStore = runInInjectionContext( Injector.create({providers: [{provide: IPROFILE_SERVICE, useValue: service}]}), ()=>new ProfileStore() );
		const set = new ViewSet( {type: View, key: "things", profileStore, prefs: new LocalPrefs(), ...options} );
		await set.load( route(sliceBy || undefined), schema );
		return { set, service };
	};
	const stored = ()=>JSON.parse( localStorage.getItem("u1/things/slices") ?? "null" );
	beforeEach( ()=>localStorage.clear() );

	it( 'narrows the view shown to a value, on a copy to query with, and leaves the view no draft', async ()=>{
		const { set } = await load();
		expect( [set.slice(), set.sliced()===set.current()] ).toEqual( [undefined, true] );
		set.setSlice( "a" );
		expect( [set.slice(), set.sliced().slice, set.current().slice, set.current().isAdhoc] ).toEqual( ["a", "a", undefined, false] );
		expect( set.sliced() ).toBe( set.sliced() );//reviews-issue/595-views-slice-panel.md #14:  one copy, which a host that holds its rows reads on every push
		set.setSlice( null );//the rows with none
		expect( set.slice() ).toBeNull();
		set.setSlice( undefined );
		expect( [set.slice(), stored()] ).toEqual( [undefined, null] );
	} );
	it( 'keeps a value a view, and takes nothing for a view that is not sliced', async ()=>{
		const { set } = await load();
		set.setSlice( "a" );
		set.select( 1 );
		expect( set.slice() ).toBeUndefined();
		set.setSlice( "b" );
		set.select( 0 );
		expect( [set.slice(), stored()] ).toEqual( ["a", {default: {field: "kind", value: "a"}, other: {field: "kind", value: "b"}}] );
		const bare = await load( new MockProfileService(), "" );
		bare.set.setSlice( "a" );
		expect( bare.set.slice() ).toBeUndefined();
	} );
	//reviews-issue/595-views-slice-panel.md #12:  the toolbar, the panel and the header each switched the column themselves
	it( "switches the view's column on its draft, and says where it was already", async ()=>{
		const { set } = await load();
		expect( [set.setSliceBy( "kind" ), set.current().isAdhoc] ).toEqual( [false, false] );
		expect( [set.setSliceBy( "size" ), set.current().sliceBy, set.current().isAdhoc] ).toEqual( [true, "size", true] );
		expect( [set.setSliceBy( undefined ), set.current().sliceBy] ).toEqual( [true, undefined] );
	} );
	it( 'holds the value while the view is sliced by its column', async ()=>{
		const { set } = await load();
		set.setSlice( "a" );
		set.edit( view=>{ view.sliceBy = "size"; } );
		expect( [set.current().isAdhoc, set.slice()] ).toEqual( [true, undefined] );
		set.discard( set.current() );
		expect( set.slice() ).toBe( "a" );
	} );
	it( 'survives a reload, but is no part of what a Save writes', async ()=>{
		const { set, service } = await load();
		set.setSlice( "a" );
		set.edit( view=>{ view.limit = 50; } );
		await set.saveDraft( set.current() );
		expect( JSON.parse(service.rows.get("things/views/default")!) ).toMatchObject( {sliceBy: "kind", limit: 50} );
		expect( [...service.rows.values()].join() ).not.toContain( '"a"' );
		const reloaded = await load( service );
		expect( [reloaded.set.slice(), reloaded.set.sliced().slice] ).toEqual( ["a", "a"] );
	} );
	it( "goes with its view, and drops a stored one that is no view's or no value", async ()=>{
		const service = new MockProfileService();
		const { set } = await load( service );
		set.setSlice( "a" );
		await set.duplicate( set.current() );//the set is the user's:  Default, Default 2, Other
		set.setSlice( "c" );
		await set.remove( set.current() );
		expect( stored() ).toEqual( {default: {field: "kind", value: "a"}} );
		localStorage.setItem( "u1/things/slices", JSON.stringify({default: {field: "kind", value: {}}, other: {field: "kind", value: 3}, gone: {field: "kind", value: "a"}}) );
		const reloaded = await load( service );
		expect( stored() ).toEqual( {other: {field: "kind", value: 3}} );
		reloaded.set.select( 1 );
		expect( reloaded.set.views().map( v=>v.name ) ).toEqual( ["Default", "Other"] );
	} );
	//reviews-issue/595-views-slice-panel.md #8:  a Delete took the slice out of the browser at once, where it leaves the draft until
	//the profile holds the Delete, so a failed write brought the view back without it
	it( "keeps a deleted view's in the browser until the profile holds the Delete", async ()=>{
		const { set, service } = await load();
		set.setSlice( "a" );
		service.save.mockRejectedValueOnce( new Error('offline') );
		await expect( set.remove( set.current() ) ).rejects.toThrow( 'offline' );
		expect( stored() ).toEqual( {default: {field: "kind", value: "a"}} );
		const reloaded = await load( service );//the profile as it was
		reloaded.set.select( 0 );
		expect( reloaded.set.slice() ).toBe( "a" );
	} );
	//reviews-issue/595-views-slice-panel.md #9:  a pick list's fallback became a view of the set with its Save, and left its slice behind
	it( "keeps a pick list's fallback's through its Save", async ()=>{
		const service = new MockProfileService();
		service.rows.set( "things/views", JSON.stringify(["other"]) );
		service.rows.set( "things/views/other", JSON.stringify(route("kind")[1].toJson(undefined)) );
		const { set } = await load( service, "kind", {offered: view=>view.name!="Other"} );
		expect( set.views().map( v=>v.name ) ).toEqual( ["Default"] );
		set.setSlice( "a" );
		set.edit( view=>{ view.limit = 50; } );
		await set.saveDraft( set.current() );
		expect( [set.current().key, set.slice(), stored()] ).toEqual( ["default", "a", {default: {field: "kind", value: "a"}}] );
	} );
	it( "is off where the route's list is not sliced", async ()=>{
		const profileStore = runInInjectionContext( Injector.create({providers: [{provide: IPROFILE_SERVICE, useValue: new MockProfileService()}]}), ()=>new ProfileStore() );
		expect( new ViewSet( {type: View, key: "things", profileStore, prefs: new LocalPrefs(), settings: {canSlice: false}} ).canSlice ).toBe( false );
		expect( new ViewSet( {type: View, key: "things", profileStore, prefs: new LocalPrefs()} ).canSlice ).toBe( true );
	} );
} );
//#596:  the group column is a change to the view, and the groups collapsed the browser's, kept beside the drafts
describe( 'ViewSet group', ()=>{
	const schema = schemaOf( "Thing", id(), required("name"), {name: "kind", type: {kind: "ENUM", name: "Kind"}}, scalar("size", "UInt") );
	const route = ( groupBy?:string )=>[View.fromConfig( {configColumns: ["name", "kind"], sort: [], groupBy}, schema ), View.fromConfig( {name: "Other", configColumns: ["name"], sort: [], groupBy}, schema )];
	const load = async ( service=new MockProfileService(), groupBy="kind" )=>{
		const profileStore = runInInjectionContext( Injector.create({providers: [{provide: IPROFILE_SERVICE, useValue: service}]}), ()=>new ProfileStore() );
		const set = new ViewSet( {type: View, key: "things", profileStore, prefs: new LocalPrefs()} );
		await set.load( route(groupBy || undefined), schema );
		return { set, service };
	};
	const stored = ()=>JSON.parse( localStorage.getItem("u1/things/collapsed") ?? "null" );
	beforeEach( ()=>localStorage.clear() );

	it( 'groups the view shown on its draft, and says whether that changed it', async ()=>{
		const { set } = await load();
		expect( [set.setGroupBy( "kind" ), set.current().isAdhoc] ).toEqual( [false, false] );
		expect( [set.setGroupBy( "size" ), set.current().groupBy, set.current().isAdhoc] ).toEqual( [true, "size", true] );
		expect( [set.setGroupBy( undefined ), set.current().groupBy] ).toEqual( [true, undefined] );
	} );
	it( "collapses a group and opens it again, a view's own, leaving the view no draft", async ()=>{
		const { set } = await load();
		set.toggleGroup( "string:a" );
		set.toggleGroup( "string:b" );
		expect( [[...set.collapsed()], set.current().isAdhoc] ).toEqual( [["string:a", "string:b"], false] );
		set.select( 1 );
		expect( set.collapsed().size ).toBe( 0 );
		set.toggleGroup( "string:c" );
		set.select( 0 );
		set.toggleGroup( "string:a" );
		expect( [[...set.collapsed()], stored()] ).toEqual( [["string:b"], {default: {field: "kind", value: ["string:b"]}, other: {field: "kind", value: ["string:c"]}}] );
		set.toggleGroup( "string:b" );
		expect( stored() ).toEqual( {other: {field: "kind", value: ["string:c"]}} );
	} );
	it( 'holds them while the view is grouped by their column, and takes none for a view that is not grouped', async ()=>{
		const { set } = await load();
		set.toggleGroup( "string:a" );
		set.setGroupBy( "size" );
		expect( set.collapsed().size ).toBe( 0 );
		set.discard( set.current() );
		expect( [...set.collapsed()] ).toEqual( ["string:a"] );
		const bare = await load( new MockProfileService(), "" );
		bare.set.toggleGroup( "string:a" );
		expect( bare.set.collapsed().size ).toBe( 0 );
	} );
	it( "survives a reload, is no part of what a Save writes, goes with its view, and drops a stored one that is no view's or no keys", async ()=>{
		const { set, service } = await load();
		set.toggleGroup( "string:a" );
		set.edit( view=>{ view.limit = 50; } );
		await set.saveDraft( set.current() );
		expect( JSON.parse(service.rows.get("things/views/default")!) ).toMatchObject( {groupBy: "kind", limit: 50} );
		expect( [...service.rows.values()].join() ).not.toContain( "string:a" );
		expect( [...( await load(service) ).set.collapsed()] ).toEqual( ["string:a"] );
		set.select( 1 );
		set.toggleGroup( "string:b" );
		await set.remove( set.current() );
		expect( stored() ).toEqual( {default: {field: "kind", value: ["string:a"]}} );
		localStorage.setItem( "u1/things/collapsed", JSON.stringify({default: {field: "kind", value: "a"}, gone: {field: "kind", value: ["string:a"]}}) );
		await load( service );
		expect( stored() ).toBeNull();
	} );
} );