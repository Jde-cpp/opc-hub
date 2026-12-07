import { Service, signal } from '@angular/core';

//The mutations landed through every AppService, one count:  AccessService is an instance of its own, and the historian and
//node Access tabs grant through the plain AppService, so a count of either's alone misses the other's (#232).
@Service()
export class MutationCount{
	readonly count = signal( 0 );
}