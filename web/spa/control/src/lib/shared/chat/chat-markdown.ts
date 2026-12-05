//An answer's markdown as HTML (docs/chat/spec.md *The panel*).  The text is a model's, not the site's own as a help page's is,
//so three of marked's renderers are replaced:  raw HTML is dropped, a block of it keeping its words as a tag within a line
//does, an image is dropped, and a link is kept only where it goes to a route of the site or to the product's repository, any
//other shown as its text.  The panel binds the result to innerHTML as a string, so Angular's sanitizer still has the last
//word.  marked is imported here and dynamically, as the help page imports it:  statically it would join whatever chunk
//reaches this file (web/CLAUDE.md, "Help content").
export type ChatMarkdown = ( text:string )=>string;
export async function chatMarkdown( repository?:string ):Promise<ChatMarkdown>{
	const { Marked } = await import( 'marked' );
	const md = new Marked( {async: false, renderer: {
		html: ( {text, block} )=>block ? paragraph( text.replace(/<(script|style)\b[\s\S]*?<\/\1\s*>|<!--[\s\S]*?-->|<[^>]*>/gi, ' ') ) : '',//what a page never shows goes whole
		image: ()=>'',
		link( {href, tokens} ){
			const text = this.parser.parseInline( tokens );
			const kept = chatLink( href, repository );
			return kept ? `<a href="${escape(kept)}">${text}</a>` : text;
		}
	}} );
	return text=>md.parse( text ) as string;
}

//`href` as an answer may link it, or undefined:  a path on the site's own origin, or an address at or under `repository`.  It is
//read as the browser would read it, so a path that is another origin's address in disguise - two slashes, a backslash, a tab
//between them, or a dot segment before them - is one, and what is kept is what was read.
export function chatLink( href:string, repository?:string ):string|undefined{
	let url:URL;
	try{
		url = new URL( href, site );
	}
	catch{
		return undefined;
	}
	if( href.startsWith('/') && url.origin==site && !url.pathname.startsWith('//') )
		return url.pathname+url.search+url.hash;
	repository = repository?.replace( /\/+$/, '' );
	const under = repository && url.href.startsWith( repository ) ? url.href.substring( repository.length ) : undefined;
	return under!==undefined && /^(?:$|[/?#])/.test( under ) ? url.href : undefined;//not a repository whose name only begins with this one's
}
const site = 'https://site.invalid';//stands for the page's origin, whatever that is

const paragraph = ( text:string )=>( text = text.replace(/\s+/g, ' ').trim() ) ? `<p>${escape(text)}</p>` : '';
const escape = ( value:string )=>value.replace( /&/g, '&amp;' ).replace( /"/g, '&quot;' ).replace( /</g, '&lt;' ).replace( />/g, '&gt;' );