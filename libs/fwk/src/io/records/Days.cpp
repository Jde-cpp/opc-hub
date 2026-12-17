#include <jde/fwk/io/records/Days.h>
#include <charconv>
#include <jde/fwk/io/durable.h>

#define let const auto
namespace Jde::IO{
	using namespace std::chrono;
	//dir's subdirectories named as DayDirectory names them, a number from min to max with no padding, largest first:  so
	//the path the walk rebuilds from one is the directory's, and the number fits chrono's year, month or day.  listed:  its
	//own parent's list named dir, so one that isn't there now was removed since, and has none.
	Ω numbered( const fs::path& dir, unsigned min, unsigned max, bool listed, SL sl )ε->vector<unsigned>{
		vector<unsigned> y;
		std::error_code ec;
		for( fs::directory_iterator p{dir, ec}, end; !ec && p!=end; p.increment(ec) ){
			let name = p->path().filename().string();
			unsigned n{};
			let [last, error] = std::from_chars( name.data(), name.data()+name.size(), n );
			if( error==std::errc{} && last==name.data()+name.size() && n>=min && n<=max && std::to_string(n)==name && p->is_directory(ec) )
				y.push_back( n );
		}
		if( ec && !(listed && ec==std::errc::no_such_file_or_directory) )
			throw Failed( dir, ec, sl );
		std::ranges::sort( y, std::greater{} );
		return y;
	}
	α Records::DayDirectory( Day day )ι->fs::path{
		return fs::path{ std::to_string((int)day.year()) }/std::to_string( (unsigned)day.month() )/std::to_string( (unsigned)day.day() );
	}
	α Records::Walk( const fs::path& root, SL sl, const std::function<bool( Day )>& visit, const std::function<void( IOException&& )>& unlisted )ε->void{
		let below = [&]( const fs::path& dir, unsigned max )ε->vector<unsigned>{
			try{
				return numbered( dir, 1, max, true, sl );
			}
			catch( IOException& e ){
				if( !unlisted )
					throw;
				unlisted( move(e) );
			}
			return {};
		};
		for( let y : numbered(root, 1601, 9999, false, sl) ){//UA's range of dates.
			let yearDir = root/std::to_string( y );
			for( let m : below(yearDir, 12) ){
				for( let d : below(yearDir/std::to_string(m), 31) ){
					const Day day{ year{(int)y}, month{m}, std::chrono::day{d} };
					if( day.ok() && visit(day) )
						return;
				}
			}
		}
	}
	α Records::Days( const fs::path& root, sv fileName, SL sl )ε->vector<Day>{
		return Days( root, std::span{&fileName, 1}, sl );
	}
	α Records::Days( const fs::path& root, std::span<const sv> fileNames, SL sl )ε->vector<Day>{
		vector<Day> y;
		Walk( root, sl, [&]( Day day ){
			let dir = root/DayDirectory( day );
			if( std::ranges::any_of(fileNames, [&]( sv name ){ std::error_code ec; return fs::exists(dir/name, ec) || ec; }) )//one it can't tell of fails the read that opens it.
				y.push_back( day );
			return false;
		});
		std::ranges::reverse( y );
		return y;
	}
	α Records::RemoveDay( const fs::path& root, Day day, std::span<const sv> fileNames, SL sl )ε->optional<uint>{
		optional<uint> y;
		auto dir = root/DayDirectory( day );
		std::error_code ec;
		for( let name : fileNames ){
			let path = dir/name;
			let type = fs::symlink_status( path, ec ).type();
			if( type!=fs::file_type::regular && type!=fs::file_type::none )//none:  it can't tell, and ec says why.
				continue;
			let size = ec ? 0 : fs::file_size( path, ec );
			if( !ec && fs::remove(path, ec) )
				y = y.value_or( 0 )+size;
			if( ec && ec!=std::errc::no_such_file_or_directory )
				throw Failed( path, ec, sl );
		}
		for( uint i=0; i<3 && fs::is_empty(dir, ec) && !ec && fs::remove(dir, ec); ++i )
			dir = dir.parent_path();
		return y;
	}
}