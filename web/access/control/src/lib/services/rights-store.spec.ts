import { signal } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { HttpErrorResponse } from '@angular/common/http';
import { AUTH_STORE } from 'jde-framework';
import { User as SignedIn } from 'jde-spa';
import { flush } from 'jde-spa/testing';
import { UserRightsRow } from '../model/effective-right';
import { Rights } from '../model/permission';
import { Resource } from '../model/resource';
import { AccessService } from './access-service';
import { canRead, heldRights, OwnRights, RightsStore, SlugResources } from './rights-store';

//a table's resource row:  enforced, or as the install leaves it
const table = ( key:string, enforced:boolean ):Resource=>{
	const [schemaName, slug] = key.split( '/' );
	return new Resource( {id: 1, schemaName, slug, allowed: 255, deleted: enforced ? null : '2026-09-21T00:00:00Z'} );
};
//a row of the caller's own rights, on the table or on one row of it
const own = ( key:string, effective:Rights, {criteria, enforced=true}:{criteria?:string; enforced?:boolean}={} ):UserRightsRow=>{
	const [schemaName, slug] = key.split( '/' );
	return { resource: {id: 1, schemaName, slug, criteria, deleted: enforced ? null : '2026-09-21T00:00:00Z'}, allowed: effective, denied: 0, effective, sources: [] };
};
const refusal = ( status:number )=>new HttpErrorResponse( {status} );

//#232:  what AuthGuard refuses a page on.  It may only say no where the server would.
describe( 'canRead', ()=>{
	const groups = 'gateway/histGroups';
	it.each<[string, OwnRights['resources'], OwnRights['rows'], boolean|undefined]>( [
		['a table with no row is open', [], [], true],
		['a table nothing enforces is open, to a session nobody signed in to as well', [table(groups, false)], [], true],
		['an enforced table takes a row', [table(groups, true)], [], false],
		['Read on it opens it', [table(groups, true)], [own(groups, Rights.Read)], true],
		['another right does not', [table(groups, true)], [own(groups, Rights.Update)], false],
		['a denied Read does not', [table(groups, true)], [{...own(groups, Rights.None), allowed: Rights.Read, denied: Rights.Read}], false],
		['Read on one row of it opens the pages under it', [table(groups, true)], [own(groups, Rights.Read, {criteria: 'a1b2'})], true],
		["the same slug in another schema is another table", [table(groups, true)], [own('app/histGroups', Rights.Read)], false],
		['an enforced table is not known without the rights', [table(groups, true)], undefined, undefined],
		['nothing is known without the tables', undefined, [], undefined],
		['nor where the list is refused', 'refused', [], undefined],
		['but a row of the caller\'s says its table is enforced', 'refused', [own(groups, Rights.Update)], false],
		['or that it is not', 'refused', [own(groups, Rights.None, {enforced: false})], true],
		['and Read on it is Read', undefined, [own(groups, Rights.Read)], true]
	] )( '%s', ( _, resources, rows, expected )=>{
		expect( canRead(groups, {resources, rows}) ).toBe( expected );
	} );
	it( 'knows the list of tables is enforced, and unread, where it is refused', ()=>{
		expect( canRead('access/resources', {resources: 'refused', rows: []}) ).toBe( false );
		expect( canRead('access/resources', {resources: undefined, rows: []}) ).toBeUndefined();
	} );
} );

//#760:  what a page offers on a row, as Authorize::Check and TestAdmin would answer.  The table's row first:  nothing behind it is
//looked at while it is not enforced;  then the row's own where it has one enforced, else the table's.
describe( 'heldRights', ()=>{
	const flows = 'gateway/flows', guid = 'f1';
	const row = ( criteria:string|null, enforced=true )=>({ criteria, deleted: enforced ? null : '2026-09-21T00:00:00Z' });
	const RU = Rights.Read | Rights.Update;
	it.each<[string, OwnRights['resources'], OwnRights['rows'], SlugResources, [Rights|undefined, Rights|undefined, boolean|undefined]]>( [
		['a table nothing enforces gives every right, the grants too', [table(flows, false)], [], [row(null, false), row(guid)], [Rights.All, Rights.All, true]],
		["a row with none of its own is the table's", [table(flows, true)], [own(flows, Rights.Read)], [row(null)], [Rights.Read, Rights.Read, false]],
		["a row of its own, enforced, is its own", [table(flows, true)], [own(flows, Rights.Read), own(flows, RU, {criteria: guid})], [row(null), row(guid)], [Rights.Read, RU, false]],
		['and holds nothing for a caller with no grant there', [table(flows, true)], [own(flows, Rights.All)], [row(null), row(guid)], [Rights.All, Rights.None, false]],
		["a row of its own that isn't enforced is the table's", [table(flows, true)], [own(flows, RU), own(flows, Rights.Read, {criteria: guid, enforced: false})], [row(null), row(guid, false)], [RU, RU, false]],
		["the guest, who may read no list, sees the table's by its own row on it", 'refused', [own(flows, Rights.Read)], 'refused', [Rights.Read, Rights.Read, false]],
		["and a row's own where they hold a grant on it", 'refused', [own(flows, Rights.Read), own(flows, RU, {criteria: guid})], 'refused', [Rights.Read, RU, false]],
		["a row is not known where the table's rows did not load", [table(flows, true)], [own(flows, Rights.Read)], undefined, [Rights.Read, undefined, undefined]],
		['nothing enforced is known without the rights', [table(flows, true)], undefined, [row(null)], [undefined, undefined, undefined]],
		['nor where nothing says the table is enforced', undefined, [], undefined, [undefined, undefined, undefined]]
	] )( '%s', ( _, resources, rows, slug, [table_, row_, administers] )=>{
		expect( heldRights(flows, guid, {resources, rows}, slug) ).toEqual( {table: table_, row: row_, administers} );
	} );
	it( "grants on a row with Administer there, or with the Enforced switch where it is enforced, unless the row denies it", ()=>{
		const tables = [table(flows, true), table('access/resources', true)], slug = [row(null), row(guid)];
		const admin = own( flows, Rights.Read | Rights.Administer, {criteria: guid} ), switches = own( 'access/resources', Rights.Delete );
		expect( heldRights(flows, guid, {resources: tables, rows: [admin]}, slug).administers ).toBe( true );
		expect( heldRights(flows, guid, {resources: tables, rows: [own(flows, Rights.Read, {criteria: guid}), switches]}, slug).administers ).toBe( true );
		expect( heldRights(flows, guid, {resources: [table(flows, true), table('access/resources', false)], rows: [switches]}, slug).administers ).toBe( false );//a switch nothing enforces is everyone's, not their administering
		const denied = { ...own( flows, Rights.None, {criteria: guid} ), denied: Rights.Administer };
		expect( heldRights(flows, guid, {resources: tables, rows: [denied, switches]}, slug).administers ).toBe( false );
	} );
	it( "takes the table's alone where no row is asked", ()=>{
		expect( heldRights(flows, undefined, {resources: [table(flows, true)], rows: [own(flows, Rights.Create | Rights.Read), own(flows, Rights.All, {criteria: guid})]}) ).toEqual( {table: Rights.Create | Rights.Read, row: Rights.Create | Rights.Read, administers: false} );
	} );
} );

describe( 'RightsStore.missing', ()=>{
	const answer = { resources: [table('access/users', true), table('access/acl', true), table('access/roles', true)], rows: [own('access/users', Rights.Read)] };
	it( 'names each of `all` the caller may not read', ()=>{
		expect( RightsStore.missing({all: ['access/users', 'access/acl']}, answer) ).toEqual( ['access/acl'] );
		expect( RightsStore.missing({all: ['access/users', 'access/groups']}, answer) ).toEqual( [] );
	} );
	it( 'names `any` only where none of them is read', ()=>{
		expect( RightsStore.missing({any: ['access/users', 'access/roles']}, answer) ).toEqual( [] );
		expect( RightsStore.missing({any: ['access/acl', 'access/roles']}, answer) ).toEqual( ['access/acl', 'access/roles'] );
	} );
	it( 'passes what it does not know', ()=>{
		expect( RightsStore.missing({all: ['access/acl']}, {resources: answer.resources, rows: undefined}) ).toEqual( [] );
	} );
} );

describe( 'RightsStore', ()=>{
	const groups = 'gateway/histGroups';
	//`server`:  what it answers now - the tables, the caller's rights, and whether it knows a user for the session
	const create = ( {user, active=false}:{user?:Partial<SignedIn>; active?:boolean}={} )=>{
		const server = { resources: [table(groups, true)] as Resource[]|HttpErrorResponse, rows: [] as UserRightsRow[]|HttpErrorResponse, slug: [{criteria: null, deleted: null}] as {criteria:string|null; deleted:string|null}[]|HttpErrorResponse, active };
		const stored = signal<SignedIn|undefined>( user as SignedIn|undefined );
		const signedIn = ()=>!!( stored()?.jwt || stored()?.id );
		const answer = <T>( x:T|HttpErrorResponse )=>x instanceof HttpErrorResponse ? Promise.reject( x ) : Promise.resolve( x );
		const access = {
			changes: signal( 0 ),
			loadResources: vi.fn( ( _refresh?:boolean )=>answer( server.resources ) ),
			ownRights: vi.fn( ()=>answer( server.rows ) ),
			queryArray: vi.fn( ( _ql:string, _vars?:object )=>answer( server.slug ) )
		};
		let guest = false;
		const auth = { identity: ()=>stored()?.id, isLoggedIn: signedIn, isGuest: ()=>guest && !signedIn(), isActive: vi.fn<()=>Promise<boolean|undefined>>( async ()=>guest = server.active ) };
		TestBed.configureTestingModule( {providers: [{ provide: AccessService, useValue: access }, { provide: AUTH_STORE, useValue: auth }]} );
		return { store: TestBed.inject( RightsStore ), server, access, auth, stored };
	};
	//the windows the store holds an answer for, for one test
	const within = async ( ages:{refusalAge?:number; passAge?:number}, test:()=>Promise<void> )=>{
		const kept = { refusalAge: RightsStore.refusalAge, passAge: RightsStore.passAge };
		Object.assign( RightsStore, ages );
		try{ await test(); }
		finally{ Object.assign( RightsStore, kept ); }
	};

	it( 'reads the tables, then the rights of who is signed in, once for everyone asking', async ()=>{
		const { store, server, access, auth } = create( {user: {id: 'opc\\alice'}} );
		server.rows = [own(groups, Rights.Read)];
		const answers = await Promise.all( [store.missing({all: [groups]}), store.missing({all: [groups]})] );
		expect( answers ).toEqual( [[], []] );
		expect( await store.missing({all: ['access/users']}) ).toEqual( [] );
		expect( access.loadResources ).toHaveBeenCalledTimes( 1 );
		expect( access.loadResources ).toHaveBeenCalledWith( true );//the page's own list may be from before an Enforced toggle
		expect( access.ownRights ).toHaveBeenCalledTimes( 1 );
		expect( auth.isActive ).not.toHaveBeenCalled();
	} );
	it( 'asks no rights of a session nobody signed in to, and refuses it what is enforced', async ()=>{
		const { store, access, auth } = create();
		expect( await store.missing({all: [groups, 'gateway/flows']}) ).toEqual( [groups] );
		expect( auth.isActive ).toHaveBeenCalledTimes( 1 );
		expect( access.ownRights ).not.toHaveBeenCalled();//a 401, for which the session would be replaced
	} );
	it( "asks the guest's, whose session the server knows a user for", async ()=>{
		const { store, server, access } = create( {active: true} );
		server.rows = [own(groups, Rights.Read)];
		expect( await store.missing({all: [groups]}) ).toEqual( [] );
		expect( access.ownRights ).toHaveBeenCalledTimes( 1 );
	} );
	it( 'passes where /serverSettings did not answer, which is no session nobody signed in to', async ()=>{
		const { store, access, auth } = create( {active: true} );
		auth.isActive.mockResolvedValueOnce( undefined );
		expect( await store.missing({all: [groups]}) ).toEqual( [] );
		expect( access.ownRights ).not.toHaveBeenCalled();
	} );

	//#760:  a row's own resource is read with the table's rows, which the list of tables' resource guards too
	it( "reads a table's rows for a row's own resource, and not where the list of tables was refused", async ()=>{
		const { store, server, access } = create( {user: {id: 'opc\\alice'}} );
		server.rows = [own(groups, Rights.Read | Rights.Update)];
		server.slug = [{criteria: null, deleted: null}, {criteria: 'g1', deleted: null}];
		expect( await store.held( groups, 'g1' ) ).toEqual( {table: Rights.Read | Rights.Update, row: Rights.None, administers: false} );
		expect( access.queryArray ).toHaveBeenCalledWith( RightsStore.slugQuery, {schemaName: 'gateway', slug: 'histGroups'} );
		expect( [await store.may( groups, undefined, Rights.Update ), await store.may( groups, 'g1', Rights.Read )] ).toEqual( [true, false] );
		access.queryArray.mockClear();
		expect( await store.may( groups, undefined, Rights.Read ) ).toBe( true );
		expect( access.queryArray ).not.toHaveBeenCalled();//the table's needs none
		server.resources = refusal( 403 );
		access.changes.set( 1 );
		expect( await store.held( groups, 'g1' ) ).toEqual( {table: Rights.Read | Rights.Update, row: Rights.Read | Rights.Update, administers: false} );//the table's, by the caller's own row on it
		expect( access.queryArray ).not.toHaveBeenCalled();
		server.resources = [table(groups, true)];
		server.slug = refusal( 403 );
		access.changes.set( 2 );
		expect( (await store.held( groups, 'g1' )).row ).toBe( Rights.Read | Rights.Update );
	} );
	//#761:  what a page greys an action with
	it( 'names the right the caller lacks, and nothing where it is held', async ()=>{
		const { store, server } = create( {user: {id: 'opc\\alice'}} );
		server.rows = [own(groups, Rights.Read)];
		expect( await store.refusal( groups, undefined, Rights.Create, 'the groups table' ) ).toBe( 'Needs Create on the groups table.' );
		expect( await store.refusal( groups, undefined, Rights.Read, 'the groups table' ) ).toBeUndefined();
		expect( await store.refusal( 'gateway/endpoint', undefined, Rights.Read, 'the endpoint' ) ).toBeUndefined();//not enforced
		expect( await store.addRefusal( groups, 'the groups table' ) ).toBe( 'Needs Create on the groups table.' );//ADD_REFUSAL, a list's Add in jde-framework
	} );
	it( 'reads again for another user', async ()=>{
		const { store, server, access, stored } = create();
		expect( await store.missing({all: [groups]}) ).toEqual( [groups] );
		server.rows = [own(groups, Rights.Read)];
		stored.set( {id: 'opc\\alice'} as SignedIn );
		expect( await store.missing({all: [groups]}) ).toEqual( [] );
		stored.set( undefined );
		expect( await store.missing({all: [groups]}) ).toEqual( [groups] );
		expect( access.loadResources ).toHaveBeenCalledTimes( 3 );
	} );
	it( 'reads again after a mutation made here', async ()=>{
		const { store, server, access } = create( {user: {id: 'opc\\alice'}} );
		server.rows = [own(groups, Rights.Read)];
		await store.missing( {all: [groups]} );
		server.rows = [];
		access.changes.set( 1 );
		expect( await store.missing({all: [groups]}) ).toEqual( [groups] );
	} );
	it( 'reads once more where the read itself found the session dead', async ()=>{
		const { store, server, access, stored } = create( {user: {id: 'opc\\alice'}} );
		server.rows = [own(groups, Rights.Read)];
		access.loadResources.mockImplementationOnce( async ()=>{ stored.set( undefined ); return [table(groups, true)]; } );
		expect( await store.missing({all: [groups]}) ).toEqual( [groups] );
		expect( access.loadResources ).toHaveBeenCalledTimes( 2 );
		expect( access.ownRights ).not.toHaveBeenCalled();
	} );

	it( 'lets a refusal stand from an answer just read', async ()=>{
		const { store, access } = create();
		await store.missing( {all: [groups]} );
		expect( await store.missing({all: [groups]}) ).toEqual( [groups] );
		expect( access.loadResources ).toHaveBeenCalledTimes( 1 );
	} );
	it( 'reads an old answer again before it refuses, for a right granted since', ()=>within( {refusalAge: -1}, async ()=>{
		const { store, server, access } = create( {user: {id: 'opc\\alice'}} );
		expect( await store.missing({all: [groups]}) ).toEqual( [groups] );
		expect( access.loadResources ).toHaveBeenCalledTimes( 2 );//the first answer was old already, and the second said the same
		server.rows = [own(groups, Rights.Read)];
		expect( await store.missing({all: [groups]}) ).toEqual( [] );
	} ) );
	it( 'reads an old answer again behind the page it let open', ()=>within( {passAge: -1}, async ()=>{
		const { store, server, access } = create( {user: {id: 'opc\\alice'}} );
		server.rows = [own(groups, Rights.Read)];
		expect( await store.missing({all: [groups]}) ).toEqual( [] );
		expect( access.loadResources ).toHaveBeenCalledTimes( 2 );
	} ) );
	it( "reads an old answer again before it says what is held, once for a page's several asks", async ()=>{
		const { store, server, access } = create( {user: {id: 'opc\\alice'}} );
		server.rows = [own(groups, Rights.Read)];
		expect( await store.may( groups, undefined, Rights.Create ) ).toBe( false );
		server.rows = [own(groups, Rights.Read | Rights.Create)];
		expect( await store.may( groups, undefined, Rights.Create ) ).toBe( false );
		expect( access.loadResources ).toHaveBeenCalledTimes( 1 );
		await within( {passAge: -1}, async ()=>expect( await Promise.all( [store.may( groups, undefined, Rights.Create ), store.may( groups, undefined, Rights.Read )] ) ).toEqual( [true, true] ) );
		expect( access.loadResources ).toHaveBeenCalledTimes( 2 );
	} );
	it( 'reads now where it is asked to', async ()=>{
		const { store, server, access } = create( {user: {id: 'opc\\alice'}} );
		await store.missing( {all: [groups]} );
		server.rows = [own(groups, Rights.Read)];
		expect( await store.missing({all: [groups]}, true) ).toEqual( [] );
		expect( access.loadResources ).toHaveBeenCalledTimes( 2 );
	} );

	it( 'refuses only the list itself where the tables are refused', async ()=>{
		const { store, server } = create();
		server.resources = refusal( 401 );
		expect( await store.missing({all: ['access/resources', groups]}) ).toEqual( ['access/resources'] );
	} );
	it( 'asks a session nobody signed in to for the tables once they are refused, again only where it is asked to', ()=>within( {refusalAge: -1, passAge: -1}, async ()=>{
		const { store, server, access } = create();
		server.resources = refusal( 401 );//which replaces the session
		expect( await store.missing({all: ['access/resources']}) ).toEqual( ['access/resources'] );
		expect( await store.missing({all: [groups]}) ).toEqual( [] );
		await flush();
		expect( access.loadResources ).toHaveBeenCalledTimes( 1 );
		server.resources = [table('access/resources', true)];
		expect( await store.missing({all: ['access/resources']}, true) ).toEqual( ['access/resources'] );
		expect( access.loadResources ).toHaveBeenCalledTimes( 2 );
	} ) );
	it( 'passes everything where nothing loaded', async ()=>{
		const { store, server } = create( {user: {id: 'opc\\alice'}} );
		server.resources = refusal( 0 );
		server.rows = refusal( 500 );
		expect( await store.missing({all: ['access/resources', groups]}) ).toEqual( [] );
	} );
	it( 'passes an enforced table where the rights did not load', async ()=>{
		const { store, server } = create( {user: {id: 'opc\\alice'}} );
		server.rows = refusal( 500 );//a hub from before userRights answered without an id
		expect( await store.missing({all: [groups]}) ).toEqual( [] );
	} );
	it( 'takes a 401 for the rights as holding none', async ()=>{
		const { store, server } = create( {user: {id: 'opc\\alice'}} );
		server.rows = refusal( 401 );
		expect( await store.missing({all: [groups]}) ).toEqual( [groups] );
	} );
} );