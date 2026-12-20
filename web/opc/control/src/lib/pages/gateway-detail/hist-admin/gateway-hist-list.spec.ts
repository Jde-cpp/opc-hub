import { TestBed } from '@angular/core/testing';
import { HeldRights, Rights } from 'jde-access';
import { ProfileStore } from 'jde-spa';
import { HistAdminService } from '../../../services/hist-admin-service';
import { OpcStore } from '../../../services/opc-store';
import { GatewayHistList } from './gateway-hist-list';
import { profileStoreStub, stable } from 'jde-spa/testing';
import { rightsStub } from 'jde-opc/testing';

//#761:  each list tab's Add, greyed where the caller lacks Create on its table:  the demo's guest reads every one, and adds to none
describe( 'GatewayHistList', ()=>{
	//the list of `kind` on a gateway that is down:  the rights are read whatever the rows do
	const create = async ( kind:string, held:Partial<HeldRights>={} )=>{
		const rights = rightsStub( held );
		TestBed.configureTestingModule({ providers: [
			rights.provider,
			{ provide: ProfileStore, useValue: profileStoreStub() },
			{ provide: HistAdminService, useValue: {} },
			{ provide: OpcStore, useValue: {} }
		]});
		const fixture = TestBed.createComponent( GatewayHistList );
		fixture.componentRef.setInput( 'gateway', {schemaWithEnums: async ()=>{ throw new Error( 'down' ); }} );
		fixture.componentRef.setInput( 'kind', kind );
		fixture.componentRef.setInput( 'url', 'apps/gateways/g' );
		await stable( fixture );
		return { list: fixture.componentInstance, rights: rights.store };
	};

	it( "greys Add with the right the caller lacks on the list's table", async ()=>{
		const { list, rights } = await create( 'groups', {table: Rights.Read} );
		expect( rights.refusal ).toHaveBeenCalledWith( 'gateway/histGroups', undefined, Rights.Create, 'the groups table' );
		expect( list.addRefusal() ).toBe( 'Needs Create on the groups table.' );
	} );
	it( 'offers it to whoever holds Create', async ()=>{
		const { list, rights } = await create( 'machines' );
		expect( rights.refusal ).toHaveBeenCalledWith( 'gateway/oeeMachines', undefined, Rights.Create, 'the machines table' );
		expect( list.addRefusal() ).toBeUndefined();
	} );
	it( 'and asks nothing for a list with no Add', async ()=>{
		const { list, rights } = await create( 'flows', {table: Rights.Read} );
		expect( rights.refusal ).not.toHaveBeenCalled();//the tab's Create and Import are GatewayFlowList's
		expect( list.addRefusal() ).toBeUndefined();
	} );
} );