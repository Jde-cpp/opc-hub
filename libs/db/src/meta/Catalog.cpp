#include <jde/db/meta/Catalog.h>
#include <jde/fwk/settings.h>
#include <jde/db/meta/Column.h>
#include <jde/db/meta/Cluster.h>
#include <jde/db/meta/DBSchema.h>
#include <jde/db/IDataSource.h>
#include <jde/db/generators/Functions.h>
#include <jde/db/generators/Syntax.h>
#include "ddl/CatalogDdl.h"

#define let const auto

namespace Jde::DB{
	Ω getSchemas( const jobject& config, sp<Access::IAcl> authorizer )ε->vector<sp<DBSchema>>{
		vector<sp<DBSchema>> schemas;
		for( auto&& [name, value] : config )
			schemas.emplace_back( ms<DBSchema>( name, Json::AsObject(value), authorizer ) );
		return schemas;
	}

	Catalog::Catalog( sv name, const jobject& config, sp<Access::IAcl> authorizer )ε:
		Name{ name=="_" ? "" : name },
		Schemas{ getSchemas(Json::AsObject(config, "schemas"), authorizer) }
	{}

	α Catalog::Initialize( sp<DB::Cluster> cluster, sp<Catalog> self )ε->void{
		ASSERT( self->Cluster==nullptr );
		self->Cluster=cluster;
		for_each(self->Schemas, [self](auto&& schema){ schema->Initialize(self,schema); });
	}

	//The driver answers its dialect without a connection;  DS() may need one, to ask the server its catalog's name.  So the data
	//source already built, else the cluster's - through DS(), a noexcept Syntax() that met an unreachable server ended the
	//process (reviews/install-issues.md #66).
	α Catalog::Syntax()Ι->const DB::Syntax&{
		return _dataSource ? _dataSource->Syntax() : Cluster->Syntax();
	}
	α Catalog::DS()Ε->sp<IDataSource>{
		if( !_dataSource ){
			auto cluster = Cluster->DataSource;
			let atCluster = !cluster->Syntax().HasCatalogs() || Name.empty() || cluster->CatalogName()==Name;
#ifndef PROD
			//A recreating run's first connection to its catalog, a schema's name, comes before the recreate.
			if( !atCluster && Settings::FindBool("/testing/recreateDB").value_or(false) )
				CatalogDdl::NonProd::Create( *cluster, Name );
#endif
			_dataSource = atCluster ? cluster : cluster->AtCatalog( Name );
		}
		return _dataSource;
	}
	α Catalog::FindAppSchema( str name )ι->sp<AppSchema>{
		sp<AppSchema> pSchema;
		for( let& dbSchema : Schemas ){
			if( pSchema = dbSchema->FindAppSchema(name); pSchema )
				break;
		}
		return pSchema;
	}
}