import { Service, Signal, inject } from '@angular/core';
import { IProfileService } from 'jde-spa';
import { AppService } from './app/app-service';
import { AUTH_STORE } from './auth-store';
import { Mutation, MutationType } from '../model/ql/mutation';

//Persists ProfileStore blobs to the AppServer's access_profiles table; the server scopes rows to the executer.
@Service()
export class ProfileService implements IProfileService{
	#app = inject( AppService );
	userKey:Signal<string|undefined> = inject( AUTH_STORE ).identity;
	async load( key:string ):Promise<string|null>{
		const row = await this.#app.querySingle<{value:string}|null>( 'profile( url:$url ){ value }', {url: key} );
		return row?.value ?? null;
	}
	//`prefix` is the start of a glob, and holds none of its `*`, `?` or `[`
	async loadRows( prefix:string ):Promise<Map<string,string>>{
		const rows = await this.#app.queryArray<{url:string, value:string}>( 'profiles( url:{glob:$glob} ){ url value }', {glob: `${prefix}*`} );
		return new Map( rows.map( row=>[row.url, row.value] ) );
	}
	//Not by mutate(), which counts what may change who reads what:  a profile's row changes no right, Recently visited writes one
	//after nearly every navigation, and the next one waited for the rights to be read again (reviews/angular-review4.md #26).
	async save( key:string, value:string|null ):Promise<void>{//value null deletes the row.
		await this.#app.postQL( `mutation ${new Mutation('profile', 0, {url:key, value:value}, MutationType.Update)}` );
	}
}