#include <jde/fwk/chrono.h>

#define let const auto

namespace Jde::Tests{
	using namespace std::chrono;

	TEST( ChronoTests, DurationRoundTripMonths ){
		let d = duration_cast<Duration>( months{5} );
		EXPECT_EQ( Chrono::ToString(d), "P5M" );
		EXPECT_EQ( Chrono::ToDuration(Chrono::ToString(d)), d );
	}

	TEST( ChronoTests, DurationDays ){
		EXPECT_EQ( Chrono::ToDuration(sv{"P4D"}), duration_cast<Duration>(days{4}) );
	}

	TEST( ChronoTests, DurationRoundTripMixed ){
		let d = duration_cast<Duration>(years{2}) + duration_cast<Duration>(months{3}) + duration_cast<Duration>(days{4}) + hours{5} + minutes{6} + seconds{7};
		let s = Chrono::ToString(d);
		EXPECT_EQ( Chrono::ToDuration(s), d ) << "str=" << s;
	}

	// Regression: the sub-second remainder was emitted with no unit suffix ("PT1S500"), which ToDuration dropped.
	TEST( ChronoTests, DurationRoundTripSubSecond ){
		let d = duration_cast<Duration>( milliseconds{1500} );
		EXPECT_EQ( Chrono::ToString(d), "PT1.5S" );
		EXPECT_EQ( Chrono::ToDuration(Chrono::ToString(d)), d );
		EXPECT_EQ( Chrono::ToString(duration_cast<Duration>(milliseconds{-1050})), "PT-1.05S" );
		EXPECT_EQ( Chrono::ToDuration(sv{"PT-1.05S"}), duration_cast<Duration>(milliseconds{-1050}) );
		EXPECT_EQ( Chrono::ToDuration(Chrono::ToString(duration_cast<Duration>(milliseconds{50}))), duration_cast<Duration>(milliseconds{50}) );
	}

	// Precision must trim the rendered string, not zero-fill it: %T's digit count comes from the time_point's period,
	// so rounding the value back into TimePoint left "…:05.123000Z" for millisecond precision.
	TEST( ChronoTests, IsoStringPrecisionTrimsOutput ){
		let tp = Chrono::ToTimePoint( 2024, 1, 2, 3, 4, 5, duration_cast<Duration>(microseconds{123456}) );
		EXPECT_EQ( ToIsoString<milliseconds>(tp), "2024-01-02T03:04:05.123Z" );
		EXPECT_EQ( ToIsoString<seconds>(tp), "2024-01-02T03:04:05Z" );
		EXPECT_EQ( ToIsoString<minutes>(tp), "2024-01-02T03:04Z" );
		EXPECT_EQ( ToIsoString<hours>(tp), "2024-01-02T03Z" );
		EXPECT_EQ( ToIsoString<days>(tp), "2024-01-02" ) << "a bare date carries no zone designator";
		EXPECT_EQ( ToIsoString<microseconds>(tp), "2024-01-02T03:04:05.123456Z" );
		//Precision defaults to void: the time_point's own precision, untouched - and that period is the standard
		//library's, not ours (1µs on libc++, 100ns on the MSVC STL), so only the leading digits are portable.
		let dflt = ToIsoString( tp );
		EXPECT_TRUE( dflt.starts_with("2024-01-02T03:04:05.123456") ) << dflt;
		EXPECT_TRUE( dflt.ends_with("Z") ) << dflt;
		EXPECT_EQ( ToIsoString<Duration>(tp), dflt ) << "void must render exactly what the time_point's own period does";
		EXPECT_EQ( ToIsoString<>(tp), dflt );
	}

	// steady_clock has no calendar, so it is converted to Clock first - it used to need an explicit specialization and
	// now falls out of the one template, at every precision rather than just the default.
	TEST( ChronoTests, IsoStringSteadyClock ){
		let steady = steady_clock::now();
		EXPECT_EQ( ToIsoString(steady).size(), ToIsoString(Clock::now()).size() );
		EXPECT_EQ( ToIsoString<days>(steady).size(), 10u ) << "yyyy-mm-dd";
		EXPECT_EQ( ToIsoString<seconds>(steady).size(), 20u ) << "yyyy-mm-ddThh:mm:ssZ";
	}

	// floor, not round: a cert expiring at 18:00 expires *that* day, and a rendered expiration must never read later
	// than the instant it stands for.
	TEST( ChronoTests, IsoStringPrecisionTruncates ){
		let evening = Chrono::ToTimePoint( 2024, 1, 2, 18, 44, 59, duration_cast<Duration>(milliseconds{900}) );
		EXPECT_EQ( ToIsoString<days>(evening), "2024-01-02" );
		EXPECT_EQ( ToIsoString<hours>(evening), "2024-01-02T18Z" );
		EXPECT_EQ( ToIsoString<minutes>(evening), "2024-01-02T18:44Z" );
		EXPECT_EQ( ToIsoString<seconds>(evening), "2024-01-02T18:44:59Z" );
	}

	TEST( ChronoTests, IsoStringRoundTrips ){
		let tp = Chrono::ToTimePoint( 2024, 1, 2, 3, 4, 5 );
		EXPECT_EQ( Chrono::ToTimePoint(ToIsoString<seconds>(tp)), tp );
		EXPECT_EQ( Chrono::ToTimePoint(ToIsoString<milliseconds>(tp)), tp );
	}

	TEST( ChronoTests, ToTimePointZulu ){
		EXPECT_EQ( Chrono::ToTimePoint("2024-01-02T03:04:05Z"), Chrono::ToTimePoint("2024-01-02T03:04:05") );
	}

	TEST( ChronoTests, ToTimePointOffset ){
		//+05:00 => local is 5h ahead of UTC, so UTC = 03:04:05 - 5h = 2024-01-01T22:04:05.
		EXPECT_EQ( Chrono::ToTimePoint("2024-01-02T03:04:05+05:00"), Chrono::ToTimePoint("2024-01-01T22:04:05") );
		//-03:00 => local is 3h behind UTC, so UTC = 03:04:05 + 3h = 06:04:05.
		EXPECT_EQ( Chrono::ToTimePoint("2024-01-02T03:04:05-03:00"), Chrono::ToTimePoint("2024-01-02T06:04:05") );
	}

	//The zoned overload:  a time with Z or an offset is the instant it names, as above;  one with neither is a local time in
	//the zone - the calendar's rule for what a form sends - resolved with choose::earliest on the clock-change nights.
	TEST( ChronoTests, ToTimePointInZone ){
		let& ny = *locate_zone( "America/New_York" );
		EXPECT_EQ( Chrono::ToTimePoint("2026-07-01T06:00:00", ny), Chrono::ToTimePoint("2026-07-01T10:00:00Z") ) << "EDT";
		EXPECT_EQ( Chrono::ToTimePoint("2026-01-15T06:00:00.25", ny), Chrono::ToTimePoint("2026-01-15T11:00:00.25Z") ) << "EST, the fraction kept";
		EXPECT_EQ( Chrono::ToTimePoint("2026-07-01T06:00:00Z", ny), Chrono::ToTimePoint("2026-07-01T06:00:00Z") ) << "zoned:  taken as it is";
		EXPECT_EQ( Chrono::ToTimePoint("2026-07-01T06:00:00+02:00", ny), Chrono::ToTimePoint("2026-07-01T04:00:00Z") );
		EXPECT_EQ( Chrono::ToTimePoint("2026-03-08T02:30:00", ny), Chrono::ToTimePoint("2026-03-08T07:00:00Z") ) << "02:30 never happens:  03:00 EDT, the instant the clocks jumped to";
		EXPECT_EQ( Chrono::ToTimePoint("2026-11-01T01:30:00", ny), Chrono::ToTimePoint("2026-11-01T05:30:00Z") ) << "01:30 happens twice:  the first, EDT";
		EXPECT_EQ( Chrono::ToTimePoint("2026-07-01T06:00:00", *locate_zone("UTC")), Chrono::ToTimePoint("2026-07-01T06:00:00") );
		EXPECT_THROW( Chrono::ToTimePoint("2026-07-01", ny), Exception ) << "the same parse, the same refusals";
	}

	//A local time is read through the zone only inside the years 1 to 9999:  to_sys doesn't come back for one at the clock's limit.
	TEST( ChronoTests, ToTimePointRefusesAFarLocalTime ){
		let& ny = *locate_zone( "America/New_York" );
		for( let iso : {"999999-01-01T00:00:00", "-999999-01-01T00:00:00", "10000-01-01T00:00:00", "0000-12-31T00:00:00"} )
			EXPECT_THROW( Chrono::ToTimePoint(iso, ny), Exception ) << iso;
		EXPECT_NO_THROW( Chrono::ToTimePoint("0001-01-01T00:00:00", ny) );
		EXPECT_NO_THROW( Chrono::ToTimePoint("9999-12-31T23:59:59", ny) );
		EXPECT_NO_THROW( Chrono::ToTimePoint("999999-01-01T00:00:00Z", ny) ) << "an instant meets no zone";
	}

	//every one of these must throw rather than come back as the epoch - an unparseable expiry reading as 1970 is a
	//permanent "expired" instead of an error someone can see.
	Ω parseFailure( sv iso )->string{
		try{
			Chrono::ToTimePoint( string{iso} );
			return {};
		}
		catch( const Exception& e ){ return e.what(); }
	}
	TEST( ChronoTests, ToTimePointRejectsGarbage ){
		for( let iso : {"2024-13-45", "", "not a date", "2024-01-02", "2024-01-02T03:04"} ){
			let what = parseFailure( iso );
			EXPECT_NE( what.find("Could not parse ISO time"), string::npos ) << "'" << iso << "' parsed as a time point, or threw something else: " << what;
		}
		//with and without a zone - the parse is tried both ways.
		EXPECT_NE( parseFailure("garbage-with-a-zone+05:00").find("Could not parse ISO time"), string::npos );
		EXPECT_NE( parseFailure("garbage-that-ends-in-a-zulu-charZ").find("Could not parse ISO time"), string::npos );
	}

	//ql-review3 #4: the zone offset was read with std::stoi, which throws std::invalid_argument - a logic_error, not a
	//runtime_error - so a junk offset escaped every `catch( runtime_error& )` in the callers and terminated the process
	//(QL::makeTimes' noexcept lambda, from an anonymous `providers(name:"2026-08-02T10:00:00+ab")`).  ToTimePoint only
	//throws Jde::Exception.  parseFailure catches Exception, so anything else still takes the suite down with it.
	//A bare sign and a non-numeric offset are rejected too:  stoi took any numeric prefix and read them as UTC.
	TEST( ChronoTests, ToTimePointRejectsAMalformedZone ){
		for( let iso : {"2026-08-02T10:00:00+ab", "2026-08-02T10:00:00-xy", "2026-08-02T10:00:00+", "2026-08-02T10:00:00+0a:00"} ){
			let what = parseFailure( iso );
			EXPECT_NE( what.find("Could not parse ISO"), string::npos ) << "'" << iso << "' parsed, or threw something else: " << what;
		}
		EXPECT_NO_THROW( Chrono::ToTimePoint("2026-08-02T10:00:00+05:00") ); //the control: a real offset still parses.
		EXPECT_NO_THROW( Chrono::ToTimePoint("2026-08-02T10:00:00.123456") );
		//the offset spellings that keep working:  ±hh, ±hhmm, ±hh:mm.
		EXPECT_EQ( Chrono::ToTimePoint("2024-01-02T03:04:05+05"), Chrono::ToTimePoint("2024-01-01T22:04:05") );
		EXPECT_EQ( Chrono::ToTimePoint("2024-01-02T03:04:05+0500"), Chrono::ToTimePoint("2024-01-01T22:04:05") );
	}

	//year_month_day::ok() is what separates a real calendar date from an arithmetic one; without it sys_days{ymd}
	//happily normalizes Feb 30 into March, so a bad date becomes a valid-looking time point a few days out.
	TEST( ChronoTests, InvalidYmdThrows ){
		EXPECT_THROW( Chrono::ToTimePoint(2023, 2, 29), Exception ) << "2023 is not a leap year";
		EXPECT_THROW( Chrono::ToTimePoint(2024, 2, 30), Exception );
		EXPECT_THROW( Chrono::ToTimePoint(2024, 13, 1), Exception );
		EXPECT_THROW( Chrono::ToTimePoint(2024, 4, 31), Exception );
		//...and the check is the calendar, not a blanket day>28: the leap day itself must go through.
		EXPECT_NO_THROW( Chrono::ToTimePoint(2024, 2, 29) );
		EXPECT_EQ( ToIsoString<days>(Chrono::ToTimePoint(2024, 2, 29)), "2024-02-29" );
	}

	//ToDuration is fed straight from config (Settings/json durations), so a mistyped one must throw, never parse as zero - and
	//say what it was given, which an operator reads at Error.
	TEST( ChronoTests, ToDurationRequiresP ){
		for( let& [iso, message] : std::initializer_list<std::pair<sv,sv>>{
			{"5M", "Expected 'P' as first character in '5M'."},
			{"", "Expected 'P' as first character in ''."},
			{"T5M", "Expected 'P' as first character in 'T5M'."},
			{"p5M", "Expected 'P' as first character in 'p5M'."} } ){
			try{
				let d = Chrono::ToDuration( iso );
				ADD_FAILURE() << "'" << iso << "' parsed as " << Chrono::ToString( d );
			}
			catch( const Exception& e ){
				EXPECT_EQ( string{e.what()}, message );
			}
		}
		EXPECT_NO_THROW( Chrono::ToDuration(sv{"P5M"}) );
	}
	//reviews-issue/abseil-review.md #5:  an unknown designator, or a token missing its number or designator, was skipped - "P2W" parsed as zero.
	TEST( ChronoTests, ToDurationRejectsBadTokens ){
		for( let iso : {"PT5X", "PT1W", "P5", "PD", "P1DX", "PT1H5"} ){
			try{
				let d = Chrono::ToDuration( sv{iso} );
				ADD_FAILURE() << "'" << iso << "' parsed as " << Chrono::ToString( d );
			}
			catch( const Exception& ){}
		}
		EXPECT_FALSE( Chrono::TryToDuration(string{"P2WX"}).has_value() );
	}
	TEST( ChronoTests, ToDurationWeeks ){
		EXPECT_EQ( Chrono::ToDuration(sv{"P2W"}), duration_cast<Duration>(weeks{2}) );
		EXPECT_EQ( Chrono::ToDuration(sv{"P1W2D"}), duration_cast<Duration>(days{9}) );
	}

	//ISO's grammar, not a sum of whatever tokens are there:  each designator once and in order, a T followed by a time, and at
	//least one component - so a bare P, which ToString wrote for zero, throws, and zero is PT0S both ways.
	TEST( ChronoTests, ToDurationIsStrictIso ){
		for( let iso : {"PT5M5H", "P1D1D", "P1D2W", "PT1H1H", "P1M1Y", "P", "PT", "P1DT", "PTT1H", "P1DTT1H"} ){
			try{
				let d = Chrono::ToDuration( sv{iso} );
				ADD_FAILURE() << "'" << iso << "' parsed as " << Chrono::ToString( d );
			}
			catch( const Exception& ){}
		}
		EXPECT_EQ( Chrono::ToString(Duration::zero()), "PT0S" );
		EXPECT_EQ( Chrono::ToDuration(sv{"PT0S"}), Duration::zero() );
		EXPECT_EQ( Chrono::ToDuration(sv{"P1Y2M3W4DT5H6M7S"}), duration_cast<Duration>(years{1}+months{2}+weeks{3}+days{4})+hours{5}+minutes{6}+seconds{7} ) << "every designator, in order";
		let negative = -( duration_cast<Duration>(days{1})+hours{2} );
		EXPECT_EQ( Chrono::ToString(negative), "P-1DT-2H" );
		EXPECT_EQ( Chrono::ToDuration(Chrono::ToString(negative)), negative ) << "a sign on each component, as ToString writes a negative";
	}
	//A fraction converts exactly in every unit:  hours rounded to whole minutes, minutes to whole seconds and seconds to
	//milliseconds, so PT0.01H was a minute and PT0.001H nothing.
	TEST( ChronoTests, ToDurationFractionsAreExact ){
		EXPECT_EQ( Chrono::ToDuration(sv{"PT0.01H"}), seconds{36} );
		EXPECT_EQ( Chrono::ToDuration(sv{"PT0.001H"}), milliseconds{3600} );
		EXPECT_EQ( Chrono::ToDuration(sv{"PT0.01M"}), milliseconds{600} );
		EXPECT_EQ( Chrono::ToDuration(sv{"PT0.0005S"}), microseconds{500} );
		EXPECT_EQ( Chrono::ToDuration(sv{"P0.5D"}), hours{12} );
	}
	//Duration is the system clock's - microseconds on libc++, 100ns ticks on MSVC - so the bounds come from Duration itself:  a
	//component past them, or a sum, throws rather than overflowing the conversion.
	TEST( ChronoTests, ToDurationPastItsRangeThrows ){
		let maxYears = duration_cast<years>( Duration::max() ).count();
		EXPECT_NO_THROW( Chrono::ToDuration(Ƒ("P{}Y", maxYears)) );
		EXPECT_THROW( Chrono::ToDuration(Ƒ("P{}Y", maxYears+1)), Exception ) << "one component";
		EXPECT_THROW( Chrono::ToDuration(Ƒ("P-{}Y", maxYears+1)), Exception );
		let spareDays = duration_cast<days>( Duration::max()-duration_cast<Duration>(years{maxYears}) ).count();
		EXPECT_NO_THROW( Chrono::ToDuration(Ƒ("P{}Y{}D", maxYears, spareDays)) );
		EXPECT_THROW( Chrono::ToDuration(Ƒ("P{}Y{}D", maxYears, spareDays+1)), Exception ) << "the sum";
	}

	//the nullopt contract is load-bearing: Settings and json durations call only through here, and a throw escaping
	//would take down config parsing over one bad key rather than falling back to the caller's default.
	TEST( ChronoTests, TryToDurationNullopt ){
		EXPECT_FALSE( Chrono::TryToDuration(string{"5M"}).has_value() );
		EXPECT_FALSE( Chrono::TryToDuration(string{""}).has_value() );
		EXPECT_EQ( Chrono::TryToDuration(string{"P4D"}), duration_cast<Duration>(days{4}) );
		//the level argument re-levels the swallowed exception, which this suite's exception: Trace has already logged at
		//construction, so here it changes nothing:  this asserts only that passing one is still a nullopt rather than a
		//throw.  SettingsTests.FindDurationReportsABadStringAtError lowers the tag and sees the re-level reach the log.
		EXPECT_FALSE( Chrono::TryToDuration(string{"5M"}, ELogLevel::Critical).has_value() );
	}

	//an unknown zone is operator error in a config, not a reason to fail startup: locate_zone throws and the caller's
	//default has to come back instead.  The identity check is the point - returning some other valid zone would read
	//as success at every call site.
	TEST( ChronoTests, ToTimeZoneFallsBack ){
		let& dflt = *std::chrono::locate_zone( "Asia/Tokyo" );//not current_zone():  on a UTC host, CI's, it is the zone looked up below.
		EXPECT_EQ( &Chrono::ToTimeZone("No/Such_Zone", dflt), &dflt );
		EXPECT_EQ( &Chrono::ToTimeZone("", dflt), &dflt );
		//by name, not by address: the spelling is canonicalized ("UTC" comes back as "Etc/UTC"), and the pointers are
		//not comparable across the dll boundary either - Jde.dll and this exe each hold their own tzdb, so
		//locate_zone("UTC") here and inside ToTimeZone return different objects for the same zone.
		EXPECT_EQ( Chrono::ToTimeZone("UTC", dflt).name(), std::chrono::locate_zone("UTC")->name() ) << "a zone that does exist must not fall back";
		EXPECT_NE( Chrono::ToTimeZone("UTC", dflt).name(), dflt.name() ) << "found, not the default";
	}
	TEST( ChronoTests, ToTimeZoneThrowsNamingItsOwner ){
		EXPECT_EQ( Chrono::ToTimeZone("America/New_York", "/a/zone").name(), "America/New_York" );
		for( sv name : {"No/Such_Zone", ""} ){
			try{
				Chrono::ToTimeZone( name, "/a/zone" );
				ADD_FAILURE() << name;
			}
			catch( const Exception& e ){
				EXPECT_TRUE( sv{e.what()}.starts_with(Ƒ("/a/zone '{}' is not a known time zone: ", name)) ) << e.what();
			}
		}
	}

	//IsoStringRoundTrips only ever round-trips a whole second, so the fractional branch of the parse was never fed a
	//non-zero fraction: a parser that dropped subseconds entirely passed it.
	TEST( ChronoTests, IsoStringRoundTripsSubSecond ){
		let tp = Chrono::ToTimePoint( 2024, 1, 2, 3, 4, 5, duration_cast<Duration>(milliseconds{123}) );
		EXPECT_EQ( ToIsoString<milliseconds>(tp), "2024-01-02T03:04:05.123Z" );
		EXPECT_EQ( Chrono::ToTimePoint(ToIsoString<milliseconds>(tp)), tp );
		EXPECT_NE( Chrono::ToTimePoint(ToIsoString<seconds>(tp)), tp ) << "the fraction is what distinguishes them - if this holds, it was never parsed";

		let micro = Chrono::ToTimePoint( 2024, 1, 2, 3, 4, 5, duration_cast<Duration>(microseconds{123456}) );
		EXPECT_EQ( Chrono::ToTimePoint(ToIsoString<microseconds>(micro)), micro );
		//a fraction and a numeric offset in the one string: the fraction is consumed digit by digit, so the offset has to
		//still be found after it rather than inside it.
		EXPECT_EQ( Chrono::ToTimePoint("2024-01-02T03:04:05.123456+05:00"), micro-hours{5} );
	}

	//the local-time renderer used by the console log pattern.  The hour is the machine's zone and not assertable, but
	//the shape and the seconds field are: an offset is a whole number of minutes everywhere, so seconds do not move.
	TEST( ChronoTests, LocalTimeMilliShape ){
		let tp = Chrono::ToTimePoint( 2024, 1, 2, 3, 4, 5, duration_cast<Duration>(milliseconds{123}) );
		let local = Chrono::LocalTimeMilli( tp );
		ASSERT_GE( local.size(), 8u ) << local;
		EXPECT_EQ( local[2], ':' ) << local;
		EXPECT_EQ( local[5], ':' ) << local;
		EXPECT_EQ( local.substr(6,2), "05" ) << "seconds are zone-invariant: " << local;
		EXPECT_NE( local.find(".123"), string::npos ) << "the milli in LocalTimeMilli: " << local;
	}

	//Havana changes at midnight itself:  in March 00:00 never happens, and in November it happens twice.  The November is
	//2025's, a change already made, so no tzdata rewrites it:  2026f has Cuba keep -04 from March 2026 through 2027-11-07.
	TEST( ChronoTests, MidnightSkippedAndRepeated ){
		let& tz = *locate_zone( "America/Havana" );
		let skipped = Chrono::DayStart( 2026y/March/8, tz );
		EXPECT_EQ( skipped, sys_days{2026y/March/8}+5h );//the change itself, 01:00 CDT.
		EXPECT_EQ( floor<seconds>(tz.to_local(skipped)), local_days{2026y/March/8}+1h );
		EXPECT_EQ( Chrono::LocalYMD(skipped, tz), 2026y/March/8 );
		EXPECT_EQ( Chrono::LocalYMD(skipped-1s, tz), 2026y/March/7 );
		EXPECT_EQ( Chrono::DayStart(2026y/March/9, tz)-skipped, 23h );

		let repeated = Chrono::DayStart( 2025y/November/2, tz );
		EXPECT_EQ( repeated, sys_days{2025y/November/2}+4h );//the first 00:00, CDT.
		EXPECT_EQ( Chrono::LocalYMD(repeated-1s, tz), 2025y/November/1 );
		EXPECT_EQ( Chrono::LocalYMD(repeated+90min, tz), 2025y/November/2 );//00:30 CST, the second time round.
		EXPECT_EQ( Chrono::DayStart(2025y/November/3, tz)-repeated, 25h );
		EXPECT_EQ( Chrono::NextDayStart(repeated-1s, tz), repeated );
	}

	//An age is whole years, months, weeks and days, each at most once and in that order.
	TEST( ChronoTests, PeriodReadsDateParts ){
		using Chrono::Period;
		EXPECT_EQ( Chrono::ToPeriod("P90D"), (Period{months{0}, days{90}}) );
		EXPECT_EQ( Chrono::ToPeriod("P2W"), (Period{months{0}, days{14}}) );
		EXPECT_EQ( Chrono::ToPeriod("P6M"), (Period{months{6}, days{0}}) );
		EXPECT_EQ( Chrono::ToPeriod("P1Y"), (Period{months{12}, days{0}}) );
		EXPECT_EQ( Chrono::ToPeriod("P1Y2M3W4D"), (Period{months{14}, days{25}}) );
		EXPECT_EQ( Chrono::ToPeriod("P0D"), Period{} );
		EXPECT_EQ( Chrono::ToPeriod("P9999Y"), (Period{months{119'988}, days{0}}) );
		for( let bad : {"", "P", "90D", "1 year", "P1", "PD", "P1.5Y", "P-1D", "P+1D", "PT24H", "P1DT1H", "P1D1D", "P1D1M", "P1y", "P1H", "P10000Y", "P99999999999D", "P4000000D", "P1Y "} )
			EXPECT_THROW( Chrono::ToPeriod(bad), Exception ) << "'" << bad << "'";
	}

	//The months first, to the month's last day where it has no such day, then the days.
	TEST( ChronoTests, BeforeCountsOnTheCalendar ){
		let before = []( year_month_day day, sv age ){ return Chrono::Before( day, Chrono::ToPeriod(age) ); };
		EXPECT_EQ( before(2026y/December/17, "P7D"), 2026y/December/10 );
		EXPECT_EQ( before(2026y/January/3, "P7D"), 2025y/December/27 );
		EXPECT_EQ( before(2026y/March/31, "P1M"), 2026y/February/28 );
		EXPECT_EQ( before(2028y/March/31, "P1M"), 2028y/February/29 );
		EXPECT_EQ( before(2028y/February/29, "P1Y"), 2027y/February/28 );
		EXPECT_EQ( before(2028y/February/29, "P4Y"), 2024y/February/29 );
		EXPECT_EQ( before(2026y/January/15, "P1Y2M"), 2024y/November/15 );
		EXPECT_EQ( before(2026y/March/31, "P1M1D"), 2026y/February/27 );
		EXPECT_EQ( before(2026y/December/17, "P0D"), 2026y/December/17 );
		EXPECT_TRUE( before(2026y/December/17, "P9999Y3652059D").ok() );
	}
}