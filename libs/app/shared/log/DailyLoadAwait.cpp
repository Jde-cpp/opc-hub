#include <jde/app/log/DailyLoadAwait.h>
#include <jde/fwk/io/FileAwait.h>
#include <jde/app/log/ProtoLog.h>

#define let const auto
namespace Jde::App{
	constexpr ELogTags _tags = ELogTags::ExternalLogger;
	α DailyLoadAwait::Execute()ι->VoidAwait::Task{
		CoGuard lock;//held to the end of the read.
		try{
			lock = co_await _log._fileLock.Lock();
			auto y = _log.Entries();
			TRACE( "Memory item count: {}", y.size() );
			auto& file = _log._file;
			if( !file.Current() )
				file = co_await Log::DailyOpenAwait{ _log.DailyFile(), file };
			std::ranges::copy( file.Salvaged, std::back_inserter(y) );
			if( file.Runs.size() ){
				sp<IO::OpenFile> open;
				try{
					open = ms<IO::OpenFile>( file.Path );
				}
				catch( IO::IOException& e ){
					if( e.Error!=IO::EIOError::NotFound )
						throw;
					e.SetLevel( ELogLevel::Debug );//removed since the process last wrote it:  the next flush finds out.
				}
				if( open ){
					auto records = co_await Log::RunsReadAwait{ move(open), file.Runs };
					TRACE( "DailyFile item count: {}", records.size() );
					std::ranges::move( records, std::back_inserter(y) );
				}
			}
			lock.unlock();//before resuming, as ArchiveAwait does:  the query goes on from here on this stack, and a flush or a round would wait for all of it.
			Resume( move(y) );
		}
		catch( runtime_error& e ){
			lock.unlock();
			ResumeExp( move(e) );
		}
	}
}