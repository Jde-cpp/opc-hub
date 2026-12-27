import { computed, DestroyRef, Injectable, Signal, inject, signal, InjectionToken, untracked } from '@angular/core';
import { EProvider, RouteStore, User, UserJson } from 'jde-spa';
import { isCredentialRefused } from '../utils/errors';
import { GoogleAuthService } from './google-auth-service';

const userStorageKey = 'user';

//What the server says of a session:  whether it knows a user for it, a signed-in one or the install's guest (#483), and the seconds
//one lasts unused.
export type SessionSettings = { active:boolean; timeout:number };
//The application server, which holds every session:  a gateway or an OpcServer asks it for one it is shown, and it knows none of
//those they open themselves.
export interface ISessionServer{
	sessionSettings( sessionId?:string ):Promise<SessionSettings & { opened?:string }>;//given none, the server opens one, `opened`
	openSession( jwt:string ):Promise<string>;//a sign-in's
}

//Who is signed in, and their session, for every service of the page:  a service only carries the credential.  One of them checks
//the session, opens one or replaces a refused one at a time, and the rest wait for it.  Each did so by itself:  requests refused
//together each opened a session, and one's answer undid another's (reviews/angular-review4.md, Architecture A).
@Injectable({ providedIn: 'root' })
export class AuthStore{
	//A bad stored user must never take the app down.  This is providedIn:'root' at the head of the
	//NavBar -> Authorization -> OpcAuthService -> AppService injection chain, so anything thrown here fails bootstrap, and
	//main.ts only console.errors it:  the user got a blank page on EVERY load, with nothing clearing the offending key.
	//Both halves threw - JSON.parse on a truncated/legacy value, and User.decodeJwt's split('.')[1] on a jwt with no
	//separators.  Treat an unreadable value as "logged out" and drop it, so the next login writes a good one.
	constructor(){
		let userString:string|null = null;
		try{
			userString = localStorage.getItem( userStorageKey );//localStorage access itself throws where site data is blocked
			if( userString )
				this.#userSignal.set( new User(JSON.parse(userString)) );
		}
		catch( e ){
			console.error( `Discarding unreadable localStorage['${userStorageKey}'] (${userString}):`, e );
			try{ localStorage.removeItem( userStorageKey ); }
			catch( e2 ){ console.error( `Could not clear localStorage['${userStorageKey}']:`, e2 ); }
			this.#userSignal.set( undefined );
			this.#routeStore.clear();//whoever it was
		}
		//Every window shares the stored user but read it only above:  another window's login, renewal or logout left this one on
		//the session it loaded with.  `storage` fires in every window but the writer;  a null key is a localStorage.clear().
		const onStorage = ( e:StorageEvent )=>{
			if( e.key!=userStorageKey && e.key!==null )
				return;
			try{
				this.#set( e.newValue ? new User(JSON.parse(e.newValue)) : undefined );
			}
			catch( err ){
				console.error( `Ignoring another window's unreadable localStorage['${userStorageKey}'] (${e.newValue}):`, err );
			}
		};
		window.addEventListener( 'storage', onStorage );
		inject( DestroyRef ).onDestroy( ()=>window.removeEventListener('storage', onStorage) );
	}

	append( user:UserJson ):void{
		let current = this.user() ? new User(this.user() as UserJson) : new User();
		current.append( user );
		this.#store( current );
	}
	//Somebody signed in, or a renewal brought them a new session:  in the place of whoever was stored, none of whose fields stay, and
	//in one change.
	signIn( user:UserJson, sessionId:string ):void{
		this.#store( new User({...user, sessionId}) );
		this.#checked.set( {sessionId, active: true} );
		this.#usedAt = Date.now();
	}

	//A sign-out, and a session that ended and nothing renews.
	logout(){
		let newAuth = new User( {serverInstances:this.user()?.serverInstances} );
		if( newAuth.serverInstances ){
			localStorage.setItem( userStorageKey, JSON.stringify(newAuth) );
		}
		else
			localStorage.removeItem( userStorageKey );
		this.#set( newAuth );
	}
	#store( user:User ):void{
		localStorage.setItem( userStorageKey, JSON.stringify(user) );
		this.#set( user );
	}

	isLoggedIn = computed( ()=>{ const u = this.user(); return !!(u && (u.jwt || u.id)); } );//not `!=null`: logout() keeps a serverInstances-only User, and a session nobody signed in to has a sessionId — only jwt (Google) or id (password/OpcServer) means logged in
	//Who is signed in, what is kept for one user is keyed by;  undefined for nobody, the guest included.  Never the session's id,
	//which changes under the one user.
	identity = computed<string|undefined>( ()=>this.isLoggedIn() ? this.user()!.id ?? this.user()!.email : undefined );
	//A guest's session:  live on the server with no identity stored here - the install's guest user, named Guest by the navbar (#483).
	isGuest = computed( ()=>{
		const checked = this.#checked();
		return !this.isLoggedIn() && !!checked?.active && checked.sessionId==this.user()?.sessionId;
	} );

	//Whether the server knows a user for the stored session, signed in or the guest.  Undefined where it did not say, which is no
	//session nobody signed in to.
	async isActive():Promise<boolean|undefined>{
		try{
			await this.settled();
		}
		catch( e ){
			console.warn( "The server did not say whose the session is.", e );
		}
		const checked = untracked( this.#checked );
		return checked && checked.sessionId==untracked( this.user )?.sessionId ? checked.active : undefined;
	}

	sessionsFrom( server:ISessionServer ):void{ this.#server = server; }
	//Resolves once there is a session to send, which a request waits for:  the stored one, asked about where this page has not used it
	//within its timeout, else one opened.  Rejects where none could be opened.
	settled():Promise<void>{
		return untracked( ()=>this.#isSettled() ) ? Promise.resolve() : this.#settling ??= untracked( ()=>this.#settle() ).finally( ()=>this.#settling = undefined );
	}
	#settling:Promise<void>|undefined;
	#isSettled():boolean{
		const sessionId = this.user()?.sessionId;
		return !!sessionId && this.#checked()?.sessionId==sessionId && this.#usedAt>Date.now()-this.#timeout*1000;
	}
	//A server answered a request that carried it.
	used( authorization:string ):void{
		if( authorization==this.user()?.sessionId )
			this.#usedAt = Date.now();
	}
	//The store is read again after each step:  another window, or a sign-in, may have changed it, and theirs is never undone.
	async #settle():Promise<void>{
		while( !this.#isSettled() ){
			const { sessionId, jwt, authorization } = this.user() ?? new User();
			const unchanged = ()=>this.user()?.sessionId==sessionId && this.user()?.jwt==jwt;
			if( sessionId ){
				let settings:SessionSettings;
				try{
					settings = await this.#server.sessionSettings( sessionId );
				}
				catch( e ){//the session goes as it is, and the server it goes to says
					console.warn( "The server did not say whether the session is live.", e );
					return;
				}
				if( !unchanged() )
					continue;
				this.#answered( sessionId, settings );
				if( settings.active || !this.isLoggedIn() )//a session nobody signed in to is never active - dropping it for that opened another on every page load.  A dead one is refused, and replaced then.
					return;
				if( jwt )
					this.#store( new User(jwt) );
				else
					this.logout();
			}
			else if( jwt ){
				try{
					const opened = await this.#server.openSession( jwt );
					if( unchanged() )
						this.signIn( new User(jwt), opened );
				}
				catch( e ){
					if( !isCredentialRefused(e) )
						throw e;
					await this.replace( authorization! );
				}
				if( this.user()?.sessionId )
					return;
			}
			else{
				const { opened, ...settings } = await this.#server.sessionSettings();
				if( !unchanged() )
					continue;
				if( opened ){
					this.append( {sessionId: opened} );
					this.#answered( opened, settings );
				}
				return;
			}
		}
	}
	#answered( sessionId:string, {active, timeout}:SessionSettings ):void{
		this.#checked.set( {sessionId, active} );
		this.#timeout = timeout;
		this.#usedAt = Date.now();
	}

	//What replaces a credential a server refused:  what was stored since it went out - another window's, or another request's - else a
	//Google user's renewed session, else none, and the user is signed out.  Resolves whether another may be renewed for the caller:
	//false once Google was asked, as a second refusal must sign out and not loop into another prompt.
	async replace( refused:string, renew=true ):Promise<boolean>{
		if( this.user()?.authorization!=refused )
			return renew;
		await ( this.#replacing ??= this.#replace( refused, renew ).finally( ()=>this.#replacing = undefined ) );
		return false;
	}
	#replacing:Promise<void>|undefined;
	async #replace( refused:string, renew:boolean ):Promise<void>{
		const unchanged = ()=>this.user()?.authorization==refused;
		if( renew && this.user()?.provider==EProvider.Google ){//password/OpcServer users have no silent-renewal primitive
			try{
				const credential = await this.#googleAuth.renewCredential();//none is a normal outcome, not an error - FedCM cooldown, multiple Google sessions, a dismissal
				if( credential && unchanged() ){
					const opened = await this.#server.openSession( credential );
					if( unchanged() ){
						this.signIn( new User(credential), opened );
						console.log( "silent Google re-login renewed the session." );
					}
				}
			}
			catch( e ){
				console.warn( "silent Google re-login failed - signing out.", e );
			}
		}
		if( unchanged() )
			this.logout();
	}

	//Calls `changed` after each change of the stored user, this window's or another's, until the function returned is called:  what a
	//service with an open socket binds it by (ProtoService), made by hand and so with no effect of its own.
	onChange( changed:()=>void ):()=>void{
		this.#changed.add( changed );
		return ()=>{ this.#changed.delete( changed ); };
	}
	#changed = new Set<()=>void>();
	//The browsed route names are the rows of whoever was signed in, so they go as another comes, or nobody:  a sign-out here or in
	//another window, a session that ended, a sign-in over it.
	#set( user:User|undefined ):void{
		const was = this.identity();
		this.#userSignal.set( user );
		if( was!==undefined && was!=this.identity() )
			this.#routeStore.clear();
		[...this.#changed].forEach( changed=>changed() );
	}

	#googleAuth = inject( GoogleAuthService );
	#routeStore = inject( RouteStore );
	#server!:ISessionServer;
	#checked = signal<{sessionId:string; active:boolean}|undefined>( undefined );//what the server last said, and of which session
	#timeout = 0;
	#usedAt = 0;
	#userSignal = signal<User | undefined>( undefined );
	readonly user:Signal<User | undefined> = this.#userSignal.asReadonly();
}
//angular-review3 C13: a typed token in place of the string one - a typo now fails the build instead of resolving to nothing at runtime, and inject() can take it.
export const AUTH_STORE = new InjectionToken<AuthStore>( 'AuthStore' );