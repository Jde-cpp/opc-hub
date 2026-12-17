#pragma once
#include <functional>
#include <span>
#include <jde/fwk/exceptions/IOException.h>

#define Φ Γ auto
namespace Jde::IO::Records{
	using Day = std::chrono::year_month_day;
	//<yyyy>/<m>/<d>, as the log's archive names a day.
	Φ DayDirectory( Day day )ι->fs::path;
	//Each day that has a directory under root, newest first, until visit returns true.  Throws when a directory can't be
	//listed, but for a year's or a month's that is gone by then, its days removed meanwhile.  With unlisted, a year's or a
	//month's that can't be listed goes to it instead, and the walk passes over its days.
	Φ Walk( const fs::path& root, SL sl, const std::function<bool( Day )>& visit, const std::function<void( IOException&& )>& unlisted={} )ε->void;
	//Every day under root whose directory holds fileName, oldest first:  the directory walk, so a read asked for a range of
	//days opens only those that are there.  A day whose file it can't tell of, in a directory it can't search say, is
	//among them, so a read that reaches it fails as it opens it.
	Φ Days( const fs::path& root, sv fileName, SRCE )ε->vector<Day>;
	Φ Days( const fs::path& root, std::span<const sv> fileNames, SRCE )ε->vector<Day>;//one of fileNames, for a file that has several forms.
	//Removes a day from root:  the files of fileNames it holds, then its day, month and year directories where that leaves
	//them empty, so a file of another name stays, and its directories with it.  The bytes removed, none when it held no
	//such file.  Throws, at Error, for a file that can't be removed.
	Φ RemoveDay( const fs::path& root, Day day, std::span<const sv> fileNames, SRCE )ε->optional<uint>;
}
#undef Φ