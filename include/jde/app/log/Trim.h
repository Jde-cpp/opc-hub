#pragma once
#include <jde/fwk/chrono.h>
#include <jde/fwk/log/LogLevels.h>
#include <jde/app/proto/Log.pb.h>
#include <jde/app/usings.h>

namespace Jde::App::Log{
	//One age of /logging/proto/trim and the levels a day past it keeps:  a logger's `tags` shape, matched as a logger's is, but
	//with no default it keeps every entry it doesn't name.
	struct TrimAge final{
		Chrono::Period Age;
		Logging::Threshold Levels;
		string Text;//the levels as the settings give them, which TrimMark names them by.
	};
	//trim's ages.  Throws for an age, a tag or a level that can't be read:  the rest could drop what it was to keep.
	α ParseTrim( const jobject& settings )ε->vector<TrimAge>;

	using TrimAges = vector<const TrimAge*>;//those a day is past.
	α Keeps( const TrimAges& ages, const Proto::LogEntryFile& entry )ι->bool;//every one of them does, so a later age restores nothing.
	//What an archive's Trimmed holds:  the levels of ages, in any order, and not the ages, so one that changes alone rewrites no day.
	α TrimMark( const TrimAges& ages )ι->uuid;
}