#include "accessInternal.h"
#include <jde/db/meta/AppSchema.h>

namespace Jde{
	static sp<DB::AppSchema> _schema;
	α Access::GetSchemaPtr()ι->sp<DB::AppSchema>{ ASSERT(_schema); return _schema; }
	α Access::GetSchema()ι->DB::AppSchema&{ return *GetSchemaPtr(); }
	α Access::SetSchema( sp<DB::AppSchema> schema )ι->void{ /*ASSERT(!_schema);*/ _schema = schema; }
	α Access::InstanceSchemaName( str schemaName, str opcServerInstance )ι->string{
		return opcServerInstance.empty() ? schemaName : Ƒ( "{}.{}", schemaName, opcServerInstance );
	}
}