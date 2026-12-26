#include "UpdateAwait.h"
#include <jde/fwk/co/AnyAwait.h>
#include <jde/db/IDataSource.h>
#include <jde/db/names.h>
#include <jde/db/generators/Functions.h>
#include <jde/db/generators/UpdateClause.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/db/meta/Column.h>
#include <jde/db/meta/Table.h>
#include <jde/access/IAcl.h>
#include <jde/ql/ops/MutationAwait.h>
#include "../types/JsonColumn.h"
#include "../qlInternal.h"

#define let const auto

namespace Jde::QL{
	using DB::Value;

	//Authorization only - it is an in-memory acl check, so an unauthorized mutation is still refused without suspending.  The
	//clauses are built in Execute() instead: resolving an enum's names needs the enum table, and await_ready can not
	//co_await, which is what forced the old BlockAwait onto whatever thread happened to be running the mutation.
	α UpdateAwait::await_ready()ι->bool{
		try{
			THROW_IF( !_table, "Table not found for mutation '{}'.", _mutation.ToString() );
			_table->Authorize( StockRights(_mutation.Type), _userPK, _sl );
		}
		catch( Exception& e ){
			Refuse( move(e) );
		}
		return Refused();
	}

	//An enum's key is sent by a name, a flags column by a name or a list of them.  Anything else is JsonColumn::ToValue's.
	Ω isNamed( const DB::Column& c, const jvalue& v )ι->bool{ return c.IsEnum() && ( v.is_string() || (c.IsFlags() && v.is_array()) ); }
	//The enum tables whose names this mutation sends, over the same extension chain and the same arg predicate createUpdate uses.
	Ω enumTables( const DB::Table& table, const jobject& input, vector<sp<DB::Table>>& y )ι->void{
		if( table.Extends )
			enumTables( *table.Extends, input, y );
		for( let& c : table.Columns ){
			if( !c->Updateable || c->IsPK() || c->SKIndex || !c->PKTable )//#46: the same predicate createUpdate uses, so the two walks stay in step.
				continue;
			if( let jvalue = input.if_contains(JsonColumn{c}.MemberName()); jvalue && isNamed(*c, *jvalue) )
				y.push_back( c->PKTable );
		}
	}

	//Prefetched by Execute().  The fallback is the old path (cached, but it blocks); it only runs if the two walks ever
	//disagree, so a future divergence costs a stall instead of a failed mutation.
	Ω enumValues( EnumMaps& enums, const DB::Table& enumTable )ε->const flat_map<uint,string>&{
		auto p = enums.find( enumTable.Name );
		if( p==enums.end() ){
			WARNT( ELogTags::QL, "[{}]enum values were not prefetched - falling back to a blocking lookup.", enumTable.Name );
			p = enums.emplace( enumTable.Name, *GetEnumValues(enumTable) ).first;
		}
		return p->second;
	}

	//kind:  the extension's criteria on the row it extends - users and groups share identities, and is_group says whose a row is.
	Ω createUpdate( const DB::Table& table, const jobject& input, EnumMaps& enums, vector<DB::UpdateClause>& updates, const optional<DB::Criteria>& kind={} )ε->DB::Value{
		let pExtendedFromTable = table.Extends;
		DB::Value rowKey = pExtendedFromTable  ? createUpdate(*pExtendedFromTable, input, enums, updates, table.GetSK0()->Criteria) : DB::Value{};

		DB::UpdateClause update;
		if( pExtendedFromTable )
			update.Where.Add( table.SurrogateKeys[0], rowKey );
		else{
			let& args = input;
			if( let id = table.FindPK() ? Json::FindNumber<uint>(args, "id") : optional<uint>{}; id )
				update.Where.Add( table.FindPK(), DB::Value{*id} );
			else if( let name = table.FindColumn("name") ? Json::FindSV(args, "name") : optional<sv>{}; name )
				update.Where.Add( table.FindColumn("name"), DB::Value{string{*name}} );
			else if( let slug = table.FindColumn("slug") ? Json::FindSV(args, "slug") : optional<sv>{}; slug )
				update.Where.Add( table.FindColumn("slug"), DB::Value{string{*slug}} );
			else
				THROW( "Could not get criteria from {}", serialize(args) );
			rowKey = update.Where.Params()[0];
			if( kind )
				update.Where.Add( *kind );
		}

		for( let& c : table.Columns ){
			//#46: a key column is not a settable one.  `updateable` defaults to true and none of common-meta's sequenced pk
			//shapes says otherwise, so `updateResource( id:6, resourceId:5006 )` emitted `set resource_id = 5006` and renumbered
			//the row out from under Authorize's in-memory map;  only sqlite's FKs (created without ON UPDATE CASCADE) stopped
			//the identities case, and then only where a child row happened to exist.
			if( !c->Updateable || c->IsPK() || c->SKIndex ){
				//What the meta says no update sets, a caller naming it is refused:  it was dropped without a word.  A key selects the row.
				if( let name = JsonColumn{c}.MemberName(); !c->Updateable && !c->IsPK() && !c->SKIndex && input.contains(name) )
					throw Exception{ SRCE_CUR, ExceptionArgs{EHttpStatus::BadRequest}, "'{}' can't be updated:  {}.{} isn't updateable.", name, table.Name, c->Name };
				continue;
			}

			const JsonColumn qlColumn{ c };
			let jvalue = input.if_contains( qlColumn.MemberName() );
			if( !jvalue )
				continue;
			if( isNamed(*c, *jvalue) ){
				let& values = enumValues( enums, qlColumn.Table() );
				let names = jvalue->if_array();
				update.Add( c, {names ? ToFlags(values, *names, qlColumn.MemberName()) : ToEnumKey(values, string{jvalue->get_string()}, qlColumn.MemberName())} );
			}
			else
				update.Add( c, qlColumn.ToValue(*jvalue) );
		}
		THROW_IF( update.Where.Empty(), "There is no where clause." );
		if( update.Values.size() ){
			//#45: an extension row is keyed by whatever the parent's where clause was keyed by, and on the name/slug branches that
			//is the literal, not the row - `update access_users set … where access_users.identity_id='bob'` matched nothing and the
			//parent's row count was reported as success.  Resolving the parent pk first would mean a blocking select on the mutation
			//path, so the shape is refused.  Only when this statement has something to set:  `updateGroup( name:…, description:… )`
			//touches parent columns only, so no extension statement is emitted and the natural key is still the right way to say it.
			THROW_IF( pExtendedFromTable && !Json::FindNumber<uint>(input, "id"), "'{}' extends '{}', so setting one of its own columns needs an id - name and slug key the parent, not its extension.", table.Name, pExtendedFromTable->Name );
			updates.push_back( move(update) );
		}
		return rowKey;
	}
	α UpdateAwait::CreateDeleteRestore( const DB::Table& table, const jobject& input )ε->DB::UpdateClause{
		DB::UpdateClause update;
		auto deleted = table.GetColumnPtr( "deleted" );
		let value = _mutation.Type==EMutationQL::Delete ? DB::Value{"$now"} : DB::Value{};
		update.Add( deleted, value );
		auto key = _mutation.GetKey();
		update.Where.Add( key.IsPK() ? deleted->Table->GetPK() : deleted->Table->GetColumnPtr("slug"), DB::Value::FromKey(key) );//deleted=main table, table=possibly extension table.
		if( auto kind = table.Extends ? table.GetSK0()->Criteria : nullopt; kind )//else deleteGroup with a user's id deletes the user (access-refactor B5).
			update.Where.Add( *kind );
		for( let& arg : input ){
			if( arg.key()=="id" || arg.key()=="slug" )
				continue;
			//Each narrows the statement, so one that names no column of the table it updates is refused:  dropped, more rows went than the
			//caller named.  By its json name, `schemaName` - by its sql one it was dropped too.
			let column = deleted->Table->FindColumn( DB::Names::FromJson(arg.key()) );
			THROW_IFX( !column, Exception(_sl, ExceptionArgs{EHttpStatus::BadRequest}, "'{}' can't pick the rows of {}:  {} has no such column.", string{arg.key()}, _mutation.CommandName, deleted->Table->Name) );
			update.Where.Add( column, JsonColumn{column}.ToValue(arg.value()) );
		}
		return update;
	}

	//One coroutine.  The enum prefetch is an AnyVoidTask and the statements ExecuteAwaits - two task types, which is what used to
	//split this into Build → Execute with the clauses parked on members.  Any() wraps the statements, so one frame awaits both, and the
	//clauses are locals.
	α UpdateAwait::Execute()ι->TAwait<jvalue>::Task{
		uint rowCount{};
		try{
			let input = _mutation.ExtrapolateVariables();
			vector<DB::UpdateClause> updates;
			if( _mutation.Type==EMutationQL::Update ){
				vector<sp<DB::Table>> tables; EnumMaps enums;//a name resolves through its enum table - fetched here, where waiting on the db is free, so the clause build never waits on it.
				enumTables( *_table, input, tables );
				co_await ReadEnums( move(tables), _transaction, enums, _sl );
				createUpdate( *_table, input, enums, updates );
				THROW_IF( updates.empty(), "There is nothing to update." );
			}
			else
				updates.push_back( CreateDeleteRestore(*_table, input) );
			co_await Write( *_table->Schema->DS(), false, [&]( DB::ISqlRunner& runner )->AnyVoidTask{//an extension's pair in no transaction but a caller's.
				for( auto& update : updates )
					rowCount += co_await Any( runner.Execute(update.Move()) );
			} );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
			co_return;
		}
		Resume( jvalue{rowCount} );
	}
}