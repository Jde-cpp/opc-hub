//Fails a build where a library imports one that comes after it (web/CLAUDE.md, "Libraries").  `ng build my-workspace` maps every
//library's name to its sources, so an import against the order compiles, and only `ng build <lib>`, which no script runs, would
//refuse it (reviews/angular-review4.md #31).  create-workspace.sh runs this from the workspace, whose TypeScript reads the imports,
//with the libraries' folders in dependency order:
//	node check-order.mjs <libraryDir>...
//- a library's package.json declares, of the jde-* packages, only the libraries before it and jde-proto;
//- its sources, specs included, import only those it declares, its own name for `<itself>/testing` alone, and nothing by a path
//	that leaves control/src.
import { globSync, readFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { dirname, join, relative } from 'node:path';

const ts = createRequire( join(process.cwd(), 'package.json') )( 'typescript' );
const errors = [], before = ['jde-proto'];
for( const library of process.argv.slice(2) ){
	const { name, peerDependencies } = JSON.parse( readFileSync(join(library, 'control/package.json'), 'utf8') );
	const declared = Object.keys( peerDependencies ).filter( peer=>peer.startsWith('jde-') );
	for( const peer of declared.filter( peer=>!before.includes(peer) ) )
		errors.push( `${join( library, 'control/package.json' )} declares ${peer}, which does not come before ${name}` );
	before.push( name );

	const src = join( library, 'control/src' ), files = globSync( '**/*.{ts,scss}', {cwd: src} );
	if( !files.length )
		errors.push( `${src} has no sources` );
	for( const file of files ){
		const text = readFileSync( join(src, file), 'utf8' );
		const imports = file.endsWith( '.ts' )
			? ts.preProcessFile( text, true, true ).importedFiles.map( i=>i.fileName )
			: [...text.matchAll( /^\s*@(?:use|forward|import)\s+['"]([^'"]+)/gm )].map( ([, path])=>path );
		for( const path of imports ){
			const from = path.split( '/' )[0];
			if( path.startsWith('.') ? relative( src, join(src, dirname(file), path) ).startsWith( '..' )
				: from.startsWith('jde-') && !declared.includes( from ) && path!=`${name}/testing` )
				errors.push( `${join( src, file )} imports ${path}, which ${from==name ? 'is itself' : path.startsWith('.') ? 'is outside the library' : `${name} does not declare`}` );
		}
	}
}
if( errors.length ){
	console.error( `The libraries depend one way (web/CLAUDE.md, "Libraries"):\n${errors.map( e=>`- ${e}` ).join( '\n' )}` );
	process.exit( 1 );
}