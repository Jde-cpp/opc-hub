//Fails a build whose bundles hold what loads on demand (web/CLAUDE.md, "Routed pages are loaders, not barrel exports"), from the
//metafile of `ng build --stats-json`.  One static import undoes a lazy one without a word, and the initial bundle's budget says so
//only where the file is larger than what is left of it, and never of a page's own chunk, which every tab preloads
//(reviews/angular-review4.md #29).  Every site's setup.sh can run it from the workspace, after its ng build:
//	node check-lazy.mjs dist/my-workspace/browser-stats.json
//The first two rules read what is lazy off the build, so they hold for a site's own library too:
//- the initial bundle holds no component of a `lib/pages` folder, nor any other file a dynamic import names;
//- a file a page or a lazy chunk imports dynamically is in no other's chunks;
//- a file below is still imported dynamically, and it and what is listed behind it are in its own chunks alone.
import { readFileSync } from 'node:fs';

//by library, the file loaded on demand and what comes with it alone.  A name that ends in / is a package or a folder.
const lib = ( name, path )=>`projects/${name}/src/lib/${path}`;
const chat = file=>lib( 'jde-spa', `shared/chat/${file}.ts` ), gateway = path=>lib( 'jde-opc', `pages/gateway-detail/${path}.ts` );
const onDemand = {
	'jde-spa': {
		'node_modules/marked/': [],
		[chat( 'chat-panel' )]: ['chat-session', 'chat-client', 'chat-events', 'chat-markdown'].map( chat )
	},
	'jde-opc': {
		[gateway( 'flows/canvas/flow-canvas' )]: ['node_modules/@foblex/flow/', gateway( 'flows/canvas/flow-node-view' )],
		[gateway( 'flows/blocks/flow-block-editor' )]: ['node_modules/blockly/', gateway( 'flows/blocks/flow-blocks' )],
		[gateway( 'oee/oee-floor-editor' )]: [lib( 'jde-opc', 'model/oee-floor-edit.ts' )]
	}
};
const named = ( file, name )=>name.endsWith( '/' ) ? file.startsWith( name ) : file==name;

const { inputs, outputs } = JSON.parse( readFileSync(process.argv[2], 'utf8') );
const files = Object.keys( inputs );
const importers = ( file, kind )=>files.filter( from=>inputs[from].imports.some( i=>i.kind==kind && i.path==file ) );
const held = chunk=>Object.entries( outputs[chunk].inputs ).filter( ([, {bytesInOutput}])=>bytesInOutput>0 ).map( ([file])=>file );
//the files that load with `chunks`:  theirs, and those of every chunk they import statically
const loadedWith = chunks=>{
	const all = new Set( chunks );
	for( const chunk of all )
		outputs[chunk].imports.filter( i=>i.kind=='import-statement' && outputs[i.path] ).forEach( i=>all.add(i.path) );
	return new Set( [...all].flatMap(held) );
};
const scripts = Object.keys( outputs ).filter( chunk=>chunk.endsWith('.js') );
const lazy = files.filter( file=>importers( file, 'dynamic-import' ).length );
const entries = scripts.filter( chunk=>outputs[chunk].entryPoint && !lazy.includes( outputs[chunk].entryPoint ) );
if( !entries.length || !lazy.length )
	throw new Error( `${process.argv[2]} names no entry point, or nothing loaded on demand:  it is not a site's metafile.` );
const initial = loadedWith( entries );
const loads = new Map( lazy.map( file=>[file, loadedWith( scripts.filter( chunk=>outputs[chunk].entryPoint==file || held(chunk).includes(file) ) )] ) );

const errors = [];
//whether `name` is in `loaded`, what loads with `where`:  an error, with what imports it there
const refuse = ( name, where, loaded )=>{
	const found = [...loaded].filter( file=>named(file, name) );
	if( !found.length )
		return false;
	const all = [...new Set( found.flatMap( file=>importers(file, 'import-statement') ) )].filter( from=>!named(from, name) ), here = all.filter( from=>loaded.has(from) );
	errors.push( `${name} is in ${where}, imported by ${( here.length ? here : all ).join( ', ' )}` );//none here:  a barrel, which leaves nothing in a chunk
	return true;
};
const alone = ( name, own )=>{
	if( refuse( name, 'the initial bundle', initial ) )//and so with every page
		return;
	for( const [file, loaded] of loads ){
		if( !named(file, own) )
			refuse( name, `the chunks of ${file}`, loaded );
	}
};
const rules = Object.entries( onDemand ).filter( ([library])=>files.some( file=>file.startsWith(`projects/${library}/`) ) ).flatMap( ([, own])=>Object.entries(own) );
for( const [own, behind] of rules ){
	if( !lazy.some( file=>named(file, own) ) )
		errors.push( `nothing imports ${own} dynamically` );
	for( const name of [own, ...behind] ){
		if( files.some( file=>named(file, name) ) )
			alone( name, own );
		else
			errors.push( `${name} is no file of the build:  name it here as it is now` );
	}
}
for( const file of lazy.filter( file=>!rules.some( ([own])=>named(file, own) ) ) ){
	if( importers( file, 'dynamic-import' ).some( from=>initial.has(from) ) )
		refuse( file, 'the initial bundle', initial );//a page, which another may embed
	else
		alone( file, file );
}
for( const file of [...initial].filter( file=>file.includes('/lib/pages/') && !lazy.includes(file) && /^@Component\(/m.test( readFileSync(file, 'utf8') ) ) )
	refuse( file, 'the initial bundle', initial );

if( errors.length ){
	console.error( `What loads on demand is loaded with something else (web/CLAUDE.md, "Routed pages are loaders, not barrel exports"):\n${errors.map( e=>`- ${e}` ).join( '\n' )}` );
	process.exit( 1 );
}