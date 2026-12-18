#include <jde/historian/Historian.h>
#include <jde/fwk/exceptions/IOException.h>
#include "Store.h"
#include "io/DayFiles.h"

#define let const auto

namespace Jde::Opc::Hist{
	constexpr ELogTags _tags{ ELogTags::IO };

	Swept::~Swept(){
		uint days, bytes, failed;
		string error;
		{
			ul _{ _mutex };
			days = _days; bytes = _bytes; failed = _failed;
			error = move( _error );
		}
		let& path = _store->Config.Path;
		if( days )
			INFO( "Retention removed {} days of groups' files from the historian's '{}':  {} bytes.", days, path.string(), bytes );
		if( failed )
			ERR( "Retention could not remove {} days of groups' files from the historian's '{}':  {}", failed, path.string(), error );
		if( days )
			_store->Heard();
	}
	α Swept::Add( uint days, uint bytes, uint failed, sv error )ι->void{
		ul _{ _mutex };
		_days += days;
		_bytes += bytes;
		if( failed && !_failed )
			_error = error;
		_failed += failed;
	}

	α Store::OnSwept( std::function<void()> heard )ι->void{
		ul _{ _sweptMutex };
		_swept = move( heard );
	}
	α Store::Heard()ι->void{
		std::function<void()> heard;
		{
			ul _{ _sweptMutex };
			heard = _swept;
		}
		if( heard )
			heard();
	}

	α Historian::OnSwept( std::function<void()> heard )ι->void{ _store->OnSwept( move(heard) ); }
	α Historian::ScheduleSweep( bool first )ι->void{
		auto& clock = *_store->Time;
		auto sweep = [hold=_sweeping]{
			ul _{ hold->Mutex };
			if( !hold->Self )
				return;
			hold->Self->Sweep();
			hold->Self->_sweeping->Mutex.AssertHeld();//the same mutex, which the analysis can't tell.
			hold->Self->ScheduleSweep( false );
		};
		_sweeping->Timer = first ? clock.Schedule( _store->Config.Delay, move(sweep) ) : clock.Schedule( Chrono::NextDayStart(clock.Now(), *_store->Config.TimeZone), move(sweep) );
	}

	α Historian::Sweep()ι->void{
		let& config = _store->Config;
		if( !Enabled() || !config.Retention )
			return;
		let& root = config.Path;
		let today = Chrono::LocalYMD( _store->Time->Now(), *config.TimeZone );
		let cutoff = Chrono::Before( today, *config.Retention );
		optional<Day> newest;//before today's, which a clock that is ahead makes at once.
		vector<Day> past;
		uint unlisted{};
		string error;
		let skipped = [&]( const std::exception& e ){//said once for them all, and holding none of the others back.
			if( !unlisted++ )
				error = e.what();
		};
		try{
			IO::Records::Walk( root, SRCE_CUR, [&]( Day day ){
				if( !newest && day<today )
					newest = day;
				if( day<cutoff )
					past.push_back( day );
				return false;
			}, [&]( IO::IOException&& e ){
				e.SetLevel( ELogLevel::Debug );
				skipped( e );
			});
		}
		catch( const IO::IOException& ){//the path itself, said as it goes:  the next midnight tries again.
			return;
		}
		let before = std::format( "{:%F}", cutoff );
		if( past.size() && *newest<cutoff ){
			WARN( "Every day under the historian's '{}' before today's is before {}, the newest {}:  the clock may be ahead, so none is removed.", root.string(), before, std::format("{:%F}", *newest) );
			past.clear();
		}
		flat_map<string,vector<Day>> groups;//each group's days, oldest first.
		for( let day : past | std::views::reverse ){
			let dir = root/DayDirectory( day );
			bool empty{ true };
			std::error_code ec;
			for( fs::directory_iterator p{dir, ec}, end; !ec && p!=end; p.increment(ec) ){
				empty = false;
				let file = p->path().filename().string();
				if( let name = GroupOf(file); name ){
					auto& days = groups.try_emplace( string{*name} ).first->second;
					if( days.empty() || days.back()!=day )
						days.push_back( day );
				}
			}
			if( ec && ec!=std::errc::no_such_file_or_directory )
				skipped( std::system_error{ec, dir.string()} );
			else if( empty ){//left by a removal that couldn't take it, a file of it still open say.
				try{
					IO::Records::RemoveDay( root, day, {} );
				}
				catch( const IO::IOException& )
				{}
			}
		}
		if( unlisted )
			ERR( "{} directories of the historian's '{}' could not be listed, so none of their days is removed:  {}", unlisted, root.string(), error );
		if( groups.empty() )
			return;

		auto swept = ms<Swept>( _store );
		vector<std::pair<sp<Group>,vector<Day>>> hosted;
		{
			//A group that isn't hosted has no flush to remove its days between, and none to wait for:  under the lock, so none
			//is made of its name meanwhile.  One being made, or still writing what it buffered, waits for the next sweep.
			ul _{ _mutex };
			std::erase_if( _removed, []( let& group ){ return group->EndIfWritten(); } );
			for( auto&& [name,days] : groups ){
				if( auto p = _groups.find(name); p!=_groups.end() ){
					hosted.emplace_back( p->second, move(days) );
					continue;
				}
				if( _adding.contains(name) || std::ranges::contains(_removed, name, &Group::Name) )
					continue;
				Purged purged;
				for( let day : days ){
					try{
						if( let bytes = RemoveDay(root, name, day); bytes ){
							++purged.Days;
							purged.Bytes += *bytes;
						}
					}
					catch( const IO::IOException& e ){
						e.SetLevel( ELogLevel::Debug );
						if( !purged.Failed++ )
							purged.Error = e.what();
					}
				}
				swept->Add( purged.Days, purged.Bytes, purged.Failed, purged.Error );
			}
		}
		for( auto& [group,days] : hosted )
			group->Purge( move(days), swept );
	}
}