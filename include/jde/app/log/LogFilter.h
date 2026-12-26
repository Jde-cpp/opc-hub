#pragma once
#include <jde/ql/types/TableQL.h>
#include <jde/app/usings.h>

namespace Jde::App{
	//A line as LogFilter reads it:  one ArchiveQuery stored, or one just logged, which the AppServer's SubscribeLog matches.
	struct LogLine{
		LogLine( TimePoint time, ELogLevel level, ELogTags tags, uint32 line, UserPK user, ProgramPK appPK, ProgInstPK instancePK )ι:
			Time{ time }, Level{ level }, Tags{ tags }, Line{ line }, User{ user }, AppPK{ appPK }, InstancePK{ instancePK }{}
		β TemplateId()Ι->uuid=0;
		β Text()Ι->string=0;//its template.
		β Message()Ι->string=0;
		β Args()Ι->vector<string> =0;
		β FileId()Ι->uuid=0;
		β File()Ι->string=0;
		β FunctionId()Ι->uuid=0;
		β Function()Ι->string=0;

		TimePoint Time;
		ELogLevel Level;
		ELogTags Tags;
		uint32 Line;
		UserPK User;
		ProgramPK AppPK;//0 for a line this process wrote itself, as InstancePK.
		ProgInstPK InstancePK;
	protected:
		~LogLine()=default;
	};

	//The one reading of a `logs` filter, so a subscription delivers the lines the query with the same filter would find.
	struct LogFilter final{
		LogFilter()ι=default;
		LogFilter( const QL::Filter& filter, SRCE )ε;//throws a BadRequest for a name that is no level or no tag.
		LogFilter( const QL::TableQL& q, SRCE )ε;//its file's, function's and user's filters too.
		α Test( const LogLine& line )Ι->bool;
		α MinLevel()Ι->optional<ELogLevel>;//the lowest it keeps, none where it keeps no level.
		α Tags()Ι->ELogTags;//a line needs any one of them:  All where it names none.
	private:
		QL::Filter _filter;//levels and tags as numbers, a sub-table's columns as "file.name".
	};
}