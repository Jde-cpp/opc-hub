#include "ResourceLoadAwait.h"
#include <jde/fwk/co/AllAwait.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/db/meta/Table.h>
#include "../accessInternal.h"
#include <jde/ql/IQL.h>
#include <jde/fwk/chrono.h>

#define let const auto
namespace Jde::Access{
	α ResourceLoadAwait::Load()ι->VoidTask{
		ResourcePermissions y;
		try{
			jarray schemaNames;
			for( let& schema : _schemas )
				schemaNames.push_back( {InstanceSchemaName(schema->Name, _opcServerInstance)} );
			auto vars = _allSchemas ? jobject{} : jobject{ {"schemaNames", move(schemaNames)} };//explicit now - "app" in the list used to mean this.
			auto input = _allSchemas ? "" : "(schemaName:$schemaNames)";
			auto resourcesQuery = _qlServer->QueryArray( Ƒ("resources{}{{ id schemaName slug criteria deleted }}", input), vars, _executer );
			//Every right, unenforced resources' included (access-enforce-toggle #1):  ql once read a select naming no deleted column as
			//"active rows only", the inner join dropped those rights, and the Enforced toggle then restored the row live against a map
			//that never held it - everyone denied until a restart.  The rights are inert while the row is deleted.
			auto permissionsQuery = _qlServer->QueryArray( Ƒ("permissionRights{{ id allowed denied resource{}{{ id deleted }} }}", input), move(vars), _executer );
			let [resources, permissions] = co_await All( *resourcesQuery, *permissionsQuery );//at once (#345):  neither needs the other's rows.
			for( auto&& value : resources ){
				auto resource = Resource{ Json::AsObject(move(value)) };
				y.Resources.emplace( resource.PK, move(resource) );
			}
			for( auto&& value : permissions ){
				let permission = Permission{ Json::AsObject(move(value)) };
				ASSERT(permission.ResourcePK);
				y.Permissions.emplace( permission.PK, move(permission) );
			}
			Resume( move(y) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	α ResourceSyncAwait::Sync()ι->TAwait<jvalue>::Task{
		try{
			for( let& schema : _schemas ){
				let schemaName = InstanceSchemaName( schema->Name, _opcServerInstance );
				auto q = Ƒ( "resources( schemaName:[\"{}\"] ){{id slug criteria deleted updated description allowed}}", schemaName );
				auto existing = Json::AsArray( co_await *_qlServer->Query(move(q), {}, _executer) );
				flat_set<string> slugs;
				flat_map<string,ResourcePK> bare;//install-issues #25: existing rows with no `allowed` - the ops-fill below keys off this.
				for( auto& value : existing ){
					let& resource = Json::AsObject( value );
					if( Json::FindDefaultSV(resource, "criteria").size() )//a node row (`nodeIds[ns=5;i=5001]`), not the slug's root - the sync declares and fills roots only.
						continue;
					let slug = string{ Json::AsString(resource, "slug") };
					slugs.emplace( slug );
					//A row created by a role reference (the seed's `addRole(resource:{schemaName:"opc.install", slug:"nodeIds"})`,
					//run before the OpcServer declares it) carries no `allowed`, so the permission table showed no checkboxes (#25).
					//Remember it, keyed by slug, for the declare loop to fill from the meta's ops.
					let allowed = resource.if_contains( "allowed" );
					if( !allowed || allowed->is_null() || (allowed->is_array() && allowed->get_array().empty()) )
						bare.emplace( slug, ResourcePK{Json::AsNumber<ResourcePK::Type>(resource, "id")} );
					//A row a sync created and never got to disable:  the disable is a second call, and a failure between the two left the
					//table denying every non-System user - for good, since a slug with a row was then skipped here (access-review3 #24).
					//Its signature is the sync's own description, a row never written since its insert, and not one right on it.  A disable and
					//an enforce each stamp `updated` (UpdateClause), so a resource an operator enforced is never taken for it, granted or not:
					//with no right on it, it is closed to all but the system, and a start leaves it so.
					let deleted = resource.if_contains( "deleted" );
					if( !(deleted && deleted->is_null()) || Json::FindDefaultSV(resource, "description")!="From installation" )
						continue;
					if( let updated = resource.if_contains("updated"); updated && !updated->is_null() )
						continue;
					let id = Json::AsNumber<ResourcePK::Type>( resource, "id" );
					if( Json::AsArray(co_await *_qlServer->Query(Ƒ("permissionRights( resourceId:{} ){{ id }}", id), {}, _executer)).empty() ){
						INFOT( ELogTags::Access, "[{}.{}]resource {} is active with no rights on it - disabling it, as the installation that created it meant to.", schemaName, Json::AsString(resource, "slug"), id );
						try{
							co_await *_qlServer->Query( Ƒ("deleteResource( id:{} )", id), {}, _executer );
						}
						catch( const Exception& e ){//an instance's login may not switch access/resources where that is enforced:  the table stays closed, which is no reason not to start.
							if( e.HttpStatus()!=EHttpStatus::Forbidden )
								throw;
							WARNT( ELogTags::Access, "[{}.{}]resource {} stays enforced with no rights on it, closed to everyone, until an administrator disables it or grants on it: {}", schemaName, Json::AsString(resource, "slug"), id, e.what() );
						}
					}
				}

				//Tables with ops, plus the resources the schema declares without a table behind them (the OpcServer's
				//`nodeIds`) - one list so both kinds get the identical row.
				vector<std::pair<string,Access::ERights>> declared;
				declared.reserve( schema->Tables.size()+schema->Resources.size() );
				for( let& [_,table] : schema->Tables )
					declared.emplace_back( table->Name, table->Operations );
				for( let& [name,ops] : schema->Resources )
					declared.emplace_back( name, ops );

				for( let& [name,ops] : declared ){
					auto jsonName = DB::Names::ToJson( name );
					if( empty(ops) )
						continue;
					if( slugs.contains(jsonName) ){
						//install-issues #25: the slug is already present.  If it was created bare - by a role reference, before this
						//sync could declare it - fill its ops now so the permission table has checkboxes.  updateResource cannot touch
						//`deleted`, so an unenforced row stays unenforced;  a row that already has its ops is left alone.
						if( auto p = bare.find(jsonName); p!=bare.end() )
							co_await *_qlServer->Query( Ƒ("updateResource( id:{}, allowed:{} )", p->second.Value, underlying(ops)), {}, _executer );
						continue;
					}
					auto create = Ƒ( "createResource( schemaName:\"{}\", name:\"{}\", slug:\"{}\", allowed:{}, description:\"From installation\" ){{id}}",
						schemaName, name, move(jsonName), underlying(ops) );
					ResourcePK::Type resourceId;
					try{
						resourceId = QL::AsId<ResourcePK::Type>( co_await *_qlServer->Query(move(create), {}, _executer) );
					}
					catch( const Exception& e ){
						if( e.HttpStatus()!=EHttpStatus::Conflict )
							throw;
						continue;//another instance of the app, starting too, made the root since the read above, and disables it.
					}
					//The server disabled an instance's create itself (ResourceMAwait):  asking again takes Delete on access/resources, which no
					//instance's role holds, and stopped the start where that is enforced (access-review4 #15).
					let made = co_await *_qlServer->Query( Ƒ("resource( id:{} ){{ deleted }}", resourceId), {}, _executer );
					if( let deleted = made.is_object() ? made.get_object().if_contains("deleted") : nullptr; !deleted || deleted->is_null() )
						co_await *_qlServer->Query( Ƒ("deleteResource( id:{} )", resourceId), {}, _executer );
				}
			}
			Resume();
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}