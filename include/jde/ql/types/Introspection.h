#pragma once
//#include <jde/fwk/io/jobject.h>

namespace Jde::QL{
	struct TableQL;
	enum class EFieldKind : uint8{ Scalar=0, Object=1, Interface=2, Union=3, Enum=4, InputObject=5, List=6, NonNull=7 };
	struct Type final{
		Type( const jobject& j )ε;
		Type( string name, EFieldKind kind, bool nullable=true )ι:Name{ move(name) }, Kind{ kind }, IsNullable{ nullable }{}
		Ω List( Type&& of )ι->Type;
		Ω Parse( sv text )ε->Type;//as graphql spells one:  `UInt!`, `[String]`, `Widget`;  a name that is no scalar is an object's.
		α ToJson( const TableQL& query, bool ignoreNull )Ε->jobject;
		string Name;
		EFieldKind Kind;
		bool IsNullable{true};
		up<Type> OfTypePtr;
	};
	//An argument of a field:  a root type's, since a table's fields take none.
	struct InputValue final{
		InputValue( const jobject& j )ε;
		InputValue( string name, Type type, string description={} )ι:Name{ move(name) }, ArgType{ move(type) }, Description{ move(description) }{}
		α ToJson( const TableQL& query )Ε->jobject;
		string Name;
		Type ArgType;
		string Description;
	};
	struct Field final{
		Field( const jobject& j )ε;
		Field( string name, Type type, vector<InputValue> args, string description={} )ι:Name{ move(name) }, FieldType{ move(type) }, Description{ move(description) }, Args{ move(args) }{}
		α ToJson( const TableQL& query )Ε->jobject;
		string Name;
		Type FieldType;
		string Description;
		vector<InputValue> Args;
		bool Extend{}; //jsonnet `extend: true`, a root's field:  its args are added to those of the table's field of its name, where it would take that field's place.
	};

	struct EnumValue final{
		EnumValue( const jobject& j )ε;
		α ToJson( const TableQL& query )Ε->jobject;

		optional<_int> Id;
		string Name;
		string Description;
		bool IsDeprecated{};
		string DeprecationReason;
	};

	struct Object final{
		Object( sv name, const jobject& j )ε;
		α ToJson( const TableQL& query )Ε->jobject;

		string Name;
		string Description;
		vector<Field> Fields;
		vector<EnumValue> EnumValues;
		bool Extend{}; //jsonnet `extend: true`: Fields are appended to the DB table's introspected fields instead of replacing them (e.g. a live field a custom query grafts onto DB rows).
	};

	//The schema's root types:  what `__schema{ queryType mutationType subscriptionType }` answers.
	enum class ERootType : uint8{ Query=0, Mutation=1, Subscription=2 };
	constexpr array<sv,3> RootTypeNames{ "Query", "Mutation", "Subscription" };
	struct Introspection final{
		Introspection()=default;
		Introspection( const jobject&& j )ε;
		α Find( sv name )Ι->const Object*;
		α operator+=( Introspection&& x )ι->void;

		vector<Object> Objects;
		//A file's `Query`, `Mutation` and `Subscription`:  the fields a custom query or mutation declares, its args with it, which
		//the schema's tables can't say (#429).  Each file adds to the one root, a field named again kept as it first was, and
		//`__schema` answers them after the tables' own, in place of a table's field of the same name.  No `__type` reads them.
		array<vector<Field>,3> Roots;
	};
	//A root's field declared in code, by a library with no config file of its own:  its type and its args' as Type::Parse reads them.
	struct ArgSpec final{ sv Name; sv Type; sv Description{}; };
	α Declare( ERootType root, sv name, sv type, sv description, std::initializer_list<ArgSpec> args={} )ε->void;
}