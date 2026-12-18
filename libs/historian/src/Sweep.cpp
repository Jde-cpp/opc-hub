#include <jde/historian/Historian.h>
#include <jde/fwk/exceptions/IOException.h>
#include "Store.h"
#include "io/DayFiles.h"

#define let const auto

namespace Jde::Opc::Hist{
	constexpr ELogTags _tags{ ELogTags::IO };

	Swept::~Swept(){
		Count removed, zipped;
		{
			ul _{ _mutex };
			removed = move( _removed );
			zipped = move( _zipped );
		}
		let& path = _store->Config.Path;
		if( removed.Days )
			INFO( "Retention removed {} days of groups' files from the historian's '{}':  {} bytes.", removed.Days, path.string(), removed.Bytes );
		if( removed.Failed )
			ERR( "Retention could not remove {} days of groups' files from the historian's '{}':  {}", removed.Failed, path.string(), removed.Error );
		if( zipped.Days )
			INFO( "Zip gzipped {} days of groups' archives in the historian's '{}':  {} bytes saved.", zipped.Days, path.string(), zipped.Bytes );
		if( zipped.Failed )
			ERR( "Zip could not gzip {} days of groups' archives in the historian's '{}', which stay plain:  {}", zipped.Failed, path.string(), zipped.Error );
		if( removed.Days )
			_store->Heard();
	}
	α Swept::Count::Add( uint days, uint bytes, uint failed, sv error )ι->void{
		Days += days;
		Bytes += bytes;
		if( failed && !Failed )
			Error = error;
		Failed += failed;
	}
	α Swept::Add( uint days, uint bytes, uint failed, sv error )ι->void{
		ul _{ _mutex };
		_removed.Add( days, bytes, failed, error );
	}
	α Swept::Zipped( uint days, uint bytes, uint failed, sv error )ι->void{
		ul _{ _mutex };
		_zipped.Add( days, bytes, failed, error );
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
	α Historian::Retain( sv stem, optional<Chrono::Period> age )ι->void{
		{
			ul _{ _mutex };
			if( age )
				_ages.insert_or_assign( string{stem}, *age );
			else if( auto p = _ages.find(stem); p!=_ages.end() )
				_ages.erase( p );
		}
		if( age && Enabled() )
			Arm( false );
	}
	α Historian::Retain( flat_map<string,Chrono::Period,std::less<>> figures )ι->void{
		bool any;
		{
			ul _{ _mutex };
			for( let& [stem,age] : figures )
				_ages.insert_or_assign( stem, age );
			any = !_ages.empty();
		}
		{
			ul _{ _sweeping->Mutex };
			_sweeping->FiguresToCome = false;
		}
		if( Enabled() && (any || _store->Config.Retention || _store->Config.Zip) )
			Arm( true );
	}
	α Historian::Retained( sv stem )Ι->optional<Chrono::Period>{
		ul _{ _mutex };
		let p = _ages.find( stem );
		return p==_ages.end() ? nullopt : optional<Chrono::Period>{ p->second };
	}
	α Historian::Arm( bool first )ι->void{
		ul _{ _sweeping->Mutex };
		if( _sweeping->Self || _sweeping->FiguresToCome || _sweeping->Ending )
			return;
		_sweeping->Self = this;
		ScheduleSweep( first );
	}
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
		//An interval, not a time:  a clock that was ahead at a sweep and is set back after sweeps again within a day, where a
		//timer for the wrong clock's midnight would wait out the difference.
		let now = clock.Now();
		_sweeping->Timer = clock.Schedule( first ? _store->Config.Delay : Chrono::NextDayStart(now, *_store->Config.TimeZone)-now, move(sweep) );
	}

	α Historian::Sweep()ι->void{
		let& config = _store->Config;
		if( !Enabled() )
			return;
		flat_map<string,Chrono::Period,std::less<>> ages;
		{
			ul _{ _mutex };
			ages = _ages;
		}
		if( ages.empty() && !config.Retention && !config.Zip )
			return;
		let& root = config.Path;
		let today = Chrono::LocalYMD( _store->Time->Now(), *config.TimeZone );
		let zipBefore = config.Zip ? optional<Day>{ Chrono::Before(today, *config.Zip) } : nullopt;
		//Each group's cutoff, its own figure's, else the settings':  a group with neither keeps every day.
		let fallback = config.Retention ? optional<Day>{ Chrono::Before(today, *config.Retention) } : nullopt;
		flat_map<string,Day,std::less<>> own;
		flat_set<Day> cutoffs;
		if( fallback )
			cutoffs.insert( *fallback );
		for( let& [stem,age] : ages )
			cutoffs.insert( own.emplace(stem, Chrono::Before(today, age)).first->second );
		//The shortest age's, or zip's where that is later:  a day before it may lose a group's files, or have one's zipped.
		let latest = std::max( cutoffs.empty() ? optional<Day>{} : optional<Day>{ *cutoffs.rbegin() }, zipBefore );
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
				if( day<*latest )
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
		//The guard, a cutoff at a time:  the groups of an age the newest day is past keep their days, and the others' go.
		optional<Day> reach;//the latest cutoff it lets through.
		for( let cutoff : cutoffs ){
			if( !newest || cutoff<=*newest )
				reach = cutoff;
			else
				WARN( "Every day under the historian's '{}' before today's is before {}, the newest {}:  the clock may be ahead, so no group whose age ends there loses a day.", root.string(), std::format("{:%F}", cutoff), std::format("{:%F}", *newest) );
		}
		//A zip loses nothing, so the guard holds none of its days.
		std::erase_if( past, [&]( Day day ){ return ( !reach || day>=*reach ) && ( !zipBefore || day>=*zipBefore ); } );
		let cutoffOf = [&]( sv name )->optional<Day>{
			let p = own.find( name );
			return p==own.end() ? fallback : optional<Day>{ p->second };
		};
		flat_map<string,vector<Day>> groups;//each group's days to remove, oldest first.
		flat_map<string,vector<Day>> zips;//each group's plain days to zip, which it keeps, oldest first.
		let add = []( flat_map<string,vector<Day>>& to, sv name, Day day ){
			auto& days = to.try_emplace( string{name} ).first->second;
			if( days.empty() || days.back()!=day )
				days.push_back( day );
		};
		for( let day : past | std::views::reverse ){
			let dir = root/DayDirectory( day );
			bool empty{ true };
			std::error_code ec;
			for( fs::directory_iterator p{dir, ec}, end; !ec && p!=end; p.increment(ec) ){
				empty = false;
				let file = p->path().filename().string();
				let name = GroupOf( file );
				if( !name )
					continue;
				if( let cutoff = cutoffOf(*name); cutoff && reach && day<*cutoff && *cutoff<=*reach )
					add( groups, *name, day );//else its figure keeps the day, or the guard holds its age.
				//Its value file, plain, last written before the age:  one a late record rewrote since waits out the age again.
				else if( zipBefore && day<*zipBefore && file.size()==name->size()+6 && WrittenOn(p->path(), *config.TimeZone).value_or(today)<*zipBefore )
					add( zips, *name, day );
			}
			if( ec && ec!=std::errc::no_such_file_or_directory )
				skipped( std::system_error{ec, dir.string()} );
			else if( empty && reach && day<*reach ){//left by a removal that couldn't take it, a file of it still open say.
				try{
					IO::Records::RemoveDay( root, day, {} );
				}
				catch( const IO::IOException& )
				{}
			}
		}
		if( unlisted )
			ERR( "{} directories of the historian's '{}' could not be listed, so none of their days is removed:  {}", unlisted, root.string(), error );
		if( groups.empty() && zips.empty() )
			return;

		auto swept = ms<Swept>( _store );
		for( auto&& [name,days] : groups ){
			Purged purged;
			sp<Group> hosted;
			auto day = days.begin();
			//A group that isn't hosted has no flush to remove its days between:  here, a day a hold of the lock, so none is made
			//of its name meanwhile, and AddGroup and RemoveGroup wait for no more than a day.
			for( ; day!=days.end() && !_sweeping->Ending; ++day ){
				ul _{ _mutex };
				if( auto p = _groups.find(name); p!=_groups.end() ){//its flush takes them, from this day on.
					hosted = p->second;
					break;
				}
				std::erase_if( _removed, []( let& group ){ return group->EndIfWritten(); } );
				if( _adding.contains(name) || std::ranges::contains(_removed, name, &Group::Name) )
					break;//being made, or still writing what it buffered:  the next sweep takes them.
				try{
					if( let bytes = RemoveDay(root, name, *day); bytes ){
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
			if( hosted )
				hosted->Purge( {day, days.end()}, swept );
		}
		//After the removals, which free the space a zip's temp file takes.  A group that isn't hosted is zipped here, as it is
		//purged:  a day a hold of the lock.
		for( auto&& [name,days] : zips ){
			Purged zipped;
			sp<Group> hosted;
			auto day = days.begin();
			for( ; day!=days.end() && !_sweeping->Ending; ++day ){
				ul _{ _mutex };
				if( auto p = _groups.find(name); p!=_groups.end() ){//its flushes zip them, from this day on.
					hosted = p->second;
					break;
				}
				std::erase_if( _removed, []( let& group ){ return group->EndIfWritten(); } );
				if( _adding.contains(name) || std::ranges::contains(_removed, name, &Group::Name) )
					break;
				try{
					if( let saved = ZipDay(root, name, *day, *zipBefore, *config.TimeZone, SRCE_CUR); saved ){
						++zipped.Days;
						zipped.Bytes += *saved;
					}
				}
				catch( const Exception& e ){
					e.SetLevel( ELogLevel::Debug );
					if( !zipped.Failed++ )
						zipped.Error = e.what();
				}
			}
			swept->Zipped( zipped.Days, zipped.Bytes, zipped.Failed, zipped.Error );
			if( hosted )
				hosted->Zip( {day, days.end()}, *zipBefore, swept );
		}
	}
}