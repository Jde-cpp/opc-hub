import { Service, signal } from '@angular/core';
import type { Folder, LinkedFavorite } from '../navbar/navbar';

//What the navbar hands the rail (#331):  the favorites its row has no room for, in their order, each a link or a folder of
//them.  The bar hands one over only where there is a rail to take it, and a rail says so as it is made - in the shell's
//template beside the bar, so before the bar's first effect reads it.
@Service()
export class NavOverflow{
	readonly hasRail = signal( false );
	readonly items = signal<ReadonlyArray<LinkedFavorite|Folder>>( [] );
}

//How many of the links, the i-th `widths[i]` wide, sit in `room` taken in order:  the first that does not fit goes to the rail
//with every one after it, so neither list skips a favorite the other holds.
export function fitCount( widths:readonly number[], room:number ):number{
	let count = 0;
	for( let used = 0; count<widths.length; ++count ){
		used += widths[count];
		if( used>room )
			break;
	}
	return count;
}