#include <jde/historian/Historian.h>
#include <jde/fwk/process/execution.h>
#include "Store.h"

#define let const auto

namespace Jde::Opc::Hist{
	Ω utc( SL sl )ε->const std::chrono::time_zone&{ return Chrono::ToTimeZone( "UTC", "hist.timeZone, UTC where left out,", sl ); }

	//A key that is there has to parse:  a silent default would leave the operator believing the config was applied.
	Ω find( const jobject& hist, sv key )ι->const jvalue*{
		let p = hist.if_contains( key );
		return p && !p->is_null() ? p : nullptr;
	}
	Ω asString( const jvalue& v, sv key, SL sl )ε->string{
		THROW_IFSL( !v.is_string(), "hist.{} must be a string, not {}.", key, serialize(v) );
		return string{ v.get_string() };
	}
	Ω positive( const jvalue& v, sv key, SL sl )ε->uint{
		let n = v.try_to_number<uint>();
		THROW_IFSL( !n || !*n, "hist.{} must be a positive integer, not {}.", key, serialize(v) );
		return *n;
	}
	//An age, as the log's archive writes one:  whole years, months, weeks and days, P2D or more.
	Ω age( const jvalue& v, sv key, SL sl )ε->Chrono::Period{
		let iso = asString( v, key, sl );
		try{
			return Chrono::ToAge( iso, sl );
		}
		catch( Exception& e ){
			e.SetLevel( ELogLevel::Debug );//said by the one thrown.
			THROWSL( "hist.{} is not an age:  {}", key, e.what() );
		}
	}
	//No fallback for a zone that isn't found:  fixing the name later would move every day's boundary under existing files.
	Ω timeZone( const jobject& hist, SL sl )ε->const std::chrono::time_zone&{
		let p = find( hist, "timeZone" );
		return p ? Chrono::ToTimeZone( asString(*p, "timeZone", sl), "hist.timeZone", sl ) : utc( sl );
	}

	//Against the current directory, once, so the lock, the directories, the scans and every write resolve it the same way.
	Ω absolute( const fs::path& path, SL sl )ε->fs::path{
		THROW_IFSL( path.empty(), "hist.path is empty." );
		std::error_code ec;
		auto y = fs::absolute( path, ec );
		THROW_IFSL( ec, "hist.path '{}' can't be made absolute:  {}", path.string(), ec.message() );
		return y;
	}

	Settings::Settings( fs::path path, SL sl )ε:
		Path{ absolute(path, sl) },
		TimeZone{ &utc(sl) }
	{}
	Settings::Settings( const jobject& hist, fs::path defaultPath, SL sl )ε:
		Path{ move(defaultPath) },
		TimeZone{ &timeZone(hist, sl) }{
		if( let p = find(hist, "path"); p )
			Path = asString( *p, "path", sl );
		if( let p = find(hist, "delay"); p ){
			let iso = asString( *p, "delay", sl );
			let delay = Chrono::TryToDuration( string{iso}, ELogLevel::Debug, sl );
			THROW_IFSL( !delay, "hist.delay '{}' is not an ISO 8601 duration.", iso );
			Delay = *delay;
		}
		if( let p = find(hist, "maxBuffer"); p )
			MaxBuffer = std::max( positive(*p, "maxBuffer", sl), MinBuffer );//as ProtoLog clamps its own.
		if( let p = find(hist, "readLimit"); p )
			ReadLimit = positive( *p, "readLimit", sl );
		if( let p = find(hist, "scanLimit"); p )
			ScanLimit = positive( *p, "scanLimit", sl );
		if( let p = find(hist, "retention"); p )
			Retention = age( *p, "retention", sl );
		if( let p = find(hist, "zip"); p )
			Zip = age( *p, "zip", sl );
		Path = absolute( Path, sl );
		THROW_IFSL( Delay<=Duration::zero(), "hist.delay must be positive, not {}.", Chrono::ToString(Delay) );
	}

	Historian::Historian( Settings settings, sp<IClock> clock, bool figuresToCome )ι:
		_store{ ms<Store>(move(settings), move(clock)) }{
		{
			ul _{ _sweeping->Mutex };
			_sweeping->FiguresToCome = figuresToCome;
		}
		if( Enabled() && (_store->Config.Retention || _store->Config.Zip) )
			Arm( true );
	}
	Historian::~Historian(){
		IClock::TimerId sweep;
		_sweeping->Ending = true;
		{
			ul _{ _sweeping->Mutex };
			_sweeping->Self = nullptr;
			sweep = std::exchange( _sweeping->Timer, 0 );
		}
		if( sweep )
			_store->Time->Cancel( sweep );
		vector<sp<Group>> groups;
		{
			ul _{ _mutex };
			groups = _removed;
			for( let& [_,group] : _groups )
				groups.push_back( group );
		}
		if( Execution::OnThread() )
			WARNT( ELogTags::IO, "The historian is ending on an executor thread, which its groups' last flushes may need:  with one, they don't write before hist's stop limit." );
		for( let& group : groups )
			group->Stopping();
		let deadline = std::chrono::steady_clock::now()+_store->Config.StopLimit;
		for( let& group : groups )
			group->Stopped( deadline );
		_store->Lock.reset();
	}
	α Historian::Enabled()Ι->bool{ return _store->Disabled.empty(); }
	α Historian::Config()Ι->const Settings&{ return _store->Config; }
	α Historian::Time()Ι->IClock&{ return *_store->Time; }
	α Historian::Buffered()Ι->uint{ return _store->Buffered(); }

	//A group's name is the stem of its files, so it has to be one in any file system.
	Ω fileStem( sv name )ι->bool{
		return !name.empty() && std::ranges::all_of( name, []( char c ){ return std::isalnum((unsigned char)c) || c=='-' || c=='_'; } );
	}
	α Historian::AddGroup( GroupConfig config, vector<Member> members, SL sl )ε->sp<Group>{
		THROW_IFSL( !Enabled(), "The historian is disabled:  {}.", _store->Disabled );
		THROW_IFSL( !fileStem(config.Name), "'{}' cannot name a group's files.", config.Name );
		let name = config.Name;
		{
			ul _{ _mutex };
			THROW_IFSL( _groups.contains(name) || _adding.contains(name), "Group '{}' already exists.", name );
			//One still writing what it buffered holds the files a new group of its name would write.
			std::erase_if( _removed, []( let& group ){ return group->EndIfWritten(); } );
			THROW_IFSL( std::ranges::contains(_removed, name, &Group::Name), "Group '{}' was removed, and what it buffered is not yet written.", name );
			_adding.emplace( name );
		}
		//Its files' first-open scans, outside the lock, which FindGroup and RemoveGroup take:  the name is held meanwhile.
		sp<Group> group;
		try{
			group = ms<Group>( move(config), _store, move(members), sl );
		}
		catch( const runtime_error& r ){
			ul _{ _mutex };
			_adding.erase( name );
			throw;
		}
		ul _{ _mutex };
		_adding.erase( name );
		_groups.emplace( name, group );
		group->Start();
		return group;
	}
	α Historian::RemoveGroup( sv name, optional<Writer> by, SL sl )ε->void{
		sp<Group> group;
		{
			ul _{ _mutex };
			auto p = _groups.find( name );
			THROW_IFSL( p==_groups.end(), "Group '{}' does not exist.", name );
			group = move( p->second );
			_groups.erase( p );
			std::erase_if( _removed, []( let& removed ){ return removed->EndIfWritten(); } );
			_removed.push_back( group );
		}
		group->Close( move(by) );
	}
	α Historian::FindGroup( sv name )Ι->sp<Group>{
		ul _{ _mutex };
		auto p = _groups.find( name );
		return p==_groups.end() ? nullptr : p->second;
	}
}