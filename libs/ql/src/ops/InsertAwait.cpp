#include "InsertAwait.h"
#include <jde/db/IDataSource.h>
#include <jde/db/generators/Functions.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/db/names.h>
#include <jde/db/meta/Table.h>
#include <jde/ql/ops/MutationAwait.h>
#include "../types/JsonColumn.h"

#define let const auto

namespace Jde::QL{
	using DB::Value;
	constexpr ELogTags _tags{ ELogTags::QL };
	Ω getEnumValue( const DB::Column& c, const JsonColumn& qlCol, const jvalue& v, const EnumMaps& enums )->Value;
	//A create makes its table's row and the one it extends, no other.  An enum's key is a column, and takes `{ id:N }` (JsonColumn::ToValue).
	Ω refuseNested( const DB::Table& table, const jobject& input, SL sl )ε->void{
		let isColumn = [&]( sv key ){
			auto t = &table;
			while( t && std::ranges::none_of(t->Columns, [&](let& c){ return JsonColumn{c}.MemberName()==key; }) )
				t = t->Extends.get();
			return t!=nullptr;
		};
		for( let& [key,value] : input ){
			if( value.is_object() && !isColumn(key) && table.Schema->FindTable(DB::Names::FromJson(DB::Names::ToPlural(key))) )
				throw Exception{ sl, ExceptionArgs{EHttpStatus::BadRequest}, "'{}' can't be nested in a create:  create it first, and send its id.", string{key} };
		}
	}

	InsertAwait::InsertAwait( sp<DB::Table> table, MutationQL m, UserPK executer, bool identityInsert, sp<DB::ITransaction> transaction, SL sl )ι:
		base{ move(table), move(m), executer, move(transaction), sl },
		_identityInsert{ identityInsert }
	{}

	α InsertAwait::await_ready()ι->bool{
		try{
			if( _transaction )//the names are its to read, which takes a co_await:  Execute builds the statements.
				Authorize();
			else{
				Check();
				if( HasNothing() )
					_result = jvalue{};//finished here, and nothing is published.
			}
		}
		catch( Exception& e ){
			Refuse( move(e) );
		}
		return Refused() || _result.has_value();
	}
	α InsertAwait::Authorize()ε->void{ _table->Authorize( StockRights(_mutation.Type), _userPK, _sl ); }
	α InsertAwait::HasNothing()Ι->bool{ return _statements.empty() && !_table->HasCustomInsertProc; }
	//A table's own insert proc can write several rows, and none manages a transaction:  this one covers it, as a purge's (#577).  A
	//generated proc is the one insert.
	α InsertAwait::IsAtomic()Ι->bool{
		return _statements.size()>1 || ( !_identityInsert && _statements.size() && _statements[0].Values.front().first->Table->HasCustomInsertProc );
	}
	α InsertAwait::Check()ε->void{
		Authorize();
		CreateQuery( *_table, _mutation.ExtrapolateVariables() );
	}

	//The enum tables whose names CreateQuery resolves, over the same extension.
	Ω enumTables( const DB::Table& table, const jobject& input, vector<sp<DB::Table>>& y )ι->void{
		for( auto t = &table; t; t = t->Extends.get() ){
			for( let& c : t->Columns ){
				let v = c->IsEnum() ? input.if_contains( JsonColumn{c}.MemberName() ) : nullptr;
				if( v && (v->is_string() || v->is_array()) )
					y.push_back( c->PKTable );
			}
		}
	}

	α InsertAwait::CreateQuery( const DB::Table& table, const jobject& input )ε->void{
		refuseNested( table, input, _sl );
		if( table.Extends )
			AddStatement( *table.Extends, input, table.GetSK0()->Criteria );
		AddStatement( table, input );
	}

	α InsertAwait::AddStatement( const DB::Table& table, const jobject& input, optional<DB::Criteria> criteria )ε->void{
		bool hasArgs{};//a value of the caller's.
		DB::InsertClause statement;
		for( let& c : table.Columns ){
			if( !c->Insertable && (!_identityInsert || !c->IsPK()) ){
				//What the meta says no create sets, a caller naming it is refused:  it was dropped without a word.  A key keeps its own
				//rules - an extension's, sent, is ignored with a warning (#24, below).
				if( let name = JsonColumn{c}.MemberName(); !c->IsPK() && input.contains(name) )
					throw Exception{ _sl, ExceptionArgs{EHttpStatus::BadRequest}, "'{}' can't be set on a create:  {}.{} isn't insertable.", name, table.Name, c->Name };
				continue;
			}
			const JsonColumn qlCol{ c };
			Value value;
			let memberName = qlCol.MemberName();
			//#24: an extension's pk is the parent row's id - it comes from the insert a few lines up, never from the client.
			//Honouring `identityId:N` (or `id:N`) bound the new users row to an existing identity and left the identities row
			//this mutation just created an orphan;  ignored, the key is that row's, which Insert fills in.
			//Every key column, not IsPK's lone one:  `groups` has two, and took a member for any group the caller named.  Its map's
			//child is no id of the extended row's, so it is refused rather than ignored.
			let isExtensionKey = !_identityInsert && c->SKIndex && table.Extends;
			let isKind = criteria && c->Name==criteria->Column->Name;//users' is_group:  which of the tables extending this one made the row.
			if( isKind && input.contains(memberName) )
				throw Exception{ _sl, ExceptionArgs{EHttpStatus::BadRequest}, "'{}' can't be set on a create:  the table created says it.", memberName };
			if( isExtensionKey && table.Map && c==table.Map->Child && input.contains(memberName) )
				throw Exception{ _sl, ExceptionArgs{EHttpStatus::BadRequest}, "'{}' can't be set on a create:  add{} adds it.", memberName, table.JsonName() };
			if( isExtensionKey && (input.if_contains(memberName) || input.if_contains("id")) )
				WARNT( ELogTags::QL, "[{}.{}]ignoring the supplied key - an extension row takes its pk from the row it extends.", table.Name, c->Name );
			if( let jvalue = isExtensionKey ? nullptr : input.if_contains(memberName); jvalue ){// calling a stored proc, so need all columns.
				hasArgs = true;
				value = c->IsEnum() && (jvalue->is_string() || jvalue->is_array())
					? getEnumValue( *c, qlCol, *jvalue, _enums )
					: qlCol.ToValue( *jvalue );
			}
			//#24: still ungated beyond the extension check above - the schema seed inserts its enum rows through this branch
			//(`createRights( name:"None", id:0 )`, which LocalQL::Upsert routes here *without* _identityInsert), so gating it on
			//_identityInsert as the fix note suggests fails startup.  The extension case, which is the one that binds a new row
			//to someone else's identity, is handled by isExtensionKey.
			else if( let id = !isExtensionKey && c->IsPK() ? input.if_contains("id") : nullptr; id )
				value = Value{ c->Type, *id };
			else if( !c->Default && c->Insertable ){ //insertable=not populated by stored proc, may [not] be an extension record.
				THROW_IF( !c->PKTable, "No default for '{}' in '{}'. mutation='{}'", c->Name, table.Name, _mutation.ToString() );
				if( isExtensionKey && c->Name==table.Extends->GetSK0()->Name )
					_extensionKey = c;
				//else null, for the db to refuse.
			}
			else if( isKind )
				value = criteria->Value;
			else
				value = *c->Default;
			statement.Add( c, value.Variant );
		}
		if( !hasArgs )//don't want to insert just identity_id in users table.
			return;
		if( /*table.SequenceColumn() &&*/ !_identityInsert ) //role does not have a seq column, but has a return param.
			statement.Add( table.SequenceColumn(), (uint)0ul );
		_statements.emplace_back( move(statement) );
	}

	α InsertAwait::Insert( DB::ISqlRunner& runner, jarray& y )ε->AnyVoidTask{
		for( uint i=0, extended=0; i<_statements.size(); ++i ){
			auto& statement = _statements[i];
			if( i && _extensionKey )
				statement.SetValue( _extensionKey, DB::Value{extended} );

			uint id{};
			if( _identityInsert )
				statement.IsStoredProc = false;
			auto sql = statement.Move();
			if( statement.IsStoredProc ){
				let result = co_await Any( runner.Query(move(sql), true, _sl) );
				for( let& row : result.Rows ){
					ASSERT( row.Size() );
					id = row.Size() ? row.Get<int32_t>( 0 ) : 0;
				}
				y.push_back( jobject{ {"id", id}, {"rowCount",result.RowsAffected} } );
			}else{
				if( _identityInsert && runner.Syntax().NeedsIdentityInsert() )
					sql.Text = Ƒ("SET IDENTITY_INSERT {0} ON;{1};SET IDENTITY_INSERT {0} OFF;", _table->SqlName(), sql.Text );
				let rowCount = ( co_await Any(runner.Query(move(sql), false, _sl)) ).RowsAffected;
				y.push_back( jobject{ {"rowCount",rowCount} } );
			}
			extended = id;
		}
	}
	//One coroutine, the statements - the row extended, then its own - in one transaction (IsAtomic).  A db failure goes out
	//through ResumeExp, whose dynamic type survives (#28: a duplicate key stays a DBException, and a 409).  A table with rules or
	//a live side of its own wraps this from its IQL's CustomMutation (the gateway's ServerCnnctnMAwait), which is where the hooks
	//that used to run here went.
	α InsertAwait::Execute()ι->TAwait<jvalue>::Task{
		jarray y;
		try{
			if( _transaction ){
				let input = _mutation.ExtrapolateVariables();
				vector<sp<DB::Table>> tables;
				enumTables( *_table, input, tables );
				co_await ReadEnums( move(tables), _transaction, _enums, _sl );
				CreateQuery( *_table, input );
				if( HasNothing() ){
					ResumeSilent( {} );
					co_return;
				}
			}
			co_await Write( *_table->Schema->DS(), IsAtomic(), [&]( DB::ISqlRunner& runner ){ return Insert( runner, y ); } );
			TRACE( "InsertAwait::Execute: {}", serialize(y) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
			co_return;
		}
		Resume( move(y) );
	}
	α getEnumValue( const DB::Column& c, const JsonColumn& qlCol, const jvalue& v, const EnumMaps& enums )->Value{
		Value y;
		let read = enums.find( qlCol.Table().Name );
		let cached = read==enums.end() ? GetEnumValues( qlCol.Table() ) : nullptr;
		let& values = cached ? *cached : read->second;
		if( v.is_string() )
			y = ToEnumKey( values, string{v.get_string()}, qlCol.MemberName() );
		else
			y = Value{ c.Type, ToFlags(values, v.get_array(), qlCol.MemberName()) };
		return y;
	}
}