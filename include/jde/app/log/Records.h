#pragma once
#include <absl/container/flat_hash_map.h>
#include <jde/fwk/co/AnyAwait.h>
#include <jde/fwk/io/FileAwait.h>
#include <jde/fwk/io/records/FileState.h>
#include <jde/fwk/io/records/Rewrite.h>
#include <jde/app/proto/Log.pb.h>

namespace Jde::App::Log{
	using Proto::FileEntry;
	//The framework's record layer (include/jde/fwk/io/records) over the log's record (Log.proto's FileEntry):  its
	//FileStart is the oneof's file_start and its Checkpoint its checkpoint.  The layer frames, scans, merges and rewrites;
	//what is the log's own stays here:  the daily file's state and the archives' Merged mark.  A file that isn't the
	//layer's, an earlier build's included, is what the layer makes of any such file:  refused, or dropped as a torn start.
	constexpr uint32_t StartField{ FileEntry::kFileStartFieldNumber };
	constexpr uint32_t CheckpointField{ FileEntry::kCheckpointFieldNumber };
	using IO::Records::Run;
	using IO::Records::Window;
	using IO::Records::ENext;
	using IO::Records::EStop;

	//The layer's time for the log:  ns since the epoch.
	Ξ Ns( TimePoint t )ι->int64_t{ return std::chrono::duration_cast<std::chrono::nanoseconds>( t.time_since_epoch() ).count(); }
	Ξ Ns( const google::protobuf::Timestamp& t )ι->int64_t{ return t.seconds()*1'000'000'000+t.nanos(); }
	//A record's time:  an entry's, and none for a String, a Merged, a Trimmed or one of the layer's.
	α Time( const FileEntry& r )ι->optional<int64_t>;
}
namespace Jde::IO::Records{
	template<> struct Traits<App::Log::FileEntry>{
		using R = App::Log::FileEntry;
		static constexpr uint32_t StartField{ App::Log::StartField };
		static constexpr uint32_t CheckpointField{ App::Log::CheckpointField };
		Ω Known( uint32_t field )ι->bool{ return field==R::kEntry || (field>=R::kStr && field<=R::kTrimmed); }
		Ω Time( const R& r )ι->optional<Records::Time>{ return App::Log::Time( r ); }
		Ω ToDisk( R&, State& )ι->void{}//the log's times are absolute on disk.
		Ω ToMemory( R&, State& )ι->void{}
		Ω SetStart( R& r, const Proto::FileStart& f )ι->void{ *r.mutable_file_start() = f; }
	};
}
namespace Jde::App::Log{//after the traits, which the layer's templates are constrained on.
	using Appender = IO::Records::Appender<FileEntry>;
	using Reader = IO::Records::Reader<FileEntry>;

	//The String ids a file holds, which an append leaves out:  the most recently used, up to Cap, so a day of distinct
	//arguments stays bounded.  One forgotten is written again by the next run that names it.
	struct FileStrings final{
		α Holds( uuid id )ι->bool;//marks it used.
		α Add( uuid id )ι->void;
		α Clear()ι->void{ _ids.clear(); }
		α Size()Ι->uint{ return _ids.size(); }
		static constexpr uint Cap{ 1<<17 };//131,072 ids.
	private:
		absl::flat_hash_map<uuid,uint,std::hash<uuid>> _ids;//each one's last use.
		uint _sequence{};
	};

	//One append to the daily file, a run, between DailyFile::Prepare and Commit.
	struct Pending final{
		fs::path Path;
		uint Offset{};//the file's bytes that stay, which the run follows.
		string Bytes;
		bool Restart{};//the file was removed since, so what was known of it goes.
		uint End{};
		IO::Records::State Chain{};
		vector<Run> Runs;
		int64_t Identity{};//the file's, which the run's FileStart sets when it opens the file.
		vector<uuid> Strings;//the ids of the Strings it writes, which Commit adds to the file's.
		//Cuts the file to Offset and writes the run after it.  Not fsynced:  the log is best effort, as its text file
		//is, and a checkpoint tells a torn flush apart whether or not the bytes reached the device.
		α Write( SRCE )ι->IO::WriteAwait;
	};
	//The daily file as the process knows it:  the record layer's state of it, from its first-open scan and from its
	//own appends since, under ProtoLog::_fileLock, which every flush, round and query takes.
	struct DailyFile final : IO::Records::FileState{
		bool Opened{};//scanned, converted or made by this process:  until then nothing is known of it.
		int64_t Identity{};//its FileStart's ts, which names it to the archives (Log.proto's Merged); 0 until it is made.
		//The whole records of a torn last append, which the scan found past the last checkpoint:  the next append writes
		//them again, so a tear loses only the record it cut, and a query sees them meanwhile.
		vector<FileEntry> Salvaged;
		FileStrings Strings;//from its scan and its appends since.
		//The run that writes records after what is known, Salvaged with them, leaving out a String the file holds:  a file
		//with nothing kept opens with its FileStart.  Its Strings come first, then its entries in time order, as the layer
		//has a run, whatever order the threads that logged them reached the buffer in:  an archive round merges the runs, and
		//writes a day in time order without holding it.
		//Cuts a torn tail the scan found first.  Throws when the file holds other bytes than the log wrote, forgetting
		//what it knew so the next write scans it again, and when the log won't write to it (Refused), at Error the first
		//time and at Debug after.
		α Prepare( vector<FileEntry> records, SRCE )ε->Pending;
		//Once the run's Write has returned.
		α Commit( Pending&& run )ι->void;
		//Once an archive round has removed the file:  nothing is known of it but Salvaged, which no append has written.
		α Removed()ι->void;
		//Opened, and not a refused file changed since its scan, repaired perhaps, which the next open scans again.
		α Current()Ι->bool;
	};

	//The daily file's first open in the process:  the layer's scan, fed a window at a time (More:  Wants/Feed), which
	//keeps the file through its last good checkpoint and salvages the whole records after it.  Nothing to read when the
	//file isn't there.  Throws when it is there and can't be read through.  was:  the state it replaces.  A torn tail inside
	//was's outstanding append is that append's, whose records the log holds again, so was's Salvaged is kept instead.
	struct Opening final : noncopyable{
		Opening( fs::path path, const DailyFile& was, SRCE )ε;
		~Opening();
		α Next()ε->ENext;//More:  Wants/Feed.  End:  Take.  Never Record.
		α Wants()Ι->optional<Window>;
		α Feed( string&& bytes )ι->void;
		α File()Ι->const sp<IO::OpenFile>&{ return _file; }
		α Take()ι->DailyFile{ return move( _y ); }
	private:
		struct Decoder;

		DailyFile _y;
		sp<IO::OpenFile> _file;
		up<Decoder> _decoder;
		optional<IO::Records::Scanner> _scanner;
		optional<IO::Records::FileState::Append> _outstanding;
		vector<FileEntry> _salvaged;
	};
	//The first open through the file awaitables, for a coroutine of any task type.
	struct DailyOpenAwait final : AnyAwait<DailyFile>{
		DailyOpenAwait( fs::path path, const DailyFile& was, SRCE )ι:AnyAwait<DailyFile>{ sl }, _path{ move(path) }, _was{ was }{}
		α Suspend()ι->void override{ Open(); }
	private:
		α Open()ι->VoidTask;
		fs::path _path;
		const DailyFile& _was;
	};
	//Every record of runs, in file order, read through the file awaitables, the layer's two records left out:  runs that
	//follow each other are read as one span.  Throws, at Error, when a run can't be read through:  the file no longer reads
	//as its scan did.
	struct RunsReadAwait final : AnyAwait<vector<FileEntry>>{
		RunsReadAwait( sp<IO::OpenFile> file, vector<Run> runs, SRCE )ι:AnyAwait<vector<FileEntry>>{ sl }, _file{ move(file) }, _runs{ move(runs) }{}
		α Suspend()ι->void override{ Read(); }
	private:
		α Read()ι->VoidTask;
		sp<IO::OpenFile> _file;
		vector<Run> _runs;
	};
	//Every record of bytes, a whole file read already, the layer's two records left out.  Throws as RunsReadAwait does.
	α ParseRecords( sv bytes, const fs::path& path, SRCE )ε->vector<FileEntry>;

	//An archive open to read, none when it isn't there.
	α OpenArchive( const fs::path& path, SRCE )ε->sp<IO::OpenFile>;
	//A day's archive, whole:  ParseRecords of its bytes, path its plain file's and ZippedArchive read where that is gone.  None
	//when both are, the sweep having removed its day since it was listed.  Throws, at Error, for a file the layer didn't write
	//or a damaged gzip, and as ParseRecords does.
	struct ArchiveReadAwait final : AnyAwait<optional<vector<FileEntry>>>{
		ArchiveReadAwait( fs::path path, SRCE )ι:AnyAwait<optional<vector<FileEntry>>>{ sl }, _path{ move(path) }{}
		//Opens:  a file that is gone, or can't be opened, completes here, so a query that meets a run of removed days carries on
		//without suspending, where a resume from inside the read would nest a frame for each.
		α await_ready()ι->bool override;
		α Suspend()ι->void override{ Read(); }
	private:
		α Read()ι->VoidTask;
		fs::path _path;
		sp<IO::OpenFile> _file;
		bool _zipped{};
	};

	//What an archive opens with:  its FileStart, and the Merged and the Trimmed after it.
	struct ArchiveHead final{
		IO::Proto::FileStart Start;
		optional<Proto::Merged> Merged;
		optional<uuid> Trimmed;//the levels it was trimmed to.
	};
	constexpr uint ArchiveHeadBytes{ 96 };//holds the three at their widest.
	constexpr uint ZippedHeadBytes{ 1024 };//of a zipped one, inflate to more than that:  a gzip header and a block's code tables take a few hundred.
	//From a file's first bytes:  none for one that isn't the layer's.
	α HeadOf( sv bytes )ι->optional<ArchiveHead>;
}