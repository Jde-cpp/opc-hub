#pragma once

namespace Jde::DB{
	struct IDataSource; struct AppSchema;
namespace CatalogDdl{
#ifndef PROD
namespace NonProd{
	α Create( IDataSource& ds, sv catalog )ε->void;//if missing - Drop recreates it, but a schema reaches it first.
	α Drop( const AppSchema& schema )ε->void;
}
#endif
}}