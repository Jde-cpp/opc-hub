#pragma once
#include <jde/fwk/str.h>
#include <jde/db/Value.h>
#include "../exports.h"

#define Φ ΓDB α
namespace Jde::DB{
	struct Column; struct Join; struct Table;
	enum class EOperator : uint8{Equal,NotEqual,Regex,Glob,In,NotIn,Greater,GreaterOrEqual,Less,LessOrEqual,ElementMatch};
	Φ ToOperator( sv op )ι->EOperator;
	Φ ToString( EOperator op )ι->string;

	//`glob:` is the one pattern language the QL filters speak - sqlite GLOB semantics, matched in-memory by QL::globMatch.
	//Only sqlite takes it verbatim, so the other dialects translate the *pattern* as well as swapping the keyword.
	//Case sensitivity does not survive the trip and cannot: GLOB is case-sensitive, T-SQL LIKE and MySQL REGEXP both
	//follow the column collation (usually case-insensitive).  A pattern may therefore match more rows in SQL than the
	//same pattern matches in the in-memory filter.
	Φ GlobToLike( sv glob )ι->string;  //T-SQL LIKE under `escape '\'`: '*'->'%', '?'->'_', a literal '%'/'_' bracket-escaped, '[!…]'->'[^…]', a class's ']' '\]' and a '\' '\\'.
	Φ GlobToRegex( sv glob )ι->string; //anchored regex, for dialects with REGEXP but no GLOB.

	struct GlobClass{ bool Negate; sv Body; uint Close; };//Close indexes the ']'.
	Φ ParseGlobClass( sv glob, uint open )ι->optional<GlobClass>;

	Φ FindCommonType( sv name )ι->optional<EType>; //case-insensitive; nullopt when the name is not a common one.
	Φ CommonTypeName( EType type )ι->sv;          //empty for the types with no common spelling - the unsigned four, Guid, Blob - which ToString spells itself.

	struct ΓDB Syntax{
		Ω Instance()->const Syntax&;
		virtual ~Syntax()=default;
		α FormatOperator( const Column& col, EOperator op, uint size=1, SRCE )Ε->string;
		Ω IsPatternOperator( EOperator op )ι->bool{ return op==EOperator::Regex || op==EOperator::Glob; }
		β PatternOperator( EOperator op, SRCE )Ε->sv;              //SQL Server: LIKE, but no regex before 2025.
		β PatternParam( EOperator op, str pattern, SRCE )Ε->string;
		β PatternEscape( EOperator op )Ι->sv{ return op==EOperator::Glob ? " escape '\\'" : ""; } //what follows the pattern's '?':  GlobToLike's escape character.  Empty where the operator takes none.
		β BoolLiteral( bool v )Ι->sv{ return v ? "1" : "0"; } //how a bit default is spelled in ddl.
		β BinaryCollation()Ι->sv{ return "Latin1_General_100_BIN2_UTF8"; } //a caseSensitive column's:  case, accents and trailing spaces all count.  _UTF8 keeps a varchar's text UTF-8.  Empty (sqlite):  the default already is.
		//A configured `default:` as this dialect's ddl spells it:  a bool through BoolLiteral, "$now" through NowDefault, a
		//string quoted (QuoteLiteral), a number as is.  Empty for no default - null, or the empty bytes a nullable binary
		//column carries - and a throw for a type ddl has no spelling for.  The create statement and #241's reconciliation
		//of an existing table both spell through here, so what one writes the other recognises.
		α DefaultLiteral( const Value& dflt )Ε->string;
		β QuoteLiteral( sv text )Ι->string; //'text', its quotes doubled - MySQL also doubles its escape character, the backslash.
		β BackslashEscapes()Ι->bool{ return false; } //true (MySQL): a backslash escapes the next character of a quoted string, so `\'` does not close it.
		//#241: the one batch that makes `columnName`'s default `dflt` on an existing table - one, so a change of several
		//statements commits or fails whole.  `constraintName` is the default it has now where the dialect names them
		//(SQL Server), which has to go first; the one added is named DefaultConstraint, so the next change knows what to
		//drop.  sqlite has no in-place form and answers empty:  SqliteServerMeta::SetDefault rewrites the table's stored text instead.
		β SetDefault( sv tableName, sv columnName, const Value& dflt, sv constraintName )Ε->string;
		β DefaultConstraint( sv tableName, sv columnName )Ι->string; //the name SetDefault gives the default it adds - DF_<table>_<column> - where the dialect names them; empty elsewhere.
		//#321: a meta's `comment` in ddl.  CommentClause is what a create statement adds to a column's definition, or after the
		//table's, where the dialect writes it inline (MySQL);  CommentStatement the statement run after the create where it keeps
		//them apart (SQL Server's MS_Description), the table's own with `column` empty.  Each empty where its dialect writes
		//none, and for an empty comment.
		β CommentClause( sv /*comment*/ )Ι->string{ return {}; }
		β CommentStatement( sv schema, sv table, sv column, sv comment )Ι->string;
		β CanAddForeignKeys()Ι->bool{ return true; } //false (sqlite): no 'alter table add constraint' - fks only enforced when inline in create table.
		β CanSetDefaultSchema()Ι->bool{ return false; }
		β CatalogSelect()Ι->sv{ return "select db_name();"; }
		β CreatePrimaryKey( str tableName, str columns )Ι->string{ return Ƒ("CONSTRAINT {}_pk PRIMARY KEY( {} )", tableName, columns); } //columns: comma-separated for composite keys.
		β CreateProcSql()Ι->sv{ return "create or alter procedure"; }
		β DropProcSql( sv /*qualifiedName*/ )Ι->string{ return {}; } //empty: CreateProcSql already replaces.
		β DateTimeSelect( sv columnName )Ι->string{ return string{ columnName }; }
		β QuoteChars()Ι->std::pair<char,char>{ return {'[',']'}; }
		α EscapeDdl( sv sql )Ι->string;
		β GuidType()Ι->sv{ return "uniqueidentifier"; }
		β HasLength( EType type )Ι->bool;
		β HasCatalogs()Ι->bool{ return true; }
		β HasProcs()Ι->bool{ return true; }
		β HasSchemas()Ι->bool{ return true; }
		β HasUnsigned()Ι->bool{ return false; }
		β IdentityColumnSyntax()Ι->sv{ return "identity(1001,1)"; }
		β IdentityIsPrimaryKey()Ι->bool{ return false; } //true (sqlite): the identity syntax is the column's own primary key constraint, so a table keyed by its sequence alone gets no table-level one.
		β IdentitySelect()Ι->sv{ return "@@identity"; }
		β IndexName( sv /*tableName*/, sv indexName )Ι->string{ return string{indexName}; } //per-table index namespace; schema-wide dialects qualify with the table.
		β IsReservedWord( sv /*name*/ )Ι->bool{ return false; } //only words actually used as unprefixed object names - extend the dialect override when a new collision appears.
		β Limit( str syntax, uint limit, uint skip )Ε->string;
		α LimitOffset( str sql, uint limit, uint skip, sv unbounded )Ι->string; //the `limit n offset m` dialects' Limit; `unbounded` is their "every row" limit for a skip with no limit, since OFFSET needs a LIMIT.
		β NeedsIdentityInsert()Ι->bool{ return true; }
		β NowDefault()Ι->sv{ return UtcNow(); }
		β PrefixOut()Ι->bool{ return false; }
		β ProcParameterPrefix()Ι->sv{ return "@"; }
		β ProcStart()Ι->sv{ return "as\n\tset nocount on;\n"; }
		β ProcEnd()Ι->sv{ return {}; }
		β SchemaExistsSql()Ι->sv{ return "SELECT SCHEMA_NAME FROM INFORMATION_SCHEMA.SCHEMATA WHERE SCHEMA_NAME = ?"; }
		β QualifiedName( sv schema, sv name )Ι->string{ return HasSchemas() ? Ƒ("{}.{}", schema, name) : string{name}; } //fully-qualified object name; schemaless dialects use the bare name.
		β SchemaSelect()Ι->sv{ return "select schema_name();"; } //empty (like CatalogSelect): SchemaName falls back to SysSchema without querying.
		β SpecifyIndexCluster()Ι->bool{ return true; }
		β SysSchema()Ι->sv{ return "dbo"; }
		β ToString( EType type )Ι->string;

		β UniqueIndexNames()Ι->bool{ return false; }
		//An insert suffix that turns a primary-key collision into an update of `updateColumns`, so a caller does not have
		//to branch on an UPDATE's row count to decide whether to insert.  That branch is not portable: MySQL reports rows
		//*changed* (a re-save of an identical value counts 0), sqlite and SQL Server report rows *matched*.
		//Empty means the dialect has no such form - SQL Server, where the caller's update-then-insert is correct anyway.
		β UpsertSuffix( const vector<sv>& /*keyColumns*/, const vector<sv>& /*updateColumns*/ )Ι->string{ return {}; }
		Ω SetList( const vector<sv>& columns, sv valuePrefix, sv valueSuffix )ι->string; //`a=<prefix>a<suffix>, b=…` - an upsert's update list, the value being the dialect's spelling of the incoming row's column.
		β UsingClause( const Join& join )Ι->string;
		β UtcNow()Ι->sv{ return "getutcdate()"; }
	};
	//The MySQL dialect lives with its driver, in libs/db/drivers/mysql/src/MySqlSyntax.h - like Sqlite::SqliteSyntax,
	//it is only reached through IDataSource::Syntax(), so Jde.DB never needs the type statically.
}
#undef Φ