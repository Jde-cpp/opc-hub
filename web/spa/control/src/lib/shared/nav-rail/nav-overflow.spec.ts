import { fitCount } from './nav-overflow';

//#331:  the navbar's favorites leave it for the rail one at a time, the last first.
describe( 'fitCount', ()=>{
	it.each( [
		['every link where there is room for all', [100, 80, 120], 300, 3],
		['the links ahead of the first that does not fit', [100, 80, 120], 299, 2],
		['none after one that does not fit, though it would', [100, 300, 20], 150, 1],
		['none where the first does not fit', [100, 80], 99, 0],
		['none in no room at all', [100], -40, 0],
		['none of none', [], 500, 0]
	] as const )( 'counts %s', ( _, widths, room, count )=>{
		expect( fitCount( widths, room ) ).toBe( count );
	} );
} );