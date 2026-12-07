import { Component, computed, inject, signal } from '@angular/core';
import { toSignal } from '@angular/core/rxjs-interop';
import { ActivatedRoute, Router, RouterLink, UrlSerializer } from '@angular/router';
import { MatButton } from '@angular/material/button';
import { MatIcon } from '@angular/material/icon';
import { IAUTH } from '../../services/authorization/auth';
import { IENVIRONMENT } from '../../services/environment/environment';
import { inAppUrl, loginPath, noAccessPath } from '../../services/route-utils';

//Where jde-access' AuthGuard sends a visitor who holds no Read on what a page shows and has no sign-in to be sent to:  one
//signed in already, or a site that offers none (data.noAccess, #232).  The query says what was asked:  `next` the url,
//`needs` the resources it takes, `any` that one of them would do.
@Component({
	selector: 'no-access',
	imports: [MatButton, MatIcon, RouterLink],
	template: `<div class="jde-empty">
	<mat-icon aria-hidden="true">lock</mat-icon>
	<h1 class="title">No access</h1>
	<p class="detail">
		@if( needs().length ){
			Opening @if( url() ){<code>{{url()}}</code>}@else{that page} takes Read on @if( any() ){one of }
			@for( need of needs(); track need ){<code>{{need}}</code>@if( !$last ){, }}.
		}@else{
			You have no access to @if( url() ){<code>{{url()}}</code>}@else{that page}.
		}
	</p>
	<p class="detail" role="status">{{again() ? 'Still no access.' : ''}}</p>
	<div class="actions">
		@if( url() ){ <button matButton="tonal" type="button" (click)="retry()"><mat-icon>refresh</mat-icon>Try again</button> }
		@if( signIn ){ <button matButton type="button" (click)="onSignIn()">{{signedIn() ? 'Sign in as another user' : 'Sign in'}}</button> }
		<a matButton routerLink="/">Home</a>
	</div>
</div>`,
	host: {class: 'main-content my-content'}
})
export class NoAccess{
	#router = inject( Router );
	#urls = inject( UrlSerializer );
	#auth = inject( IAUTH );
	#params = toSignal( inject(ActivatedRoute).queryParamMap );//signals:  a second refusal reuses the page
	#next = computed( ()=>this.#params()?.get( 'next' ) );
	//the url asked for, shown and retried only where it is a path of this site's:  the query is anyone's to write
	readonly url = computed<string|undefined>( ()=>inAppUrl( this.#urls, this.#next() ) ? this.#next()! : undefined );
	readonly needs = computed<string[]>( ()=>this.#params()?.get( 'needs' )?.split( ',' ).filter( n=>n.length ) ?? [] );
	readonly any = computed<boolean>( ()=>this.#params()?.has( 'any' ) ?? false );
	//config.json's `login` false:  a site that offers no sign-in shows no way to one, as the navbar's link.
	readonly signIn = inject( IENVIRONMENT, {optional: true} )?.get<boolean>( 'login' )!==false;
	readonly signedIn = computed<boolean>( ()=>{ const u = this.#auth.user(); return !!( u?.jwt || u?.id ); } );
	#refused = signal<string|undefined>( undefined );
	readonly again = computed<boolean>( ()=>!!this.url() && this.#refused()==this.url() );

	//The guard asks the rights again for a navigation that starts here.  A second refusal comes back to the url already shown,
	//which the router skips, so nothing would say the press was heard.
	async retry():Promise<void>{
		const url = this.url(), tree = inAppUrl( this.#urls, url );
		if( !tree )
			return;
		this.#refused.set( undefined );
		try{
			await this.#router.navigateByUrl( tree, {replaceUrl: true} );
		}
		catch( e ){
			console.warn( `Could not open '${url}'.`, e );
		}
		if( this.#router.url.startsWith('/'+noAccessPath) )
			this.#refused.set( url );
	}
	//As another user, where one is signed in:  signed out first, which also stops Google's auto-select signing the same account
	//straight back in.
	async onSignIn():Promise<void>{
		if( this.signedIn() )
			await this.#auth.logout();
		this.#router.navigate( ['/'+loginPath], {queryParams: this.url() ? {next: this.url()} : {}} );
	}
}