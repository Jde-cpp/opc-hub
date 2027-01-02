#include <jde/app/log/ArchiveQuery.h>
#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#include <boost/uuid/uuid_io.hpp>
#include <jde/fwk/chrono.h>
#include <jde/fwk/io/protobuf.h>
#include <jde/app/proto/LogProto.h>

#define let const auto

namespace Jde::App{
	using Log::Proto::FileEntry;
	using Log::Proto::LogEntryFile;
	using Protobuf::ToGuid;

	ArchiveQuery::ArchiveQuery( const LogFilter& filter, vector<FileEntry>&& entries, flat_set<ProgInstPK> hidden )ε:
		_hidden{ move(hidden) }{
		Append( filter, move(entries) );
	}

	α ArchiveQuery::EntrySize()Ι->uint{
		uint size{};
		for( auto& [_,entries] : Entries )
			size += ( uint )entries.size();
		return size;
	}

	α ArchiveQuery::IsComplete( const QL::Input& input, const Bounds& unread )Ι->bool{
		let limit = input.Limit();
		let& orderBy = input.OrderByJson();
		if( !limit || (orderBy.size() && orderBy[0].first!="time") )
			return false;
		auto settled = [size=limit+input.Offset()]( auto&& entries, auto&& precedes )->bool{
			uint count{};
			for( let& [time, at] : entries ){
				if( !precedes(time) )
					return false;
				if( (count += at.size())>=size )
					return true;
			}
			return false;
		};
		return orderBy.empty() || orderBy[0].second
			? settled( Entries, [&]( TimePoint time ){ return time<*unread.Start; } )
			: settled( std::views::reverse(Entries), [&]( TimePoint time ){ return time>=*unread.End; } );
	}
	α StringTable::Find( EStringKind kind, sv idBytes )Ι->str{
		let& map = _maps[(uint8)kind];
		let it = map.find( ToGuid(idBytes) );
		return it==map.end() ? Str::Empty() : it->second;
	}
	α ArchiveQuery::ArgText( const Log::Proto::Arg& arg )Ι->string{
		if( auto typed = LogProto::ArgText(arg) )
			return move( *typed );
		return Strings.Find( EStringKind::Arg, arg.string_id() );
	}
	α ArchiveQuery::Args( const LogEntryFile& entry )Ι->vector<string>{
		vector<string> y;
		for( let& arg : entry.args() )
			y.emplace_back( ArgText(arg) );
		return y;
	}
	α ArchiveQuery::Message( const LogEntryFile& entry )Ι->string{
		return Str::TryFormat( Strings.Find(EStringKind::Template, entry.template_id()), Args(entry) );
	}

	struct ArchiveQuery::Line final : LogLine{
		Line( const ArchiveQuery& query, TimePoint time, const LogEntryFile& entry )ι:
			LogLine{ time, (ELogLevel)entry.level(), (ELogTags)entry.tags(), entry.line(), {entry.user_pk()}, (ProgramPK)entry.app_pk(), (ProgInstPK)entry.app_instance_pk() },
			_query{ query }, _entry{ entry }{}
		α TemplateId()Ι->uuid override{ return ToGuid( _entry.template_id() ); }
		α Text()Ι->string override{ return _query.Strings.Find( EStringKind::Template, _entry.template_id() ); }
		α Message()Ι->string override{ return _query.Message( _entry ); }
		α Args()Ι->vector<string> override{ return _query.Args( _entry ); }
		α FileId()Ι->uuid override{ return ToGuid( _entry.file_id() ); }
		α File()Ι->string override{ return _query.Strings.Find( EStringKind::File, _entry.file_id() ); }
		α FunctionId()Ι->uuid override{ return ToGuid( _entry.function_id() ); }
		α Function()Ι->string override{ return _query.Strings.Find( EStringKind::Function, _entry.function_id() ); }
	private:
		const ArchiveQuery& _query;
		const LogEntryFile& _entry;
	};

	α ArchiveQuery::Append( const LogFilter& filter, vector<FileEntry>&& entries )ε->void{
		vector<LogEntryFile> logEntries;
		absl::flat_hash_map<uuid,string,std::hash<uuid>> strings;
		for( auto& fe : entries ){
			if( fe.value_case()==FileEntry::ValueCase::kEntry )
				logEntries.emplace_back( move(*fe.mutable_entry()) );
			else if( fe.value_case()==FileEntry::ValueCase::kStr ){
				let id = ToGuid( fe.str().id() );
				auto& value = *fe.mutable_str()->mutable_value();
				ASSERT_DESC( value.size() || id==EmptyStringMd5, "String with empty value must have empty md5." );
				strings[id] = move( value );
			}
		}
		//Collect in a pass of its own, before any Test: the filter resolves "text", "message" and "args" through these very
		//maps (Line above), so populating them per surviving entry meant the first entry was compared against an
		//empty map - and every one after it, since none ever survived.  Any text/message/args filter silently dropped the
		//whole daily file.
		//Copied, not moved:  an id is its text's md5, so one string can be several kinds - an exception's what() is its own
		//template and its catch's argument.
		for( let& entry : logEntries ){
			ForEachStringId( entry, [&]( EStringKind kind, const string& idBytes ){
				let id = ToGuid( idBytes );
				if( auto p = strings.find(id); p!=strings.end() )
					Strings.Add( kind, id, p->second );
			});
		}
		std::map<TimePoint,vector<LogEntryFile>> kept;
		for( auto& entry : logEntries ){
			let time = Protobuf::ToTimePoint( entry.time() );
			if( Visible(entry) && filter.Test(Line{*this, time, entry}) )
				kept[time].emplace_back( move(entry) );
		}
		Entries.merge( kept );//leaves the times there are entries at already.
		for( auto& [time, entries] : kept ){
			auto& at = Entries[time];
			absl::flat_hash_map<string,uint> taken;//counted, since one Append can hold the same entry twice.
			for( let& entry : at )
				++taken[entry.SerializeAsString()];
			for( auto& entry : entries ){
				if( auto p = taken.find(entry.SerializeAsString()); p!=taken.end() && p->second )
					--p->second;
				else
					at.emplace_back( move(entry) );
			}
		}
	}

	α ArchiveQuery::Trim( const QL::Input& input )ι->void{
		if( let limit = input.Limit(), most = limit+input.Offset(); limit && EntrySize()>most ){
			absl::flat_hash_set<const LogEntryFile*> page;
			for( let entry : Sort(input.OrderByJson(), most) )
				page.emplace( entry );
			std::map<TimePoint,vector<LogEntryFile>> kept;
			for( auto& [time, entries] : Entries ){
				for( auto& entry : entries ){
					if( page.contains(&entry) )
						kept[time].emplace_back( move(entry) );
				}
			}
			Entries = move( kept );
		}
		StringTable strings;
		for( let& [_, entries] : Entries ){
			for( let& entry : entries ){
				ForEachStringId( entry, [&]( EStringKind kind, const string& idBytes ){
					let id = ToGuid( idBytes );
					if( let p = Strings[kind].find(id); p!=Strings[kind].end() )
						strings.Add( kind, id, p->second );
				});
			}
		}
		Strings = move( strings );
	}

	α ArchiveQuery::Sort( const vector<std::pair<string,bool>>& orderBy, uint most )Ι->vector<const LogEntryFile*>{
		struct Row final{ const LogEntryFile* Entry; uint Index; };
		vector<Row> rows;
		rows.reserve( EntrySize() );
		for( let& [_, entries] : Entries ){
			for( let& entry : entries )
				rows.emplace_back( &entry, rows.size() );
		}
		auto precedes = [&]( let& rowA, let& rowB ){
			let& a = *rowA.Entry;
			let& b = *rowB.Entry;
			optional<bool> lessThan;
			for( let& [field,asc] : orderBy ){
				if( field=="time" ){
					let aTime = Protobuf::ToTimePoint( a.time() );
					let bTime = Protobuf::ToTimePoint( b.time() );
					if( aTime != bTime )
						lessThan = aTime<bTime;
				}
				else if( field=="file" ){
					let& aFile = Strings.Find( EStringKind::File, a.file_id() );
					let& bFile = Strings.Find( EStringKind::File, b.file_id() );
					lessThan = aFile==bFile ? nullopt : optional<bool>{ aFile<bFile };
				}
				else if( field=="function" ){
					let& aFunction = Strings.Find( EStringKind::Function, a.function_id() );
					let& bFunction = Strings.Find( EStringKind::Function, b.function_id() );
					lessThan = aFunction==bFunction ? nullopt : optional<bool>{ aFunction<bFunction };
				}
				else if( field=="level" )
					lessThan = a.level()==b.level() ? nullopt : optional<bool>{ a.level()<b.level() };
				else if( field=="line" )
					lessThan = a.line()==b.line() ? nullopt : optional<bool>{ a.line()<b.line() };
				else if( field=="message" ){
					let aMsg = Message( a );
					let bMsg = Message( b );
					lessThan = aMsg==bMsg ? nullopt : optional<bool>{ aMsg<bMsg };
				}
				else if( field=="tags" )
					lessThan = a.tags()==b.tags() ? nullopt : optional<bool>{ a.tags()<b.tags() };
				else if( field=="user" )
					lessThan = a.user_pk()==b.user_pk() ? nullopt : optional<bool>{ a.user_pk()<b.user_pk() };
				if( lessThan )
					return asc ? *lessThan : !*lessThan;
			}
			return rowA.Index<rowB.Index;
		};
		let end = rows.begin()+std::min<uint>( most, rows.size() );
		if( orderBy.size() && (orderBy.size()>1 || orderBy[0]!=std::pair{string{"time"}, true}) )
			std::partial_sort( rows.begin(), end, rows.end(), precedes );
		vector<const LogEntryFile*> y;
		for( let& row : std::ranges::subrange(rows.begin(), end) )
			y.push_back( row.Entry );
		return y;
	}
	α ArchiveQuery::ToEntry( const QL::TableQL& table, const LogEntryFile& entry, optional<flat_map<uuid,string>>& strings )Ι->jobject{
		//An id column's value, recording the string it names when the query also asked for strings.
		auto stringId = [&]( EStringKind kind, sv idBytes )->string{
			let id = ToGuid( idBytes );
			if( strings )
				( *strings )[id] = Strings.Find( kind, idBytes );
			return to_string( id );
		};
		jobject o;
		for( let& col : table.Columns ){
			let& name = col.JsonName;
			if( name=="templateId" )
				o[name] = stringId( EStringKind::Template, entry.template_id() );
			else if( name=="args" ){//as text, a typed one rendered here:  JSON can't carry a 64-bit integer or fmt's double exactly.
				jarray args;
				for( let& arg : entry.args() )
					args.emplace_back( ArgText(arg) );
				o[name] = move( args );
			}
			else if( name=="level" )
				o[name] = Jde::ToString( (ELogLevel)entry.level() );
			else if( name=="tags" ){
				auto tags = ToValue( (ELogTags)entry.tags() );//a lone tag comes back bare, but the grid column is string[] (web LogEntry.ts) - always a list.
				o[name] = tags.is_array() ? move(tags) : jvalue( jarray{move(tags)} );
			}
			else if( name=="line" ){
				if( entry.line() )//none when the entry was stored without its file:  left out, the web's cell is blank, not 0.
					o[name] = entry.line();
			}
			else if( name=="time" )
				o[name] = ToIsoString( Protobuf::ToTimePoint(entry.time()) );//ToIsoString already ends in 'Z'.
			else if( name=="userId" )
				o[name] = entry.user_pk();
			//L3: 0 for an entry the logging process wrote itself - only a forwarded one carries another app's pks.
			else if( name=="appId" )
				o[name] = entry.app_pk();
			else if( name=="appInstanceId" )
				o[name] = entry.app_instance_pk();
			else if( name=="fileId" )
				o[name] = stringId( EStringKind::File, entry.file_id() );
			else if( name=="functionId" )
				o[name] = stringId( EStringKind::Function, entry.function_id() );
		}
		return o;
	}
	//logs( limit: $limit, offset: $offset, orderBy: $orderBy ){ entries{templateId args level tags line time userId appId appInstanceId fileId functionId} strings{id value} }
	α ArchiveQuery::ToJson( const QL::TableQL& ql )Ι->jobject{
		let entries = Sort( ql.OrderByJson(), ql.Limit() ? ql.Offset()+ql.Limit() : std::numeric_limits<uint>::max() );
		jobject o;
		jarray jentries;
		auto strings = ql.FindTable( "strings" ) ? flat_map<uuid,string>{} : optional<flat_map<uuid,string>>{};
		let entriesTable = ql.FindTable( "entries" );
		auto nameTable = [&]( const QL::TableQL& table, EStringKind kind, sv idBytes )->jobject {//file{ id name } / function{ id name }
			jobject jt;
			if( table.FindColumn("name") )
				jt["name"] = Strings.Find( kind, idBytes );
			if( table.FindColumn("id") )
				jt["id"] = to_string( ToGuid(idBytes) );
			return jt;
		};
		for( uint i=ql.Offset(); i<entries.size(); ++i ){
			let& entry = *entries[i];
			jobject jentry = entriesTable ? ToEntry( *entriesTable, entry, strings ) : jobject{};
			for( auto&& table : ql.Tables ){
				if( table.JsonName=="file" )
					jentry[table.JsonName] = nameTable( table, EStringKind::File, entry.file_id() );
				else if( table.JsonName=="function" )
					jentry[table.JsonName] = nameTable( table, EStringKind::Function, entry.function_id() );
				else if( table.JsonName=="user" ){
					jobject jt;
					if( table.FindColumn("id") )
						jt["id"] = entry.user_pk();
					jentry[table.JsonName] = move( jt );
				}
			}
			jentries.push_back( move(jentry) );
		}
		if( entriesTable )
			o["entries"] = move( jentries );
		if( strings ){
			jarray jstrings;
			for( let& [id,value] : *strings ){
				jobject s;
				s["id"] = to_string( id );
				s["value"] = value;
				jstrings.push_back( move(s) );
			}
			o["strings"] = move( jstrings );
		}
		return o;
	}
}
namespace Jde{
	α App::TimeBounds( const QL::Filter& filter )ε->Bounds{
		Bounds y;
		auto narrow = [&y]( optional<TimePoint> start, optional<TimePoint> end ){
			if( start )
				y.Start = std::max( *start, y.Start.value_or(*start) );
			if( end )
				y.End = std::min( *end, y.End.value_or(*end) );
		};
		if( auto time = filter.ColumnFilters.find("time"); time!=filter.ColumnFilters.end() ){
			for( let& crit : time->second ){
				using enum DB::EOperator;
				let& times = crit.Times();
				if( times.empty() || (times.size()>1 && crit.Operator!=In) )//a list suits In alone:  the filter matches nothing by it.
					continue;
				let [first, last] = std::ranges::minmax( times );
				constexpr Duration tick{ 1 };
				switch( crit.Operator ){
				case Equal: case In: narrow( first, last+tick ); break;
				case Greater: case GreaterOrEqual: narrow( first, {} ); break;
				case Less: narrow( {}, last ); break;
				case LessOrEqual: narrow( {}, last+tick ); break;
				default: break;
				}
			}
		}
		return y;
	}
}