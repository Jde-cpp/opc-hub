#include <jde/app/log/ProtoLog.h>
#include <jde/fwk/io/durable.h>
#include <jde/fwk/io/file.h>
#include <jde/fwk/io/FileAwait.h>
#include <jde/fwk/io/protobuf.h>
#include <jde/fwk/io/records/Days.h>
#include <jde/fwk/io/records/Scan.h>
#include <jde/app/log/ArchiveQuery.h>
#include <jde/app/proto/app.FromClient.h>
#include <jde/app/proto/LogProto.h>
#include "ArchiveAwait.h"

#define let const auto

namespace Jde::App{
	using Protobuf::ToGuid;
	using Log::FileEntry;
	//The day the daily file's *content* belongs to - not today's.  Seeding from now() meant a service that starts and stops
	//within one day never saw a day change, so _needsArchive was never set and log.binpb accumulated across every restart
	//cycle forever, with every logs() query deserializing the whole thing.  Only a process that happened to stay up across
	//midnight ever archived.  Seeded from the file instead, so the first entry of a new day arms the round that the previous
	//run should have done.
	//Last-write time rather than the first entry's timestamp: the file is appended on every flush, and reading it here would
	//scan the entire accumulated file on the startup path - the very cost this is fixing.  Residual window: a file last
	//appended just after midnight but holding only the previous day's entries reads as current, so its round waits for
	//the next day change.  Late, never lost - ArchiveAwait buckets entries by their own day, whenever the round runs.
	Ω dailyFileDay( const fs::path& dailyFile, const std::chrono::time_zone& tz )ι->std::chrono::year_month_day{
		std::error_code ec;
		let written = fs::last_write_time( dailyFile, ec );//ec overload: no file (the normal first-run case) is not an error here.
		//ToClock, because file_clock has no portable conversion to Clock: libc++ offers to_sys, MSVC only to_utc (which needs
		//the leap-second table and throws), and clang has no std::chrono::clock_cast.  Offsetting by both clocks' current
		//readings is exact to the sampling gap - orders of magnitude finer than the day this resolves to.
		return Chrono::LocalYMD( ec ? Clock::now() : Chrono::ToClock<Clock, fs::file_time_type::clock>(written), tz );
	}
	Ω source( const Logging::Threshold& file, const Logging::Threshold& function, const Logging::Entry& e )ι->LogProto::SourceFields{
		return { file.ShouldLog(e.Level, e.Tags), function.ShouldLog(e.Level, e.Tags) };
	}
	//An age in the settings, or dflt when they name none;  null is never.  So is one that can't be read:  the default could
	//remove what it was meant to keep.  does:  what an action with no age does nothing of.
	Ω age( const jobject& settings, sv key, optional<sv> dflt, sv does )ι->optional<Chrono::Period>{
		let v = settings.if_contains( key );
		if( v ? v->is_null() : !dflt )
			return nullopt;
		try{
			THROW_IF( v && !v->is_string(), "{} is no string.", serialize(*v) );
			return Chrono::ToAge( v ? sv{v->get_string()} : *dflt );
		}
		catch( Exception& e ){
			e.SetLevel( ELogLevel::Debug );
			ERRT( ELogTags::Settings, "'/logging/proto/{}' can't be read, so it {} nothing:  {}", key, does, e.what() );
		}
		return nullopt;
	}
	//The ages in the settings, as age has them:  the levels the shipped configs write, where they name none.
	Ω trimAges( const jobject& settings )ι->vector<Log::TrimAge>{
		let v = settings.if_contains( "trim" );
		if( v && v->is_null() )
			return {};
		try{
			THROW_IF( v && !v->is_object(), "{} is no object.", serialize(*v) );
			return Log::ParseTrim( v ? v->get_object() : jobject{{"P1M", {{"default", "Information"}, {"exception", "Debug"}}}} );
		}
		catch( Exception& e ){
			e.SetLevel( ELogLevel::Debug );
			ERRT( ELogTags::Settings, "'/logging/proto/trim' can't be read, so it trims nothing:  {}", e.what() );
		}
		return {};
	}
	//The day a day's archive ages from:  its own, or the one it was last written on, where that is later.  Entries timed by a
	//clock that was behind are filed under their own old day, and stay as long as a day written then would.
	Ω agesFrom( const fs::path& root, std::chrono::year_month_day day, const std::chrono::time_zone& tz )ι->std::chrono::year_month_day{
		let archive = ArchiveDayFile( root, day );
		std::error_code ec;
		auto written = fs::last_write_time( archive, ec );
		if( ec )
			written = fs::last_write_time( ZippedArchive(archive), ec );
		return ec ? day : std::max( day, Chrono::LocalYMD(Chrono::ToClock<Clock, fs::file_time_type::clock>(written), tz) );
	}
	Ω bytesOf( const vector<FileEntry>& records )ι->uint{
		uint y{};
		for( let& r : records )
			y += (uint)r.ByteSizeLong();
		return y;
	}
	ProtoLog::ProtoLog( const jobject& settings )ε:
		BufferedLogger{ "ProtoLog", settings, std::max<uint32>(Json::FindNumber<uint32>(settings, "maxBuffer").value_or(4*1024*1024), _delaySize*4u) },
		_root{ Json::FindString(settings, "path").value_or((Process::AppDataFolder()/"logs").string()) },
		_tz{ Json::FindTimeZone(settings, "timeZone", *std::chrono::current_zone()) },
		_today{ dailyFileDay(DailyFile(), _tz) },//_root and _tz are declared before _today, so both are live here.
		_retention{ age(settings, "retention", "P1Y", "removes") },
		_trim{ trimAges(settings) },
		_zip{ age(settings, "zip", nullopt, "zips") },
		_readLimit{ Json::FindNumber<uint>(settings, "readLimit").value_or(10'000) },
		_fileSource{ "proto.file", Json::FindObject(settings, "file"), jobject{{"default", "Warning"}, {"exception", "Trace"}} },
		_functionSource{ "proto.function", Json::FindObject(settings, "function"), jobject{{"default", "None"}, {"exception", "Trace"}} }{
		_file.Path = DailyFile();
		if( fs::exists(DailyFile()) )
			_dailyFileStart = TimePoint::min();
		Process::AddShutdownFunction( [](bool /*terminate*/, SL){	//member Shutdown gets called after timer thread shutdown.
			constexpr Duration max{ 5s };//a read, a write or a lock wait:  far less, but for a device that stalls.
			if( auto log = Logging::FindLogger<App::ProtoLog>(); log && !log->Quiesce(max) )
				WARN( "The log '{}' had a flush, a round or a sweep still running {} into shutdown:  if the executor stops first, the watchdog ends the process.", log->Root().string(), Chrono::ToString(max) );
		});
		try{
			fs::create_directories( _root );
		}
		catch( std::filesystem::filesystem_error& e ){
			throw IO::IOException( move(e) );
		}
		if( _retention || _trim.size() || _zip ){
			_sweepHold = ms<SweepHold>( *this );
			Sweep();
		}
	}
	ProtoLog::~ProtoLog(){
		if( _sweepHold ){//first:  a sweep whose wait ends from now on leaves the log be, and Stop waits for one that ended before.
			ul _{ _sweepHold->Mutex };
			_sweepHold->Log = nullptr;
		}
		StopTimer();
		Stop();
	}
	α ProtoLog::StopTimer()ι->void{
		BufferedLogger::StopTimer();//first, so the sweep arms no other timer.
		ul _{ _mutex };
		if( _sweepTimer )
			_sweepTimer.Cancel();
	}
	α ProtoLog::Quiesce( Duration max )ι->bool{
		StopTimer();
		return Drain( max );
	}
	α ProtoLog::Init()ι->void{
		Logging::Add<ProtoLog>( "proto" );
	}

	α ProtoLog::Shutdown( bool terminate, SL sl )ι->void{
		if( terminate )
			return;
		//Every other writer of the daily file holds _fileLock; this one did not.  Appending into the middle of a flush's
		//write would leave a run no checkpoint proves, and appending into one an archive round is about to fs::remove
		//loses the entries silently.
		//Try, never wait: loggers are destroyed *after* the executor is (Process::Shutdown), so a flush or round suspended
		//mid-flight will never resume to release it - blocking here would hang the process instead of losing a buffer.
		auto lock = _fileLock.TryLock();
		vector<FileEntry> batch;
		uint dropped{};
		{
			ul _{ _mutex };
			if( _toSave.empty() )
				return;
			if( lock ){
				batch = move( _toSave );
				_toSave = {};
				_toSaveBytes = 0;
			}
			else
				dropped = _toSaveBytes;
		}
		if( !lock ){
			ERR( "Shutdown could not take the daily file's lock - {} buffered bytes dropped rather than interleaved into it.", dropped );//outside _mutex: this reaches the loggers that are still alive.
			return;
		}
		//Read and written now:  the executor that the file awaitables complete on may be gone.
		try{
			if( !_file.Current() ){
				Log::Opening opening{ DailyFile(), _file, sl };
				while( opening.Next()==Log::ENext::More )
					IO::Records::FeedNow( opening, sl );
				_file = opening.Take();
			}
			auto run = _file.Prepare( move(batch), sl );
			std::error_code ec;
			if( let size = fs::exists(run.Path, ec) ? fs::file_size(run.Path, ec) : 0; !ec && size>run.Offset )//an outstanding append's bytes, which the run cuts.
				fs::resize_file( run.Path, run.Offset, ec );
			if( ec )
				throw IO::Failed( run.Path, ec, sl );
			IO::SaveBinary( run.Path, std::span<const char>{run.Bytes.data(), run.Bytes.size()}, true, sl );
			_file.Commit( move(run) );
		}
		catch( const runtime_error& )
		{}
	}
	α ProtoLog::Write( const Logging::Record& r )ι->void{
		if( !empty(r.Tags & _tags) )//recursion guard
			return;
		let& e = r.Entry();
		let forwarded = r.AppPK && r.InstancePK && ( r.AppPK!=_appPK || r.InstancePK!=_instancePK );
		Write( e, LogProto::LogEntryFile(e, forwarded ? r.AppPK : 0, forwarded ? r.InstancePK : 0, source(_fileSource, _functionSource, e)) );//the non-zero app_pk is what marks it forwarded.
	}
	α ProtoLog::Write( const Logging::Entry& e, App::Log::Proto::LogEntryFile&& entry )ι->void{
		FileEntry fileEntry;
		*fileEntry.mutable_entry() = move( entry );
		_mutex.lock();
		_dailyFileStart = std::min<TimePoint>( _dailyFileStart, e.Time );//inside the lock: read by the query coroutine, written by every logging thread.
		if( auto day = Chrono::LocalYMD(e.Time, _tz); _today!=day ){
			_today = day;
			_needsArchive = true;
		}
		AddString( e.Id(), e.Text() );
		if( fileEntry.entry().file_id().size() )//only what the entry keeps:  a String no entry names is dead weight in the file.
			AddString( e.FileId(), e.File() );
		if( fileEntry.entry().function_id().size() )
			AddString( e.FunctionId(), e.Function() );
		AddArguments( e.Arguments, fileEntry.entry().args() );
		Add( move(fileEntry) );
		let firstDrop = Cap();//M5: the buffer grows between retries too, not only on the failures themselves.
		//Once stopped, the buffer waits for Shutdown, which writes it itself:  a flush started now can suspend on an executor
		//already gone, never to resume, and ~ProtoLog waits for it until the shutdown watchdog ends the process.
		if( FlushDue() )
			Save();//unlocks _mutex.
		else{
			ArmTimer();
			_mutex.unlock();
		}
		if( firstDrop )//outside the lock - this reaches the other loggers.
			WARN( "The daily log buffer passed its {:L} byte cap while '{}' took no writes - dropping the oldest.", MaxSize(), DailyFile().string() );
	}
	α ProtoLog::Add( FileEntry&& record )ι->void{
		_toSaveBytes += (uint)record.ByteSizeLong();//its frame in the file:  a FileEntry with one member serializes as that field.
		_toSave.push_back( move(record) );
	}
	α ProtoLog::Return( vector<FileEntry>&& batch )ι->void{
		_toSaveBytes += bytesOf( batch );
		_toSave.insert( _toSave.begin(), make_move_iterator(batch.begin()), make_move_iterator(batch.end()) );
	}

	//M5: the daily file has been unwritable (ENOSPC, EIO, a path made read-only) for as long as it took to pass the cap.  Trims the
	//oldest, down to half the cap:  what stays is the newest entries, and each string one of them names, whose record can be from
	//before them.  The newest stays whatever its size.
	//_dailyFileStart is deliberately left where it is: it is a lower bound, and one that is too low only costs a read.
	α ProtoLog::Drop()ι->uint{
		absl::flat_hash_map<uuid,uint,std::hash<uuid>> strings;//their bytes.
		for( let& r : _toSave ){
			if( r.has_str() )
				strings.try_emplace( ToGuid(r.str().id()), (uint)r.ByteSizeLong() );
		}
		absl::flat_hash_set<uuid,std::hash<uuid>> named;
		uint kept{};
		auto oldest = _toSave.end();//of the entries that stay.
		for( auto p=_toSave.end(); p!=_toSave.begin(); ){
			if( !(--p)->has_entry() )
				continue;
			uint bytes = p->ByteSizeLong();
			vector<uuid> added;
			ForEachStringId( p->entry(), [&]( EStringKind, const string& idBytes ){
				let id = ToGuid( idBytes );
				if( let s = strings.find(id); s!=strings.end() && named.insert(id).second ){
					bytes += s->second;
					added.push_back( id );
				}
			});
			if( kept && kept+bytes>MaxSize()/2 ){
				for( let& id : added )
					named.erase( id );
				break;
			}
			kept += bytes;
			oldest = p;
		}
		auto end = _toSave.begin();
		for( auto p=_toSave.begin(); p!=_toSave.end(); ++p ){
			if( p->has_str() ? named.erase(ToGuid(p->str().id()))>0 : p>=oldest )//a string once:  Clear below has the next entry to name it write it again.
				*end++ = move( *p );
		}
		_toSave.erase( end, _toSave.end() );
		_cache.Clear();
		return std::exchange( _toSaveBytes, kept )-kept;
	}
	//L1: the buffer, after the batch that has left it and not yet reached the file - so a query sees the same entries in the same
	//order whether or not a flush happens to be waiting on the key.
	α ProtoLog::Entries()Ε->vector<FileEntry>{
		ul _{ _mutex };
		auto y = _inFlight ? *_inFlight : vector<FileEntry>{};
		y.insert( y.end(), _toSave.begin(), _toSave.end() );
		return y;
	}
	α ProtoLog::Flush()ι->void{
		if( !_inFlight )
			Save();//unlocks _mutex.
		else
			_mutex.unlock();
	}
	α ProtoLog::Save()ι->VoidAwait::Task{
		Running _{ *this };//M9: this frame resumes into `this` - ~ProtoLog waits for it.
		let batch = ms<vector<FileEntry>>( move(_toSave) );
		_inFlight = batch;//L1: visible here until it is durable.
		ResetTimerUnlocked();//a size flush restarts the round's delay, or ends the round if nothing follows.  _mutex is held on entry and released below.
		_toSave = {};
		_toSave.reserve( batch->size() );
		_toSaveBytes = 0;
		_cache.Clear();//each batch carries its entries' strings:  the append leaves out those the file holds.
		_mutex.unlock();
		auto lock = co_await _fileLock.Lock();
		try{
			TRACE( "Saving {} records to {}", batch->size(), DailyFile().string() );
			//NOT _dailyFileStart = max() here.  A flush moves entries from the buffer into the daily file - both of which are
			//"local" - so parking the bound at max() after every successful flush told LogQLAwait's read-local check that nothing
			//was local at all: `*_endTime > max` is false for any finite bound, so every time-bounded query silently skipped
			//the whole of today's log and answered out of the archives alone.  The bound is only released when the round
			//below actually takes the file away (ArchiveAwait).
			if( !_file.Current() )//the first open, or a refused file changed since:  its scan.
				_file = co_await Log::DailyOpenAwait{ DailyFile(), _file };
			auto run = _file.Prepare( *batch, SRCE_CUR );//a copy:  a write that fails puts the batch back.
			co_await run.Write();
			_file.Commit( move(run) );
		}
		catch( const runtime_error& ){
			bool firstFailure, firstDrop; Duration delay;
			{
				ul _{ _mutex };
				firstFailure = !_flushFailed;
				_flushFailed = true;
				_inFlight = {};//out of flight before it goes back in the buffer, or Entries() would report it twice.
				Return( move(*batch) );
				firstDrop = Cap();
				delay = Delay();
				ArmTimer();//the retry must not depend on another log line arriving.
			}
			//M5: the failure had no line of its own - only the IOException's, one per log line written, which said nothing about the
			//buffer behind it.  Once per outage, not once per flush.
			if( firstFailure )
				WARN( "Could not write the daily log file '{}' - buffering, and retrying every {}.", DailyFile().string(), Chrono::ToString(delay) );
			if( firstDrop )
				WARN( "The daily log buffer passed its {:L} byte cap while '{}' took no writes - dropping the oldest.", MaxSize(), DailyFile().string() );
			co_return;
		}
		{//recovered: say so, and account for what the outage cost.
			uint dropped{}; bool recovered{};
			{
				ul _{ _mutex };
				_inFlight = {};//durable now, and readable from the file - Entries() must stop reporting it.
				recovered = std::exchange( _flushFailed, false );
				dropped = TakeDropped();//a write that waited, on a long round say, drops with no failure.
			}
			if( recovered || dropped )
				INFO( "The daily log file '{}' takes writes again{}.", DailyFile().string(), dropped ? Ƒ(" - {:L} buffered bytes were dropped while it didn't", dropped) : string{} );
		}
		//An archive round reads the daily file only, so anything written while this flush was in flight has to land in the file
		//first or it is archived a round late.  It must not be archived out of the buffer instead: the round deletes the file but
		//cannot trim the buffer, so those entries would be archived again as soon as the next flush wrote them to disk.
		//Still holding _fileLock, so no other flush can interleave with the drain.
		_mutex.lock();
		if( !_needsArchive || Clock::now()<_archiveRetry ){//backing off a failed round:  the batch waits in the buffer.
			if( FlushDue() )//what came while this one waited, which no later entry need follow.
				Save();//unlocks _mutex, and waits for the lock this frame is about to let go.
			else
				_mutex.unlock();
			co_return;
		}
		auto pending = move( _toSave );
		_toSave = {};
		_toSave.reserve( pending.size() );
		_toSaveBytes = 0;
		_needsArchive = false;//cleared here, under _mutex: a day-changed entry arriving after the drain re-arms it for the next round instead of being stranded in the daily file.
		_cache.Clear();
		_mutex.unlock();
		if( pending.size() ){
			try{
				auto run = _file.Prepare( pending, SRCE_CUR );
				co_await run.Write();
				_file.Commit( move(run) );
			}
			catch( const runtime_error& ){
				ul _{ _mutex };
				Return( move(pending) );
				_needsArchive = true;//nothing archived - re-arm so the next flush retries the round.
				co_return;//no bound to take back since L1: the drain no longer releases it on the promise of a round.
			}
		}
		Archive();
	}
	α ProtoLog::Archive()ι->VoidAwait::Task{
		Running _{ *this };//M9: this frame resumes into `this` - ~ProtoLog waits for it.
		try{
			co_await ArchiveAwait{ *this };
			bool recovered;
			{
				ul _{ _mutex };
				recovered = std::exchange( _archiveFailed, false );
			}
			if( recovered )
				INFO( "The archive round of '{}' succeeded again.", DailyFile().string() );
		}
		catch( const runtime_error& e ){
			//#235: the round is tried again by the first flush past its backoff, and adds no archived day twice - each archive
			//says what it took (Log.proto's Merged).  Said at Error once, until a round succeeds.
			ul _{ _mutex };//the round failed, so the daily file survives with everything the drain wrote into it - keep the widest bound.
			_dailyFileStart = TimePoint::min();
			_needsArchive = true;
			let failedBefore = std::exchange( _archiveFailed, true );
			_archiveBackoff = failedBefore ? std::min<Duration>( _archiveBackoff*2, 1h ) : Delay();
			_archiveRetry = Clock::now()+_archiveBackoff;
			if( let x = dynamic_cast<const Exception*>(&e); x )
				x->SetLevel( failedBefore ? ELogLevel::Debug : ELogLevel::Error );
		}
	}
	α ProtoLog::Sweep()ι->VoidTask{
		let hold = _sweepHold;
		optional<Running> running;//M9's, but not across the wait:  its completion is posted, and dropped by an executor that stops first.
		optional<DurationTimer> timer;
		for( bool first{true};; first = false ){
			{
				ul _{ _mutex };
				if( Stopping() )
					co_return;
				let now = Clock::now();
				_sweepTimer = timer.emplace( first ? Delay() : Duration{Chrono::NextDayStart(now, _tz)-now} ).Canceller();
			}
			running.reset();//nothing of `this` from here until the hold says it is still there.
			if( !co_await *timer )
				co_return;
			{
				ul _{ hold->Mutex };
				if( !hold->Log )
					co_return;
				running.emplace( *this );
			}
			if( _retention ){
				try{
					co_await Purge();
				}
				catch( const runtime_error& ){}//its own log line says what;  the next midnight tries again, and the trim still runs.
			}
			if( _trim.size() ){
				try{
					co_await Trim();
				}
				catch( const runtime_error& ){}
			}
			if( _zip ){
				try{
					co_await Zip();
				}
				catch( const runtime_error& ){}
			}
		}
	}
	α ProtoLog::PastDays( std::chrono::year_month_day cutoff, sv done, bool loses )Ε->vector<std::chrono::year_month_day>{
		optional<std::chrono::year_month_day> newest;
		vector<std::chrono::year_month_day> past;
		uint unlisted{};
		string error;
		IO::Records::Walk( _root, SRCE_CUR, [&]( let day ){
			if( !newest )
				newest = day;
			if( day<cutoff )
				past.push_back( day );
			return false;
		}, [&]( IO::IOException&& e ){//said once for them all, as a day that fails is, and holding none of the others back.
			e.SetLevel( ELogLevel::Debug );
			if( !unlisted++ )
				error = e.what();
		});
		if( unlisted )
			ERR( "{} directories of the log archive '{}' could not be listed, so none of their days is {}:  {}", unlisted, _root.string(), done, error );
		if( loses && newest && *newest<cutoff ){
			WARN( "Every day in the log archive '{}' is before {}, the newest {}:  the clock may be ahead, so none is {}.", _root.string(), std::format("{:%F}", cutoff), std::format("{:%F}", *newest), done );
			past.clear();
		}
		std::ranges::reverse( past );
		return past;
	}
	α ProtoLog::Purge()ι->AnyVoidTask{
		let cutoff = Chrono::Before( Chrono::LocalYMD(Clock::now(), _tz), *_retention );
		uint removed{}, bytes{}, failed{}, kept{};
		string error;
		let stopping = [this]{ ul _{ _mutex }; return Stopping(); };
		for( let day : PastDays(cutoff, "removed") ){
			if( stopping() )//before the wait too:  CoMutex posts its waiter, and an executor that stops first drops it.
				break;
			auto lock = co_await _fileLock.Lock();
			if( stopping() )
				break;
			try{
				if( agesFrom(_root, day, _tz)>=cutoff ){
					++kept;
					continue;
				}
				if( let size = RemoveArchiveDay(_root, day); size ){
					++removed;
					bytes += *size;
				}
			}
			catch( IO::IOException& e ){//said once for them all:  a cause that lasts holds every day back.
				e.SetLevel( ELogLevel::Debug );
				if( !failed++ )
					error = e.what();
			}
		}
		let before = std::format( "{:%F}", cutoff );
		if( kept )
			DBG( "Kept {} days before {} in the log archive '{}':  each was written since.", kept, before, _root.string() );
		if( removed )
			INFO( "Removed {} days before {} from the log archive '{}':  {:L} bytes.", removed, before, _root.string(), bytes );
		if( failed )
			ERR( "{} days before {} could not be removed from the log archive '{}':  {}", failed, before, _root.string(), error );
	}
	α ProtoLog::Trim()ι->AnyVoidTask{
		let today = Chrono::LocalYMD( Clock::now(), _tz );
		let cutoff = std::ranges::max( _trim | std::views::transform([&]( let& x ){ return Chrono::Before( today, x.Age ); }) );
		uint trimmed{}, entries{}, bytes{}, failed{};
		string error;
		let stopping = [this]{ ul _{ _mutex }; return Stopping(); };
		for( let day : PastDays(cutoff, "trimmed") ){
			if( stopping() )//as Purge's.
				break;
			auto lock = co_await _fileLock.Lock();
			if( stopping() )
				break;
			let from = agesFrom( _root, day, _tz );
			Log::TrimAges ages;
			for( let& x : _trim ){
				if( from<Chrono::Before(today, x.Age) )
					ages.push_back( &x );
			}
			if( ages.empty() )
				continue;
			try{
				Trimming y;
				co_await TrimArchive( _root, day, ages, stopping, y );
				_untrimmed.erase( day );
				trimmed += y.Entries!=0;//a day that had nothing to drop is only marked.
				entries += y.Entries;
				bytes += y.Bytes;
			}
			catch( Exception& e ){//said once for them all, as Purge's, and once for a day:  a damaged one is tried every night until it is repaired.
				e.SetLevel( ELogLevel::Debug );
				if( _untrimmed.insert(day).second && !failed++ )
					error = e.what();
			}
		}
		let before = std::format( "{:%F}", cutoff );
		if( trimmed )
			INFO( "Trimmed {} days before {} in the log archive '{}':  {:L} entries, {:L} bytes.", trimmed, before, _root.string(), entries, bytes );
		if( failed )
			ERR( "{} days before {} could not be trimmed in the log archive '{}':  {}", failed, before, _root.string(), error );
	}
	α ProtoLog::Zip()ι->AnyVoidTask{
		let cutoff = Chrono::Before( Chrono::LocalYMD(Clock::now(), _tz), *_zip );
		uint zipped{}, bytes{}, failed{};
		string error;
		let stopping = [this]{ ul _{ _mutex }; return Stopping(); };
		for( let day : PastDays(cutoff, "zipped", false) ){
			if( stopping() )//as Purge's.
				break;
			auto lock = co_await _fileLock.Lock();
			if( stopping() )
				break;
			if( agesFrom(_root, day, _tz)>=cutoff )
				continue;
			try{
				optional<uint> freed;
				co_await ZipArchive( _root, day, stopping, freed );
				_unzipped.erase( day );
				zipped += freed.has_value();
				bytes += freed.value_or( 0 );
			}
			catch( Exception& e ){//as Trim's.
				e.SetLevel( ELogLevel::Debug );
				if( _unzipped.insert(day).second && !failed++ )
					error = e.what();
			}
		}
		let before = std::format( "{:%F}", cutoff );
		if( zipped )
			INFO( "Zipped {} days before {} in the log archive '{}':  {:L} bytes saved.", zipped, before, _root.string(), bytes );
		if( failed )
			ERR( "{} days before {} could not be zipped in the log archive '{}':  {}", failed, before, _root.string(), error );
	}

	α ProtoLog::AddString( uuid id, sv str )ι->void{
		AddString( id, str, _cache.Strings );
	}
	α ProtoLog::AddString( uuid id, sv str, flat_set<uuid>& cache )ι->void{
		ASSERTX( str.size() || id==EmptyStringMd5 );
		if( !_cache.Touch(cache, id) )
			return;//already in the buffer since the last Clear.
		FileEntry fileEntry;
		*fileEntry.mutable_str() = LogProto::ToString( id, string{str} );
		Add( move(fileEntry) );
	}
	α ProtoLog::AddArguments( const vector<Logging::Argument>& args, const ::google::protobuf::RepeatedPtrField<App::Log::Proto::Arg>& stored )ι->void{
		ASSERTX( args.size()==(uint)stored.size() );
		for( uint i=0; i<args.size(); ++i ){
			if( let text = std::get_if<string>(&args[i]) )//a typed argument is its own value, with no String.
				AddString( ToGuid(stored.Get((int)i).string_id()), *text, _cache.Args );
		}
	}

	α ProtoLogCache::Touch( flat_set<uuid>& cache, uuid id )ι->bool{
		return cache.emplace( id ).second;
	}
	α ProtoLogCache::Clear()ι->void{
		Args.clear();
		Strings.clear();
	}
}