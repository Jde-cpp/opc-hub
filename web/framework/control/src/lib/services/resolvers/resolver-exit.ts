import { inject, Service } from '@angular/core';
import { Router, UrlTree } from '@angular/router';
import { RecentVisits } from 'jde-spa';
import { SnackbarService } from '../../shared/snackbar/snackbar-service';

//A slug the server does not have, told apart from a query that failed.  Both used to arrive here as the same throw - the
//server answers {"data":{"role":null}} for a missing row and the null then TypeError'd on obj["id"] in the subQueries loop -
//so a malformed query (an unknown column, a 500) was reported as "Slug not found" and the real error never left the log.
export class SlugNotFoundError extends Error{
	constructor( readonly slug:string, message=`Slug not found:  '${slug}'` ){
		super( message );
		this.name = "SlugNotFoundError";
	}
}

//How a resolver with no page to show leaves:  it says why and goes to another page, both only while the navigation it resolves for
//is still under way.  The router drops what a resolver answers once its navigation was superseded, but not what the resolver does,
//so a slow failure put its toast over the page the user had gone on to, and took them off it (reviews/angular-review4.md #18).
//Taken as resolve() starts, ahead of its first await.
@Service()
export class ResolverExits{
	#router = inject( Router );
	#snackbar = inject( SnackbarService );
	#recentVisits = inject( RecentVisits );
	//url:  the page's own, for Recently visited
	start( url?:string ):ResolverExit{ return new ResolverExit( this.#router, this.#snackbar, this.#recentVisits, url ); }
}

export class ResolverExit{
	#navigation:number|undefined;
	constructor( private router:Router, private snackbar:SnackbarService, private recentVisits:RecentVisits, private url?:string ){
		this.#navigation = router.currentNavigation()?.id;
	}
	get current():boolean{ return this.router.currentNavigation()?.id===this.#navigation; }

	info( message:string ):void{ if( this.current ) this.snackbar.info( message ); }
	error( message:string ):void{ if( this.current ) this.snackbar.error( message ); }
	exception( message:string, e:unknown ):void{ if( this.current ) this.snackbar.exception( message, e ); }

	//The page is gone, which is so whatever the user did since.  A redirect is a NavigationCancel, not the NavigationError
	//RecentVisits drops a page on (reviews/m3-closing.md #25).
	forget():void{
		if( this.url )
			this.recentVisits.forget( RecentVisits.bare(this.url) );
	}
	//Another page in this one's place, and the null a resolver answers then.  A page above is createUrlTreeFromSnapshot( route, ['..'] ):
	//an injected ActivatedRoute is the ROOT route inside a resolver, so a relativeTo of it is '/'.  Fired and forgotten, so a failure
	//there is logged here:  unhandled, the rejection was an uncaught error on top of what that page's own resolver had said of it.
	to<T>( url:string|UrlTree ):T{
		if( this.current )
			this.router.navigateByUrl( url ).catch( e=>console.warn("The redirect failed.", e) );
		return null as T;
	}
	//What a resolver's catch does.  A missing row's own words, and its page is dropped from Recently visited;  a failed query is
	//transient, and the page is still there:  `message` and whatever failed.
	failed<T>( e:unknown, message:string, url:string|UrlTree ):T{
		if( e instanceof SlugNotFoundError ){
			this.error( e.message );
			this.forget();
		}
		else
			this.exception( message, e );
		return this.to<T>( url );
	}
}