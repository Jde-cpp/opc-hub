//The `hist` block both hosts read; only the path's default is the host's.
#include <jde/historian/Historian.h>

#define let const auto

namespace Jde::Opc::Hist::Tests{
	using namespace std::chrono;

	TEST( SettingsTests, Defaults ){
		for( sv hist : {"{}", R"({"path":null,"delay":null,"maxBuffer":null,"timeZone":null,"readLimit":null,"scanLimit":null,"retention":null,"zip":null})"} ){
			SCOPED_TRACE( hist );
			let settings = Settings{ parse(hist).as_object(), "logs/hist/opc-server" };
			EXPECT_EQ( settings.Path, fs::current_path()/"logs/hist/opc-server" );
			EXPECT_EQ( settings.Delay, 1min );
			EXPECT_EQ( settings.MaxBuffer, 64*1024*1024 );
			EXPECT_EQ( settings.TimeZone->name(), locate_zone("UTC")->name() );//not the machine's zone, as the log's is.  By name:  MSVC's tzdb is one per module.
			EXPECT_EQ( settings.ReadLimit, 10'000 );
			EXPECT_EQ( settings.ScanLimit, 100'000 );
			EXPECT_FALSE( settings.Retention );//the historian never deletes.
			EXPECT_FALSE( settings.Zip );
		}
	}

	TEST( SettingsTests, Parse ){
		let hist = parse( R"({"path":"/var/hist","delay":"PT30S","maxBuffer":1048576,"timeZone":"America/New_York","readLimit":500,"scanLimit":2000})" ).as_object();
		let settings = Settings{ hist, "logs/hist/opc-gateway" };
		EXPECT_EQ( settings.Path, fs::absolute("/var/hist") );//itself, but on Windows with the current drive.
		EXPECT_EQ( settings.Delay, 30s );
		EXPECT_EQ( settings.MaxBuffer, 1048576 );
		EXPECT_EQ( settings.TimeZone->name(), "America/New_York" );
		EXPECT_EQ( settings.ReadLimit, 500 );
		EXPECT_EQ( settings.ScanLimit, 2000 );
		EXPECT_THROW( (Settings{parse(R"({"scanLimit":0})").as_object(), "x"}), Exception );//every read would wait for a call with room.
	}

	//An age is the log archive's:  whole years, months, weeks and days, on the calendar.
	TEST( SettingsTests, Retention ){
		let age = []( sv iso ){ return Settings{ parse(Ƒ(R"({{"retention":"{}"}})", iso)).as_object(), "hist" }.Retention; };
		EXPECT_EQ( age("P90D"), (Chrono::Period{.Days=days{90}}) );
		EXPECT_EQ( age("P1Y6M"), (Chrono::Period{.Months=months{18}}) );
		EXPECT_EQ( age("P2W"), (Chrono::Period{.Days=days{14}}) );
		EXPECT_EQ( age("P2D"), (Chrono::Period{.Days=days{2}}) );
	}

	//Zip's is written as retention's, and either stands without the other.
	TEST( SettingsTests, Zip ){
		let both = Settings{ parse(R"({"retention":"P1Y","zip":"P30D"})").as_object(), "hist" };
		EXPECT_EQ( both.Retention, (Chrono::Period{.Months=months{12}}) );
		EXPECT_EQ( both.Zip, (Chrono::Period{.Days=days{30}}) );
		let alone = Settings{ parse(R"({"zip":"P1M"})").as_object(), "hist" };
		EXPECT_FALSE( alone.Retention );
		EXPECT_EQ( alone.Zip, (Chrono::Period{.Months=months{1}}) );
	}

	//A relative path is made absolute against the current directory, once, so the lock, the scans and every write resolve it
	//the same way.
	TEST( SettingsTests, RelativePathIsAbsolute ){
		EXPECT_EQ( (Settings{parse(R"({"path":"hist"})").as_object(), "x"}.Path), fs::current_path()/"hist" );
		EXPECT_EQ( Settings{fs::path{"hist"}}.Path, fs::current_path()/"hist" );
		let elsewhere = fs::current_path().root_path()/"var"/"hist";
		EXPECT_EQ( (Settings{parse("{}").as_object(), elsewhere}.Path), elsewhere );
	}

	//A cap a busy group could reach before its 8 KB flush is raised to MinBuffer, as ProtoLog raises its own.
	TEST( SettingsTests, MaxBufferFloor ){
		EXPECT_EQ( (Settings{parse(R"({"maxBuffer":20000})").as_object(), "hist"}.MaxBuffer), Settings::MinBuffer );
		EXPECT_EQ( (Settings{parse(R"({"maxBuffer":1048577})").as_object(), "hist"}.MaxBuffer), 1048577 );
	}

	//A malformed value is an error, never its default.
	TEST( SettingsTests, Invalid ){
		for( sv hist : {
			R"({"path":""})", R"({"path":7})",
			R"({"delay":"PT0S"})", R"({"delay":"30s"})", R"({"delay":30})",
			R"({"maxBuffer":0})", R"({"maxBuffer":-1})", R"({"maxBuffer":1.5})", R"({"maxBuffer":"1048576"})",
			R"({"timeZone":"America/New_Yrok"})", R"({"timeZone":-5})",
			R"({"readLimit":0})", R"({"readLimit":-5})", R"({"readLimit":"500"})",
			R"({"retention":"P1D"})", R"({"retention":"P0D"})", R"({"retention":"90"})", R"({"retention":90})", R"({"retention":"PT48H"})", R"({"retention":""})",
			R"({"zip":"P1D"})", R"({"zip":"7"})", R"({"zip":7})", R"({"zip":"PT48H"})", R"({"zip":true})" }){
			SCOPED_TRACE( hist );
			EXPECT_THROW( (Settings{parse(hist).as_object(), "hist"}), Exception );
		}
	}
}