import { signal } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { provideRouter } from '@angular/router';
import { AUTH_STORE } from 'jde-framework';
import { AccessService } from './access-service';
import { AccessSearchProvider } from './access-search-provider';
import { Blank } from 'jde-spa/testing';
import { qlAnswering } from 'jde-framework/testing';

const rows:Record<string,{id:number,name:string,slug:string,deleted?:string}[]> = {
	users: [ {id:1, name:"John Duffy", slug:"Google-johnmduffy@gmail.com"}, {id:2, name:"alice", slug:"alice"}, {id:6, name:"johnny", slug:"johnny", deleted:"2026-10-01T00:00:00Z"} ],
	groups: [ {id:3, name:"ops", slug:"ops"} ],
	roles: [ {id:4, name:"admin", slug:"admin"} ]
};
const access = {
	queryArray: qlAnswering( rows, {unwrapped: true} ),//the server returns deleted rows unless asked for deleted:null
	loadResources: ()=>Promise.resolve( [ {id:5, name:"nodes", slug:"nodeIds", schema:"opc.nodes"} ] )
};

describe( 'AccessSearchProvider', ()=>{
	const create = ( section='access', identity=signal<string|undefined>( 'bob' ) )=>{
		TestBed.configureTestingModule({ providers: [ provideRouter( [{path: section, component: Blank}] ), {provide: AccessService, useValue: access}, {provide: AUTH_STORE, useValue: {identity}} ] });
		const provider = TestBed.inject( AccessSearchProvider );
		provider.invalidate();
		return provider;
	};

	//a site that closes the section (the opc site's config.json `closed`) has no page for a hit, and its visitor is refused the rows
	it( 'finds nothing, and asks for nothing, on a site with no Access section', async ()=>{
		access.queryArray.mockClear();
		expect( await create('gateways').search('john', 'user', 10) ).toEqual( [] );
		expect( access.queryArray ).not.toHaveBeenCalled();
	} );

	//angular-review3 #7: the route was pre-encoded and then handed to router.navigate, which encodes each command again -
	//'@' went out as '%2540', paramMap yielded '…%40…', and no Google-provisioned user resolved.  Raw segments, as
	//NodeSearchProvider has always done.
	it( 'hands the router raw segments, not a pre-encoded string', async ()=>{
		const [hit] = await create().search( 'john', 'user', 10 );//SearchService lowercases the query; searchRank only lowercases the title
		expect( hit.route ).toEqual( ['/access', 'users', 'Google-johnmduffy@gmail.com'] );
	} );

	it( 'leaves deleted users out', async ()=>{
		expect( (await create().search('john', 'user', 10)).map(h=>h.title) ).toEqual( ["John Duffy"] );
	} );

	//reviews/angular-review4.md #16:  the names were kept for a minute, whoever came next
	it( 'asks again for another user, and for nobody', async ()=>{
		const identity = signal<string|undefined>( 'bob' ), provider = create( 'access', identity );
		await provider.search( 'john', 'user', 10 );
		access.queryArray.mockClear();
		await provider.search( 'john', 'user', 10 );
		expect( access.queryArray ).not.toHaveBeenCalled();
		access.queryArray.mockRejectedValueOnce( new Error( 'refused' ) );
		identity.set( undefined );
		await expect( provider.search('john', 'user', 10) ).rejects.toThrow( 'refused' );
	} );

	it( 'routes groups and roles the same way', async ()=>{
		const provider = create();
		expect( (await provider.search('ops', 'group', 10))[0].route ).toEqual( ['/access', 'groups', 'ops'] );
		expect( (await provider.search('admin', 'role', 10))[0].route ).toEqual( ['/access', 'roles', 'admin'] );
	} );

	//#251:  a resource's page is at its schema and slug - the slug alone repeats across schemas.
	it( 'sends a resource hit to its page', async ()=>{
		expect( (await create().search('nodes', 'resource', 10))[0].route ).toEqual( ['/access', 'resources', 'opc.nodes', 'nodeIds'] );
	} );
} );