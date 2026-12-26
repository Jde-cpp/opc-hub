#include <jde/access/server/awaits/AdminWriteAwait.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/Table.h>
#include <jde/access/Authorize.h>
#include <jde/ql/LocalQL.h>
#include <jde/ql/ops/MutationAwait.h>
#include "../serverInternal.h"

#define let const auto
namespace Jde::Access::Server{
	constexpr array<sv,1> _idArg{ "id" };
	constexpr array<sv,3> _grantArgs{ "id", "allowed", "denied" };//no resourceId:  the admin check covers the grant's current resource only.
	constexpr array<sv,8> _resourceArgs{ "id", "schemaName", "name", "slug", "attributes", "description", "criteria", "allowed" };//a create takes no id.
	constexpr array<sv,2> _providerArgs{ "slug", "providerType" };

	//The stock mutation, which passes Table::Authorize as the system, whatever it writes.  So it writes the args named above and no
	//other, and a column the table gains is closed here until it is named.
	Ω named( QL::MutationQL&& m, std::span<const sv> args, SL sl )ε->QL::MutationQL{
		for( let& arg : m.Args )
			THROW_IFX( std::ranges::find(args, sv{arg.key()})==args.end(), Exception(sl, ExceptionArgs{EHttpStatus::BadRequest}, "{} takes only {}, not '{}'.", m.CommandName, Str::Join(args, ", "), string{arg.key()}) );
		return move( m );
	}
	Ω asSystem( QL::MutationQL&& m, std::span<const sv> args, sp<QL::IQL> ql, SL sl )ε->QL::MutationAwait{
		return { named(move(m), args, sl), QL::Creds{UserPK{UserPK::System}}, move(ql), sl };
	}

	α PermissionRightMAwait::Test()ε->void{
		auto& auth = Authorizer();
		auth.TestUser( _executer, _sl );//TestAdminResource passes anyone on an unenforced resource.
		auth.TestAdminPermission( PermissionPK{Json::AsNumber<PermissionPK::Type>(_mutation.ExtrapolateVariables(), "id")}, _executer, _sl );
	}
	α PermissionRightMAwait::Execute()ι->TAwait<jvalue>::Task{
		try{
			Test();
			jobject grant;
			co_await ReadGrant( DS(), PermissionPK{Json::AsNumber<PermissionPK::Type>(_mutation.ExtrapolateVariables(), "id")}, grant, _sl );
			_mutation.EventFields["resource"] = move( grant.at("resource") );//an app hears of its own schemas' alone (#340).
			auto result = co_await asSystem( move(_mutation), _grantArgs, LocalQL().shared_from_this(), _sl );
			Resume( move(result) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	α ResourceMAwait::Test()ε->void{
		Authorizer().TestUser( _executer, _sl );
	}
	α ResourceMAwait::Execute()ι->TAwait<jvalue>::Task{
		try{
			Test();
			auto& auth = Authorizer();
			let args = _mutation.ExtrapolateVariables();
			flat_set<string> schemas;
			if( let schema = Json::FindString(args, "schemaName"); schema )
				schemas.emplace( *schema );
			using enum QL::EMutationQL;
			if( _mutation.Type==Update ){
				let id = Json::FindNumber<ResourcePK::Type>( args, "id" );
				THROW_IFX( !id, Exception(_sl, ExceptionArgs{EHttpStatus::BadRequest}, "updateResource needs the row's id - a slug is not unique across schemas.") );
				let row = co_await *LocalQL().Query( Ƒ("resource( id:{} ){{ schemaName }}", *id), {}, UserPK{UserPK::System}, true, _sl );
				let found = row.is_object() ? Json::FindString( row.get_object(), "schemaName" ) : optional<string>{};
				THROW_IFX( !found, Exception(_sl, ExceptionArgs{EHttpStatus::NotFound}, "Resource '{}' not found.", *id) );
				schemas.emplace( *found );
				auth.TestAdminResource( ResourcePK{*id}, _executer, _sl );//TestSchemaAdmin tests the roots only - not an enforced criteria row.
			}
			else
				THROW_IFX( schemas.empty(), Exception(_sl, ExceptionArgs{EHttpStatus::BadRequest}, "{} needs a schemaName.", _mutation.CommandName) );
			for( let& schema : schemas )
				auth.TestSchemaAdmin( schema, _executer, _sl );
			if( _mutation.Type==Purge ){
				//By its key, a criteria row's:  a root's purge takes every grant on its slug, and stays the system's, by id (review #4).  Each
				//admin check comes before the lookup, so a caller who fails one learns nothing of its rows.  Under an active root the schema's
				//administrator is enough, as an update's;  under an open one a criteria row can still govern - an OPC branch (OpcAuthorize) - so
				//the purge, which takes its grants (access_resource_purge), asks what revoking one does (review #1).
				let slug = Json::FindString( args, "slug" );
				let criteria = Json::FindString( args, "criteria" );
				THROW_IFX( !slug || !criteria || criteria->empty(), Exception(_sl, ExceptionArgs{EHttpStatus::BadRequest}, "purgeResource takes a criteria row's key:  schemaName, slug and criteria.  A root's purge is the system's, by id.") );
				let& schema = *schemas.begin();
				if( !auth.FindActiveResourcePK(schema, *slug, {}) ){
					auto adminCheck = auth.TestAdminGrant( schema, *slug, *criteria, _executer, _sl );
					co_await *adminCheck;
				}
				let rows = co_await *LocalQL().Query( "resources( schemaName:$schemaName, slug:$slug, criteria:$criteria ){ id schemaName slug criteria }", jobject{ {"schemaName", schema}, {"slug", *slug}, {"criteria", *criteria} }, UserPK{UserPK::System}, true, _sl );
				let& found = Json::AsArray( rows, _sl );
				let isKeys = [&]( const jobject& row ){ return Json::AsSV(row, "schemaName")==schema && Json::AsSV(row, "slug")==*slug && Json::AsSV(row, "criteria")==*criteria; };//as addRole's (RoleAwait.cpp):  the checks went by the key as it was sent.
				THROW_IFX( found.empty() || !isKeys(Json::AsObject(found[0])), Exception(_sl, ExceptionArgs{EHttpStatus::NotFound}, "Resource ({}, {}, {}) not found.", schema, *slug, *criteria) );
				_mutation.Args = jobject{ {"id", QL::AsId<ResourcePK::Type>(found[0], _sl)} };
			}
			jvalue result;
			if( _mutation.Type==Create ){//unenforced with it, as the sync leaves it:  an enforced row nobody administers locks its creator out of the schema.
				co_await DS().Transact( [&]( sp<DB::ITransaction> transaction )->AnyVoidTask{
					const QL::Creds system{ UserPK{UserPK::System} };
					result = co_await Any( QL::MutationAwait{transaction, named(move(_mutation), std::span{_resourceArgs}.subspan(1), _sl), system, _sl} );
					let& rows = Json::AsArray( result, _sl );
					THROW_IF( rows.empty(), "createResource returned no row." );
					auto disable = QL::ParseM( Ƒ("deleteResource( id:{} )", QL::AsId<ResourcePK::Type>(rows[0], _sl)), {}, LocalQL().Schemas() );
					disable.EventFields["schemaName"] = *schemas.begin();//as Server::CustomMutation, which this doesn't pass.
					co_await Any( QL::MutationAwait{transaction, move(disable), system, _sl} );
				}, _sl );
			}
			else
				result = co_await asSystem( move(_mutation), _resourceArgs, LocalQL().shared_from_this(), _sl );
			Resume( move(result) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	α ProviderMAwait::Test()ε->void{
		Authorizer().TestUser( _executer, _sl );
		TestAccessAdmin( "users", _executer, _sl );
	}
	α ProviderMAwait::Execute()ι->TAwait<jvalue>::Task{
		try{
			Test();
			vector<DB::Row> identities;//one a sign-in adds after this read holds no grant to go on using.
			let purge = _mutation.Type==QL::EMutationQL::Purge;
			if( purge ){
				auto text = Ƒ( "select identity_id, is_group from {} where provider_id=?", GetTable("identities").DBName );
				identities = co_await Any( DS().SelectAsync({move(text), {DB::Value{_mutation.AsNumber<uint>("id", _sl)}}}, _sl) );
			}
			auto result = co_await asSystem( move(_mutation), purge ? std::span<const sv>{_idArg} : _providerArgs, {}, _sl );//no IQL, whose CustomMutation would route a purge here again.
			for( let& row : identities )
				PublishPurged( row.Get<UserPK::Type>(0), row.GetBit(1) );
			Resume( move(result) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}