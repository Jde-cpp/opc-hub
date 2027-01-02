#pragma once
#include <chrono>
#include <jde/fwk/chrono.h>
#include <jde/fwk/settings.h>
#include <jde/fwk/co/CoMutex.h>
#include <jde/app/log/BufferedLogger.h>
#include <jde/app/log/Records.h>
#include <jde/app/log/Trim.h>
#include <jde/app/usings.h>

namespace Jde::App{
	//The strings the buffer holds a record of, by id:  Touch says whether one is still to be emitted.  Cleared with every
	//flush, so each batch carries every string its entries name and the append leaves out those the daily file holds
	//(Log::DailyFile::Strings), which only it knows, and when Drop trims the buffer, as a string only dropped entries named
	//goes with them.
	struct ProtoLogCache{
		α Clear()ι->void;
		α Touch( flat_set<uuid>& cache, uuid id )ι->bool;//true when the id was not cached - the caller emits the string record only then.
		flat_set<uuid> Args;
		flat_set<uuid> Strings;
	};
	//Which entries keep their file and line, or their function, in the log files:  a per-tag level object of a logger's `tags`
	//shape, applied over the defaults.
	struct ProtoLog final : BufferedLogger{
		ProtoLog( const jobject& settings )ε;
		~ProtoLog();
		Ω Init()ι->void;

		α Archive()ι->VoidAwait::Task;
		α Shutdown( bool terminate, SL sl )ι->void override;
		α DailyFile()ι->fs::path{ return _root/"log.binpb"; }
		α TryLockDailyFile()ι->CoGuard{ return _fileLock.TryLock(); }
		α DailyFileStart()Ι->TimePoint{ ul _{_mutex}; return _dailyFileStart; }
		α Entries()Ε->vector<App::Log::Proto::FileEntry>;//the buffer *and* whatever is in flight - see the definition (L1).
		α BufferSize()Ι->uint{ ul _{_mutex}; return _toSaveBytes; }//what M5's cap bounds - the unflushed buffer alone, not _inFlight.
		α Root()Ι->const fs::path&{ return _root; }
		α ReadLimit()Ι->uint{ return _readLimit; }
		α SetAppPKs( App::ProgramPK appPK, App::ProgInstPK instancePK )ι->void{ _appPK = appPK; _instancePK = instancePK; }
		α TimeZone()Ι->const std::chrono::time_zone&{ return _tz; }
		α Today()Ι->std::chrono::year_month_day{ ul _{_mutex}; return _today; }
		α Write( const Logging::Record& r )ι->void override;
		ABSL_LOCKS_EXCLUDED(_mutex) α StopTimer()ι->void;//no round, size flush or sweep starts again.
		//The shutdown function's, before the executor stops:  StopTimer, then up to max for each frame that resumes into the log,
		//a sweep's day in hand among them, to reach its next Stopping check and end while the executor still runs it.  On
		//terminate the executor's stop drops a completion still to run, and ~ProtoLog would wait for its frame until the watchdog
		//ended the process.  Whether they all ended.
		ABSL_LOCKS_EXCLUDED(_mutex) α Quiesce( Duration max )ι->bool;
	private:
		friend struct ArchiveAwait;
		friend struct DailyLoadAwait;
		App::ProgramPK _appPK{};
		App::ProgInstPK _instancePK{};
		α Write( const Logging::Entry& m, App::Log::Proto::LogEntryFile&& entry )ι->void;
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α Add( App::Log::FileEntry&& record )ι->void;
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α AddString( uuid id, sv str )ι->void;
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α AddString( uuid id, sv str, flat_set<uuid>& cache )ι->void;
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α AddArguments( const vector<Logging::Argument>& args, const ::google::protobuf::RepeatedPtrField<App::Log::Proto::Arg>& stored )ι->void;//L2: by reference - it was copying the whole field per entry.
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α Drop()ι->uint override;//the oldest entries, and the strings only they name, down to half the cap; returns the bytes dropped.
		//A flush at a time:  while one waits for _fileLock or writes, what follows stays in _toSave, where the cap counts it.
		ABSL_UNLOCK_FUNCTION(_mutex) α Flush()ι->void override;
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α FlushDue()Ι->bool{ return _toSaveBytes>=_delaySize && !_inFlight && !_flushFailed && !Stopping(); }//by size.
		//The sweep's way back to the log once a wait ends.  It waits uncounted (Running), since a completion that an executor
		//stopped first drops would hold ~ProtoLog until the watchdog ends the process, so it finds the log gone here instead.
		struct SweepHold final{
			SweepHold( ProtoLog& log )ι:Log{ &log }{}
			absl::Mutex Mutex;
			ProtoLog* Log ABSL_GUARDED_BY(Mutex);
		};
		//The archives' sweep, Delay() after start, then at each midnight of their zone, until StopTimer.
		ABSL_LOCKS_EXCLUDED(_mutex) α Sweep()ι->VoidTask;
		//Removes each day past _retention, oldest first, _fileLock taken for one at a time, so a flush waits for one day's work.
		//Once StopTimer has run it waits for no other.  A day whose archive was written within _retention stays, and none goes
		//when every day is past it.
		ABSL_LOCKS_EXCLUDED(_mutex) α Purge()ι->AnyVoidTask;
		//Trims each day past an age of _trim to the levels of every age it is past (TrimArchive), under Purge's rules:  a day at a
		//time under _fileLock, its age from its archive's last write, and none when every day is past the first age.
		ABSL_LOCKS_EXCLUDED(_mutex) α Trim()ι->AnyVoidTask;
		//Gzips each day past _zip (ZipArchive), after the trim:  a day at a time under _fileLock, its age from its archive's last
		//write, so one that late entries reach isn't unzipped and zipped each night.
		ABSL_LOCKS_EXCLUDED(_mutex) α Zip()ι->AnyVoidTask;
		//The archive's days before cutoff, oldest first.  None when every day is, for what loses some of them:  a clock that is
		//ahead, at boot before NTP sets it, would take them all, so it says none is done, done being what would have been.  A
		//year or a month it can't list is said at Error and passed over.
		α PastDays( std::chrono::year_month_day cutoff, sv done, bool loses=true )Ε->vector<std::chrono::year_month_day>;
		ABSL_UNLOCK_FUNCTION(_mutex) α Save()ι->VoidAwait::Task;//with none in flight.  Releases _mutex before its first suspend.
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α Return( vector<App::Log::FileEntry>&& batch )ι->void;//back into the buffer, ahead of what came since:  its strings precede its entries still.
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_mutex) α Size()Ι->uint override{ return _toSaveBytes; }

		ProtoLogCache _cache ABSL_GUARDED_BY(_mutex);
		TimePoint _dailyFileStart ABSL_GUARDED_BY(_mutex){ TimePoint::max() };//re-seeded in the ctor when a daily file already exists.
		static constexpr uint16 _delaySize{8096};
		bool _flushFailed ABSL_GUARDED_BY(_mutex){};//M5: a flush that failed suppresses the size trigger, so the timer retries instead of every log line starting a fresh Save.
		bool _archiveFailed ABSL_GUARDED_BY(_mutex){};//the last round failed:  said at Error once, and the first flush past _archiveRetry tries again.
		//A failed round's wait before the next, so a cause that lasts isn't paid for at every flush:  Delay() at the first
		//failure, doubled per failure up to an hour.
		Duration _archiveBackoff ABSL_GUARDED_BY(_mutex){};
		TimePoint _archiveRetry ABSL_GUARDED_BY(_mutex){};
		bool _needsArchive ABSL_GUARDED_BY(_mutex){false};
		fs::path _root;
		const std::chrono::time_zone& _tz;
		std::chrono::year_month_day _today ABSL_GUARDED_BY(_mutex);
		const optional<Chrono::Period> _retention;//the age past which a day's archive is removed - /logging/proto/retention;  none keeps every day.
		const vector<App::Log::TrimAge> _trim;//the ages past which a day keeps fewer levels - /logging/proto/trim;  none trims no day.
		const optional<Chrono::Period> _zip;//the age past which a day's archive is gzipped - /logging/proto/zip;  none zips no day, and leaves one that is.
		flat_set<std::chrono::year_month_day> _untrimmed;//the days that couldn't be, each said once.  The sweep's alone.
		flat_set<std::chrono::year_month_day> _unzipped;//and those that couldn't be zipped.
		TimerCancel _sweepTimer ABSL_GUARDED_BY(_mutex);
		sp<SweepHold> _sweepHold;//while the sweep runs, there being a _retention, a _trim or a _zip.
		const uint _readLimit;//the most entries a logs query answers - /logging/proto/readLimit;  0 for no limit.
		const Logging::Threshold _fileSource;//the file id, its String and the line - /logging/proto/file.
		const Logging::Threshold _functionSource;//the function id and its String - /logging/proto/function.
		//Each record as the daily file will hold it, in order:  every string a run's entries name, then the entry.
		vector<App::Log::FileEntry> _toSave ABSL_GUARDED_BY(_mutex);
		uint _toSaveBytes ABSL_GUARDED_BY(_mutex){};//what _toSave takes in the file, which the cap bounds.
		sp<vector<App::Log::FileEntry>> _inFlight ABSL_GUARDED_BY(_mutex);//what the one flush has taken from _toSave and not written yet.  Its records change only under _mutex, and by that flush.
		CoMutex _fileLock;//the daily file's:  every flush, round and query holds it.
		App::Log::DailyFile _file;//as the process knows it:  under _fileLock, not _mutex.
	};
}