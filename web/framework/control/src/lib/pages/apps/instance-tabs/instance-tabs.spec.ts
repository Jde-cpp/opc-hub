import { Component, EnvironmentProviders, input, Provider, signal } from '@angular/core';
import { ComponentFixture, TestBed } from '@angular/core/testing';
import { provideRouter, Router } from '@angular/router';
import { HelpAnchor } from 'jde-spa';
import { AppService } from '../../../services/app/app-service';
import { IGraphQL } from '../../../services/graphql';
import { LogDetail } from '../../logs/detail/log-detail';
import { LogSettingsPanel } from '../../logs/settings/log-settings-panel';
import { WebSessions } from '../web-sessions/web-sessions';
import { InstanceTab, InstanceTabs } from './instance-tabs';
import { Blank, stable } from 'jde-spa/testing';

//reviews/angular-refactor.md A5:  app-server, opc-server and gateway each wrote these tabs, and the keyed `@for` in each, by hand.
@Component( {selector: 'log-detail', template: 'logs'} )
class LogsStub{ service = input<unknown>(); }
@Component( {selector: 'log-settings', template: 'settings {{ instanceId() }}'} )
class SettingsStub{ service = input<unknown>(); instanceId = input<number>(); }
@Component( {selector: 'web-sessions', template: 'sessions'} )
class SessionsStub{ service = input<unknown>(); instanceId = input<number>(); }

@Component( {
	imports: [InstanceTab, InstanceTabs],
	template: `<instance-tabs [logs]="logs()" [instanceId]="instanceId()" noun="gateway" [(selectedIndex)]="index">
		<ng-template instanceTab="Connections"><p class="mine">{{ name }}</p></ng-template>
		<ng-template instanceTab="Calendars" instanceTabPath="calendars" instanceTabHelp="calendars" instanceTabAfter>calendars</ng-template>
		<ng-template instanceTab="Templates" instanceTabPath="templates" instanceTabHelp="historian">templates</ng-template>
	</instance-tabs>`
})
class Host{
	logs = signal<IGraphQL|undefined>( {} as IGraphQL );
	name = "the page's own";
	instanceId = signal<number|undefined>( 7 );
	index = signal( 0 );
}

describe( 'InstanceTabs', ()=>{
	//`before`:  what to do once TestBed is set up, ahead of the tabs
	const create = async ( index:number, instanceId?:number, service=true, providers:(Provider|EnvironmentProviders)[]=[], before?:()=>Promise<unknown> )=>{
		TestBed.resetTestingModule();//a test builds two
		TestBed.configureTestingModule({ providers: [{ provide: AppService, useValue: {} }, ...providers] });
		TestBed.overrideComponent( InstanceTabs, {remove: {imports: [LogDetail, LogSettingsPanel, WebSessions]}, add: {imports: [LogsStub, SettingsStub, SessionsStub]}} );
		await before?.();
		const fixture = TestBed.createComponent( Host );
		fixture.componentInstance.index.set( index );
		fixture.componentInstance.instanceId.set( instanceId );
		fixture.componentInstance.logs.set( service ? {} as IGraphQL : undefined );
		await stable( fixture );
		return fixture;
	};
	const body = ( fixture:ComponentFixture<Host> )=>( fixture.nativeElement as HTMLElement ).querySelector( '.mat-mdc-tab-body-active' )!.textContent!.trim();

	//#396:  a tab only some instances have goes after the shared three, where it moves none of the others
	it( "puts the page's tabs ahead of the shared three, and one marked after them last", async ()=>{
		const root = ( await create( 0, 7 ) ).nativeElement as HTMLElement;
		expect( [...root.querySelectorAll('.mdc-tab__text-label')].map( l=>l.textContent!.trim() ) ).toEqual( ["Connections", "Templates", "Logs", "Log Settings", "Web Sessions", "Calendars"] );
		expect( root.querySelector( '.mat-mdc-tab-body-active .mine' )?.textContent ).toBe( "the page's own" );//rendered in the page's context
		expect( body(await create( 5, 7 )) ).toBe( "calendars" );
	} );

	//reviews-issue/web-refactor-review.md #10:  `[logs()]` iterated once whatever the value, and `s!` handed LogDetail an undefined
	//service, whose first read threw into the "Could not load log entries." snackbar
	it( "renders Logs for the instance's service, and says so where there is none", async ()=>{
		expect( body(await create( 2, 7 )) ).toBe( "logs" );
		expect( body(await create( 2, 7, false )) ).toBe( "No service for this gateway — logs are unavailable." );
	} );

	//the navbar's ? button opens the selected tab's section of the page's help topic
	it( "names the selected tab's help section, and none for a tab without one", async ()=>{
		const fixture = await create( 1, 7 );
		const anchor = TestBed.inject( HelpAnchor );
		expect( anchor.fragment() ).toBe( "historian" );
		fixture.componentInstance.index.set( 0 );
		await stable( fixture );
		expect( anchor.fragment() ).toBeUndefined();
		fixture.componentInstance.index.set( 5 );//past the shared three
		await stable( fixture );
		expect( anchor.fragment() ).toBe( "calendars" );
		fixture.componentInstance.index.set( 3 );//a shared tab names none
		await stable( fixture );
		expect( anchor.fragment() ).toBeUndefined();
		fixture.componentInstance.index.set( 1 );
		await stable( fixture );
		fixture.destroy();
		expect( anchor.fragment() ).toBeUndefined();//not left for the next page
	} );

	it( 'hands the registration to Log Settings', async ()=>{
		expect( body(await create( 3, 7 )) ).toBe( "settings 7" );
	} );

	it( 'says so where the instance has no registration', async ()=>{
		expect( body(await create( 3 )) ).toBe( "No application instance registered for this gateway — log settings are unavailable." );
		expect( body(await create( 4 )) ).toBe( "No application instance registered for this gateway — web sessions are unavailable." );
	} );

	//#761:  a tab's list url - a gateway's `flows`, where a flow's breadcrumb, Back and Cancel land - redirects to the page, which opened on
	//the tab it was left on, for a new visitor the first
	it( "opens the tab a list's url names, where its redirect brought the page", async ()=>{
		const page = { path: 'apps/x', children: [{ path: '', component: Blank }, { path: 'templates', pathMatch: 'full' as const, redirectTo: '' }, { path: 'calendars', pathMatch: 'full' as const, redirectTo: '' }] };
		const fixture = await create( 0, 7, true, [provideRouter( [page] )], ()=>TestBed.inject( Router ).navigateByUrl( '/apps/x/templates' ) );//ahead of the tabs, which a page draws once its instance is read
		const router = TestBed.inject( Router ), index = fixture.componentInstance.index;
		expect( index() ).toBe( 1 );
		const go = async ( url:string )=>{ await router.navigateByUrl( url ); await stable( fixture ); return index(); };
		index.set( 0 );
		await stable( fixture );
		expect( index() ).toBe( 0 );//a tab picked after stays
		expect( await go( '/apps/x' ) ).toBe( 0 );//the page's own url names none
		expect( await go( '/apps/x/calendars' ) ).toBe( 5 );//past the shared three
		expect( await go( '/apps/x/templates' ) ).toBe( 1 );
	} );
} );