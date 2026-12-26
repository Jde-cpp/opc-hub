#include <jde/access/server/accessServer.h>
#include <mutex>
#include <jde/fwk/chrono.h>
#include <jde/fwk/crypto/TrustDirs.h>
#include <jde/fwk/crypto/TrustStore.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/ql/LocalQL.h>
#include <jde/ql/LocalSubscriptions.h>
#include <jde/ql/ql.h>
#include <jde/ql/types/MutationQL.h>
#include <jde/access/Authorize.h>
#include <jde/access/awaits/ConfigureAwait.h>
#include "serverInternal.h"
#include "jde/access/server/awaits/AclAwait.h"
#include "jde/access/server/awaits/RoleAwait.h"
#include "jde/access/server/awaits/AdminWriteAwait.h"
#include "jde/access/server/awaits/ProfileAwait.h"
#include "jde/access/server/awaits/ResourceRightsAwait.h"
#include "jde/access/server/awaits/IdentityRightsAwait.h"
#include "awaits/GroupAwait.h"
#include "awaits/UserAwait.h"
#include "../accessInternal.h"

#define let const auto

namespace Jde::Access{
	constexpr ELogTags _tags{ ELogTags::Access };
	static sp<QL::LocalQL> _ql;
	static std::mutex _anchorMutex;
	static Crypto::TrustDirs _anchorDirs{ "trust anchor", _tags, ELogLevel::Critical };

	Ω loadTrustAnchors( Crypto::TrustStore& trust )ι->bool{//loads new/changed certs from /access/trustedCertDirs; true if an anchor was added.
		std::lock_guard _{ _anchorMutex };
		bool added{};
		_anchorDirs.Scan( "/access/trustedCertDirs", [&]( const fs::path& path, vector<byte>&& der ){
			if( der.empty() )
				return;//gone, or no longer reads:  a TrustStore only adds.
			trust.AddCertificate( der );
			added = true;
			INFO( "Added trust anchor: '{}'.", path.string() );
		});
		//install-issues #33:  a directory holding only files this build would not read is indistinguishable, from the operator's
		//side, from one they have not filled yet - the key login is refused either way and nothing says why.  Known() counts
		//every certificate file there, loaded or not, so none-and-skipped is exactly "you copied something in and it was ignored".
		//Once per rescan that anchored nothing, not per file:  a failed verification rescans, so per-file would repeat under a flood.
		if( !_anchorDirs.Known() && _anchorDirs.Skipped() )
			WARNT( _tags, "No trust anchors under /access/trustedCertDirs:  {}.", _anchorDirs.SkippedNote() );
		return added;
	}
	α Server::AccessSchema()ι->DB::AppSchema&{ return GetSchema(); }
	α Server::LocalQL()ι->QL::LocalQL&{ ASSERT(_ql);  return *_ql; }
	//The event of a change no mutation of its own made.
	Ω publish( string command, jobject row )ι->void{
		try{
			QL::MutationQL m{ command, move(row), ms<jobject>(), {}, false, Server::LocalQL().Schemas(), false };
			QL::Subscriptions::OnMutation( m, {} );
		}
		catch( const std::exception& e ){
			WARNT( _tags, "{}'s event was not published - a cache that should have heard it is stale until it reloads: {}", command, e.what() );
		}
	}
	//The login procs (user_insert_login, user_insert_key) create users outside the mutation path, so the userCreated event every
	//client's AccessListener subscribes to (EventsSubscribeAwait) never fired for them - a user born after a client's Configure
	//was absent from that client's snapshot, and denied on a protected node tree, until the client restarted (opcserver-review3
	//#16's user-snapshot gap).  The same fan-out the createUser mutation gets from IMutationAwait::Publish, by hand:  the args
	//are what the subscription's `{id name}` is trimmed from.  Called after the server's own CreateUser, so an in-process
	//listener finds the user already there.
	α Server::PublishUserCreated( UserPK userPK, string name )ι->void{
		publish( "createUser", {{"id", userPK.Value}, {"name", move(name)}} );
	}
	α Server::PublishPurged( UserPK::Type identityPK, bool isGroup )ι->void{
		publish( isGroup ? "purgeGroup" : "purgeUser", {{"id", identityPK}} );
	}
	α Server::Authorizer()ι->Access::Authorize&{ return LocalQL().Authorizer(); }
	α Server::TestAccessAdmin( str slug, UserPK executer, SL sl )ε->void{ Authorizer().TestAdminLocal( AccessSchema().Name, slug, {}, executer, sl ); }

	α Server::Authenticate( str loginName, uint providerId, str opcServer, SL sl )ι->AuthenticateAwait{
		return AuthenticateAwait{ loginName, providerId, opcServer, sl };
	}
	α Server::Trust()ε->Crypto::TrustStore&{
		static Crypto::TrustStore _trust = []{
			Crypto::TrustStore trust{ false };//operator anchors only - OS roots would let any public-CA cert holder enroll.
			loadTrustAnchors( trust );
			return trust;
		}();
		return _trust;
	}
	α Server::TrustVerify( std::span<const byte> der, SL sl )ε->void{
		auto& trust = Trust();
		try{
			trust.Verify( der, sl );
		}
		catch( ... ){
			if( !loadTrustAnchors(trust) )//an anchor copied in after startup shouldn't require a restart - rescan before failing.
				throw;
			trust.Verify( der, sl );
		}
	}
	α Server::DS()ι->DB::IDataSource&{ return LocalQL().DS(); }
	α Server::TestIsRole( vector<RolePK> rolePKs, SL sl )ε->AnyVoidTask{
		if( rolePKs.empty() )
			co_return;
		const flat_set<RolePK> distinct{ rolePKs.begin(), rolePKs.end() };//a pk sent twice is one row.
		vector<DB::Value> params;
		for( let pk : distinct )
			params.emplace_back( pk.Value );
		let& roles = GetTable( "roles" );
		DB::WhereClause where{ roles.GetPK(), move(params) };
		auto text = Ƒ( "select count(*) from {} {}", roles.SqlName(), where.ToString() );
		let count = co_await Any( DS().Scaler<uint>({move(text), move(where.Params())}, sl) );
		THROW_IFX( count!=distinct.size(), Exception(sl, ExceptionArgs{EHttpStatus::NotFound}, "Role not found in '{}'.", Str::Join(distinct | std::views::transform(&RolePK::Value))) );
	}
	α Server::WriteGrant( DB::InsertClause proc, jobject& grant, SL sl )ε->AnyVoidTask{
		co_await DS().Transact( [&]( sp<DB::ITransaction> transaction )->AnyVoidTask{
			auto [sql, outParam] = DB::scalerQuery<PermissionPK::Type>( move(proc) );
			const PermissionPK pk{ DB::scalerRequired<PermissionPK::Type>(sl)( co_await Any(transaction->Query(move(sql), outParam, sl)) ) };
			co_await ReadGrant( *transaction, pk, grant, sl );
		}, sl );
	}
	α Server::ReadGrant( DB::ISqlRunner& db, PermissionPK pk, jobject& grant, SL sl )ε->AnyVoidTask{
		co_await FindGrant( db, pk, grant, sl );
		THROW_IFX( !grant.contains("resource"), Exception(sl, ExceptionArgs{EHttpStatus::NotFound}, "Permission '{}' not found.", pk.Value) );
	}
	α Server::FindGrant( DB::ISqlRunner& db, PermissionPK pk, jobject& grant, SL sl )ε->AnyVoidTask{
		grant = { {"id", pk.Value} };
		auto text = Ƒ( "select p.allowed, p.denied, r.resource_id, r.schema_name, r.slug, r.criteria, r.deleted from {} p join {} r on r.resource_id=p.resource_id where p.permission_id=?",
			GetTable("permission_rights").DBName, GetTable("resources").DBName );
		let rows = ( co_await Any(db.Query({move(text), {DB::Value{pk.Value}}}, false, sl)) ).Rows;
		if( rows.empty() )
			co_return;
		let& row = rows.front();
		let deleted = row.GetOpt<DB::DBTimePoint>( 6 );
		grant = {
			{"id", pk.Value}, {"allowed", row.Get<uint>(0)}, {"denied", row.Get<uint>(1)},
			{"resource", {
				{"id", row.Get<ResourcePK::Type>(2)}, {"schemaName", row.GetString(3)}, {"slug", row.GetString(4)},
				{"criteria", row.IsNull(5) ? jvalue{nullptr} : jvalue{row.GetString(5)}}, {"deleted", deleted ? jvalue{ToIsoString(*deleted)} : jvalue{nullptr}}//a live row's nulls are said:  a listener can't tell what is left out from what is not known.
			}}
		};
	}
	α Server::IsKeyAlone( const QL::TableQL& query )ι->bool{ return !query.IsPlural() && query.Columns.empty() && query.Args.size()==1 && query.FindKey(); }
	α Server::GetTablePtr( str name, SL sl )ε->sp<DB::Table>{ return LocalQL().GetTablePtr(name, sl); }
	α Server::GetTable( str name, SL sl )ε->const DB::Table&{ return LocalQL().GetTable(name, sl); }

	α Server::Configure( vector<sp<DB::AppSchema>>&& schemas, sp<QL::LocalQL> localQL, UserPK executer, sp<Authorize> authorizer, sp<AccessListener> listener )ε->ConfigureAwait{
		auto accessSchema = find_if( schemas, [](const sp<DB::AppSchema>& x){return x->Name=="access";} );
		THROW_IF( accessSchema==schemas.end(), "Access schema not found in schemas" );
		SetSchema( *accessSchema );
		_ql = localQL;
		QL::SetSystemTables( {"groupRights", "resourceRights", "userRights"} );//no view of their own - the parser admits the names and CustomQuery answers them (IdentityRightsAwait, ResourceRightsAwait); here so the AppServer, the hub and the tests all get them.
		return ConfigureAwait{ localQL, move(schemas), authorizer, executer, move(listener), {}, false, true };//allSchemas: the server's cache is everyone's authority.
	}
	α Server::CustomQuery( QL::TableQL& q, QL::Creds creds, SL sl )ι->up<TAwait<jvalue>>{
		up<TAwait<jvalue>> y;
		if( q.JsonName=="userRights" || q.JsonName=="groupRights" )//before the starts_with("user") branch below.
			y = mu<IdentityRightsAwait>( q, creds.UserPK(), sl );
		else if( q.JsonName=="resourceRights" )
			y = mu<ResourceRightsAwait>( q, creds.UserPK(), sl );
		else if( q.DBTableName()=="acl" )
			y = mu<AclQLSelectAwait>( q, creds.UserPK(), sl );
		else if( q.JsonName.starts_with("role") && (q.FindTable("roles") || q.FindTable("permissionRights")) )
			y = mu<RoleAwait>( q, creds.UserPK(), sl );
		else if( q.JsonName.starts_with("user") && q.FindTable("groups") )
			y = mu<UserAwait>( move(q), creds.UserPK(), sl );
		else if( q.JsonName=="group" || q.JsonName=="groups" )
			y = mu<GroupAwait>( q, creds.UserPK(), sl );
		else if( q.DBTableName()=="profiles" )
			q.AddFilter( "identity_id", creds.UserPK().Value );//y stays null → stock select runs scoped to the executer. UserPK 0 matches nothing.
		return y;
	}
	α Server::CustomMutation( QL::MutationQL& m, QL::Creds creds, SL sl )ι->up<TAwait<jvalue>>{
		up<TAwait<jvalue>> y;
		using enum QL::EMutationQL;
		if( m.TableName()=="resources" && (m.Type==Delete || m.Type==Restore || m.Type==Purge) && !m.Args.contains("schemaName") ){//its event says which schema, so an app hears of its own alone (#340):  another's cache has no such row.
			if( let resource = Authorizer().FindResource(ResourcePK{Json::FindNumber<ResourcePK::Type>(m.ExtrapolateVariables(), "id").value_or(0)}); resource )
				m.EventFields["schemaName"] = resource->Schema;
		}
		if( m.TableName()=="acl" && (m.Type==Purge || m.Type==Create) )
			y = mu<Access::Server::AclQLAwait>( move(m), creds.UserPK(), sl );
		else if( (m.Type==Add || m.Type==Remove) && m.TableName()=="roles" )
			y = mu<Access::Server::RoleMAwait>( move(m), creds.UserPK(), sl );
		else if( m.Type==Add && m.TableName()=="groups" )//the members' check ahead of the stock add.
			y = mu<Access::Server::GroupAddMAwait>( move(m), creds.UserPK(), sl );
		else if( m.TableName()=="profiles" )//all types - stock UpdateAwait keys on id/name/slug, none of which profiles has - url is scoped to the executer here.
			y = mu<Access::Server::ProfileAwait>( move(m), creds, sl );
		else if( m.TableName()=="resources" && m.Type==Purge && m.Args.contains("schemaName") )//by its key - a gateway purging a hist group's own row with the group (#357), the hub's as the system too.  ResourceMAwait resolves the key to the id the stock purge takes, and reruns it so:  a purge by id alone is the system's.
			y = mu<Access::Server::ResourceMAwait>( move(m), creds.UserPK(), sl );
		else if( m.TableName()=="providers" && m.Type==Purge )//the system's too, a hub's gateway's:  its users' events.
			y = mu<Access::Server::ProviderMAwait>( move(m), creds.UserPK(), sl );
		else if( creds.UserPK().Value!=UserPK::System ){//writes the tables' ops do not declare, open to an admin.  The awaits rerun them as the system, which skips this branch.
			if( m.TableName()=="permission_rights" && m.Type==Update )//the Permissions tab's save.
				y = mu<Access::Server::PermissionRightMAwait>( move(m), creds.UserPK(), sl );
			else if( m.TableName()=="resources" && (m.Type==Create || m.Type==Update) )//the instances' resource sync.
				y = mu<Access::Server::ResourceMAwait>( move(m), creds.UserPK(), sl );
			else if( m.TableName()=="providers" && m.Type==Create )//a standalone gateway's OpcServer connection.
				y = mu<Access::Server::ProviderMAwait>( move(m), creds.UserPK(), sl );
		}
		return y;
	}
}