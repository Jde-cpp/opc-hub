#include "Zipped.h"
#include <fstream>
#include <absl/cleanup/cleanup.h>
#include <jde/fwk/io/durable.h>
#include <jde/web/Gzip.h>

#define let const auto

namespace Jde::Opc::Hist{
	using namespace std::chrono;
	using IO::Records::Day;
	using IO::Records::Stamp;
	using Proto::HistoryRecord;

	namespace{
		constexpr uint GzipEnd{ 8 };//a gzip's last bytes:  its CRC-32, then what it inflates to, modulo 4 GiB.
		constexpr uint MinGzip{ 10+GzipEnd };//its header and those.
		constexpr uint MaxZipped{ 1ull<<32 };
		constexpr sv ScratchSuffix{ ".scratch" };
		std::atomic<uint> _inflates, _live, _peak;//Inflated::Counted's.
		Ω damaged( const fs::path& zipped, SL sl, sv why )ι->IO::IOException{
			IO::IOException y{ sl, zipped, ELogLevel::Error, "can't be unzipped, as it {}", string{why} };
			y.Error = IO::EIOError::Damaged;
			return y;
		}
	}

	struct Inflating::State final{
		State( SL sl )ε:Inflater{ sl }{}
		Web::Inflater Inflater;
		uint FileSize{};
		uint Read{};//of the file.
		uint Offset{};//of what it inflates to.
	};
	Inflating::Inflating( sp<IO::OpenFile> zipped, uint window, SL sl )ε:
		_file{ move(zipped) },
		_window{ window },
		_state{ mu<State>(sl) }{
		_state->FileSize = _file->Size( sl );
		if( _state->FileSize<MinGzip )
			throw damaged( _file->Path(), sl, "is too short for a gzip" );
		std::array<unsigned char,4> end;
		if( _file->Read(_state->FileSize-end.size(), (char*)end.data(), end.size(), sl)!=end.size() )
			throw damaged( _file->Path(), sl, "is cut short" );
		_size = end[0] | ( (uint)end[1]<<8 ) | ( (uint)end[2]<<16 ) | ( (uint)end[3]<<24 );
	}
	Inflating::~Inflating()=default;
	α Inflating::Fetch( IO::Records::Window window, SL sl )ε->string{
		auto& state = *_state;
		ASSERT( window.Offset==state.Offset );
		string y;
		while( y.size()<window.Size && !state.Inflater.Ended() ){
			let more = state.Inflater.Take( window.Size-y.size() );
			if( !more )
				throw damaged( _file->Path(), sl, "is damaged" );
			y += *more;
			if( !more->empty() || state.Inflater.Ended() )
				continue;
			string bytes( std::min<uint>(_window, state.FileSize-std::min(state.FileSize, state.Read)), '\0' );
			bytes.resize( bytes.empty() ? 0 : _file->Read(state.Read, bytes.data(), bytes.size(), sl) );
			if( bytes.empty() )
				throw damaged( _file->Path(), sl, "is cut short" );
			state.Read += bytes.size();
			state.Inflater.Feed( move(bytes) );
		}
		state.Offset += y.size();
		return y;
	}
	α Inflating::Ended( SL sl )ε->void{
		let& state = *_state;
		if( !state.Inflater.Ended() )
			throw damaged( _file->Path(), sl, "is cut short" );
		if( state.Read<state.FileSize || state.Inflater.Left() )
			throw damaged( _file->Path(), sl, "goes on past its end" );
		if( state.Offset!=_size )
			throw damaged( _file->Path(), sl, Ƒ("inflates to {} bytes, not the {} its end says", state.Offset, _size) );
	}

	Inflated::Inflated( fs::path root, string name )ι:
		_root{ move(root) },
		_name{ move(name) }
	{}
	α Inflated::Find( Day day, const Stamp& stamped )ι->sp<IO::OpenFile>{
		ul _{ _mutex };
		let p = std::ranges::find_if( _entries, [&]( let& entry ){ return entry.Date==day && entry.Stamped==stamped; } );
		if( p==_entries.end() )
			return nullptr;
		p->Used = _now;
		std::rotate( _entries.begin(), p, p+1 );
		return _entries.front().File;
	}
	α Inflated::Open( Day day, const sp<IO::OpenFile>& zipped, const Stamp& stamped, uint size, SL sl )ε->sp<IO::OpenFile>{
		if( auto y = Find(day, stamped) )
			return y;
		ul inflating{ _inflating };
		if( auto y = Find(day, stamped) )//a read ahead of this one inflated it.
			return y;
		static std::atomic<uint> serial{};//a name of its own, as Windows holds an unlinked one's until it is closed.
		let scratch = _root/Ƒ( "{}.{}{}", _name, ++serial, ScratchSuffix );
		absl::Cleanup unlink = [&]{
			std::error_code ec;
			fs::remove( scratch, ec );
		};
		{
			std::ofstream out{ scratch, std::ios::binary | std::ios::trunc };
			Inflating source{ zipped, IO::Records::WindowBytes, sl };
			if( source.Size()!=size )
				throw damaged( zipped->Path(), sl, "changed since its head was read" );
			for( uint written{};; ){
				let part = source.Fetch( {written, IO::Records::PartBytes}, sl );
				out.write( part.data(), part.size() );
				written += part.size();
				if( part.size()<IO::Records::PartBytes )
					break;
			}
			source.Ended( sl );
			out.close();
			if( !out )
				throw IO::IOException{ sl, scratch, ELogLevel::Error, "could not be written, to unzip '{}'", zipped->Path().string() };
		}
		sp<IO::OpenFile> file{ new IO::OpenFile{scratch, sl}, []( IO::OpenFile* p ){ --_live; delete p; } };
		++_inflates;
		for( auto live = ++_live, peak = _peak.load(); live>peak && !_peak.compare_exchange_weak(peak, live); ){}
		ul _{ _mutex };
		std::erase_if( _entries, [day]( let& entry ){ return entry.Date==day; } );//one of another stamp:  zipped again since.
		_entries.insert( _entries.begin(), Entry{day, stamped, file, _now} );
		if( _entries.size()>Kept )
			_entries.pop_back();
		return file;
	}
	α Inflated::Forget( Day day )ι->void{
		ul _{ _mutex };
		std::erase_if( _entries, [day]( let& entry ){ return entry.Date==day; } );
	}
	α Inflated::Expire( TimePoint now, Duration idle )ι->void{
		ul _{ _mutex };
		std::erase_if( _entries, [&]( let& entry ){ return entry.Used>now || now-entry.Used>=idle; } );
		_now = now;
	}
	α Inflated::Held()Ι->uint{
		ul _{ _mutex };
		return _entries.size();
	}
	α Inflated::Counted()ι->Tally{ return { _inflates.exchange(0), _peak.exchange(_live) }; }

	struct Zip::State final{
		State( sp<IO::OpenFile> file, Stamp stamped, SL sl )ε:
			File{ move(file) },
			Stamped{ stamped },
			Reader{ Run{.Offset=0, .End=stamped.Size, .Chain=0, .First=std::numeric_limits<Ticks>::min(), .Last=std::numeric_limits<Ticks>::max()}, IO::Records::WindowBytes },
			Deflater{ sl }
		{}
		sp<IO::OpenFile> File;
		const Stamp Stamped;//as it began:  Place leaves a file changed since.
		Hist::Reader Reader;//so what is zipped is what reads through.
		Web::Deflater Deflater;
		string Part;
		uint Bytes{};//the temp file's.
		bool Started{}, Last{};
	};
	Zip::Zip( Day day, fs::path path, up<State> state )ι:
		Date{ day },
		Path{ move(path) },
		Zipped{ ZippedPath(Path) },
		Temp{ fs::path{Zipped}.concat(".tmp") },
		_state{ move(state) }
	{}
	Zip::Zip( Zip&& )ι=default;
	α Zip::operator=( Zip&& )ι->Zip& =default;
	Zip::~Zip()=default;
	α Zip::Begin( Day day, fs::path path, Day before, const time_zone& tz, SL sl )ε->optional<Zip>{
		sp<IO::OpenFile> file;
		try{
			file = ms<IO::OpenFile>( path, sl );
		}
		catch( IO::IOException& e ){
			if( e.Error!=IO::EIOError::NotFound )
				throw;
			e.SetLevel( ELogLevel::Debug );//zipped already, or purged.
			return nullopt;
		}
		let stamped = IO::Records::StampOf( path );
		if( !stamped || stamped->Size>=MaxZipped )
			return nullopt;
		if( std::max(day, Chrono::LocalYMD(Chrono::ToClock<Clock, fs::file_time_type::clock>(stamped->Written), tz))>=before )
			return nullopt;
		if( let start = IO::Records::Head(file, StartField, sl); !start || !start->generation() )
			return nullopt;
		return Zip{ day, move(path), mu<State>(move(file), *stamped, sl) };
	}
	α Zip::File()Ι->const sp<IO::OpenFile>&{ return _state->File; }
	α Zip::Wants()Ι->optional<IO::Records::Window>{ return _state->Last ? nullopt : _state->Reader.Wants(); }
	α Zip::Last()Ι->bool{ return _state->Last; }
	α Zip::Stale()Ι->bool{ return IO::Records::StampOf(Path)!=_state->Stamped; }
	α Zip::Feed( string&& bytes, SL sl )ε->string{
		auto& state = *_state;
		state.Part += state.Deflater.Add( bytes, false );
		state.Reader.Feed( move(bytes) );
		HistoryRecord r;
		auto next = state.Reader.Next( r );
		while( next==ENext::Record )
			next = state.Reader.Next( r );
		if( next==ENext::End ){
			if( let stop = *state.Reader.Stop(); stop!=EStop::End )
				throw IO::IOException{ sl, Path, ELogLevel::Debug, "reads {} at byte {}, so it can't be read through", ToString(stop), state.Reader.Offset() };
			state.Part += state.Deflater.Add( {}, true );
			state.Last = true;
		}
		return state.Last || state.Part.size()>=IO::Records::PartBytes ? std::exchange( state.Part, {} ) : string{};
	}
	α Zip::Write( string&& part, SL sl )ι->IO::WriteAwait{
		auto& state = *_state;
		let first = !std::exchange( state.Started, true );
		state.Bytes += part.size();
		return IO::WriteAwait{ Temp, move(part), IO::WriteOptions{.Create=first, .Mode=first ? IO::EWriteMode::Truncate : IO::EWriteMode::Append, .Sync=state.Last}, sl };
	}
	α Zip::Place( const fs::path& root, SL sl )ε->uint{
		auto& state = *_state;
		if( IO::Records::StampOf(Path)!=state.Stamped )
			throw IO::IOException{ sl, Path, ELogLevel::Debug, "changed while it was zipped" };
		std::error_code ec;
		if( fs::last_write_time(Temp, state.Stamped.Written, ec); ec )
			throw IO::Failed( Temp, ec, sl );
		let size = fs::file_size( Temp, ec );
		if( ec )
			throw IO::Failed( Temp, ec, sl );
		IO::Replace( Temp, Zipped, sl );
		IO::SyncDirs( root, IO::Records::DayDirectory(Date), sl );//the rename, before the removal that counts on it.
		state.File.reset();
		if( fs::remove(Path, ec); ec )//the plain one is true meanwhile, and the next sweep zips it again.
			throw IO::Failed( Path, ec, sl );
		return state.Stamped.Size>size ? state.Stamped.Size-size : 0;
	}
	α Zip::Abandon()ι->void{ IO::RemoveTemp( Temp ); }
}
namespace Jde::Opc{
	α Hist::ZippedPath( const fs::path& file )ι->fs::path{ return fs::path{ file }.concat( ".gz" ); }
	α Hist::WrittenOn( const fs::path& file, const time_zone& tz )ι->optional<Day>{
		std::error_code ec;
		let written = fs::last_write_time( file, ec );
		return ec ? nullopt : optional<Day>{ Chrono::LocalYMD(Chrono::ToClock<Clock, fs::file_time_type::clock>(written), tz) };
	}
	α Hist::RemoveScratch( const fs::path& root )ι->void{
		std::error_code ec;
		for( fs::directory_iterator p{root, ec}, end; !ec && p!=end; p.increment(ec) ){
			if( p->path().filename().string().ends_with(ScratchSuffix) )
				IO::RemoveTemp( p->path() );
		}
	}
	α Hist::ZipDay( const fs::path& root, sv name, Day day, Day before, const time_zone& tz, SL sl )ε->optional<uint>{
		auto zip = Zip::Begin( day, root/IO::Records::DayDirectory(day)/( string{name}+".binpb" ), before, tz, sl );
		if( !zip )
			return nullopt;
		try{
			{
				std::ofstream out{ zip->Temp, std::ios::binary | std::ios::trunc };
				while( let window = zip->Wants() ){
					let part = zip->Feed( IO::Records::FetchNow(zip->File(), *window, sl), sl );
					out.write( part.data(), part.size() );
				}
				out.close();
				if( !out )
					throw IO::IOException{ sl, zip->Temp, ELogLevel::Debug, "could not be written" };
			}
			IO::SyncFile( zip->Temp, sl );
			return zip->Place( root, sl );
		}
		catch( ... ){
			zip->Abandon();
			throw;
		}
	}
}