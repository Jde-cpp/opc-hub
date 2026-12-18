#include <jde/historian/Group.h>
#include <deque>
#include <functional>
#include <map>
#include <absl/cleanup/cleanup.h>
#include <absl/container/flat_hash_map.h>
#include <absl/container/flat_hash_set.h>
#include <jde/fwk/io/crc.h>
#include <jde/opc/UAException.h>
#include "Joined.h"
#include "Reads.h"
#include "Store.h"
#include "io/Applied.h"
#include "io/DayFiles.h"
#include "io/Records.h"
DISABLE_WARNINGS
#include <jde/historian/proto/Hist.Read.pb.h>
#include <google/protobuf/io/coded_stream.h>
ENABLE_WARNINGS

#define let const auto

namespace Jde::Opc::Hist{
	using namespace std::chrono;
	using Proto::HistoryRecord;
	using google::protobuf::io::CodedOutputStream;

	namespace{
		constexpr Ticks Earliest{ std::numeric_limits<Ticks>::min() }, Latest{ std::numeric_limits<Ticks>::max() };
		Ω time( const HistoryRecord& r )ι->Ticks{ return *PrimaryTime( r ); }
		Ω index( const HistoryRecord& r )ι->NodeIndex{ return r.has_modification() ? r.modification().node_index() : r.value().node_index(); }
		//Each by the day of its primary time, a day's in the order given.
		Ω byDay( vector<HistoryRecord>&& records, const time_zone& tz )ι->std::map<Day,vector<HistoryRecord>>{
			std::map<Day,vector<HistoryRecord>> y;
			for( auto& r : records )
				y[DayOf(time(r), tz)].push_back( move(r) );
			return y;
		}
		//A snapshot of the group's buffer, Group::Buffered, as a read pages it:  each record in its file form, by its primary
		//time, though one with none is left to the flush, which says so.  `released`, a subscription's:  a heartbeat no flush
		//has released yet is left out, since it streams when one does.
		Ω fileRecords( auto& snapshot, bool released )ε->vector<HistoryRecord>{
			vector<HistoryRecord> y;
			y.reserve( snapshot.size() );
			for( auto& b : snapshot ){
				auto value = get_if<DataValue>( &b.Item );
				if( released && value && value->Heartbeat && !b.Released )
					continue;
				if( value )
					value->Unsupported = false;//warned of by the flush.
				try{
					y.push_back( ToProto(b.Item) );
				}
				catch( const Exception& )
				{}
			}
			std::ranges::stable_sort( y, {}, []( let& r ){ return *PrimaryTime(r); } );
			return y;
		}

		//The CRC-32C of a read's arguments but Limit, which a continuation carries:  the same read, paged at any size.
		Ω crc( const ReadRequest& r )ι->uint32_t{
			string bytes;
			{
				google::protobuf::io::StringOutputStream out{ &bytes };
				CodedOutputStream coded{ &out };
				coded.WriteVarint64( r.Nodes.size() );
				for( let node : r.Nodes )
					coded.WriteVarint32( node );
				for( let& t : {r.Start, r.End} ){
					coded.WriteVarint32( t ? 1 : 0 );
					coded.WriteLittleEndian64( (uint64_t)t.value_or(0) );
				}
				coded.WriteVarint32( r.Bounds ? 1 : 0 );
				coded.WriteVarint32( r.Modified ? 1 : 0 );
			}
			return IO::Crc::Calc32c( bytes );
		}

		//The page of a read whose budget was spent before it began:  no values, and the request's continuation again, or for
		//a first page one that starts the read on the next call.
		Ω deferred( const string& continuation, uint32_t crc, uint nodes )ι->ReadResult{
			ReadResult y;
			if( continuation.size() ){
				y.Continuation = continuation;
				return y;
			}
			Proto::Continuation start;
			start.set_crc( crc );
			start.set_unstarted( true );
			for( uint i=0; i<nodes; ++i )
				start.add_counts( 0 );
			y.Continuation = start.SerializeAsString();
			return y;
		}

		//The read as its request and continuation set it out.
		struct Plan final{
			Plan( const ReadRequest& r, uint readLimit, SL sl )ε:Nodes{ r.Nodes }, Bounds{ r.Bounds }, OneDay{ r.OneDay }, Modified{ r.Modified }, Crc{ crc(r) }, Budget{ r.Budget }{
				THROW_IFSL( Nodes.empty(), "A read names no nodes." );
				THROW_IFSL( !r.Start && !r.End, "A read needs a start or an end." );
				if( Modified && Bounds )
					throw UAException{ UA_STATUSCODE_BADINVALIDARGUMENT, "A modified read returns no bounds.", {ELogLevel::Debug}, sl };
				if( r.Start && r.End ){
					Reverse = *r.Start>*r.End;
					Earlier = Reverse ? r.End : r.Start;
					Later = Reverse ? r.Start : r.End;
				}
				else if( r.Start )
					Earlier = r.Start;
				else{
					Reverse = true;
					Later = r.End;
				}
				Limit = r.Limit && r.Limit<readLimit ? r.Limit : readLimit;
				if( r.Continuation.empty() )
					return;
				Proto::Continuation from;
				//A caller's mistake, which a UA host answers with the status:  said at Debug.
				if( !from.ParseFromString(r.Continuation) || from.counts_size()!=(int)Nodes.size() )
					throw UAException{ UA_STATUSCODE_BADCONTINUATIONPOINTINVALID, "The continuation isn't one of the historian's.", {ELogLevel::Debug}, sl };
				if( from.crc()!=Crc )
					throw UAException{ UA_STATUSCODE_BADCONTINUATIONPOINTINVALID, "The continuation is for a read with other arguments.", {ELogLevel::Debug}, sl };
				if( !from.unstarted() )
					From = move( from );
			}
			α Resume()Ι->optional<Ticks>{ return From ? optional<Ticks>{ From->time() } : nullopt; }
			//How many of the node's records at time the pages before returned:  those at the resume time.
			α Had( uint slot, Ticks time )Ι->uint32_t{ return From && From->time()==time ? From->counts(slot) : 0; }
			α Empty()Ι->bool{ return !From || From->no_values(); }//no page before this one returned a value.

			vector<NodeIndex> Nodes;//each node's place here is its slot, which the continuation counts by, and its values go out under its index here.
			optional<Ticks> Earlier, Later;//the ends of the range, whichever way it flows:  Earlier is set in a forward read, Later in a reverse one.
			bool Reverse{};
			bool Bounds;
			bool OneDay;
			bool Modified;
			bool Full{};//the page ends once it is full, with no file read after to say whether there is more:  the walk back's.
			uint Limit;
			uint32_t Crc;
			ScanBudget* Budget;
			optional<Proto::Continuation> From;
		};

		//Where a page has read each run of a live file to:  past the last record it took of the run, at that record's time.
		//A page the budget stops carries them, so the next resumes each run there, not at its start.
		struct Places final{
			struct At final{ uint Offset; Ticks Chain; };
			//runs as the file has them, in its order, each with where a page before left it.
			Places( vector<Run> runs, vector<optional<At>> at )ι:_runs{ move(runs) }, _at{ move(at) }{}
			α Took( const Merge::Position& where, Ticks t )ι->void{
				if( _last>=_runs.size() || where.Start<_runs[_last].Offset || where.Start>=_runs[_last].End ){
					let p = std::ranges::upper_bound( _runs, where.Start, {}, &Run::Offset );
					if( p==_runs.begin() )
						return;
					_last = (uint)( p-_runs.begin() )-1;
				}
				_at[_last] = At{ where.End, t };
			}
			//Each run that goes on past time.
			α Carry( Proto::Continuation& next, Ticks time )Ι->void{
				for( uint i=0; i<_runs.size(); ++i ){
					if( !_at[i] || _runs[i].Last<=time )
						continue;
					auto& place = *next.add_places();
					place.set_run( _runs[i].Offset );
					place.set_offset( _at[i]->Offset );
					place.set_chain( _at[i]->Chain );
				}
			}
		private:
			vector<Run> _runs;
			vector<optional<At>> _at;
			uint _last{};//the run of the last record taken, which the next is most likely of too.
		};
		//Where the page before left run, by at, while the file still has that run:  one that starts where it does, with the
		//place inside it and at a time it holds.
		Ω placeOf( const Proto::Continuation& at, const Run& run )ι->const Proto::RunPlace*{
			for( let& p : at.places() ){
				if( p.run()==run.Offset && p.offset()>=run.Offset && p.offset()<=run.End && p.chain()>=run.First && p.chain()<=run.Last )
					return &p;
			}
			return nullptr;
		}

		//A day's records in primary-time order, one ahead:  the file's, through the runs that matter, and the buffer's for
		//the day, merged, with the day's modifications applied; or, for a modified read, the modifications themselves.
		struct Stream final{
			Stream( sp<IO::OpenFile> file, vector<Run> runs, vector<HistoryRecord> late, DayMods mods, SL sl, IO::Records::ISkip* skip=nullptr, ScanBudget* budget=nullptr, optional<Places> places={} )ε:
				_applied{ move(file), move(runs), move(late), move(mods), sl, skip }, _budget{ budget }, _places{ move(places) }{ Advance(); }
			α Peek()Ι->const HistoryRecord*{ return _has ? &_next : nullptr; }
			α Time()Ι->optional<Ticks>{ return _has ? PrimaryTime( _next ) : nullopt; }
			α Tracked()Ι->const Places*{ return _places ? &*_places : nullptr; }
			α Take( HistoryRecord& r, optional<Merge::Position>& where )ε->bool{
				if( !_has )
					return false;
				if( let t = _places && _where ? PrimaryTime(_next) : nullopt; t )
					_places->Took( *_where, *t );
				r = move( _next );
				where = _where;
				if( _budget )
					++_budget->Taken;
				Advance();
				return true;
			}
		private:
			α Advance()ε->void{ _has = _applied.Next( _next, _where ); }
			Applied _applied;
			ScanBudget* _budget;
			optional<Places> _places;
			HistoryRecord _next;
			optional<Merge::Position> _where;
			bool _has{};
		};

		//A read's pass over the value records of the nodes it doesn't name, in its files:  passed over unparsed by their
		//node_index, the chain moved on by their delta (SkimValue), each counted against the budget.  Every other record is
		//parsed, as Reading needs them, and so, once the budget is spent, is every one the page can stop at, so the reading
		//sees one and stops there:  one before the first it can stop at is skimmed whatever the budget.
		struct Skimmer final : IO::Records::ISkip{
			Skimmer( const Joined& joined, ScanBudget* budget, const bool& stoppable )ι:_joined{ joined }, _budget{ budget }, _stoppable{ stoppable }{}
			//The records the page can stop at:  from `from` on, or past it on a page resumed by time.
			α From( Ticks from, bool after )ι->void{ _from = from; _after = after; }
			α Skip( const IO::Records::Raw& raw, IO::Records::State& chain )ι->bool override{
				let skimmed = SkimValue( raw );
				if( !skimmed || _joined.Slot(skimmed->Index) )
					return false;
				let t = skimmed->Delta ? (Ticks)( (uint64_t)chain+(uint64_t)*skimmed->Delta ) : chain;//wrapping, as ToMemory adds.
				if( _budget && _stoppable && (_after ? t>_from : t>=_from) && _budget->Exhausted() )
					return false;
				chain = t;
				if( _budget ){
					++_budget->Taken;
					++_budget->Skimmed;
				}
				return true;
			}
		private:
			const Joined& _joined;
			ScanBudget* _budget;
			const bool& _stoppable;
			Ticks _from{ Earliest };
			bool _after{};
		};

		//Each node's value at the earlier end of the range, as the records before it say:  its latest, a preamble's start
		//value among them, and none past a NodeRemoved, by each of the node's indexes, a NodeRemoved ending only its own
		//index's (spec *Reads*).  Of a day's preamble records for a member only the last counts, a correction replacing the
		//first's, so a day's are kept apart from the records and weighed by time only in Find, where of two at one time the
		//later taken decides.
		struct Before final{
			struct Found{ Proto::DataValue Value; Ticks Time; uint Seq; };
			Before( const Plan& plan, const Joined& joined, const time_zone& tz )ι:_plan{ plan }, _joined{ joined }, _tz{ tz }{}
			α Take( const HistoryRecord& r, Ticks t )ι->void{
				let earlier = *_plan.Earlier;
				++_seq;
				switch( r.record_case() ){
				case HistoryRecord::kValue:
					if( t<earlier )
						Offer( r.value().node_index(), r.value(), t );
					break;
				case HistoryRecord::kNodeAdded:{
					let& added = r.node_added();
					let day = DayOf( t, _tz );
					if( !Bare(added) || t!=StartOf(day, _tz) || !_joined.Slot(added.node_index()) )
						break;
					auto& starts = _starts[day];
					if( let start = added.has_start() ? PrimaryTime(added.start()) : nullopt; start && *start<earlier ){
						auto value = added.start();
						value.set_node_index( added.node_index() );
						starts.insert_or_assign( added.node_index(), Found{move(value), *start, _seq} );
					}
					else
						starts.erase( added.node_index() );
					break;}
				case HistoryRecord::kNodeRemoved:{
					if( t>=earlier )
						break;
					let index = r.node_removed().node_index();
					auto [p, _] = _removed.try_emplace( index, t );
					p->second = std::max( p->second, t );
					if( auto v = _values.find(index); v!=_values.end() && v->second.Time<=t )
						_values.erase( v );
					break;}
				default:
					break;
				}
			}
			//The slot's node's, under the index named for it.
			α Find( uint slot )Ι->optional<Proto::DataValue>{
				const Found* best{};
				let better = [&]( const Found& f ){ return !best || f.Time>best->Time || (f.Time==best->Time && f.Seq>best->Seq); };
				for( let index : _joined.Indexes(slot) ){
					if( auto p = _values.find(index); p!=_values.end() && better(p->second) )
						best = &p->second;
					for( let& [day,starts] : _starts ){
						auto p = starts.find( index );
						if( p==starts.end() )
							continue;
						if( auto r = _removed.find(index); r!=_removed.end() && p->second.Time<=r->second )
							continue;
						if( better(p->second) )
							best = &p->second;
					}
				}
				if( !best )
					return nullopt;
				auto y = best->Value;
				y.set_node_index( _joined.Index(slot) );
				return y;
			}
		private:
			α Offer( NodeIndex index, const Proto::DataValue& value, Ticks time )ι->void{
				if( !_joined.Slot(index) )
					return;
				if( auto r = _removed.find(index); r!=_removed.end() && time<=r->second )
					return;
				auto p = _values.find( index );
				if( p==_values.end() || time>=p->second.Time )
					_values.insert_or_assign( index, Found{value, time, _seq} );
			}
			const Plan& _plan;
			const Joined& _joined;
			const time_zone& _tz;
			uint _seq{};
			absl::flat_hash_map<NodeIndex,Found> _values;//from the records.
			std::map<Day,absl::flat_hash_map<NodeIndex,Found>> _starts;//each day's last preamble record per member, with a start value before the range.
			absl::flat_hash_map<NodeIndex,Ticks> _removed;
		};

		Ω notFound( NodeIndex index, Ticks at )ι->Proto::DataValue{
			Proto::DataValue y;
			y.set_node_index( index );
			y.set_status( UA_STATUSCODE_BADBOUNDNOTFOUND );
			y.set_source_ts( at );
			return y;
		}
		//A separate bound per node not served by a record at the time itself, in the order the page lists them:  by time,
		//forward or back, then node.  served and find go by the node's index named, as the page's values do.
		Ω bounds( const Plan& plan, const absl::flat_hash_set<NodeIndex>& served, const std::function<optional<Proto::DataValue>( uint slot )>& find, Ticks at, bool reverse )->vector<ReadValue>{
			vector<std::pair<Ticks,ReadValue>> y;
			for( uint slot=0; slot<plan.Nodes.size(); ++slot ){
				let index = plan.Nodes[slot];
				if( served.contains(index) )
					continue;
				auto value = find( slot ).value_or( notFound(index, at) );
				let t = PrimaryTime( value ).value_or( at );
				y.emplace_back( t, ReadValue{move(value), true} );
			}
			std::ranges::stable_sort( y, [reverse]( let& a, let& b ){ return reverse ? a.first>b.first : a.first<b.first; } );
			vector<ReadValue> values;
			for( auto& [_,v] : y )
				values.push_back( move(v) );
			return values;
		}

		//What a read takes of the group's files:  under their lock, what each day the snapshot holds records for serves, its
		//file open, or none, so no record is in both or neither; and after it, which days hold a file.  Any other day can
		//gain only records that arrived since, which its file then holds once:  it is served as the read reaches it, under
		//the lock again.  A day's modifications are served as the read reaches the day, the same way.
		struct Files final{
			vector<Day> OnDisk;//each day with a value file, or for a modified read a modifications file.
			std::map<Day,optional<GroupFiles::Served>> Taken;
			//Each index's newest stored record, as the process knows it, which says where one a preamble doesn't list ends.
			//None for one it doesn't know:  after a restart, a node that left before the newest files.
			absl::flat_hash_map<NodeIndex,Ticks> Newest;
			std::function<optional<GroupFiles::Served>( Day )> Serve;
			std::function<optional<GroupFiles::Served>( Day )> Mods;
			α Of( Day day )->optional<GroupFiles::Served>{
				auto p = Taken.find( day );
				return p==Taken.end() ? Serve( day ) : p->second;
			}
			α ModsOf( Day day, SL sl )ε->DayMods{
				auto served = Mods( day );
				return served ? DayMods::Read( *served, sl ) : DayMods{};
			}
		};

		//One page.  Its nodes' indexes are joined (spec *Reads*):  each is read by every index it has had, its records
		//counted to its slot, and its values go out under the index named for it.
		struct Reading final{
			Reading( const Plan& plan, const time_zone& tz, Files&& files, Joined joined, vector<HistoryRecord>&& buffered, SL sl )ε:
				Reading{ plan, tz, move(files), move(joined), byDay(move(buffered), tz), sl }{}
			Reading( const Plan& plan, const time_zone& tz, Files&& files, Joined joined, std::map<Day,vector<HistoryRecord>>&& buffered, SL sl )ε:
				_plan{ plan }, _tz{ tz }, _files{ move(files) }, _joined{ move(joined) }, _sl{ sl }, _buffered{ move(buffered) }{
				flat_set<Day> days{ _files.OnDisk.begin(), _files.OnDisk.end() };
				for( let& [day,_] : _buffered )
					days.insert( day );
				_days.assign( days.begin(), days.end() );
				_counts.assign( _plan.Nodes.size(), 0 );
			}
			α Page()ε->ReadResult{
				if( _plan.Reverse ){
					const ScanBudget::Hold _{ _plan.Budget };//it reads each day to its end, until #656.
					Backward();
				}
				else
					Forward();
				return move( _result );
			}
			//The files and the buffer's records, as the page found them:  it reads them, and moves only its copies.
			α Release()ι->std::pair<Files,std::map<Day,vector<HistoryRecord>>>{ return { move(_files), move(_buffered) }; }
		private:
			//A record on its way out:  where it lies in its file, when the file is an archive, and for a modified read what the
			//edit did.
			struct Picked{ Proto::DataValue Value; Ticks Time; optional<Merge::Position> Where; bool Archive; uint32_t Generation; optional<ModificationInfo> Modification; };
			//Under the index named for its node.
			α Pick( HistoryRecord& r, Ticks t, optional<Merge::Position> where )Ι->Picked{
				if( r.has_modification() ){//for an INSERT the value inserted, for anything else the value it replaced.
					auto& m = *r.mutable_modification();
					let inserted = m.update_type()==Proto::UPDATE_TYPE_INSERT || !m.has_original();
					auto value = inserted ? move( *m.mutable_new_value() ) : move( *m.mutable_original() );
					value.set_node_index( _joined.Canonical(m.node_index()) );
					ModificationInfo info{ m.ts(), m.update_type(), move(*m.mutable_user_name()), m.has_identity_id() ? optional<uint32_t>{ m.identity_id() } : nullopt };
					return { move(value), t, nullopt, false, 0, move(info) };
				}
				auto& value = *r.mutable_value();
				value.set_node_index( _joined.Canonical(value.node_index()) );
				return { move(value), t, where, _generation!=0, _generation, nullopt };
			}
			α Day0( Ticks t )Ι->Day{ return DayOf( t, _tz ); }
			α Wants( const HistoryRecord& r )Ι->bool{ return ( _plan.Modified ? r.has_modification() : r.has_value() ) && _joined.Slot( index(r) ); }
			α Canonical( const HistoryRecord& r )Ι->NodeIndex{ return _joined.Canonical( index(r) ); }
			α HadOf( NodeIndex index, Ticks time )Ι->uint32_t{ return _plan.Had( *_joined.Slot(index), time ); }
			//Whether the day may hold a record of its nodes:  a file that lists none of their indexes holds none (spec
			//*Record format*), but its modifications or the buffer may.
			α Holds( Day day, const optional<GroupFiles::Served>& served )ε->bool{
				if( (served && _joined.Lists(served->Preamble)) || _buffered.contains(day) )
					return true;
				for( let& [_,mods] : _files.ModsOf(day, _sl).ByTime ){
					if( std::ranges::any_of(mods, [&]( let& m ){ return _joined.Slot( m.node_index() ).has_value(); }) )
						return true;
				}
				return false;
			}

			//The day's stream.  A resume's archive position narrows the run, and the buffer's records with it; a live file's
			//runs are those that overlap [from, to], with those before from too where the bounds look back through the day,
			//and those after to where they look on past it.  After a page the budget stopped, a live run that ends by its
			//time is passed over, one it left is read from there, and the buffer's records through its time go.
			α Open( Day day, Ticks from, Ticks to, bool before, bool after, const Proto::Continuation* at )ε->up<Stream>{
				return Open( day, _plan.Modified ? nullopt : _files.Of(day), from, to, before, after, at );
			}
			//With the day's value file as served:  a modified read serves the modifications instead.
			α Open( Day day, optional<GroupFiles::Served>&& served, Ticks from, Ticks to, bool before, bool after, const Proto::Continuation* at )ε->up<Stream>{
				_generation = 0;
				_atOffset = false;
				if( _plan.Modified ){//the day's modifications, in target-time order, resumed by time:  those before it aren't taken again.
					auto records = _files.ModsOf( day, _sl ).Records();
					std::erase_if( records, [from]( let& r ){ return time(r)<from; } );
					return records.empty() ? nullptr : mu<Stream>( nullptr, vector<Run>{}, move(records), DayMods{}, _sl, nullptr, _plan.Budget );
				}
				auto late = _buffered.find( day );
				vector<HistoryRecord> buffered = late==_buffered.end() ? vector<HistoryRecord>{} : late->second;
				let past = at && at->past();
				if( past )
					std::erase_if( buffered, [at]( let& r ){ return time(r)<=at->time(); } );
				if( !served && buffered.empty() )
					return nullptr;
				vector<Run> runs;
				optional<Places> places;
				_generation = served ? served->Generation : 0;
				if( served && _generation && at && at->has_generation() && at->generation()==_generation && at->offset()<=served->Size ){
					_atOffset = true;
					if( _plan.Reverse ){//the record at offset was the page's earliest:  the buffer's at its time went before it.
						runs.push_back( {.Offset=0, .End=at->offset(), .Chain=0, .First=Earliest, .Last=Latest} );
						std::erase_if( buffered, [&]( let& r ){ return time(r)>=at->time(); } );
					}
					else{//the page's last:  the buffer's at its time follow it.
						runs.push_back( {.Offset=at->offset(), .End=served->Size, .Chain=at->time(), .First=Earliest, .Last=Latest} );
						std::erase_if( buffered, [&]( let& r ){ return time(r)<at->time(); } );
					}
				}
				else if( served && _generation )
					runs = served->Runs;
				else if( served ){
					vector<Run> read;
					vector<optional<Places::At>> left;
					for( let& run : served->Runs ){
						if( !(before || run.Last>=from) || !(after || run.First<=to) || (past && run.Last<=at->time()) )
							continue;
						let place = at ? placeOf( *at, run ) : nullptr;
						runs.push_back( place ? Run{.Offset=place->offset(), .End=run.End, .Chain=place->chain(), .First=place->chain(), .Last=run.Last} : run );
						read.push_back( run );
						left.push_back( place ? optional<Places::At>{ {place->offset(), place->chain()} } : nullopt );
					}
					if( _plan.Budget && !_plan.Reverse )
						places.emplace( move(read), move(left) );
				}
				return mu<Stream>( served ? served->Opened(_sl) : nullptr, move(runs), move(buffered), _files.ModsOf(day, _sl), _sl, &_skimmer, _plan.Budget, move(places) );
			}
			α Emit( Picked&& picked, bool bound )ι->void{
				if( !_hasLast || picked.Time!=_last ){
					_last = picked.Time;
					_hasLast = true;
					std::ranges::fill( _counts, 0 );
				}
				++_counts[*_joined.Slot(picked.Value.node_index())];
				_where = picked.Where;
				_lastArchive = picked.Archive;
				_lastGeneration = picked.Generation;
				++_emitted;
				_result.Values.push_back( {move(picked.Value), bound, move(picked.Modification)} );
			}
			α Continue()ι->void{
				Proto::Continuation next;
				next.set_crc( _plan.Crc );
				//A first page the opening bounds fill resumes where the values start.
				let time = _hasLast ? _last : _plan.Reverse ? *_plan.Later : *_plan.Earlier;
				next.set_time( time );
				for( uint i=0; i<_counts.size(); ++i )
					next.add_counts( _counts[i]+_plan.Had(i, time) );
				if( _lastArchive && _where ){
					next.set_generation( _lastGeneration );
					next.set_offset( _plan.Reverse ? _where->Start : _where->End );
				}
				_result.Continuation = next.SerializeAsString();
			}
			//A page that OneDay ends between two days:  the next resumes at time, the start of the day a forward read goes on
			//to or the last tick of the one a reverse read goes back to, where the pages before returned nothing.
			α ContinueAt( Ticks time )ι->void{
				Proto::Continuation next;
				next.set_crc( _plan.Crc );
				next.set_time( time );
				for( uint i=0; i<_counts.size(); ++i )
					next.add_counts( 0 );
				next.set_no_values( _result.Values.empty() && _plan.Empty() );
				_result.Continuation = next.SerializeAsString();
			}
			//A page the budget ended after its last record taken, at time, which where places in an archive of generation:  the
			//next resumes after it, at its place when it has one, and by time otherwise, each live run of places from where
			//this page left it.
			α StopAt( Ticks time, optional<Merge::Position> where, uint32_t generation, const Places* places )ι->void{
				Proto::Continuation next;
				next.set_crc( _plan.Crc );
				next.set_time( time );
				for( uint i=0; i<_counts.size(); ++i )
					next.add_counts( (_hasLast && _last==time ? _counts[i] : 0)+_plan.Had(i, time) );
				if( generation && where ){
					next.set_generation( generation );
					next.set_offset( where->End );
				}
				next.set_past( true );
				if( places )
					places->Carry( next, time );
				next.set_no_values( _result.Values.empty() && _plan.Empty() );
				_result.Continuation = next.SerializeAsString();
			}
			//Opening bounds go before the page's values, which they leave room for.
			α Opening( vector<ReadValue>&& opening )ι->void{
				_opened = opening.size();
				_dataLimit = _plan.Limit>_opened ? _plan.Limit-_opened : 0;
				std::ranges::move( opening, std::back_inserter(_result.Values) );
			}
			//What lies before the first day the read looks at, for the bounds at the earlier end:  the buffer's records for
			//older days, since a late record not yet in its file is the value before the range when it is the newest, and,
			//when that day has no file to carry start values, the file before it, read through.
			α Seed( Before& before, Day firstDay )ε->void{
				for( let& [day,records] : _buffered ){
					if( day>=firstDay )
						break;
					for( let& r : records )
						before.Take( r, time(r) );
				}
				_walkFrom = firstDay;
				if( _files.Of(firstDay) )
					return;
				auto previous = std::ranges::lower_bound( _files.OnDisk, firstDay );
				if( previous==_files.OnDisk.begin() )
					return;
				_walkFrom = *std::prev( previous );
				Through( before, _walkFrom, _files.Of(_walkFrom) );
			}
			//The open day's generation and resume stay its own:  WalkBack reads through mid-stream.
			α Through( Before& before, Day day, optional<GroupFiles::Served>&& served )ε->void{
				let generation = _generation;
				let atOffset = _atOffset;
				auto stream = Open( day, move(served), Earliest, Latest, true, true, nullptr );
				HistoryRecord r;
				optional<Merge::Position> where;
				while( stream && stream->Take(r, where) )
					before.Take( r, time(r) );
				_generation = generation;
				_atOffset = atOffset;
			}
			//For each node with an earlier index whose value at the earlier end the days read so far don't give, and no
			//record at it serves (spec *Reads*):  the files before, from the earliest read, back through their preambles,
			//each that lists an index of such a node, or whose modifications hold one, read through, until each has its value
			//or the files run out.  A node's index listed with no start value has nothing before, but another of the node's
			//may, which only an earlier file can say.  A node with one index has its value from the first day's preamble.
			α WalkBack( Before& before, const absl::flat_hash_set<NodeIndex>& served )ε->void{
				vector<uint> missing;
				for( uint slot=0; slot<_plan.Nodes.size(); ++slot ){
					if( _joined.Indexes(slot).size()>1 && !served.contains(_plan.Nodes[slot]) && !before.Find(slot) )
						missing.push_back( slot );
				}
				for( auto p = std::ranges::lower_bound(_files.OnDisk, _walkFrom); !missing.empty() && p!=_files.OnDisk.begin(); ){
					--p;
					auto day = _files.Of( *p );
					let lists = [&]( uint slot ){ return day && std::ranges::any_of( _joined.Indexes(slot), [&]( NodeIndex index ){ return day->Preamble.contains( index ); } ); };
					let edited = [&]{//an insert under an index the day doesn't list.
						for( let& [_,mods] : _files.ModsOf(*p, _sl).ByTime ){
							if( std::ranges::any_of(mods, [&]( let& m ){ let slot = _joined.Slot( m.node_index() ); return slot && std::ranges::contains( missing, *slot ); }) )
								return true;
						}
						return false;
					};
					if( !std::ranges::any_of(missing, lists) && !edited() )
						continue;
					Through( before, *p, move(day) );
					std::erase_if( missing, [&]( uint slot ){ return before.Find( slot ).has_value(); } );
				}
			}
			//The first record past `later` of each node in need, the earliest of:  the rest of the range's last day; the
			//later days' preambles, each read until its first record isn't at its start, where a start value past `later`
			//puts the record in the day before, which is then read through, and a day read through when a node in need
			//isn't in its preamble, a rejoin perhaps, or it is the newest, which no later preamble tells of; and the
			//buffer's, which can hold a late record earlier than any a file gave.  A start value is a day's last record
			//before the next, so a record read at its time comes first.
			α After( Stream* rest, Day lastDay, absl::flat_hash_set<NodeIndex> need )ε->absl::flat_hash_map<NodeIndex,Proto::DataValue>{
				absl::flat_hash_map<NodeIndex,std::pair<Proto::DataValue,bool>> found;//each with whether it is a start value, by the index named.
				const absl::flat_hash_set<NodeIndex> wanted{ need };//need is what the files are still read for.
				let later = *_plan.Later;
				//The index named for v's node:  none for a node not asked for.
				let named = [&]( const Proto::DataValue& v )->optional<NodeIndex>{
					let slot = _joined.Slot( v.node_index() );
					return slot ? optional<NodeIndex>{ _joined.Index(*slot) } : nullopt;
				};
				let offer = [&]( const Proto::DataValue& v, Ticks t, bool start=false, bool buffered=false ){
					let index = named( v );
					if( t<=later || !index || !(buffered ? wanted : need).contains(*index) )
						return;
					auto p = found.find( *index );
					if( p==found.end() || t<*PrimaryTime(p->second.first) || (t==*PrimaryTime(p->second.first) && p->second.second && !start) ){
						auto value = v;
						value.set_node_index( *index );
						found.insert_or_assign( *index, std::pair{move(value), start} );
					}
				};
				let scan = [&]( Stream& stream ){//through the stream, until each node in need has a record past `later`.
					HistoryRecord r;
					optional<Merge::Position> where;
					while( !need.empty() && stream.Take(r, where) ){
						let t = time( r );
						if( r.has_value() ){
							offer( r.value(), t );
							if( let index = named(r.value()); t>later && index )
								need.erase( *index );//in time order:  the day holds none earlier.
						}
						else if( r.has_node_added() && Bare(r.node_added()) && r.node_added().has_start() ){
							auto value = r.node_added().start();
							value.set_node_index( r.node_added().node_index() );
							if( let start = PrimaryTime(value); start )
								offer( value, *start, true );
						}
					}
				};
				if( rest )
					scan( *rest );
				for( auto day = std::ranges::upper_bound(_files.OnDisk, lastDay); !need.empty() && day!=_files.OnDisk.end(); ++day ){
					auto stream = Open( *day, Earliest, Latest, true, true, nullptr );
					if( !stream )
						continue;
					absl::flat_hash_set<NodeIndex> listed;
					absl::flat_hash_map<NodeIndex,Proto::DataValue> starts;//each member's last preamble record's start value:  a correction replaces the first's.
					vector<Proto::DataValue> atStart;//the day's values at its start, which come among its preamble records, and after its start values.
					vector<NodeIndex> changed;//each node whose start value is past `later`.
					HistoryRecord r;
					optional<Merge::Position> where;
					let start = StartOf( *day, _tz );
					while( stream->Time()==start ){
						stream->Take( r, where );
						if( r.has_value() ){
							if( Wants(r) )
								atStart.push_back( move(*r.mutable_value()) );
							continue;
						}
						if( !r.has_node_added() || !Bare(r.node_added()) )
							continue;
						auto& added = *r.mutable_node_added();
						let slot = _joined.Slot( added.node_index() );
						if( !slot || !need.contains(_joined.Index(*slot)) )
							continue;
						listed.insert( _joined.Index(*slot) );
						if( added.has_start() )
							starts.insert_or_assign( added.node_index(), move(*added.mutable_start()) );
						else
							starts.erase( added.node_index() );
					}
					for( auto& [index,value] : starts ){
						if( let t = PrimaryTime(value); t && *t>later ){
							value.set_node_index( index );
							offer( value, *t, true );
							changed.push_back( _joined.Canonical(index) );
						}
					}
					if( !changed.empty() ){//in the day before, whose first past `later` the start value needn't be.
						if( day!=_files.OnDisk.begin() && *(day-1)>lastDay ){
							if( auto earlier = Open(*(day-1), later, Latest, true, true, nullptr) )
								scan( *earlier );
						}
						for( let index : changed )
							need.erase( index );
					}
					for( let& v : atStart ){
						offer( v, start );
						need.erase( _joined.Canonical(v.node_index()) );
					}
					//A node no preamble lists may have rejoined, and the newest day's records are in no later preamble.
					if( day+1==_files.OnDisk.end() || std::ranges::any_of(need, [&]( NodeIndex index ){ return !listed.contains(index); }) )
						scan( *stream );
				}
				for( let& [_,records] : _buffered ){
					for( let& r : records ){
						if( r.has_value() )
							offer( r.value(), time(r), false, true );
					}
				}
				absl::flat_hash_map<NodeIndex,Proto::DataValue> y;
				for( auto& [index,value] : found )
					y.emplace( index, move(value.first) );
				return y;
			}
			//The bounds at `later`, for the nodes no record at `later` serves:  each one's first record past it.
			α LaterBounds( Stream* rest, Day lastDay, const absl::flat_hash_set<NodeIndex>& served )ε->vector<ReadValue>{
				absl::flat_hash_set<NodeIndex> need;
				for( let index : _plan.Nodes ){
					if( !served.contains(index) )
						need.insert( index );
				}
				auto found = After( rest, lastDay, std::move(need) );
				return bounds( _plan, served, [&]( uint slot )->optional<Proto::DataValue> {
					auto p = found.find( _plan.Nodes[slot] );
					return p==found.end() ? optional<Proto::DataValue>{} : optional<Proto::DataValue>{ p->second };
				}, *_plan.Later, _plan.Reverse );
			}
			//The earlier end's, the walk back first for a node the records so far don't give.
			α EarlierBounds( Before& before, const absl::flat_hash_set<NodeIndex>& served )ε->vector<ReadValue>{
				WalkBack( before, served );
				return bounds( _plan, served, [&]( uint slot ){ return before.Find( slot ); }, *_plan.Earlier, _plan.Reverse );
			}
			//Each node's last record at `later` among the page's values is its bound there, unless more of its follow:
			//flagged, and counted as served.  A page before can't have had the node's last, since this one holds more.
			α FlagLastAtLater( absl::flat_hash_set<NodeIndex>& served, const absl::flat_hash_set<NodeIndex>& following )ι->void{
				absl::flat_hash_set<NodeIndex> flagged;
				for( uint i=_result.Values.size(); i-->_opened; ){
					auto& v = _result.Values[i];
					if( PrimaryTime(v.Value)!=_plan.Later )
						break;
					let index = v.Value.node_index();
					if( !following.contains(index) && flagged.insert(index).second ){
						v.Bound = true;
						served.insert( index );
					}
				}
			}

			α Forward()ε->void{
				let earlier = *_plan.Earlier;
				let resume = _plan.Resume();
				let from = resume.value_or( earlier );
				let firstDay = Day0( from );
				let lastDay = _plan.Later ? optional<Day>{ Day0(*_plan.Later) } : nullopt;
				let first = !_plan.From;
				let opening = first && _plan.Bounds;//the opening bounds are this page's to decide, from the records at `earlier`.
				let past = _plan.From && _plan.From->past();//the page before took every record at the resume time.
				Before before{ _plan, _joined, _tz };
				if( opening )
					Seed( before, firstDay );
				bool opened = !opening;//decided, and values may follow.
				absl::flat_hash_set<NodeIndex> atEarlier, atLater;//each node with a record at the end itself, which serves as its bound.
				vector<Picked> held;//the records at `earlier`, until the opening bounds are decided.
				vector<uint32_t> skip( _plan.Nodes.size() );//at the resume time, what the pages before returned.
				for( uint i=0; i<skip.size(); ++i )
					skip[i] = _plan.Had( i, from );
				bool more{};
				absl::flat_hash_set<NodeIndex> following;//each node with a record at `later` left for the next page.
				up<Stream> stream;
				auto day = std::ranges::lower_bound( _days, firstDay );
				let open = [&]{
					for( ; day!=_days.end() && (!lastDay || *day<=*lastDay); ++day ){
						let last = lastDay && *day==*lastDay;
						//Only the page that decides the opening bounds looks back through its first day:  a resumed one reads
						//from the run its resume falls in.  A day that holds nothing of the nodes is passed over unread.
						auto served = _plan.Modified ? optional<GroupFiles::Served>{} : _files.Of( *day );
						if( !_plan.Modified && !Holds(*day, served) )
							continue;
						stream = Open( *day, move(served), from, _plan.Later.value_or(Latest), opening && *day==firstDay, _plan.Bounds && last, *day==firstDay && _plan.From ? &*_plan.From : nullptr );
						if( stream ){
							++day;
							return true;
						}
					}
					return false;
				};
				let emit = [&]( Picked&& picked ){
					let bound = _plan.Bounds && picked.Time==earlier && !HadOf(picked.Value.node_index(), earlier) && atEarlier.insert( picked.Value.node_index() ).second;
					Emit( move(picked), bound );
				};
				let decide = [&]{//the opening bounds, then the records at `earlier`.
					_stoppable = false;//the walk back reads through other days, where the page can't stop.
					opened = true;
					absl::flat_hash_set<NodeIndex> served;
					for( let& picked : held )
						served.insert( picked.Value.node_index() );
					Opening( EarlierBounds(before, served) );
					for( auto& picked : held ){
						if( _emitted>=_dataLimit ){
							more = true;
							if( _plan.Later && earlier==*_plan.Later )
								following.insert( picked.Value.node_index() );
							continue;
						}
						emit( move(picked) );
					}
					held.clear();
				};
				HistoryRecord r;
				optional<Merge::Position> where;
				optional<Ticks> nextDay;//where OneDay ended the page.
				//The last record taken, after which the page stops once the budget is spent and the next record is at a later
				//time:  past the resume, so every page goes on, and in an archive only at a record that has its place, since a
				//resume by time would read the archive from its start; a live file's runs resume where the page left them.
				//Nor where the stream skimmed from it to the next, as past a quiet node's last for a while:  the next page
				//would skim it all again.
				struct Taken{ Ticks Time; optional<Merge::Position> Where; uint32_t Generation; bool Past; bool Skimmed; };
				optional<Taken> taken, stop;
				let stops = [&]( Ticks next ){
					return opened && taken && taken->Past && !taken->Skimmed && next>taken->Time && (!taken->Generation || taken->Where) && _plan.Budget && _plan.Budget->Exhausted();
				};
				_skimmer.From( from, resume.has_value() );
				_stoppable = opened;//a stream reads its first record as it opens:  past a quiet node's, the skim stops with the budget.
				for( bool have = open(); have && !more; ){
					_stoppable = opened;
					let t = stream->Time();
					if( !t ){
						if( _plan.OneDay && day!=_days.end() && (!lastDay || *day<=*lastDay) ){
							if( !opened )
								decide();
							if( !more )
								nextDay = StartOf( *day, _tz );
							break;
						}
						have = open();
						continue;
					}
					if( _plan.Later && *t>*_plan.Later )
						break;//the range's last day, in order:  nothing after is in range.
					if( stops(*t) ){
						stop = taken;
						break;
					}
					let prior = _plan.Budget ? _plan.Budget->Taken : 0;
					stream->Take( r, where );//and reads the next, skimming the others' records before it.
					taken = Taken{ *t, where, _generation, *t>=from && (!resume || *t>*resume || (_atOffset && !past)), _plan.Budget && _plan.Budget->Taken>prior+1 };
					if( !opened )
						before.Take( r, *t );
					if( !Wants(r) || *t<from || (past && *t==*resume) )
						continue;
					if( resume && *t==*resume && !_atOffset ){
						if( auto& left = skip[*_joined.Slot(index(r))]; left ){
							--left;
							continue;
						}
					}
					if( !opened ){
						if( *t==earlier ){
							held.push_back( Pick(r, *t, where) );
							continue;
						}
						decide();
						if( more )
							break;
					}
					if( _emitted>=_dataLimit ){
						more = true;
						break;
					}
					emit( Pick(r, *t, where) );
				}
				_stoppable = false;
				if( !opened )
					decide();
				if( stop ){
					StopAt( stop->Time, stop->Where, stop->Generation, stream ? stream->Tracked() : nullptr );
					return;
				}
				if( more ){
					//A record at `later` is its node's closing bound when it is the node's last there:  known once the rest at
					//`later` are seen, which the next page returns again.
					if( _plan.Bounds && _plan.Later && _hasLast && _last==*_plan.Later ){
						if( Wants(r) && time(r)==*_plan.Later )
							following.insert( Canonical(r) );
						while( stream && stream->Time()==*_plan.Later ){
							stream->Take( r, where );
							if( Wants(r) )
								following.insert( Canonical(r) );
						}
						FlagLastAtLater( atLater, following );
					}
					Continue();
					return;
				}
				if( nextDay ){
					ContinueAt( *nextDay );
					return;
				}
				if( !_plan.Bounds || !_plan.Later )
					return;
				//The last page:  each node's last record at `later` is its closing bound, on this page or one before.
				for( let index : _plan.Nodes ){
					if( HadOf(index, *_plan.Later) )
						atLater.insert( index );
				}
				if( _hasLast && _last==*_plan.Later )
					FlagLastAtLater( atLater, {} );
				auto closing = LaterBounds( stream && stream->Peek() ? stream.get() : nullptr, *lastDay, atLater );
				std::ranges::move( closing, std::back_inserter(_result.Values) );
			}

			α Backward()ε->void{
				let later = *_plan.Later;
				let resume = _plan.Resume();
				let to = resume.value_or( later );
				let lastDay = Day0( to );
				let firstDay = _plan.Earlier ? optional<Day>{ Day0(*_plan.Earlier) } : nullopt;
				let first = !_plan.From;
				let closing = _plan.Bounds && _plan.Earlier;//the bounds at `earlier`, which the last page ends with.
				vector<uint32_t> skip( _plan.Nodes.size() );//at the resume time, what the pages before returned:  the node's last there.
				for( uint i=0; i<skip.size(); ++i )
					skip[i] = _plan.Had( i, to );
				absl::flat_hash_set<NodeIndex> atLater, atEarlier;
				Before before{ _plan, _joined, _tz };
				//Seeded once the walk reaches the range's first day, or ends short of it, so a page that ends with more, which
				//returns no closing bounds, reads no older file for them.  A later day's preamble records, all of its that
				//Before takes, wait for the seed, so Before takes everything in the order it always has:  of two at one time,
				//the later decides.
				bool seeded = !closing;
				vector<std::pair<HistoryRecord,Ticks>> preambles;
				let seed = [&]{
					if( std::exchange(seeded, true) )
						return;
					Seed( before, *firstDay );
					for( let& [r,t] : preambles )
						before.Take( r, t );
					preambles.clear();
				};
				bool opened = !( first && _plan.Bounds );//the opening bounds, from the first day read.
				bool more{};
				//Each day read forward, the latest kept, and returned reversed.
				struct Kept{ Picked Item; bool FirstAtEarlier; bool LastAtLater; };
				auto day = std::ranges::upper_bound( _days, lastDay );//one past the day to read.
				optional<Day> jump;//a day that held nothing jumps to the day of the latest start value.
				bool read{};//a day's file is read:  OneDay's.
				optional<Ticks> previousDay;//where OneDay ended the page.
				absl::flat_hash_set<NodeIndex> exhausted;//each index a preamble listed with no start value:  nothing of it before that day.
				//Every index of every node has nothing before the day, and the buffer nothing earlier:  nothing earlier is left.
				let ended = [&]( Day d ){
					return _buffered.lower_bound( d )==_buffered.begin() && std::ranges::all_of( std::views::iota(0u, (uint)_plan.Nodes.size()), [&]( uint slot ){
						return std::ranges::all_of( _joined.Indexes(slot), [&]( NodeIndex index ){ return exhausted.contains( index ); } );
					});
				};
				while( day!=_days.begin() && !more ){
					--day;
					if( jump && *day>*jump )
						continue;
					jump.reset();
					if( firstDay && *day<*firstDay )
						break;
					if( _plan.OneDay && read ){
						previousDay = StartOf( Day{sys_days{*day}+days{1}}, _tz )-1;
						break;
					}
					if( firstDay && *day==*firstDay )
						seed();
					let isLast = *day==lastDay;
					//A day that can hold nothing of the nodes is passed over unread.
					auto served = _files.Of( *day );
					if( !Holds(*day, served) )
						continue;
					let all = _plan.Bounds && (day==_days.begin() || (firstDay && *day==*firstDay) || isLast);
					auto stream = Open( *day, move(served), _plan.Earlier.value_or(Earliest), to, all, all, isLast && _plan.From ? &*_plan.From : nullptr );
					if( !stream )
						continue;
					read = true;
					std::deque<Kept> kept;
					let room = [&]{ return _dataLimit-_emitted+1; };//one past what the page can take, which says there is more.
					vector<Kept> atTo;//the records at the resume time, of which each node's first (all - skip) stay.
					absl::flat_hash_map<NodeIndex,uint32_t> countAtTo;
					absl::flat_hash_set<NodeIndex> seenAtEarlier;
					absl::flat_hash_set<NodeIndex> listed;//each index of a node the preamble lists.
					absl::flat_hash_set<NodeIndex> servedAtLater;//each node with a record at `later`, kept or not.
					absl::flat_hash_map<NodeIndex,Ticks> starts;//by index.
					HistoryRecord r;
					optional<Merge::Position> where;
					while( let t = stream->Time() ){
						if( *t>to )
							break;
						stream->Take( r, where );
						let preamble = r.has_node_added() && Bare( r.node_added() ) && *t==StartOf( *day, _tz ) && _joined.Slot( r.node_added().node_index() );
						if( preamble ){
							listed.insert( r.node_added().node_index() );
							if( r.node_added().has_start() )
								starts.insert_or_assign( r.node_added().node_index(), *PrimaryTime(r.node_added().start()) );
						}
						if( closing && seeded )
							before.Take( r, *t );
						else if( closing && preamble )
							preambles.emplace_back( r, *t );
						if( !Wants(r) || (_plan.Earlier && *t<*_plan.Earlier) )
							continue;
						let node = Canonical( r );
						if( isLast && *t==later )
							servedAtLater.insert( node );
						Kept k{ Pick(r, *t, where), _plan.Earlier && *t==*_plan.Earlier && seenAtEarlier.insert(node).second, false };
						if( resume && *t==*resume && !_atOffset ){
							atTo.push_back( move(k) );
							++countAtTo[node];
							continue;
						}
						kept.push_back( move(k) );
						if( kept.size()>room() )
							kept.pop_front();
					}
					for( let index : listed ){
						if( !starts.contains(index) )
							exhausted.insert( index );
					}
					for( auto& k : atTo ){
						let index = k.Item.Value.node_index();
						if( auto& left = countAtTo[index]; left>skip[*_joined.Slot(index)] ){
							--left;
							kept.push_back( move(k) );
							if( kept.size()>room() )
								kept.pop_front();
						}
					}
					if( !opened ){//each node's last record at `later` opens the page as its bound.
						opened = true;
						absl::flat_hash_set<NodeIndex> flagged;
						for( auto& k : kept | std::views::reverse ){
							if( k.Item.Time!=later )
								break;
							k.LastAtLater = flagged.insert( k.Item.Value.node_index() ).second;
						}
						atLater = servedAtLater;
						Opening( LaterBounds(isLast && stream->Peek() ? stream.get() : nullptr, lastDay, atLater) );
						while( kept.size()>room() )
							kept.pop_front();
					}
					else if( isLast ){
						absl::flat_hash_set<NodeIndex> flagged;
						for( auto& k : kept | std::views::reverse ){
							if( k.Item.Time!=later )
								break;
							k.LastAtLater = !HadOf( k.Item.Value.node_index(), later ) && flagged.insert( k.Item.Value.node_index() ).second;
						}
					}
					if( kept.empty() ){
						optional<Day> target;
						if( auto late = _buffered.lower_bound(*day); late!=_buffered.begin() )
							target = std::prev( late )->first;
						//Each node's last record before the day, by each of its indexes:  a listed one's start value, none of one
						//with nothing before, and the newest of one that left, or joined later, when that is before the day.  One
						//with neither may have records in the days between.
						optional<Ticks> latest;
						let dayStart = StartOf( *day, _tz );
						let ends = std::ranges::all_of( std::views::iota(0u, (uint)_plan.Nodes.size()), [&]( uint slot ){
							for( let index : _joined.Indexes(slot) ){
								optional<Ticks> last;
								if( exhausted.contains(index) )
									continue;
								else if( auto p = starts.find(index); p!=starts.end() )
									last = p->second;
								else if( auto p = _files.Newest.find(index); p!=_files.Newest.end() && p->second<dayStart )
									last = p->second;
								else
									return false;
								latest = std::max( latest.value_or(*last), *last );
							}
							return true;
						});
						if( ends ){
							if( latest )
								target = std::max( target.value_or(Day0(*latest)), Day0(*latest) );
							if( !target )
								break;//every node joined with nothing before:  nothing earlier.
							jump = target;
						}
						continue;
					}
					for( auto& k : kept | std::views::reverse ){
						if( _emitted>=_dataLimit ){
							more = true;
							break;
						}
						if( k.FirstAtEarlier )
							atEarlier.insert( k.Item.Value.node_index() );
						Emit( move(k.Item), _plan.Bounds && (k.LastAtLater || k.FirstAtEarlier) );
					}
					if( (_plan.Full && _emitted>=_dataLimit) || (!more && ended(*day)) )
						break;
				}
				if( !opened )//no day held a record at `later`:  the opening bounds alone serve it.
					Opening( LaterBounds(nullptr, lastDay, {}) );
				if( more ){
					Continue();
					return;
				}
				if( previousDay ){
					ContinueAt( *previousDay );
					return;
				}
				if( !closing )
					return;
				seed();
				for( let index : _plan.Nodes ){
					if( HadOf(index, *_plan.Earlier) )
						atEarlier.insert( index );
				}
				auto ending = EarlierBounds( before, atEarlier );
				std::ranges::move( ending, std::back_inserter(_result.Values) );
			}

			const Plan& _plan;
			const time_zone& _tz;
			Files _files;
			Joined _joined;
			bool _stoppable{};//the page can stop at the record the stream gives next:  the skimmer's to know.
			Skimmer _skimmer{ _joined, _plan.Budget, _stoppable };
			SL _sl;
			std::map<Day,vector<HistoryRecord>> _buffered;
			vector<Day> _days;//each with a file or buffered records.
			Day _walkFrom{};//the earliest day the opening bounds have looked at:  where the walk back goes on from.
			ReadResult _result;
			uint _opened{};//the opening bounds, which lead _result.Values.
			uint _dataLimit{ _plan.Limit };//what the page's values may come to, the opening bounds taken out.
			uint _emitted{};
			bool _hasLast{};
			Ticks _last{};//the last value's time, and each node's count at it.
			vector<uint32_t> _counts;
			optional<Merge::Position> _where;//the last value's place in its file.
			bool _lastArchive{};
			uint32_t _lastGeneration{};
			uint32_t _generation{};//the open day's.
			bool _atOffset{};//the open day resumed at the continuation's offset.
		};
	}

	α Group::Remember( NodeIndex index, const ExNodeId& node )ι->void{
		if( _nodeOf.try_emplace(index, node).second )
			_byNode[node].push_back( index );
	}
	α Group::Index( SL sl )ε->void{
		ul _{ _indexing };
		if( _indexed )
			return;
		vector<std::pair<NodeIndex,ExNodeId>> listed;
		for( let day : Days(_store->Config.Path, Name(), false, sl) ){
			optional<GroupFiles::Served> served;
			try{
				ul _{ _filesMutex };
				served = _files->Serve( day, sl );
			}
			catch( Exception& e ){
				e.SetLevel( ELogLevel::Error );
				continue;
			}
			if( !served )
				continue;
			for( auto& [index,member] : served->Preamble )
				listed.emplace_back( index, move(member.Node) );
		}
		ul _{ _mutex };
		for( let& [index,node] : listed )
			Remember( index, node );
		_indexed = true;
	}
	α Group::Join( vector<NodeIndex> nodes )Ι->Joined{
		vector<optional<ExNodeId>> ids;
		ids.reserve( nodes.size() );
		for( let index : nodes ){
			auto p = _nodeOf.find( index );
			ids.emplace_back( p==_nodeOf.end() ? optional<ExNodeId>{} : p->second );
		}
		Joined y{ move(nodes), ids };
		for( let& id : ids ){
			if( !id )
				continue;
			for( let index : _byNode.find(*id)->second )
				y.Seed( index, *id );
		}
		return y;
	}
	α Group::Read( const ReadRequest& request, SL sl )ε->ReadResult{
		let& tz = *_store->Config.TimeZone;
		Index( sl );
		const Plan plan{ request, _store->Config.ReadLimit, sl };
		if( plan.Budget && plan.Budget->Exhausted() )
			return deferred( request.Continuation, plan.Crc, plan.Nodes.size() );
		vector<Buffered> snapshot;
		Files files;
		optional<Joined> joined;
		if( !plan.Modified ){//a modified read serves the modifications files alone, which hold no buffered record and jump nowhere.
			ul _{ _filesMutex };
			{
				ul _{ _mutex };
				joined.emplace( Join(plan.Nodes) );
				snapshot = Snapshot( [&joined]( NodeIndex index ){ return joined->Slot( index ).has_value(); } );
			}
			flat_set<Day> days;//whose files a flush may write the snapshot's records to once the lock is let go.
			for( let& b : snapshot )
				days.insert( DayOf(PrimaryTime(b.Item), tz) );
			for( let day : days )
				files.Taken.emplace( day, _files->Serve(day, sl) );
			for( uint slot=0; slot<joined->Count(); ++slot ){
				for( let index : joined->Indexes(slot) ){
					if( let newest = _files->Newest(index) )
						files.Newest.try_emplace( index, *PrimaryTime(*newest) );
				}
			}
		}
		else{
			ul _{ _mutex };
			joined.emplace( Join(plan.Nodes) );
		}
		//After the lock:  a file made or gone meanwhile holds none of the snapshot's records.
		files.OnDisk = Days( _store->Config.Path, Name(), plan.Modified, sl );
		files.Serve = [this, sl]( Day day ){
			ul _{ _filesMutex };
			return _files->Serve( day, sl );
		};
		files.Mods = [this, sl]( Day day ){
			ul _{ _filesMutex };
			return _files->ServeMods( day, sl );
		};
		auto page = Reading{ plan, tz, move(files), move(*joined), fileRecords(snapshot, false), sl }.Page();
		page.NoData = page.Values.empty() && page.Continuation.empty() && plan.Empty();
		return page;
	}

	//The snapshot as Subscribe took it (spec *Subscriptions*):  the read's arguments, the buffer's records of its nodes, and
	//each day file and modifications file from the subscription's day on as it stood, served under the files lock, so a
	//page reads a live file through the runs it then had and an archive through the file then there, however the flushes
	//move on.  A day before that, which only the opening bounds look at, is served as a page reaches it.  The last page
	//lets the files and the buffer's records go.
	struct Subscription::State final{
		sp<Hist::Store> Shared;
		ReadRequest Request;
		Joined Join;//the nodes' indexes at the subscription.
		Day FromDay;
		vector<Day> OnDisk;
		std::map<Day,optional<GroupFiles::Served>> Taken;//each day's value file from FromDay:  none for a day with none.
		std::map<Day,optional<GroupFiles::Served>> Mods;//each day's modifications file from FromDay the same way.
		std::map<Day,vector<HistoryRecord>> Buffered;//by day, as a page reads it.
		string Continuation;
		bool Done{};
	};
	Subscription::Subscription( wp<Group> group, wp<const Registration> registration, up<State> state )ι:
		_group{ move(group) }, _registration{ move(registration) }, _state{ move(state) }{}
	Subscription::~Subscription(){ End(); }
	α Subscription::End()ι->void{
		auto group = std::exchange( _group, {} ).lock();
		auto registration = _registration.lock();//none once the group let it go.
		if( group && registration )
			group->Unsubscribe( registration );
	}
	α Subscription::Next( uint limit, SL sl )ε->ReadResult{
		auto& state = *_state;
		if( state.Done )
			return {};
		auto request = state.Request;
		request.Limit = limit;
		request.Continuation = state.Continuation;
		const Plan plan{ request, state.Shared->Config.ReadLimit, sl };
		Files files;
		files.OnDisk = move( state.OnDisk );
		files.Taken = move( state.Taken );
		files.Serve = [&state, group=_group, sl]( Day day )->optional<GroupFiles::Served> {
			if( day>=state.FromDay )//a file made since holds only records the subscriber was given.
				return nullopt;
			auto g = group.lock();
			if( !g )
				return nullopt;
			ul _{ g->_filesMutex };
			return g->_files->Serve( day, sl );
		};
		files.Mods = [&state, group=_group, sl]( Day day )->optional<GroupFiles::Served>{
			if( day>=state.FromDay ){
				auto p = state.Mods.find( day );
				return p==state.Mods.end() ? optional<GroupFiles::Served>{} : p->second;
			}
			auto g = group.lock();
			if( !g )
				return nullopt;
			ul _{ g->_filesMutex };
			return g->_files->ServeMods( day, sl );
		};
		ReadResult page;
		{//the snapshot lent to the page, not copied for it, and taken back however the page ends.
			Reading reading{ plan, *state.Shared->Config.TimeZone, move(files), state.Join, move(state.Buffered), sl };
			absl::Cleanup back = [&]{
				auto [read, buffered] = reading.Release();
				state.OnDisk = move( read.OnDisk );
				state.Taken = move( read.Taken );
				state.Buffered = move( buffered );
			};
			page = reading.Page();
		}
		state.Continuation = page.Continuation;
		state.Done = page.Continuation.empty();
		page.NoData = page.Values.empty() && state.Done && plan.Empty();
		if( state.Done ){//the files go with the last page, not at the end of the stream.
			state.Taken = {};
			state.Mods = {};
			state.Buffered = {};
			state.OnDisk = {};
		}
		return page;
	}
	α Subscription::OpenFiles()Ι->uint{
		let served = []( let& days ){ return (uint)std::ranges::count_if( days, []( let& day ){ return day.second.has_value(); } ); };
		return served( _state->Taken )+served( _state->Mods );
	}

	α Group::Subscribe( sp<ISubscriber> subscriber, vector<NodeIndex> nodes, UA_DateTime from, SL sl )ε->up<Subscription>{
		THROW_IFSL( !subscriber, "A subscription needs a subscriber." );
		THROW_IFSL( nodes.empty(), "A subscription names no nodes." );
		Index( sl );
		let& tz = *_store->Config.TimeZone;
		auto state = mu<Subscription::State>( Subscription::State{.Shared=_store, .Request={ .Nodes=nodes, .Start=from, .Bounds=true }, .FromDay=DayOf( from, tz )} );
		sp<const Registration> registration;
		vector<Buffered> snapshot;
		{
			ul _{ _filesMutex };
			state->OnDisk = Days( _store->Config.Path, Name(), false, sl );
			for( let day : state->OnDisk ){
				if( day>=state->FromDay )
					state->Taken.emplace( day, _files->Serve(day, sl) );
			}
			for( let day : Days(_store->Config.Path, Name(), true, sl) ){
				if( day>=state->FromDay )
					state->Mods.emplace( day, _files->ServeMods(day, sl) );
			}
			ul _{ _mutex };
			THROW_IFSL( _closed || _stopped, "Group '{}' was removed or has stopped.", Name() );
			state->Join = Join( move(nodes) );
			registration = ms<const Registration>( move(subscriber), state->Join.Named() );
			snapshot = Snapshot( [&state]( NodeIndex index ){ return state->Join.Slot( index ).has_value(); } );
			_subscribers.push_back( registration );
		}
		state->Buffered = byDay( fileRecords(snapshot, true), tz );
		return up<Subscription>{ new Subscription{weak_from_this(), registration, move(state)} };
	}

	α Group::Earliest( SL sl )Ε->optional<TimePoint>{
		let days = Days( _store->Config.Path, Name(), false, sl );
		return days.empty() ? optional<TimePoint>{} : Chrono::DayStart( days.front(), *_store->Config.TimeZone );
	}
}
namespace Jde::Opc{
	α Hist::Last( GroupFiles& files, const std::chrono::time_zone& tz, uint readLimit, NodeIndex index, Ticks through, SL sl )ε->optional<Proto::DataValue>{
		const ReadRequest request{ .Nodes={index}, .End=through, .Limit=1 };
		Plan plan{ request, readLimit, sl };
		plan.Full = true;
		Files f;
		f.OnDisk = Days( files.Root(), files.Name(), false, sl );
		if( let newest = files.Newest(index) )
			f.Newest.try_emplace( index, *PrimaryTime(*newest) );
		f.Serve = [&files, sl]( Day day ){ return files.Serve( day, sl ); };
		f.Mods = [&files, sl]( Day day ){ return files.ServeMods( day, sl ); };
		auto page = Reading{ plan, tz, move(f), Joined{request.Nodes}, vector<HistoryRecord>{}, sl }.Page();//by the index alone:  a start value is its own index's.
		if( page.Values.empty() )
			return nullopt;
		return move( page.Values.front().Value );
	}
}