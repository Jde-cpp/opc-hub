import { Component, DestroyRef, Directive, TemplateRef, booleanAttribute, computed, contentChildren, effect, inject, input, model, viewChildren } from '@angular/core';
import { NgTemplateOutlet } from '@angular/common';
import { MatTab, MatTabsModule } from '@angular/material/tabs';
import { Navigation, PRIMARY_OUTLET, Router, UrlSegmentGroup, UrlTree } from '@angular/router';
import { HelpAnchor } from 'jde-spa';
import { AppService } from '../../../services/app/app-service';
import { IGraphQL } from '../../../services/graphql';
import { LogDetail } from '../../logs/detail/log-detail';
import { LogSettingsPanel } from '../../logs/settings/log-settings-panel';
import { WebSessions } from '../web-sessions/web-sessions';

//A page's own tab ahead of the shared ones:  `<ng-template instanceTab="Connections">…</ng-template>`.  instanceTabHelp names its section
//in the page's help topic, which the navbar's ? button opens while the tab is selected.  instanceTabAfter puts it after the shared
//ones instead:  a tab only some instances have (Calendars, #396 - the application server's, and a hub's) then moves no other, so
//the index a page keeps means the same tab on each.  instanceTabPath is the segment of the tab's list url, which redirects to the
//page - `flows` for apps/gateways/<instance>/flows, where Back, Cancel and a breadcrumb land from a flow:  the page opens on the tab.
@Directive( {selector: 'ng-template[instanceTab]'} )
export class InstanceTab{
	label = input.required<string>( {alias: 'instanceTab'} );
	help = input<string>( undefined, {alias: 'instanceTabHelp'} );
	after = input( false, {alias: 'instanceTabAfter', transform: booleanAttribute} );
	path = input<string>( undefined, {alias: 'instanceTabPath'} );
	template = inject( TemplateRef );
}

//The tab group the three application-instance pages share - app-server, opc-server and gateway:  each page's own tabs
//(InstanceTab), then Logs, Log Settings and Web Sessions, then the page's tabs marked instanceTabAfter.  A whole group rather than the three tabs alone, because a
//mat-tab-group only finds the tabs written in its own template, never ones a child component renders.
@Component( {
	selector: 'instance-tabs',
	templateUrl: './instance-tabs.html',
	host: {style: 'display: contents'},//the group lays out as the page's child, as it did when each page wrote it
	imports: [MatTabsModule, NgTemplateOutlet, LogDetail, LogSettingsPanel, WebSessions]
})
export class InstanceTabs{
	logs = input.required<IGraphQL|undefined>();//the instance's own service; the Logs tab is built again when it changes
	instanceId = input<number>();//the instance's registration with the application server, which answers Log Settings and Web Sessions
	noun = input<string>( "server" );//what the instance is, for the tabs' no-registration line
	selectedIndex = model<number>( 0 );
	tabs = contentChildren( InstanceTab );
	leading = computed( ()=>this.tabs().filter( t=>!t.after() ) );
	trailing = computed( ()=>this.tabs().filter( t=>t.after() ) );
	rendered = viewChildren( MatTab );
	appService = inject( AppService );
	static readonly sharedTabs = 3;//Logs, Log Settings and Web Sessions
	constructor(){
		const router = inject( Router );
		let opened:number|undefined;//the navigation whose tab was opened:  a tab picked after it stays
		effect( ()=>{//the tab a list's url names, where its redirect brought the page (#761):  a kept index opened another, for a new visitor Connections
			const navigation = router.lastSuccessfulNavigation(), path = redirectedFrom( navigation );
			const tab = path ? this.tabs().find( t=>t.path()==path ) : undefined;
			if( !tab || navigation!.id==opened )
				return;
			opened = navigation!.id;
			const leading = this.leading().indexOf( tab );
			this.selectedIndex.set( leading>=0 ? leading : this.leading().length+InstanceTabs.sharedTabs+this.trailing().indexOf( tab ) );
		} );
		const anchor = inject( HelpAnchor );
		effect( ()=>{//the page's tab at the index, on either side of the shared ones, which name no section
			const index = this.selectedIndex(), shared = this.rendered().length-this.leading().length-this.trailing().length;
			anchor.fragment.set( (this.leading()[index] ?? this.trailing()[index-this.leading().length-shared])?.help() );
		} );
		inject( DestroyRef ).onDestroy( ()=>anchor.fragment.set( undefined ) );
	}
}
//The segment a redirect took off the end of the url, as a tab's list url loses it to its page's:  undefined where the navigation
//landed where it was asked.
function redirectedFrom( navigation:Navigation|null ):string|undefined{
	if( !navigation?.finalUrl )
		return undefined;
	const asked = segments( navigation.extractedUrl ), landed = segments( navigation.finalUrl );
	return asked.length==landed.length+1 && landed.every( ( s, i )=>s==asked[i] ) ? asked[landed.length] : undefined;
}
function segments( url:UrlTree ):string[]{
	const paths:string[] = [];
	for( let group:UrlSegmentGroup|undefined = url.root; group; group = group.children[PRIMARY_OUTLET] )
		paths.push( ...group.segments.map( s=>s.path ) );
	return paths;
}