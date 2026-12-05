import { SecurityContext } from '@angular/core';
import { TestBed } from '@angular/core/testing';
import { DomSanitizer } from '@angular/platform-browser';
import { chatLink, chatMarkdown } from './chat-markdown';
import { silence } from 'jde-spa/testing';

const repository = 'https://github.com/Jde-cpp/opc-hub';
//an answer as the page would hold it, in a document that runs nothing
const rendered = async ( text:string )=>{
	const html = ( await chatMarkdown(repository) )( text );
	return { html, body: new DOMParser().parseFromString( html, 'text/html' ).body };
};

//A model's text is not the site's own (docs/chat/spec.md *Abuse*, "Inject markup"):  the renderer's three overrides, each alone.
describe( 'chatMarkdown', ()=>{
	it( 'renders markdown', async ()=>{
		const { body } = await rendered( 'The **Filler** stopped:\n\n- a jam\n- 5 minutes\n\n| Machine | State |\n| --- | --- |\n| Filler | Running |' );
		expect( body.querySelector('strong')?.textContent ).toBe( 'Filler' );
		expect( body.querySelectorAll('li') ).toHaveLength( 2 );
		expect( body.querySelector('td')?.textContent ).toBe( 'Filler' );
	} );

	it( 'drops a script, in a block of its own or within a line', async ()=>{
		const { html, body } = await rendered( 'Before\n\n<script>alert(1)</script>\n\nAfter <script>alert(2)</script> all' );
		expect( body.querySelector('script') ).toBeNull();
		expect( html ).not.toContain( '<script' );
		expect( body.textContent ).toContain( 'Before' );
		expect( body.textContent ).toContain( 'After' );
		expect( body.textContent ).not.toContain( 'alert(1)' );
	} );

	it( 'keeps the words of a block of HTML, its tags dropped', async ()=>{
		const { html, body } = await rendered( 'Before\n\n<details><summary>Stops</summary>Filler: jam 5m</details>\n\n<table><tr><td>Filler</td><td>5m</td></tr></table>\n\n<style>p{ color: red }</style>\n\n<!-- a note -->\n\nAfter' );
		expect( [...body.querySelectorAll('p')].map( p=>p.textContent ) ).toEqual( ['Before', 'Stops Filler: jam 5m', 'Filler 5m', 'After'] );
		expect( html ).not.toMatch( /<(details|table|style)|color|note/ );
	} );

	it( "drops an image, markdown's or HTML's", async ()=>{
		const { html, body } = await rendered( 'A ![chart](https://elsewhere.example/a.png) and <img src="https://elsewhere.example/b.png"> here\n\n<img src="/c.png">' );
		expect( body.querySelector('img') ).toBeNull();
		expect( html ).not.toContain( 'elsewhere.example' );
		expect( html ).not.toContain( 'c.png' );
		expect( body.textContent ).toContain( 'here' );
	} );

	it( 'drops an onerror attribute with the HTML that carries it', async ()=>{
		const { html, body } = await rendered( 'A <b onerror="alert(1)" onclick="alert(2)">bold</b> word\n\n<img src=x onerror=alert(3)>\n\n<div onerror="alert(4)">block</div>' );
		expect( html ).not.toMatch( /onerror|onclick/ );
		expect( body.querySelector('b, img, div') ).toBeNull();
		expect( body.textContent ).toContain( 'bold' );//the tags go, the words between them stay
	} );

	it( 'keeps a link to a route of the site', async ()=>{
		const { body } = await rendered( 'See [the Filler](/apps/gateways/OpcHub/machines/filler?tab=stops#today).' );
		const link = body.querySelector( 'a' )!;
		expect( link.getAttribute('href') ).toBe( '/apps/gateways/OpcHub/machines/filler?tab=stops#today' );
		expect( link.textContent ).toBe( 'the Filler' );
		expect( link.hasAttribute('target') ).toBe( false );
	} );

	it( "keeps a link to the product's repository", async ()=>{
		const { body } = await rendered( `[the source](${repository}) and [its licence](${repository}/blob/main/LICENSE) and <${repository}/releases>` );
		expect( [...body.querySelectorAll('a')].map( a=>a.getAttribute('href') ) ).toEqual( [repository, `${repository}/blob/main/LICENSE`, `${repository}/releases`] );
	} );

	it( 'shows any other link as its text', async ()=>{
		const others = [
			'[one](https://elsewhere.example/)',
			'[two](javascript:alert(1))',
			'[three](//elsewhere.example/chat)',//another origin's address, with the page's scheme
			'[four](/\\elsewhere.example)',//which a browser reads as the one above
			`[five](${repository}-fork/releases)`,//a repository whose name only begins with the product's
			`[six](${repository}/../../elsewhere/x)`,
			'[seven](mailto:someone@elsewhere.example)',
			'[eight](apps/gateways)',//relative to wherever the page is
			'<https://elsewhere.example/nine>',
			'https://elsewhere.example/ten'
		];
		const { html, body } = await rendered( others.join('\n\n') );
		expect( body.querySelector('a') ).toBeNull();
		expect( html ).not.toContain( 'href' );
		expect( [...body.querySelectorAll('p')].map( p=>p.textContent ) )
			.toEqual( ['one', 'two', 'three', 'four', 'five', 'six', 'seven', 'eight', 'https://elsewhere.example/nine', 'https://elsewhere.example/ten'] );
	} );

	it( 'keeps what a link says, an image in it dropped', async ()=>{
		const { body } = await rendered( '[the **Filler** ![icon](/x.png)](/machines/filler)' );
		expect( body.querySelector('a')!.innerHTML ).toBe( 'the <strong>Filler</strong> ' );
	} );
} );

describe( 'chatLink', ()=>{
	it( 'reads a path as the browser would', ()=>{
		expect( chatLink('/a/../b?x=1&y=2#z', repository) ).toBe( '/b?x=1&y=2#z' );
		expect( chatLink('/', repository) ).toBe( '/' );
		for( const disguised of ['//elsewhere.example', '/\\elsewhere.example', '\\\\elsewhere.example', '/\t/elsewhere.example', '/\n/elsewhere.example', ' //elsewhere.example', 'https:/\\elsewhere.example', '/.//elsewhere.example', '/..//elsewhere.example', '/a/..//elsewhere.example', '/%2e//elsewhere.example', '/%2E%2E//elsewhere.example'] )
			expect( chatLink(disguised, repository), JSON.stringify(disguised) ).toBeUndefined();
	} );

	it( "keeps the repository's address and what is under it, however the site spells it", ()=>{
		expect( chatLink('HTTPS://GitHub.com/Jde-cpp/opc-hub/issues', `${repository}/`) ).toBe( `${repository}/issues` );
		expect( chatLink(`${repository}#readme`, repository) ).toBe( `${repository}#readme` );
		expect( chatLink(`${repository}/issues`) ).toBeUndefined();//a site that names no repository links none
		expect( chatLink('http://github.com/Jde-cpp/opc-hub', repository) ).toBeUndefined();
	} );
} );

//The panel binds the renderer's string to innerHTML, never a bypass, so the sanitizer still reads it:  what it alone does to
//markup that got past the renderer.
describe( "Angular's sanitizer, over an answer's HTML", ()=>{
	afterEach( ()=>vi.restoreAllMocks() );

	it( 'takes out a script, an event attribute and a script address by itself', ()=>{
		silence();//it says what it stripped
		const html = TestBed.inject( DomSanitizer ).sanitize( SecurityContext.HTML, '<p onclick="alert(1)">kept</p><script>alert(2)</script><img src="x" onerror="alert(3)"><a href="javascript:alert(4)">link</a>' )!;
		const body = new DOMParser().parseFromString( html, 'text/html' ).body;
		expect( body.querySelector('script') ).toBeNull();
		expect( html ).not.toMatch( /onclick|onerror|alert\(2\)/ );
		expect( body.querySelector('a')!.getAttribute('href') ).toMatch( /^unsafe:/ );
		expect( body.querySelector('p')!.textContent ).toBe( 'kept' );
	} );
} );