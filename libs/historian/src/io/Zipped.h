#pragma once
#include <jde/fwk/io/FileAwait.h>
#include <jde/fwk/io/records/Days.h>
#include <jde/fwk/io/records/FileState.h>
#include "Records.h"

//hist.zip (spec *Zip*):  a day's archive past the age is <name>.binpb.gz, the archive's own bytes gzipped whole, so
//its generation and offsets hold and any gzip tool opens it.  Live files and modifications files stay plain.
namespace Jde::Opc::Hist{
	//A day's zipped file, for its plain one.  Where a crash left both, the plain one is true.
	α ZippedPath( const fs::path& file )ι->fs::path;
	//The day a file was last written on, in tz, which a day zips by where it is later than its own:  one a late record or
	//a correction rewrote stays plain until that write is past the age.  None for a file that isn't there.
	α WrittenOn( const fs::path& file, const std::chrono::time_zone& tz )ι->optional<IO::Records::Day>;
	//Removes each scratch file a process that crashed left under root:  the historian's, once it holds root's lock.
	α RemoveScratch( const fs::path& root )ι->void;

	//A zipped file's bytes as they inflate, in order, with no file made of them:  what reads its archive's head.
	struct Inflating final : noncopyable{
		//Throws for a file too short to be a gzip.  window is how much of the file it reads at a time.
		Inflating( sp<IO::OpenFile> zipped, uint window, SL sl )ε;
		~Inflating();
		//What the stream inflates to, from its last four bytes:  a whole archive's, under 4 GiB, which Zip keeps to.
		α Size()Ι->uint{ return _size; }
		//The window's bytes, which must begin where the last one ended:  fewer at the stream's end.  Throws, at Error, for a
		//stream that is damaged or cut short.
		α Fetch( IO::Records::Window window, SL sl )ε->string;
		//Once Fetch has come back short:  throws, at Error, unless the stream ended there, at Size, with its file.
		α Ended( SL sl )ε->void;
	private:
		struct State;
		const sp<IO::OpenFile> _file;
		const uint _window;
		uint _size{};
		up<State> _state;
	};

	//One group's zipped days inflated, each into a scratch file under hist.path that is unlinked once it is open, so the
	//record layer reads it as any archive and nothing of it outlasts the process.  A few stay, for the pages of a read and
	//the rewrite of a day a late record reaches, each until a `delay` passes with no use of it.  Its own locks:  a read
	//inflates outside its group's.
	struct Inflated final : noncopyable{
		Inflated( fs::path root, string name )ι;
		//The archive zipped holds, which inflates to size bytes:  the day's scratch file while it is kept for a file of that
		//stamp, else inflated now, one at a time.  Throws, at Error, for one that can't be unzipped, or isn't size bytes.
		α Open( IO::Records::Day day, const sp<IO::OpenFile>& zipped, const IO::Records::Stamp& stamped, uint size, SL sl )ε->sp<IO::OpenFile>;
		α Forget( IO::Records::Day day )ι->void;//purged, or plain again.
		//A flush's, at now:  lets go of each not used since the flush `idle` before, or stamped after now by a clock set back since.
		α Expire( TimePoint now, Duration idle )ι->void;
		α Held()Ι->uint;//for tests and diagnostics.
		//Process-wide, for tests:  the archives inflated, and the most open at once anywhere, both since the last call.
		struct Tally final{ uint Inflates; uint Peak; };
		Ω Counted()ι->Tally;
		static constexpr uint Kept{ 4 };
	private:
		struct Entry final{ IO::Records::Day Date; IO::Records::Stamp Stamped; sp<IO::OpenFile> File; TimePoint Used; };
		α Find( IO::Records::Day day, const IO::Records::Stamp& stamped )ι->sp<IO::OpenFile>;
		const fs::path _root;
		const string _name;
		absl::Mutex _inflating;//held through an inflate, before _mutex.
		mutable absl::Mutex _mutex;
		vector<Entry> _entries ABSL_GUARDED_BY(_mutex);//the last used first.
		TimePoint _now ABSL_GUARDED_BY(_mutex){};//the last Expire's, which a use is stamped with.
	};

	//A day's archive gzipped:  read through as records a window at a time, so one that is damaged stays plain, into a temp
	//file beside it, which Place renames to its zipped name before the plain file goes.
	struct Zip final{
		//None for a file that isn't there, isn't an archive, holds 4 GiB or more, whose size a gzip's end can't say, or was
		//last written on or after before:  it stays plain.  Throws when it can't be opened or its head read.
		Ω Begin( IO::Records::Day day, fs::path path, IO::Records::Day before, const std::chrono::time_zone& tz, SL sl )ε->optional<Zip>;
		Zip( Zip&& )ι;
		α operator=( Zip&& )ι->Zip&;
		~Zip();
		IO::Records::Day Date;
		fs::path Path;
		fs::path Zipped;
		fs::path Temp;
		α File()Ι->const sp<IO::OpenFile>&;
		α Wants()Ι->optional<IO::Records::Window>;//the archive's bytes it reads next:  none once it has read it through.
		//The temp file's next part, empty while it has too little to write.  Throws when the archive doesn't read through.
		α Feed( string&& bytes, SL sl )ε->string;
		α Last()Ι->bool;//the part Feed gave is the temp file's last, which Write fsyncs:  it may be empty.
		α Stale()Ι->bool;//the archive changed since Begin, or went:  a flush's writes, or a purge, while it paused.
		α Write( string&& part, SL sl )ι->IO::WriteAwait;//the first makes the temp file, or cuts one a crash left.
		//Once the last part is written and durable:  the temp file takes the archive's last-write time and its zipped name,
		//the directory is fsynced, and the plain file goes.  The bytes saved.  Throws, with the plain file in place, when it
		//changed meanwhile or a step fails.
		α Place( const fs::path& root, SL sl )ε->uint;
		α Abandon()ι->void;//the temp file goes.
	private:
		struct State;
		Zip( IO::Records::Day day, fs::path path, up<State> state )ι;
		up<State> _state;
	};
	//Zip, now, for a group that isn't hosted, whose files no flush writes:  the bytes saved, none for a day Begin leaves.
	α ZipDay( const fs::path& root, sv name, IO::Records::Day day, IO::Records::Day before, const std::chrono::time_zone& tz, SL sl )ε->optional<uint>;
}