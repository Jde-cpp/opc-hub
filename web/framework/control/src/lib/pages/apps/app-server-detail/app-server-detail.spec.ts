import { TestBed } from '@angular/core/testing';
import { BehaviorSubject } from 'rxjs';
import { RouteStore } from 'jde-spa';
import { AppService } from '../../../services/app/app-service';
import { AppServerDetail } from './app-server-detail';
import { pageTitleStub, provideRoute, stable } from 'jde-spa/testing';
import { stubLogTabs } from 'jde-framework/testing';

//reviews/angular-review4.md #19:  the router reuses this page from one ':instance' to the next, so a slow lookup answers after the
//page has moved on
describe( 'AppServerDetail switching instance', ()=>{
	const ids:Record<string, number> = { A: 1, B: 2 };//C is not registered
	//the page on A, with `go` to switch its instance, and `answer` and `fail` to settle a lookup, each of which waits for one
	const open = async ()=>{
		const params = new BehaviorSubject( {instance: 'A'} );
		const waiting = new Map<string,{ resolve:( id:number|undefined )=>void, reject:( e:Error )=>void }>();
		const appService = { instancePK: vi.fn( ( name:string )=>new Promise<number|undefined>( ( resolve, reject )=>waiting.set( name, {resolve, reject} ) ) ) };
		TestBed.configureTestingModule({ providers: [
			provideRoute( {params, parent: {snapshot: {url: []}}} ),
			pageTitleStub,
			{ provide: RouteStore, useValue: {getChildren: ()=>[]} },
			{ provide: AppService, useValue: appService }
		]});
		const logTabs = stubLogTabs();
		const fixture = TestBed.createComponent( AppServerDetail );
		fixture.componentInstance.tabIndex.set( 0 );
		const answer = async ( name:string )=>{ waiting.get( name )!.resolve( ids[name] ); await stable( fixture ); };
		const fail = async ( name:string )=>{ waiting.get( name )!.reject( new Error(`${name} is down`) ); await stable( fixture ); };
		const go = async ( instance:string )=>{ params.next( {instance} ); await stable( fixture ); };
		await stable( fixture );
		await answer( 'A' );
		return { page: fixture.componentInstance, go, answer, fail, logTabs, appService };
	};

	it( 'shows the instance it switched to', async ()=>{
		const { page, go, answer, logTabs, appService } = await open();
		expect( [page.instanceId(), logTabs.logs.mock.calls] ).toEqual( [1, [[appService]]] );
		await go( 'B' );
		await answer( 'B' );
		expect( [page.instanceId(), page.error()] ).toEqual( [2, undefined] );
	} );
	it( 'keeps it when an earlier one answers last', async ()=>{
		const { page, go, answer } = await open();
		await go( 'B' );
		await go( 'A' );
		await answer( 'A' );
		await answer( 'B' );
		expect( page.instanceId() ).toBe( 1 );
	} );
	it( 'says nothing of an earlier one that failed or is not registered', async ()=>{
		const { page, go, answer, fail } = await open();
		await go( 'B' );
		await go( 'C' );
		await go( 'A' );
		await answer( 'A' );
		await fail( 'B' );
		await answer( 'C' );
		expect( [page.error(), page.instanceId(), page.isLoading()] ).toEqual( [undefined, 1, false] );
	} );
	it( 'says why the one it shows cannot be loaded, and drops it on the way back', async ()=>{
		const { page, go, answer, fail } = await open();
		await go( 'B' );
		await fail( 'B' );
		expect( page.error() ).toContain( "B is down" );
		await go( 'C' );
		await answer( 'C' );
		expect( page.error() ).toBe( "No application server instance named 'C' is registered." );
		await go( 'A' );
		await answer( 'A' );
		expect( page.error() ).toBeUndefined();
	} );
} );