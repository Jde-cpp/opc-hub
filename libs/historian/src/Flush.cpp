#include "Edits.h"
#include <absl/synchronization/notification.h>
#include <jde/fwk/process/execution.h>
#include "Reads.h"
#include "Store.h"

#define let const auto

namespace Jde::Opc::Hist{
	using namespace std::chrono;
	constexpr ELogTags _tags{ ELogTags::IO };
	constexpr uint PurgeBatch{ 8 };//the days of a sweep's a flush removes in one hold of the files lock.

	//The historian's end gave up on the flush, and has let its lock go:  no write of the flush starts after.  One already
	//under way, a scan or a write the OS has, still finishes.
	struct Abandoned final : std::exception{};

	Ω setTime( Record& change, TimePoint ts )ι->void{
		if( auto added = get_if<NodeAdded>(&change) )
			added->Ts = ts;
		else
			get<NodeRemoved>( change ).Ts = ts;
	}
	//BlockAwait's, until deadline:  false when the group's flushes haven't settled by then, as when the io_context stopped
	//with a write out, which drops its resume.  The coroutine owns the awaitable, so a resume after that is harmless.
	Ω settled( sp<FlushAwait> settling, steady_clock::time_point deadline )ι->bool{
		auto done = ms<absl::Notification>();
		[]( sp<FlushAwait> settling, sp<absl::Notification> done )->VoidTask{
			try{
				co_await *settling;
			}
			catch( const Exception& )
			{}
			done->Notify();
		}( move(settling), done );
		return done->WaitForNotificationWithTimeout( absl::FromChrono(deadline-steady_clock::now()) );
	}

	α FlushAwait::await_ready()ι->bool{
		if( _group->Waits(_flush) )
			return false;
		_result = true;
		return true;
	}
	α FlushAwait::Suspend()ι->void{ _group->Request( *this ); }
	α Group::Waits( bool flush )Ι->bool{
		ul _{ _mutex };
		return !_ended && ( flush || _flushing || (_pending && !Written()) );
	}
	α Group::Flush( SL sl )ι->FlushAwait{ return FlushAwait{ shared_from_this(), true, sl }; }
	α Group::Settled( SL sl )ι->FlushAwait{ return FlushAwait{ shared_from_this(), false, sl }; }

	α Group::Request( FlushAwait& waiter )ι->void{
		bool waits{}, start{};
		{
			ul _{ _mutex };
			if( (waits = !_ended && (waiter._flush || _flushing || (_pending && !Written()))) ){
				( waiter._flush ? _waiters : _settling ).push_back( &waiter );
				start = !std::exchange( _flushing, true );
			}
		}
		if( !waits )//a flush ended since await_ready.
			waiter.Resume( true );
		else if( start )
			Flushing( shared_from_this() );
	}
	α Group::Request()ι->void{
		bool start;
		{
			ul _{ _mutex };
			if( _ended || (_closed && Written()) )
				return;
			_again = true;
			start = !std::exchange( _flushing, true );
		}
		if( start )
			Flushing( shared_from_this() );
	}

	α Group::Purge( vector<year_month_day> days, sp<Swept> swept )ι->void{
		optional<Purging> stale;//a sweep's that no flush got to:  its days are among these.
		{
			ul _{ _mutex };
			if( _ended || (_closed && Written()) )//no flush of its own is to come:  the next sweep takes them, the group no longer hosted.
				return;
			stale = std::exchange( _purge, Purging{move(days), move(swept)} );
		}
		stale.reset();//outside the lock:  the last share of a count says it, and tells the host.
		Request();
	}
	α Group::Zip( vector<year_month_day> days, year_month_day before, sp<Swept> swept )ι->void{
		optional<Zipping> stale;//as Purge's.
		{
			ul _{ _mutex };
			if( _ended || (_closed && Written()) )
				return;
			stale = std::exchange( _zip, Zipping{move(days), before, move(swept)} );
		}
		stale.reset();
		Request();
	}

	α Group::Start()ι->void{
		bool recovers, archived;
		{
			ul _{ _filesMutex };
			recovers = _files->Recovers();
			archived = _files->Archived();
		}
		{
			ul _{ _mutex };//so neither timer runs, and stores the next id, before its own is stored.
			_timer = Schedule( _store->Config.Delay );
			_midnight = ScheduleMidnight();
			_archived = archived;
		}
		if( recovers )//on the clock's hop:  the historian's lock is held here.
			Schedule( Duration::zero() );
	}
	//A day's rewrite is due `delay` after the day ends, so the next is the first such time after now.
	α Group::ScheduleMidnight()ι->IClock::TimerId{
		auto& clock = *_store->Time;
		let delay = _store->Config.Delay;
		return clock.Schedule( Chrono::NextDayStart(clock.Now()-delay, *_store->Config.TimeZone)+delay, [weak=weak_from_this()]{
			if( auto group = weak.lock() )
				group->Midnight();
		});
	}
	α Group::Midnight()ι->void{
		{
			ul _{ _mutex };//with the check, so a stop that comes between can't miss the id.
			if( _ended || _stopped )
				return;
			_midnight = ScheduleMidnight();
		}
		Request();
	}
	α Group::Stopping()ι->void{
		Timers timers;
		bool start{};
		let now = _store->Time->Now();
		Effects effects;
		vector<sp<const Registration>> ended;
		{
			ul _{ _mutex };
			_stopped = true;
			timers = Disarm();
			for( auto&& [index,node] : _nodes ){//the stop is a break, so each pending value is stored as at its interval's end.
				if( node.Pending )
					Settle( index, node, now, effects );
			}
			ended = std::exchange( _subscribers, {} );//after the settles, which stream:  nothing more is stored for them to hear of.
			if( Execution::Running() ){//marked here, so Stopped waits for it however late the executor starts it.
				if( _flushing )
					_again = true;
				else
					start = _flushing = true;
			}
		}
		Cancel( timers );
		effects.Pushed.Flush = false;//the last flush, started here, takes what the settles stored.
		Finish( move(effects) );
		for( let& registration : ended )
			registration->Subscriber->OnEnded( ESubscriptionEnd::Stopped );
		if( start )//on the executor, so every group's runs at once, and a write that never returns holds none of this thread.
			Post( [self=shared_from_this()]{ self->Flushing( self ); } );
	}
	α Group::Stopped( steady_clock::time_point deadline )ι->void{
		let wait = Execution::Running();//a flush's writes return on the executor, so a stop waits for one only while that runs.
		bool out{};
		Timers timers;
		uint held;
		vector<up<Editing>> edits;
		optional<Purging> purge;//a sweep's that no flush got to, let go outside the lock.
		optional<Zipping> zip;
		for( ;; ){
			{
				ul _{ _mutex };
				if( !_flushing || !wait || out ){
					_ended = true;
					timers = Disarm();
					held = _changes.size()+_values.size();
					edits = move( _edits );
					purge = std::exchange( _purge, {} );
					zip = std::exchange( _zip, {} );
					break;
				}
			}
			out = !settled( ms<FlushAwait>(shared_from_this(), false, SRCE_CUR), deadline );
		}
		Cancel( timers );
		Failed( edits, Ƒ("Group '{}' ended before the edit was written.", Name()) );
		if( out )
			ERR( "Group '{}' stopped with a flush still out at hist's stop limit:  what it took may not be in its files.", Name() );
		if( held )
			ERR( "Group '{}' stopped holding {} records it couldn't write.", Name(), held );
	}
	α Group::Ended()Ι->bool{
		ul _{ _mutex };
		return _ended;
	}
	α Group::Flushed()Ι->optional<TimePoint>{
		ul _{ _filesMutex };
		return _files->LastFlush().Time();
	}
	α Group::Runs( year_month_day day )Ι->vector<Run>{
		ul _{ _filesMutex };
		let file = _files->Find( day );
		return file ? file->Runs : vector<Run>{};
	}

	α Group::Flushing( sp<Group> /*self*/ )ι->VoidTask{
		auto& clock = *_store->Time;
		let& tz = *_store->Config.TimeZone;
		Membership members;
		members.Current = [this]{
			ul _{ _mutex };
			vector<std::pair<NodeIndex,Membership::Node>> y;
			y.reserve( _nodes.size() );
			for( let& [index,node] : _nodes )
				y.emplace_back( index, Membership::Node{node.Id, false, node.Declared} );
			return y;
		};
		members.Find = [this]( NodeIndex index )->optional<Membership::Node> {
			ul _{ _mutex };
			if( auto p = _nodes.find(index); p!=_nodes.end() )
				return Membership::Node{ p->second.Id, false, p->second.Declared };
			auto p = _gone.find( index );
			return p==_gone.end() ? optional<Membership::Node>{} : Membership::Node{ p->second, true };
		};
		members.Last = [this]( NodeIndex index, Ticks through )->optional<Proto::DataValue> {
			_filesMutex.AssertHeld();//Prepare's, under the lock.
			return Last( *_files, *_store->Config.TimeZone, _store->Config.ReadLimit, index, through, SRCE_CUR );
		};
		//A zip that gave way to a waiter or an edit, which the next pass goes on with.
		struct Paused final{ Zipping Request; Hist::Zip Archive; };
		optional<Paused> paused;
		for( bool again{ true }; again; ){
			TimePoint taken;
			auto shared = ms<vector<Buffered>>();//the batch, which _taken shares with reads:  changed only under _mutex once it does.
			auto& batch = *shared;
			vector<FlushAwait*> waiters, settled;
			vector<up<Editing>> edits;
			bool stopping, over, closed;
			optional<Purging> purge;
			optional<Zipping> zip;//one day of a sweep's, gzipped after this pass's writes.
			vector<Day> due;//each day whose file becomes its archive, records for it or not:  the ending leaves them to the next start.
			{
				//Under the files lock throughout, which a read takes before its look at the buffer:  so none sees the batch in
				//neither, between the buffer and Taking.
				ul _{ _filesMutex };
				{
					ul _{ _mutex };
					waiters = std::exchange( _waiters, {} );
					edits = std::exchange( _edits, {} );
					_again = false;
					_pending = false;//this pass takes what Close left.
					taken = clock.Now();//with the buffer, so this flush holds every record that arrived before it and none after.
					over = _store->Buffered()>_store->Config.MaxBuffer;
					batch = Take( taken );
					members.NextIndex = Issued() ? _nextIndex : 0;
					stopping = _stopped;
					closed = _closed;
					//A few days a pass, so a read waits for no more between them:  the next pass takes the rest.  None once the
					//group stops, its lock on hist.path let go soon after:  the next start's sweep takes them.
					if( _purge && !_ended && !stopping ){
						let take = std::min<uint>( _purge->Days.size(), PurgeBatch );
						purge = Purging{ {_purge->Days.begin(), _purge->Days.begin()+take}, _purge->Count };
						_purge->Days.erase( _purge->Days.begin(), _purge->Days.begin()+take );
						if( _purge->Days.empty() )
							_purge.reset();
						else
							_again = true;
					}
					//A day a pass, so what the group buffers meanwhile waits for no more than one.
					if( _zip && !_ended && !stopping ){
						if( !paused ){
							zip = Zipping{ {_zip->Days.front()}, _zip->Before, _zip->Count };
							_zip->Days.erase( _zip->Days.begin() );
						}
						if( _zip->Days.empty() )
							_zip.reset();
						else
							_again = true;
					}
				}
				_files->Present( DayOf(UADateTime{taken}.UA(), tz) );
				_files->Expire( taken );
				if( purge ){//before the flush's own writes, so none of a day's is out.
					let purged = _files->Purge( purge->Days, SRCE_CUR );
					for( let day : purge->Days )
						_failingDays.erase( day );
					purge->Count->Add( purged.Days, purged.Bytes, purged.Failed, purged.Error );
				}
				if( closed )
					_files->Retire();
				if( !stopping )
					due = _files->Due( taken );
				//A membership change also goes, at the start of its day, to each later day's file there already is, so every
				//file maps its own nodes and the newest holds the whole membership.  One made after takes it in its preamble.
				for( uint i=0, size=batch.size(); i<size; ++i ){
					if( batch[i].Copied || std::holds_alternative<DataValue>(batch[i].Item) )
						continue;
					batch[i].Copied = true;
					for( let later : _files->LaterDays(DayOf(PrimaryTime(batch[i].Item), tz)) ){
						auto copy = batch[i];
						setTime( copy.Item, UADateTime{StartOf(later, tz)}.Time() );
						batch.push_back( move(copy) );
					}
				}
				//Stable, so of two records at one time the first to arrive stays first:  a marker before the value that ends its gap.
				std::ranges::stable_sort( batch, {}, []( let& buffered ){ return PrimaryTime(buffered.Item); } );
				ul _{ _mutex };
				Taking( shared );
			}
			purge.reset();//outside the locks, as Purge's.
			//A host waiting on it, an edit, or the historian's end, tries every day again; the clock only those whose `delay` is up.
			let retryAll = !waiters.empty() || !edits.empty() || stopping;
			//A failing day whose `delay` isn't up.  One more than `delay` off was set before a clock set back since:  due, so the
			//wait is never longer.
			let waiting = [&]( optional<TimePoint> retry ){ return retry && !retryAll && taken<*retry && *retry-taken<=_store->Config.Delay; };
			//Each day's file the flush may write is opened first here, outside the files lock:  its first-open scan reads the
			//file through the file awaitables, which the flush awaits rather than blocks an executor thread for under the lock
			//in Prepare.  A day Prepare still finds unopened, or an opening that fails, it opens there as before.  One still
			//waiting isn't opened, as Prepare won't open it, so a failure stored for Prepare is always its to throw.
			{
				vector<Day> days{ due };
				for( let& buffered : batch )
					days.push_back( DayOf(PrimaryTime(buffered.Item), tz) );
				std::ranges::sort( days );
				let [dup, end] = std::ranges::unique( days );
				days.erase( dup, end );
				vector<std::tuple<Day,fs::path,bool>> toScan;
				{
					ul _{ _filesMutex };
					for( auto p = days.begin(); p!=days.end(); ){
						let failing = _failingDays.find( *p );
						p = failing!=_failingDays.end() && waiting( failing->second ) ? days.erase( p ) : std::next( p );
					}
					toScan = _files->ToScan( days );
				}
				for( auto& [day,path,through] : toScan ){
					if( Ended() )
						break;//Prepare's to abandon.
					try{
						Opening opening{ move(path), StartOf(day, tz), through };
						auto next = opening.Next();
						for( ; next==ENext::More && !Ended(); next = opening.Next() ){
							let w = *opening.Wants();
							opening.Feed( co_await IO::ReadAwait{opening.File(), IO::ReadOptions{.Offset=w.Offset, .Size=w.Size}} );
						}
						if( next==ENext::More )
							break;//the end gave up on the flush mid-scan (Stopped):  a file read in part is no file to adopt.
						ul _{ _filesMutex };
						_files->Adopt( day, opening.Take() );
					}
					catch( runtime_error& e ){//Prepare throws it for the day, as its own open would have, rather than open the file again.
						let p = dynamic_cast<Exception*>( &e );
						ul _{ _filesMutex };
						_files->Adopt( day, p ? p->Move() : mu<Exception>(move(e)) );
					}
				}
			}
			//An archive too, on retryAll's terms:  the clock's flushes rewrite one at most once per `delay`, holding its records
			//meanwhile, unless the buffers are past maxBuffer:  those are flushed, not trimmed.
			let mergeNow = retryAll || over;

			//Each day on its own, so one that stays unwritable holds back only its own records.  A later day's file made
			//meanwhile takes its start values without them, and they land as late records do.
			vector<uint> held;//into batch.
			bool progressed{}, discarded{}, failing{};
			flat_set<Day> deferring;//each archive whose records it held for the archive's next rewrite.
			auto nextDue = due.begin();
			for( uint done{}; done<batch.size() || nextDue!=due.end(); ){
				let first = done<batch.size() ? optional<Day>{ DayOf(PrimaryTime(batch[done].Item), tz) } : nullopt;
				let day = first && ( nextDue==due.end() || *first<=*nextDue ) ? *first : *nextDue;
				if( nextDue!=due.end() && *nextDue==day )
					++nextDue;
				auto end = done;//none of the batch, for a day that is only due.
				if( first==day ){
					let next = StartOf( year_month_day{sys_days{day}+days{1}}, tz );
					for( ++end; end<batch.size() && PrimaryTime(batch[end].Item)<next; )
						++end;
				}
				optional<TimePoint> retry;//when the day, failing, is tried again.
				bool deferred{};//an archive's records, held for its next rewrite.
				{
					ul _{ _filesMutex };
					if( auto p = _failingDays.find(day); p!=_failingDays.end() )
						retry = p->second;
					deferred = done<end && !mergeNow && _files->Deferred( day, taken );
				}
				bool failed = waiting( retry );
				if( !failed && !deferred && retry && done<end ){//one that failed is opened first, before its backlog is converted for a write that fails the same way.
					ul _{ _filesMutex };
					if( !_files->Openable(day) ){
						failed = true;
						_failingDays.insert_or_assign( day, taken+_store->Config.Delay );
					}
				}
				if( !failed && !deferred ){
					vector<Proto::HistoryRecord> records;
					vector<uint> warned;//so a day that fails doesn't warn of them again on each retry.
					for( auto i = done; i<end; ++i ){
						try{
							records.push_back( ToProto(batch[i].Item) );
							if( auto value = get_if<DataValue>(&batch[i].Item); value && value->Unsupported )
								warned.push_back( i );
						}
						catch( Exception& e ){//no file form, so it is left out.
							e.SetLevel( ELogLevel::Error );
						}
					}
					if( !warned.empty() ){
						ul _{ _mutex };
						for( let i : warned )
							get<DataValue>( batch[i].Item ).Unsupported = false;
					}
					DayWrite write;
					try{
						if( !records.empty() || done==end ){
							{
								//A zipped day's archive, inflated here outside the lock just before its write, where Prepare finds it:  one
								//day at a time, so a batch over many holds no more inflated than the group keeps.
								optional<GroupFiles::Served> zipped;
								{
									ul _{ _filesMutex };
									zipped = _files->ToInflate( day, SRCE_CUR );
								}
								if( zipped && !Ended() ){
									try{
										zipped->Opened( SRCE_CUR );
									}
									catch( Exception& e ){
										e.SetLevel( ELogLevel::Debug );//Prepare's to say.
									}
								}
								ul _{ _filesMutex };
								if( Ended() )
									throw Abandoned{};
								write = _files->Prepare( day, move(records), members, taken );
							}
							if( auto run = get_if<Pending>(&write) ){
								if( Ended() )
									throw Abandoned{};
								co_await run->Write();
								ul _{ _filesMutex };
								_files->Commit( move(*run) );
								progressed = true;
								ul _{ _mutex };
								Wrote( done, end );
							}
							else if( auto archive = get_if<Rewrite>(&write) ){
								for( auto part = archive->Next(); part!=IO::Records::EPart::Done; part = archive->Next() ){
									if( Ended() )
										throw Abandoned{};
									if( part==IO::Records::EPart::More ){//the rewrite's merge wants bytes of the file it merges.
										let w = *archive->Wants();
										archive->Feed( co_await IO::ReadAwait{archive->File(), IO::ReadOptions{.Offset=w.Offset, .Size=w.Size}} );
									}
									else
										co_await archive->Write();
								}
								ul _{ _filesMutex };
								if( Ended() )//the rename, above all, which would replace the day's file outside the lock.
									throw Abandoned{};
								_files->Commit( move(*archive), taken );
								progressed = true;
								ul _{ _mutex };
								Wrote( done, end );
							}
							else if( done<end ){
								discarded = true;
								ul _{ _mutex };
								Wrote( done, end );
							}
						}
					}
					catch( Exception& e ){
						e.SetLevel( retry ? ELogLevel::Debug : ELogLevel::Error );//said once, at Error, when it began.
						failed = true;
					}
					catch( const Abandoned& ){//said by Stopped.
						failed = true;
					}
					catch( const std::exception& e ){
						LOG( retry ? ELogLevel::Debug : ELogLevel::Error, _tags, "Group '{}' could not write its records:  {}", Name(), e.what() );
						failed = true;
					}
					ul _{ _filesMutex };
					if( failed ){
						_failingDays.insert_or_assign( day, taken+_store->Config.Delay );
						if( let archive = get_if<Rewrite>(&write) )
							_files->Abandon( *archive );
					}
					else if( retry ){
						_failingDays.erase( day );
						DBG( "Group '{}' is writing its {} file again.", Name(), DayDirectory(day).string() );
					}
				}
				if( failed || deferred )
					std::ranges::copy( std::views::iota(done, end), std::back_inserter(held) );
				failing = failing || ( failed && done<end );
				if( deferred )
					deferring.insert( day );
				done = end;
			}

			bool failed = !held.empty();
			for( auto& edit : edits ){//the days whose records went back to the buffer:  their files lack what the edit would look at.
				for( let i : held )
					edit->Unflushed.insert( DayOf(PrimaryTime(batch[i].Item), tz) );
			}
			{
				ul _{ _mutex };
				_failing = failing && !progressed;
				_deferred = !deferring.empty() && !failing && !progressed;
				_deferredDays = move( deferring );
				if( !failed )
					PruneGone();
			}
			if( failed ){
				if( Return(batch, move(held)) ){
					if( failing )
						_store->Trim();
					else{//held only for an archive's next rewrite, which the buffers passing maxBuffer brings on.
						ul _{ _mutex };
						_again = true;
					}
				}
			}
			else{
				{
					ul _{ _filesMutex };
					failed = !_files->SyncRenamed();
				}
				//After its data files, and only for a flush that wrote all it took, so it never claims records that aren't durable:
				//an archive's whose rename may not yet survive a power loss among them.
				failed = failed || Ended();
				if( !discarded && !failed ){
					try{
						IO::Records::Flushed::Slot slot;
						{
							ul _{ _filesMutex };
							slot = _files->LastFlush().Next( taken, _files->RecoverFrom(taken) );
						}
						co_await slot.Write();
						{
							ul _{ _filesMutex };
							_files->LastFlush().Wrote( slot );
						}
						ul _{ _mutex };
						_dropping = false;//so a drop after begins a new streak, warned of again.
					}
					catch( Exception& e ){
						e.SetLevel( ELogLevel::Error );
						failed = true;
					}
				}
			}

			//After the batch:  the start-value corrections its records reach, then each edit, its value files, its
			//modifications and its corrections.  Each step is planned under the files lock and written outside it, one write
			//at a time, as the batch is.  A write that fails is said, and what it was for fails with it:  a correction waits
			//for the next record or edit to reach the file, and an edit's day answers with the failure.
			bool abandoned{};
			for( uint step{}; !abandoned; ++step ){
				auto jobs = Step( step, edits, members, taken, SRCE_CUR );
				if( !jobs )
					break;
				for( auto& job : *jobs ){
					bool ok{};
					//Done runs under the files lock for a write that committed, with the commit, and outside it for one that failed.
					let done = [&]{
						_filesMutex.AssertHeld();
						ok = true;
						if( job.Done )
							std::exchange( job.Done, nullptr )( true );
					};
					try{
						if( auto run = get_if<Pending>(&job.Write) ){
							if( Ended() )
								throw Abandoned{};
							co_await run->Write();
							ul _{ _filesMutex };
							_files->Commit( move(*run) );
							done();
						}
						else if( auto archive = get_if<Rewrite>(&job.Write) ){
							for( auto part = archive->Next(); part!=IO::Records::EPart::Done; part = archive->Next() ){
								if( Ended() )
									throw Abandoned{};
								if( part==IO::Records::EPart::More ){//the rewrite's merge wants bytes of the file it merges.
									let w = *archive->Wants();
									archive->Feed( co_await IO::ReadAwait{archive->File(), IO::ReadOptions{.Offset=w.Offset, .Size=w.Size}} );
								}
								else
									co_await archive->Write();
							}
							ul _{ _filesMutex };
							if( Ended() )
								throw Abandoned{};
							_files->Commit( move(*archive), taken );
							done();
						}
					}
					catch( Exception& e ){
						e.SetLevel( ELogLevel::Error );
					}
					catch( const Abandoned& ){
						abandoned = true;
					}
					catch( const std::exception& e ){
						ERR( "Group '{}' could not write to its {} file:  {}", Name(), DayDirectory(job.Date).string(), e.what() );
					}
					if( !ok ){
						ul _{ _filesMutex };
						if( let archive = get_if<Rewrite>(&job.Write) )
							_files->Abandon( *archive );
					}
					if( job.Done )
						job.Done( ok );
					if( abandoned )
						break;
				}
			}
			if( abandoned ){//said by Stopped:  none was acknowledged, so none can be taken as done.
				for( auto& edit : edits )
					edit->Abandoned = true;
			}

			{
				ul _{ _mutex };
				_taken.reset();//what wasn't written went back in Return, and the rest is in its files.
				_written.clear();
			}
			//Answered before the zip, so none waits for a whole day's deflate.
			let wrote = !failed && !discarded;
			for( auto waiter : waiters )
				waiter->Resume( bool{wrote} );
			for( auto& edit : edits ){
				if( edit->Abandoned )
					edit->Waiter->ResumeExp( Exception{edit->Sl, {ELogLevel::Warning}, "Group '{}' ended before the edit was written.", Name()} );
				else
					edit->Waiter->Resume( move(edit->Results) );
			}

			//A sweep's day to gzip:  begun and placed under the files lock, read and written outside it, so a read of the
			//day meanwhile reads the plain file it opened.  One that fails stays plain, and the next sweep tries it again.  It
			//gives way, a window in at least, to a waiter or an edit that comes meanwhile:  the next pass goes on with it after
			//its writes, and leaves it where they changed the archive, as a sweep leaves a day written since.
			if( zip || paused ){
				optional<Hist::Zip> archive;
				if( paused ){
					zip = move( paused->Request );
					archive = move( paused->Archive );
					paused.reset();
				}
				let quit = [this]{//a stop waits for this flush, and a zip is the next sweep's to do again.
					ul _{ _mutex };
					return _ended || _stopped;
				};
				let wanted = [this]{
					ul _{ _mutex };
					return !_waiters.empty() || !_edits.empty();
				};
				try{
					if( abandoned )
						throw Abandoned{};
					if( archive && archive->Stale() ){
						archive->Abandon();
						archive.reset();
					}
					else if( !archive ){
						ul _{ _filesMutex };
						if( !quit() )
							archive = _files->BeginZip( zip->Days.front(), zip->Before );
					}
					for( bool fed{}; archive; ){
						if( quit() )
							throw Abandoned{};
						if( let w = archive->Wants(); w && fed && wanted() ){
							paused.emplace( move(*zip), move(*archive) );
							archive.reset();
							ul _{ _mutex };
							_again = true;
						}
						else if( w ){
							auto part = archive->Feed( co_await IO::ReadAwait{archive->File(), IO::ReadOptions{.Offset=w->Offset, .Size=w->Size}}, SRCE_CUR );
							if( !part.empty() || archive->Last() )
								co_await archive->Write( move(part), SRCE_CUR );
							fed = true;
						}
						else{
							ul _{ _filesMutex };
							if( quit() )//the rename, and the plain file's removal, which a group that ended must not make.
								throw Abandoned{};
							let saved = _files->Commit( move(*archive) );
							archive.reset();
							zip->Count->Zipped( 1, saved, 0, {} );
						}
					}
				}
				catch( const Exception& e ){//said once for them all, by the sweep.
					e.SetLevel( ELogLevel::Debug );
					zip->Count->Zipped( 0, 0, 1, e.what() );
				}
				catch( const Abandoned& )
				{}
				catch( const std::exception& e ){
					zip->Count->Zipped( 0, 0, 1, e.what() );
				}
				if( archive )
					archive->Abandon();
			}
			zip.reset();//outside the locks, as a purge's.

			Timers stale;
			bool arm, archived;
			{
				ul _{ _filesMutex };
				archived = _files->Archived();
			}
			{
				ul _{ _mutex };
				_archived = archived;//so a removed group whose rewrite failed is tried again at `delay`.
				arm = !Written() && !_stopped;//a stopped group's last flush isn't followed by another.
				stale = arm ? Timers{ .Delay=std::exchange(_timer, 0) } : Disarm();//this flush stands in for `delay`'s.
			}
			Cancel( stale );
			if( arm ){
				let timer = Schedule( _store->Config.Delay );
				ul _{ _mutex };
				_timer = timer;
			}
			{
				ul _{ _mutex };
				again = _again || !_waiters.empty() || !_edits.empty();
				if( !again ){
					_flushing = false;
					settled = std::exchange( _settling, {} );
				}
			}
			for( auto waiter : settled )
				waiter->Resume( bool{wrote} );
		}
		if( paused )//none:  a pause asks for another pass, which takes it up.
			paused->Archive.Abandon();
	}
}