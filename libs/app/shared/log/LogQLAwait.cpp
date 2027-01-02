#include <jde/app/log/LogQLAwait.h>
#include <jde/fwk/chrono.h>
#include <jde/fwk/co/AnyAwait.h>
#include <jde/fwk/io/protobuf.h>
#include <jde/fwk/log/log.h>
#include <jde/app/log/DailyLoadAwait.h>
#include <jde/app/log/ProtoLog.h>

#define let const auto

namespace Jde::App{
	constexpr ELogTags _tags{ ELogTags::ExternalLogger };
	using namespace std::chrono;
	//Today's log first, whatever the order:  a round moves its entries to the archives, so one that moves meanwhile is in both,
	//and taken once (ArchiveQuery::Append), where a read of it last would find that entry in neither.  Then the archives, oldest
	//first for an ascending order, which no order is, and newest first for any other, until no day left can hold an entry of the
	//page:  today's log can hold entries of any time, forwarded late.  It is skipped when the end bound falls before it starts.
	//An order that isn't time's reads every day within the bounds, a day at a time, holding only the page between them (Trim).
	α LogQLAwait::Execute()ι->TAwait<jvalue>::Task{
		try{
			auto& log = _log ? *_log : Logging::GetLogger<ProtoLog>();
			const LogFilter filter{ _ql, _sl };
			if( let most = log.ReadLimit(), asked = _ql.Limit(); most && (!asked || asked>most) )
				_ql.Args["limit"] = most;
			let bounds = TimeBounds( _ql.Filter() );
			let& [start, end] = bounds;
			let& ob = _ql.OrderByJson();
			let timeAsc = ob.empty() || ( ob[0].first=="time" && ob[0].second );
			ArchiveQuery archive{ move(_hidden) };
			if( !end || *end > log.DailyFileStart() ){
				archive.Append( filter, co_await Any(DailyLoadAwait{log}) );
				archive.Trim( _ql );
				TRACE( "Daily entries: {}", archive.EntrySize() );
			}
			if( let files = ArchiveDayFiles(log.Root()); files.size() ){
				let& tz = log.TimeZone();
				let first = start ? Chrono::LocalYMD( *start, tz ) : files.begin()->first;
				let last = end ? Chrono::LocalYMD( *end-Duration{1}, tz ) : files.rbegin()->first;
				vector<std::pair<year_month_day,fs::path>> days;
				for( let& [ymd,file] : files ){
					if( ymd>=first && ymd<=last )
						days.emplace_back( ymd, file );
				}
				if( !timeAsc )
					std::ranges::reverse( days );
				for( let& [ymd,file] : days ){
					let dayStart = Chrono::DayStart( ymd, tz );
					if( archive.IsComplete(_ql, {dayStart, Chrono::NextDayStart(dayStart, tz)}) )
						break;
					if( auto records = co_await Log::ArchiveReadAwait{file, _sl}; records ){
						archive.Append( filter, move(*records) );
						archive.Trim( _ql );
					}
				}
			}
			Resume( archive.ToJson(_ql) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}