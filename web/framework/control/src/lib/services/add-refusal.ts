import { InjectionToken } from '@angular/core';

//Why the caller may not add a row to the table `key` (`schema/slug`), as an Add's tooltip says it:  `Needs Create on <what>.`  None
//where it is allowed, or not known (#761).  jde-access's RightsStore answers it, for a list in jde-framework, which is below it;  a site
//that provides none greys nothing, and the server stays the gate.
export interface IAddRefusal{
	addRefusal( key:string, what:string ):Promise<string|undefined>;
}
export const ADD_REFUSAL = new InjectionToken<IAddRefusal>( 'AddRefusal' );