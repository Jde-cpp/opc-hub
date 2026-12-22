#include <jde/calendar/server/CalendarMAwait.h>
#include <jde/fwk/exceptions/refuse.h>
#include <jde/db/IDataSource.h>
#include <jde/db/meta/AppSchema.h>
#include <jde/db/meta/Table.h>
#include <jde/ql/ops/MutationAwait.h>
#include <jde/calendar/validation.h>
#include "../rows.h"
#include "reads.h"

#define let const auto

namespace Jde{
	constexpr ELogTags _tags{ ELogTags::App };

	namespace Calendar::Server{
		using QL::EMutationQL;
		using namespace CalendarTable;

		Ω isDeleted( const jvalue& row )ι->bool{
			let p = row.is_object() ? row.get_object().if_contains( "deleted" ) : nullptr;
			return p && !p->is_null();
		}
		Ω live( const jarray& rows )ι->jarray{
			jarray y;
			for( let& r : rows ){
				if( !isDeleted(r) )
					y.push_back( r );
			}
			return y;
		}
		Ω find( jarray& rows, uint32 id )ι->jobject*{
			for( auto& r : rows ){
				if( r.is_object() && Json::FindNumber<uint32>(r.get_object(), "id")==id )
					return &r.get_object();
			}
			return nullptr;
		}
		//Takes the row of `id` out, true when it was there.
		Ω removeRow( jarray& rows, uint32 id )ι->bool{
			let p = std::remove_if( rows.begin(), rows.end(), [id]( const jvalue& v ){ return Json::FindNumber<uint32>(v.get_object(), "id")==id; } );
			let found = p!=rows.end();
			rows.erase( p, rows.end() );
			return found;
		}
		Ω merge( jobject& row, const jobject& args )ι->void{
			for( let& [key,value] : args )
				row[key] = value;
		}
		Ω rowId( const QL::MutationQL& m, SL sl )ε->uint32{
			let id = m.FindId<uint32>();
			REFUSE_IF( !id, "'{}' needs the row's id.", m.CommandName );
			return *id;
		}
		Ω requireParent( const QL::MutationQL& m, sv name, SL sl )ε->uint32{
			let p = m.FindPtr<jvalue>( name );
			REFUSE_IF( !p || p->is_null(), "{} is required, the parent row's id.", name );
			let id = p->try_to_number<uint32>();
			REFUSE_IF( !id, "{} is a row's id, not {}.", name, serialize(*p) );
			return *id;
		}
		//How a calendars mutation names its row, as the stock update keys one:  id, else name, else slug.
		Ω calendarFilter( const QL::MutationQL& m, SL sl )ε->string{
			if( let id = m.FindId<uint32>(); id )
				return Ƒ( "id:{}", *id );
			for( sv key : {"name", "slug"} ){
				if( let p = m.FindPtr<jstring>(key); p )
					return Ƒ( "{}:{}", key, serialize(*p) );
			}
			REFUSE( "'{}' needs the row's id.", m.CommandName );
		}
		//The one row a select by key answered, or NotFound.
		Ω one( jvalue&& result, sv what, sv key, SL sl )ε->jobject{
			auto rows = result.is_array() ? move(result.get_array()) : jarray{};
			THROW_IFX( rows.empty(), Exception(sl, {EHttpStatus::NotFound}, "{} {} not found.", what, key) );
			return Json::AsObject( rows.front(), sl );
		}
		//A column the stock op would type as a whole number, from the merged row:  a refusal here names the column where the engine's
		//would not, and keeps the value inside what the library's row types hold, so its own messages follow.
		Ω wholeNumber( const jobject& row, sv key, sv what, uint32 max, SL sl )ε->void{
			let p = row.if_contains( key );
			REFUSE_IF( !p || p->is_null(), "{} is required, {}.", key, what );
			let n = p->try_to_number<uint32>();
			REFUSE_IF( !n || *n>max, "{} is {}, not {}.", key, what, serialize(*p) );
		}
		//dayStart as the arguments name it, else `fallback`.
		Ω namedDayStart( const jobject& args, uint fallback, SL sl )ε->uint{
			if( !args.contains("dayStart") )
				return fallback;
			wholeNumber( args, "dayStart", "minutes after local midnight", UINT16_MAX, sl );
			return Json::AsNumber<uint>( args, "dayStart", sl );
		}
		Ω requireName( const jobject& row, SL sl )ε->void{
			let p = row.if_contains( "name" );
			REFUSE_IF( !p || !p->is_string() || p->get_string().empty(), "name is required." );
		}
		Ω iso( TimePoint t )ι->jvalue{ return jvalue{ ToIsoString<seconds>(t) }; }
		Ω day( TimePoint t, const Schedule& c )ι->string{ return std::format( "{:%F}", c.DayOf(t) ); }

		//The natural key (calendarId, effective) as the database can't say it:  a second null, which MySQL's and sqlite's unique
		//indexes let through and SQL Server's refuses naming itself, and a date a soft-deleted pattern still holds, whose refusal
		//would otherwise name the index.  `all` is every pattern of the calendar, deleted ones among them;  `row` the pattern as it
		//would be.  A deleted pattern holds its date and its null alike until its purge.
		Ω checkEffective( const jarray& all, const jobject& row, const Schedule& c, SL sl )ε->void{
			let id = Json::FindNumber<uint32>( row, "id" ).value_or( 0 );
			let effective = findTime( row, "effective", sl );
			for( let& v : all ){
				let& other = Json::AsObject( v, sl );
				let otherId = Json::FindNumber<uint32>( other, "id" ).value_or( 0 );
				let deleted = isDeleted( v );
				if( otherId==id || findTime(other, "effective", sl)!=effective )
					continue;
				if( !effective )
					REFUSE( "Calendar '{}' already has a first pattern, {}{}", c.Name(), otherId, deleted ? ", deleted:  purge it to make another the first, or restore it." : ":  one pattern has no effective date, in effect from the beginning of time;  give this one the date it takes effect." );
				REFUSE( "Calendar '{}' already has a pattern effective {}, {}{}.", c.Name(), day(*effective, c), otherId, deleted ? ", deleted:  purge it to reuse the date, or restore it" : "" );
			}
		}
		Ω pattern( const Schedule& c, uint32 id, SL sl )ε->const Pattern&{
			let p = std::ranges::find_if( c.Patterns(), [id]( const Pattern& p ){ return p.Id==id; } );
			THROW_IFSL( p==c.Patterns().end(), "Pattern {} is not among calendar {}'s.", id, c.Id() );
			return *p;
		}
		//The row a create of a pattern or a shift would leave:  the columns' defaults under `columns`.  Its id is 0, the sequence's to
		//give:  a caller's would pass for the row it names.
		Ω newPattern( uint32 calendarId, const jobject& columns )ε->jobject{
			jobject row{ {"cycleDays", 7}, {"effective", nullptr}, {"cycleStart", nullptr} };
			merge( row, columns );
			row["id"] = 0; row["calendarId"] = calendarId;
			return row;
		}
		Ω newShift( uint32 patternId, const jobject& columns )ε->jobject{
			jobject row{ {"name", ""}, {"days", nullptr}, {"start", nullptr}, {"minutes", nullptr}, {"breaks", nullptr} };
			merge( row, columns );
			row["id"] = 0; row["calendarPatternId"] = patternId;
			return row;
		}
		Ω checkCycleDays( const jobject& row, SL sl )ε->void{ wholeNumber( row, "cycleDays", "the cycle's length in days", 255, sl ); }
		Ω checkShiftColumns( const jobject& row, SL sl )ε->void{
			requireName( row, sl );
			wholeNumber( row, "days", "a bitmask of the cycle days the shift runs", UINT32_MAX, sl );
			wholeNumber( row, "start", "minutes after the production day's start", UINT16_MAX, sl );
			wholeNumber( row, "minutes", "the shift's length in minutes", UINT16_MAX, sl );
		}
		//A pattern's own rules, from a schedule of the row alone:  an update of a deleted pattern is checked too, in effect or not.
		Ω checkPattern( const jobject& calendar, const jobject& row, const jarray& shifts, SL sl )ε->void{
			ValidatePattern( Schedule{calendar, jarray{row}, shifts, jarray{}, sl}.Patterns().front(), sl );
		}
		//`patterns`:  those in effect once the row is written.
		Ω checkSeams( const jobject& calendar, const jarray& patterns, const jarray& shifts, SL sl )ε->void{
			ValidateSeams( Schedule{calendar, patterns, shifts, jarray{}, sl}, sl );
		}
		//The stock op of `command`, in the caller's transaction or, with none, on its own:  no QL, so nothing routes it back here.
		Ω stock( sp<DB::ITransaction> transaction, sv command, jobject args, const vector<sp<DB::AppSchema>>& schemas, const QL::Creds& creds, SL sl )ε->QL::MutationAwait{
			return QL::MutationAwait{ move(transaction), QL::MutationQL{string{command}, move(args), ms<jobject>(), nullopt, true, schemas, false}, creds, sl };
		}
		//The first row a create answers, which has its id.
		Ω createdRow( jvalue& result, sv command, SL sl )ε->jobject&{
			auto row = result.is_array() && result.get_array().size() ? result.get_array()[0].if_object() : nullptr;
			THROW_IFSL( !row || !Json::FindNumber<uint32>(*row, "id").value_or(0), "'{}' answered no id:  {}", command, serialize(result) );
			return *row;
		}
		//The order to re-anchor patterns in.  The unique (calendar_id, effective) applies row by row, and a move of a whole number of days
		//lands a date on the one the next pattern still holds.  Days keep their order, so a row moving later can only meet another moving
		//later:  those go from the last back, then the rest from the first on.
		Ω reanchorOrder( const jarray& patterns, const Schedule& before, const Schedule& after, SL sl )ε->vector<const jobject*>{
			vector<const jobject*> y;
			for( let& v : patterns )
				y.push_back( &Json::AsObject(v, sl) );
			let effective = [&]( const jobject* p ){ return findTime( *p, "effective", sl ); };
			std::ranges::sort( y, {}, effective );
			let rest = std::ranges::stable_partition( y, [&]( const jobject* p ){ let t = effective( p ); return t && ReanchorDay(*t, before, after)>*t; } );
			std::reverse( y.begin(), rest.begin() );
			return y;
		}
		//One row's rewrite under new settings:  its id and the columns that move, empty when none does.
		Ω rewrite( const jobject& row, std::initializer_list<sv> keys, const auto& reanchor, SL sl )ε->jobject{
			jobject set;
			for( sv key : keys ){
				if( let t = findTime(row, key, sl); t && reanchor(*t)!=*t )
					set[key] = iso( reanchor(*t) );
			}
			if( set.size() )
				set["id"] = Json::AsNumber<uint32>( row, "id", sl );
			return set;
		}
		//What the admin entered stays put:  a production day's start names the same day under the new settings.  Every row, deleted
		//ones too, so a restore comes back right.
		Ω reanchorPatterns( const jarray& patterns, const Schedule& before, const Schedule& after, SL sl )ε->vector<jobject>{
			vector<jobject> y;
			for( let p : reanchorOrder(patterns, before, after, sl) ){
				if( auto set = rewrite(*p, {"effective", "cycleStart"}, [&]( TimePoint t ){ return ReanchorDay(t, before, after); }, sl); set.size() )
					y.push_back( move(set) );
			}
			return y;
		}
		//An exception's bound stays the same wall-clock time in the new zone.
		Ω reanchorExceptions( const jarray& exceptions, const Schedule& before, const Schedule& after, SL sl )ε->vector<jobject>{
			vector<jobject> y;
			for( let& v : exceptions ){
				if( auto set = rewrite(Json::AsObject(v, sl), {"start", "finish"}, [&]( TimePoint t ){ return ReanchorLocal(t, before, after); }, sl); set.size() )
					y.push_back( move(set) );
			}
			return y;
		}
		//Which mutations need the calendar's rows:  the checks and the side effects below.
		Ω needsRows( const QL::MutationQL& m )ι->bool{
			using enum EMutationQL;
			let table = m.TableName();
			if( table==Calendars )
				return m.Type==Purge || (m.Type==Update && (m.Args.contains("timeZone") || m.Args.contains("dayStart")));
			if( table==Patterns )
				return true;
			if( table==Shifts )
				return m.Type!=Purge;
			return m.Type==Create || m.Type==Update;
		}
	}

	α Calendar::Server::CalendarMAwait::IsApplicable( const QL::MutationQL& m )ι->bool{
		using enum EMutationQL;
		if( m.CommandName==CopyCommand )
			return true;
		let table = m.TableName();
		if( table==Shifts )
			return m.Type==Create || m.Type==Update || m.Type==Purge;
		return (table==Calendars || table==Patterns || table==Exceptions) && (m.Type==Create || m.Type==Update || m.Type==Delete || m.Type==Restore || m.Type==Purge);
	}

	//One coroutine for the reads, the checks and the rights, and one within it for the writes, stock MutationAwaits all.
	α Calendar::Server::CalendarMAwait::Query()ι->TAwait<jvalue>::Task{
		try{
			using enum EMutationQL;
			let sl = _sl;//REFUSE's.
			let type = _query.Type;
			let table = _query.TableName();
			_query.DBTable->Authorize( QL::StockRights(type), UserPK(), sl );//asked first:  a validation message never precedes a refusal, and a purge's children go before its statement.
			_query.CheckVariables( _sl );//the stock op's check, which comes after those children.
			let args = _query.ExtrapolateVariables();

			//The parent chain up to the calendar, then its rows.
			Rows rows;
			optional<uint32> calendarId, patternId;//a pattern's or a shift's parent.
			optional<Schedule> before;//the calendar as it is, live rows only:  the zone and day start the arguments are read under.
			if( needsRows(_query) ){
				string filter;
				if( table==Calendars ){
					if( type==Purge )
						rowId( _query, _sl );//the stock purge takes an id alone, and the children go before it.
					filter = calendarFilter( _query, _sl );
				}
				else{
					if( table==Patterns ){
						if( type==Create )
							calendarId = requireParent( _query, "calendarId", _sl );
						else
							patternId = rowId( _query, _sl );
					}
					else if( table==Shifts ){
						if( type==Create )
							patternId = requireParent( _query, "calendarPatternId", _sl );
						else{
							let shiftId = rowId( _query, _sl );
							let shift = one( co_await SystemRead(Ƒ("calendarShifts( id:{} ){{ id calendarPatternId }}", shiftId), _ql, _sl), "Shift", std::to_string(shiftId), _sl );
							patternId = Json::AsNumber<uint32>( shift, "calendarPatternId", _sl );
						}
					}
					else if( type==Create )
						calendarId = requireParent( _query, "calendarId", _sl );
					else{
						let exceptionId = rowId( _query, _sl );
						let exception = one( co_await SystemRead(Ƒ("calendarExceptions( id:{} ){{ id calendarId }}", exceptionId), _ql, _sl), "Exception", std::to_string(exceptionId), _sl );
						calendarId = Json::AsNumber<uint32>( exception, "calendarId", _sl );
					}
					if( patternId && !calendarId ){
						let pattern = one( co_await SystemRead(Ƒ("calendarPatterns( id:{} ){{ id calendarId }}", *patternId), _ql, _sl), "Pattern", std::to_string(*patternId), _sl );
						calendarId = Json::AsNumber<uint32>( pattern, "calendarId", _sl );
					}
					filter = Ƒ( "id:{}", *calendarId );
				}
				rows.Calendar = one( co_await SystemRead(Ƒ("calendars( {} ){{ id name slug timeZone dayStart }}", filter), _ql, _sl), "Calendar", filter, _sl );
				calendarId = Json::AsNumber<uint32>( rows.Calendar, "id", _sl );
				co_await ReadChildren( *calendarId, false, _ql, rows, _sl );
				before.emplace( rows.Calendar, live(rows.Patterns), rows.Shifts, live(rows.Exceptions), _sl );
			}

			//The checks, on the row as it would be.  `spelled`:  the columns rewritten here, a time read in the calendar's zone, a
			//date moved to its production day's start, breaks sent as an array, which the result carries over what the caller sent.
			jobject spelled;
			if( table==Calendars ){
				if( type==Create ){
					let zone = _query.FindPtr<jstring>( "timeZone" );
					REFUSE_IF( !zone, "timeZone is required, an IANA name such as America/New_York." );
					ValidateCalendar( *zone, namedDayStart(args, 0, _sl), _sl );
				}
				else if( type==Update && before ){
					let zone = _query.FindPtr<jstring>( "timeZone" );
					REFUSE_IF( !zone && args.contains("timeZone"), "timeZone is an IANA name such as America/New_York, not {}.", serialize(args.at("timeZone")) );
					ValidateCalendar( zone ? sv{*zone} : before->Zone().name(), namedDayStart(args, (uint)before->DayStartMinutes().count(), _sl), _sl );
				}
			}
			else if( table==Patterns && type!=Purge ){
				for( sv key : {"effective", "cycleStart"} ){
					if( let t = FindTimeArg(_query, key, *before, _sl); t )
						spelled[key] = iso( before->Normalize(*t) );
				}
				auto patterns = live( rows.Patterns );//in effect once the row is written.
				jobject row;//the pattern as it would be.
				if( type==Create ){
					auto columns = args;
					merge( columns, spelled );
					row = newPattern( *calendarId, columns );
					patterns.push_back( row );
				}
				else{
					let p = find( rows.Patterns, *patternId );
					THROW_IFX( !p, Exception(_sl, {EHttpStatus::NotFound}, "Pattern {} not found.", *patternId) );
					row = *p;
					let wasLive = find( patterns, *patternId )!=nullptr;
					if( type==Delete ){
						REFUSE_IF( wasLive && patterns.size()==1, "Pattern {} is calendar '{}'s only pattern:  a calendar always has one in effect, so add the next before deleting it.", *patternId, before->Name() );
						removeRow( patterns, *patternId );
					}
					else if( type==Update ){
						merge( row, args ); merge( row, spelled );
						row["calendarId"] = *calendarId;//not updateable, which the stock op refuses:  a row of another calendar is in no schedule of this one.
						if( auto q = find(patterns, *patternId); q )
							*q = row;
					}
					else if( !wasLive )//a restore.
						patterns.push_back( row );
				}
				checkCycleDays( row, _sl );
				if( type==Create || type==Restore || (type==Update && args.contains("effective")) )
					checkEffective( rows.Patterns, row, *before, _sl );
				if( type!=Delete )
					checkPattern( rows.Calendar, row, rows.Shifts, _sl );
				checkSeams( rows.Calendar, patterns, rows.Shifts, _sl );
			}
			else if( table==Patterns ){//a purge:  a live pattern's joins its neighbours, as a delete's does.
				auto patterns = live( rows.Patterns );
				if( removeRow(patterns, *patternId) )
					checkSeams( rows.Calendar, patterns, rows.Shifts, _sl );
			}
			else if( table==Shifts && type!=Purge ){
				if( let b = _query.FindPtr<jvalue>("breaks"); b && b->is_array() )
					spelled["breaks"] = serialize( *b );
				auto shifts = rows.Shifts;
				jobject row;
				if( type==Create ){
					auto columns = args;
					merge( columns, spelled );
					row = newShift( *patternId, columns );
					shifts.push_back( row );
				}
				else{
					let s = find( shifts, rowId(_query, _sl) );
					THROW_IFX( !s, Exception(_sl, {EHttpStatus::NotFound}, "Shift {} not found.", rowId(_query, _sl)) );
					merge( *s, args ); merge( *s, spelled );
					row = *s;
				}
				checkShiftColumns( row, _sl );
				auto patterns = live( rows.Patterns );
				let inEffect = find( patterns, *patternId )!=nullptr;
				if( !inEffect ){//a deleted pattern's shift is checked against its own pattern alone:  it meets no seam until its restore.
					let p = find( rows.Patterns, *patternId );
					THROW_IFX( !p, Exception(_sl, {EHttpStatus::NotFound}, "Pattern {} not found.", *patternId) );
					patterns.push_back( *p );
				}
				Schedule after{ rows.Calendar, patterns, shifts, jarray{}, _sl };
				ValidatePattern( pattern(after, *patternId, _sl), _sl );
				if( inEffect )
					ValidateSeams( after, _sl );
			}
			else if( table==Exceptions && (type==Create || type==Update) ){
				for( sv key : {"start", "finish"} ){
					if( let t = FindTimeArg(_query, key, *before, _sl); t )
						spelled[key] = iso( *t );
				}
				jobject row;
				if( type==Create )
					row = jobject{ {"id", 0}, {"calendarId", *calendarId}, {"name", ""}, {"start", nullptr}, {"finish", nullptr}, {"isOpen", false} };
				else{
					let e = find( rows.Exceptions, rowId(_query, _sl) );
					THROW_IFX( !e, Exception(_sl, {EHttpStatus::NotFound}, "Exception {} not found.", rowId(_query, _sl)) );
					row = *e;
				}
				merge( row, args ); merge( row, spelled );
				requireName( row, _sl );
				let start = findTime( row, "start", _sl ), finish = findTime( row, "finish", _sl );
				REFUSE_IF( !start || !finish, "start and finish are required:  the range's bounds, as local times in {} or with Z or an offset.", before->Zone().name() );
				ValidateException( Override{ 0, *calendarId, string{Json::FindDefaultSV(row, "name")}, *start, *finish, Json::FindBool(row, "isOpen").value_or(false) }, _sl );
			}
			for( let& [key,value] : spelled )
				_query.Args[key] = value;

			vector<jobject> patternMoves, exceptionMoves;
			if( table==Calendars && type==Update && before ){
				auto settings = rows.Calendar;
				merge( settings, args );
				Schedule after{ settings, jarray{}, jarray{}, jarray{}, _sl };
				if( &before->Zone()!=&after.Zone() || before->DayStartMinutes()!=after.DayStartMinutes() ){
					patternMoves = reanchorPatterns( rows.Patterns, *before, after, _sl );
					exceptionMoves = reanchorExceptions( rows.Exceptions, *before, after, _sl );
				}
			}
			//The side effects run as the caller:  their tables' rights asked before the first write, so a refusal costs no transaction.
			let authorize = [&]( sv child, EMutationQL op, bool writes ){
				if( writes )
					_query.DBTable->Schema->GetTable( string{child}, sl ).Authorize( QL::StockRights(op), UserPK(), sl );
			};
			let createsCalendar = type==Create && table==Calendars;
			let purgesCalendar = type==Purge && table==Calendars;
			let purgesShifts = purgesCalendar ? rows.Shifts.size()>0 : type==Purge && table==Patterns && std::ranges::any_of( rows.Shifts, [&]( const jvalue& s ){ return Json::FindNumber<uint32>(Json::AsObject(s, sl), "calendarPatternId")==*patternId; } );
			authorize( Patterns, Create, createsCalendar );
			authorize( Patterns, Update, patternMoves.size()>0 );
			authorize( Exceptions, Update, exceptionMoves.size()>0 );
			authorize( Exceptions, Purge, purgesCalendar && rows.Exceptions.size()>0 );
			authorize( Patterns, Purge, purgesCalendar && rows.Patterns.size()>0 );
			authorize( Shifts, Purge, purgesShifts );

			//The writes, in one transaction when there are several.
			jvalue y;
			auto write = [&]( sp<DB::ITransaction> transaction )->AnyVoidTask{
				auto run = [&]( sv command, jobject args ){ return stock( transaction, command, move(args), _ql->Schemas(), _creds, _sl ); };
				let purge = [&]( sv command, const jvalue& row ){ return run( command, {{"id", Json::AsNumber<uint32>(Json::AsObject(row, _sl), "id", _sl)}} ); };
				if( type==Purge ){//the children first:  the generic purge is one delete, and the foreign keys are enforced.
					for( let& s : rows.Shifts ){
						if( purgesCalendar || (purgesShifts && Json::FindNumber<uint32>(Json::AsObject(s, _sl), "calendarPatternId")==*patternId) )
							co_await Any( purge("purgeCalendarShift", s) );
					}
				}
				if( purgesCalendar ){
					for( let& e : rows.Exceptions )
						co_await Any( purge("purgeCalendarException", e) );
					for( let& p : rows.Patterns )
						co_await Any( purge("purgeCalendarPattern", p) );
				}

				y = co_await Any( QL::MutationAwait{transaction, QL::MutationQL{_query}, _creds, _sl} );

				if( createsCalendar )//ready for its shifts:  the first pattern, in effect from the beginning of time, seven days from Monday.
					co_await Any( run("createCalendarPattern", {{"calendarId", createdRow(y, _query.CommandName, _sl).at("id")}}) );
				for( auto& set : patternMoves )
					co_await Any( run("updateCalendarPattern", move(set)) );
				for( auto& set : exceptionMoves )
					co_await Any( run("updateCalendarException", move(set)) );
			};
			if( createsCalendar || purgesCalendar || purgesShifts || patternMoves.size() || exceptionMoves.size() )
				co_await _query.DBTable->Schema->DS()->Transact( write, _sl );
			else
				co_await write( nullptr );
			auto row0 = y.is_array() && y.get_array().size() ? y.get_array()[0].if_object() : nullptr;
			if( row0 ){
				for( let& [key,value] : spelled )
					(*row0)[key] = value;
			}
			else if( y.is_number() && spelled.size() )//an update's row count:  these columns answer, and the caller's arguments fill in the rest.
				y = move( spelled );
			Resume( move(y) );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}

	α Calendar::Server::CalendarMAwait::Suspend()ι->void{
		if( _query.CommandName==CopyCommand )
			Copy();
		else
			Query();
	}

	//copyCalendarPattern( id, effective ):  the pattern `id` and its shifts, copied to a pattern in effect from `effective` (spec
	//*Validation*, *Web*).  The copy is checked whole, in memory, by the checks a caller's rows meet in Query - the date moved to its
	//day's start, the natural key's refusals, the seams - and then created by stock ops in one transaction.  A deleted source copies
	//too:  its hours come back as a live pattern.
	α Calendar::Server::CalendarMAwait::Copy()ι->TAwait<jvalue>::Task{
		try{
			let sl = _sl;//REFUSE's.
			let& schemas = _ql->Schemas();
			let patternTable = DB::AppSchema::GetTablePtr( schemas, string{Patterns}, _sl );
			for( let& table : {patternTable, DB::AppSchema::GetTablePtr(schemas, string{Shifts}, _sl)} )//first:  a validation message never precedes a refusal.
				table->Authorize( Access::ERights::Create, UserPK(), _sl );
			_query.CheckVariables( _sl );
			let sourceId = rowId( _query, _sl );
			let requested = _query.FindPtr<jvalue>( "effective" );
			REFUSE_IF( !requested || requested->is_null(), "effective is required:  the day the copy takes effect, a local time in the calendar's zone or with Z or an offset." );
			let source = one( co_await SystemRead(Ƒ("calendarPatterns( id:{} ){{ id calendarId cycleDays cycleStart }}", sourceId), _ql, _sl), "Pattern", std::to_string(sourceId), _sl );
			let calendarId = Json::AsNumber<uint32>( source, "calendarId", _sl );
			Rows rows;
			rows.Calendar = one( co_await SystemRead(Ƒ("calendars( id:{} ){{ id name slug timeZone dayStart }}", calendarId), _ql, _sl), "Calendar", std::to_string(calendarId), _sl );
			co_await ReadChildren( calendarId, false, _ql, rows, _sl );

			auto patterns = live( rows.Patterns );
			let calendar = Schedule{ rows.Calendar, patterns, rows.Shifts, jarray{}, _sl };
			let start = [&]( optional<TimePoint> t ){ return t ? iso( calendar.Normalize(*t) ) : jvalue{}; };
			let columns = jobject{ {"effective", start(FindTimeArg(_query, "effective", calendar, _sl))}, {"cycleDays", source.at("cycleDays")}, {"cycleStart", start(findTime(source, "cycleStart", _sl))} };
			let row = newPattern( calendarId, columns );
			checkCycleDays( row, _sl );
			checkEffective( rows.Patterns, row, calendar, _sl );
			vector<jobject> copies;//each shift's columns.
			auto shifts = rows.Shifts;
			for( let& v : rows.Shifts ){
				let& shift = Json::AsObject( v, _sl );
				if( Json::FindNumber<uint32>(shift, "calendarPatternId")!=sourceId )
					continue;
				auto& copy = copies.emplace_back();
				for( sv key : {"name", "days", "start", "minutes", "breaks"} )
					copy[key] = shift.at( key );
				let copied = newShift( 0, copy );//the new pattern's id, until it has one.
				checkShiftColumns( copied, _sl );
				shifts.push_back( copied );
			}
			checkPattern( rows.Calendar, row, shifts, _sl );
			patterns.push_back( row );
			checkSeams( rows.Calendar, patterns, shifts, _sl );

			jobject pattern;
			co_await patternTable->Schema->DS()->Transact( [&]( sp<DB::ITransaction> transaction )->AnyVoidTask{
				auto run = [&]( sv command, jobject args ){ return stock( transaction, command, move(args), schemas, _creds, _sl ); };
				auto args = columns;
				args["calendarId"] = calendarId;
				auto created = co_await Any( run("createCalendarPattern", args) );
				pattern = createdRow( created, "createCalendarPattern", _sl );
				for( auto& copy : copies ){
					copy["calendarPatternId"] = pattern.at( "id" );
					co_await Any( run("createCalendarShift", move(copy)) );
				}
				merge( pattern, args );//the create answers its id;  the rest are what was written.
			}, _sl );
			Resume( _query.ResultRequest ? jvalue{_query.ResultRequest->TrimColumns(pattern)} : jvalue{move(pattern)} );
		}
		catch( runtime_error& e ){
			ResumeExp( move(e) );
		}
	}
}