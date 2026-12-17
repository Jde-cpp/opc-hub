#include <jde/app/log/Trim.h>
#include <jde/app/log/LogSettingsAwait.h>

#define let const auto

namespace Jde::App{
	α Log::ToAge( sv iso, SL sl )ε->Chrono::Period{
		let y = Chrono::ToPeriod( iso, sl );
		THROW_IF( y.Months==std::chrono::months::zero() && y.Days<std::chrono::days{2}, "'{}' is under P2D:  at midnight the newest archived day is two days back, so every day would be past it.", iso );
		return y;
	}
	α Log::ParseTrim( const jobject& settings )ε->vector<TrimAge>{
		vector<TrimAge> y;
		for( let& [age, value] : settings ){
			let period = ToAge( age );
			THROW_IF( !value.is_object(), "'{}' has no levels:  {}.", (sv)age, serialize(value) );
			let& levels = value.get_object();
			for( let& [tags, level] : levels ){
				if( tags!="default" )
					ValidateTagKey( tags );
				THROW_IF( !level.is_string() || !std::ranges::contains(LogLevelStrings(), sv{level.get_string()}), "{} is no log level, for '{}' in '{}'.", serialize(level), (sv)tags, (sv)age );
			}
			y.push_back( TrimAge{period, Logging::Threshold{"proto.trim", &levels, jobject{{"default", "Trace"}}}, serialize(levels)} );
		}
		return y;
	}
	α Log::Keeps( const TrimAges& ages, const Proto::LogEntryFile& entry )ι->bool{
		return std::ranges::all_of( ages, [&]( let age ){ return age->Levels.ShouldLog( (ELogLevel)entry.level(), (ELogTags)entry.tags() ); } );
	}
	α Log::TrimMark( const TrimAges& ages )ι->uuid{
		vector<sv> texts;
		for( let age : ages )
			texts.push_back( age->Text );
		std::ranges::sort( texts );
		return Logging::GenerateId( Str::Join(texts, "\n") );
	}
}