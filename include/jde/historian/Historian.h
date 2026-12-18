#pragma once
#include "Group.h"

namespace Jde::Opc::Hist{
	//The host's `hist` block.  Both hosts read the same keys; only the path's default differs, hist/opc-gateway or
	//hist/opc-server under the host's logsDir, so the host passes it.
	struct Settings{
		Settings( fs::path path, SRCE )ε;
		Settings( const jobject& hist, fs::path defaultPath, SRCE )ε;
		fs::path Path;//absolute:  a relative one is taken against the current directory when the settings are made.
		Duration Delay{ 1min };
		uint MaxBuffer{ 64*1024*1024 };//all groups' buffers together, at least MinBuffer when read from the hist block.
		static constexpr uint FlushBytes{ 8*1024 };//what a group's buffer flushes at, counted as its records take in a file.
		//A record takes several times as much in memory as in a file, so a cap this far past the flush is one a busy group
		//never reaches before its flush.
		static constexpr uint MinBuffer{ 128*FlushBytes };
		//UTC unless an IANA name pins another, which must not change once Path holds files:  the day directories decide
		//which file a read opens.
		const std::chrono::time_zone* TimeZone;
		static constexpr uint DefaultReadLimit{ 10'000 };//the gateway's pass-through reads take it too, which have no group.
		uint ReadLimit{ DefaultReadLimit };
		//The records one UA history callback's reads may scan, its nodes' together (ScanBudget):  about 100 ns each parsed,
		//a third of that skimmed.
		static constexpr uint DefaultScanLimit{ 100'000 };
		uint ScanLimit{ DefaultScanLimit };
		Duration StopLimit{ 1min };//how long the historian's end waits for its groups' last flushes; not read from the hist block.
		//The age past which a day's files are removed, the days named in TimeZone:  none keeps every day, as the hist block's
		//default does.  A group's own figure stands in for it (Historian::Retain).
		optional<Chrono::Period> Retention;
		//The age past which a day's archive is gzipped, <name>.binpb.gz, written as Retention's:  none zips no day, as the
		//hist block's default does, and leaves one that already is.  The historian's alone:  no group has its own.
		optional<Chrono::Period> Zip;
	};

	//The library's root, one per host:  OpcServer adds its one group, `server`, at start; the gateway adds one per
	//hist_groups row, named by its guid, whenever one is created.
	struct Historian final : noncopyable{
		//Takes the exclusive lock on settings.Path.  When another process holds it, or the path can't be made, the host
		//runs without its historian, with a Critical log, rather than exiting.  figuresToCome:  the host hands its groups'
		//figures in at its start (Retain( figures )), the gateway from hist_groups, and no sweep is set before they come:  a
		//sweep without them would take the days a group's longer figure keeps, and a load that fails hands none in.
		Historian( Settings settings, sp<IClock> clock, bool figuresToCome=false )ι;
		//Writes what each group buffered, every group at once, waiting up to settings.StopLimit, then drops the lock.  So the
		//host ends its historian while the process's executor still runs, where those writes complete, and from a thread
		//that isn't the executor's, which is warned of.  Once the executor is gone, or past the limit, what is left is lost,
		//with an error.
		~Historian();
		//false for a host that runs without its historian:  it answers its history fields and subscriptions with an error, and
		//OpcServer installs no history backend.  AddGroup throws.
		α Enabled()Ι->bool;
		//members is the group's whole membership at start:  OpcServer's historized nodes, or a hist_groups row's
		//hist_group_nodes rows.  Add and Remove change it after.  What the group's files hold of it is restored first.
		α AddGroup( GroupConfig config, vector<Member> members={}, SRCE )ε->sp<Group>;
		//Deleting a hist_groups row:  every member leaves, by the caller who deleted it.  The group's files are kept, as
		//every archive is until the settings' Retention takes its days, and what it buffered is still written.
		α RemoveGroup( sv name, optional<Writer> by={}, SRCE )ε->void;
		α FindGroup( sv name )Ι->sp<Group>;//for tests and diagnostics.
		//A group's own age, by the stem of its files, in place of the settings' Retention, longer or shorter, and with none
		//there:  none erases it, so the stem's files take the settings' again.  The stem need not be hosted:  a deleted group
		//keeps its figure until its row is purged.  Taken at the next sweep.  The first figure sets the sweep, for the next
		//midnight, where the settings have neither a Retention nor a Zip.
		α Retain( sv stem, optional<Chrono::Period> age )ι->void;
		//The host's figures at its start, every one it has, which sets the sweep, `delay` on, where there is one, a
		//Retention or a Zip:  for a historian made with figuresToCome.
		α Retain( flat_map<string,Chrono::Period,std::less<>> figures )ι->void;
		α Retained( sv stem )Ι->optional<Chrono::Period>;//for tests and diagnostics.
		//Retention's sweep, now:  the one set `delay` after the start, and at each midnight of the zone after, is left as it
		//is.  Each day under the path loses a group's files where it is before the group's own figure (Retain), else before
		//the settings' Retention, oldest first, and its directories where that empties them:  a hosted group's in its next
		//flush (Group::Purge), and here those of a group that isn't hosted, a deleted one's.  A group with neither keeps
		//every day, and a file of another name stays, and its directory with it.  No group of an age loses a day while the
		//newest day before today's is itself past that age:  a clock that is ahead would take them all.
		//
		//Then each day before the settings' Zip has its archives gzipped, those the sweep doesn't remove and that were last
		//written before it too:  a hosted group's in its next flushes (Group::Zip), a day a flush, and here those of a group
		//that isn't hosted.  A zip loses nothing, so no clock holds it back.
		α Sweep()ι->void;
		//Called after each sweep that removed files, once every group has removed its own:  UAHistory's, which writes
		//StartOfArchive again.  One listener, and none for an empty one.  It is called inside a group's flush or the sweep,
		//and an edit holds OpcServer's service lock while it waits for a flush:  so the listener must wait for nothing, that
		//lock or one held while it is waited for.
		α OnSwept( std::function<void()> heard )ι->void;
		α Config()Ι->const Settings&;
		α Time()Ι->IClock&;
		α Buffered()Ι->uint;//the memory every group's buffer takes together, which maxBuffer caps.
	private:
		//The sweep's timer, and its way back here, Self once it is set:  the destructor empties Self under Mutex, so a callback
		//the clock has started either ends first or finds none.  It sets Ending first, which a sweep under way stops at, a day
		//at most on.  A sweep holds Mutex and takes _mutex, so Retain never takes Mutex under _mutex.
		struct Sweeping final{
			std::atomic<bool> Ending{};
			absl::Mutex Mutex;
			Historian* Self ABSL_GUARDED_BY(Mutex){};
			IClock::TimerId Timer ABSL_GUARDED_BY(Mutex){};
			bool FiguresToCome ABSL_GUARDED_BY(Mutex){};
		};
		α Arm( bool first )ι->void;//sets the sweep, unless it is set or the figures are still to come.
		ABSL_EXCLUSIVE_LOCKS_REQUIRED(_sweeping->Mutex) α ScheduleSweep( bool first )ι->void;//`delay` on, or at the zone's next midnight.
		const sp<Store> _store;
		const sp<Sweeping> _sweeping{ ms<Sweeping>() };
		mutable absl::Mutex _mutex;
		flat_map<string,sp<Group>,std::less<>> _groups ABSL_GUARDED_BY(_mutex);
		vector<sp<Group>> _removed ABSL_GUARDED_BY(_mutex);//each until a flush has written what it buffered.
		flat_set<string> _adding ABSL_GUARDED_BY(_mutex);//each name AddGroup is making a group of, outside the lock.
		flat_map<string,Chrono::Period,std::less<>> _ages ABSL_GUARDED_BY(_mutex);//each group's own figure, by its stem.
	};
}