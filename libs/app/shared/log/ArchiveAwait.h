#pragma once
#include <jde/fwk/co/AnyAwait.h>
#include <jde/app/log/Trim.h>

namespace Jde::App{
	struct ProtoLog;
	//The archive round:  under ProtoLog::_fileLock, each entry of the file's runs goes to its local day's archive
	//with the strings it names, and the file is removed.  A day's archive is written anew, the entries it holds merged in
	//time order with the day's new ones, under a FileStart one generation on and a Merged naming the daily file and how
	//far into it the round read (Log.proto's FileEntry):  a round that failed at a later day, or a crash before the
	//removal, leaves the archive in place and the next round adds none of its entries again.  A zipped day is unzipped
	//first, and stays plain until it is past the zip's age again.
	//The round holds neither the file nor a day (#681):  it reads the file through once for its days and the ids of the
	//strings each names, then for each day once for those strings and once for its entries, a window at a time, and
	//writes the archive a part at a time.  What it keeps for a round is those ids, a few tens of bytes for each string a
	//day names.
	//The file is written to a temp beside it and renamed over, so the name only ever refers to a complete archive.  An
	//archive that isn't the layer's, an earlier build's included, or that can't be read through, is left as it is and the
	//day's entries are dropped, with an error, rather than held for a file that will never take them.
	//The lock covers the daily *file* only - ProtoLog::Write never takes it, it only takes ProtoLog::_mutex.  So the round
	//archives what is durably in the file and nothing else; ProtoLog::Save flushes its buffer into the file before starting
	//a round, and entries written after that stay buffered for the next one.
	struct ArchiveAwait final : VoidAwait{
		ArchiveAwait( ProtoLog& log, SRCE )ι:VoidAwait{ sl }, _log{ log }{}
		α Suspend()ι->void override{ Execute(); }
	private:
		α Execute()ι->VoidAwait::Task;
		ProtoLog& _log;
	};
	//Removes a day from the archives under root, plain and zipped, with the temp files a crash left there
	//(IO::Records::RemoveDay).  Under ProtoLog::_fileLock, as a round's writes of the day are.
	α RemoveArchiveDay( const fs::path& root, std::chrono::year_month_day day, SRCE )ε->optional<uint>;

	//What TrimArchive did:  the entries it dropped, and the bytes that freed.
	struct Trimming final{
		uint Entries{};
		uint Bytes{};
	};
	//Rewrites a day's archive with the entries ages keep and the strings those name alone, under a Trimmed that says so, keeping
	//its last write's time, which is what the day ages from.  A day that keeps none is removed, and one whose Trimmed names the
	//same levels, or that has no archive, is left as it is.  Read twice, a window at a time, so no day is held whole.  A zipped
	//day is read inflated into a temp, and written zipped again, so no change of the zip's unzips one.  Once stopping says so it
	//gives the day up between one read or write and the next, for a later sweep.  Throws, at Debug since the sweep says it, for a day that isn't the record layer's,
	//can't be read through or can't be written, which stays as it was.  Under ProtoLog::_fileLock.
	α TrimArchive( const fs::path& root, std::chrono::year_month_day day, const Log::TrimAges& ages, const std::function<bool()>& stopping, Trimming& y, SRCE )ι->AnyVoidTask;
	//Gzips a day's archive to ZippedArchive, which any gzip tool opens, keeping its last write's time, and then removes the plain
	//one.  freed is the bytes that saved, none for a day left as it is:  already zipped, or with no archive.  Read through and
	//written a part at a time, with TrimArchive's stopping and its throws.  Under ProtoLog::_fileLock.
	α ZipArchive( const fs::path& root, std::chrono::year_month_day day, const std::function<bool()>& stopping, optional<uint>& freed, SRCE )ι->AnyVoidTask;
}