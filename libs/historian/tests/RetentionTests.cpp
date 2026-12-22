//hist.retention (#727):  the sweep, `delay` after start and at each midnight, which removes each day past the age - a hosted
//group's in its next flush, a group's that isn't hosted at once - and leaves them all when the clock may be ahead.  A group's
//own figure (Historian::Retain) stands in for the setting, longer or shorter, and with none.
#include "reads.h"

#define let const auto

namespace Jde::Opc::Hist::Tests{
	using namespace std::chrono;

	struct Retention : GatewayFiles{
		//The gateway starting on hist.retention, two days unless a test gives another.
		α Start( Chrono::Period retention={.Days=days{2}}, bool figuresToCome=false )ε->void{
			auto config = Config( Delay );
			config.Retention = retention;
			Restart( move(config), figuresToCome );
		}
		//The clock at two minutes into day, past its midnight's sweep and the rewrite of the day before, and a value there.
		α Fill( Group& group, NodeIndex node, Day day, double v )ε->void{
			Time->AdvanceTo( sys_days{day}+2min );
			Settle( group );
			DataChange( group, node, v, Time->Now() );
			EXPECT_TRUE( Flush(group) );
		}
		//Fill's, for each group and its node.
		using Joined = vector<std::pair<sp<Group>,NodeIndex>>;
		α Fill( const Joined& groups, Day day, double v )ε->void{
			Time->AdvanceTo( sys_days{day}+2min );
			for( let& [group,_] : groups )
				Settle( *group );
			for( let& [group,node] : groups ){
				DataChange( *group, node, v, Time->Now() );
				EXPECT_TRUE( Flush(*group) );
			}
		}
		α Dir( Day day )Ι->fs::path{ return Path()/DayDirectory( day ); }
		const TimePoint T0{ Time->Now() };
	};

	TEST( RetentionNames, GroupOf ){
		EXPECT_EQ( GroupOf("server.binpb"), "server" );
		EXPECT_EQ( GroupOf("0a1b-2c_3.mods.binpb"), "0a1b-2c_3" );
		EXPECT_EQ( GroupOf("server.binpb.tmp"), "server" );
		for( sv other : {"notes.txt", ".binpb", "server.binpb.bak", "a.b.binpb", "server.mods.binpb.tmp", "historian.lock", "server.flushed"} )
			EXPECT_FALSE( GroupOf(other) ) << other;
	}

	//Without the key a sweep does nothing, and none is set:  the historian never deletes.
	TEST_F( Retention, NoneKeepsEveryDay ){
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 1, T0 );
		EXPECT_TRUE( Flush(*group) );
		for( let day : {March8, March9, March10, March11} )
			Fill( *group, speed, day, 2 );
		Library->Sweep();
		Settle( *group );
		for( let day : {March7, March8, March9, March10, March11} )
			EXPECT_TRUE( fs::exists(File(*group, day)) ) << day;
	}

	//A day before today less the age goes at the midnight that makes it so, its directory with it, and the earliest day left
	//is the archive's start.  A read over it sees no records, and a late record makes it again, for a day.
	TEST_F( Retention, PastDaysGo ){
		Start();
		std::atomic<uint> heard{};
		Library->OnSwept( [&]{ ++heard; } );
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 7, T0 );
		EXPECT_TRUE( Flush(*group) );
		Fill( *group, speed, March8, 8 );
		Fill( *group, speed, March9, 9 );
		EXPECT_TRUE( fs::exists(File(*group, March7)) );//P2D on the 9th keeps the 7th.
		EXPECT_EQ( heard, 0 );
		EXPECT_EQ( group->Earliest(), TimePoint{sys_days{March7}} );

		Fill( *group, speed, March10, 10 );
		EXPECT_FALSE( fs::exists(Dir(March7)) );
		EXPECT_TRUE( fs::exists(File(*group, March8)) );
		EXPECT_EQ( heard, 1 );
		EXPECT_EQ( group->Earliest(), TimePoint{sys_days{March8}} );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(Time->Now()+1h)})), (vector<double>{8, 9, 10}) );

		Fill( *group, speed, March11, 11 );
		EXPECT_FALSE( fs::exists(Dir(March8)) );
		EXPECT_TRUE( fs::exists(File(*group, March9)) );
		EXPECT_EQ( heard, 2 );

		DataChange( *group, speed, 7.5, T0+1s );
		EXPECT_TRUE( Flush(*group) );
		ASSERT_TRUE( fs::exists(File(*group, March7)) );
		EXPECT_EQ( generation(File(*group, March7)), MadeGeneration(Time->Now()) );
		EXPECT_EQ( doubles(readAll(*group, {.Nodes={speed}, .Start=ticks(T0-1h), .End=ticks(T0+1h)})), (vector<double>{7.5}) );
		Time->AdvanceTo( sys_days{2026y/March/12}+2min );
		Settle( *group );
		EXPECT_FALSE( fs::exists(Dir(March7)) );
		EXPECT_FALSE( fs::exists(Dir(March9)) );
		EXPECT_TRUE( fs::exists(File(*group, March10)) );
	}

	//A month, counted on the calendar:  March 31 less a month is the end of February.
	TEST_F( Retention, AgesByTheCalendar ){
		Start( {.Months=months{1}} );
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 1, T0 );
		EXPECT_TRUE( Flush(*group) );
		Fill( *group, speed, March8, 2 );
		Fill( *group, speed, 2026y/April/7, 3 );
		EXPECT_TRUE( fs::exists(File(*group, March7)) );
		Fill( *group, speed, 2026y/April/8, 4 );
		EXPECT_FALSE( fs::exists(Dir(March7)) );
		EXPECT_TRUE( fs::exists(File(*group, March8)) );
	}

	//A clock that is ahead, at boot before NTP sets it, puts every day past the age:  none goes while the newest day before
	//today's is one of them, today's own being the wrong clock's.  The day after a true one, they go.
	TEST_F( Retention, AClockAheadRemovesNone ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 1, T0 );
		EXPECT_TRUE( Flush(*group) );
		Fill( *group, speed, March8, 2 );
		Time->Step( days{30} );
		Library->Sweep();
		Settle( *group );
		EXPECT_TRUE( fs::exists(File(*group, March7)) );
		EXPECT_TRUE( fs::exists(File(*group, March8)) );
		DataChange( *group, speed, 3, Time->Now() );
		EXPECT_TRUE( Flush(*group) );
		Library->Sweep();
		Settle( *group );
		EXPECT_TRUE( fs::exists(File(*group, March7)) );
		EXPECT_TRUE( fs::exists(File(*group, March8)) );

		Fill( *group, speed, 2026y/April/8, 4 );//the 7th of April is there now, and inside the age.
		EXPECT_FALSE( fs::exists(Dir(March7)) );
		EXPECT_FALSE( fs::exists(Dir(March8)) );
		EXPECT_TRUE( fs::exists(File(*group, 2026y/April/7)) );
	}

	//A clock that was ahead at a sweep, and is set back, sweeps again within a day:  the next sweep is an interval, where a
	//timer for the wrong clock's midnight would wait out the month it was ahead.
	TEST_F( Retention, AClockSetBackSweepsWithinADay ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 1, T0 );
		EXPECT_TRUE( Flush(*group) );
		Fill( *group, speed, March8, 2 );
		Time->AdvanceTo( sys_days{March9}-1min );
		Settle( *group );
		Time->Step( days{30} );
		Time->Advance( 2min );//the sweep at the wrong clock's midnight, which finds every day past the age.
		Settle( *group );
		EXPECT_TRUE( fs::exists(File(*group, March7)) );

		Time->Step( -days{30} );
		Fill( *group, speed, March10, 3 );
		EXPECT_FALSE( fs::exists(Dir(March7)) );
		EXPECT_TRUE( fs::exists(File(*group, March8)) );
	}

	//Days past the age at a start go a few a flush, so a read waits for no more than that between them, and the sweep is
	//heard once, when the last has gone.
	TEST_F( Retention, ManyDaysGoAFewAFlush ){
		auto group = AddGroup();
		let name = group->Name();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 1, T0 );
		EXPECT_TRUE( Flush(*group) );
		constexpr Day last{ 2026y/March/27 };
		for( Day day = March8; day<=last; day = Day{sys_days{day}+days{1}} )
			Fill( *group, speed, day, 2 );

		Start();
		std::atomic<uint> heard{};
		Library->OnSwept( [&]{ ++heard; } );
		group = Rejoin( name, {{Node("Pump1.Speed"), {}, speed}} );
		Time->Advance( Delay );
		Settle( *group );
		for( Day day = March7; day<2026y/March/25; day = Day{sys_days{day}+days{1}} )
			EXPECT_FALSE( fs::exists(Dir(day)) ) << day;
		EXPECT_TRUE( fs::exists(File(*group, 2026y/March/25)) );
		EXPECT_TRUE( fs::exists(File(*group, 2026y/March/26)) );
		EXPECT_EQ( heard, 1 );
	}

	//A deleted group's files go as a hosted one's do, by the sweep itself, there being no flush of its to remove them.  A
	//file the historian didn't name stays, and its directory with it.
	TEST_F( Retention, AGroupNotHosted ){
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
		ASSERT_TRUE( fs::exists(File(*deleted, March7)) );
		save( Dir(March7)/"notes.txt", "an operator's" );
		save( Dir(March7)/"ghost.binpb", "of a group whose row was purged" );
		save( Dir(March7)/"ghost.binpb.tmp", "and a rewrite a crash cut short" );
		for( let day : {March8, March9, March10} )
			Fill( *group, speed, day, 2 );
		EXPECT_FALSE( fs::exists(File(*deleted, March7)) );
		EXPECT_FALSE( fs::exists(File(*group, March7)) );
		EXPECT_FALSE( fs::exists(Dir(March7)/"ghost.binpb") );
		EXPECT_FALSE( fs::exists(Dir(March7)/"ghost.binpb.tmp") );
		EXPECT_EQ( contents(Dir(March7)/"notes.txt"), "an operator's" );
	}

	//A day's modifications file goes with its value file, and a temp file a crash left beside them.
	TEST_F( Retention, ModificationsAndTempGo ){
		Start();
		auto group = AddGroup();
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *group, speed, 1, T0 );
		EXPECT_TRUE( Flush(*group) );
		Fill( *group, speed, March8, 2 );
		save( Dir(March7)/(group->Name()+".mods.binpb"), "an edit's" );
		save( Dir(March7)/(group->Name()+".binpb.tmp"), "a rewrite a crash cut short" );
		Fill( *group, speed, March9, 3 );
		Fill( *group, speed, March10, 4 );
		EXPECT_FALSE( fs::exists(Dir(March7)) );
		EXPECT_TRUE( fs::exists(File(*group, March8)) );
	}

	//A day purged and made again is no file a continuation left:  its first generation is the clock's, so a page that
	//stopped in the day that went resumes by time, and not at a byte of another file.
	TEST_F( Retention, AContinuationOverADayMadeAgain ){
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

		Fill( *group, speed, March9, 9 );
		Fill( *group, speed, March10, 10 );
		ASSERT_FALSE( fs::exists(Dir(March7)) );
		r.Continuation = first.Continuation;
		r.Limit = 100;
		EXPECT_TRUE( group->Read(r).Values.empty() );

		vector<double> late;
		for( uint i=0; i<20; ++i ){
			late.push_back( 2.5+i );
			DataChange( *group, speed, late.back(), T0+2500ms+seconds{i} );
		}
		EXPECT_TRUE( Flush(*group) );
		let made = generation( File(*group, March7) );
		EXPECT_EQ( made, MadeGeneration(Time->Now()) );
		EXPECT_NE( made, left.generation() );
		EXPECT_GT( fs::file_size(File(*group, March7)), left.offset() );
		let rest = group->Read( r );
		EXPECT_EQ( doubles(rest.Values), late );
		EXPECT_TRUE( rest.Continuation.empty() );
	}

	//A group's own figure, shorter or longer than the setting, decides its days:  the others' take the setting's.
	TEST_F( Retention, EachGroupGoesByItsOwnFigure ){
		Start( {.Days=days{3}} );
		auto shorter = AddGroup(), settings = AddGroup(), longer = AddGroup();
		Library->Retain( shorter->Name(), Chrono::Period{.Days=days{2}} );
		Library->Retain( longer->Name(), Chrono::Period{.Days=days{30}} );
		const Joined groups{ {shorter, Join(*shorter, "Pump1.Speed")}, {settings, Join(*settings, "Pump1.Flow")}, {longer, Join(*longer, "Pump1.Level")} };
		for( let& [group,node] : groups ){
			DataChange( *group, node, 1, T0 );
			EXPECT_TRUE( Flush(*group) );
		}
		Fill( groups, March8, 2 );
		Fill( groups, March9, 3 );
		Fill( groups, 2026y/March/10, 4 );//P2D on the 10th takes the 7th, and P3D keeps it.
		EXPECT_FALSE( fs::exists(File(*shorter, March7)) );
		EXPECT_TRUE( fs::exists(File(*shorter, March8)) );
		EXPECT_TRUE( fs::exists(File(*settings, March7)) );
		EXPECT_TRUE( fs::exists(File(*longer, March7)) );

		Fill( groups, 2026y/March/11, 5 );
		EXPECT_FALSE( fs::exists(File(*shorter, March8)) );
		EXPECT_FALSE( fs::exists(File(*settings, March7)) );
		EXPECT_TRUE( fs::exists(File(*settings, March8)) );
		EXPECT_TRUE( fs::exists(File(*longer, March7)) );
	}

	//Without hist.retention the first figure sets the sweep, for the next midnight, and a group without one keeps every day.
	TEST_F( Retention, AFigureWithoutTheSetting ){
		auto own = AddGroup(), other = AddGroup();
		const Joined groups{ {own, Join(*own, "Pump1.Speed")}, {other, Join(*other, "Pump1.Flow")} };
		for( let& [group,node] : groups ){
			DataChange( *group, node, 1, T0 );
			EXPECT_TRUE( Flush(*group) );
		}
		for( let& [group,_] : groups )
			Settle( *group );
		let pending = Time->Pending();
		Library->Retain( own->Name(), Chrono::Period{.Days=days{2}} );
		EXPECT_EQ( Time->Pending(), pending+1 ) << "the sweep";
		Library->Retain( other->Name(), Chrono::Period{.Days=days{3}} );
		Library->Retain( other->Name(), nullopt );
		EXPECT_EQ( Time->Pending(), pending+1 ) << "set once";
		for( let day : {March8, March9, 2026y/March/10} )
			Fill( groups, day, 2 );
		EXPECT_FALSE( fs::exists(File(*own, March7)) );
		EXPECT_TRUE( fs::exists(File(*own, March8)) );
		EXPECT_TRUE( fs::exists(File(*other, March7)) );
	}

	//A host whose figures are to come, the gateway from hist_groups, sweeps only once it has handed them in:  a sweep before
	//would take the days a group's longer figure keeps.
	TEST_F( Retention, NoSweepBeforeTheFigures ){
		auto own = AddGroup(), other = AddGroup();
		let ownName = own->Name(), otherName = other->Name();
		let speed = Join( *own, "Pump1.Speed" ), flow = Join( *other, "Pump1.Flow" );
		DataChange( *own, speed, 1, T0 );
		DataChange( *other, flow, 1, T0 );
		EXPECT_TRUE( Flush(*own) );
		EXPECT_TRUE( Flush(*other) );
		for( let day : {March8, March9, 2026y/March/10} )
			Fill( {{own, speed}, {other, flow}}, day, 2 );

		Start( {.Days=days{2}}, true );
		own = Rejoin( ownName, {{Node("Pump1.Speed"), {}, speed}} );
		other = Rejoin( otherName, {{Node("Pump1.Flow"), {}, flow}} );
		Time->Advance( Delay );
		Settle( *own );
		Settle( *other );
		EXPECT_TRUE( fs::exists(File(*other, March7)) ) << "no sweep before the figures";

		Library->Retain( {{ownName, Chrono::Period{.Months=months{1}}}} );
		Time->Advance( Delay );
		Settle( *own );
		Settle( *other );
		EXPECT_TRUE( fs::exists(File(*own, March7)) ) << "its figure, handed in";
		EXPECT_FALSE( fs::exists(File(*other, March7)) );
		EXPECT_TRUE( fs::exists(File(*other, March8)) );
	}

	//A deleted group keeps its figure while its row is there:  the sweep goes by it, there being no flush of its own.  Once the
	//row is purged its files take the setting's.
	TEST_F( Retention, ADeletedGroupKeepsItsFigure ){
		Start();
		auto deleted = AddGroup();
		auto group = AddGroup();
		let flow = Join( *deleted, "Pump1.Flow" );
		let speed = Join( *group, "Pump1.Speed" );
		DataChange( *deleted, flow, 1, T0 );
		DataChange( *group, speed, 1, T0 );
		EXPECT_TRUE( Flush(*deleted) );
		EXPECT_TRUE( Flush(*group) );
		Library->Retain( deleted->Name(), Chrono::Period{.Days=days{30}} );
		Library->RemoveGroup( deleted->Name(), Admin );
		Settle( *deleted );
		for( let day : {March8, March9, 2026y/March/10} )
			Fill( *group, speed, day, 2 );
		EXPECT_TRUE( fs::exists(File(*deleted, March7)) );
		EXPECT_FALSE( fs::exists(File(*group, March7)) );

		Library->Retain( deleted->Name(), nullopt );
		Fill( *group, speed, 2026y/March/11, 3 );
		EXPECT_FALSE( fs::exists(Dir(March7)) );
	}

	//The guard holds an age at a time:  a clock a month ahead puts the setting's two days past the newest day, so its groups
	//keep theirs, and a group of 30 days, whose cutoff the newest day reaches, loses the day before it.
	TEST_F( Retention, TheGuardHoldsAnAgeAtATime ){
		Start();
		auto longer = AddGroup(), group = AddGroup();
		Library->Retain( longer->Name(), Chrono::Period{.Days=days{30}} );
		const Joined groups{ {longer, Join(*longer, "Pump1.Speed")}, {group, Join(*group, "Pump1.Flow")} };
		for( let& [g,node] : groups ){
			DataChange( *g, node, 1, T0 );
			EXPECT_TRUE( Flush(*g) );
		}
		Fill( groups, March8, 2 );
		Time->Step( days{30} );//the 7th of April:  P2D's cutoff is the 5th, past the newest day, and P30D's the 8th of March.
		Library->Sweep();
		Settle( *longer );
		Settle( *group );
		EXPECT_FALSE( fs::exists(File(*longer, March7)) );
		EXPECT_TRUE( fs::exists(File(*longer, March8)) );
		EXPECT_TRUE( fs::exists(File(*group, March7)) );
		EXPECT_TRUE( fs::exists(File(*group, March8)) );
	}
}