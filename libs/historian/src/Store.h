#pragma once
#include <jde/historian/Historian.h>
#include <jde/fwk/io/durable.h>

namespace Jde::Opc::Hist{
	//What a historian's groups share:  its settings and clock, its lock on hist.path, and the cap on what they buffer
	//together.
	struct Store final : noncopyable, std::enable_shared_from_this<Store>{
		//Takes the lock.  When it can't, the historian is disabled, with a Critical log saying why.
		Store( Settings settings, sp<IClock> clock )ι;
		const Settings Config;
		const sp<IClock> Time;
		optional<IO::PathLock> Lock;//until the historian is destroyed.
		string Disabled;//why there was no lock to take.

		//The order records arrived in, across every group, which is the order a full buffer drops them in.
		α Sequence()ι->uint{ return _sequence.fetch_add( 1 )+1; }
		α Buffered()Ι->uint{ return _buffered.load(); }
		//True once the buffers are past maxBuffer, for the caller to flush, or when it can't, to RequestTrim once it holds
		//no lock of a group's.
		α Add( uint bytes )ι->bool{ return _buffered.fetch_add( bytes )+bytes>Config.MaxBuffer; }
		//Never below 0, which an unsigned count would wrap past into every Enqueue trimming:  that is a miscount, asserted.
		α Subtract( uint bytes )ι->void{
			auto had = _buffered.load();
			while( !_buffered.compare_exchange_weak(had, had-std::min(had, bytes)) )
			{}
			ASSERT( had>=bytes );
		}
		//Once the buffers are past maxBuffer, drops the oldest values across every group until they are an eighth below
		//it, so the next value doesn't trim again.  A group whose drops begin a streak is warned of once.  Each node keeps
		//what a flush needs to mark its gap.
		α Trim()ι->void;
		//Trim on the clock's zero-delay hop, off the collection path, which takes only a group's own lock and never logs.
		//One at a time:  those asked for meanwhile are the same trim.
		α RequestTrim()ι->void;
		α Register( Group& group )ι->void;
		α Unregister( Group& group )ι->void;
		α OnSwept( std::function<void()> heard )ι->void;//Historian::OnSwept's.
		α Heard()ι->void;//a sweep removed files:  tells the listener, under no lock.
	private:
		std::atomic<uint> _sequence{};
		std::atomic<uint> _buffered{};
		std::atomic<bool> _trimRequested{};
		absl::Mutex _mutex;//before any group's.
		vector<Group*> _groups ABSL_GUARDED_BY(_mutex);
		absl::Mutex _sweptMutex;
		std::function<void()> _swept ABSL_GUARDED_BY(_sweptMutex);
	};

	//One sweep's count, shared by the historian and each group it handed days to:  said once, when the last of them lets it
	//go, and the host then hears of the days removed (Historian::OnSwept).  A day here is one group's files of a day.
	struct Swept final : noncopyable{
		Swept( sp<Store> store )ι:_store{ move(store) }{}
		~Swept();
		α Add( uint days, uint bytes, uint failed, sv error )ι->void;//retention's:  the days removed, and their bytes.
		α Zipped( uint days, uint bytes, uint failed, sv error )ι->void;//zip's:  the days gzipped, and the bytes saved.
	private:
		//What one action did:  the days it couldn't do, with the first one's cause.
		struct Count final{
			α Add( uint days, uint bytes, uint failed, sv error )ι->void;
			uint Days{}; uint Bytes{}; uint Failed{}; string Error;
		};
		const sp<Store> _store;
		absl::Mutex _mutex;
		Count _removed ABSL_GUARDED_BY(_mutex);
		Count _zipped ABSL_GUARDED_BY(_mutex);
	};
}