#include "ArchiveAwait.h"
#include <chrono>
#include <filesystem>
#include <absl/container/flat_hash_set.h>
#include <boost/uuid/uuid_io.hpp>
#include <jde/fwk/chrono.h>
#include <jde/fwk/io/durable.h>
#include <jde/fwk/io/FileAwait.h>
#include <jde/fwk/io/protobuf.h>
#include <jde/fwk/io/records/Days.h>
#include <jde/web/Gzip.h>
#include <jde/app/log/ArchiveQuery.h>
#include <jde/app/log/ProtoLog.h>

#define let const auto

namespace Jde::App{
	static constexpr ELogTags _tags{ ELogTags::ExternalLogger };
	using Protobuf::ToGuid;
	using Log::FileEntry;
	using namespace std::chrono;
	namespace{
		//What a round takes of the daily file:  its identity and size, which each archive it writes notes, every string
		//record, and each day's entries, each with its end in the file, so a day whose archive took the file through there
		//already passes over it.  The size is a run's end, so an entry ends at or before it just when its run does.
		struct Snapshot final{
			int64_t Identity{};
			uint Through{};
			std::map<uuid,FileEntry> Strings;
			std::map<year_month_day,vector<std::pair<uint,FileEntry>>> Days;
		};
		//The rewrite's head:  the archive's strings, its Merged, which the new Merged in the prologue replaces, and its Trimmed,
		//which goes, the day's new entries being untrimmed.  The strings stay, each once, and the day's new ones follow them.
		Ω hooks( std::map<uuid,FileEntry>& strings )ι->Log::Rewrite::Hooks{
			return {
				.IsHead=[]( const FileEntry& r ){ return r.has_str() || r.has_merged() || r.has_trimmed(); },
				.FoldHead=[&strings]( vector<FileEntry>& head ){
					vector<FileEntry> folded;
					flat_set<uuid> seen;
					for( auto& r : head ){
						if( r.has_str() && seen.emplace(ToGuid(r.str().id())).second )
							folded.push_back( move(r) );
					}
					for( auto& [id,s] : strings ){
						if( seen.emplace(id).second )
							folded.push_back( s );
					}
					head = move( folded );
				}
			};
		}
		Ω read( sp<IO::OpenFile> file, uint offset, uint size, SL sl )ι->IO::ReadAwait{
			return IO::ReadAwait{ move(file), IO::ReadOptions{.Offset=offset, .Size=size, .Tags=_tags}, sl };
		}
		Ω readHead( sp<IO::OpenFile> file, uint size, SL sl )ι->IO::ReadAwait{ return read( move(file), 0, std::min<uint>(size, Log::ArchiveHeadBytes), sl ); }
		Ω readNext( sp<IO::OpenFile> file, const Log::Reader& reader, SL sl )ι->IO::ReadAwait{ return read( move(file), reader.Wants()->Offset, reader.Wants()->Size, sl ); }
		//An archive is one run, read from its start, before a day's new entries at any one time.
		Ω wholeRun( uint size )ι->Log::Run{ return { .Offset=0, .End=size, .Chain=0, .First=std::numeric_limits<int64_t>::min(), .Last=std::numeric_limits<int64_t>::max() }; }
		//The sweep's throws, at Debug since it says them itself.
		Ω notArchive( const fs::path& path, SL sl )ι->IO::IOException{ return IO::IOException{ sl, path, ELogLevel::Debug, "isn't an archive the record layer wrote" }; }
		Ω checkEnd( const fs::path& path, const Log::Reader& reader, SL sl )ε->void{
			if( let stop = *reader.Stop(); stop!=Log::EStop::End )
				throw IO::IOException{ sl, path, ELogLevel::Debug, "reads {} at byte {}, so it can't be read through", IO::Records::ToString(stop), reader.Offset() };
		}
		Ω lastWrite( const fs::path& path, SL sl )ε->fs::file_time_type{
			std::error_code ec;
			let y = fs::last_write_time( path, ec );
			if( ec )
				throw IO::Failed( path, ec, sl );
			return y;
		}
		//A day's file written anew:  to a temp beside it, a part at a time, which Place renames over it and which is gone otherwise.
		struct Replacement final : noncopyable{
			Replacement( fs::path path )ι:_path{ move(path) }, _temp{ fs::path{_path}.concat(".tmp") }{}
			~Replacement(){ if( !_placed ) IO::RemoveTemp( _temp ); }
			α Write( string&& part, bool last, SL sl )ι->IO::WriteAwait{//the last one is synced, and can be empty.
				let first = !std::exchange( _started, true );
				_ended = last;
				_bytes += part.size();
				return IO::WriteAwait{ _temp, move(part), IO::WriteOptions{.Create=first, .Mode=first ? IO::EWriteMode::Truncate : IO::EWriteMode::Append, .Sync=last, .Tags=_tags}, sl };
			}
			α Place( fs::file_time_type written, SL sl )ε->void{//written:  the last write's time it keeps, which the day ages from.
				std::error_code ec;
				if( fs::last_write_time(_temp, written, ec); ec )
					throw IO::Failed( _temp, ec, sl );
				IO::Replace( _temp, _path, sl );
				_placed = true;
			}
			α Bytes()Ι->uint{ return _bytes; }
			α Temp()Ι->const fs::path&{ return _temp; }
			α Ended()Ι->bool{ return _ended; }//its last part is written.
		private:
			const fs::path _path, _temp;
			uint _bytes{};
			bool _started{}, _ended{}, _placed{};
		};
		//A zipped day's archive inflated into plain, which it leaves unplaced, or unfinished once stopping says so.  Throws, with
		//unreadable set, for one that isn't an archive gzipped whole, which stays as it is.
		Ω inflate( sp<IO::OpenFile> file, Replacement& plain, const std::function<bool()>& stopping, bool& unreadable, SL sl )ι->AnyVoidTask{
			let zipped = file->Path();
			let size = file->Size( sl );
			let refuse = [&]( sv why )ε{
				unreadable = true;
				throw IO::IOException{ sl, zipped, ELogLevel::Debug, "can't be unzipped, as it {}", string{why} };
			};
			Web::Inflater inflater{ sl };
			string part;
			uint offset{};
			for( bool first{true}; !inflater.Ended(); ){
				let more = inflater.Take( IO::Records::PartBytes-part.size() );
				if( !more )
					refuse( "is damaged" );
				part += *more;
				if( more->empty() && !inflater.Ended() ){
					if( stopping() )
						co_return;
					auto bytes = co_await read( file, offset, IO::Records::WindowBytes, sl );
					if( bytes.empty() )
						refuse( "is cut short" );
					offset += bytes.size();
					inflater.Feed( move(bytes) );
				}
				else if( part.size()>=IO::Records::PartBytes || inflater.Ended() ){
					if( std::exchange(first, false) && !Log::HeadOf(part) )
						refuse( "isn't an archive the record layer wrote" );
					co_await plain.Write( std::exchange(part, {}), inflater.Ended(), sl );
				}
			}
			if( offset<size || inflater.Left() )
				refuse( "goes on past its end" );
		}
		//Puts a zipped day's archive back as its plain file, for a round that writes to it.  Nothing for a day that isn't zipped.
		//Throws as inflate does.
		Ω unzip( const fs::path& path, bool& unreadable, SL sl )ι->AnyVoidTask{
			let zipped = ZippedArchive( path );
			auto file = Log::OpenArchive( zipped, sl );
			if( !file )
				co_return;
			let written = lastWrite( zipped, sl );
			Replacement plain{ path };
			co_await inflate( file, plain, []{ return false; }, unreadable, sl );
			file.reset();
			plain.Place( written, sl );
			IO::SyncDirs( path.parent_path(), {}, sl );//the rename, before the removal that counts on it.
			std::error_code ec;
			fs::remove( zipped, ec );//one that stays is passed over for the plain one, and the next zip replaces it.
		}
	}
	α ArchiveAwait::Execute()ι->VoidAwait::Task{
		CoGuard lock;
		try{
			let dailyPath = _log.DailyFile();
			lock = co_await _log._fileLock.Lock();
			//the lock is ours & stays ours; the daily file is read, ProtoLog's buffer is not.
			auto& file = _log._file;
			if( !file.Current() )
				file = co_await Log::DailyOpenAwait{ dailyPath, file };
			if( !file.Refused.empty() )
				throw IO::IOException{ _sl, file.Path, ELogLevel::Error, "{}, so it can't be archived", file.Refused };
			Snapshot snapshot{ .Identity=file.Identity, .Through=file.Size };
			if( file.Runs.size() ){
				vector<uint> ends;
				auto records = co_await Log::RunsReadAwait{ ms<IO::OpenFile>(file.Path, _sl), file.Runs, &ends };
				for( uint i=0; i<records.size(); ++i ){
					auto& r = records[i];
					if( r.has_str() )
						snapshot.Strings.try_emplace( ToGuid(r.str().id()), move(r) );
					else if( r.has_entry() ){
						let day = Chrono::LocalYMD( Protobuf::ToTimePoint(r.entry().time()), _log.TimeZone() );
						snapshot.Days[day].emplace_back( ends[i], move(r) );
					}
					else
						WARN( "Unhandled FileEntry case '{}' - not archived.", underlying(r.value_case()) );
				}
			}
			for( auto& [day,entries] : snapshot.Days ){
				let path = ArchiveDayFile( _log.Root(), day );
				let temp = fs::path{ path }.concat( ".tmp" );
				fs::create_directories( path.parent_path() );
				auto existing = Log::OpenArchive( path, _sl );
				if( !existing ){
					bool unreadable{};
					try{
						co_await unzip( path, unreadable, _sl );
					}
					catch( const Exception& ){
						if( !unreadable )
							throw;
						ERR( "'{}' can't be unzipped:  its {} entries for {} are dropped, and the log won't write to it until it is repaired or removed.", ZippedArchive(path).string(), entries.size(), IO::Records::DayDirectory(day).string() );
						continue;
					}
					existing = Log::OpenArchive( path, _sl );
				}
				optional<Log::ArchiveHead> head;
				vector<Log::Run> runs;
				vector<FileEntry> late;
				std::map<uuid,FileEntry> strings;//the day's new entries'.
				if( existing ){
					let size = existing->Size( _sl );
					head = Log::HeadOf( co_await readHead(existing, size, _sl) );
					if( !head ){//as the historian leaves a file that isn't its own:  with the records for it dropped.
						ERR( "'{}' isn't an archive the record layer wrote:  its {} entries for {} are dropped, and the log won't write to it until it is repaired or removed.", path.string(), entries.size(), IO::Records::DayDirectory(day).string() );
						continue;
					}
					runs = { wholeRun(size) };
					if( head->Merged && head->Merged->daily()==snapshot.Identity )
						std::erase_if( entries, [&]( let& e ){ return e.first<=head->Merged->through(); } );
					if( entries.empty() )
						continue;//a round that failed after this day took them already.
				}
				for( auto& [_,entry] : entries ){
					ForEachStringId( entry.entry(), [&]( EStringKind, const string& idBytes ){
						let id = ToGuid( idBytes );
						if( auto p = snapshot.Strings.find(id); p!=snapshot.Strings.end() )
							strings.try_emplace( id, p->second );
					});
					late.push_back( move(entry) );
				}
				std::ranges::stable_sort( late, {}, []( let& r ){ return *Log::Time( r ); } );
				IO::Proto::FileStart start;
				start.set_ts( Log::Ns(Chrono::DayStart(day, _log.TimeZone())) );
				start.set_generation( (head ? head->Start.generation() : 0)+1 );
				FileEntry merged;
				merged.mutable_merged()->set_daily( snapshot.Identity );
				merged.mutable_merged()->set_through( snapshot.Through );
				Log::Rewrite rewrite{ path, temp, move(existing), move(runs), move(late), start, {move(merged)}, hooks(strings), IO::Records::PartBytes, _sl };
				try{
					for( auto part = rewrite.Next(); part!=IO::Records::EPart::Done; part = rewrite.Next() ){
						if( part==IO::Records::EPart::More ){//the rewrite's merge wants bytes of the archive it merges.
							let w = *rewrite.Wants();
							rewrite.Feed( co_await IO::ReadAwait{rewrite.File(), IO::ReadOptions{.Offset=w.Offset, .Size=w.Size, .Tags=_tags}} );
						}
						else
							co_await rewrite.Write( _sl );
					}
					IO::Replace( temp, path, _sl );//not fs::rename:  MoveFileEx on Windows, refused an archive a reader has open.
				}
				catch( ... ){
					IO::RemoveTemp( temp );//the target still holds the previous archive; a stray temp would only mislead whoever looks at the directory next.
					if( !rewrite.Unreadable() )
						throw;
					ERR( "'{}' can't be read through:  its {} entries for {} are dropped, and the log won't write to it until it is repaired or removed.", path.string(), entries.size(), IO::Records::DayDirectory(day).string() );
				}
			}
			std::error_code ec;
			if( fs::remove(dailyPath, ec); ec )//the archives are written, but the round's postcondition - the daily file is gone - does not hold, so say so.
				throw IO::IOException{ dailyPath, (uint32)ec.value(), Ƒ("Could not remove the archived daily file: {}", ec.message()), _sl };
			file.Removed();
		}
		catch( runtime_error& e ){
			lock.unlock();//the daily file survives a failed round - drop the lock so the next flush & round can proceed.
			ResumeExp( move(e) );
			co_return;
		}
		lock.unlock();//before resuming: Resume() runs the continuation on this stack, which must not inherit the daily file's lock.
		Resume();
	}
	constexpr sv archiveFileName{ "archive.binpb" };
	constexpr std::array<sv,2> dayFileNames{ archiveFileName, "archive.binpb.gz" };
	constexpr std::array<sv,4> archiveFileNames{ archiveFileName, "archive.binpb.gz", "archive.binpb.tmp", "archive.binpb.gz.tmp" };//the temps are Execute's and Replacement's.
}
namespace Jde{
	α App::ArchiveDayFile( const fs::path& root, year_month_day ymd )ι->fs::path{
		return root/IO::Records::DayDirectory( ymd )/archiveFileName;
	}
	α App::ZippedArchive( const fs::path& archive )ι->fs::path{ return fs::path{ archive }.concat( ".gz" ); }
	α App::ArchiveDayFiles( const fs::path& root )ε->flat_map<year_month_day, fs::path>{
		flat_map<year_month_day, fs::path> y;
		for( let day : IO::Records::Days(root, dayFileNames) )
			y.emplace( day, ArchiveDayFile(root, day) );
		return y;
	}
	α App::RemoveArchiveDay( const fs::path& root, year_month_day day, SL sl )ε->optional<uint>{
		return IO::Records::RemoveDay( root, day, archiveFileNames, sl );
	}
	α App::TrimArchive( const fs::path& root, year_month_day day, const Log::TrimAges& ages, const std::function<bool()>& stopping, Trimming& y, SL sl )ι->AnyVoidTask{
		let path = ArchiveDayFile( root, day );
		let mark = Log::TrimMark( ages );
		let zipped = ZippedArchive( path );
		optional<uint> zippedSize;
		optional<Replacement> plain;//a zipped day inflated, read from there and gzipped again:  no change of zip's unzips a day.
		auto file = Log::OpenArchive( path, sl );
		if( !file ){
			auto zip = Log::OpenArchive( zipped, sl );
			if( !zip )
				co_return;
			zippedSize = zip->Size( sl );
			Web::Inflater inflater{ sl };
			inflater.Feed( co_await read(zip, 0, Log::ZippedHeadBytes, sl) );
			let bytes = inflater.Take( Log::ArchiveHeadBytes );
			let head = bytes ? Log::HeadOf( *bytes ) : nullopt;
			if( !head )
				throw notArchive( zipped, sl );
			if( head->Trimmed==mark )//told from its first bytes:  most nights every zipped day is at its levels.
				co_return;
			plain.emplace( path );
			bool unreadable{};
			co_await inflate( zip, *plain, stopping, unreadable, sl );
			if( !plain->Ended() )//stopping said so.
				co_return;
			file = ms<IO::OpenFile>( plain->Temp(), sl );
		}
		let& source = zippedSize ? zipped : path;//what the day's throws name.
		let size = file->Size( sl );
		let head = Log::HeadOf( co_await readHead(file, size, sl) );
		if( !head )
			throw notArchive( source, sl );
		if( head->Trimmed==mark )
			co_return;

		absl::flat_hash_set<uuid,std::hash<uuid>> named;//the strings the entries kept name, which come before any entry.
		uint kept{}, dropped{};
		FileEntry r;
		{
			Log::Reader reader{ wholeRun(size), IO::Records::WindowBytes };
			for( auto next = reader.Next(r); next!=Log::ENext::End; next = reader.Next(r) ){
				if( next==Log::ENext::More ){
					if( stopping() )
						co_return;
					reader.Feed( co_await readNext(file, reader, sl) );
				}
				else if( r.has_entry() ){
					if( Log::Keeps(ages, r.entry()) ){
						++kept;
						ForEachStringId( r.entry(), [&]( EStringKind, const string& id ){ named.insert( ToGuid(id) ); } );
					}
					else
						++dropped;
				}
			}
			checkEnd( source, reader, sl );
		}
		if( !kept ){
			file.reset();//Windows keeps a directory while a file in it is open.
			RemoveArchiveDay( root, day, sl );
			y = { dropped, zippedSize.value_or(size) };
			co_return;
		}

		let written = lastWrite( source, sl );
		string part;
		Log::Appender writer{ part, 0 };//never sealed:  an archive carries no checkpoint.
		auto start = head->Start;
		start.set_generation( start.generation()+1 );
		writer.Start( start );
		if( head->Merged ){
			FileEntry merged;
			*merged.mutable_merged() = *head->Merged;
			writer.Add( move(merged) );
		}
		FileEntry trimmed;
		trimmed.mutable_trimmed()->set_levels( Protobuf::ToBytes(mark) );
		writer.Add( move(trimmed) );

		Replacement archive{ source };
		optional<Web::Deflater> deflater;
		if( zippedSize )
			deflater.emplace( sl );
		{
			Log::Reader reader{ wholeRun(size), IO::Records::WindowBytes };
			for( bool last{}; !last; ){
				let next = reader.Next( r );
				last = next==Log::ENext::End;
				if( next==Log::ENext::More ){
					if( stopping() )
						co_return;
					reader.Feed( co_await readNext(file, reader, sl) );
				}
				else if( last )
					checkEnd( source, reader, sl );
				else if( r.has_entry() ? Log::Keeps(ages, r.entry()) : r.has_str() && named.erase(ToGuid(r.str().id())) )
					writer.Add( move(r) );
				if( last || part.size()>=IO::Records::PartBytes ){
					if( stopping() )
						co_return;
					auto out = deflater ? deflater->Add( std::exchange(part, {}), last ) : std::exchange( part, {} );
					if( out.size() || last )
						co_await archive.Write( move(out), last, sl );
				}
			}
		}
		file.reset();
		archive.Place( written, sl );
		let was = zippedSize.value_or( size );
		y = { dropped, was>archive.Bytes() ? was-archive.Bytes() : 0 };
	}
	α App::ZipArchive( const fs::path& root, year_month_day day, const std::function<bool()>& stopping, optional<uint>& freed, SL sl )ι->AnyVoidTask{
		let path = ArchiveDayFile( root, day );
		auto file = Log::OpenArchive( path, sl );
		if( !file )
			co_return;
		let size = file->Size( sl );
		if( !Log::HeadOf(co_await readHead(file, size, sl)) )
			throw notArchive( path, sl );
		let written = lastWrite( path, sl );
		Replacement zipped{ ZippedArchive(path) };
		Web::Deflater deflater{ sl };
		Log::Reader reader{ wholeRun(size), IO::Records::WindowBytes };//so what is zipped is what reads through.
		FileEntry r;
		string part;
		for( bool last{}; !last; ){
			let next = reader.Next( r );
			if( next==Log::ENext::Record )
				continue;
			last = next==Log::ENext::End;
			if( last ){
				checkEnd( path, reader, sl );
				part += deflater.Add( {}, true );
			}
			else{
				if( stopping() )
					co_return;
				auto bytes = co_await readNext( file, reader, sl );
				part += deflater.Add( bytes, false );
				reader.Feed( move(bytes) );
			}
			if( last || part.size()>=IO::Records::PartBytes ){
				if( stopping() )
					co_return;
				co_await zipped.Write( std::exchange(part, {}), last, sl );
			}
		}
		file.reset();
		zipped.Place( written, sl );
		IO::SyncDirs( path.parent_path(), {}, sl );//the rename, before the removal that counts on it.
		std::error_code ec;
		if( fs::remove(path, ec); ec )
			throw IO::Failed( path, ec, sl );
		freed = size>zipped.Bytes() ? size-zipped.Bytes() : 0;
	}
}