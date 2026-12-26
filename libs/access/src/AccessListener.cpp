#include <jde/access/AccessListener.h>
#include <jde/fwk/process/process.h>
#include <jde/access/Authorize.h>
#include <jde/access/awaits/ConfigureAwait.h>
#include "accessInternal.h"

#define let const auto

namespace Jde::Access{
	static mutex _observerMutex;
	static flat_map<uint,AccessListener::Observer> _observers;
	static uint _observerHandle{};
	α AccessListener::Observe( Observer f )ι->uint{
		lg _{ _observerMutex };
		_observers.emplace( ++_observerHandle, move(f) );
		return _observerHandle;
	}
	α AccessListener::Unobserve( uint handle )ι->void{
		lg _{ _observerMutex };
		_observers.erase( handle );
	}
	α AccessListener::Shutdown( bool terminate, SL )ι->void{
		{
			ul _{ _loadMutex };
			_loader = {};
			if( _loadWait )
				_loadWait.Cancel();
		}
		if( terminate )
			return;
		_qlServer->Unsubscribe( sp<QL::IListener>{sp<void>{}, this}, {} );
	}
	α AccessListener::OnChange( const jvalue& j, QL::SubscriptionId clientId )ε->void{
		{
			ul _{ _heldMutex };
			if( _holds ){
				_held.push_back( {j, clientId} );
				return;
			}
		}
		try{
			Apply( j, clientId );
		}
		catch( const runtime_error& e ){
			AskLoad( e.what() );
			throw;
		}
		Notify();
	}
	AccessListener::Hold::Hold( sp<AccessListener> listener )ι:
		_listener{ move(listener) }{
		ul _{ _listener->_heldMutex };
		++_listener->_holds;
	}
	//The snapshot may have some of these already.  In order they still end at the last one's state, as each writes what it names whatever
	//the cache held;  one whose row a later one removed may find none, and costs a load it didn't need.
	AccessListener::Hold::~Hold(){
		for( bool applied{};; ){
			vector<HeldChange> held;
			{
				ul _{ _listener->_heldMutex };
				if( _listener->_holds==1 )//else another load's hold still stands, and they are its to apply.
					held.swap( _listener->_held );
				if( held.empty() )
					--_listener->_holds;
			}
			if( held.empty() ){
				if( applied )
					Notify();
				return;
			}
			for( let& [change, id] : held ){
				try{
					_listener->Apply( change, id );
					applied = true;
				}
				catch( const runtime_error& e ){
					DBGT( ELogTags::Access, "[{}]a change held during a load did not apply: {} - {}", _listener->Name, e.what(), serialize(change) );
					_listener->AskLoad( e.what() );
				}
			}
		}
	}
	α AccessListener::SetLoader( Loader f )ι->void{
		ul _{ _loadMutex };
		_loader = move( f );
	}
	α AccessListener::AskLoad( sv why )ι->void{
		{
			ul _{ _loadMutex };
			if( !_loader )
				return;
			_loadAsked = true;
			if( _loading )
				return;
			_loading = true;
		}
		WARNT( ELogTags::Access, "[{}]a change did not apply - loading the access cache again: {}", Name, why );
		LoadAgain( weak_from_this() );
	}
	α AccessListener::LoadAgain( wp<AccessListener> weak )ι->VoidTask{
		for( ;; ){
			DurationTimer wait{ 1s };//after each load too, so changes that never apply cost no more than one a second.
			if( auto self = weak.lock(); self ){
				ul _{ self->_loadMutex };
				self->_loadWait = wait.Canceller();
				if( !self->_loader )//shut down during the load.
					self->_loadWait.Cancel();
			}
			let waited = co_await wait;
			auto self = weak.lock();
			if( !self )
				co_return;
			Loader load;
			{
				ul _{ self->_loadMutex };
				if( waited && !Process::ShuttingDown() )
					load = self->_loader;
				self->_loadWait = {};
				self->_loadAsked = false;
				if( !load ){
					self->_loading = false;
					co_return;
				}
			}
			try{
				co_await load( self );
				INFOT( ELogTags::Access, "[{}]Loaded the access cache again.", self->Name );
			}
			catch( const runtime_error& e ){//a client whose socket dropped loads as it reconnects.
				WARNT( ELogTags::Access, "[{}]Could not load the access cache again - it is stale until the next change that does not apply, reconnect or restart: {}", self->Name, e.what() );
			}
			ul _{ self->_loadMutex };
			if( !self->_loadAsked ){
				self->_loading = false;
				co_return;
			}
		}
	}
	α AccessListener::Notify()ι->void{
		vector<Observer> observers;
		{
			lg _{ _observerMutex };
			for( let& [_,f] : _observers )
				observers.push_back( f );
		}
		for( let& f : observers )
			f();
	}
	α AccessListener::Apply( const jvalue& j, QL::SubscriptionId clientId )ε->void{
		let& root = Json::AsObject(j);
		let nameValue = root.begin();
		if( nameValue==root.end() )
			return;
		let& object = Json::AsObject( nameValue->value() );
		let event = (ESubscription)clientId;
		using enum ESubscription;
		if( !empty(event & Acl) ){
			AclChanged( event & ~Acl, object );
			return;
		}

		let id = Json::FindNumber<uint32>( object, "id" );
		if( !empty(event & Resources) && (id || object.contains("slug")) ){ //no id means the fan-out could not pick one row - a by-slug delete that hit several - and the slug (with the schema, when the mutation named one) names every row it hit, which UpdateResourceDeleted applies to all of them (access-review3 #22).
			ResourceChanged( ResourcePK{Json::FindNumber<ResourcePK::Type>(object, "id").value_or(0)}, event & ~Resources, object );
			return;
		}
		if( !id ){
			if( event!=(User|Updated) ){ //an update keyed by name or slug renames nobody - UpdateAwait keys on the name before it sets one - and the name is all the cache holds of a user.
				WARNT( ELogTags::Access, "[{}]a notification for event {} carried no id, and nothing else finds the row - the access cache is stale for it until a reload: {}", Name, hex(underlying(event)), serialize(object) );
				AskLoad( "it carried no id" );
			}
			return;
		}
		let pk = *id;
		if( !empty(event & User) )
			UserChanged( {pk}, event & ~User, object );
		else if( !empty(event & Group) )
			GroupChanged( {pk}, event & ~Group, object );
		else if( !empty(event & Role) )
			RoleChanged( RolePK{pk}, event & ~Role, object );
		else if( !empty(event & Permission) )
			PermissionUpdated( PermissionPK{pk}, object );
	}
	α AccessListener::UserChanged( UserPK userPK, ESubscription event, const jobject& o )ι->void{
		using enum ESubscription;
		switch( event ){
			case Created: Authorizer().CreateUser( userPK, string{Json::FindDefaultSV(o, "name")} ); break;
			case Updated:
				if( auto name = Json::FindString(o, "name"); name ) //absent when the update set other columns.
					Authorizer().RenameUser( userPK, move(*name) );
				break;
			case Deleted: Authorizer().DeleteUser( userPK ); break;
			case Restored: Authorizer().RestoreUser( userPK ); break;
			case Purged: Authorizer().PurgeUser( userPK ); break;
			default: break;
		}
		if( OnUser ){
			try{
				OnUser( userPK, event, o );
			}
			catch( const std::exception& e ){
				WARNT( ELogTags::Access, "[{}]The user hook threw on event {}:  {}", userPK.Value, hex(underlying(event)), e.what() );
			}
		}
	}
	α AccessListener::GroupChanged( GroupPK groupPK, ESubscription event, const jobject& o )ε->void{
		using enum ESubscription;
		switch( event ){
			case Created:
				Authorizer().CreateGroup( groupPK );
				break;
			case Added:
			case Removed:{
				flat_set<IdentityPK::Type> members;
				Json::Visit( Json::AsValue(o, "memberId"), [&](const jvalue& v){ members.insert( Json::AsNumber<IdentityPK::Type>(v) );} );
				if( event==Added )
					Authorizer().AddToGroup( groupPK, members );
				else
					Authorizer().RemoveFromGroup( groupPK, members );
			}break;
			case Deleted:
				Authorizer().DeleteGroup( groupPK );
				break;
			case Restored:
				Authorizer().RestoreGroup( groupPK );
				break;
			case Purged:
				Authorizer().PurgeGroup( groupPK );
				break;
			default: break;
		}
	}
	α AccessListener::RoleChanged( RolePK rolePK, ESubscription event, const jobject& o )ε->void{
		using enum ESubscription;
		switch( event ){
			case Deleted: Authorizer().DeleteRestoreRole( rolePK, true ); break;
			case Restored: Authorizer().DeleteRestoreRole( rolePK, false ); break;
			case Purged: Authorizer().PurgeRole( rolePK ); break;
			case Added:
			case Removed:{
				if( auto rights = Json::FindObject(o, "permissionRight"); rights ){
					if( event==Added )
						Authorizer().AddRolePermission( rolePK, Access::Permission{*rights}, rights->at("resource").as_object() );
					else{
						flat_set<PermissionRole> members;
						Json::Visit( Json::AsValue(o, "permissionRight/id"), [&](const jvalue& v){ members.insert( PermissionPK{Json::AsNumber<PermissionPK::Type>(v)} );} );
						Authorizer().RemoveRoleChildren( rolePK, members );
					}
				}
				else if( auto child = Json::FindObject(o, "role"); child ){
					if( event==Added ){
						vector<RolePK> children;
						Json::Visit( Json::AsValue(*child, "id"), [&](const jvalue& v){ children.push_back( RolePK{Json::AsNumber<RolePK::Type>(v)} );} );
						Authorizer().AddRoleChild( rolePK, move(children) );
					}
					else{
						flat_set<PermissionRole> members;
						Json::Visit( Json::AsValue(*child, "id"), [&](const jvalue& v){ members.insert( RolePK{Json::AsNumber<RolePK::Type>(v)} );} );//child's id - o["id"] is the parent role.
						Authorizer().RemoveRoleChildren( rolePK, members );
					}
				}
			}break;
			default: break;
		}
	}
	α AccessListener::ResourceChanged( ResourcePK resourcePK, ESubscription event, const jobject& o )ε->void{
		using enum ESubscription;
		switch( event ){
			case Created:
			case Updated:
				if( !resourcePK ){ //an insert's id comes back from its proc's out row, so this is not expected - but pk 0 in the cache would be worse than a stale one.
					WARNT( ELogTags::Access, "[{}]a resource {} notification carried no id - not cached: {}", Name, event==Created ? "Created" : "Updated", serialize(o) );
					AskLoad( "it carried no id" );
					break;
				}
				if( event==Created )
					Authorizer().CreateResource( {resourcePK, o} );
				else
					Authorizer().UpdateResource( resourcePK, o );
				break;
			case Deleted:
			case Restored:
				Authorizer().UpdateResourceDeleted( resourcePK, Json::FindDefaultSV(o, "schemaName"), o, event==Restored ); //schemaName - the column is called that (access-review3 #23); "schema" read empty and the by-name fallback could never match.
				break;
			case Purged:
				if( resourcePK )//by id - the stock purge's only key;  ResourceMAwait resolves a by-key purge to it.
					Authorizer().PurgeResource( resourcePK );
				break;
			default: break;
		}
	}
	α AccessListener::PermissionUpdated( PermissionPK pk, const jobject& o )ε->void{
		Authorizer().UpdatePermission( pk, FindRights(o, "allowed"), FindRights(o, "denied") );
	}
	α AccessListener::AclChanged( ESubscription event, const jobject& o )ε->void{
		using enum ESubscription;
		let identityPK = Json::AsNumber<IdentityPK::Type>( o, "identity/id" );
		//The only account of the live acl path: without it an acl that never reached this process looks exactly like one
		//that reached it and changed nothing (soak-findings #4).
		DBGT( ELogTags::Access, "[{}]acl event {:x} for identity {}: {}", Name, (uint16)underlying(event), identityPK, serialize(o) );
		switch( event ){
			case Created:{
				if( auto v = o.if_contains("permissionRight"); v ) //identity{id:y}, permission:{ allowed:x, denied:x, resource:{id:x} }
					Authorizer().AddAcl( identityPK, Access::Permission{Json::AsObject(*v)} );
				else if( auto role = o.if_contains("role"); role ) //identity{id:y}, role:{ id:x }
					Authorizer().AddAcl( identityPK, RolePK{QL::AsId<RolePK::Type>(*role)} );
			}break;
			case Purged:{
				optional<PermissionRole> permissionPK;
				if( auto p = o.if_contains("permissionRight"); p ) //identity{id:y}, permissionRight:{ allowed:x, denied:x, resource:{id:x} }
					permissionPK = PermissionRole{ PermissionPK{QL::AsId<PermissionPK::Type>(*p)} };
				else if( auto role = o.if_contains("role"); role ) //identity{id:y}, role:{ id:x }
					permissionPK = PermissionRole{ RolePK{QL::AsId<RolePK::Type>(*role)} };
				if( permissionPK )
					Authorizer().RemoveAcl( identityPK, *permissionPK );
			}break;
			default: break;
		}
	}
}