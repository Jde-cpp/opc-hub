#pragma once

namespace Jde::DB{ struct Value; struct Table; }
namespace Jde::QL{
	struct ColumnQL; struct TableQL;
	//The library's cross-file helpers, declared once.  Each used to be re-declared by hand at every caller (ql-refactor B3).

	//ops/SelectAwait.cpp - the id->name map an enum/flags column renders through, EnumCache's own instance.  A miss falls back
	//to SelectEnumSync, which blocks - LoadEnum (ql.h) fills the cache at startup so no request path takes that miss.
	α GetEnumValues( const DB::Table& table, SRCE )ε->sp<const flat_map<uint,string>>;
	//ops/SelectAwait.cpp - #48: the one flags-array parser, shared by the insert and update paths so they cannot drift again.
	α ToFlags( const flat_map<uint,string>& values, const jarray& flags, sv memberName, SRCE )ε->uint;
	//ops/SelectAwait.cpp - a db value as json, rendered through the column's enum/flags/DateTime/Bit type when a column is given.
	α ValueToJson( DB::Value&& dbValue, const ColumnQL* pMember=nullptr )ι->jvalue;
	//types/Introspection.cpp - the __type and __schema documents SelectAwait answers from await_ready.
	α QueryType( const TableQL& typeTable, UserPK executer, SL sl )ε->jobject;
	α QuerySchema( const TableQL& schemaTable )ε->jobject;
	//types/Parser.cpp - a command SetSystemMutations registered.
	α IsSystemMutation( sv command )ι->bool;
	//TableQL.cpp - a guest's generic select (#725):  what its answer holds of a person's, a column whose meta says `personal`, which
	//Apply nulls in each row, a sub-table's by its name.  A filter, groupBy or orderBy on one is refused as it is made, 403.
	struct GuestMask final{
		α Apply( jvalue& answer )Ι->void;
		α Empty()Ι->bool{ return Columns.empty() && Tables.empty(); }
		string Name;
		vector<string> Columns;
		vector<GuestMask> Tables;
	};
	α ToGuestMask( const TableQL& table, SRCE )ε->GuestMask;
}