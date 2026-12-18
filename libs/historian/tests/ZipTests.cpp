//hist.zip (#727):  the sweep gzips each day's archive past the age, last written before it too - a hosted group's in its
//next flushes, a group's that isn't hosted at once - as <name>.binpb.gz, the archive's own bytes.  A read inflates a zipped
//day it opens, a late record's rewrite leaves the day plain, and retention removes a zipped day as it does a plain one.
#include <jde/fwk/co/BlockAwait.h>
#include <jde/tests/Capture.h>
#include <jde/web/Gzip.h>
#include "reads.h"

#define let const auto

namespace Jde::Opc::Hist::Tests{
	using namespace std::chrono;
	constexpr Day March12{ 2026y/March/12 };

	//A time on the test's clock as a file's last write, which the files here, written now, are long past.
	Ω written( TimePoint t )ι->fs::file_time_type{
		return fs::file_time_type::clock::now()-duration_cast<fs::file_time_type::duration>( Clock::now()-t );
	}
	Ω gzip( sv bytes )ε->string{
		Web::Deflater deflater;
		return deflater.Add( bytes, true );
	}

	struct Zips : GatewayFiles{
		//The gateway starting on hist.zip, two days unless a test gives another.
		α Start( Chrono::Period zip={.Days=days{2}}, optional<Chrono::Period> retention={} )ε->void{
			auto config = Config( Delay );
			config.Zip = zip;
			config.Retention = retention;
			Restart( move(config) );
		}
		//The clock at two minutes into day, past its midnight's sweep and the rewrite of the day before, and a value there.
		α Fill( Group& group, NodeIndex node, Day day, double v )ε->void{
			Time->AdvanceTo( sys_days{day}+2min );
			Settle( group );
			DataChange( group, node, v, Time->Now() );
			EXPECT_TRUE( Flush(group) );
		}
		//Each day's archive as its midnight's rewrite left it, by the test's clock:  written two minutes into the day after.
		α Age( const Group& group, std::initializer_list<Day> archived )ε->void{
			for( let day : archived )
				fs::last_write_time( File(group, day), written(sys_days{day}+days{1}+2min) );
		}
		α Sweep( Group& group )ε->void{
			Library->Sweep();
			Settle( group );
		}
		α Zipped( const Group& group, Day day )Ι->fs::path{ return ZippedPath( File(group, day) ); }
		α Mods( const Group& group, Day day )Ι->fs::path{ return Path()/DayDirectory( day )/( group.Name()+".mods.binpb" ); }
		α Dir( Day day )Ι->fs::path{ return Path()/DayDirectory( day ); }
		α All( Group& group, NodeIndex node )ε->vector<double>{ return doubles( readAll(group, {.Nodes={node}, .Start=ticks(T0-1h), .End=ticks(Time->Now()+1h)}) ); }
		const TimePoint T0{ Time->Now() };
	};

	TEST( ZipNames, GroupOf ){
		EXPECT_EQ( GroupOf("server.binpb.gz"), "server" );
		EXPECT_EQ( GroupOf("0a1b-2c_3.binpb.gz.tmp"), "0a1b-2c_3" );
		for( sv other : {"server.mods.binpb.gz", "server.gz", ".binpb.gz", "server.binpb.gz.bak", "server.7.scratch"} )
			EXPECT_FALSE( GroupOf(other) ) << other;
	}

	//Without the key a sweep zips nothing, however old the archives.
	TEST_F( Zips, NoneZipsNoDay ){
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10, March11} )
			Fill( *group, speed, day, 8 );
		Age( *group, {March7, March8, March9, March10} );
		Sweep( *group );
		for( let day : {March7, March8, March9, March10} ){
			EXPECT_TRUE( fs::exists(File(*group, day)) ) << day;
			EXPECT_FALSE( fs::exists(Zipped(*group, day)) ) << day;
		}
	}

	//An archive is zipped at the midnight that puts its day, and its last write, before today less the age:  its bytes,
	//gzipped whole, under the archive's last-write time, with the plain file gone.  It was written the morning after its
	//day, so the 9th's, written on the 10th, stays plain on the 12th, as do the days inside the age and today's live file.
	//A read sees every day as it did.
	TEST_F( Zips, PastDaysAreZipped ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10} )
			Fill( *group, speed, day, (unsigned)day.day() );
		Age( *group, {March7, March8, March9} );
		let archive = contents( File(*group, March7) );
		let stamped = fs::last_write_time( File(*group, March7) );
		ASSERT_FALSE( fs::exists(Zipped(*group, March7)) );//written, by the files' own clock, after every midnight so far.

		Fill( *group, speed, March11, 11 );//P2D on the 11th zips what is before the 9th:  the 7th's, written on the 8th.
		EXPECT_TRUE( fs::exists(Zipped(*group, March7)) );
		EXPECT_TRUE( fs::exists(File(*group, March8)) );
		Age( *group, {March10} );
		Fill( *group, speed, March12, 12 );
		for( let day : {March7, March8} ){
			EXPECT_FALSE( fs::exists(File(*group, day)) ) << day;
			EXPECT_TRUE( fs::exists(Zipped(*group, day)) ) << day;
			EXPECT_FALSE( fs::exists(fs::path{Zipped(*group, day)}.concat(".tmp")) ) << day;
		}
		for( let day : {March9, March10, March11, March12} ){
			EXPECT_TRUE( fs::exists(File(*group, day)) ) << day;
			EXPECT_FALSE( fs::exists(Zipped(*group, day)) ) << day;
		}
		EXPECT_EQ( Web::Gunzip(contents(Zipped(*group, March7))), archive );
		EXPECT_EQ( fs::last_write_time(Zipped(*group, March7)), stamped );
		EXPECT_EQ( All(*group, speed), (vector<double>{7, 8, 9, 10, 11, 12}) );
		EXPECT_EQ( group->Earliest(), TimePoint{sys_days{March7}} );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(Time->Now()), .End=ticks(T0-1h)})), (vector<double>{12, 11, 10, 9, 8, 7}) );
	}

	//Several days past the age at once, as when the key is first set, go a day a flush, and all by the time the group settles.
	TEST_F( Zips, ManyDaysAtOnce ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10, March11, March12} )
			Fill( *group, speed, day, (unsigned)day.day() );
		Age( *group, {March7, March8} );
		for( let day : {March9, March10} )
			fs::last_write_time( File(*group, day), written(sys_days{March9}) );
		Sweep( *group );
		for( let day : {March7, March8, March9} )
			EXPECT_TRUE( fs::exists(Zipped(*group, day)) && !fs::exists(File(*group, day)) ) << day;
		EXPECT_TRUE( fs::exists(File(*group, March10)) );//its day is in the age, whenever it was written.
		EXPECT_EQ( All(*group, speed), (vector<double>{7, 8, 9, 10, 11, 12}) );
	}

	//The bytes inside are the archive's, so a page that stopped in the day before it was zipped resumes at its byte after.
	TEST_F( Zips, AContinuationHolds ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		for( uint i=1; i<=5; ++i )
			DataChange( *group, speed, i, T0+seconds{i} );
		EXPECT_TRUE( Flush(*group) );
		Fill( *group, speed, March8, 8 );
		ReadRequest r{ .Nodes={speed}, .Start=ticks(T0), .End=ticks(T0+1min), .Limit=2 };
		let first = group->Read( r );
		EXPECT_EQ( doubles(first.Values), (vector<double>{1, 2}) );
		let left = continuation( first );
		EXPECT_EQ( left.generation(), 1 );
		EXPECT_GT( left.offset(), 0 );

		for( let day : {March9, March10, March11} )
			Fill( *group, speed, day, 9 );
		Age( *group, {March7} );
		Sweep( *group );
		ASSERT_TRUE( fs::exists(Zipped(*group, March7)) );
		r.Continuation = first.Continuation;
		let second = group->Read( r );
		EXPECT_EQ( doubles(second.Values), (vector<double>{3, 4}) );
		let next = continuation( second );
		EXPECT_EQ( next.generation(), 1 );
		EXPECT_GT( next.offset(), left.offset() );
		r.Continuation = second.Continuation;
		let rest = group->Read( r );
		EXPECT_EQ( doubles(rest.Values), (vector<double>{5}) );
		EXPECT_TRUE( rest.Continuation.empty() );
	}

	//A late record for a zipped day is merged into its archive, which is then the day's plain file, a generation on, and the
	//.gz goes.  Written today, it stays plain at the next sweep, and is zipped again once that write is past the age.
	TEST_F( Zips, ALateRecordUnzips ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10, March11} )
			Fill( *group, speed, day, 8 );
		Age( *group, {March7} );
		Sweep( *group );
		ASSERT_TRUE( fs::exists(Zipped(*group, March7)) );
		ASSERT_FALSE( fs::exists(File(*group, March7)) );

		DataChange( *group, speed, 7.5, T0+1s );
		EXPECT_TRUE( Flush(*group) );
		ASSERT_TRUE( fs::exists(File(*group, March7)) );
		EXPECT_FALSE( fs::exists(Zipped(*group, March7)) );
		EXPECT_EQ( generation(File(*group, March7)), 2 );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(T0+1h)})), (vector<double>{7, 7.5}) );

		Sweep( *group );
		EXPECT_TRUE( fs::exists(File(*group, March7)) );
		EXPECT_FALSE( fs::exists(Zipped(*group, March7)) );

		Age( *group, {March7} );
		Sweep( *group );
		EXPECT_FALSE( fs::exists(File(*group, March7)) );
		EXPECT_TRUE( fs::exists(Zipped(*group, March7)) );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(T0+1h)})), (vector<double>{7, 7.5}) );
	}

	//An edit's records go to the day's modifications file, which is never zipped, so the day stays zipped and a read applies
	//them to it.  The day after, whose start value the edit changes, is rewritten for it, and so is plain again.
	TEST_F( Zips, AnEditLeavesTheDayZipped ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" ), temp = Join( *group, "Pump1.Temp" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10, March11, March12} )
			Fill( *group, temp, day, 8 );
		Age( *group, {March7, March8} );
		Sweep( *group );
		ASSERT_TRUE( fs::exists(Zipped(*group, March7)) );
		ASSERT_TRUE( fs::exists(Zipped(*group, March8)) );
		let start = [&]( const fs::path& file ){
			optional<double> y;
			for( let& r : readFile(file) ){
				if( isPreamble(r, speed, March8) && r.node_added().has_start() )
					y = r.node_added().start().value().double_value();
			}
			return y;
		};

		let results = BlockAwait( group->Edit({UpdateData{speed, UA_PERFORMUPDATETYPE_REPLACE, {Reading(70, T0)}}}, Admin) );
		ASSERT_EQ( results.size(), 1 );
		EXPECT_EQ( results[0].Results, (vector<StatusCode>{UA_STATUSCODE_GOODENTRYREPLACED}) );
		EXPECT_TRUE( fs::exists(Mods(*group, March7)) );
		EXPECT_TRUE( fs::exists(Zipped(*group, March7)) );
		EXPECT_FALSE( fs::exists(File(*group, March7)) );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(T0+1h)})), (vector<double>{70}) );
		ASSERT_TRUE( fs::exists(File(*group, March8)) );
		EXPECT_FALSE( fs::exists(Zipped(*group, March8)) );
		EXPECT_EQ( start(File(*group, March8)), 70 );

		Age( *group, {March8} );
		Sweep( *group );//the 8th is past the age again, and no modifications file is one to zip.
		EXPECT_TRUE( fs::exists(Zipped(*group, March8)) );
		EXPECT_TRUE( fs::exists(Mods(*group, March7)) );
		EXPECT_FALSE( fs::exists(fs::path{Mods(*group, March7)}.concat(".gz")) );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(T0+1h)})), (vector<double>{70}) );
	}

	//Retention removes a zipped day as a plain one, its directory with it, and a zip's temp file a crash left.
	TEST_F( Zips, ZippedDaysArePurged ){
		Start( {.Days=days{2}}, Chrono::Period{.Days=days{4}} );
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10} )
			Fill( *group, speed, day, (unsigned)day.day() );
		Age( *group, {March7, March8} );
		Fill( *group, speed, March11, 11 );//zips the 7th, which P4D still keeps.
		ASSERT_TRUE( fs::exists(Zipped(*group, March7)) );
		save( fs::path{Zipped(*group, March7)}.concat(".tmp"), "a zip a crash cut short" );
		Fill( *group, speed, March12, 12 );
		EXPECT_FALSE( fs::exists(Dir(March7)) );
		EXPECT_TRUE( fs::exists(Zipped(*group, March8)) );
		EXPECT_EQ( group->Earliest(), TimePoint{sys_days{March8}} );
		EXPECT_EQ( All(*group, speed), (vector<double>{8, 9, 10, 11, 12}) );
	}

	//A deleted group's archives are zipped by the sweep itself, there being no flush of its to zip them in.  A file the
	//historian didn't name stays as it is.
	TEST_F( Zips, AGroupNotHosted ){
		Start();
		auto deleted = AddGroup();
		auto group = AddGroup();
		let flow = Join( *deleted, "Pump1.Flow" );
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *deleted, flow, 1, T0 );
		DataChange( *group, speed, 1, T0 );
		EXPECT_TRUE( Flush(*deleted) );
		EXPECT_TRUE( Flush(*group) );
		Library->RemoveGroup( deleted->Name(), Admin );
		Settle( *deleted );
		ASSERT_EQ( generation(File(*deleted, March7)), 1 );
		let archive = contents( File(*deleted, March7) );
		save( Dir(March7)/"notes.binpb", "an operator's" );
		for( let day : {March8, March9, March10, March11} )
			Fill( *group, speed, day, 2 );
		Age( *deleted, {March7} );
		Age( *group, {March7} );
		fs::last_write_time( Dir(March7)/"notes.binpb", written(sys_days{March8}) );
		Sweep( *group );
		EXPECT_FALSE( fs::exists(File(*deleted, March7)) );
		EXPECT_EQ( Web::Gunzip(contents(Zipped(*deleted, March7))), archive );
		EXPECT_TRUE( fs::exists(Zipped(*group, March7)) );
		EXPECT_EQ( contents(Dir(March7)/"notes.binpb"), "an operator's" );
		EXPECT_FALSE( fs::exists(Dir(March7)/"notes.binpb.gz") );
	}

	//A group whose newest file is zipped, idle since before the age, starts from it:  its members, and each one's newest
	//value, which opens the next file.
	TEST_F( Zips, AStartReadsAZippedDay ){
		Start();
		auto group = AddGroup();
		let name = group->Name();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		Time->AdvanceTo( sys_days{March11}+2min );
		Settle( *group );
		EXPECT_TRUE( Flush(*group) );//which makes the 7th's file its archive.
		Age( *group, {March7} );
		Sweep( *group );
		ASSERT_TRUE( fs::exists(Zipped(*group, March7)) );
		group.reset();

		Start();
		let again = Rejoin( name, {{Node("Pump1.Speed"), {}, speed}} );
		EXPECT_TRUE( fs::exists(Zipped(*again, March7)) );
		EXPECT_FALSE( fs::exists(File(*again, March7)) );
		DataChange( *again, speed, 11, Time->Now() );
		EXPECT_TRUE( Flush(*again) );
		bool opened{};
		for( let& r : readFile(File(*again, March11)) ){
			if( isPreamble(r, speed, March11) ){
				opened = true;
				EXPECT_EQ( r.node_added().start().value().double_value(), 7 );
			}
		}
		EXPECT_TRUE( opened );
		let values = All( *again, speed );//the start's marker between them.
		ASSERT_EQ( values.size(), 3 );
		EXPECT_EQ( values.front(), 7 );
		EXPECT_EQ( values.back(), 11 );
	}

	//After a crash that leaves both, the plain file is the true one:  a read serves it, and the next zip replaces the other.
	TEST_F( Zips, ThePlainFileIsTrue ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10, March11} )
			Fill( *group, speed, day, 8 );
		let archive = contents( File(*group, March7) );
		save( Zipped(*group, March7), "left by a crash" );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(T0+1h)})), (vector<double>{7}) );
		Age( *group, {March7} );
		Sweep( *group );
		EXPECT_FALSE( fs::exists(File(*group, March7)) );
		EXPECT_EQ( Web::Gunzip(contents(Zipped(*group, March7))), archive );
	}

	//A .gz that can't be unzipped stays as it is:  a read that opens it fails, and a late record for its day is dropped, with
	//no plain file made to stand in for it.  A day whose archive is damaged stays plain.
	TEST_F( Zips, DamageIsLeftAlone ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		for( uint i=0; i<200; ++i )
			DataChange( *group, speed, i, T0+seconds{i} );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10, March11} )
			Fill( *group, speed, day, 8 );
		auto damaged = contents( File(*group, March8) );
		damaged.resize( damaged.size()-3 );//its last record cut short.
		save( File(*group, March8), damaged );
		Age( *group, {March7, March8} );
		{
			Logging::Capture logs{ ELogLevel::Error };
			Fill( *group, speed, March12, 12 );
			EXPECT_EQ( logs.Find([]( let& e ){ return e.Message().starts_with("Zip could not gzip 1 days"); }).size(), 1 );
		}
		EXPECT_EQ( contents(File(*group, March8)), damaged );
		EXPECT_FALSE( fs::exists(Zipped(*group, March8)) );
		EXPECT_FALSE( fs::exists(fs::path{Zipped(*group, March8)}.concat(".tmp")) );

		ASSERT_TRUE( fs::exists(Zipped(*group, March7)) );
		let zipped = contents( Zipped(*group, March7) );
		let stamped = fs::last_write_time( Zipped(*group, March7) );
		save( Zipped(*group, March7), sv{zipped}.substr(0, zipped.size()/2) );
		fs::last_write_time( Zipped(*group, March7), stamped );
		EXPECT_THROW( readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(T0+1h)}), IO::IOException );
		DataChange( *group, speed, 7.5, T0+1500ms );
		Flush( *group );
		EXPECT_FALSE( fs::exists(File(*group, March7)) );
		EXPECT_EQ( contents(Zipped(*group, March7)).size(), zipped.size()/2 );
	}

	//A zipped day that fails to inflate for a reason other than damage, a scratch file that can't be written say, fails its
	//write and isn't refused:  its records are held, and the retry once the cause has gone writes them.
	TEST_F( Zips, AFailedInflateIsRetried ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10, March11} )
			Fill( *group, speed, day, 8 );
		Age( *group, {March7} );
		Sweep( *group );
		ASSERT_TRUE( fs::exists(Zipped(*group, March7)) );

		fs::permissions( Path(), fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace );
		DataChange( *group, speed, 7.5, T0+1s );
		let failed = !Flush( *group );
		fs::permissions( Path(), fs::perms::owner_all, fs::perm_options::replace );
		if( !failed )
			GTEST_SKIP() << "A directory without write permission doesn't stop this user writing in it.";
		EXPECT_TRUE( fs::exists(Zipped(*group, March7)) );
		EXPECT_FALSE( fs::exists(File(*group, March7)) );
		EXPECT_TRUE( Flush(*group) );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(T0+1h)})), (vector<double>{7, 7.5}) );
	}

	//A flush inflates each zipped day its batch writes once, just before the day's write, and an edit lets each go once it
	//has read it:  however many days either reaches, no more are open at once than the group keeps, and one more.
	TEST_F( Zips, ManyZippedDaysInflateOneAtATime ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		constexpr uint count{ Inflated::Kept+2 };
		let day = []( uint i ){ return Day{ sys_days{March7}+days{i} }; };
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( uint i=1; i<=count+3; ++i )//the last zipped day's archive is written the day after:  past P2D three days on.
			Fill( *group, speed, day(i), 8 );
		for( uint i=0; i<count; ++i )
			Age( *group, {day(i)} );
		Sweep( *group );
		for( uint i=0; i<count; ++i )
			ASSERT_TRUE( fs::exists(Zipped(*group, day(i))) ) << i;

		//A node none of the days holds, so the delete reads every day and changes none.
		let temp = Join( *group, "Pump1.Temp" );
		Inflated::Counted();
		BlockAwait( group->Edit({DeleteRaw{temp, ticks(T0-1h), ticks(sys_days{day(count)})}}, Admin) );
		let edited = Inflated::Counted();
		EXPECT_EQ( edited.Inflates, count );
		EXPECT_LE( edited.Peak, Inflated::Kept+1 );

		for( uint i=0; i<count; ++i )
			ASSERT_TRUE( fs::exists(Zipped(*group, day(i))) ) << i;
		Inflated::Counted();
		for( uint i=0; i<count; ++i )
			DataChange( *group, speed, 90+i, T0+days{i}+1s );
		EXPECT_TRUE( Flush(*group) );
		let flushed = Inflated::Counted();
		EXPECT_LE( flushed.Inflates, count ) << "each once at most, none again under the files lock";
		EXPECT_LE( flushed.Peak, Inflated::Kept+1 );
		for( uint i=0; i<count; ++i ){
			EXPECT_TRUE( fs::exists(File(*group, day(i))) ) << i;
			EXPECT_FALSE( fs::exists(Zipped(*group, day(i))) ) << i;
		}
	}

	//A group keeps a few of its zipped days inflated, the last used first, each until a flush finds it unused for `delay`.
	TEST( ZipInflated, KeepsAFew ){
		let root = fs::current_path()/"hist-tests"/"ZipInflated.KeepsAFew";
		fs::remove_all( root );
		fs::create_directories( root );
		let day = []( uint i ){ return Day{ sys_days{March7}+days{i} }; };
		let zipped = [&]( uint i ){
			let path = root/Ƒ( "{}.binpb.gz", i );
			save( path, gzip(string(1000+i, 'a'+i)) );
			return std::pair{ ms<IO::OpenFile>(path), *IO::Records::StampOf(path) };
		};
		{
			Inflated inflated{ root, "g" };
			let [file,stamped] = zipped( 0 );
			let first = inflated.Open( day(0), file, stamped, 1000, SRCE_CUR );
			EXPECT_EQ( first->Size(), 1000 );
			string bytes( 1000, '\0' );
			EXPECT_EQ( first->Read(0, bytes.data(), bytes.size()), 1000 );
			EXPECT_EQ( bytes, string(1000, 'a') );
			EXPECT_TRUE( fs::is_empty(root) || std::ranges::none_of(fs::directory_iterator{root}, []( let& entry ){ return entry.path().extension()==".scratch"; }) ) << "unlinked once it is open";
			EXPECT_EQ( inflated.Open(day(0), file, stamped, 1000, SRCE_CUR), first );
			EXPECT_EQ( inflated.Held(), 1 );
			EXPECT_THROW( inflated.Open(day(1), file, stamped, 999, SRCE_CUR), IO::IOException ) << "not the size its head gave";
			auto restamped = stamped;
			restamped.Written += 1s;
			EXPECT_NE( inflated.Open(day(0), file, restamped, 1000, SRCE_CUR), first ) << "zipped again since";
			EXPECT_EQ( inflated.Held(), 1 );

			for( uint i=1; i<=Inflated::Kept; ++i ){
				let [next,stamp] = zipped( i );
				inflated.Open( day(i), next, stamp, 1000+i, SRCE_CUR );
			}
			EXPECT_EQ( inflated.Held(), Inflated::Kept );
			inflated.Forget( day(1) );
			EXPECT_EQ( inflated.Held(), Inflated::Kept-1 );

			const TimePoint t0{ sys_days{March10} };
			inflated.Expire( t0, 2min );//each was used before any flush.
			EXPECT_EQ( inflated.Held(), 0 );
			let [next,stamp] = zipped( 2 );
			let kept = inflated.Open( day(2), next, stamp, 1002, SRCE_CUR );
			inflated.Expire( t0+1min, 2min );
			EXPECT_EQ( inflated.Held(), 1 );
			EXPECT_EQ( inflated.Open(day(2), next, stamp, 1002, SRCE_CUR), kept );//used at the flush a minute in.
			inflated.Expire( t0+2min, 2min );
			EXPECT_EQ( inflated.Held(), 1 );
			inflated.Expire( t0+3min, 2min );
			EXPECT_EQ( inflated.Held(), 0 );
		}
		save( root/"g.9.scratch", "left by a crash" );
		RemoveScratch( root );
		EXPECT_FALSE( fs::exists(root/"g.9.scratch") );
		fs::remove_all( root );
	}
}