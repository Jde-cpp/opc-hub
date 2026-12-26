#include <jde/ql/types/Introspection.h>
#include <jde/fwk/exceptions/refuse.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/db/meta/DBSchema.h>
#include <jde/ql/ql.h>
#include <jde/ql/ops/MutationAwait.h>
#include "JsonColumn.h"
#include "../qlInternal.h"

#define let const auto

namespace Jde{
	constexpr ELogTags _tags{ ELogTags::QL };
	using namespace Json;
	QL::Introspection _introspection;
	α QL::AddIntrospection( Introspection&& x )ι->void{ _introspection += move(x); }
	α QL::FindIntrospection( sv typeName )ι->const QL::Object*{ return _introspection.Find( typeName ); }
	α QL::Declare( ERootType root, sv name, sv type, sv description, std::initializer_list<ArgSpec> args )ε->void{
		vector<InputValue> inputs;
		for( let& arg : args )
			inputs.emplace_back( string{arg.Name}, Type::Parse(arg.Type), string{arg.Description} );
		Introspection x;
		x.Roots[underlying(root)].emplace_back( string{name}, Type::Parse(type), move(inputs), string{description} );
		_introspection += move( x );
	}

namespace QL{
	constexpr array<sv,8> FieldKindStrings = { "SCALAR", "OBJECT", "INTERFACE", "UNION", "ENUM", "INPUT_OBJECT", "LIST", "NON_NULL" };
	α ToFieldKind( sv x ){ return ToEnum<EFieldKind>( FieldKindStrings, x ); }
	α ToString( EFieldKind x ){ return FromEnum<EFieldKind>( FieldKindStrings, x ); }

	Type::Type( const jobject& j )ε:
		Name{ FindDefaultSV(j, "name") },
		Kind{ FindEnum<EFieldKind>( j,"kind", ToFieldKind ).value_or( EFieldKind::Scalar ) },
		IsNullable{ Kind!=EFieldKind::NonNull }{
		if( !IsNullable ){
			const jobject& type = AsObject( j, "ofType" );
			Name = AsString( type, "name" );
			Kind = FindEnum<EFieldKind>( type, "kind", ToFieldKind ).value_or( EFieldKind::Scalar );
			if( type.contains("ofType") )
				OfTypePtr = mu<Type>( AsObject(type, "ofType") );
		}
		else if( j.contains("ofType") )
			OfTypePtr = mu<Type>( AsObject(j, "ofType") );
	}
	α Type::ToJson( const TableQL& query, bool ignoreNull )Ε->jobject{
		jobject jType;
		bool isNullType = ignoreNull || IsNullable;
		if( auto pColumn = query.FindColumn("name"); pColumn ){
			if( isNullType && Name.size() )
				jType["name"] = Name;
			else
				jType["name"] = nullptr;
		}
		if( auto pColumn = query.FindColumn("kind"); pColumn )
			jType["kind"] = ToString( isNullType ? Kind : EFieldKind::NonNull );
		auto pOfType = !IsNullable && !ignoreNull ? this : OfTypePtr.get();
		if( auto pTable = pOfType ? query.FindTable("ofType") : nullptr; pTable )
			jType["ofType"] = pOfType->ToJson( *pTable, pOfType==this );
		return jType;
	}

	α Type::List( Type&& of )ι->Type{
		Type y{ {}, EFieldKind::List };
		y.OfTypePtr = mu<Type>( move(of) );
		return y;
	}
	α Type::Parse( sv text )ε->Type{
		constexpr array<sv,9> scalars{ "Boolean", "Char", "DateTime", "Float", "ID", "Int", "Json", "String", "UInt" };
		let nullable = !text.ends_with( '!' );
		if( !nullable )
			text.remove_suffix( 1 );
		THROW_IF( text.empty(), "A type has no name." );
		if( text.front()!='[' )
			return Type{ string{text}, std::ranges::find(scalars, text)==scalars.end() ? EFieldKind::Object : EFieldKind::Scalar, nullable };
		THROW_IF( text.back()!=']' || !nullable, "'{}':  a list ends at its ']', and is never non-null - Type has no way to say so.", text );
		return List( Parse(text.substr(1, text.size()-2)) );
	}

	InputValue::InputValue( const jobject& j )ε:
		Name{ AsSV(j, "name") },
		ArgType{ AsObject(j, "type") },
		Description{ FindDefaultSV(j, "description") }
	{}

	α InputValue::ToJson( const TableQL& query )Ε->jobject{
		jobject y;
		if( query.FindColumn("name") )
			y["name"] = Name;
		if( query.FindColumn("description") )
			y["description"] = Description.size() ? jvalue{Description} : jvalue{};
		if( query.FindColumn("defaultValue") )
			y["defaultValue"] = nullptr;
		if( let type = query.FindTable("type"); type )
			y["type"] = ArgType.ToJson( *type, false );
		return y;
	}

	Field::Field( const jobject& j )ε:
		Name{ AsSV(j, "name") },
		FieldType{ AsObject(j, "type") },
		Description{ FindDefaultSV(j, "description") },
		Extend{ FindBool(j, "extend").value_or(false) }{
		for( let& arg : FindDefaultArray(j, "args") )
			Args.emplace_back( AsObject(arg) );
	}

	α Field::ToJson( const TableQL& query )Ε->jobject{
		jobject jField;
		if( auto pColumn = query.FindColumn("name"); pColumn )
			jField["name"] = Name;
		if( auto pTable = query.FindTable("type"); pTable )
			jField["type"] = FieldType.ToJson( *pTable, false );
		if( query.FindColumn("description") )
			jField["description"] = Description.size() ? jvalue{Description} : jvalue{};
		if( let argTable = query.FindTable("args"); argTable ){
			jarray args;
			for( let& arg : Args )
				args.push_back( arg.ToJson(*argTable) );
			jField["args"] = move( args );
		}
		return jField;
	}

	EnumValue::EnumValue( const jobject& j )ε:
		Id{ FindNumber<_int>(j, "id") },
		Name{ AsSV(j, "name") },
		Description{ FindDefaultSV(j, "description") },
		IsDeprecated{ FindBool(j, "isDeprecated").value_or(false) },
		DeprecationReason{ FindDefaultSV(j, "deprecationReason") }
	{}

	α EnumValue::ToJson( const TableQL& query )Ε->jobject{
		jobject y;
		if( query.FindColumn("id") )
			y["id"] = Id ? jvalue{*Id} : jvalue{};
		if( query.FindColumn("name") )
			y["name"] = Name;
		if( query.FindColumn("description") )
			y["description"] = Description.size() ? jvalue{Description} : jvalue{};
		if( query.FindColumn("isDeprecated") )
			y["isDeprecated"] = IsDeprecated;
		if( query.FindColumn("deprecationReason") )
			y["deprecationReason"] = DeprecationReason.size() ? jvalue{DeprecationReason} : jvalue{};
		return y;
	}


	Object::Object( sv name, const jobject& j )ε:
		Name{ name },
		Description{ FindDefaultSV(j, "description") },
		Extend{ FindBool(j, "extend").value_or(false) }{
		for( let& field : FindDefaultArray(j, "fields") )
			Fields.emplace_back( AsObject(field) );
		for( let& enumValue : FindDefaultArray(j, "enumValues") )
			EnumValues.emplace_back( AsObject(enumValue) );
	}

	α Object::ToJson( const TableQL& query )Ε->jobject{
		jobject jTable;
		jTable["name"] = Name;
		auto add = [&]( sv key, let& vec ){
			jarray array;
			for( let& item : vec )
				array.push_back( item.ToJson(query) );
			jTable[key] = array;
		};
		if( query.JsonName=="fields" )
			add( query.JsonName, Fields );
		else if( query.JsonName=="enumValues" )
			add( query.JsonName, EnumValues );
		return jTable;
	}

	Ω addRootField( vector<Field>& root, Field&& field )ι->void{
		if( std::ranges::none_of(root, [&](let& x){ return x.Name==field.Name; }) )
			root.push_back( move(field) );
	}
	Introspection::Introspection( const jobject&& j )ε{
		for( let& [name, value]  : j ){
			if( let root = std::ranges::find(RootTypeNames, sv{name}); root!=RootTypeNames.end() ){
				for( let& field : FindDefaultArray(AsObject(value), "fields") )
					addRootField( Roots[root-RootTypeNames.begin()], Field{AsObject(field)} );
			}
			else
				Objects.emplace_back( name, AsObject(value) );
		}
	}

	α Introspection::Find( sv name )Ι->const Object*{
		auto y = find_if( Objects, [name](let& Value){ return Value.Name==name; } );
		return y==Objects.end() ? nullptr : &*y;
	}
	α Introspection::operator+=( Introspection&& x )ι->void{
		for( auto&& o : x.Objects )
			Objects.emplace_back( move(o) );
		for( uint i=0; i<Roots.size(); ++i ){
			for( auto&& field : x.Roots[i] )
				addRootField( Roots[i], move(field) );
		}
	}


	using namespace DB::Names;
	Ω introspectFields( const DB::Table& mainTable, const TableQL& fieldTable )ε->jobject{
		jarray fields;
		let haveName = fieldTable.FindColumn( "name" )!=nullptr;
		let haveDescription = fieldTable.FindColumn( "description" )!=nullptr;
		let typeTable = fieldTable.FindTable( "type" );
		let ofTypeTable = typeTable ? typeTable->FindTable( "ofType" ) : nullptr;
		jobject jTable;
		jTable["name"] = mainTable.JsonName();

		auto addField = [&]( sv name, sv typeName, EFieldKind typeKind, sv ofTypeName, optional<EFieldKind> ofTypeKind, sv description ){
			jobject field;
			if( haveName )
				field["name"] = name;
			if( haveDescription ) //#321: the column's meta comment.
				field["description"] = description.size() ? jvalue{description} : jvalue{};
			if( typeTable ){
				jobject type;
				auto setField = []( const TableQL& t, jobject& j, str key, sv x ){ if( t.FindColumn(key) ){ if(x.size()) j[key]=x; else j[key]=nullptr; } };
				auto setKind = []( const TableQL& t, jobject& j, optional<EFieldKind> pKind ){
					if( t.FindColumn("kind") ){
						if( pKind )
							j["kind"] = ToString( *pKind );
						else
							j["kind"] = nullptr;
					}
				};
				setField( *typeTable, type, "name", typeName );
				setKind( *typeTable, type, typeKind );
				if( ofTypeTable && (ofTypeName.size() || ofTypeKind) ){
					jobject ofType;
					setField( *ofTypeTable, ofType, "name", ofTypeName );
					setKind( *ofTypeTable, ofType, ofTypeKind );
					type["ofType"] = ofType;
				}
				field["type"] = type;
			}
			fields.push_back( field );
		};
		function<void(const DB::Table&, bool, string)> addColumns = [&addColumns,&addField,&mainTable]( const DB::Table& dbTable, bool isMap, string prefix={} ){
			for( let& c : dbTable.Columns ){
				let& column = *c;
				string fieldName;
				string qlTypeName;
				auto rootType{ EFieldKind::Scalar };
				if( !column.PKTable ){
					if( prefix.size() && column.SKIndex )//use NID see RolePermission's permissions
						continue;
					fieldName = column.IsPK() ? "id" : ToJson( column.Name );
					//#40: QLType throws for every type graphql has no spelling for, and that took the whole __type document with it -
					//`__type(name:"NodeId"){fields{}}` answered "Query failed." for a Guid column.  A column that can not be named in the
					//schema is left out of it, which is what the VarBinary case here (users.password) already did by hand and what
					//QuerySchema does since #31.  A Guid is a String now (hist_groups.guid):  DB::Value parses its text, so the field
					//advertises a filter the rest of the stack takes.
					try{ qlTypeName = ColumnQL::QLType( column ); }
					catch( const Exception& ){ continue; }
				}
				else{
					auto childColumn = dbTable.Map ? dbTable.Map->Child : nullptr;
					if( !isMap || column.PKTable->IsFlags || (childColumn && childColumn->Name==column.Name)  ){ //
						if( find_if(dbTable.Columns, [&column](let& c){return c->QLAppend==column.Name;})!=dbTable.Columns.end() )
							continue;
						if( mainTable.Extends && mainTable.Extends->GetPK()->Name==column.Name ){//extension table
							addColumns( *column.PKTable, false, prefix );
							continue;
						}
						qlTypeName = column.PKTable->JsonName();
						if( column.IsPK() ){ //roles
							fieldName = "id";
							qlTypeName = "ID";
						}else if( column.PKTable->IsFlags ){
							fieldName = ToPlural( ToJson(column.Name) );
							rootType = EFieldKind::List;
						}
						else if( childColumn ){
							fieldName = ToPlural( ToJson(Str::Replace(column.Name, "_id", "")) );
							rootType = EFieldKind::List;
						}
						else{
							fieldName = ToJson( qlTypeName );
							rootType = column.PKTable->IsEnum() ? EFieldKind::Enum : EFieldKind::Object;
						}
					}
					else{ //isMap
						//if( !typeName.starts_with(pPKTable->JsonName()) )//typeName==RolePermission, don't want role columns, just permissions.
						addColumns( *column.PKTable, false, column.PKTable->JsonName() );
						continue;
					}
				}

				auto pChildColumn = dbTable.Map ? dbTable.Map->Child : nullptr;
				let isNullable = pChildColumn || column.IsNullable;
				let typeName2 = isNullable ? qlTypeName : "";
				let typeKind = isNullable ? rootType : EFieldKind::NonNull;
				let ofTypeName = isNullable ? "" : qlTypeName;
				let ofTypeKind = isNullable ? optional<EFieldKind>{} : rootType;

				addField( fieldName, typeName2, typeKind, ofTypeName, ofTypeKind, column.Comment );
			}
		};
		addColumns( mainTable, mainTable.Map.has_value(), {} );
		for( let& [name,pTable] : mainTable.Schema->Tables ){
			auto addMapField = [addField,pTable,&mainTable]( let& c1Name, let& c2Name ){//a map table whose c1 points here contributes a list field of the other side.
				if( let pColumn1=pTable->FindColumn(c1Name), pColumn2=pTable->FindColumn(c2Name) ; pColumn1 && pColumn2 /*&& pColumn->PKTable==n*/ ){
					if( pColumn1->PKTable->Name==mainTable.Name ){
						let pTable2 = pColumn2->PKTable;
						let jsonType = pTable->Columns.size()==2 ? pTable2->JsonName() : pTable->JsonName();
						addField( ToPlural( ToJson(jsonType) ), {}, EFieldKind::List, jsonType, EFieldKind::Object, {} );
					}
				}
			};
			let child = pTable->Map ? pTable->Map->Child : nullptr;
			let parent = pTable->Map ? pTable->Map->Parent : nullptr;
			if( child && parent ){
				addMapField( child->Name, parent->Name );
				addMapField( parent->Name, child->Name );
			}
		}
		jTable["fields"] = fields;
		return jTable;
	}

	α introspectEnum( const sp<DB::Table> baseTable, const TableQL& fieldTable)ε->jobject{
		THROW_IF( !baseTable, "Base table is null" );
		auto dbTable = baseTable->QLView ? baseTable->QLView : baseTable;
		DB::SelectClause select;
		for_each( fieldTable.Columns, [&select, &dbTable](let& x){
			if( let c = x.JsonName=="id" ? dbTable->GetPK() : x.JsonName=="name" ? dbTable->FindColumn( x.JsonName ) : nullptr; c )
				select.TryAdd( {c} );
		});
		DB::Statement statement{
			select,
			{ {dbTable} },
			{},
			dbTable->GetPK()->Name
		};
		jarray fields;
		dbTable->Schema->DS()->Select( statement.Move(), [&]( DB::Row&& row ){
			jobject j;
			for( uint i=0; i<select.Columns.size(); ++i ){
				auto& c = *get<DB::AliasCol>(select.Columns[i]).Column;
				if( c.IsPK() )
					j["id"] = row.Get<uint>( i );
				else
					j[c.Name] = row.TakeString(i);
			}
			fields.push_back( j );
		} );
		jobject jTable;
		jTable["enumValues"] = fields;
		return jTable;
	}
}
	α QL::QueryType( const TableQL& typeTable, UserPK executer, SL sl )ε->jobject{
		let& typeName = typeTable.As<jstring>( "name" ); //variable-aware: raw Args holds the '\b$var' marker when the caller binds name via $variables, which made Find miss the config types.
		auto dbTable = typeTable.DBTable(); //null for a config-only type (Parser uses FindView when the name is pre-defined) - then preDefined answers everything.
		let preDefined = _introspection.Find( typeName );
		let extend = preDefined && preDefined->Extend && dbTable; //the DB fields first, then the config's extra ones; without a table there is nothing to extend, so the config replaces.
		jobject y;
		for( let& qlTable : typeTable.Tables ){
			if( preDefined && !extend )
				y = preDefined->ToJson( qlTable );
			else if( qlTable.JsonName=="fields" ){
				REFUSE_IF( !dbTable, "__type '{}' has no table and no introspection entry.", typeName );
				y = introspectFields( *dbTable, qlTable );
				if( extend ){
					auto& fields = y["fields"].as_array();
					for( let& field : preDefined->Fields )
						fields.push_back( field.ToJson(qlTable) );
				}
			}
			else if( qlTable.JsonName=="enumValues" ){
				if( typeName=="logTags" ){
					jarray enumValues;
					bool haveId=qlTable.FindColumn("id"), haveName=qlTable.FindColumn("name"), haveDescription=qlTable.FindColumn("description");
					for( let& [name, id] : Logging::Tags() ){
						jobject j;
						if( haveId )
							j["id"] = std::to_string(id);
						if( haveName )
							j["name"] = name;
						if( haveDescription )
							j["description"] = nullptr;
						enumValues.push_back( j );
					}
					y["enumValues"] = enumValues;
				}
				else{
					REFUSE_IF( !dbTable, "__type '{}' has no table and no introspection entry.", typeName );
					if( !dbTable->IsEnum() )//not a lookup table:  its rows are a read, authorized as one - through the view a select would use.
						(dbTable->QLView ? dbTable->QLView : dbTable)->Authorize( Access::ERights::Read, executer, sl );
					y = introspectEnum( dbTable, qlTable );
				}
			}
			else
				REFUSE( "__type data for '{}' not supported", qlTable.JsonName );
		}
		if( typeTable.FindColumn("description") ){ //#321: the table's meta comment, or a config type's own.
			let description = preDefined && !extend ? preDefined->Description : dbTable ? dbTable->Comment : string{};
			y["description"] = description.size() ? jvalue{description} : jvalue{};
		}
		return y;
	}
namespace QL{
	Ω rootTable( const DB::Table& table )ι->const DB::Table&{ return table.Extends ? rootTable( *table.Extends ) : table; }
	//The verbs the engine has a stock op for and does not refuse for the table as it is shaped (ops/MutationAwait.cpp):  update and
	//purge find a row by its one key (UpdateAwait, PurgeAwait), which a table keyed by several columns has not, delete and restore
	//set `deleted` (UpdateAwait), add and remove are a map's (AddRemoveAwait).  None for a table with a noMutation, nor a start, a
	//stop or an execute:  those, and a verb a custom mutation answers where the engine would refuse, are the config's to declare.
	Ω stockVerbs( const DB::Table& table )ι->vector<EMutationQL>{
		using enum EMutationQL;
		if( table.NoMutation.size() )
			return {};
		let hasKey = rootTable( table ).FindPK()!=nullptr;
		vector<EMutationQL> y{ Create };
		if( hasKey )
			y.push_back( Update );
		if( table.FindColumn("deleted") ){
			y.push_back( Delete );
			y.push_back( Restore );
		}
		if( hasKey )
			y.push_back( Purge );
		if( table.Map ){
			y.push_back( Add );
			y.push_back( Remove );
		}
		return y;
	}
	Ω rowType( const DB::Table& table )ι->Type{ return Type{ table.JsonName(), EFieldKind::Object }; }
	//A column as an argument.  None for a type graphql has no spelling for (users.password is VarBinary):  QLType throws, which
	//killed the whole document (#31), so the column is left out of it.
	//member:  as a mutation sets it (JsonColumn) - a flags column by its names, an enum's key by its name.
	Ω toArg( const sp<DB::Column>& c, string name, bool member=false, bool list=false )ι->optional<InputValue>{
		try{
			auto type = member && c->IsFlags() ? Type::List( Type{c->PKTable->JsonName(), EFieldKind::Enum} )
				: member && c->IsEnum() && name!=ToJson( c->Name ) ? Type{ c->PKTable->JsonName(), EFieldKind::Enum }
				: Type{ ColumnQL::QLType(*c), EFieldKind::Scalar };
			return InputValue{ move(name), list ? Type::List(move(type)) : move(type), c->Comment };
		}
		catch( const Exception& ){
			return nullopt;
		}
	}
	Ω addArg( vector<InputValue>& args, optional<InputValue>&& arg )ι->void{
		if( arg && std::ranges::none_of(args, [&](let& x){ return x.Name==arg->Name; }) )
			args.push_back( move(*arg) );
	}
	//`id`, the row's key as every op reads it:  the pk of the table, of what it extends where it extends one.
	Ω addKey( const DB::Table& table, vector<InputValue>& args )ι->void{
		if( let pk = rootTable(table).FindPK(); pk )
			addArg( args, toArg(pk, "id") );
	}
	//What a create or an update sets, by the member its op reads (JsonColumn):  the table's columns and those of what it
	//extends, less the keys, a map's two columns, which are its add's and remove's, what the meta says the op can't set, and the
	//kind, which the table itself says (InsertAwait's isKind).
	Ω addSettable( const DB::Table& table, bool create, vector<InputValue>& args, const optional<DB::Criteria>& kind={} )ι->void{
		if( table.Extends )
			addSettable( *table.Extends, create, args, table.GetSK0()->Criteria );
		for( let& c : table.Columns ){
			let isMap = table.Map && ( c==table.Map->Parent || c==table.Map->Child );
			let isKey = c->IsPK() || ( c->SKIndex && (!create || table.Extends) );
			let isKind = kind && c->Name==kind->Column->Name;
			if( !isMap && !isKey && !isKind && (create ? c->Insertable : c->Updateable) )
				addArg( args, toArg(c, JsonColumn{c}.MemberName(), true) );
		}
	}
	//What a select, or a subscription, filters by:  the columns of the view it reads, the key as `id`.
	Ω addFilters( const DB::Table& view, vector<InputValue>& args )ι->void{
		for( let& c : view.Columns )
			addArg( args, toArg(c, c->IsPK() ? "id" : ToJson(c->Name)) );
		if( view.Extends )
			addFilters( *view.Extends, args );
	}
	Ω lowerFirst( string name )ι->string{
		if( name.size() )
			name[0] = (char)std::tolower( (unsigned char)name[0] );
		return name;
	}
	Ω scalar( sv name )ι->Type{ return Type{ string{name}, EFieldKind::Scalar }; }
	//The table's type as a request names it, userCreated's and createUser's `user`:  empty where the parser would not read it
	//back as the table (DB::Names), and the table then has no field by it.
	Ω typeName( const DB::Table& table )ι->string{
		auto y = lowerFirst( table.JsonName() );
		return y.size() && ToPlural( FromJson(y) )==table.Name ? y : string{};
	}

	Ω mutationName( EMutationQL verb, const DB::Table& table )ι->string{ return Ƒ( "{}{}", MutationQLNames[underlying(verb)].Verb, table.JsonName() ); }
	Ω mutationFields( const DB::Table& table, vector<Field>& y )ι->void{
		using enum EMutationQL;
		if( typeName(table).empty() )
			return;
		for( let verb : stockVerbs(table) ){
			vector<InputValue> args;
			switch( verb ){
			case Create:
				if( let pk = table.Extends ? nullptr : table.FindPK(); pk && pk->Insertable )//a key the caller names, an enum's:  a sequence's isn't insertable.
					addArg( args, toArg(pk, "id") );
				addSettable( table, true, args );
				break;
			case Update:
				addKey( table, args );
				addSettable( table, false, args );
				break;
			case Delete:
			case Restore:
				addKey( table, args );
				if( let slug = table.FindColumn("slug"); slug )
					addArg( args, toArg(slug, "slug") );
				break;
			case Add:
			case Remove:
				addArg( args, toArg(table.Map->Parent, "id") );
				addArg( args, toArg(table.Map->Parent, ToJson(table.Map->Parent->Name)) );
				addArg( args, toArg(table.Map->Child, ToJson(table.Map->Child->Name), false, true) );//one, or a list of them.
				break;
			default:
				addKey( table, args );
			}
			y.emplace_back( mutationName(verb, table), rowType(table), move(args) );
		}
	}
	//A table by its plural, a list of its rows, and by its singular, one row.  A view a table reads through (qlView) is that
	//table's, and has no field of its own.
	Ω queryFields( const DB::Table& table, vector<Field>& y )ι->void{
		if( table.Owner.lock() || table.NoSelect.size() )//noSelect:  TableQL refuses its generic query, and its own reads are declared.
			return;
		let& view = table.QLView ? *table.QLView : table;
		auto args = [&]( bool isPlural ){
			vector<InputValue> args;
			addFilters( view, args );
			for( let name : {"limit"sv, "offset"sv, "skip"sv} )
				addArg( args, InputValue{string{name}, scalar("UInt")} );
			addArg( args, InputValue{"orderBy", scalar("String")} );
			if( isPlural )//a single row's is refused (SelectAwait's groupStatement).
				addArg( args, InputValue{"groupBy", scalar("String")} );
			return args;
		};
		let plural = ToJson( table.Name );
		if( IsPlural(plural) && ToPlural(FromJson(plural))==table.Name )
			y.emplace_back( plural, Type::List(rowType(table)), args(true), table.Comment );
		if( let singular = typeName(table); singular.size() && singular!=plural )
			y.emplace_back( singular, rowType(table), args(false), table.Comment );
	}
	//<type><Participle>, the participle of each verb the table's mutations have (usings.h), stock or declared:  userCreated, acPurged.
	//Less those whose mutations publish nothing, which the meta's `events` leaves out:  a subscription to one never hears of it.
	Ω subscriptionFields( const DB::Table& table, vector<Field>& y )ι->void{
		let type = typeName( table );
		if( type.empty() || table.NoSelect.size() )//noSelect:  a subscription is a read of the table, refused as its query is (Subscriptions::Listen).
			return;
		let& view = table.QLView ? *table.QLView : table;
		let stock = stockVerbs( table );
		let& declared = _introspection.Roots[underlying(ERootType::Mutation)];
		for( uint i=0; i<MutationQLNames.size(); ++i ){
			let verb = (EMutationQL)i;
			if( let right = StockRights(verb); right!=Access::ERights::None && empty(table.Events & right) )
				continue;
			if( std::ranges::find(stock, verb)==stock.end() && std::ranges::find(declared, mutationName(verb, table), &Field::Name)==declared.end() )
				continue;
			vector<InputValue> args;
			addArg( args, InputValue{"subscriptionId", scalar("UInt"), "The id its notifications carry;  the server's own where none is sent."} );
			addFilters( view, args );
			y.emplace_back( Ƒ("{}{}", type, MutationQLNames[underlying(verb)].Participle), rowType(table), move(args) );
		}
	}

	//A root type, cut to what `query` asks of it:  the tables' fields, then the declared ones (Introspection::Roots).  One of
	//those takes the place of a table's field of its name, a custom mutation's args where they are not the columns, or with
	//`extend` adds its args to that field's, where they are the columns and more.
	Ω rootType( ERootType root, const vector<sp<DB::AppSchema>>& schemas, const TableQL& query )ε->jobject{
		jobject y;
		if( query.FindColumn("name") )
			y["name"] = RootTypeNames[underlying(root)];
		if( query.FindColumn("kind") )
			y["kind"] = ToString( EFieldKind::Object );
		if( query.FindColumn("description") )
			y["description"] = nullptr;
		let fieldTable = query.FindTable( "fields" );
		if( !fieldTable )
			return y;
		vector<Field> stock;
		for( let& schema : schemas ){
			for( let& table : schema->Tables ){
				switch( root ){
				case ERootType::Query: queryFields( *table.second, stock ); break;
				case ERootType::Mutation: mutationFields( *table.second, stock ); break;
				case ERootType::Subscription: subscriptionFields( *table.second, stock ); break;
				}
			}
			if( root==ERootType::Query ){
				for( let& view : schema->Views )
					queryFields( *view.second, stock );
			}
		}
		let& declared = _introspection.Roots[underlying(root)];
		jarray fields;
		flat_set<sv> extended;
		for( auto& field : stock ){
			let own = std::ranges::find_if( declared, [&](let& x){ return x.Name==field.Name; } );
			if( own!=declared.end() && !own->Extend )
				continue;
			auto json = field.ToJson( *fieldTable );
			if( own!=declared.end() ){
				extended.emplace( own->Name );
				if( let args = json.if_contains("args"); args ){
					for( let& arg : Json::AsArray(own->ToJson(*fieldTable), "args") )
						args->as_array().push_back( arg );
				}
				if( own->Description.size() && json.contains("description") )
					json["description"] = own->Description;
			}
			fields.push_back( move(json) );
		}
		for( let& field : declared ){
			if( !extended.contains(field.Name) )
				fields.push_back( field.ToJson(*fieldTable) );
		}
		y["fields"] = move( fields );
		return y;
	}
}
	α QL::QuerySchema( const TableQL& schemaTable, const vector<sp<DB::AppSchema>>& schemas, SL sl )ε->jobject{
		constexpr array<sv,3> names{ "queryType", "mutationType", "subscriptionType" };//indexed by ERootType.
		REFUSE_IF( schemaTable.Tables.empty(), "__schema answers queryType, mutationType and subscriptionType:  name one." );
		jobject y;
		for( let& table : schemaTable.Tables ){
			let root = std::ranges::find( names, sv{table.JsonName} );
			REFUSE_IF( root==names.end(), "__schema answers queryType, mutationType and subscriptionType, not '{}'.", table.JsonName );
			y[table.JsonName] = rootType( (ERootType)(root-names.begin()), schemas, table );
		}
		return y;
	}
}