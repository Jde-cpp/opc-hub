#pragma once
#include <jde/app/log/LogFilter.h>
#include <jde/app/proto/Log.pb.h>

namespace Jde::App{
	//ArchiveQuery, below, is a logs query's result read out of the daily file and the day archives, both files of
	//FileEntry records (Log.proto).
	//The on-disk layout - <root>/<year>/<month>/<day>/archive.binpb, one file per local day - and its inverse: every day that has one, plain or zipped.
	α ArchiveDayFile( const fs::path& root, std::chrono::year_month_day ymd )ι->fs::path;
	//The archive gzipped, beside it and in its place once the day is past /logging/proto/zip.  Where a crash left both, the
	//plain one is the day's.
	α ZippedArchive( const fs::path& archive )ι->fs::path;
	α ArchiveDayFiles( const fs::path& root )ε->flat_map<std::chrono::year_month_day, fs::path>;
	//A logs query's time bounds, from Start up to End, which every one of its filter's `time` criteria holds to:  what it reads
	//for.  A criterion whose literal is no time sets none, since the filter compares that as text.
	struct Bounds final{ optional<TimePoint> Start; optional<TimePoint> End; };
	α TimeBounds( const QL::Filter& filter )ε->Bounds;

	//The four kinds of string a log entry names by md5, which the query's string table keeps apart.
	enum class EStringKind : uint8{ Template, File, Function, Arg };
	constexpr std::array<EStringKind,4> StringKinds{ EStringKind::Template, EStringKind::File, EStringKind::Function, EStringKind::Arg };
	//Every (kind, id bytes) an entry names:  its template, file, function and each argument.
	Ξ ForEachStringId( const Log::Proto::LogEntryFile& e, auto&& f )->void{
		f( EStringKind::Template, e.template_id() );
		if( e.file_id().size() )//none when the entry was stored without its source (/logging/proto/file, /function).
			f( EStringKind::File, e.file_id() );
		if( e.function_id().size() )
			f( EStringKind::Function, e.function_id() );
		for( const auto& arg : e.args() | filter(&Log::Proto::Arg::has_string_id) )
			f( EStringKind::Arg, arg.string_id() );
	}
	//The strings of each kind, by id.  std::map, not flat_map:  the Arg table grows with every distinct value logged, and a
	//sorted vector's insert is linear.
	struct StringTable{
		α Add( EStringKind kind, uuid id, const string& value )ι->void{ _maps[(uint8)kind].try_emplace( id, value ); }//copies only when it inserts.
		α Find( EStringKind kind, sv idBytes )Ι->str;
		α operator[]( EStringKind kind )Ι->const std::map<uuid,string>&{ return _maps[(uint8)kind]; }
	private:
		std::array<std::map<uuid,string>,4> _maps;
	};

	struct ArchiveQuery{
		ArchiveQuery()ι=default;
		ArchiveQuery( ArchiveQuery&& x )ι=default;
		explicit ArchiveQuery( flat_set<ProgInstPK> hidden )ι:_hidden{ move(hidden) }{}
		ArchiveQuery( const LogFilter& filter, vector<Log::Proto::FileEntry>&& entries, flat_set<ProgInstPK> hidden={} )ε;
		α operator=( ArchiveQuery&& x )ι->ArchiveQuery& = default;
		//The daily file's records, or an archive's:  every string first, then each entry the filter keeps.  One that an earlier
		//Append took is left out:  an archive has an entry of today's log when a round moved it since that was read, or archived
		//its day and then failed.
		α Append( const LogFilter& filter, vector<Log::Proto::FileEntry>&& entries )ε->void;
		α ToJson( const QL::TableQL& ql )Ι->jobject;
		//Once a file is in, lets go of what can't be on the page:  each entry past its last, and the strings none that stays names.
		//An entry it drops can come again, from an archive, and ranks past the page again.
		α Trim( const QL::Input& input )ι->void;
		//Whether the page is settled with only unread's times, both set, still to read:  an order by time, which is no order's,
		//puts all of it before them.
		α IsComplete( const QL::Input& input, const Bounds& unread )Ι->bool;
		α EntrySize()Ι->uint;
		//The first `most` in order, each tie in time's and then arrival's.  Entries' own, so good until that changes.
		α Sort( const vector<std::pair<string,bool>>& orderBy, uint most=std::numeric_limits<uint>::max() )Ι->vector<const Log::Proto::LogEntryFile*>;
		std::map<TimePoint,vector<Log::Proto::LogEntryFile>> Entries;
		StringTable Strings;
	private:
		struct Line;//an entry as the filter reads it.
		α Visible( const Log::Proto::LogEntryFile& entry )Ι->bool{ return !entry.app_pk() || !_hidden.contains( (ProgInstPK)entry.app_instance_pk() ); }
		α Message( const Log::Proto::LogEntryFile& entry )Ι->string;
		α ArgText( const Log::Proto::Arg& arg )Ι->string;//as the entry rendered it.
		α Args( const Log::Proto::LogEntryFile& entry )Ι->vector<string>;
		α ToEntry( const QL::TableQL& table, const Log::Proto::LogEntryFile& entry, optional<flat_map<uuid,string>>& strings )Ι->jobject;
		flat_set<ProgInstPK> _hidden;//instances whose forwarded lines the reader may not see - the AppServer's merged history only.
	};
}