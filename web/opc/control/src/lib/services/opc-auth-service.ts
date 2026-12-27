import { Injectable, computed, inject } from '@angular/core';
import { AppService } from 'jde-framework';
import { GATEWAY_SERVICE } from './gateway-service';
import { EProvider, IAuth, User } from 'jde-spa';

//A Google sign-in is the application server's, and a password's the gateway's, which tries it on the OPC server.  Either session is
//the application server's, so the sign-out is, whichever page load, or window, the sign-in was made in.
@Injectable()
export class OpcAuthService implements IAuth{
	#app = inject( AppService );
	#gatewayService = inject( GATEWAY_SERVICE );

	googleAuthClientId(): Promise<string> {
		return this.#app.googleAuthClientId();
	}

	login( user:User ):Promise<void>{ return this.#app.login( user ); }
	providers():Promise<EProvider[]>{ return this.#app.providers(); }
	validateSessionId():void{ this.#app.validateSessionId(); }
	logout():Promise<void>{ return this.#app.logout(); }
	async loginPassword( username:string, password:string, authenticator:string|undefined ):Promise<void>{
		// multiple gateways aren't implemented yet.  gateway/connection/user?
		let gateways = await this.#gatewayService.gateways();
		if( !gateways.length )
			throw new Error( "No gateways defined to authorize user." );
		await this.#app.logout();
		await gateways[0].login( authenticator ?? "", username, password );
	}
	user = computed( () => this.#app?.user() );
	guest = computed( ()=>this.#app.isGuest() );
}