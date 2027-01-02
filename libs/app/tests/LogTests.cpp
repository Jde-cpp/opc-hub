//Ported from apps/OpcGateway/tests/LogTests.cpp - everything in that file that needs only Jde.App.Shared and a
//filesystem:  ProtoLog's daily file, the archive rounds it triggers, and reading both back through the QL await.
//Remote/Subscribe/LogTagsIntrospection stayed behind; they need a live app client and socket.
//Unlike the rest of this suite these are integration tests - ProtoLog flushes on a worker and the archive round is
//asynchronous - so they poll rather than assert immediately.
#include <gtest/gtest.h>
#include <absl/cleanup/cleanup.h>
#include <barrier>
#include <fstream>
#include <future>
#include <latch>
#include <random>
#include <thread>
#include <boost/uuid/uuid_io.hpp>
#include <jde/fwk/chrono.h>
#include <jde/fwk/co/BlockAwait.h>
#include <jde/fwk/io/durable.h>
#include <jde/fwk/io/FileAwait.h>
#include <jde/fwk/io/records/Scan.h>
#include <jde/fwk/io/protobuf.h>
#include <jde/fwk/process/execution.h>
#include <jde/tests/Capture.h>
#include <jde/fwk/str.h>
#include <jde/ql/ql.h>
#include <jde/web/Gzip.h>
#include <jde/app/log/ArchiveQuery.h>
#include <jde/app/log/DailyLoadAwait.h>
#include <jde/app/log/LogQLAwait.h>
#include <jde/app/log/ProtoLog.h>
#include <jde/app/log/Records.h>
#include "../shared/log/ArchiveAwait.h"
#include "helpers.h"
#ifdef __SANITIZE_ADDRESS__
	#include <sanitizer/allocator_interface.h>
#endif

#define let const auto

namespace Jde::App::Tests{
	constexpr ELogTags _tags{ ELogTags::Test };
	using Log::FileEntry;
	using Log::EStop;

	//A file's records as the record layer holds them (Log.proto's FileEntry):  an archive's, or a daily file's.
	Ω records( const fs::path& file )ε->vector<FileEntry>{ return Log::ParseRecords( BlockAwait(IO::ReadAwait(file)), file ); }
	Ω contents( const fs::path& file )ι->string{
		std::ifstream f{ file, std::ios::binary };
		return string{ std::istreambuf_iterator<char>{f}, {} };
	}
	Ω save( const fs::path& file, sv bytes )ι->void{
		std::ofstream f{ file, std::ios::binary | std::ios::trunc };
		f.write( bytes.data(), bytes.size() );
	}
	//How many entries name the template.
	Ω count( const vector<FileEntry>& records, const uuid& id )ι->uint{
		uint y{};
		for( let& r : records )
			y += r.has_entry() && Protobuf::ToGuid( r.entry().template_id() )==id;
		return y;
	}
	//How many string records hold the id:  a file holds each once.
	Ω stringCount( const vector<FileEntry>& records, const uuid& id )ι->uint{
		uint y{};
		for( let& r : records )
			y += r.has_str() && Protobuf::ToGuid( r.str().id() )==id;
		return y;
	}
	//The string record with the id, which an archive holds once.
	Ω stringValue( const vector<FileEntry>& records, const uuid& id )ι->optional<string>{
		for( let& r : records ){
			if( r.has_str() && Protobuf::ToGuid(r.str().id())==id )
				return r.str().value();
		}
		return nullopt;
	}
	Ω waitUntil( const std::function<bool()>& done, Duration limit=20s )ι->bool{
		for( let deadline = Clock::now()+limit; Clock::now()<deadline; std::this_thread::sleep_for(25ms) ){
			if( done() )
				return true;
		}
		return done();
	}

	//The memory the process holds:  what is allocated under ASan, whose quarantine keeps what is freed resident.
	Ω held()ι->uint{
#ifdef __SANITIZE_ADDRESS__
		return __sanitizer_get_current_allocated_bytes();
#else
		return Process::MemorySize();
#endif
	}
	//The most held() rose above where it stood while work ran.
	Ω roseOver( const std::function<void()>& work )ι->uint{
		let before = held();
		std::atomic<uint> peak{ before };
		std::atomic<bool> done{};
		std::thread sampler{ [&]{
			for( ; !done; std::this_thread::sleep_for(1ms) )
				peak = std::max<uint>( peak, held() );
		} };
		work();
		done = true;
		sampler.join();
		return peak-before;
	}
	//Each record of a file, read a window at a time:  one too large to hold.  Throws for one that can't be read through.
	Ω each( const fs::path& file, const std::function<void( const FileEntry& )>& visit )ε->void{
		std::ifstream f{ file, std::ios::binary };
		Log::Reader reader{ Log::Run{.Offset=0, .End=fs::file_size(file), .Chain=0, .First=0, .Last=0}, IO::Records::WindowBytes };
		FileEntry r;
		for( auto next = reader.Next(r); next!=Log::ENext::End; next = reader.Next(r) ){
			if( next==Log::ENext::More ){
				let w = *reader.Wants();
				string bytes( w.Size, '\0' );
				f.seekg( (std::streamoff)w.Offset );
				f.read( bytes.data(), (std::streamsize)w.Size );
				bytes.resize( (uint)f.gcount() );
				reader.Feed( move(bytes) );
			}
			else if( reader.Field()!=Log::StartField && reader.Field()!=Log::CheckpointField )
				visit( r );
		}
		THROW_IF( *reader.Stop()!=EStop::End, "'{}' reads {} at byte {}.", file.string(), IO::Records::ToString(*reader.Stop()), reader.Offset() );
	}
	//Each entry's line, in the order the records hold them.
	Ω lines( const vector<FileEntry>& records )ι->vector<uint32_t>{
		vector<uint32_t> y;
		for( let& r : records ){
			if( r.has_entry() )
				y.push_back( r.entry().line() );
		}
		return y;
	}

	//Runs the AnyVoidTask start makes to its end, throwing what it did.  start is a coroutine itself, so what it passes on lives as long.
	Ω run( auto&& start )ε->void{
		up<Exception> error;
		std::latch done{ 1 };
		let task = [&]()->VoidTask{
			try{
				co_await start();
			}
			catch( Exception& e ){
				error = e.Move();
			}
			done.count_down();
		};
		task();
		done.wait();
		if( error )
			error->Throw();
	}

	struct LogTests : ::testing::Test{
	protected:
		α Log()ι->App::ProtoLog&{ return Logging::GetLogger<App::ProtoLog>(); }
		//One archive per local day, so each test owns a date of its own.
		α DayArchivePath( uint day )ι->fs::path{ return App::ArchiveDayFile( Log().Root(), {std::chrono::year{2025}, std::chrono::month{1}, std::chrono::day{(unsigned)day}} ); }
		//An entry dated other than today flags ProtoLog for archiving; today-dated filler flips the day back and fills
		//the flush buffer, so the round runs without waiting out the delay.
		//Poll, never sleep a fixed interval.  A round rewrites *today's* archive whole, and that file grows with every run
		//the suite makes into the same tree - so a 1s sleep that passed on a clean checkout fails once the tree has some
		//history behind it.  Diagnosed after ~100 runs in one day left 20MB there and turned this from flaky to certain.
		α WaitForFile( const fs::path& path, Duration limit=20s )ι->bool{
			for( let deadline = Clock::now()+limit; Clock::now()<deadline; std::this_thread::sleep_for(25ms) ){
				if( fs::exists(path) )
					return true;
			}
			return fs::exists( path );
		}
		α Round( uint day, sv text, uint filler, optional<std::pair<uint32,uint32>> external={} )ι->uuid{
			Logging::Entry e{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, string{text} };
			e.Time = Chrono::ToTimePoint( 2025, 1, (uint8)day, 12 );
			if( external )
				Log().Write( {e, external->first, external->second} );
			else
				Log().Write( e );
			for( uint i=0; i<filler; ++i ){
				Log().Write( Logging::Entry{SRCE_CUR, ELogLevel::Information, ELogTags::Test, Ƒ("{} filler {}", text, i)} );
				if( filler<=100 && fs::exists(DayArchivePath(day)) )
					break;
			}
			return e.Id();
		}
		//T4: the day CorruptArchiveFailsTheQueryNotTheProcess plants an unparseable archive in.  Swept here, not only by that
		//test's stack destructor: the failure it pins is std::terminate, and neither that nor any other crash runs a
		//destructor - after which every later run of anything that walks the archives (DailyFileStringFilter has no time
		//bound, so it walks all of them) fails on the file left behind, until someone deletes the directory by hand.  The
		//tree outlives the run and nothing else ever cleans it (C8), so one poisoned day is permanent.
		α CorruptDir()ι->fs::path{ return Log().Root()/"2025"/"1"/"20"; }
		α SetUp()->void override{
			ASSERT_NO_THROW( Log() ); //config/App.Tests.jsonnet configures /logging/proto.
			std::error_code ec;
			fs::remove_all( CorruptDir(), ec );
		}
	};

	//T5: was `ASSERT_TRUE( entries.size() )`, which held before this test wrote anything - the merged view carries a string
	//record per template, plus everything the earlier tests of this run and every earlier run left in the daily file.  It
	//could not fail, whatever DailyLoadAwait returned.  What it means to assert is that the entry just written is in there.
	TEST_F( LogTests, Exists ){
		//unique per run: the daily file outlives the suite, so a fixed message would be answered for by an earlier run's entry.
		Logging::Entry e{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, Ƒ("DailyLoadAwait test message {}", ToIsoString(Clock::now())) };
		Log().Write( e );
		using enum Log::Proto::FileEntry::ValueCase;
		bool found{};
		//Query mode merges the unflushed buffer with the file, so this holds whether or not the write above happened to flush.
		for( let& fe : BlockAwait( App::DailyLoadAwait(Log()) ) )
			found = found || (fe.value_case()==kEntry && Protobuf::ToGuid(fe.entry().template_id())==e.Id());
		EXPECT_TRUE( found ) << "the entry just written is not in the merged buffer+file view";
	}

	TEST_F( LogTests, Archive ){
		let archiveFile = DayArchivePath( 1 );
		if( fs::exists(archiveFile) )
			fs::remove( archiveFile );
		let id = Round( 1, "Test message", 100 );
		DBG( "archiveFile: {}", archiveFile.string() );
		ASSERT_TRUE( WaitForFile(archiveFile) );
		vector<FileEntry> archived;
		ASSERT_NO_THROW( archived = records(archiveFile) );
		EXPECT_GE( count(archived, id), 1u );
		//The record layer's file:  a FileStart one generation up, then the daily file's mark, each string once, the entries.
		let head = Log::HeadOf( contents(archiveFile) );
		ASSERT_TRUE( head );
		EXPECT_GE( head->Start.generation(), 1u );
		ASSERT_TRUE( head->Merged );
		EXPECT_NE( head->Merged->daily(), 0 );
	}

	TEST_F( LogTests, ArchiveExternal ){
		let archiveFile = DayArchivePath( 2 );
		if( fs::exists(archiveFile) )
			fs::remove( archiveFile );
		let id = Round( 2, "External test message", 100, std::pair<uint32,uint32>{123,456} );
		ASSERT_TRUE( WaitForFile(archiveFile) );
		vector<FileEntry> archive;
		ASSERT_NO_THROW( archive = records(archiveFile) );
		optional<App::Log::Proto::LogEntryFile> external;
		for( let& r : archive ){
			if( r.has_entry() && r.entry().app_pk()==123 && r.entry().app_instance_pk()==456 && !external )
				external = r.entry();
		}
		ASSERT_TRUE( external );
		ASSERT_EQ( Protobuf::ToGuid(external->template_id()), id );
		EXPECT_EQ( stringValue(archive, id), "External test message" ) << "External entry's template string not archived.";
	}

	// Regression, two ways a round could write an entry it had already archived:
	//   1. the old ArchiveFileAwait::Save appended the fully-merged archive to the very file it had just merged from, so every
	//      round wrote back everything already on disk - archive.binpb grew ~x3.7 per round until it no longer parsed
	//      and aborted the suite.
	//   2. the round archived ProtoLog's unflushed buffer as well as the daily file, but deleted only the file, so an
	//      entry still buffered when a round ran was archived again as soon as the next flush wrote it to disk.  Timing
	//      dependent - it needed a flush already in flight when the entry was written, so it only flaked (release more
	//      often than debug).
	// Either way, a second round must not duplicate the first round's entries.
	TEST_F( LogTests, ArchiveReplacesFile ){
		let archiveFile = DayArchivePath( 3 );
		if( fs::exists(archiveFile) )
			fs::remove( archiveFile );
		//the archive is written asynchronously, so retry until `until` lands, then let the round quiesce: the round's
		//remaining entries are still arriving (and a later flush can start another round), so a count sampled the instant
		//an entry appears is still moving.
		auto archived = [&archiveFile]( const uuid& until )ι->vector<FileEntry>{
			vector<FileEntry> y;
			for( int i=0; i<100; ++i ){
				try{
					if( fs::exists(archiveFile) ){
						auto archive = records( archiveFile );
						if( count(archive, until) ){
							if( y.size()==archive.size() )//unchanged over the last interval - settled.
								return archive;
							y = move( archive );
						}
					}
				}
				catch( const Exception& )
				{}
				std::this_thread::sleep_for( 250ms );
			}
			return y;
		};
		let first = Round( 3, "ArchiveReplacesFile first", 200 );
		ASSERT_EQ( count(archived(first), first), 1u ) << "first round's entry not archived exactly once";
		let second = Round( 3, "ArchiveReplacesFile second", 200 );
		let after = archived( second );
		ASSERT_EQ( count(after, second), 1u ) << "second round's entry not archived exactly once";
		//exactly once, not "same as before": a round archives the daily file and nothing else, and holds that file's lock from the read until fs::remove - so an entry has one source, and no round can re-read what an earlier one archived.
		EXPECT_EQ( count(after, first), 1u ) << "the second round wrote the first round's entry again - archive.binpb was appended to, not replaced";
	}

	//#4: the string-dedup cache used to outlive the daily file a round deletes.  AddString suppresses a kStr whose id is
	//already cached, and a round builds its String table only from the kStr records still in the daily file - so a string
	//first emitted before a round was silently absent from every later archive, ArchiveQuery::find returned Str::Empty(),
	//and the log page rendered a blank message/file/function for every historical entry.  Two rounds a day apart sharing
	//one template text is the whole reproduction: the second round's id is cached, so its String never gets written.
	TEST_F( LogTests, ArchiveStringsSurviveRound ){
		constexpr sv text{ "ArchiveStringsSurviveRound shared template" };
		for( let d : {10u, 11u} )
			if( fs::exists(DayArchivePath(d)) )
				fs::remove( DayArchivePath(d) );
		//an entry and the strings it references are written by one rewrite, renamed in whole, so an archive that holds the
		//entry holds whatever strings that write carried - no settle loop needed, only a retry past the round's start.
		auto archivedWith = []( const fs::path& file, const uuid& id )ι->optional<vector<FileEntry>>{
			for( uint i=0; i<100; ++i ){
				try{
					if( fs::exists(file) ){
						auto archive = records( file );
						if( count(archive, id) )
							return archive;
					}
				}
				catch( const Exception& )
				{}
				std::this_thread::sleep_for( 250ms );
			}
			return nullopt;
		};

		let id = Round( 10, text, 200 );//both rounds share the text, so both share this md5 template id.
		let first = archivedWith( DayArchivePath(10), id );
		ASSERT_TRUE( first ) << "first round's entry never archived";
		ASSERT_EQ( stringValue(*first, id), string{text} );//sanity: the first round was never the broken one.

		ASSERT_EQ( Round(11, text, 200), id );
		let second = archivedWith( DayArchivePath(11), id );
		ASSERT_TRUE( second ) << "second round's entry never archived";
		EXPECT_EQ( stringValue(*second, id), string{text} ) << "the second round archived the entry with no String for its template - the dedup cache outlived the daily file the first round deleted";
	}

	//#3: _today used to be seeded from Clock::now(), so a service that started and stopped within one day never saw a day
	//change - _needsArchive was never set, nothing archived, and log.binpb accumulated across every restart cycle forever.
	//It is now seeded from the daily file, so a restart on a later day arms the round the previous run never ran.  These
	//construct their own ProtoLog over a scratch root rather than using the registered logger: the seeding happens exactly
	//once, in the constructor, so a restart is the only way to observe it.
	struct DailyFileDayTests : ::testing::Test{
	protected:
		fs::path _root;
		α SetUp()->void override{
			_root = Logging::GetLogger<App::ProtoLog>().Root()/"daily-file-day";
			fs::remove_all( _root );
			fs::create_directories( _root );
		}
		α TearDown()->void override{ fs::remove_all( _root ); }
		//delay PT24H so the scratch logger never flushes or arms a timer of its own - these assert the seed, not a round.
		α Make()ε->up<App::ProtoLog>{ return mu<App::ProtoLog>( jobject{{"path", _root.string()}, {"delay", "PT24H"}, {"timeZone", "America/New_York"}} ); }
		//content is irrelevant to the rule under test - the seed comes from the file's last-write time, never from a parse.
		α WriteDailyFile( TimePoint written )->void{
			let file = _root/"log.binpb";
			{ std::ofstream os{ file, std::ios::binary }; os << "unparsed"; }
			fs::last_write_time( file, Chrono::ToClock<fs::file_time_type::clock, Clock>(written) );//ToClock: from_sys is libc++-only, MSVC's file_clock has just from_utc.
		}
	};

	TEST_F( DailyFileDayTests, NoDailyFileSeedsToday ){
		let log = Make();
		EXPECT_EQ( log->Today(), Chrono::LocalYMD(Clock::now(), log->TimeZone()) );
	}

	TEST_F( DailyFileDayTests, StaleDailyFileSeedsItsOwnDay ){
		let written = Clock::now()-std::chrono::days{3};
		WriteDailyFile( written );
		let log = Make();
		let staleDay = Chrono::LocalYMD( written, log->TimeZone() );
		EXPECT_EQ( log->Today(), staleDay );//the restart that used to lose the round: seeded to today, every entry matched, nothing ever archived.
		EXPECT_NE( log->Today(), Chrono::LocalYMD(Clock::now(), log->TimeZone()) ) << "3 days is not a day change";
	}

	//a restart on the same day must not arm a round - the file is current and re-archiving it would split today's entries
	//across the daily file and today's archive for no reason.
	TEST_F( DailyFileDayTests, CurrentDailyFileSeedsToday ){
		WriteDailyFile( Clock::now() );
		let log = Make();
		EXPECT_EQ( log->Today(), Chrono::LocalYMD(Clock::now(), log->TimeZone()) );
	}

	//M5: with the daily file unwritable the flush fails and the whole batch is prepended, and nothing bounded what that grew to -
	//an O(n) memmove per prepend, for as long as the disk stayed unwritable, with a fresh Save (coroutine, lock, failing
	//IO::WriteAwait) started by *every* subsequent log line.
	TEST_F( DailyFileDayTests, AnUnwritableDailyFileTrimsToTheNewest ){
		fs::create_directories( _root/"log.binpb" );//a directory where the file belongs - every append fails, whatever the uid.
		//Destroyed normally since M9 gave ProtoLog a destructor - which this exercises as much as anything: the failure path arms a
		//timer, so tearing one down here is exactly the use-after-free M9 was about.
		let log = mu<App::ProtoLog>( jobject{{"path", _root.string()}, {"delay", "PT24H"}, {"timeZone", "America/New_York"}, {"maxBuffer", 40'000}} );

		constexpr uint count{ 2'000 };
		let text = []( uint i ){ return Ƒ("M5 cap probe {} - unique text, so each entry emits a string record of its own", i); };
		for( uint i=0; i<count; ++i )
			log->Write( Logging::Entry{SRCE_CUR, ELogLevel::Information, ELogTags::Test, text(i)} );

		EXPECT_LE( log->BufferSize(), 45'000u ) << "the buffer grew past its cap while the daily file was unwritable";
		ASSERT_GT( log->BufferSize(), 0u ) << "entries stopped being buffered at all";

		//The trim is by whole records, the newest kept.
		vector<App::Log::Proto::FileEntry> buffered;
		ASSERT_NO_THROW( buffered = log->Entries() );
		flat_set<uuid> templates;
		for( let& fe : buffered ){
			if( fe.value_case()==App::Log::Proto::FileEntry::kEntry )
				templates.emplace( Protobuf::ToGuid(fe.entry().template_id()) );
		}
		EXPECT_TRUE( templates.contains(Logging::Entry::GenerateId(text(count-1))) ) << "the newest entry was not among the ones kept";
		EXPECT_FALSE( templates.contains(Logging::Entry::GenerateId(text(0))) ) << "the oldest entry survived - the trim kept the wrong end";
	}

	//Touch reports whether the string's record still has to be written:  once per buffer, which Clear starts over.
	TEST( ProtoLogCacheTests, TouchEmitsOncePerBuffer ){
		App::ProtoLogCache cache;
		let id = Logging::Entry::GenerateId( "hot" );
		ASSERT_TRUE( cache.Touch(cache.Strings, id) ) << "a first use is not cached, so its record is emitted";
		EXPECT_FALSE( cache.Touch(cache.Strings, id) );
		EXPECT_TRUE( cache.Touch(cache.Args, id) ) << "the kinds are cached apart";
		cache.Clear();
		EXPECT_TRUE( cache.Touch(cache.Strings, id) ) << "a flush took the buffer, so the next run carries the string again";
	}

	//L1(a): Save moved the batch out of _toSave before it enqueued on the daily file's lock, so for as long as another holder kept
	//that lock - a round, another query - the batch was in neither the buffer nor the file, and a query that snapshotted the buffer
	//and then read the file found it in neither.  The window is the whole time the lock is held, not a few instructions, so holding
	//it here is the finding rather than a contrivance.
	TEST_F( DailyFileDayTests, AFlushWaitingOnTheDailyFileLockIsStillVisible ){
		let log = mu<App::ProtoLog>( jobject{{"path", _root.string()}, {"delay", "PT24H"}, {"timeZone", "America/New_York"}} );
		Logging::Entry marker{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, string{"L1 in-flight probe"} };
		{
			auto lock = log->TryLockDailyFile();//held for this scope: the flush below parks on it.
			ASSERT_TRUE( lock );
			log->Write( marker );
			//Past _delaySize, so the write triggers Save() - which runs inline to its first suspend, so by the time this loop ends
			//the batch has left _toSave and is parked on the lock.
			for( uint i=0; i<400 && log->BufferSize(); ++i )
				log->Write( Logging::Entry{SRCE_CUR, ELogLevel::Information, ELogTags::Test, Ƒ("L1 filler {}", i)} );
			ASSERT_EQ( log->BufferSize(), 0u ) << "no flush was triggered, so there is nothing in flight to see";

			bool found{};
			for( let& fe : log->Entries() )
				found = found || (fe.value_case()==Log::Proto::FileEntry::kEntry && Protobuf::ToGuid(fe.entry().template_id())==marker.Id());
			EXPECT_TRUE( found ) << "a batch waiting on the daily file's lock was in neither the buffer nor the file";
		}
	}

	//app-review4 #14:  while the daily file's lock is held, one flush waits for it, and what follows stays in the buffer, where the
	//cap counts it.  Each 8 KB used to park a flush of its own.
	TEST_F( DailyFileDayTests, WhatFollowsAWaitingFlushIsCapped ){
		constexpr uint cap{ 40'000 }, count{ 2'000 };
		let log = mu<App::ProtoLog>( jobject{{"path", _root.string()}, {"delay", "PT24H"}, {"timeZone", "America/New_York"}, {"maxBuffer", cap}} );
		let text = []( uint i ){ return Ƒ("waiting flush probe {} - unique text, so each entry emits a string record of its own", i); };
		let templates = []( const vector<FileEntry>& records ){
			flat_set<uuid> y;
			for( let& r : records ){
				if( r.has_entry() )
					y.emplace( Protobuf::ToGuid(r.entry().template_id()) );
			}
			return y;
		};
		Logging::Capture said{ ELogLevel::Information };
		let lines = [&]( ELogLevel level, sv part ){
			return said.Find( [&]( const Logging::Entry& e ){ return e.Level==level && e.Message().contains(log->DailyFile().string()) && e.Message().contains(part); } ).size();
		};
		flat_set<uuid> kept;
		{
			let lock = log->TryLockDailyFile();
			ASSERT_TRUE( lock );
			for( uint i=0; i<count; ++i )
				log->Write( Logging::Entry{SRCE_CUR, ELogLevel::Information, ELogTags::Test, text(i)} );
			let records = log->Entries();
			uint bytes{};
			for( let& r : records )
				bytes += r.ByteSizeLong();
			EXPECT_LE( bytes, cap+10'000 ) << "the flushes that wait hold what the cap never counted";
			kept = templates( records );
			EXPECT_TRUE( kept.contains(Logging::Entry::GenerateId(text(0))) ) << "the waiting flush lost its batch";
			EXPECT_TRUE( kept.contains(Logging::Entry::GenerateId(text(count-1))) ) << "the newest entry was not among the ones kept";
			EXPECT_EQ( lines(ELogLevel::Warning, "dropping the oldest"), 1u );
		}
		ASSERT_TRUE( waitUntil([&]{ return !log->BufferSize() && (bool)log->TryLockDailyFile(); }) ) << "what waited behind the flush needs another entry to be written";
		EXPECT_EQ( templates(records(log->DailyFile())), kept );
		EXPECT_EQ( lines(ELogLevel::Information, "were dropped"), 1u );
	}

	TEST_F( DailyFileDayTests, TheTimerStartsNoFlushBesideAWaitingOne ){
		let log = mu<App::ProtoLog>( jobject{{"path", _root.string()}, {"delay", "PT0.05S"}, {"timeZone", "America/New_York"}} );
		let first = Logging::Entry{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, string{"timer flush probe 1"} };
		let second = Logging::Entry{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, string{"timer flush probe 2"} };
		{
			let lock = log->TryLockDailyFile();
			ASSERT_TRUE( lock );
			log->Write( first );
			ASSERT_TRUE( waitUntil([&]{ return !log->BufferSize(); }) ) << "the timer flushed nothing";
			log->Write( second );
			EXPECT_FALSE( waitUntil([&]{ return !log->BufferSize(); }, 500ms) ) << "a second flush left the buffer to wait on the lock";
			EXPECT_EQ( count(log->Entries(), first.Id())+count(log->Entries(), second.Id()), 2u );
		}
		ASSERT_TRUE( waitUntil([&]{ return !log->BufferSize() && (bool)log->TryLockDailyFile(); }) );
		let all = records( log->DailyFile() );
		EXPECT_EQ( count(all, first.Id()), 1u );
		EXPECT_EQ( count(all, second.Id()), 1u );
	}

	//A size flush after StopTimer ran on an executor that could already be gone:  its write never resumed, and ~ProtoLog waited for
	//it until the shutdown watchdog ended Jde.App.Tests with every test passed.  Once stopped, the buffer waits for Shutdown.
	TEST_F( DailyFileDayTests, NoSizeFlushOnceStopped ){
		let log = Make();
		log->StopTimer();
		for( uint i=0; i<400; ++i )
			log->Write( Logging::Entry{SRCE_CUR, ELogLevel::Information, ELogTags::Test, Ƒ("stopped filler {}", i)} );
		ASSERT_GT( log->BufferSize(), 8096u ) << "past the size trigger, and nothing flushed";
		log->Shutdown( false, SRCE_CUR );
		EXPECT_EQ( log->BufferSize(), 0u );
		std::error_code ec;
		EXPECT_GT( fs::file_size(log->DailyFile(), ec), 0u ) << "Shutdown wrote the buffer:  " << ec.message();
	}

	//M9: ProtoLog had no destructor, so tearing one down with its flush timer armed left StartTimer's continuation pointing at
	//freed memory - the cancelled wait completes on the io thread and resumes into it.  ASan reported it as a heap-use-after-free
	//in DurationTimer::await_resume about `delay` after the write.  A short delay so the timer is genuinely in flight, and a loop
	//so the destructor is exercised against a live one repeatedly rather than once.
	TEST_F( DailyFileDayTests, DestructorOutlastsTheFlushTimer ){
		for( uint i=0; i<20; ++i ){
			let log = mu<App::ProtoLog>( jobject{{"path", (_root/std::to_string(i)).string()}, {"delay", "PT0.2S"}, {"timeZone", "America/New_York"}} );
			log->Write( Logging::Entry{SRCE_CUR, ELogLevel::Information, ELogTags::Test, Ƒ("M9 destructor probe {}", i)} );//arms the timer.
		}
		SUCCEED() << "20 build/write/tear-down cycles with a timer armed, clean under ASan";
	}

	//#7: _dailyFileStart is what LogQLAwait's read-local check (`!end || *end > DailyFileStart()`) consults to decide
	//whether today's log can hold anything in range.  It has to be a *lower* bound on everything reachable locally - the
	//daily file and the unflushed buffer both - because reading a file with nothing in range costs one read, while skipping
	//one that does costs the entries.  The seeding cases need no writes, so they reuse the scratch-logger harness.
	struct DailyFileStartTests : DailyFileDayTests{};

	TEST_F( DailyFileStartTests, NoDailyFileStartsAtMax ){
		EXPECT_EQ( Make()->DailyFileStart(), TimePoint::max() );//nothing local at all - the one case where skipping is right.
	}

	TEST_F( DailyFileStartTests, ExistingDailyFileClaimsTheWidestBound ){
		WriteDailyFile( Clock::now() );
		EXPECT_EQ( Make()->DailyFileStart(), TimePoint::min() ) << "a file left by a previous run holds entries of unknown age - a bounded query has to read it";
	}

	//The bug proper.  A flush moves entries out of the buffer and into the daily file; both are local, so the bound must
	//survive it.  Parking it at max() made `*_endTime > max` false for every finite bound, so a query with any time filter
	//skipped the whole of today's log and answered out of the archives alone.
	TEST_F( LogTests, DailyFileStartSurvivesFlush ){
		//Retried, because one thing legitimately does release the bound: an archive round.  The tests above leave 2025-dated
		//entries behind, so the first flush here can find _needsArchive still armed, drain, and correctly reset to max() -
		//after which the filler still to come lowers it past `when`.  That is the fix working, not failing.  A retry is
		//sound rather than a way of hiding flakiness: the bug it guards is deterministic per flush, so before the fix every
		//attempt fails, and the round can only intervene once because the drain clears the flag.
		//The same round, or one still running from the test before, removes the daily file, and the filler's flushes then
		//make another, which can stay smaller than the one removed:  a flush is told by the file's FileStart as well as its size.
		auto mark = [this]{//the daily file's size, and its FileStart's ts, which names it:  0 until it has a whole FileStart.
			let bytes = contents( Log().DailyFile() );
			let head = Log::HeadOf( bytes );
			return std::pair<uint,int64_t>{ bytes.size(), head ? head->Start.ts() : 0 };
		};
		bool held{};
		for( uint attempt=0; attempt<5 && !held; ++attempt ){
			let when = Clock::now();
			let before = mark();
			//by size, not by waiting out /logging/proto/delay (PT1M in App.Tests.jsonnet); _delaySize is 8096 bytes.  All
			//dated now, so nothing here arms a round of its own.
			for( uint i=0; i<400; ++i )
				Log().Write( Logging::Entry{SRCE_CUR, ELogLevel::Information, ELogTags::Test, Ƒ("DailyFileStartSurvivesFlush {} filler {}", attempt, i)} );
			bool flushed{};
			for( uint i=0; i<100 && !flushed; ++i ){
				let now = mark();
				flushed = now.second && (now.second!=before.second || now.first>before.first);
				if( !flushed )
					std::this_thread::sleep_for( 50ms );
			}
			ASSERT_TRUE( flushed ) << "no flush landed - the filler did not exceed _delaySize";
			//T7: sampled across a window once the flush has landed, not once at the instant it does.  The bug parks the bound
			//on the executor thread in the statement after the write that grows the file, so a single sample taken the moment
			//the size changes can be read *before* the park and see the bound the fix would have left - a green that says
			//nothing about which version is running.  One sample catching it released is the failure, and nothing lowers it
			//again once this attempt's filler is written, so a window can only add detections, never take one away.
			held = true;
			for( uint i=0; i<25 && held; ++i ){
				let start = Log().DailyFileStart();//one read: two calls could straddle a flush and compare different values.
				held = start!=TimePoint::max() && start<=when;
				std::this_thread::sleep_for( 10ms );
			}
		}
		EXPECT_TRUE( held ) << "a flush released the bound - it moves entries from the buffer into the daily file, and both are local, so every time-bounded logs() query would now skip the daily file";
	}

	//#9: the attribution check read ProgramPK/InstancePK, which nothing ever assigned - indeterminate, so any forwarded
	//entry whose ids happened to match the garbage was silently written as one of ours, without its app_pk/app_instance_pk,
	//differently on every process start.  They hold this process's own pks now.
	TEST_F( LogTests, ForwardedEntryAttribution ){
		constexpr App::ProgramPK app{ 4242 };
		constexpr App::ProgInstPK inst{ 8484 };
		//unique per run: the read below covers the daily file, which outlives the suite, and an earlier run's entry for the
		//same text would answer for this one - including a run from before the fix, whose answers were the wrong ones.
		let run = ToIsoString( Clock::now() );
		using Attribution = std::pair<int32,int32>;//app_pk, app_instance_pk:  {0,0} is one of our own entries.
		//via DailyLoadAwait, not Log().Entries(): the buffer alone loses the entry whenever the write that added it crossed
		//_delaySize and flushed, which is a coin toss depending on how full the earlier tests left the buffer.  Query mode
		//merges the buffer with the file, so the entry is found either way.
		auto write = [this,&run]( App::ProgramPK a, App::ProgInstPK i, sv what )ε->optional<Attribution>{
			Logging::Entry e{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, Ƒ("ForwardedEntryAttribution {} {}", what, run) };
			Log().Write( {e, a, i} );
			for( let& fe : BlockAwait( App::DailyLoadAwait(Log()) ) ){
				if( fe.has_entry() && Protobuf::ToGuid(fe.entry().template_id())==e.Id() )
					return Attribution{ fe.entry().app_pk(), fe.entry().app_instance_pk() };
			}
			return nullopt;
		};
		EXPECT_EQ( write(app, inst, "unset"), (Attribution{app, inst}) ) << "with our own pks unset nothing forwarded is ours";
		Log().SetAppPKs( app, inst );
		EXPECT_EQ( write(app, inst, "self"), (Attribution{0, 0}) ) << "both pks match - one of our own entries coming back";
		EXPECT_EQ( write(app, inst+1, "sibling"), (Attribution{app, inst+1}) ) << "another instance of the same program is not us - matching the program pk alone must not drop attribution";
		EXPECT_EQ( write(0, inst, "unattributed"), (Attribution{0, 0}) ) << "no app pk to preserve";
		Log().SetAppPKs( 0, 0 );//the fixture shares the process-wide logger.
	}

	//#13(c): the archive-read lambda in the old ArchiveLoadAwait::LoadArchives was marked ι but calls Protobuf::Deserialize and
	//ArchiveQuery::Append, both ε.  One corrupt or truncated archive.binpb - a torn write, a file left half-written by a
	//killed process - took the whole process down with std::terminate instead of failing the query that read it.
	TEST_F( LogTests, CorruptArchiveFailsTheQueryNotTheProcess ){
		let dir = CorruptDir();//a day of its own; ArchiveDayFiles() skips directories that are not a valid date.
		fs::create_directories( dir );
		{
			std::ofstream os{ dir/"archive.binpb", std::ios::binary };
			os << "not a protobuf";
		}
		//removed however this exits - every other test in the suite reads the archives too, and the tree outlives the run.
		//SetUp sweeps it too, for the exits that run no destructor at all - which is the very failure this pins.
		absl::Cleanup cleanup = [dir]{ std::error_code ec; fs::remove_all( dir, ec ); };
		//T4: the exception, not EXPECT_ANY_THROW.  A QL parse error, a renamed view, a read that fails for any other reason
		//- all of them are throws, and under any of them this reports green while the terminate it exists for goes unguarded.
		//What it has to be is the read of that file refusing it as no archive of the record layer's, which names the layer.
		try{
			//no limit, so IsComplete() is false and LogQLAwait walks every archive file, this one included.
			BlockAwait( App::LogQLAwait{move(QL::Parse(string{"logs{ entries{templateId time} }"}, {}, {}).Queries()[0])} );
			ADD_FAILURE() << "the corrupt archive was read without complaint";
		}
		catch( const Jde::Exception& e ){
			EXPECT_NE( string{e.what()}.find("record layer"), string::npos ) << "it threw, but not on the corrupt archive: " << e.what();
		}
		catch( const std::exception& e ){
			ADD_FAILURE() << "expected a Jde::Exception from the archive read, got: " << e.what();
		}
	}

	TEST_F( LogTests, GraphQL ){
		let now = ToIsoString( Clock::now() );
		Logging::Entry eNow{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, string{now} };
		Logging::Entry eHour{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, ToIsoString(eNow.Time - 1h) };
		eHour.Time = eNow.Time - 1h;
		TRACE( "prev.Time: {}, id: {}", ToIsoString(eHour.Time), Jde::ToString(eHour.Id()) );
		Log().Write( eHour );
		const string start{ ToIsoString(eHour.Time+1s) };
		TRACE( "filter: time: {}, id: {}", start, Jde::ToString(eNow.Id()) );
		Log().Write( eNow );
		constexpr auto q = "logs( time: {gt: $start} ){ entries{templateId args level tags line time userId fileId functionId} strings{id value} }";
		jobject vars{ {"start", start} };
		let logs = BlockAwait( App::LogQLAwait{move(QL::Parse(q, vars, {}).Queries()[0])} );
		optional<jobject> jNow;
		for( let& log : logs.at("entries").as_array() ){
			let id = ToUuid( log.at("templateId").as_string() );
			if( id==eNow.Id() )
				jNow = log.as_object();
			ASSERT_FALSE( id==eHour.Id() ) << "Found hour log entry which should be excluded.";
		}
		ASSERT_TRUE( jNow );
	}

	//#5: the daily-file overload of ArchiveQuery::Append filtered each entry before populating the string maps, but Test()
	//resolves "text"/"message"/"args" through those very maps - so every entry was compared against "" and any such filter
	//returned nothing from today's log.  Nothing surviving meant nothing was ever added, so it could not self-correct.
	//The time filter in GraphQL above never caught it: time is read off the entry, not out of a map.
	TEST_F( LogTests, DailyFileStringFilter ){
		//unique per run: the daily file and the archives outlive the suite, so a fixed marker would match older entries too.
		let marker = Ƒ( "DailyFileStringFilter {}", ToIsoString(Clock::now()) );
		Logging::Entry e{ SRCE_CUR, ELogLevel::Information, ELogTags::Test, string{marker} };
		Log().Write( e );
		//no time filter, so LogQLAwait reads the daily file (buffer included) - this is the ArchiveQuery(Filter&,...) path.
		constexpr auto q = "logs( text: {eq: $text} ){ entries{templateId time} }";
		jobject vars{ {"text", marker} };
		let logs = BlockAwait( App::LogQLAwait{move(QL::Parse(q, vars, {}).Queries()[0])} );
		uint matched{};
		for( let& log : logs.at("entries").as_array() )
			matched += ToUuid( log.at("templateId").as_string() )==e.Id();
		EXPECT_EQ( matched, 1u ) << "a text filter found nothing in the daily file - Append tested entries against string maps it had not filled yet";
	}


	//web-review4 #19:  refused before a file is read, and the caller's mistake, not the query's failure.
	TEST_F( LogTests, AnUnknownLevelIsABadRequest ){
		try{
			BlockAwait( App::LogQLAwait{move(QL::Parse(string{R"(logs( level:"error" ){ entries{templateId} })"}, {}, {}).Queries()[0])} );
			ADD_FAILURE() << "taken";
		}
		catch( const Jde::Exception& e ){
			EXPECT_EQ( e.HttpStatus(), EHttpStatus::BadRequest ) << e.what();
		}
	}

	//#309: the daily file is the record layer's - a FileStart, then a run per flush ending in a checkpoint, no length before
	//any record - and holds each string its entries name once, so a read of the whole file resolves its entries.
	//Scratch loggers over a root of their own, as DailyFileDayTests, with a short delay so the timer flushes.
	struct DailyFileLayerTests : DailyFileDayTests{
	protected:
		//Every entry keeps its source:  these tests tell entries apart by line.  Every day is kept whole too, but by settings'
		//leave:  they archive days of 2025, which the default retention would remove and the default trim would thin.
		α Make( sv delay, jobject settings={{"retention", nullptr}} )ε->up<App::ProtoLog>{
			let every = jobject{ {"default", "Trace"} };
			settings.emplace( "trim", nullptr );
			for( auto&& [key, value] : jobject{{"path", _root.string()}, {"delay", string{delay}}, {"timeZone", "America/New_York"}, {"file", every}, {"function", every}} )
				settings[key] = value;
			return mu<App::ProtoLog>( settings );
		}
		α File()Ι->fs::path{ return _root/"log.binpb"; }
		α Size()Ι->uint{ std::error_code ec; return fs::exists(File(), ec) ? (uint)fs::file_size(File(), ec) : 0; }
		//A write, and the flush that lands it:  the file has grown.
		α Flush( App::ProtoLog& log, const Logging::Entry& e )ι->bool{
			let before = Size();
			log.Write( e );
			return waitUntil( [&]{ return Size()>before; } );
		}
		α Scan()Ε->IO::Records::Scanned{
			IO::Records::Decoder<FileEntry> decoder;
			return IO::Records::ScanNow( ms<IO::OpenFile>(File()), Log::StartField, Log::CheckpointField, decoder );
		}
		//Whether every string a run's entries name is in the run.
		Ω SelfContained( const vector<FileEntry>& run )ι->bool{
			flat_set<uuid> strings;
			for( let& r : run ){
				if( r.has_str() )
					strings.emplace( Protobuf::ToGuid(r.str().id()) );
			}
			bool y{ true };
			for( let& r : run ){
				if( r.has_entry() )
					ForEachStringId( r.entry(), [&]( EStringKind, const string& idBytes ){ y = y && strings.contains( Protobuf::ToGuid(idBytes) ); } );
			}
			return y;
		}
	};

	//app-review4 #20:  the trim cut the buffer at a byte, and with the oldest entries went the strings they were the first to name,
	//those of entries that stayed among them, which then read as empty text.
	TEST_F( DailyFileLayerTests, TheTrimKeepsTheStringsOfWhatItKeeps ){
		auto log = Make( "PT24H", {{"retention", nullptr}, {"maxBuffer", 40'000}} );
		log->StopTimer();//no flush:  the buffer only grows.
		let now = Clock::now();
		uint line{};
		let next = [&]( string text, vector<Logging::Argument> args={} ){ ++line; return entry( now+milliseconds{line}, ELogLevel::Information, line, move(text), move(args) ); };
		let shared = [&]{ return next( "trim shared {}", {"argument"} ); };
		//until the first trim, or past `bytes`.
		let fill = [&]( uint bytes )->bool{
			for( uint was{}, size=log->BufferSize(); size>=was && size<bytes; size=log->BufferSize() ){
				was = size;
				log->Write( next(Ƒ("trim filler {} - unique text, so each has a string of its own", line)) );
			}
			return log->BufferSize()>=bytes;
		};
		let first = shared();
		log->Write( first );
		ASSERT_TRUE( fill(30'000) );
		log->Write( shared() );//in the newer half, with no string of its own to write.
		ASSERT_FALSE( fill(50'000) ) << "no trim";

		let trimmed = log->Entries();
		EXPECT_EQ( count(trimmed, first.Id()), 1u );
		EXPECT_TRUE( SelfContained(trimmed) ) << "an entry that stayed names a string that went";
		uint bytes{};
		for( let& r : trimmed )
			bytes += r.ByteSizeLong();
		EXPECT_EQ( bytes, log->BufferSize() );
		EXPECT_LE( bytes, 20'000u );
		EXPECT_GT( bytes, 19'000u ) << "more went than had to";

		ASSERT_TRUE( fill(30'000) );
		ASSERT_FALSE( fill(50'000) );
		let again = log->Entries();
		EXPECT_EQ( count(again, first.Id()), 0u );
		EXPECT_FALSE( std::ranges::any_of(again, [&](let& r){ return r.has_str() && Protobuf::ToGuid(r.str().id())==first.Id(); }) ) << "a string nothing names any more";

		log->Write( next("trim large {}", {string(30'000, 'a')}) );//over half the cap by itself.
		let large = log->Entries();
		EXPECT_EQ( count(large, Logging::Entry::GenerateId("trim large {}")), 1u );
		EXPECT_TRUE( SelfContained(large) );
		EXPECT_LE( log->BufferSize(), 40'000u );

		log->Shutdown( false, SRCE_CUR );
		let file = Log::ParseRecords( contents(File()), File() );
		EXPECT_EQ( count(file, Logging::Entry::GenerateId("trim large {}")), 1u );
		EXPECT_TRUE( SelfContained(file) );
	}

	TEST_F( DailyFileLayerTests, TheDailyFileIsTheRecordLayers ){
		let log = Make( "PT0.2S" );
		let a = entry( Clock::now(), ELogLevel::Information, 1, "layer {}", {"a"} );
		let b = entry( a.Time+1s, ELogLevel::Information, 2, "layer {}", {"b"} );//the same template, a second time.
		ASSERT_TRUE( Flush(*log, a) );
		ASSERT_TRUE( Flush(*log, b) );
		let bytes = contents( File() );
		EXPECT_NE( (uint8_t)bytes[0], 0u ) << "a length precedes the first record";
		let first = IO::Records::Cursor{ bytes, 0 }.Next();
		FileEntry start;
		ASSERT_TRUE( first && start.ParseFromArray(first->Frame.data(), (int)first->Frame.size()) );
		EXPECT_TRUE( start.has_file_start() ) << "the file doesn't open with Log.proto's file_start";
		let scanned = Scan();
		EXPECT_EQ( scanned.Stop, EStop::End );
		EXPECT_EQ( scanned.Size, bytes.size() );
		ASSERT_EQ( scanned.Runs.size(), 2u ) << "a flush is a run";
		let all = Log::ParseRecords( bytes, File() );
		EXPECT_TRUE( SelfContained(all) ) << "an entry names a string the file doesn't hold";
		EXPECT_EQ( stringCount(all, a.Id()), 1u ) << "the second run wrote the template the first holds";
		EXPECT_EQ( count(all, a.Id()), 2u );
		let loaded = BlockAwait( App::DailyLoadAwait(*log) );
		EXPECT_EQ( count(loaded, a.Id()), 2u );
		EXPECT_EQ( stringValue(loaded, a.Id()), "layer {}" ) << "a query doesn't resolve the second run's entry";
	}

	//A process that opens a daily file another left knows its strings from the scan, and doesn't write them again.
	TEST_F( DailyFileLayerTests, AProcessRestartDoesntWriteTheFilesStringsAgain ){
		let a = entry( Clock::now(), ELogLevel::Information, 1, "restart {}", {"a"} );
		let b = entry( a.Time+1s, ELogLevel::Information, 2, "restart {}", {"b"} );
		{
			let log = Make( "PT0.2S" );
			ASSERT_TRUE( Flush(*log, a) );
		}
		let log = Make( "PT0.2S" );
		ASSERT_TRUE( Flush(*log, b) );
		let all = records( File() );
		EXPECT_EQ( stringCount(all, a.Id()), 1u ) << "the template was written again after the restart";
		EXPECT_EQ( count(all, a.Id()), 2u );
	}

	//A daily file removed under the process starts over:  its runs write the strings the old file held, the first's and
	//the ones after it.
	TEST_F( DailyFileLayerTests, ARemovedDailyFileStartsOverWithItsStrings ){
		let log = Make( "PT0.2S" );
		let a = entry( Clock::now(), ELogLevel::Information, 1, "removed {}", {"a"} );
		let x = entry( a.Time+1s, ELogLevel::Information, 2, "only the old file at first {}", {"x"} );
		let b = entry( a.Time+2s, ELogLevel::Information, 3, "removed {}", {"b"} );
		let c = entry( a.Time+3s, ELogLevel::Information, 4, "only the old file at first {}", {"c"} );
		ASSERT_TRUE( Flush(*log, a) );
		ASSERT_TRUE( Flush(*log, x) );
		fs::remove( File() );
		ASSERT_TRUE( Flush(*log, b) );
		ASSERT_TRUE( Flush(*log, c) );
		let all = records( File() );
		EXPECT_EQ( count(all, a.Id()), 1u );
		EXPECT_EQ( stringValue(all, a.Id()), "removed {}" ) << "the new file's first run lacks the template the removed one held";
		EXPECT_EQ( stringValue(all, x.Id()), "only the old file at first {}" ) << "a later run lacks a template only the removed file held";
		EXPECT_TRUE( SelfContained(all) );
	}

	//The ids a file holds are bounded:  past its cap the least recently used half goes, and is written again if named.
	TEST( FileStringsTests, KeepsTheMostRecentlyUsedUpToItsCap ){
		let id = []( uint i ){ return Logging::Entry::GenerateId( std::to_string(i) ); };
		Log::FileStrings strings;
		strings.Add( id(0) );
		for( uint i=1; i<=Log::FileStrings::Cap; ++i ){
			strings.Add( id(i) );
			if( i%1000==0 )
				EXPECT_TRUE( strings.Holds(id(0)) );
		}
		EXPECT_LE( strings.Size(), Log::FileStrings::Cap );
		EXPECT_TRUE( strings.Holds(id(0)) ) << "the most recently used was forgotten";
		EXPECT_FALSE( strings.Holds(id(1)) ) << "the least recently used was kept";
		EXPECT_TRUE( strings.Holds(id(Log::FileStrings::Cap)) );
	}

	//A daily file torn inside its last append:  a query serves the whole records before the tear, the tear is reported,
	//the file is kept, and the next append drops the torn bytes and writes the salvaged records again.
	TEST_F( DailyFileLayerTests, ATornDailyFileLosesOnlyTheTornRecord ){
		let e1 = entry( Clock::now()-3s, ELogLevel::Information, 1, "torn {}", {"one"} );
		let e2 = entry( Clock::now()-2s, ELogLevel::Information, 2, "torn {}", {"two"} );
		let e3 = entry( Clock::now()-1s, ELogLevel::Information, 3, "torn {}", {"three"} );
		string bytes;
		Log::Appender first{ bytes, 0 };
		IO::Proto::FileStart start;
		start.set_ts( 1 );
		first.Start( start );
		for( auto& r : fileEntries({e1}) )
			first.Add( move(r) );
		first.Seal();
		Log::Appender second{ bytes, 0 };
		for( auto& r : fileEntries({e2, e3}) )
			second.Add( move(r) );
		let torn = bytes.substr( 0, bytes.size()-3 );//inside e3, the append's last record, before its checkpoint.
		save( File(), torn );
		Logging::Capture warnings{ ELogLevel::Warning };
		Logging::ClearMemory();

		let log = Make( "PT0.2S" );
		let loaded = BlockAwait( App::DailyLoadAwait(*log) );
		uint lines[4]{};
		for( let& r : loaded ){
			if( r.has_entry() && r.entry().line()<4 )
				++lines[r.entry().line()];
		}
		EXPECT_EQ( lines[1], 1u );
		EXPECT_EQ( lines[2], 1u ) << "the whole record before the tear was lost with the torn append";
		EXPECT_EQ( lines[3], 0u ) << "the torn record was served";
		EXPECT_EQ( stringValue(loaded, Logging::Entry::GenerateId("two")), "two" );
		let warned = Logging::Find( [this]( const Logging::Entry& e ){ return e.Level>=ELogLevel::Warning && e.Message().contains(File().string()); } );
		EXPECT_GE( warned.size(), 1u ) << "the tear went unreported";
		EXPECT_EQ( Size(), torn.size() ) << "a read changed the file";

		let e4 = entry( Clock::now(), ELogLevel::Information, 4, "torn {}", {"four"} );
		log->Write( e4 );
		ASSERT_TRUE( waitUntil([&]{ return Scan().Runs.size()==2; }) ) << "no append landed";//not the size:  the torn tail is cut before the append is written.
		let scanned = Scan();
		EXPECT_EQ( scanned.Stop, EStop::End ) << "the append left the torn bytes";
		EXPECT_EQ( scanned.Size, Size() );
		let after = records( File() );
		uint after4[5]{};
		for( let& r : after ){
			if( r.has_entry() && r.entry().line()<5 )
				++after4[r.entry().line()];
		}
		EXPECT_EQ( after4[1], 1u );
		EXPECT_EQ( after4[2], 1u ) << "the salvaged record wasn't written again";
		EXPECT_EQ( after4[3], 0u );
		EXPECT_EQ( after4[4], 1u );
	}

	//The first append to a new daily file fails part-way, its records whole and its checkpoint cut.  Nothing was committed
	//at 0, so the retry's Verify refuses the bytes and the file is scanned again.  The records it finds torn are the batch
	//the flush put back in the buffer:  salvaging them as well wrote each twice.
	TEST_F( DailyFileLayerTests, AFailedFirstAppendIsWrittenOnceByItsRetry ){
		let e1 = entry( Clock::now()-2s, ELogLevel::Information, 1, "failed {}", {"one"} );
		let e2 = entry( Clock::now()-1s, ELogLevel::Information, 2, "failed {}", {"two"} );
		auto open = [this]( const Log::DailyFile& was ){
			Log::Opening opening{ File(), was };
			while( opening.Next()==Log::ENext::More )
				IO::Records::FeedNow( opening );
			return opening.Take();
		};
		auto file = open( {} );
		let failed = file.Prepare( fileEntries({e1, e2}) );
		save( File(), sv{failed.Bytes}.substr(0, failed.Bytes.size()-3) );//inside the run's checkpoint.
		EXPECT_THROW( file.Prepare(fileEntries({e1, e2})), IO::IOException );
		ASSERT_FALSE( file.Opened );

		file = open( file );
		EXPECT_TRUE( file.Salvaged.empty() ) << "the failed append's records were salvaged, though the buffer holds them again";
		auto retry = file.Prepare( fileEntries({e1, e2}) );
		save( File(), contents(File()).substr(0, retry.Offset)+retry.Bytes );
		file.Commit( move(retry) );
		uint lines[3]{};
		for( let& r : records(File()) ){
			if( r.has_entry() && r.entry().line()<3 )
				++lines[r.entry().line()];
		}
		EXPECT_EQ( lines[1], 1u );
		EXPECT_EQ( lines[2], 1u );
	}

	//#235: a round that fails at day k is tried again by the next flush, and doesn't write days before k a second time.
	TEST_F( DailyFileLayerTests, ARoundThatFailsAtADayIsRetriedWithoutDuplicates ){
		let log = Make( "PT0.2S" );
		let five = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		let six = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{6}} );
		let obstruction = fs::path{ six }.concat( ".tmp" );
		fs::create_directories( obstruction );//a directory where day 6's temp file goes:  its write fails.
		let e5 = entry( Chrono::ToTimePoint(2025, 3, 5, 12), ELogLevel::Information, 5, "day five" );
		let e6 = entry( Chrono::ToTimePoint(2025, 3, 6, 12), ELogLevel::Information, 6, "day six" );
		log->Write( e5 );
		log->Write( e6 );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(five); }) );
		//the round ends at day 6:  it lets the daily file's lock go.
		ASSERT_TRUE( waitUntil([&]{ return (bool)log->TryLockDailyFile(); }) );
		EXPECT_FALSE( fs::exists(six) );
		EXPECT_TRUE( fs::exists(File()) ) << "the daily file was removed with a day unarchived";
		EXPECT_EQ( count(records(five), e5.Id()), 1u );
		let fiveWritten = fs::last_write_time( five );
		let fiveSize = fs::file_size( five );
		fs::remove_all( obstruction );
		//the retry:  a flush on the same day as the last entry, so only the re-arm brings the round.
		let again = entry( Chrono::ToTimePoint(2025, 3, 6, 13), ELogLevel::Information, 7, "day six again" );
		log->Write( again );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(six); }) );
		ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()); }) ) << "the retried round didn't remove the daily file";
		EXPECT_EQ( fs::last_write_time(five), fiveWritten ) << "day 5 was written a second time";
		EXPECT_EQ( fs::file_size(five), fiveSize );
		EXPECT_EQ( count(records(five), e5.Id()), 1u );
		let sixth = records( six );
		EXPECT_EQ( count(sixth, e6.Id()), 1u );
		EXPECT_EQ( count(sixth, again.Id()), 1u );
		//the file the round removed held the template:  the next file writes it again.
		let after = entry( Chrono::ToTimePoint(2025, 3, 6, 14), ELogLevel::Information, 8, "day six again" );
		ASSERT_TRUE( Flush(*log, after) );
		EXPECT_EQ( stringValue(records(File()), after.Id()), "day six again" ) << "the new daily file lacks the template the archived one held";
	}

	//A round that fails waits out its backoff, Delay() the first time:  a flush before then leaves it alone, so a cause
	//that lasts doesn't have every flush read the daily file again.  With the timer an hour off, only the size trigger
	//flushes.
	TEST_F( DailyFileLayerTests, AFailedRoundWaitsOutItsBackoff ){
		let log = Make( "PT1H" );
		let five = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		let six = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{6}} );
		let obstruction = fs::path{ six }.concat( ".tmp" );
		fs::create_directories( obstruction );//a directory where day 6's temp file goes:  its write fails.
		auto fill = [&]( uint32_t from ){//past the size trigger, on day 6.
			for( uint32_t i=from; i<from+400; ++i )
				log->Write( entry(Chrono::ToTimePoint(2025, 3, 6, 12)+std::chrono::milliseconds{i}, ELogLevel::Information, i, "backoff {}", {std::to_string(i)}) );
		};
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 5, 12), ELogLevel::Information, 5, "day five") );
		fill( 1000 );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(five); }) );
		ASSERT_TRUE( waitUntil([&]{ return (bool)log->TryLockDailyFile(); }) );
		ASSERT_FALSE( fs::exists(six) );
		fs::remove_all( obstruction );

		let before = Size();
		fill( 2000 );
		ASSERT_TRUE( waitUntil([&]{ return Size()>before; }) ) << "no flush landed";
		EXPECT_FALSE( waitUntil([&]{ return fs::exists(six); }, 1s) ) << "a flush inside the backoff ran the round again";
		EXPECT_TRUE( fs::exists(File()) );
	}

	//A refused daily file that is repaired in place, emptied here, is scanned again by the next flush, which writes to it.
	TEST_F( DailyFileLayerTests, ARefusedDailyFileRepairedInPlaceIsWrittenAgain ){
		save( File(), "not a protobuf" );//another program's:  the scan refuses it.
		let log = Make( "PT0.2S" );
		EXPECT_TRUE( BlockAwait(App::DailyLoadAwait(*log)).empty() );//its open:  the process holds the file refused.
		fs::resize_file( File(), 0 );
		let e = entry( Clock::now(), ELogLevel::Information, 1, "written once repaired" );
		log->Write( e );
		ASSERT_TRUE( waitUntil([&]{ return Size()>0 && (bool)log->TryLockDailyFile(); }) ) << "the repaired file is still refused";
		let all = records( File() );
		EXPECT_EQ( count(all, e.Id()), 1u );
		EXPECT_EQ( stringValue(all, e.Id()), "written once repaired" ) << "the rescan left the strings the refused file held";
	}

	//A day's archive that isn't the record layer's, any garbage file, is left as it is:  the round drops the day's
	//entries with an error, as the historian drops records for a file it leaves alone, archives the other days and
	//removes the daily file, so a bad day holds nothing else back.
	TEST_F( DailyFileLayerTests, AGarbageArchiveDropsItsDaysEntries ){
		let five = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		let six = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{6}} );
		fs::create_directories( five.parent_path() );
		save( five, "not a protobuf" );
		Logging::Capture errors{ ELogLevel::Error };
		Logging::ClearMemory();
		let log = Make( "PT0.2S" );
		let e5 = entry( Chrono::ToTimePoint(2025, 3, 5, 12), ELogLevel::Information, 5, "day five" );
		let e6 = entry( Chrono::ToTimePoint(2025, 3, 6, 12), ELogLevel::Information, 6, "day six" );
		log->Write( e5 );
		log->Write( e6 );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(six); }) );
		ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()); }) ) << "the round didn't remove the daily file";
		EXPECT_EQ( contents(five), "not a protobuf" ) << "the garbage file was written to";
		EXPECT_EQ( count(records(six), e6.Id()), 1u );
		let said = Logging::Find( [&]( const Logging::Entry& e ){ return e.Level==ELogLevel::Error && e.Message().contains(five.string()); } );
		EXPECT_EQ( said.size(), 1u ) << "the dropped day went unsaid";
	}

	//A day's archive whose head is the layer's but which can't be read through past it:  the round drops the day's entries,
	//and its error says how many.  It counted them after they had gone into the rewrite, so it always said 0.
	TEST_F( DailyFileLayerTests, AnUnreadableArchiveSaysHowManyEntriesItDrops ){
		let five = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		let six = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{6}} );
		fs::create_directories( five.parent_path() );
		string bytes;
		Log::Appender archive{ bytes, 0 };
		IO::Proto::FileStart start;
		start.set_ts( 1 );
		start.set_generation( 1 );
		archive.Start( start );
		FileEntry merged;
		merged.mutable_merged()->set_daily( 1 );
		archive.Add( move(merged) );
		save( five, bytes+"not a protobuf" );
		Logging::Capture errors{ ELogLevel::Error };
		Logging::ClearMemory();
		let log = Make( "PT0.2S" );
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 5, 12), ELogLevel::Information, 5, "day five") );
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 6, 12), ELogLevel::Information, 6, "day six") );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(six); }) );
		ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()); }) ) << "the round didn't remove the daily file";
		let said = Logging::Find( [&]( const Logging::Entry& e ){ return e.Level==ELogLevel::Error && e.Message().contains(five.string()) && e.Message().contains("entries for"); } );
		ASSERT_EQ( said.size(), 1u ) << "the dropped day went unsaid";
		EXPECT_TRUE( said.front().Message().contains("its 1 entries") ) << said.front().Message();
	}

	//#681: a round holds a window of the daily file and the ids of its strings.  It held every record, at seven to eight
	//times the file:  6.6 GB for an OpcServer's day of 835 MB.  The file is built as its flushes would have, a run each,
	///testing/roundRuns of them.
	TEST_F( DailyFileLayerTests, ARoundHoldsAWindowOfTheDailyFile ){
		constexpr uint perRun{ 200 }, values{ 512 };
		let runs = Settings::FindNumber<uint>( "/testing/roundRuns" ).value_or( 1'000 );
		using namespace std::chrono;
		let five = App::ArchiveDayFile( _root, {year{2025}, month{3}, day{5}} );
		let six = App::ArchiveDayFile( _root, {year{2025}, month{3}, day{6}} );
		let noon = Chrono::ToTimePoint( 2025, 3, 5, 12 );
		uint size{};
		{
			vector<Log::Proto::LogEntryFile> shapes;//an entry for each value its argument takes.
			vector<FileEntry> run;
			flat_set<uuid> seen;
			for( uint i=0; i<values; ++i ){
				let e = entry( noon, ELogLevel::Information, 1, "window {}", {Ƒ("value {}", i)} );
				shapes.push_back( LogProto::LogEntryFile(e) );
				for( auto&& [_, id, text] : entryStrings(e) ){
					if( seen.emplace(id).second )
						*run.emplace_back().mutable_str() = LogProto::ToString( id, move(text) );
				}
			}
			std::ofstream out{ File(), std::ios::binary | std::ios::trunc };
			IO::Records::State chain{};
			for( uint n=0; n<runs*perRun; ){
				for( uint i=0; i<perRun; ++i, ++n ){
					auto& e = *run.emplace_back().mutable_entry();
					e = shapes[n%values];
					*e.mutable_time() = Protobuf::ToTimestamp( noon+milliseconds{n} );
					e.set_line( (uint32_t)n );
				}
				optional<IO::Records::Opening<FileEntry>> opening;
				if( !size ){
					IO::Proto::FileStart start;
					start.set_ts( Log::Ns(noon) );
					opening.emplace( start, vector<FileEntry>{}, vector<FileEntry>{} );
				}
				let built = IO::Records::BuildAppend<FileEntry>( size, chain, move(opening), std::exchange(run, {}), {} );
				out.write( built.Bytes.data(), (std::streamsize)built.Bytes.size() );
				size = built.End;
				chain = built.Chain;
			}
		}
		let log = Make( "PT0.2S" );
		let after = entry( Chrono::ToTimePoint(2025, 3, 6, 12), ELogLevel::Information, 6, "the day after" );
		let started = Clock::now();
		let rose = roseOver( [&]{
			log->Write( after );//another day's:  its flush brings the round.
			EXPECT_TRUE( waitUntil([&]{ return !fs::exists(File()); }, 30min) ) << "the round didn't remove the daily file";
		} );
		DBG( "The round held {} bytes over a daily file of {}, and took {}.", rose, size, Chrono::ToString(Clock::now()-started) );
		EXPECT_LT( rose, size ) << "the round held " << rose << " bytes over a daily file of " << size;

		uint entries{}, strings{}, unordered{};
		each( five, [&]( const FileEntry& r ){
			strings += r.has_str();
			if( r.has_entry() )
				unordered += r.entry().line()!=entries++;//its line is its place in time.
		} );
		EXPECT_EQ( entries, runs*perRun );
		EXPECT_EQ( unordered, 0u ) << "the day isn't in time order";
		EXPECT_EQ( strings, values+3 ) << "each value, the template, the file and the function, once";
		EXPECT_EQ( count(records(six), after.Id()), 1u );
	}

	//A day is archived in time order however its entries reached the log:  a flush is a run in time order, whatever order
	//its threads logged in, a round merges the runs that overlap, and a later round merges into the archive.
	TEST_F( DailyFileLayerTests, ADayIsArchivedInTimeOrder ){
		let& tz = *std::chrono::locate_zone( "America/New_York" );
		let today = Chrono::LocalYMD( Clock::now(), tz );//today's entries bring no round, so a second flush is a second run.
		let noon = Chrono::DayStart( today, tz )+12h;
		let archive = App::ArchiveDayFile( _root, today );
		let log = Make( "PT0.2S" );
		auto at = [&]( uint32_t tenths ){ return entry( noon+std::chrono::milliseconds{tenths*100}, ELogLevel::Information, tenths, "ordered {}", {std::to_string(tenths)} ); };
		auto flush = [&]( std::initializer_list<uint32_t> tenths ){
			let before = Size();
			for( let t : tenths )
				log->Write( at(t) );
			return waitUntil( [&]{ return Size()>before && (bool)log->TryLockDailyFile(); } );
		};
		ASSERT_TRUE( flush({40, 10, 60}) );
		ASSERT_TRUE( flush({50, 20, 30}) );
		ASSERT_EQ( Scan().Runs.size(), 2u ) << "a flush is a run";
		EXPECT_EQ( lines(records(File())), (vector<uint32_t>{10, 40, 60, 20, 30, 50}) ) << "a run isn't in time order";

		log->Write( entry(Chrono::ToTimePoint(2025, 3, 5, 12), ELogLevel::Information, 5, "day five") );//another day's:  its flush brings the round.
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(archive) && !fs::exists(File()); }) );
		EXPECT_EQ( lines(records(archive)), (vector<uint32_t>{10, 20, 30, 40, 50, 60}) ) << "the runs that overlap weren't merged";

		for( let t : {25u, 70u, 5u} )
			log->Write( at(t) );
		ASSERT_TRUE( waitUntil([&]{ return std::ranges::contains(lines(records(archive)), 70u); }) ) << "no round merged into the day";
		let all = records( archive );
		EXPECT_EQ( lines(all), (vector<uint32_t>{5, 10, 20, 25, 30, 40, 50, 60, 70}) );
		EXPECT_EQ( stringCount(all, at(10).Id()), 1u ) << "the archive holds the template twice";
		EXPECT_EQ( stringValue(all, Logging::Entry::GenerateId("25")), "25" ) << "the archive lacks a string its new entries name";
	}

	//An entry goes to the day its zone has it in, a short day included:  2025-03-09 is 23 hours in New York.
	TEST_F( DailyFileLayerTests, AnEntryGoesToItsZonesDay ){
		using namespace std::chrono;
		let& tz = *locate_zone( "America/New_York" );
		let eight = year_month_day{ year{2025}, month{3}, day{8} };
		let nine = year_month_day{ year{2025}, month{3}, day{9} };
		let ten = year_month_day{ year{2025}, month{3}, day{10} };
		let log = Make( "PT0.2S" );
		uint32_t line{};
		for( let t : {Chrono::DayStart(nine, tz)-1ms, Chrono::DayStart(nine, tz), Chrono::DayStart(ten, tz)-1ms, Chrono::DayStart(ten, tz)} )
			log->Write( entry(t, ELogLevel::Information, ++line, "midnight") );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(App::ArchiveDayFile(_root, ten)) && !fs::exists(File()); }) );
		EXPECT_EQ( lines(records(App::ArchiveDayFile(_root, eight))), vector<uint32_t>{1} );
		EXPECT_EQ( lines(records(App::ArchiveDayFile(_root, nine))), (vector<uint32_t>{2, 3}) );
		EXPECT_EQ( lines(records(App::ArchiveDayFile(_root, ten))), vector<uint32_t>{4} );
	}

	//A round tried again takes from the daily file only what a day's archive lacks:  a day the failed round wrote keeps
	//its entries once, and gains those logged for it since.
	TEST_F( DailyFileLayerTests, ARetriedRoundAddsOnlyWhatADayLacks ){
		let log = Make( "PT0.2S" );
		let five = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		let six = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{6}} );
		let obstruction = fs::path{ six }.concat( ".tmp" );
		fs::create_directories( obstruction );//a directory where day 6's temp file goes:  its write fails.
		let e5 = entry( Chrono::ToTimePoint(2025, 3, 5, 12), ELogLevel::Information, 5, "day five" );
		let e6 = entry( Chrono::ToTimePoint(2025, 3, 6, 12), ELogLevel::Information, 6, "day six" );
		log->Write( e5 );
		log->Write( e6 );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(five); }) );
		ASSERT_TRUE( waitUntil([&]{ return (bool)log->TryLockDailyFile(); }) );
		ASSERT_FALSE( fs::exists(six) );
		fs::remove_all( obstruction );
		let later5 = entry( Chrono::ToTimePoint(2025, 3, 5, 13), ELogLevel::Information, 7, "day five, later" );
		let later6 = entry( Chrono::ToTimePoint(2025, 3, 6, 13), ELogLevel::Information, 8, "day six, later" );
		log->Write( later5 );
		log->Write( later6 );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(six); }) );
		ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()); }) ) << "the retried round didn't remove the daily file";
		let fifth = records( five );
		EXPECT_EQ( lines(fifth), (vector<uint32_t>{5, 7}) ) << "day 5 doesn't hold its first entry once and its later one";
		EXPECT_EQ( stringValue(fifth, later5.Id()), "day five, later" );
		EXPECT_EQ( lines(records(six)), (vector<uint32_t>{6, 8}) );
	}

	//And where that day's archive can't be read through by then, the error counts the entries the round drops, not those
	//the archive took before.
	TEST_F( DailyFileLayerTests, ARetriedRoundCountsOnlyWhatItDrops ){
		let log = Make( "PT0.2S" );
		let five = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		let six = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{6}} );
		let obstruction = fs::path{ six }.concat( ".tmp" );
		fs::create_directories( obstruction );
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 5, 12), ELogLevel::Information, 5, "day five") );
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 5, 12, 30), ELogLevel::Information, 5, "day five") );
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 6, 12), ELogLevel::Information, 6, "day six") );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(five); }) );
		ASSERT_TRUE( waitUntil([&]{ return (bool)log->TryLockDailyFile(); }) );
		ASSERT_FALSE( fs::exists(six) );
		fs::remove_all( obstruction );
		save( five, contents(five)+"not a protobuf" );
		Logging::Capture errors{ ELogLevel::Error };
		Logging::ClearMemory();
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 5, 13), ELogLevel::Information, 7, "day five, later") );
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 6, 13), ELogLevel::Information, 8, "day six, later") );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(six); }) );
		ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()); }) ) << "the retried round didn't remove the daily file";
		let said = Logging::Find( [&]( const Logging::Entry& e ){ return e.Level==ELogLevel::Error && e.Message().contains(five.string()) && e.Message().contains("entries for"); } );
		ASSERT_EQ( said.size(), 1u ) << "the dropped entry went unsaid";
		EXPECT_TRUE( said.front().Message().contains("its 1 entries") ) << said.front().Message();
		EXPECT_EQ( lines(records(six)), (vector<uint32_t>{6, 8}) );
	}

	//app-review4 #9, #12 and #13:  the logs query beside a round, over a logger of its own.
	struct LogQueryTests : DailyFileLayerTests{
	protected:
		Ω Ql( sv args )ε->QL::TableQL{ return move( QL::Parse(Ƒ("logs{} {{ entries{{line}} }}", args), {}, {}).Queries()[0] ); }
		Ω Lines( const jvalue& y )ε->vector<uint32_t>{
			vector<uint32_t> lines;
			for( let& e : y.at("entries").as_array() )
				lines.push_back( e.at("line").to_number<uint32_t>() );
			return lines;
		}
		Ω Query( App::ProtoLog& log, sv args )ε->vector<uint32_t>{ return Lines( BlockAwait(App::LogQLAwait{Ql(args), log}) ); }
		//An entry in the daily file alone, today's, so that its flush brings no round.
		α Daily( App::ProtoLog& log, uint32_t line )ι->bool{
			return Flush( log, entry(Clock::now(), ELogLevel::Information, line, "today") ) && waitUntil( [&]{ return (bool)log.TryLockDailyFile(); } );
		}
		//A query that starts while the daily file's lock is held, with a round waiting for it too, before the query or after.
		Ω Beside( App::ProtoLog& log, sv args, bool roundFirst )ε->vector<uint32_t>{
			App::LogQLAwait query{ Ql(args), log };
			vector<uint32_t> y;
			std::latch done{ 1 };
			let ask = [&]()->TAwait<jvalue>::Task{
				try{
					y = Lines( co_await query );
				}
				catch( const std::exception& e ){
					ADD_FAILURE() << e.what();
				}
				done.count_down();
			};
			{
				auto lock = log.TryLockDailyFile();
				EXPECT_TRUE( lock );
				if( roundFirst )
					log.Archive();
				ask();
				if( !roundFirst )
					log.Archive();
			}
			done.wait();
			return y;
		}
	};

	TEST_F( LogQueryTests, ARoundMeanwhileNeitherHidesNorDoubles ){
		for( let roundFirst : {true, false} ){
			for( sv args : {R"(( orderBy:"time" ))", R"(( orderBy:{time:"desc"} ))", ""} ){
				fs::remove_all( _root );
				fs::create_directories( _root );
				let log = Make( "PT0.2S" );
				ASSERT_TRUE( Daily(*log, 1) );
				EXPECT_EQ( Beside(*log, args, roundFirst), vector<uint32_t>{1} ) << "round first:  " << roundFirst << ", args:  '" << args << "'";
				ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()); }) ) << "no round ran";
			}
		}
	}

	//app-review4 #21:  the round released the bound after the file's lock, so one a flush had lowered meanwhile went with it, and a
	//query with an end skipped that flush's entries.  What takes the lock after a round finds it released.
	TEST_F( LogQueryTests, ARoundReleasesTheBoundUnderTheLock ){
		let log = Make( "PT24H" );
		for( uint32_t i=0; i<100 && !HasFailure(); ++i ){
			log->Write( entry(Clock::now(), ELogLevel::Information, i, string(9'000, 'a')) );//a flush by its size.
			ASSERT_TRUE( waitUntil([&]{ return fs::exists(File()) && (bool)log->TryLockDailyFile(); }) );
			ASSERT_NE( log->DailyFileStart(), TimePoint::max() );
			log->Archive();
			auto lock = log->TryLockDailyFile();
			for( let end=Clock::now()+20s; !lock && Clock::now()<end; )//spins, to be there as the round lets go.
				lock = log->TryLockDailyFile();
			ASSERT_TRUE( lock );
			ASSERT_FALSE( fs::exists(File()) );
			EXPECT_EQ( log->DailyFileStart(), TimePoint::max() ) << "round " << i;
			fs::remove_all( App::ArchiveDayFile(_root, log->Today()).parent_path() );//so each round's is as short.
		}
	}

	//A round that failed part-way leaves the daily file with what the days it wrote have already.
	TEST_F( LogQueryTests, AFailedRoundsEntriesAreAnsweredOnce ){
		let log = Make( "PT0.2S" );
		let five = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		let six = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{6}} );
		fs::create_directories( fs::path{six}.concat(".tmp") );//a directory where day 6's temp file goes:  its write fails.
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 5, 12), ELogLevel::Information, 5, "day five") );
		log->Write( entry(Chrono::ToTimePoint(2025, 3, 6, 12), ELogLevel::Information, 6, "day six") );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(five) && (bool)log->TryLockDailyFile(); }) );
		ASSERT_TRUE( fs::exists(File()) );
		EXPECT_EQ( Query(*log, R"(( orderBy:"time" ))"), (vector<uint32_t>{5, 6}) );
		EXPECT_EQ( Query(*log, R"(( orderBy:{time:"desc"} ))"), (vector<uint32_t>{6, 5}) );
		EXPECT_EQ( Query(*log, ""), (vector<uint32_t>{5, 6}) );
	}

	//Entries forwarded late are in today's log with times older than an archive's:  a page they fill isn't settled by them.
	TEST_F( LogQueryTests, LateEntriesDontSettleAPage ){
		{
			let log = Make( "PT0.2S" );
			log->Write( entry(Chrono::ToTimePoint(2025, 3, 7, 12), ELogLevel::Information, 7, "day seven") );
			log->Write( entry(Chrono::ToTimePoint(2025, 3, 8, 12), ELogLevel::Information, 8, "day eight") );
			ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()) && fs::exists(App::ArchiveDayFile(_root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{8}})); }) );
			ASSERT_TRUE( waitUntil([&]{ return (bool)log->TryLockDailyFile(); }) );
		}
		let log = Make( "PT24H" );//what follows stays in the buffer.
		for( uint8 hour : {1, 2, 3} )
			log->Write( entry(Chrono::ToTimePoint(2025, 3, 5, hour), ELogLevel::Information, hour, "late") );
		EXPECT_EQ( Query(*log, R"(( limit:1, orderBy:{time:"desc"} ))"), vector<uint32_t>{8} );
		EXPECT_EQ( Query(*log, R"(( limit:3, orderBy:{time:"desc"} ))"), (vector<uint32_t>{8, 7, 3}) );
		EXPECT_EQ( Query(*log, R"(( limit:2, offset:1, orderBy:{time:"desc"} ))"), (vector<uint32_t>{7, 3}) );
		EXPECT_EQ( Query(*log, R"(( limit:1, orderBy:"time" ))"), vector<uint32_t>{1} );
		EXPECT_EQ( Query(*log, R"(( limit:4, orderBy:"time" ))"), (vector<uint32_t>{1, 2, 3, 7}) );
	}

	//And a page that today's log settles opens no day it doesn't need:  one that is no archive fails a query that reads it.
	TEST_F( LogQueryTests, ASettledPageReadsNoOlderDay ){
		let file = App::ArchiveDayFile( _root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		fs::create_directories( file.parent_path() );
		save( file, "not a protobuf" );
		let log = Make( "PT24H" );
		log->Write( entry(Clock::now(), ELogLevel::Information, 1, "today") );
		EXPECT_EQ( Query(*log, R"(( limit:1, orderBy:{time:"desc"} ))"), vector<uint32_t>{1} );
		EXPECT_THROW( Query(*log, R"(( limit:2, orderBy:{time:"desc"} ))"), Exception );
	}

	//#13:  a query opens the days within its time bounds, and no day past a page that is no order's, which is time's.
	TEST_F( LogQueryTests, OpensOnlyTheDaysItNeeds ){
		let& tz = *std::chrono::locate_zone( "America/New_York" );
		auto day = []( uint d ){ return std::chrono::year_month_day{ std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{(unsigned)d} }; };
		let seven = Chrono::ToTimePoint( 2025, 3, 7, 12 );
		let eight = Chrono::ToTimePoint( 2025, 3, 8, 12 );
		{
			let log = Make( "PT0.2S" );
			log->Write( entry(seven, ELogLevel::Information, 7, "day seven") );
			log->Write( entry(eight, ELogLevel::Information, 8, "day eight") );
			ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()) && fs::exists(App::ArchiveDayFile(_root, day(8))); }) );
			ASSERT_TRUE( waitUntil([&]{ return (bool)log->TryLockDailyFile(); }) );
		}
		auto corrupt = [&]( uint d ){
			let file = App::ArchiveDayFile( _root, day(d) );
			fs::create_directories( file.parent_path() );
			save( file, "not a protobuf" );
		};
		corrupt( 10 );
		let log = Make( "PT24H" );
		EXPECT_EQ( Query(*log, "( limit:2 )"), (vector<uint32_t>{7, 8}) );
		corrupt( 5 );
		let midnight = ToIsoString( Chrono::DayStart(day(10), tz) );
		let sixth = ToIsoString( Chrono::DayStart(day(6), tz) );
		for( sv order : {"", R"(, orderBy:"level")"} ){
			EXPECT_EQ( Query(*log, Ƒ(R"(( time:{{gte:"{}", lt:"{}"}}{} ))", sixth, midnight, order)), (vector<uint32_t>{7, 8}) );
			EXPECT_EQ( Query(*log, Ƒ(R"(( time:{{gt:"{}", lte:"{}"}}{} ))", sixth, ToIsoString(eight), order)), (vector<uint32_t>{7, 8}) );
			EXPECT_EQ( Query(*log, Ƒ(R"(( time:{{eq:"{}"}}{} ))", ToIsoString(seven), order)), vector<uint32_t>{7} );
			EXPECT_EQ( Query(*log, Ƒ(R"(( time:["{}", "{}"]{} ))", ToIsoString(eight), ToIsoString(seven), order)), (vector<uint32_t>{7, 8}) );
			EXPECT_THROW( Query(*log, Ƒ(R"(( time:{{gte:"{}", lte:"{}"}}{} ))", sixth, midnight, order)), Exception ) << "the tenth's first instant is the tenth's";
		}
	}

	//And /logging/proto/readLimit is the most entries one query answers, whatever limit it names.
	TEST_F( LogQueryTests, ReadLimitCapsAQuery ){
		auto five = [&]( jobject settings ){
			settings["retention"] = nullptr;
			auto log = Make( "PT24H", move(settings) );
			for( uint32_t line=1; line<=5; ++line )
				log->Write( entry(Clock::now()+std::chrono::milliseconds{line}, ELogLevel::Information, line, "today") );
			return log;
		};
		{
			let log = five( {{"readLimit", 3}} );
			EXPECT_EQ( Query(*log, ""), (vector<uint32_t>{1, 2, 3}) );
			EXPECT_EQ( Query(*log, "( limit:10 )"), (vector<uint32_t>{1, 2, 3}) );
			EXPECT_EQ( Query(*log, "( limit:2 )"), (vector<uint32_t>{1, 2}) );
			EXPECT_EQ( Query(*log, "( offset:3 )"), (vector<uint32_t>{4, 5}) );
			EXPECT_EQ( Query(*log, R"(( limit:10, orderBy:{time:"desc"} ))"), (vector<uint32_t>{5, 4, 3}) );
			auto byVariable = move( QL::Parse("logs( limit:$limit ){ entries{line} }", {{"limit", 10}}, {}).Queries()[0] );
			EXPECT_EQ( Lines(BlockAwait(App::LogQLAwait{move(byVariable), *log})), (vector<uint32_t>{1, 2, 3}) );
		}
		for( auto&& settings : {jobject{}, jobject{{"readLimit", 0}}} ){
			fs::remove_all( _root );
			fs::create_directories( _root );
			EXPECT_EQ( Query(*five(settings), ""), (vector<uint32_t>{1, 2, 3, 4, 5}) ) << serialize( settings );
		}
	}

	//A page of an order that isn't time's comes of every day and today's log, as sorting them all would have it.
	TEST_F( LogQueryTests, APageByLevelIsTheWholeArchives ){
		constexpr std::array levels{ ELogLevel::Information, ELogLevel::Error, ELogLevel::Debug, ELogLevel::Warning };
		vector<Logging::Entry> all;
		for( uint8 day=3; day<=7; ++day ){
			for( uint8 hour=12; hour<16; ++hour )
				all.push_back( entry(Chrono::ToTimePoint(2025, 3, day, hour), levels[(day+hour)%levels.size()], day*100u+hour, Ƒ("day {}", day)) );
		}
		{
			let log = Make( "PT0.2S" );
			for( let& e : all )
				log->Write( e );
			ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()) && fs::exists(App::ArchiveDayFile(_root, {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{7}})); }) );
			ASSERT_TRUE( waitUntil([&]{ return (bool)log->TryLockDailyFile(); }) );
		}
		let log = Make( "PT24H" );
		log->Write( all.emplace_back(entry(Clock::now(), ELogLevel::Warning, 1, "today")) );
		std::ranges::stable_sort( all, std::greater{}, &Logging::Entry::Level );
		for( uint offset=0; offset<=all.size(); offset+=4 ){
			vector<uint32_t> page;
			for( uint i=offset; i<std::min<uint>(offset+4, all.size()); ++i )
				page.push_back( all[i].Line );
			EXPECT_EQ( Query(*log, Ƒ(R"(( limit:4, offset:{}, orderBy:{{level:"desc"}} ))", offset)), page ) << "from " << offset;
		}
	}

	//#12:  a flush or a round waits for the daily file's read, not for what the query does with it.
	TEST_F( LogQueryTests, TheReadLetsTheLockGoBeforeItsCallerGoesOn ){
		let log = Make( "PT0.2S" );
		ASSERT_TRUE( Daily(*log, 1) );
		bool free{};
		std::latch done{ 1 };
		let read = [&]()->App::DailyLoadAwait::Task{
			co_await App::DailyLoadAwait{ *log };
			free = (bool)log->TryLockDailyFile();
			done.count_down();
		};
		read();
		done.wait();
		EXPECT_TRUE( free );
	}

	//#719: the sweep removes each day's archive past /logging/proto/retention while the process runs.
	struct RetentionTests : DailyFileLayerTests{
	protected:
		using Day = std::chrono::year_month_day;
		α Cutoff( sv age )ε->Day{ return Chrono::Before( Chrono::LocalYMD(Clock::now(), *std::chrono::locate_zone("America/New_York")), Chrono::ToPeriod(age) ); }
		Ω Earlier( Day day, int by )ι->Day{ return std::chrono::sys_days{ day }-std::chrono::days{ by }; }
		//A day's archive, written at its noon, as a round writes one soon after its day.
		α Plant( Day day, sv bytes="an archive's bytes" )ε->fs::path{
			let file = App::ArchiveDayFile( _root, day );
			fs::create_directories( file.parent_path() );
			save( file, bytes );
			let noon = Chrono::DayStart( day, *std::chrono::locate_zone("America/New_York") )+12h;
			fs::last_write_time( file, Chrono::ToClock<fs::file_time_type::clock, Clock>(noon) );
			return file;
		}
		//How many lines at level hold each of parts.
		Ω Said( ELogLevel level, vector<string> parts )ι->uint{
			return Logging::Find( [&]( const Logging::Entry& e ){
				return e.Level==level && std::ranges::all_of( parts, [&]( let& part ){ return e.Message().contains(part); } );
			} ).size();
		}
	};

	TEST_F( RetentionTests, DaysPastItGoWhileTheProcessRuns ){
		let cutoff = Cutoff( "P1Y" );//the default's.
		let kept = Plant( cutoff );
		let past = Plant( Earlier(cutoff, 1) );
		let old = Plant( Earlier(cutoff, 800) );
		save( fs::path{old}.concat(".tmp"), "a round's" );
		let shared = Plant( Earlier(cutoff, 400) );
		save( shared.parent_path()/"notes.txt", "an operator's" );
		Logging::Capture lines{ ELogLevel::Information };
		Logging::ClearMemory();
		let start = steady_clock::now();
		let log = Make( "PT0.2S", {} );
		ASSERT_TRUE( waitUntil([&]{ return Said(ELogLevel::Information, {"Removed 3 days", _root.string()})==1; }) );
		EXPECT_GE( steady_clock::now()-start, 200ms ) << "the sweep ran before its delay";
		EXPECT_TRUE( fs::exists(kept) ) << "the day a year back is within the year";
		EXPECT_FALSE( fs::exists(past) );
		EXPECT_FALSE( fs::exists(old.parent_path().parent_path()) ) << "the month it emptied stayed";
		EXPECT_FALSE( fs::exists(shared) );
		EXPECT_TRUE( fs::exists(shared.parent_path()/"notes.txt") ) << "a file that isn't the log's went with the day";
	}

	//A round writes the day files under the daily file's lock, so the sweep takes it for each day it removes.
	TEST_F( RetentionTests, ADayWaitsForTheDailyFilesLock ){
		let cutoff = Cutoff( "P1M" );
		Plant( cutoff );
		let past = App::ArchiveDayFile( _root, Earlier(cutoff, 1) );
		up<App::ProtoLog> log;
		CoGuard lock;
		for( uint i=0; i<10 && !lock; ++i ){//again, where the sweep came before the lock.
			log.reset();
			Plant( Earlier(cutoff, 1) );
			log = Make( "PT0.2S", {{"retention", "P1M"}} );
			lock = log->TryLockDailyFile();
			if( !fs::exists(past) )
				lock.unlock();
		}
		ASSERT_TRUE( lock );
		EXPECT_FALSE( waitUntil([&]{ return !fs::exists(past); }, 1s) ) << "a day went while another held the lock";
		lock.unlock();
		EXPECT_TRUE( waitUntil([&]{ return !fs::exists(past); }) );
	}

	TEST_F( RetentionTests, NullAndWhatCantBeReadRemoveNothing ){
		let old = Plant( {std::chrono::year{1999}, std::chrono::month{12}, std::chrono::day{31}} );
		Logging::Capture errors{ ELogLevel::Error };
		for( let& retention : {jvalue{nullptr}, jvalue{"1 year"}, jvalue{"P1.5Y"}, jvalue{"PT24H"}, jvalue{365}, jvalue{"P1D"}, jvalue{"P0D"}} ){
			Logging::ClearMemory();
			let log = Make( "PT0.05S", {{"retention", retention}} );
			EXPECT_FALSE( waitUntil([&]{ return !fs::exists(old); }, 300ms) ) << serialize( retention );
			EXPECT_EQ( Said(ELogLevel::Error, {"/logging/proto/retention"}), retention.is_null() ? 0u : 1u ) << serialize( retention );
		}
	}

	//A clock that is ahead, at boot before NTP sets it, puts every day past the age:  none goes, where they all would.
	TEST_F( RetentionTests, AClockAheadRemovesNoDay ){
		let cutoff = Cutoff( "P7D" );
		let newest = Plant( Earlier(cutoff, 1) ), older = Plant( Earlier(cutoff, 30) );
		Logging::Capture warnings{ ELogLevel::Warning };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", "P7D"}} );
		ASSERT_TRUE( waitUntil([&]{ return Said(ELogLevel::Warning, {"the clock may be ahead", _root.string()})==1; }) );
		EXPECT_TRUE( fs::exists(newest) && fs::exists(older) );
	}

	//The shortest age:  at midnight the newest archived day is two days back, the day before it still in the daily file, and
	//the sweep goes on.  An age under it is refused, in NullAndWhatCantBeReadRemoveNothing.
	TEST_F( RetentionTests, TheShortestAgeRemovesWhileYesterdayIsUnarchived ){
		let cutoff = Cutoff( "P2D" );
		let newest = Plant( cutoff ), past = Plant( Earlier(cutoff, 3) );
		Logging::Capture lines{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", "P2D"}} );
		ASSERT_TRUE( waitUntil([&]{ return Said(ELogLevel::Information, {"Removed 1 days", _root.string()})==1; }) );
		EXPECT_TRUE( fs::exists(newest) );
		EXPECT_FALSE( fs::exists(past) );
	}

	//Entries timed by a clock that was behind are filed under their own old day, which stays while its archive was written
	//within the age.
	TEST_F( RetentionTests, ADayWrittenWithinItStays ){
		let cutoff = Cutoff( "P7D" );
		Plant( cutoff );
		let late = Plant( Earlier(cutoff, 9000) ), old = Plant( Earlier(cutoff, 8000) );
		fs::last_write_time( late, fs::file_time_type::clock::now() );
		Logging::Capture lines{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", "P7D"}} );
		ASSERT_TRUE( waitUntil([&]{ return Said(ELogLevel::Information, {"Removed 1 days", _root.string()})==1; }) );
		EXPECT_FALSE( fs::exists(old) );
		EXPECT_TRUE( fs::exists(late) ) << "a day written today went by its date";
	}

	//The sweep's wait holds no ~ProtoLog back:  the cancel's completion is posted, and an executor that stops first never runs
	//it.  Here every executor thread is busy until the log is gone.
	TEST_F( RetentionTests, TheSweepsWaitHoldsNoDestructorBack ){
		auto log = Make( "PT1H", {} );//the default's retention, its first sweep an hour off.
		let threads = ThreadCount();
		std::latch busy{ (std::ptrdiff_t)threads };
		std::promise<void> release;
		std::shared_future<void> released = release.get_future().share();
		for( unsigned i=0; i<threads; ++i )
			Post( [&busy, released]{ busy.count_down(); released.wait(); } );
		busy.wait();
		auto destroyed = std::async( std::launch::async, [&]{ log.reset(); } );
		let ended = destroyed.wait_for( 5s )==std::future_status::ready;
		release.set_value();
		destroyed.wait();
		EXPECT_TRUE( ended ) << "~ProtoLog waited for the sweep's cancel to run";
	}

#ifndef _WIN32
	//The days that can't be removed are said once for them all, and hold none of the others back.
	TEST_F( RetentionTests, ADayThatStaysHoldsNoOtherBack ){
		if( !::geteuid() )
			GTEST_SKIP() << "root removes a file from a read-only directory.";
		let cutoff = Cutoff( "P7D" );
		Plant( cutoff );
		let first = Plant( Earlier(cutoff, 900) ), second = Plant( Earlier(cutoff, 500) ), last = Plant( Earlier(cutoff, 1) );
		let readOnly = [&]( bool on ){
			for( let& file : {first, second} )
				fs::permissions( file.parent_path(), fs::perms::owner_write, on ? fs::perm_options::remove : fs::perm_options::add );
		};
		absl::Cleanup writable = [&]{ readOnly( false ); };
		readOnly( true );
		Logging::Capture errors{ ELogLevel::Error };
		Logging::ClearMemory();
		let log = Make( "PT0.2S", {{"retention", "P7D"}} );
		ASSERT_TRUE( waitUntil([&]{ return Said(ELogLevel::Error, {"2 days", "could not be removed", first.string()})==1; }) );
		EXPECT_TRUE( fs::exists(first) && fs::exists(second) );
		EXPECT_FALSE( fs::exists(last) );
		EXPECT_EQ( Said(ELogLevel::Error, {}), 1u );
	}
#endif

	//A query lists the days, then opens each:  one the sweep removed in between is none, where a file that is no archive
	//fails the read.
	TEST_F( RetentionTests, AnArchiveThatIsGoneReadsAsNone ){
		let file = Plant( {std::chrono::year{2025}, std::chrono::month{3}, std::chrono::day{5}} );
		EXPECT_THROW( BlockAwait(Log::ArchiveReadAwait{file}), Exception );
		fs::remove( file );
		EXPECT_FALSE( BlockAwait(Log::ArchiveReadAwait{file}) );
		Log::ArchiveReadAwait gone{ file };
		ASSERT_TRUE( gone.await_ready() ) << "a day that is gone suspends, so a query resumes from inside the read, a frame deeper for each";
		EXPECT_FALSE( gone.await_resume() );
	}

	//#719's second piece: past an age of /logging/proto/trim, a day's archive keeps the levels that age names.
	struct TrimTests : RetentionTests{
	protected:
		//A day's archive as a round writes it, a daily file's mark in it, last written at the day's noon.
		α Archive( Day day, const vector<Logging::Entry>& entries )ε->fs::path{
			string bytes;
			Log::Appender writer{ bytes, 0 };
			IO::Proto::FileStart start;
			start.set_ts( Log::Ns(Chrono::DayStart(day, *std::chrono::locate_zone("America/New_York"))) );
			start.set_generation( 3 );
			writer.Start( start );
			FileEntry merged;
			merged.mutable_merged()->set_daily( 7 );
			merged.mutable_merged()->set_through( 70 );
			writer.Add( move(merged) );
			for( auto& r : archiveRecords(entries) )
				writer.Add( move(r) );
			return Plant( day, bytes );
		}
		Ω Noon( Day day )ι->TimePoint{ return Chrono::DayStart( day, *std::chrono::locate_zone("America/New_York") )+12h; }
		Ω Line( Day day, ELogLevel level, uint32_t line, ELogTags tags=ELogTags::Test )ι->Logging::Entry{
			return entry( Noon(day)+std::chrono::seconds{line}, level, line, Ƒ("template {}", line), {Ƒ("argument {}", line)}, "src/x.cpp", "Fn", tags );
		}
		Ω Lines( const fs::path& archive )ε->vector<uint32>{
			vector<uint32> y;
			for( let& r : records(archive) ){
				if( r.has_entry() )
					y.push_back( r.entry().line() );
			}
			return y;
		}
		//Waits for a sweep that had something to say at level, once.
		α Swept( ELogLevel level, string what )ι->bool{ return waitUntil( [&]{ return Said(level, {what, _root.string()})==1; } ); }
	};

	//The default, in a process that runs on:  Information, and an exception's Debug.
	TEST_F( TrimTests, ADayPastAnAgeKeepsItsLevels ){
		using enum ELogLevel;
		let cutoff = Cutoff( "P1M" );
		let write = [&]( Day day ){ return Archive( day, {Line(day, Debug, 1), Line(day, Information, 2), Line(day, Debug, 3, ELogTags::Exception | ELogTags::Test), Line(day, Trace, 4, ELogTags::Exception), Line(day, Warning, 5)} ); };
		let within = write( cutoff ), past = write( Earlier(cutoff, 1) );
		save( fs::path{past}.concat(".tmp"), string(100'000, 'x') );//a crash's, longer than the archive.
		let before = contents( within );
		let written = fs::last_write_time( past );
		let size = fs::file_size( past );
		Logging::Capture said{ Information };
		Logging::ClearMemory();
		let start = steady_clock::now();
		let log = mu<App::ProtoLog>( jobject{{"path", _root.string()}, {"delay", "PT0.2S"}, {"timeZone", "America/New_York"}} );
		ASSERT_TRUE( Swept(Information, "Trimmed 1 days") );
		EXPECT_GE( steady_clock::now()-start, 200ms ) << "the sweep ran before its delay";
		EXPECT_TRUE( Said(Information, {Ƒ("2 entries, {} bytes", size-fs::file_size(past))}) );

		EXPECT_EQ( Lines(past), (vector<uint32>{2, 3, 5}) );
		let trimmed = records( past );
		for( uint32 line=1; line<=5; ++line ){
			let kept = line!=1 && line!=4;
			EXPECT_EQ( stringValue(trimmed, Logging::GenerateId(Ƒ("template {}", line))).has_value(), kept ) << line;
			EXPECT_EQ( stringValue(trimmed, Logging::GenerateId(Ƒ("argument {}", line))).has_value(), kept ) << line;
		}
		EXPECT_EQ( stringCount(trimmed, Logging::GenerateId("src/x.cpp")), 1u );
		let head = Log::HeadOf( contents(past) );
		ASSERT_TRUE( head && head->Merged );
		EXPECT_EQ( head->Start.generation(), 4u );
		EXPECT_EQ( head->Merged->daily(), 7 );
		EXPECT_EQ( head->Merged->through(), 70u );
		EXPECT_TRUE( head->Trimmed );
		EXPECT_EQ( fs::last_write_time(past), written ) << "the day would stay for another retention";
		EXPECT_FALSE( fs::exists(fs::path{past}.concat(".tmp")) );
		EXPECT_EQ( contents(within), before ) << "a day within the age was written";
	}

	//A day past two ages keeps what both do, the most specific tags deciding each, and None drops a tag whatever the level.
	TEST_F( TrimTests, EachAgeTakesItsTagsAndLevels ){
		using enum ELogLevel;
		let write = [&]( Day day ){ return Archive( day, {
			Line(day, Debug, 1), Line(day, Information, 2), Line(day, Warning, 3), Line(day, Warning, 4, ELogTags::Sql), Line(day, Error, 5, ELogTags::Sql),
			Line(day, Critical, 6, ELogTags::Http), Line(day, Debug, 7, ELogTags::Http | ELogTags::Sql), Line(day, Trace, 8, ELogTags::Scheduler)
		} ); };
		let first = write( Earlier(Cutoff("P7D"), 1) ), second = write( Earlier(Cutoff("P2M"), 1) );
		write( Cutoff("P7D") );
		let sqlHttp = ToName( ELogTags::Http | ELogTags::Sql );
		Logging::Capture said{ Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", {
			{"P7D", {{"default", "Information"}, {sqlHttp, "Debug"}, {"scheduler", "Trace"}}},
			{"P2M", {{"default", "Warning"}, {"sql", "Error"}, {"http", "None"}, {sqlHttp, "Debug"}}}
		}}} );
		ASSERT_TRUE( Swept(Information, "Trimmed 2 days") );
		EXPECT_EQ( Lines(first), (vector<uint32>{2, 3, 4, 5, 6, 7, 8}) );
		EXPECT_EQ( Lines(second), (vector<uint32>{3, 5, 7}) );
	}

	//With no default, an age thins the tags it names alone.
	TEST_F( TrimTests, WithNoDefaultTheRestStays ){
		using enum ELogLevel;
		let day = Earlier( Cutoff("P7D"), 1 );
		let past = Archive( day, {Line(day, Trace, 1), Line(day, Information, 2, ELogTags::Sql), Line(day, Warning, 3, ELogTags::Sql)} );
		Plant( Cutoff("P7D") );
		Logging::Capture said{ Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", {{"P7D", {{"sql", "Warning"}}}}}} );
		ASSERT_TRUE( Swept(Information, "Trimmed 1 days") );
		EXPECT_EQ( Lines(past), (vector<uint32>{1, 3}) );
	}

	TEST_F( TrimTests, ADayThatKeepsNoneIsRemoved ){
		let day = Earlier( Cutoff("P7D"), 400 );
		let past = Archive( day, {Line(day, ELogLevel::Debug, 1), Line(day, ELogLevel::Information, 2)} );
		Plant( Cutoff("P7D") );
		Logging::Capture said{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", {{"P7D", {{"default", "Error"}}}}}} );
		ASSERT_TRUE( Swept(ELogLevel::Information, "Trimmed 1 days") );
		EXPECT_FALSE( fs::exists(past.parent_path().parent_path()) ) << "the month it emptied stayed";
	}

	//Its mark spares a day at the levels the settings ask a second rewrite, an age that moves alone included, and a round into
	//it takes the mark off, so what the round brings is trimmed once it is old enough.
	TEST_F( TrimTests, ADayIsWrittenAgainOnlyWhenItMust ){
		using enum ELogLevel;
		let day = Earlier( Cutoff("P2M"), 1 );
		let past = Archive( day, {Line(day, Debug, 1), Line(day, Information, 2), Line(day, Warning, 3)} );
		Plant( Cutoff("P7D") );
		let generation = [&]{ let head = Log::HeadOf( contents(past) ); return head ? head->Start.generation() : 0; };
		//A day of its own for each sweep to trim, which says that it ran:  oldest first, so after past.
		auto sweep = [&, n=0]( jobject trim )mutable{
			let other = Earlier( Cutoff("P2M"), -(++n) );
			Archive( other, {Line(other, Debug, 1), Line(other, Critical, 2)} );
			Logging::Capture said{ Information };
			Logging::ClearMemory();
			auto log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", move(trim)}} );
			EXPECT_TRUE( waitUntil([&]{ return Said(Information, {"Trimmed ", _root.string()})==1; }) );
			return log;
		};
		sweep( {{"P7D", {{"default", "Information"}}}} );
		ASSERT_EQ( Lines(past), (vector<uint32>{2, 3}) );
		EXPECT_EQ( generation(), 4u );
		sweep( {{"P7D", {{"default", "Information"}}}} );
		EXPECT_EQ( generation(), 4u ) << "a day at its levels was written again";
		sweep( {{"P8D", {{"default", "Information"}}}} );
		EXPECT_EQ( generation(), 4u ) << "the age alone moved";
		{
			auto log = sweep( {{"P7D", {{"default", "Warning"}}}} );
			EXPECT_EQ( generation(), 5u );
			EXPECT_EQ( Lines(past), (vector<uint32>{3}) );

			log->Write( Line(day, Debug, 9) );
			ASSERT_TRUE( waitUntil([&]{ return generation()==6; }) );
			ASSERT_TRUE( waitUntil([&]{ return !fs::exists(File()); }) ) << "the round didn't end";
		}
		let head = Log::HeadOf( contents(past) );
		ASSERT_TRUE( head );
		EXPECT_FALSE( head->Trimmed );
		EXPECT_EQ( Lines(past), (vector<uint32>{3, 9}) );
		let merged = records( past );
		EXPECT_EQ( std::ranges::count_if(merged, [](let& r){ return r.has_trimmed(); }), 0 );
		EXPECT_EQ( stringCount(merged, Logging::GenerateId("template 3")), 1u );
		EXPECT_EQ( stringCount(merged, Logging::GenerateId("template 9")), 1u );

		sweep( {{"P7D", {{"default", "Warning"}}}} );
		EXPECT_EQ( Lines(past), (vector<uint32>{3, 9}) ) << "what came today went by the day it is filed under";
		fs::last_write_time( past, Chrono::ToClock<fs::file_time_type::clock, Clock>(Noon(day)) );
		sweep( {{"P7D", {{"default", "Warning"}}}} );
		EXPECT_EQ( Lines(past), (vector<uint32>{3}) );
	}

	//As AClockAheadRemovesNoDay.
	TEST_F( TrimTests, AClockAheadTrimsNoDay ){
		let cutoff = Cutoff( "P7D" );
		vector<fs::path> archives;
		for( let by : {1, 30} )
			archives.push_back( Archive(Earlier(cutoff, by), {Line(Earlier(cutoff, by), ELogLevel::Debug, 1), Line(Earlier(cutoff, by), ELogLevel::Error, 2)}) );
		Logging::Capture warnings{ ELogLevel::Warning };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", {{"P7D", {{"default", "Error"}}}}}} );
		ASSERT_TRUE( Swept(ELogLevel::Warning, "none is trimmed") );
		for( let& archive : archives )
			EXPECT_EQ( Lines(archive).size(), 2u );
	}

	//One age, tag or level that can't be read turns trim off and is said once, and the purge still runs.
	TEST_F( TrimTests, WhatCantBeReadTrimsNothing ){
		let cutoff = Cutoff( "P7D" );
		let day = Earlier( cutoff, 1 );
		let past = Archive( day, {Line(day, ELogLevel::Debug, 1), Line(day, ELogLevel::Error, 2)} );
		let before = contents( past );
		Plant( cutoff );
		Logging::Capture said{ ELogLevel::Information };
		let good = jobject{ {"default", "Error"} };
		for( let& trim : {
			jvalue{"P7D"}, jvalue{365}, jvalue{{{"1 week", good}}}, jvalue{{{"PT24H", good}}}, jvalue{{{"P1D", good}}}, jvalue{{{"P7D", "Error"}}}, jvalue{{{"P7D", nullptr}}}, jvalue{{{"P7D", {{"default", "Chatty"}}}}}, jvalue{{{"P7D", {{"default", 4}}}}},
			jvalue{{{"P7D", {{"default", "Error"}, {"sqll", "Debug"}}}}}, jvalue{{{"P7D", {{"default", "Error"}, {"sql.bogus", "Debug"}}}}}, jvalue{{{"P7D", good}, {"P1M", {{"break", "Error"}}}}}
		} ){
			let old = Plant( Earlier(Cutoff("P1Y"), 1) );
			Logging::ClearMemory();
			let log = Make( "PT0.05S", {{"retention", "P1Y"}, {"trim", trim}} );
			EXPECT_TRUE( waitUntil([&]{ return !fs::exists(old); }) ) << serialize( trim );
			EXPECT_EQ( Said(ELogLevel::Error, {"/logging/proto/trim"}), 1u ) << serialize( trim );
			EXPECT_FALSE( waitUntil([&]{ return contents(past)!=before; }, 200ms) ) << serialize( trim );
		}
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", nullptr}} );
		EXPECT_FALSE( waitUntil([&]{ return contents(past)!=before; }, 300ms) );
		EXPECT_EQ( Said(ELogLevel::Error, {}), 0u );
	}

#ifndef _WIN32
	//A year or a month the sweep can't list is said once a sweep for each action, and holds no other day back from either.
	TEST_F( TrimTests, ADirectoryThatCantBeListedHoldsNoOtherBack ){
		if( !::geteuid() )
			GTEST_SKIP() << "root lists a directory it has no rights to.";
		let cutoff = Cutoff( "P7D" );
		Plant( cutoff );
		let trimmed = Earlier( cutoff, 40 );
		let kept = Archive( trimmed, {Line(trimmed, ELogLevel::Debug, 1), Line(trimmed, ELogLevel::Error, 2)} );
		let past = Plant( Earlier(Cutoff("P1Y"), 40) );
		let hidden = Plant( Earlier(Cutoff("P1Y"), 100) );
		let month = hidden.parent_path().parent_path();
		fs::permissions( month, fs::perms::none );
		absl::Cleanup listable = [&]{ fs::permissions( month, fs::perms::owner_all ); };
		Logging::Capture said{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", "P1Y"}, {"trim", {{"P7D", {{"default", "Error"}}}}}} );
		ASSERT_TRUE( Swept(ELogLevel::Information, "Trimmed 1 days") );
		EXPECT_EQ( Said(ELogLevel::Information, {"Removed 1 days"}), 1u );
		EXPECT_FALSE( fs::exists(past) );
		EXPECT_EQ( Lines(kept), (vector<uint32>{2}) );
		EXPECT_EQ( Said(ELogLevel::Error, {"1 directories", "could not be listed", month.string()}), 2u );
		EXPECT_EQ( Said(ELogLevel::Error, {}), 2u );
		std::move( listable ).Invoke();
		EXPECT_TRUE( fs::exists(hidden) );
	}
#endif

	//A shutdown's Quiesce waits out the day in hand while the executor still runs:  on terminate, the executor's stop drops a
	//completion still to run, and ~ProtoLog waited for the sweep it would have resumed until the watchdog ended the process.
	TEST_F( TrimTests, AShutdownWaitsOutTheDayInHand ){
		using enum ELogLevel;
		let cutoff = Cutoff( "P7D" );
		Plant( cutoff );
		vector<fs::path> files; vector<string> before;
		for( int by=1; by<=2; ++by ){//the second, the day in hand once the first is trimmed.
			let day = Earlier( cutoff, by );
			let count = by==1 ? 7'500u : 1'500u;//the day in hand's trim far outlasts the look that sees the first's.
			vector<Logging::Entry> entries;
			for( uint32 i=0; i<count; ++i )
				entries.push_back( entry(Noon(day)+std::chrono::milliseconds{i}, i%4 ? Information : Debug, i, "line {}", {Ƒ("{:0>1000}", i)}) );
			files.push_back( Archive(day, entries) );
			before.push_back( contents(files.back()) );
		}
		auto log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", {{"P7D", {{"default", "Information"}}}}}} );
		let trimmed = [&]( uint i ){
			std::error_code ec;
			let size = fs::file_size( files[i], ec );
			return !ec && size<before[i].size();
		};
		//Not waitUntil:  windows stretches its sleep to the 15.6 ms tick, and a look that late can miss the day in hand.
		for( let deadline = Clock::now()+20s; !trimmed(files.size()-1) && Clock::now()<deadline; )
			std::this_thread::yield();
		ASSERT_TRUE( trimmed(files.size()-1) ) << "the oldest day wasn't trimmed";
		EXPECT_TRUE( log->Quiesce(5s) ) << "a frame of the log's still ran:  an executor that stopped now would strand it";
		for( uint i=0; i<files.size(); ++i ){
			EXPECT_FALSE( fs::exists(fs::path{files[i]}.concat(".tmp")) ) << i;
			if( !trimmed(i) )
				EXPECT_EQ( contents(files[i]), before[i] ) << i;
		}
		EXPECT_FALSE( trimmed(0) ) << "the sweep went on past the shutdown";
	}

	//A day that isn't an archive, or is a damaged one, stays as it is, is said in one line, and holds no other back.
	TEST_F( TrimTests, ADamagedDayStaysAndHoldsNoOtherBack ){
		let cutoff = Cutoff( "P7D" );
		let lines = [&]( Day day ){ return vector<Logging::Entry>{Line(day, ELogLevel::Debug, 1), Line(day, ELogLevel::Error, 2)}; };
		let foreign = Plant( Earlier(cutoff, 30) );
		let torn = Archive( Earlier(cutoff, 20), lines(Earlier(cutoff, 20)) );
		let tornBytes = contents( torn )+"not a protobuf";
		Plant( Earlier(cutoff, 20), tornBytes );
		let whole = Archive( Earlier(cutoff, 10), lines(Earlier(cutoff, 10)) );
		Plant( cutoff );
		Logging::Capture said{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", {{"P7D", {{"default", "Error"}}}}}} );
		ASSERT_TRUE( Swept(ELogLevel::Error, "2 days") );
		EXPECT_EQ( Said(ELogLevel::Error, {}), 1u );
		EXPECT_EQ( Said(ELogLevel::Error, {"could not be trimmed", foreign.string()}), 1u );
		EXPECT_EQ( Said(ELogLevel::Information, {"Trimmed 1 days"}), 1u );
		EXPECT_EQ( Lines(whole), (vector<uint32>{2}) );
		EXPECT_EQ( contents(foreign), "an archive's bytes" );
		EXPECT_EQ( contents(torn), tornBytes );
		EXPECT_FALSE( fs::exists(fs::path{torn}.concat(".tmp")) );
	}

	//A sweep reads ArchiveHeadBytes of each past day:  a mark past them would have it rewrite the day every night.
	TEST_F( TrimTests, AnArchivesHeadHoldsItsRecordsAtTheirWidest ){
		string bytes;
		Log::Appender writer{ bytes, 0 };
		IO::Proto::FileStart start;
		start.set_ts( -1 );//a varint's ten bytes.
		start.set_generation( std::numeric_limits<uint32_t>::max() );
		writer.Start( start );
		FileEntry merged, trimmed;
		merged.mutable_merged()->set_daily( -1 );
		merged.mutable_merged()->set_through( std::numeric_limits<uint64_t>::max() );
		writer.Add( move(merged) );
		let levels = Log::TrimMark( {} );
		trimmed.mutable_trimmed()->set_levels( string{(const char*)levels.data(), levels.size()} );
		writer.Add( move(trimmed) );
		for( auto& r : archiveRecords({Line(Cutoff("P7D"), ELogLevel::Error, 1)}) )
			writer.Add( move(r) );
		let head = Log::HeadOf( sv{bytes}.substr(0, Log::ArchiveHeadBytes) );
		ASSERT_TRUE( head && head->Merged );
		EXPECT_EQ( head->Merged->through(), std::numeric_limits<uint64_t>::max() );
		EXPECT_EQ( head->Trimmed, levels );
	}

	//A day of several read windows and written parts, and the shutdown that interrupts it:  wherever it stops, the archive is
	//whole, as it was or trimmed, and leaves no temp.
	TEST_F( TrimTests, ADayOfManyPartsIsWholeWhereverItStops ){
		using enum ELogLevel;
		constexpr uint32 count{ 4'500 };
		let day = Earlier( Cutoff("P7D"), 1 );
		vector<Logging::Entry> entries;
		for( uint32 i=0; i<count; ++i )
			entries.push_back( entry(Noon(day)+std::chrono::milliseconds{i}, i%4 ? Information : Debug, i, "line {}", {Ƒ("{:0>1000}", i)}) );
		let file = Archive( day, entries );
		let before = contents( file );
		ASSERT_GT( before.size(), 4*IO::Records::PartBytes );
		let ages = Log::ParseTrim( {{"P7D", {{"default", "Information"}}}} );
		//Trims the day, stopping at the nth ask:  the asks it took, and what it did.
		let trim = [&]( uint stopAt )ε->std::pair<uint,App::Trimming>{
			uint asks{};
			App::Trimming y;
			run( [&]()->AnyVoidTask{ co_await App::TrimArchive( _root, day, {&ages[0]}, [&]{ return ++asks==stopAt; }, y ); } );
			return { asks, y };
		};
		for( uint stopAt=1;; stopAt += 5 ){//in the first read, the second and among its writes.
			let [asks, y] = trim( stopAt );
			EXPECT_FALSE( fs::exists(fs::path{file}.concat(".tmp")) ) << stopAt;
			if( asks<stopAt ){//it ran to its end.
				EXPECT_GT( asks, 10u ) << "asked for neither each window nor each part";
				EXPECT_EQ( y.Entries, count/4 );
				EXPECT_EQ( y.Bytes, before.size()-fs::file_size(file) );
				break;
			}
			ASSERT_EQ( asks, stopAt ) << "it went on past the stop";
			EXPECT_EQ( y.Entries, 0u );
			ASSERT_EQ( contents(file), before ) << stopAt;
		}
		vector<uint32> kept;
		for( uint32 i=0; i<count; ++i ){
			if( i%4 )
				kept.push_back( i );
		}
		EXPECT_EQ( Lines(file), kept );
		let trimmed = records( file );
		EXPECT_EQ( std::ranges::count_if(trimmed, [](let& r){ return r.has_str(); }), 3+(std::ptrdiff_t)kept.size() );
		ArchiveQuery query{ {}, records(file) };//as the Logs page reads it.
		EXPECT_EQ( query.EntrySize(), kept.size() );
	}

	//#719's third piece: past /logging/proto/zip, a day's archive is gzipped, and reads as it did.
	struct ZipTests : TrimTests{
	protected:
		Ω Zipped( const fs::path& archive )ι->fs::path{ return App::ZippedArchive( archive ); }
		Ω Unzipped( const fs::path& archive )ε->string{ return *Web::Gunzip( contents(Zipped(archive)) ); }
		//An archive in its zipped form alone, as a sweep left it.
		Ω Zip( const fs::path& archive )ε->void{
			Web::Deflater deflater;
			let written = fs::last_write_time( archive );
			save( Zipped(archive), deflater.Add(contents(archive), true) );
			fs::last_write_time( Zipped(archive), written );
			fs::remove( archive );
		}
		//The lines a query of the day reads, whichever form it has.
		Ω Read( const fs::path& archive )ε->vector<uint32>{
			vector<uint32> y;
			let found = BlockAwait( Log::ArchiveReadAwait{archive} );
			if( !found )
				return y;
			for( let& r : *found ){
				if( r.has_entry() )
					y.push_back( r.entry().line() );
			}
			return y;
		}
		Ω Temps( const fs::path& archive )ι->bool{ return fs::exists( fs::path{archive}.concat(".tmp") ) || fs::exists( Zipped(archive).concat(".tmp") ); }
		α Day3( Day day )ε->fs::path{ return Archive( day, {Line(day, ELogLevel::Debug, 1), Line(day, ELogLevel::Information, 2), Line(day, ELogLevel::Error, 3)} ); }
	};

	TEST_F( ZipTests, ADayPastItIsZippedAndReadsAsItDid ){
		let cutoff = Cutoff( "P7D" );
		let within = Day3( cutoff ), past = Day3( Earlier(cutoff, 1) ), old = Day3( Earlier(cutoff, 60) );
		save( Zipped(past).concat(".tmp"), string(100'000, 'x') );//a crash's.
		let bytes = contents( past );
		let written = fs::last_write_time( past );
		let size = fs::file_size( past )+fs::file_size( old );
		Logging::Capture said{ ELogLevel::Information };
		Logging::ClearMemory();
		let start = steady_clock::now();
		let log = Make( "PT0.2S", {{"retention", nullptr}, {"zip", "P7D"}} );
		ASSERT_TRUE( Swept(ELogLevel::Information, "Zipped 2 days") );
		EXPECT_GE( steady_clock::now()-start, 200ms ) << "the sweep ran before its delay";
		EXPECT_EQ( Said(ELogLevel::Information, {Ƒ("{} bytes saved", size-fs::file_size(Zipped(past))-fs::file_size(Zipped(old)))}), 1u );

		EXPECT_FALSE( fs::exists(past) );
		EXPECT_EQ( Unzipped(past), bytes );
		EXPECT_EQ( fs::last_write_time(Zipped(past)), written ) << "the day would stay for another retention";
		EXPECT_FALSE( Temps(past) );
		EXPECT_EQ( Read(past), (vector<uint32>{1, 2, 3}) );
		EXPECT_TRUE( fs::exists(within) && !fs::exists(Zipped(within)) ) << "a day within the age was zipped";
		let days = App::ArchiveDayFiles( _root );
		EXPECT_EQ( days.size(), 3u ) << "a query lists the plain days alone";
		EXPECT_TRUE( days.contains(Earlier(cutoff, 1)) );
	}

	//None is the default, and one that can't be read is said once.
	TEST_F( ZipTests, WhatCantBeReadZipsNothing ){
		let past = Day3( Earlier(Cutoff("P7D"), 400) );
		Logging::Capture errors{ ELogLevel::Error };
		let check = [&]( jobject settings, uint expected ){
			let name = serialize( settings );
			settings.emplace( "retention", nullptr );
			Logging::ClearMemory();
			let log = Make( "PT0.05S", settings );
			EXPECT_FALSE( waitUntil([&]{ return !fs::exists(past); }, 200ms) ) << name;
			EXPECT_EQ( Said(ELogLevel::Error, {"/logging/proto/zip", "zips nothing"}), expected ) << name;
		};
		check( {}, 0 );
		check( {{"zip", nullptr}}, 0 );
		for( let& zip : {jvalue{"1 week"}, jvalue{"PT24H"}, jvalue{7}, jvalue{true}, jvalue{"P1D"}} )
			check( {{"zip", zip}}, 1 );
	}

	//A zip loses nothing, so it trusts the clock, where the purge and the trim leave a log whose every day is past their age.
	TEST_F( ZipTests, EveryDayPastItIsZipped ){
		let newest = Day3( Earlier(Cutoff("P7D"), 1) );
		Logging::Capture said{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"zip", "P7D"}} );
		ASSERT_TRUE( Swept(ELogLevel::Information, "Zipped 1 days") );
		EXPECT_TRUE( fs::exists(Zipped(newest)) );
		EXPECT_EQ( Said(ELogLevel::Warning, {}), 0u );
	}

	//All three in one sweep, over plain days and zipped ones.
	TEST_F( ZipTests, ZippedDaysAreTrimmedAndRemoved ){
		let zip = Cutoff( "P7D" ), trim = Cutoff( "P1M" ), gone = Cutoff( "P1Y" );
		Day3( zip );
		let young = Day3( Earlier(zip, 1) ), plain = Day3( Earlier(trim, 1) ), zipped = Day3( Earlier(trim, 2) ), oldPlain = Day3( Earlier(gone, 1) ), oldZipped = Day3( Earlier(gone, 2) );
		Zip( zipped );
		Zip( oldZipped );
		let before = fs::file_size( Zipped(zipped) );
		let written = fs::last_write_time( Zipped(zipped) );
		Logging::Capture said{ ELogLevel::Information };
		let settings = jobject{ {"retention", "P1Y"}, {"trim", {{"P1M", {{"default", "Information"}}}}}, {"zip", "P7D"} };
		{
			Logging::ClearMemory();
			let log = Make( "PT0.05S", settings );
			ASSERT_TRUE( Swept(ELogLevel::Information, "Zipped 2 days") );
			EXPECT_EQ( Said(ELogLevel::Information, {"Removed 2 days"}), 1u );
			EXPECT_EQ( Said(ELogLevel::Information, {"Trimmed 2 days", "2 entries"}), 1u );
		}
		EXPECT_FALSE( fs::exists(oldPlain.parent_path()) || fs::exists(oldZipped.parent_path()) );
		for( let& day : {young, plain, zipped} )
			EXPECT_TRUE( !fs::exists(day) && fs::exists(Zipped(day)) && !Temps(day) ) << day;
		EXPECT_EQ( Read(young), (vector<uint32>{1, 2, 3}) );
		EXPECT_EQ( Read(plain), (vector<uint32>{2, 3}) );
		EXPECT_EQ( Read(zipped), (vector<uint32>{2, 3}) );
		EXPECT_LT( fs::file_size(Zipped(zipped)), before );
		EXPECT_EQ( fs::last_write_time(Zipped(zipped)), written );

		//The next night finds each as it should be:  a zipped day's mark is read from its first bytes.
		let other = Day3( Earlier(zip, 2) );
		vector<string> were{ contents(Zipped(plain)), contents(Zipped(zipped)) };
		fs::permissions( plain.parent_path(), fs::perms::owner_read | fs::perms::owner_exec );//what would write there fails, and says so.
		Logging::ClearMemory();
		{
			let log = Make( "PT0.05S", settings );
			EXPECT_TRUE( Swept(ELogLevel::Information, "Zipped 1 days") );
		}
		fs::permissions( plain.parent_path(), fs::perms::owner_all );
		EXPECT_TRUE( fs::exists(Zipped(other)) );
		EXPECT_EQ( Said(ELogLevel::Information, {"Trimmed"}), 0u );
		EXPECT_EQ( Said(ELogLevel::Error, {}), 0u );
		EXPECT_EQ( (vector<string>{contents(Zipped(plain)), contents(Zipped(zipped))}), were );
	}

	//A trim writes a zipped day zipped again, so a zip turned off, or whose age goes up, unzips none.
	TEST_F( ZipTests, ATrimLeavesAZippedDayZipped ){
		let trim = Cutoff( "P1M" );
		Day3( Cutoff("P7D") );
		Logging::Capture said{ ELogLevel::Information };
		uint32 i{};
		for( let& zip : {jvalue{}, jvalue{"P1Y"}} ){
			let file = Day3( Earlier(trim, ++i) );
			Zip( file );
			let written = fs::last_write_time( Zipped(file) );
			Logging::ClearMemory();
			let log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", {{"P1M", {{"default", "Information"}}}}}, {"zip", zip}} );
			ASSERT_TRUE( Swept(ELogLevel::Information, "Trimmed 1 days") ) << serialize( zip );
			EXPECT_FALSE( fs::exists(file) ) << serialize( zip );
			EXPECT_FALSE( Temps(file) );
			EXPECT_EQ( Read(file), (vector<uint32>{2, 3}) );
			EXPECT_EQ( fs::last_write_time(Zipped(file)), written );
			EXPECT_EQ( Said(ELogLevel::Information, {"Zipped"}), 0u );
		}
	}

	//As a plain one does:  entries a clock that was behind filed under an old day stay as long as a day written then.
	TEST_F( ZipTests, AZippedDayAgesFromItsLastWrite ){
		let old = Cutoff( "P2Y" );
		Day3( Cutoff("P7D") );
		let late = Day3( old ), gone = Day3( Earlier(old, 1) );
		fs::last_write_time( late, Chrono::ToClock<fs::file_time_type::clock, Clock>(Noon(Earlier(Cutoff("P7D"), 30))) );
		Zip( late );
		Zip( gone );
		Logging::Capture said{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", "P1Y"}} );
		ASSERT_TRUE( Swept(ELogLevel::Information, "Removed 1 days") );
		EXPECT_TRUE( fs::exists(Zipped(late)) );
		EXPECT_FALSE( fs::exists(gone.parent_path()) );
	}

	//A round into a zipped day merges with what it held and leaves it plain, until that write is past the age.
	TEST_F( ZipTests, ARoundIntoAZippedDayUnzipsIt ){
		let day = Earlier( Cutoff("P7D"), 1 );
		let past = Day3( day );
		Zip( past );
		let log = Make( "PT0.2S", {{"retention", nullptr}, {"zip", "P7D"}} );
		log->Write( Line(day, ELogLevel::Information, 9) );
		ASSERT_TRUE( waitUntil([&]{ return fs::exists(past) && !fs::exists(File()); }) );
		EXPECT_FALSE( fs::exists(Zipped(past)) );
		EXPECT_EQ( Lines(past), (vector<uint32>{1, 2, 3, 9}) );
		let head = Log::HeadOf( contents(past) );
		ASSERT_TRUE( head );
		EXPECT_EQ( head->Start.generation(), 4u );
		{
			Logging::Capture said{ ELogLevel::Information };
			Logging::ClearMemory();
			let other = Day3( Earlier(day, 1) );
			let sweeping = Make( "PT0.05S", {{"retention", nullptr}, {"zip", "P7D"}} );
			ASSERT_TRUE( Swept(ELogLevel::Information, "Zipped 1 days") );
			EXPECT_TRUE( fs::exists(past) ) << "a day written today was zipped again tonight";
		}
		fs::last_write_time( past, Chrono::ToClock<fs::file_time_type::clock, Clock>(Noon(day)) );
		let sweeping = Make( "PT0.05S", {{"retention", nullptr}, {"zip", "P7D"}} );
		EXPECT_TRUE( waitUntil([&]{ return !fs::exists(past); }) );
		EXPECT_EQ( Read(past), (vector<uint32>{1, 2, 3, 9}) );
	}

	//A damaged .gz keeps no other day from the round, as a damaged archive doesn't, and is left for whoever can repair it.
	TEST_F( ZipTests, ARoundIntoADamagedZippedDayDropsItsEntries ){
		let day = Earlier( Cutoff("P7D"), 1 );
		let whole = [&]{ let file = Day3( day ); Zip( file ); return contents( Zipped(file) ); }();
		string flipped{ whole };
		flipped[flipped.size()/2] ^= 0x55;
		Web::Deflater deflater;
		let foreign = deflater.Add( "not an archive", true );
		for( let& bytes : {whole.substr(0, whole.size()-9), flipped, whole+whole, "not a gzip"s, foreign, ""s} ){
			let file = Zipped( App::ArchiveDayFile(_root, day) );
			save( file, bytes );
			let other = App::ArchiveDayFile( _root, Earlier(day, 1) );
			fs::remove( other );
			Logging::Capture errors{ ELogLevel::Error };
			Logging::ClearMemory();
			let log = Make( "PT0.1S" );
			log->Write( Line(day, ELogLevel::Information, 8) );
			log->Write( Line(Earlier(day, 1), ELogLevel::Information, 9) );
			ASSERT_TRUE( waitUntil([&]{ return fs::exists(other) && !fs::exists(File()); }) ) << bytes.size();
			EXPECT_EQ( Said(ELogLevel::Error, {file.string(), "its 1 entries"}), 1u ) << bytes.size();
			EXPECT_EQ( contents(file), bytes );
			EXPECT_FALSE( fs::exists(App::ArchiveDayFile(_root, day)) ) << "a damaged day was put back as if it were whole";
			EXPECT_FALSE( Temps(App::ArchiveDayFile(_root, day)) );
			EXPECT_THROW( Read(App::ArchiveDayFile(_root, day)), IO::IOException ) << bytes.size();
		}
	}

	//A crash between the two files leaves both:  the plain one is the day's, and the other is made again.
	TEST_F( ZipTests, WhereBothAreThereThePlainOneIsTheDays ){
		let day = Earlier( Cutoff("P7D"), 1 );
		Zip( Archive(day, {Line(day, ELogLevel::Information, 1)}) );
		let file = Day3( day );
		EXPECT_EQ( Read(file), (vector<uint32>{1, 2, 3}) );
		Logging::Capture said{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"zip", "P7D"}} );
		ASSERT_TRUE( Swept(ELogLevel::Information, "Zipped 1 days") );
		EXPECT_FALSE( fs::exists(file) );
		EXPECT_EQ( Read(file), (vector<uint32>{1, 2, 3}) );
	}

	//What can't be read through is neither zipped nor trimmed, in either form, is said in one line each, and holds no other back.
	TEST_F( ZipTests, ADamagedDayStaysAndHoldsNoOtherBack ){
		let cutoff = Cutoff( "P7D" );
		let foreign = Plant( Earlier(cutoff, 30) );
		let torn = Day3( Earlier(cutoff, 20) );
		let tornBytes = contents( torn )+"not a protobuf";
		Plant( Earlier(cutoff, 20), tornBytes );
		let cut = Day3( Earlier(cutoff, 15) );
		Zip( cut );
		let cutBytes = contents( Zipped(cut) ).substr( 0, fs::file_size(Zipped(cut))-9 );
		save( Zipped(cut), cutBytes );
		fs::last_write_time( Zipped(cut), Chrono::ToClock<fs::file_time_type::clock, Clock>(Noon(Earlier(cutoff, 15))) );
		let empty = Plant( Earlier(cutoff, 12), "" );
		let whole = Day3( Earlier(cutoff, 10) );
		Plant( cutoff );
		Logging::Capture said{ ELogLevel::Information };
		Logging::ClearMemory();
		let log = Make( "PT0.05S", {{"retention", nullptr}, {"trim", {{"P7D", {{"default", "Error"}}}}}, {"zip", "P7D"}} );
		ASSERT_TRUE( Swept(ELogLevel::Error, "3 days") );
		EXPECT_EQ( Said(ELogLevel::Error, {"4 days", "could not be trimmed", foreign.string()}), 1u );
		EXPECT_EQ( Said(ELogLevel::Error, {"3 days", "could not be zipped", foreign.string()}), 1u );
		EXPECT_EQ( Said(ELogLevel::Error, {}), 2u );
		EXPECT_EQ( Said(ELogLevel::Information, {"Zipped 1 days"}), 1u );
		EXPECT_EQ( Read(whole), (vector<uint32>{3}) );
		EXPECT_EQ( contents(foreign), "an archive's bytes" );
		EXPECT_EQ( contents(torn), tornBytes );
		EXPECT_EQ( contents(empty), "" );
		EXPECT_EQ( contents(Zipped(cut)), cutBytes );
		EXPECT_FALSE( fs::exists(cut) );
		for( let& file : {foreign, torn, cut, empty, whole} )
			EXPECT_FALSE( Temps(file) ) << file;
	}

	//A read that meets the day as it changes its form, either way, finds it.
	TEST_F( ZipTests, AReadFindsADayThatIsChangingItsForm ){
		let file = Day3( Earlier(Cutoff("P7D"), 1) );
		let plain = contents( file );
		Web::Deflater deflater;
		let zipped = deflater.Add( plain, true );
		constexpr uint count{ 2'000 };
		std::barrier together{ 2 };//a change to a read, as one sweep makes no other of the day.
		//A side that throws leaves the barrier, so the other carries on alone rather than waiting on it for good.
		std::jthread changing{ [&]{
			try{
				for( uint i=0; i<count; ++i ){
					let from = i%2 ? Zipped( file ) : file, to = i%2 ? file : Zipped( file );
					save( _root/"next", i%2 ? plain : zipped );
					together.arrive_and_wait();
					IO::Replace( _root/"next", to );
					fs::remove( from );
					together.arrive_and_wait();
				}
			}
			catch( const std::exception& e ){
				ADD_FAILURE() << "changing:  " << e.what();
				together.arrive_and_drop();
			}
		} };
		uint missed{};
		try{
			for( uint i=0; i<count; ++i ){
				together.arrive_and_wait();
				missed += Read( file ).size()!=3;
				together.arrive_and_wait();
			}
		}
		catch( const std::exception& e ){
			ADD_FAILURE() << "reading:  " << e.what();
			together.arrive_and_drop();
		}
		EXPECT_EQ( missed, 0u );
	}

	//A day of many parts, zipped and then trimmed in its zipped form, stopped at each ask:  it is whole wherever it stops, in
	//the form it had, and leaves no temp.
	TEST_F( ZipTests, ADayOfManyPartsIsWholeWhereverItStops ){
		using enum ELogLevel;
		constexpr uint32 count{ 3'000 };
		let day = Earlier( Cutoff("P7D"), 1 );
		vector<Logging::Entry> entries;
		std::mt19937_64 random{ 719 };//so the zipped day is of several windows too.
		for( uint32 i=0; i<count; ++i ){
			string text;
			while( text.size()<1'000 )
				text += std::to_string( random() );
			entries.push_back( entry(Noon(day)+std::chrono::milliseconds{i}, i%4 ? Information : Debug, i, "line {}", {move(text)}) );
		}
		let file = Archive( day, entries );
		let before = contents( file );
		let written = fs::last_write_time( file );
		ASSERT_GT( before.size(), 3*IO::Records::PartBytes );
		for( uint stopAt=1;; ++stopAt ){
			uint asks{};
			optional<uint> freed;
			run( [&]()->AnyVoidTask{ co_await App::ZipArchive( _root, day, [&]{ return ++asks==stopAt; }, freed ); } );
			EXPECT_FALSE( Temps(file) ) << stopAt;
			if( asks<stopAt ){
				EXPECT_GT( asks, 4u ) << "asked for neither each window nor each part";
				ASSERT_TRUE( freed );
				EXPECT_EQ( *freed, before.size()-fs::file_size(Zipped(file)) );
				break;
			}
			ASSERT_FALSE( freed );
			ASSERT_TRUE( !fs::exists(Zipped(file)) && contents(file)==before ) << stopAt;
		}
		EXPECT_FALSE( fs::exists(file) );
		EXPECT_EQ( Unzipped(file), before );
		ASSERT_GT( fs::file_size(Zipped(file)), IO::Records::PartBytes );

		let zippedBytes = contents( Zipped(file) );
		let ages = Log::ParseTrim( {{"P7D", {{"default", "Information"}}}} );
		for( uint stopAt=1;; ++stopAt ){
			uint asks{};
			App::Trimming y;
			run( [&]()->AnyVoidTask{ co_await App::TrimArchive( _root, day, {&ages[0]}, [&]{ return ++asks==stopAt; }, y ); } );
			EXPECT_FALSE( Temps(file) ) << stopAt;
			ASSERT_FALSE( fs::exists(file) ) << stopAt << ":  left plain";
			EXPECT_EQ( fs::last_write_time(Zipped(file)), written ) << stopAt;
			if( asks<stopAt ){
				EXPECT_GT( asks, 8u ) << "asked for neither each window nor each part";
				EXPECT_EQ( y.Entries, count/4 );
				ASSERT_LT( fs::file_size(Zipped(file)), zippedBytes.size() );
				EXPECT_EQ( y.Bytes, zippedBytes.size()-fs::file_size(Zipped(file)) ) << "freed is from what the day took on disk";
				break;
			}
			EXPECT_EQ( y.Entries, 0u );
			ASSERT_EQ( contents(Zipped(file)), zippedBytes ) << stopAt;
		}
		EXPECT_EQ( Read(file).size(), count-count/4 );
	}

	//The Logs page's query, over a day a round archived and a sweep then zipped.
	TEST_F( LogTests, AZippedDayAnswersTheQuery ){
		let file = DayArchivePath( 9 );
		fs::remove( file );
		fs::remove( App::ZippedArchive(file) );
		let text = Ƒ( "zipped day {}", ToIsoString(Clock::now()) );
		let id = Round( 9, text, 100 );
		ASSERT_TRUE( WaitForFile(file) );
		optional<uint> freed;
		{
			CoGuard lock;
			ASSERT_TRUE( waitUntil([&]{ lock = Log().TryLockDailyFile(); return (bool)lock; }) );
			run( [&]()->AnyVoidTask{ co_await App::ZipArchive( Log().Root(), {std::chrono::year{2025}, std::chrono::month{1}, std::chrono::day{9}}, []{ return false; }, freed ); } );
		}
		ASSERT_TRUE( freed && !fs::exists(file) );
		constexpr auto q = "logs( text: {eq: $text} ){ entries{templateId} }";
		let logs = BlockAwait( App::LogQLAwait{move(QL::Parse(q, {{"text", text}}, {}).Queries()[0])} );
		uint matched{};
		for( let& log : logs.at("entries").as_array() )
			matched += ToUuid( log.at("templateId").as_string() )==id;
		EXPECT_EQ( matched, 1u );
		fs::remove( App::ZippedArchive(file) );
	}
}