import { Component, OnDestroy, computed, inject } from '@angular/core';
import { toSignal } from '@angular/core/rxjs-interop';
import { MatIconModule } from '@angular/material/icon';
import { MatMenuModule } from '@angular/material/menu';
import { MatTooltipModule } from '@angular/material/tooltip';
import { NavigationEnd, Router, RouterLink } from '@angular/router';
import { filter, map } from 'rxjs';
import { APP_NAME } from '../../services/document-title';
import { isSection } from '../../services/route-utils';
import { ScreenSize } from '../../services/screen-size';
import type { Folder, LinkedFavorite } from '../navbar/navbar';
import { NavOverflow } from './nav-overflow';

type Section = { title:string, path:string, icon:string };

//The navigation rail (#331):  the site's sections down the left edge of every page, an icon each with its name under it, and
//under them the favorites the navbar's row has no room for (NavOverflow).  A site puts it in its shell beside the routed pane.
//Angular Material has no rail, so this is Material's by its tokens:  80px, and 56px of icons alone on a phone.
@Component({
	selector: 'app-nav-rail',
	templateUrl: './nav-rail.html',
	styleUrl: './nav-rail.scss',
	imports: [ MatIconModule, MatMenuModule, MatTooltipModule, RouterLink ]
})
export class NavRail implements OnDestroy{
	constructor(){
		this.#overflow.hasRail.set( true );
	}
	ngOnDestroy(){
		this.#overflow.hasRail.set( false );
	}
	//`page` on the item whose page is open and `true` on the section a deeper page is under;  a favorite is marked on its own
	//page alone, as it is in the bar.
	current( path:string, exact=false ):'page'|'true'|null{
		const url = this.#path();
		return url==path ? 'page' : !exact && path!='/' && url.startsWith( path+'/' ) ? 'true' : null;
	}
	asFolder( item:LinkedFavorite|Folder ):Folder{ return item as Folder; }
	asLink( item:LinkedFavorite|Folder ):LinkedFavorite{ return item as LinkedFavorite; }

	#router = inject( Router );
	#overflow = inject( NavOverflow );
	#url = toSignal( this.#router.events.pipe( filter( e=>e instanceof NavigationEnd ), map( e=>e.urlAfterRedirects ) ), {initialValue: this.#router.url} );
	#path = computed( ()=>this.#url().split( /[?#]/ )[0] );
	//the route table as the site's config.json left it (app.routes.ts's applyConfig, an initializer).  Home leads a site with no
	//brand in its bar, where the brand is the home link.
	sections:Section[] = [
		...( inject( APP_NAME, {optional: true} ) ? [] : [{ title: (this.#router.config.find( r=>r.path=='' )?.title as string) ?? 'Home', path: '/', icon: 'home' }] ),
		...this.#router.config.filter( isSection ).map( r=>({ title: r.title as string, path: '/'+r.path, icon: r.data?.['icon'] ?? 'link' }) )
	];
	pins = this.#overflow.items;
	iconsOnly = inject( ScreenSize ).isExtraSmall;//the names are tooltips there
}