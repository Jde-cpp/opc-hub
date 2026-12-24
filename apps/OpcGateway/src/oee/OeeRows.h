#pragma once
#include <jde/oee/Engine.h>
#include <jde/oee/rules.h>
#include "../hist/HistRows.h"

//OEE's tables (opcGateway-meta.jsonnet, docs/oee/spec.md *Machines*, *Stops*, *Intervals*) as rows:  the selects the host and
//OeeMAwait make of the admin tables, and the statements the engine's sink writes its own two with.
namespace Jde::Opc::Gateway{
	using OeeMachinePK = uint32;
	using OeeSignalPK = uint32;
	namespace OeeTable{ constexpr sv Machines{ "oee_machines" }, Signals{ "oee_machine_signals" }, Stops{ "oee_stops" }, Intervals{ "oee_intervals" }, Reasons{ "oee_reasons" }, Codings{ "oee_codings" }, Lines{ "oee_lines" }, LineMembers{ "oee_line_members" }, Floors{ "oee_floors" }, FloorShapes{ "oee_floor_shapes" }; }

	struct OeeMachineRow final{
		OeeMachinePK Id;
		HistGroupPK Group;
		optional<uint32> Calendar;
		optional<Duration> IdealCycle;
		Duration SmallStop;
		optional<Duration> IdleTimeout;
		Duration Width;
		optional<TimePoint> Processed;//none until its create's live side has seeded it.
		string Name;
		string Slug;
		bool Deleted;
	};
	//Role is none for text ToRole doesn't know, and Running empty for json ParseRunning refuses:  a row the QL never wrote,
	//which the machine's validation then names.
	struct OeeSignalRow final{ OeeSignalPK Id; OeeMachinePK Machine; optional<Oee::ERole> Role; HistGroupNodePK Node; vector<Oee::StateValue> Running; Duration RatePeriod; };
	//The rows' signals, as the library takes them;  one with no role is left out.
	α ToSignals( const vector<OeeSignalRow>& rows )ι->vector<Oee::Signal>;
	α ToMachine( const OeeMachineRow& row, const vector<OeeSignalRow>& signals )ι->Oee::Machine;//as the figures take it.
	//The engine's rows not yet written, and the one still filling, after `rows`, the tables':  those over `span` that start at
	//or after the last's end, so a row written between the two reads is the table's.
	α AppendUnwritten( vector<Oee::Interval>& rows, const vector<Oee::Interval>& unwritten, Oee::Span span )ι->void;

	//oee_machines:  by key, or all;  deleted rows only when asked.
	struct OeeMachineFilter final{ optional<DB::Key> Key; bool IncludeDeleted{}; };
	α SelectOeeMachines( OeeMachineFilter filter={}, SRCE )ι->HistRowsAwait<OeeMachineRow>;
	//oee_machine_signals:  by row, by machine, or all.
	struct OeeSignalFilter final{ optional<OeeSignalPK> Id; optional<OeeMachinePK> Machine; };
	α SelectOeeSignals( OeeSignalFilter filter={}, SRCE )ι->HistRowsAwait<OeeSignalRow>;

	//The lines' two tables (spec *Lines*).  Level is none for text ToLevel doesn't know, a row the QL never wrote.
	using OeeLinePK = uint32;
	struct OeeLineRow final{ OeeLinePK Id; optional<Oee::ELevel> Level; optional<uint32> Calendar; string Name; string Slug; bool Deleted; };
	struct OeeLineMemberRow final{ uint32 Id; OeeLinePK Line; optional<OeeMachinePK> Machine; optional<OeeLinePK> MemberLine; uint32 Sort; };
	α SelectOeeLines( SRCE )ι->HistRowsAwait<OeeLineRow>;//every one, the deleted among them.
	α SelectOeeLineMembers( SRCE )ι->HistRowsAwait<OeeLineMemberRow>;//every one.
	//The gateway's lines as the library's rules and the reads take them, the members in their order, by sort then row.
	struct OeeLines final{
		vector<OeeLineRow> Lines;
		vector<OeeLineMemberRow> Members;
		α Find( OeeLinePK id )Ι->const OeeLineRow*;
		α Find( const DB::Key& key )Ι->const OeeLineRow*;//by id or slug.
		//`machines`:  their names, for the messages.  A line whose level isn't read is a Cell, the lowest.  `standing`:  without
		//the memberships of deleted lines, which a figure leaves out as it does a deleted machine, until the line's restore.
		α Graph( flat_map<uint32,string> machines={}, bool standing=false )Ι->Oee::Lines::Graph;
	};

	//The floor's two tables (docs/demo/spec.md *The floor*), as the library's rules take them:  by row, by line or by floor.
	//`runner`:  the transaction of a request's several mutations (#666), whose earlier writes the rows then hold.
	using OeeFloorPK = uint32;
	struct OeeFloorFilter final{ optional<OeeFloorPK> Id; optional<OeeLinePK> Line; };
	α SelectOeeFloors( OeeFloorFilter filter={}, sp<DB::ISqlRunner> runner={}, SRCE )ι->HistRowsAwait<Oee::Floors::Floor>;
	struct OeeFloorShapeFilter final{ optional<uint32> Id; optional<OeeFloorPK> Floor; };
	α SelectOeeFloorShapes( OeeFloorShapeFilter filter={}, sp<DB::ISqlRunner> runner={}, SRCE )ι->HistRowsAwait<Oee::Floors::Shape>;

	//An oee_codings row:  the coding, whose machine it is, and when it was made.
	struct OeeCodingRow final{ Oee::Coding Value; OeeMachinePK Machine; TimePoint Created; };

	//A time as the engine's tables hold it, UA ticks, and a machine's `processed`, a dateTime column, to the second.
	α OeeTicks( TimePoint t )ι->DB::Value;
	α OeeSecond( TimePoint t )ι->TimePoint;

	//What the sink writes, each for DS()->Execute.  The engine's rows carry no row id:  a stop is keyed by its machine and start.
	namespace OeeSql{
		constexpr uint IntervalsPerInsert{ 200 };//nine parameters a row, under SQL Server's 2100 a statement.
		α InsertIntervals( OeeMachinePK machine, std::span<const Oee::Interval> rows )ε->DB::Sql;//IntervalsPerInsert at most.
		α SetProcessed( OeeMachinePK machine, TimePoint processed )ε->DB::Sql;
		α BumpFloor( OeeFloorPK floor )ε->DB::Sql;//its version up by one.
		α InsertStop( OeeMachinePK machine, const Oee::Stop& stop )ε->DB::Sql;
		α UpdateStop( OeeMachinePK machine, const Oee::Stop& stop )ε->DB::Sql;//its finish, code and unknown, the row at its start.
		α DeleteStop( OeeMachinePK machine, TimePoint start )ε->DB::Sql;
		α ClearStopFinish( OeeMachinePK machine, TimePoint start )ε->DB::Sql;
		α DeleteStopsFrom( OeeMachinePK machine, TimePoint from )ε->DB::Sql;//start at or after.
		α DeleteIntervalsFrom( OeeMachinePK machine, TimePoint from )ε->DB::Sql;
		//A rebuild's (docs/oee/spec.md *Intervals*):  the rows that start in [from, to), and those a span touches.
		α DeleteStopsBetween( OeeMachinePK machine, TimePoint from, TimePoint to )ε->DB::Sql;
		α DeleteIntervalsBetween( OeeMachinePK machine, TimePoint from, TimePoint to )ε->DB::Sql;
		//The interval rows over `span`, by start:  start at or before its end and end after its start.  start, ms.
		α SelectIntervalsOver( OeeMachinePK machine, Oee::Span span )ε->DB::Sql;
		α SelectFirstIntervalOver( OeeMachinePK machine, Oee::Span span )ε->DB::Sql;//the least start of those, null for none.
		//The stop row over `at`:  its start before it and its finish null or after it.  start, finish, code, unknown, id.
		α SelectStopOver( OeeMachinePK machine, TimePoint at )ε->DB::Sql;
		//The stop rows over [from, to), by start:  start before `to` and finish null or after `from`.  SelectStopOver's columns.
		α SelectStopsOver( OeeMachinePK machine, TimePoint from, TimePoint to )ε->DB::Sql;
		α ToStop( const DB::Row& row )ι->Oee::Stop;//SelectStopOver's.
		α ToTime( const DB::Row& row, uint i )ι->TimePoint;//a cell of UA ticks.
		//What the reads sum (spec *Reads*):  the interval rows that overlap [span.Start, span.End), by start, whole.
		α SelectIntervalRows( OeeMachinePK machine, Oee::Span span )ε->DB::Sql;
		α ToInterval( const DB::Row& row )ι->Oee::Interval;//SelectIntervalRows'.
		α SelectReasons()ε->DB::Sql;//every reason, the deleted among them:  one keeps resolving.
		α ToReason( const DB::Row& row )ι->Oee::Reason;//SelectReasons'.
		α SelectReason( uint32 id )ε->DB::Sql;//SelectReasons' columns, then deleted.
		//The codings, by start:  a machine's that overlap [span.Start, span.End), the one at a start, or a row by its id.
		α SelectCodingsOver( OeeMachinePK machine, Oee::Span span )ε->DB::Sql;
		α SelectCodingAt( OeeMachinePK machine, TimePoint start )ε->DB::Sql;
		α SelectCoding( uint32 id )ε->DB::Sql;
		α ToCoding( const DB::Row& row )ι->OeeCodingRow;//the three selects'.
		//codeOee's and uncodeOee's:  the row's author and time are the caller's and now, never an argument's.
		α InsertCoding( OeeMachinePK machine, Oee::Span span, uint32 reason, sv comment, uint32 identity, sv userName, TimePoint now )ε->DB::Sql;
		α UpdateCoding( uint32 id, TimePoint finish, uint32 reason, sv comment, uint32 identity, sv userName, TimePoint now )ε->DB::Sql;
		α DeleteCoding( uint32 id )ε->DB::Sql;
		α CountCodings( uint32 reason )ε->DB::Sql;
		α ReasonsCoded( int64_t code )ε->DB::Sql;//oee_reason_id, name, deleted.
		α ReasonId( const DB::Key& key )ε->DB::Sql;
	}
}