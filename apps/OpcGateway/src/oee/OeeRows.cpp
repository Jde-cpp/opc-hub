#include "OeeRows.h"
#include <jde/db/generators/WhereClause.h>
#include <jde/opc/uatypes/DateTime.h>

#define let const auto
namespace Jde::Opc::Gateway{
	using std::chrono::milliseconds;
	constexpr ELogTags _tags{ (ELogTags)EOpcLogTags::Opc };

	Ω select( sv table, vector<string> columns, DB::WhereClause&& where, SL sl )ε->DB::Statement{
		let view = GetViewPtr( table );
		return DB::Statement{ {view->GetColumns(move(columns), sl)}, {view}, move(where) };
	}
	Ω name( sv table )ε->string{ return GetViewPtr( table )->SqlName(); }
	//ms is milliseconds and start UA ticks, a hundred nanoseconds.  The factor is a long parameter:  SQL Server makes ms an int,
	//and an int times the literal 10000 overflows from a 4-minute row.
	//`before`:  how a row's start compares to the span's end, < or <=.
	Ω intervalsOver( OeeMachinePK machine, Oee::Span span, sv columns, sv order, sv before="<=" )ε->DB::Sql{
		return { Ƒ("select {} from {} where oee_machine_id=? and start{}? and start+ms*?>?{}", columns, name(OeeTable::Intervals), before, order), {DB::Value{(uint)machine}, OeeTicks(span.End), DB::Value{(_int)10000}, OeeTicks(span.Start)} };
	}
	Ω fromMs( uint32 ms )ι->Duration{ return milliseconds{ ms }; }
	Ω toMs( Duration d )ι->uint32{ return (uint32)std::max<int64_t>( std::chrono::round<milliseconds>(d).count(), 0 ); }
	//A dateTime cell:  a time from a statement of the caller's, epoch seconds from a generated select on mysql and sqlite.
	Ω timeCell( const DB::Row& r, uint i )ι->optional<TimePoint>{
		if( r.IsNull(i) )
			return nullopt;
		return r[i].Type()==DB::EValue::Time ? r[i].get_time() : Chrono::Epoch()+std::chrono::seconds{ r[i].get_number<int64_t>() };
	}
	Ω machineRow( DB::Row&& r )->OeeMachineRow{
		let ideal = r.GetOpt<double>( 3 );
		let idle = r.GetOpt<uint32>( 5 );
		return {
			.Id = r.Get<uint32>( 0 ),
			.Group = r.Get<uint32>( 1 ),
			.Calendar = r.GetOpt<uint32>( 2 ),
			.IdealCycle = ideal ? Hist::ToDuration( *ideal ) : nullopt,
			.SmallStop = fromMs( r.Get<uint32>(4) ),
			.IdleTimeout = idle ? optional<Duration>{ fromMs(*idle) } : nullopt,
			.Width = fromMs( r.Get<uint32>(6) ),
			.Processed = timeCell( r, 7 ),
			.Name = r.TakeString( 8 ),
			.Slug = r.TakeString( 9 ),
			.Deleted = !r.IsNull( 10 )
		};
	}
	Ω signalRow( DB::Row&& r )->OeeSignalRow{
		OeeSignalRow y{ .Id=r.Get<uint32>(0), .Machine=r.Get<uint32>(1), .Role=Oee::ToRole(r.GetString(2)), .Node=r.Get<uint32>(3), .Running={}, .RatePeriod=fromMs(r.Get<uint32>(5)) };
		try{
			y.Running = Oee::ParseRunning( r.IsNull(4) ? jvalue{} : jvalue{r.GetString(4)} );
		}
		catch( const std::exception& e ){
			WARN( "oee_machine_signals row {}'s running isn't readable:  {}", y.Id, e.what() );
		}
		return y;
	}
	Ω lineRow( DB::Row&& r )->OeeLineRow{
		return { .Id=r.Get<uint32>(0), .Level=Oee::ToLevel(r.GetString(1)), .Calendar=r.GetOpt<uint32>(2), .Name=r.TakeString(3), .Slug=r.TakeString(4), .Deleted=!r.IsNull(5) };
	}
	Ω lineMemberRow( DB::Row&& r )->OeeLineMemberRow{
		return { .Id=r.Get<uint32>(0), .Line=r.Get<uint32>(1), .Machine=r.GetOpt<uint32>(2), .MemberLine=r.GetOpt<uint32>(3), .Sort=r.Get<uint32>(4) };
	}
	Ω floorRow( DB::Row&& r )->Oee::Floors::Floor{
		return { .Id=r.Get<uint32>(0), .LineId=r.Get<uint32>(1), .Width=r.Get<double>(2), .Height=r.Get<double>(3), .Grid=r.Get<double>(4), .Version=r.GetOpt<uint32>(5).value_or(0) };
	}
	Ω shapeRow( DB::Row&& r )->Oee::Floors::Shape{
		Oee::Floors::Shape y{ .Id=r.Get<uint32>(0), .FloorId=r.Get<uint32>(1), .Kind=Oee::Floors::ToKind(r.GetString(2)), .MachineId=r.GetOpt<uint32>(3), .MemberLineId=r.GetOpt<uint32>(4), .Points={} };
		try{
			y.Points = Oee::Floors::ParsePoints( jvalue{r.GetString(5)} );
		}
		catch( const std::exception& e ){
			WARN( "oee_floor_shapes row {}'s points aren't readable:  {}", y.Id, e.what() );
		}
		return y;
	}
	Ω ticks( const DB::Row& r, uint i )ι->TimePoint{ return UADateTime{ UA_DateTime{r.Get<int64_t>(i)} }.Time(); }
	constexpr sv _codingColumns{ "oee_coding_id, start, finish, oee_reason_id, comment, user_name, created, oee_machine_id" };
	Ω text( sv value )ι->DB::Value{ return value.empty() ? DB::Value{} : DB::Value{ string{value} }; }//the QL engine's rule:  an empty string is null.
}
namespace Jde::Opc{
	α Gateway::ToSignals( const vector<OeeSignalRow>& rows )ι->vector<Oee::Signal>{
		auto y = Reserve<Oee::Signal>( rows.size() );
		for( let& row : rows ){
			if( row.Role )
				y.push_back( {*row.Role, row.Node, row.Running, row.RatePeriod} );
		}
		return y;
	}
	α Gateway::ToMachine( const OeeMachineRow& row, const vector<OeeSignalRow>& signals )ι->Oee::Machine{
		let roles = ToSignals( signals );
		return { row.Id, row.Name, row.IdealCycle, row.SmallStop, Oee::HasCount(roles), Oee::MeasuresQuality(roles) };
	}
	α Gateway::AppendUnwritten( vector<Oee::Interval>& rows, const vector<Oee::Interval>& unwritten, Oee::Span span )ι->void{
		for( let& row : unwritten ){
			if( row.Width>Duration::zero() && row.Start<span.End && row.End()>span.Start && (rows.empty() || row.Start>=rows.back().End()) )
				rows.push_back( row );
		}
	}
	α Gateway::SelectOeeMachines( OeeMachineFilter filter, SL sl )ι->HistRowsAwait<OeeMachineRow>{
		let view = GetViewPtr( OeeTable::Machines );
		DB::WhereClause where;
		if( !filter.IncludeDeleted )
			where.Add( view->GetColumnPtr("deleted"), nullptr );
		if( filter.Key )
			where.Add( view->GetColumnPtr(filter.Key->IsPK() ? "oee_machine_id" : "slug"), filter.Key->IsPK() ? DB::Value{filter.Key->PK()} : DB::Value{filter.Key->NK()} );
		return { select(OeeTable::Machines, {"oee_machine_id", "hist_group_id", "calendar_id", "ideal_cycle", "small_stop", "idle_timeout", "width", "processed", "name", "slug", "deleted"}, move(where), sl), machineRow, sl };
	}
	α Gateway::SelectOeeSignals( OeeSignalFilter filter, SL sl )ι->HistRowsAwait<OeeSignalRow>{
		let view = GetViewPtr( OeeTable::Signals );
		DB::WhereClause where;
		if( filter.Id )
			where.Add( view->GetColumnPtr("oee_machine_signal_id"), (uint)*filter.Id );
		if( filter.Machine )
			where.Add( view->GetColumnPtr("oee_machine_id"), (uint)*filter.Machine );
		return { select(OeeTable::Signals, {"oee_machine_signal_id", "oee_machine_id", "role", "hist_group_node_id", "running", "rate_period"}, move(where), sl), signalRow, sl };
	}
	α Gateway::SelectOeeLines( SL sl )ι->HistRowsAwait<OeeLineRow>{
		return { select(OeeTable::Lines, {"oee_line_id", "level", "calendar_id", "name", "slug", "deleted"}, {}, sl), lineRow, sl };
	}
	α Gateway::SelectOeeLineMembers( SL sl )ι->HistRowsAwait<OeeLineMemberRow>{
		return { select(OeeTable::LineMembers, {"oee_line_member_id", "oee_line_id", "oee_machine_id", "member_line_id", "sort"}, {}, sl), lineMemberRow, sl };
	}
	α Gateway::SelectOeeFloors( OeeFloorFilter filter, sp<DB::ISqlRunner> runner, SL sl )ι->HistRowsAwait<Oee::Floors::Floor>{
		let view = GetViewPtr( OeeTable::Floors );
		DB::WhereClause where;
		if( filter.Id )
			where.Add( view->GetColumnPtr("oee_floor_id"), (uint)*filter.Id );
		if( filter.Line )
			where.Add( view->GetColumnPtr("oee_line_id"), (uint)*filter.Line );
		return { select(OeeTable::Floors, {"oee_floor_id", "oee_line_id", "width", "height", "grid", "version"}, move(where), sl), floorRow, move(runner), sl };
	}
	α Gateway::SelectOeeFloorShapes( OeeFloorShapeFilter filter, sp<DB::ISqlRunner> runner, SL sl )ι->HistRowsAwait<Oee::Floors::Shape>{
		let view = GetViewPtr( OeeTable::FloorShapes );
		DB::WhereClause where;
		if( filter.Id )
			where.Add( view->GetColumnPtr("oee_floor_shape_id"), (uint)*filter.Id );
		if( filter.Floor )
			where.Add( view->GetColumnPtr("oee_floor_id"), (uint)*filter.Floor );
		return { select(OeeTable::FloorShapes, {"oee_floor_shape_id", "oee_floor_id", "kind", "oee_machine_id", "member_line_id", "points"}, move(where), sl), shapeRow, move(runner), sl };
	}
	α Gateway::OeeLines::Find( OeeLinePK id )Ι->const OeeLineRow*{
		let p = std::ranges::find( Lines, id, &OeeLineRow::Id );
		return p==Lines.end() ? nullptr : &*p;
	}
	α Gateway::OeeLines::Find( const DB::Key& key )Ι->const OeeLineRow*{
		if( key.IsPK() )
			return Find( (OeeLinePK)key.PK() );
		let p = std::ranges::find( Lines, key.NK(), &OeeLineRow::Slug );
		return p==Lines.end() ? nullptr : &*p;
	}
	α Gateway::OeeLines::Graph( flat_map<uint32,string> machines, bool standing )Ι->Oee::Lines::Graph{
		Oee::Lines::Graph y{ .Lines={}, .Members={}, .Machines=move(machines) };
		for( let& line : Lines )
			y.Lines.push_back( {line.Id, line.Name, line.Level.value_or(Oee::ELevel::Cell)} );
		for( let& member : Members ){
			let line = standing && member.MemberLine ? Find( *member.MemberLine ) : nullptr;
			if( !line || !line->Deleted )
				y.Members.push_back( {member.Line, member.Machine, member.MemberLine} );
		}
		return y;
	}
	α Gateway::OeeTicks( TimePoint t )ι->DB::Value{ return DB::Value{ (_int)UADateTime{t}.UA() }; }
	α Gateway::OeeSecond( TimePoint t )ι->TimePoint{ return std::chrono::floor<std::chrono::seconds>( t ); }
namespace Gateway{
	α OeeSql::InsertIntervals( OeeMachinePK machine, std::span<const Oee::Interval> rows )ε->DB::Sql{
		string sql = Ƒ( "insert into {}( oee_machine_id, start, ms, run, stop, unknown, total, good, reject ) values", name(OeeTable::Intervals) );
		vector<DB::Value> params; params.reserve( rows.size()*9 );
		for( let& row : rows ){
			sql += params.empty() ? " ( ?, ?, ?, ?, ?, ?, ?, ?, ? )" : ", ( ?, ?, ?, ?, ?, ?, ?, ?, ? )";
			//Milliseconds that sum to the width:  what rounding leaves over goes to the longest of the three.
			let width = toMs( row.Width );
			std::array<uint32,3> times{ toMs(row.Run), toMs(row.Stop), toMs(row.Unknown) };
			auto& longest = *std::ranges::max_element( times );
			let others = times[0]+times[1]+times[2]-longest;
			longest = width>others ? width-others : 0;
			params.emplace_back( (uint)machine );
			params.push_back( OeeTicks(row.Start) );
			for( let ms : {width, times[0], times[1], times[2]} )
				params.emplace_back( (uint)ms );
			for( let count : {row.Total, row.Good, row.Reject} )
				params.emplace_back( count );
		}
		return { move(sql), move(params) };
	}
	α OeeSql::SetProcessed( OeeMachinePK machine, TimePoint processed )ε->DB::Sql{
		return { Ƒ("update {} set processed=? where oee_machine_id=?", name(OeeTable::Machines)), {DB::Value{DB::DBTimePoint{processed}}, DB::Value{(uint)machine}} };
	}
	α OeeSql::BumpFloor( OeeFloorPK floor )ε->DB::Sql{
		return { Ƒ("update {} set version=coalesce(version,0)+1 where oee_floor_id=?", name(OeeTable::Floors)), {DB::Value{(uint)floor}} };
	}
	α OeeSql::InsertStop( OeeMachinePK machine, const Oee::Stop& stop )ε->DB::Sql{
		return { Ƒ("insert into {}( oee_machine_id, start, finish, code, unknown ) values( ?, ?, ?, ?, ? )", name(OeeTable::Stops)),
			{DB::Value{(uint)machine}, OeeTicks(stop.Start), stop.End ? OeeTicks(*stop.End) : DB::Value{}, stop.Code ? DB::Value{(_int)*stop.Code} : DB::Value{}, DB::Value{stop.Unknown}} };
	}
	α OeeSql::UpdateStop( OeeMachinePK machine, const Oee::Stop& stop )ε->DB::Sql{
		return { Ƒ("update {} set finish=?, code=?, unknown=? where oee_machine_id=? and start=?", name(OeeTable::Stops)),
			{stop.End ? OeeTicks(*stop.End) : DB::Value{}, stop.Code ? DB::Value{(_int)*stop.Code} : DB::Value{}, DB::Value{stop.Unknown}, DB::Value{(uint)machine}, OeeTicks(stop.Start)} };
	}
	α OeeSql::DeleteStop( OeeMachinePK machine, TimePoint start )ε->DB::Sql{
		return { Ƒ("delete from {} where oee_machine_id=? and start=?", name(OeeTable::Stops)), {DB::Value{(uint)machine}, OeeTicks(start)} };
	}
	α OeeSql::ClearStopFinish( OeeMachinePK machine, TimePoint start )ε->DB::Sql{
		return { Ƒ("update {} set finish=null where oee_machine_id=? and start=?", name(OeeTable::Stops)), {DB::Value{(uint)machine}, OeeTicks(start)} };
	}
	α OeeSql::DeleteStopsFrom( OeeMachinePK machine, TimePoint from )ε->DB::Sql{
		return { Ƒ("delete from {} where oee_machine_id=? and start>=?", name(OeeTable::Stops)), {DB::Value{(uint)machine}, OeeTicks(from)} };
	}
	α OeeSql::DeleteIntervalsFrom( OeeMachinePK machine, TimePoint from )ε->DB::Sql{
		return { Ƒ("delete from {} where oee_machine_id=? and start>=?", name(OeeTable::Intervals)), {DB::Value{(uint)machine}, OeeTicks(from)} };
	}
	α OeeSql::DeleteStopsBetween( OeeMachinePK machine, TimePoint from, TimePoint to )ε->DB::Sql{
		return { Ƒ("delete from {} where oee_machine_id=? and start>=? and start<?", name(OeeTable::Stops)), {DB::Value{(uint)machine}, OeeTicks(from), OeeTicks(to)} };
	}
	α OeeSql::DeleteIntervalsBetween( OeeMachinePK machine, TimePoint from, TimePoint to )ε->DB::Sql{
		return { Ƒ("delete from {} where oee_machine_id=? and start>=? and start<?", name(OeeTable::Intervals)), {DB::Value{(uint)machine}, OeeTicks(from), OeeTicks(to)} };
	}
	α OeeSql::SelectIntervalsOver( OeeMachinePK machine, Oee::Span span )ε->DB::Sql{ return intervalsOver( machine, span, "start, ms", " order by start" ); }
	α OeeSql::SelectFirstIntervalOver( OeeMachinePK machine, Oee::Span span )ε->DB::Sql{ return intervalsOver( machine, span, "min(start)", {} ); }
	α OeeSql::SelectStopOver( OeeMachinePK machine, TimePoint at )ε->DB::Sql{
		return { Ƒ("select start, finish, code, unknown, oee_stop_id from {} where oee_machine_id=? and start<? and ( finish is null or finish>? )", name(OeeTable::Stops)), {DB::Value{(uint)machine}, OeeTicks(at), OeeTicks(at)} };
	}
	α OeeSql::SelectStopsOver( OeeMachinePK machine, TimePoint from, TimePoint to )ε->DB::Sql{
		return { Ƒ("select start, finish, code, unknown, oee_stop_id from {} where oee_machine_id=? and start<? and ( finish is null or finish>? ) order by start", name(OeeTable::Stops)), {DB::Value{(uint)machine}, OeeTicks(to), OeeTicks(from)} };
	}
	α OeeSql::ToStop( const DB::Row& r )ι->Oee::Stop{
		return { .Start=ticks(r, 0), .End=r.IsNull(1) ? nullopt : optional<TimePoint>{ticks(r, 1)}, .Code=r.GetOpt<int64_t>(2), .Unknown=r.GetBit(3), .Id=r.Get<uint32>(4) };
	}
	α OeeSql::ToTime( const DB::Row& r, uint i )ι->TimePoint{ return ticks( r, i ); }
	α OeeSql::SelectIntervalRows( OeeMachinePK machine, Oee::Span span )ε->DB::Sql{
		return intervalsOver( machine, span, "start, ms, run, stop, unknown, total, good, reject", " order by start", "<" );
	}
	α OeeSql::ToInterval( const DB::Row& r )ι->Oee::Interval{
		return { .Start=ticks(r, 0), .Width=fromMs(r.Get<uint32>(1)), .Run=fromMs(r.Get<uint32>(2)), .Stop=fromMs(r.Get<uint32>(3)), .Unknown=fromMs(r.Get<uint32>(4)), .Total=r.Get<double>(5), .Good=r.Get<double>(6), .Reject=r.Get<double>(7) };
	}
	α OeeSql::SelectReasons()ε->DB::Sql{
		return { Ƒ("select oee_reason_id, name, category, code, deleted from {}", name(OeeTable::Reasons)) };
	}
	α OeeSql::SelectReason( uint32 id )ε->DB::Sql{
		return { Ƒ("select oee_reason_id, name, category, code, deleted from {} where oee_reason_id=?", name(OeeTable::Reasons)), {DB::Value{(uint)id}} };
	}
	α OeeSql::ToReason( const DB::Row& r )ι->Oee::Reason{
		return { .Id=r.Get<uint32>(0), .Name=r.GetString(1), .Category=Oee::ToCategory(r.GetString(2)).value_or(Oee::ECategory::Unplanned), .Code=r.GetOpt<int64_t>(3) };
	}
	α OeeSql::SelectCodingsOver( OeeMachinePK machine, Oee::Span span )ε->DB::Sql{
		return { Ƒ("select {} from {} where oee_machine_id=? and start<? and finish>? order by start", _codingColumns, name(OeeTable::Codings)), {DB::Value{(uint)machine}, OeeTicks(span.End), OeeTicks(span.Start)} };
	}
	α OeeSql::SelectCodingAt( OeeMachinePK machine, TimePoint start )ε->DB::Sql{
		return { Ƒ("select {} from {} where oee_machine_id=? and start=?", _codingColumns, name(OeeTable::Codings)), {DB::Value{(uint)machine}, OeeTicks(start)} };
	}
	α OeeSql::SelectCoding( uint32 id )ε->DB::Sql{
		return { Ƒ("select {} from {} where oee_coding_id=?", _codingColumns, name(OeeTable::Codings)), {DB::Value{(uint)id}} };
	}
	α OeeSql::ToCoding( const DB::Row& r )ι->OeeCodingRow{
		return { .Value={.Id=r.Get<uint32>(0), .Start=ticks(r, 1), .End=ticks(r, 2), .ReasonId=r.Get<uint32>(3), .Comment=r.GetString(4), .UserName=r.GetString(5)}, .Machine=r.Get<uint32>(7), .Created=timeCell(r, 6).value_or(TimePoint{}) };
	}
	α OeeSql::InsertCoding( OeeMachinePK machine, Oee::Span span, uint32 reason, sv comment, uint32 identity, sv userName, TimePoint now )ε->DB::Sql{
		return { Ƒ("insert into {}( oee_machine_id, start, finish, oee_reason_id, comment, identity_id, user_name, created ) values( ?, ?, ?, ?, ?, ?, ?, ? )", name(OeeTable::Codings)),
			{DB::Value{(uint)machine}, OeeTicks(span.Start), OeeTicks(span.End), DB::Value{(uint)reason}, text(comment), DB::Value{(uint)identity}, DB::Value{string{userName}}, DB::Value{DB::DBTimePoint{now}}} };
	}
	α OeeSql::UpdateCoding( uint32 id, TimePoint finish, uint32 reason, sv comment, uint32 identity, sv userName, TimePoint now )ε->DB::Sql{
		return { Ƒ("update {} set finish=?, oee_reason_id=?, comment=?, identity_id=?, user_name=?, created=? where oee_coding_id=?", name(OeeTable::Codings)),
			{OeeTicks(finish), DB::Value{(uint)reason}, text(comment), DB::Value{(uint)identity}, DB::Value{string{userName}}, DB::Value{DB::DBTimePoint{now}}, DB::Value{(uint)id}} };
	}
	α OeeSql::DeleteCoding( uint32 id )ε->DB::Sql{
		return { Ƒ("delete from {} where oee_coding_id=?", name(OeeTable::Codings)), {DB::Value{(uint)id}} };
	}
	α OeeSql::CountCodings( uint32 reason )ε->DB::Sql{
		return { Ƒ("select count(*) from {} where oee_reason_id=?", name(OeeTable::Codings)), {DB::Value{(uint)reason}} };
	}
	α OeeSql::ReasonsCoded( int64_t code )ε->DB::Sql{
		return { Ƒ("select oee_reason_id, name, deleted from {} where code=?", name(OeeTable::Reasons)), {DB::Value{(_int)code}} };
	}
	α OeeSql::ReasonId( const DB::Key& key )ε->DB::Sql{
		return { Ƒ("select oee_reason_id from {} where {}=?", name(OeeTable::Reasons), key.IsPK() ? "oee_reason_id" : "slug"), {DB::Value::FromKey(key)} };
	}
}}