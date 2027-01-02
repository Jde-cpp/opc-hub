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
		//What a round takes of the daily file for a day:  how many entries, where the last ends, so a day whose archive took the
		//file through there already passes over it, their times, which say the runs that hold them, and the ids of the
		//strings they name, each until the day's archive has it.  Ids and counts, so a round holds a window of the file,
		//never its records.
		struct Taking final{
			uint Entries{};
			uint End{};
			int64_t First{ std::numeric_limits<int64_t>::max() };
			int64_t Last{ std::numeric_limits<int64_t>::min() };
			absl::flat_hash_set<uuid,std::hash<uuid>> Named;
		};
		//The daily file as a round found it:  its identity and size, which each archive it writes notes, and its days.  The
		//size is a run's end, so an entry ends at or before it just when its run does.
		struct Snapshot final{
			int64_t Identity{};
			uint Through{};
			std::map<year_month_day,Taking> Days;
		};
		//An entry's local day, as Chrono::LocalYMD has it, from the span of the zone's offset around the last one asked:  the
		//zone's lookup for each entry is most of what a pass would cost.
		struct Calendar final{
			Calendar( const time_zone& tz )ι:_tz{ tz }{}
			α Day( TimePoint t )ι->year_month_day{
				if( t<_from || t>=_to ){
					let info = _tz.get_info( t );
					let day = floor<days>( local_time<Duration>{t.time_since_epoch()+info.offset} );
					let start = sys_seconds{ day.time_since_epoch()-info.offset };
					_day = year_month_day{ day };
					_from = std::max( info.begin, start );
					_to = std::min( info.end, start+days{1} );
				}
				return _day;
			}
		private:
			const time_zone& _tz;
			sys_seconds _from, _to;//the offset holds from one to the other, all of it in _day.
			year_month_day _day{};
		};
		//A pass over the daily file that parses no String, and one that parses nothing else.
		struct NoStrings final : IO::Records::ISkip{
			α Skip( const IO::Records::Raw& raw, IO::Records::State& )ι->bool override{ return raw.Field==FileEntry::kStr; }
		};
		struct OnlyStrings final : IO::Records::ISkip{
			α Skip( const IO::Records::Raw& raw, IO::Records::State& )ι->bool override{ return raw.Field!=FileEntry::kStr; }
		};
		Ω read( sp<IO::OpenFile> file, uint offset, uint size, SL sl )ι->IO::ReadAwait{
			return IO::ReadAwait{ move(file), IO::ReadOptions{.Offset=offset, .Size=size, .Tags=_tags}, sl };
		}
		Ω readHead( sp<IO::OpenFile> file, uint size, SL sl )ι->IO::ReadAwait{ return read( move(file), 0, std::min<uint>(size, Log::ArchiveHeadBytes), sl ); }
		Ω readNext( sp<IO::OpenFile> file, const Log::Reader& reader, SL sl )ι->IO::ReadAwait{ return read( move(file), reader.Wants()->Offset, reader.Wants()->Size, sl ); }
		//A file read from its start as one run:  an archive, which is one, or the daily file through what its scan kept.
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
			α Place( SL sl )ε->void{
				IO::Replace( _temp, _path, sl );//not fs::rename:  MoveFileEx on Windows, refused an archive a reader has open.
				_placed = true;
			}
			α Place( fs::file_time_type written, SL sl )ε->void{//written:  the last write's time it keeps, which the day ages from.
				std::error_code ec;
				if( fs::last_write_time(_temp, written, ec); ec )
					throw IO::Failed( _temp, ec, sl );
				Place( sl );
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

		//The daily file a window at a time, for a merge that asks for a run at a time:  a flush is a run, a few kilobytes,
		//and a day of them as many reads.
		struct Windows final{
			α Holds( Log::Window w )Ι->bool{ return w.Offset>=_base && w.Offset+w.Size<=_base+_bytes.size(); }
			α Set( uint base, string&& bytes )ι->void{ _base = base; _bytes = move( bytes ); }
			α Slice( Log::Window w )Ι->string{ return _bytes.substr( w.Offset-_base, w.Size ); }//short where the file is:  the merge says so.
		private:
			uint _base{};
			string _bytes;
		};
		//A day's entries in the daily file, in time order, past where the day's archive took the file through:  the merge of
		//the runs that hold them, each in time order (Log::DailyFile::Prepare), so memory follows the runs that overlap.
		struct Fresh final : noncopyable{
			Fresh( sp<IO::OpenFile> file, vector<Log::Run> runs, year_month_day day, uint through, const time_zone& tz, SL sl )ι:
				_merge{ move(file), move(runs), {}, sl, &_skip }, _calendar{ tz }, _day{ day }, _through{ through }{}
			//Throws when a run can't be read through:  the file no longer reads as its scan did.
			α Next( FileEntry& r )ε->Log::ENext{
				for( ;; ){
					let next = _merge.Next( r );
					if( next!=Log::ENext::Record || (r.has_entry() && _merge.Where()->End>_through && _calendar.Day(Protobuf::ToTimePoint(r.entry().time()))==_day) )
						return next;
				}
			}
			α Wants()Ι->Log::Window{ return *_merge.Wants(); }
			α Feed( string&& bytes )ι->void{ _merge.Feed( move(bytes) ); }
			α File()Ι->const sp<IO::OpenFile>&{ return _merge.File(); }
		private:
			NoStrings _skip;
			IO::Records::Merge<FileEntry> _merge;
			Calendar _calendar;
			year_month_day _day;
			uint _through;
		};
		//One side of a day's merge:  its next record, and the time that is merged at, which never goes back, so a file comes
		//out in the order it holds whatever that is.  A record with no time is merged at the one before it.
		struct Ahead final{
			α Got()ι->void{
				Has = true;
				At = std::max( At, Log::Time(Record).value_or(At) );
			}
			FileEntry Record;
			bool Has{};
			bool Done{};
			int64_t At{ std::numeric_limits<int64_t>::min() };
		};

		//The round's first pass:  each day the daily file holds entries of, with what the round takes for it.
		Ω scan( const Log::DailyFile& file, const time_zone& tz, Snapshot& y, SL sl )ι->AnyVoidTask{
			auto open = ms<IO::OpenFile>( file.Path, sl );
			NoStrings skip;
			Log::Reader reader{ wholeRun(file.Size), IO::Records::WindowBytes, &skip };
			Calendar calendar{ tz };
			FileEntry r;
			for( auto next = reader.Next(r); next!=Log::ENext::End; next = reader.Next(r) ){
				if( next==Log::ENext::More )
					reader.Feed( co_await readNext(open, reader, sl) );
				else if( r.has_entry() ){
					auto& taking = y.Days[calendar.Day(Protobuf::ToTimePoint(r.entry().time()))];
					let t = Log::Ns( r.entry().time() );
					++taking.Entries;
					taking.End = reader.Offset();
					taking.First = std::min( taking.First, t );
					taking.Last = std::max( taking.Last, t );
					ForEachStringId( r.entry(), [&]( EStringKind, const string& id ){ taking.Named.insert( ToGuid(id) ); } );
				}
				else if( reader.Field()!=Log::StartField && reader.Field()!=Log::CheckpointField )
					WARN( "Unhandled FileEntry case '{}' - not archived.", underlying(r.value_case()) );
			}
			if( let stop = *reader.Stop(); stop!=Log::EStop::End )
				throw IO::IOException{ sl, file.Path, ELogLevel::Error, "reads {} at byte {}, in what its scan kept, so it can't be read through", IO::Records::ToString(stop), reader.Offset() };
		}
		//Writes a day's archive anew:  its head, the strings the archive holds, each once, and those the day's new entries
		//name, then the archive's entries merged in time order with the new ones, each side read a window at a time and the
		//file written a part at a time, so neither is ever held whole.  An archive that isn't the layer's, can't be unzipped
		//or can't be read through stays as it is, the day's entries dropped with an error.  Throws for what fails the round:
		//a daily file that can't be read through, a write that fails.  It takes each of taking's ids as it meets its string.
		Ω archiveDay( const fs::path& root, year_month_day day, Taking& taking, const Snapshot& snapshot, const Log::DailyFile& file, const time_zone& tz, SL sl )ι->AnyVoidTask{
			let path = ArchiveDayFile( root, day );
			let drop = [&]( const fs::path& archive, sv why, uint entries ){
				ERR( "'{}' {}:  its {} entries for {} are dropped, and the log won't write to it until it is repaired or removed.", archive.string(), why, entries, IO::Records::DayDirectory(day).string() );
			};
			fs::create_directories( path.parent_path() );
			auto existing = Log::OpenArchive( path, sl );
			if( !existing ){
				bool unzippable{};
				try{
					co_await unzip( path, unzippable, sl );
				}
				catch( const Exception& ){
					if( !unzippable )
						throw;
				}
				if( unzippable ){
					drop( ZippedArchive(path), "can't be unzipped", taking.Entries );
					co_return;
				}
				existing = Log::OpenArchive( path, sl );
			}
			optional<Log::ArchiveHead> head;
			uint size{}, through{};
			if( existing ){
				size = existing->Size( sl );
				head = Log::HeadOf( co_await readHead(existing, size, sl) );
				if( !head ){//as the historian leaves a file that isn't its own:  with the records for it dropped.
					drop( path, "isn't an archive the record layer wrote", taking.Entries );
					co_return;
				}
				if( head->Merged && head->Merged->daily()==snapshot.Identity )
					through = head->Merged->through();
				if( taking.End<=through )
					co_return;//a round that failed after this day took them already.
			}

			Replacement archive{ path };
			string part;
			Log::Appender writer{ part, 0 };//never sealed:  an archive carries no checkpoint.
			IO::Proto::FileStart start;
			start.set_ts( Log::Ns(Chrono::DayStart(day, tz)) );
			start.set_generation( (head ? head->Start.generation() : 0)+1 );
			writer.Start( start );
			FileEntry merged;
			merged.mutable_merged()->set_daily( snapshot.Identity );
			merged.mutable_merged()->set_through( snapshot.Through );
			writer.Add( move(merged) );

			//The archive's head:  its strings stay, each once, and its Merged, which the new one replaces, and its Trimmed go,
			//the day's new entries being untrimmed.  The first record that is none of them begins its entries.
			absl::flat_hash_set<uuid,std::hash<uuid>> held;//the archive's strings, so one it holds twice is written once.
			Log::Reader was{ wholeRun(size), IO::Records::WindowBytes };
			Ahead old;
			bool unreadable{};
			auto next = [&]( Log::ENext got ){//whether the archive gave a record of its own, once it isn't More.
				if( got==Log::ENext::Record )
					return was.Field()!=Log::StartField && was.Field()!=Log::CheckpointField;
				old.Done = true;
				unreadable = *was.Stop()!=Log::EStop::End;
				return false;
			};
			while( !old.Has && !old.Done ){
				if( let got = was.Next( old.Record ); got==Log::ENext::More )
					was.Feed( co_await readNext(existing, was, sl) );
				else if( !next(got) || old.Record.has_merged() || old.Record.has_trimmed() )
					continue;
				else if( !old.Record.has_str() )
					old.Got();
				else if( let id = ToGuid(old.Record.str().id()); held.insert(id).second ){
					taking.Named.erase( id );
					writer.TryAdd( move(old.Record) );//one too large for a file is left out, as an append leaves it.
					if( part.size()>=IO::Records::PartBytes )
						co_await archive.Write( std::exchange(part, {}), false, sl );
				}
			}

			//The strings the day's new entries name, which the daily file holds wherever it wrote them.
			auto daily = ms<IO::OpenFile>( file.Path, sl );
			FileEntry r;
			if( taking.Named.size() && !unreadable ){
				OnlyStrings skip;
				Log::Reader strings{ wholeRun(file.Size), IO::Records::WindowBytes, &skip };
				for( auto got = strings.Next(r); taking.Named.size() && got!=Log::ENext::End; got = strings.Next(r) ){
					if( got==Log::ENext::More )
						strings.Feed( co_await readNext(daily, strings, sl) );
					else if( taking.Named.erase(ToGuid(r.str().id())) ){
						writer.TryAdd( move(r) );
						if( part.size()>=IO::Records::PartBytes )
							co_await archive.Write( std::exchange(part, {}), false, sl );
					}
				}
				if( let stop = strings.Stop(); stop && *stop!=Log::EStop::End )
					throw IO::IOException{ sl, file.Path, ELogLevel::Error, "reads {} at byte {}, in what its scan kept, so it can't be read through", IO::Records::ToString(*stop), strings.Offset() };
			}

			//The entries:  the archive's, in the order it holds them, with the new ones, the archive's first where their times
			//are equal.  Once the archive can't be read through, the new ones are only counted, for the error to say.
			vector<Log::Run> runs;
			for( let& run : file.Runs ){
				if( run.End>through && run.Last>=taking.First && run.First<=taking.Last )
					runs.push_back( run );
			}
			Fresh fresh{ daily, move(runs), day, through, tz, sl };
			Windows windows;
			Ahead late;
			uint adding{};
			while( !unreadable || (through && !late.Done) ){
				if( !old.Has && !old.Done ){
					if( let got = was.Next( old.Record ); got==Log::ENext::More )
						was.Feed( co_await readNext(existing, was, sl) );
					else if( next(got) )
						old.Got();
				}
				else if( !late.Has && !late.Done ){
					if( let got = fresh.Next( late.Record ); got==Log::ENext::More ){
						let w = fresh.Wants();
						if( !windows.Holds(w) )
							windows.Set( w.Offset, co_await read(fresh.File(), w.Offset, std::max<uint>(w.Size, IO::Records::WindowBytes), sl) );
						fresh.Feed( windows.Slice(w) );
					}
					else if( got==Log::ENext::End )
						late.Done = true;
					else{
						late.Got();
						++adding;
					}
				}
				else if( unreadable )
					late.Has = false;
				else if( !old.Has && !late.Has )
					break;
				else{
					auto& from = old.Has && (!late.Has || old.At<=late.At) ? old : late;
					writer.TryAdd( move(from.Record) );
					from.Has = false;
					if( part.size()>=IO::Records::PartBytes )
						co_await archive.Write( std::exchange(part, {}), false, sl );
				}
			}
			if( unreadable ){
				drop( path, "can't be read through", through ? adding : taking.Entries );
				co_return;
			}
			if( !through && adding!=taking.Entries )//the round removes the file:  one whose runs don't give what its first pass read stays.
				throw IO::IOException{ sl, file.Path, ELogLevel::Error, "gave {} of its {} entries for {} by its runs, so it can't be archived", adding, taking.Entries, IO::Records::DayDirectory(day).string() };
			co_await archive.Write( move(part), true, sl );
			existing.reset();//Windows may refuse a rename over a file that is open.
			archive.Place( sl );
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
			if( file.Runs.size() )
				co_await scan( file, _log.TimeZone(), snapshot, _sl );
			for( auto& [day,taking] : snapshot.Days )
				co_await archiveDay( _log.Root(), day, taking, snapshot, file, _log.TimeZone(), _sl );
			std::error_code ec;
			if( fs::remove(dailyPath, ec); ec )//the archives are written, but the round's postcondition - the daily file is gone - does not hold, so say so.
				throw IO::IOException{ dailyPath, (uint32)ec.value(), Ƒ("Could not remove the archived daily file: {}", ec.message()), _sl };
			file.Removed();
			//Nothing in a file is behind the bound now.  Parked before the lock is let go, since a flush that follows writes a file
			//that is;  and only when no entry came during the round, which would be in the buffer or that flush's batch.
			ul _{ _log._mutex };
			if( _log._toSave.empty() && !_log._inFlight )
				_log._dailyFileStart = TimePoint::max();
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