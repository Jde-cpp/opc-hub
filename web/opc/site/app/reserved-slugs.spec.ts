//The url segments under a gateway's page shadow a connection of the same slug, so three lists must agree:  the site's routes, jde-opc's
//ServerCnnctn.reservedSlugs, which the form refuses, and the gateway's ServerCnnctn::SlugError, which the create does.
import { ServerCnnctn } from 'jde-opc/testing';
import { routes } from './app.routes';

describe( 'the reserved connection slugs', ()=>{
	const reserved = [...ServerCnnctn.reservedSlugs].sort();

	it( "are the routes ahead of ':connection'", ()=>{
		const paths = routes.find( r=>r.path=='apps/gateways/:instance' )!.children!.map( r=>r.path! );
		expect( paths.at(-1) ).toBe( ':connection' );
		expect( [...new Set( paths.slice(0, -1).filter( path=>path ).map( path=>path.split('/')[0] ) )].sort() ).toEqual( reserved );
	} );
	it( "are the gateway's", async ()=>{
		const { readFileSync } = await import( 'node:fs' as string );//as string:  the workspace has no typings for node
		const source:string = readFileSync( '../../../apps/OpcGateway/src/types/ServerCnnctn.cpp', 'utf8' );//from the workspace, where ng runs
		const list = source.match( /std::array reserved\{([^}]*)\}/ )![1];
		expect( [...list.matchAll( /"([^"]*)"/g )].map( ([, slug])=>slug ).sort() ).toEqual( reserved );
	} );
} );