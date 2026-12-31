# Retention spec

2026-12-17, for [#719](https://github.com/Jde-cpp/opc-hub/issues/719), widened from that issue's one setting to three actions. The six open questions were ruled the same day, each as recommended. The purge, the trim and the zip, pieces 1 to 3, are built. The historian's part, its purge, a group's own age and its zip, is built too. Line numbers cite main at `02a75119`, re-anchored 2026-12-28 ([#652](https://github.com/Jde-cpp/opc-hub/issues/652)); a line that is gone links its file alone. It was drafted on `b571fd48`.

## Overview

The binary log archive the Logs page reads keeps every day it has written. This spec gives an operator three ways to bound it, each by a day's age in days, weeks, months or years:

- **Trim** drops a day's entries below a level, by tag, and keeps the rest.
- **Zip** compresses a day's file. Nothing is lost and the Logs page still reads it.
- **Purge** removes the day.

The log comes first. The parts that know nothing of logs, the period, the cutoff and the nightly sweep over day directories, go in the framework, where the historian takes them for [#727](https://github.com/Jde-cpp/opc-hub/issues/727).

Measured on five of a dev box's archives. *Kept* counts the strings the kept entries name:

| Archive | Size | Gzipped | Kept at Information | Kept at Warning |
| --- | --- | --- | --- | --- |
| OpcServer, at Debug, 12-09 | 22.6 MB | 10% | 0.1% | under 0.01% |
| hub, at Debug, 12-09 | 11.0 MB | 17% | 0.3% | 0.04% |
| hub, at Debug, 11-14 | 1.4 MB | 28% | 10% | 1.2% |
| hub, at Debug, 12-07 | 0.8 MB | 15% | 4% | 0.6% |
| tests, at Information, 11-14 | 4.4 MB | 26% | 100% | 8% |

- A trim saves far more than a zip on a log that ran at Debug.
- At Information alone the same hub writes some 20 to 130 KB a day, under 50 MB a year. An installed site's growth is a tag left at Debug.
- The 22.6 MB day deflates in 0.14 s and inflates in 0.02 s.

## Requirements

| Area | Requirement | From |
| --- | --- | --- |
| Periods | An age is a whole number of days, weeks, months or years, counted on the calendar in the archive's `timeZone`. | the ask |
| Trim | Past an age, a day keeps only the entries at or above a level, set per tag. Several ages may each raise the levels. | the ask |
| Zip | Past an age, a day's file is gzipped, and the `logs` query reads it as before. | the ask |
| Purge | Past an age, a day is removed. | the ask, #719 |
| While running | All three happen in the running process, with no restart. | #719 |
| Settings | Hidden keys showing their defaults in [`Opc.Gateway.jsonnet`](../../apps/OpcGateway/config/Opc.Gateway.jsonnet), [`App.Server.jsonnet`](../../apps/AppServer/config/App.Server.jsonnet) and [`Opc.Server.jsonnet`](../../apps/OpcServer/config/Opc.Server.jsonnet). The hub takes the gateway's. | #719 |
| Safety | A setting that can't be read removes nothing. A crash at any step loses nothing the settings keep. | this spec |
| Docs | The install notes' Logs bullet ([`README.md:372`](../../apps/OpcHub/setup/README.md#L372)) and the Logs help say how long the archive is kept. | #719 |
| Historian | The period, the cutoff and the sweep serve the historian unchanged. | the ask, #727 |

## Settings

Three keys under `logging.proto`, shown here un-hidden with values an operator might pick:

```jsonnet
proto:{
	trim: {                                          //a day older than the key keeps what a logger at these levels would have written.
		"P7D": { default: "Information" },
		"P3M": { default: "Warning", sql: "Error" }
	},
	zip: "P7D",                                      //a day older than this is gzipped.
	retention: "P1Y"                                 //a day older than this is removed.
}
```

With these, Debug lasts a week, Information three months, and warnings and errors a year, except `sql` warnings, which go at three months.

**Periods.** ISO 8601 with date parts only: `P90D`, `P2W`, `P6M`, `P1Y6M`. [`TryToDuration`](../../include/jde/fwk/chrono.h#L38) reads a month as 730.5 hours, so this is a type of its own, `Chrono::Period`.

- The cutoff is today less the years and months, then less the weeks and days. A date the month lacks becomes its last day: March 31 less `P1M` is the end of February.
- A day before the cutoff is past the age. So `P7D` keeps today and the seven days before it, as the flows' trace does.
- Today's archive is never past any age.
- The shortest age is `P2D`. At midnight the newest archived day is two days back, because yesterday is still in the daily file, so a shorter age would put every day past it. A shorter one is refused, as a period that doesn't parse is.
- `null` turns an action off. Turning `zip` off, or raising its age, leaves the days already zipped as they are, but for one a late entry reaches (*Late entries*).

**Trim's levels.** Each value is the shape of a logger's `tags`, read by the same [`Threshold`](../../include/jde/fwk/log/LogLevels.h#L83) and matched by the same rule: the most specific entry wins, and a tie keeps more.

- `"None"` drops a tag's entries whatever their level.
- With no `default`, a trim keeps everything it doesn't name, so `{ sql: "Warning" }` thins `sql` alone.
- A day past several ages must pass them all, so a later one can't restore what an earlier one dropped.

**`retention`** is the purge's key because `gateway.flows` already calls it that, and #727 plans `hist.retention`.

**Bad settings.** Deleting on a default the operator didn't write is worse than not deleting. A period that doesn't parse, or a trim naming an unknown tag or level, is an Error at start, and that one action stays off until it is fixed. The others still run.

## Design

**The sweep.** One pass over the day directories, one `delay` after start and at each midnight of `timeZone`. It uses `NextDayStart` ([`chrono.cpp:19`](../../libs/fwk/src/chrono.cpp#L19)), moved from the historian to the framework.

1. Purge the days past `retention`, oldest first. This needs no disk space, so a full disk recovers.
2. For each day left, work out what it should be: which levels, and zipped or not.
3. Compare that with what it is, from the file's name and its first bytes. Most days match and cost one small read.
4. Trim, then zip, the days that don't match.

Since each night compares rather than remembers, a missed night, a changed setting or a failed day is put right by the next sweep.

**Locking.** An archive round rewrites day files under `ProtoLog`'s `_fileLock` ([`ArchiveAwait.cpp:399`](../../libs/app/shared/log/ArchiveAwait.cpp#L399)). The sweep takes the same lock for one day at a time, so a waiting flush is held for one day's work and not the whole sweep. At shutdown it stops after the read or write in hand. The shutdown function waits for that, up to 5 s, before the executor stops, which would otherwise drop the completion and leave the process to the watchdog.

**Trim.** The day is read twice, a window at a time, so a large one is never held whole: once for the strings its kept entries name, and once to write those and the entries to a temp file that replaces it.

- It keeps the entries that pass, and only the strings they name. On one day above, strings were 83% of the file.
- It keeps the `Merged` record ([`Log.proto:108`](../../libs/app/shared/proto/Log.proto#L108)), which stops a retried round adding the same entries twice.
- It adds a `Trimmed` record, a new member of `FileEntry`'s oneof, holding a hash of the levels applied, not of their ages: an age that changes alone rewrites no day. Step 3 reads it.
- It keeps the archive's last-write time, which is what the day ages from.
- A day left with no entries is removed.
- A shutdown gives the day up between one read or write and the next, and the next sweep does it.

**Zip.** `archive.binpb` becomes `archive.binpb.gz` beside it, by temp file and rename, and then the plain file goes. Any gzip tool opens it. Jde.App.Shared already links zlib, through the web libraries' shared one, whose [`Gzip.h`](../../include/jde/web/Gzip.h) has the one-shot read and the two streams.

- If a crash leaves both, the plain file is the true one and the other is made again.
- It goes a window at a time, and each window is read as records before the plain file goes, so a damaged day stays plain.
- It keeps the archive's last-write time, as the trim does.
- A trim of a zipped day reads it inflated into a temp file, and writes it zipped again. So no change to `zip` unzips a day, and a stop or a crash leaves the `.gz` as it was (the zip review's #1).
- A round into a zipped day unzips it first, by temp file and rename, and leaves it plain until its write is past `zip`. With `zip` off it stays plain. Zipping it again at each round would unzip and zip each time a clock that is behind files entries under it.
- The trim reads a zipped day's `Trimmed` mark from its first kilobyte, so a day already at its levels is not unzipped.

**Purge.** It removes the archive, zipped or plain, and a temp file a crash left, then the day, month and year directories if that empties them. A file it doesn't know stays, and so does its directory.

Two checks keep it, and the trim, from trusting a wrong clock (ruled 2026-12-17, the purge review's #1 and #2):

- **Every day past the age.** When even the newest day is past `retention`, the sweep removes nothing and says so at Warning. When it is past the trim's first age, the sweep trims nothing, and says that. A zip loses nothing, so it has no such check. A clock that is ahead, at boot before NTP sets it, would otherwise empty the archive.
- **Written within the age.** A day whose archive was last written within `retention` stays, whatever its date, one written within a trim's age keeps its levels, and one written within `zip` stays plain, so a day that late entries keep reaching isn't unzipped and zipped each night. An app whose clock is behind files its entries under their own old day, and they stay as long as entries written that day would. A normal day's archive is written just after it ends, so it goes a day later than its date alone would say.

Trim and zip must keep a day's last-write time, or a day they rewrite would stay for another `retention`.

**Late entries.** A round can write to an old day, from a process that was down for a week or a line forwarded late.

- Into a zipped day: the round unzips it first, then merges as it does today. One whose `.gz` is damaged stays as it is, and the round drops that day's entries with an Error, as for a damaged plain archive.
- Into a trimmed day: the rewrite drops the `Trimmed` record, so the day is trimmed again once that write is past the age.
- Into a purged day: the file is made again, and stays until its write is past `retention`.

**Reads.** The `logs` query lists the days ([`LogQLAwait.cpp:32`](../../libs/app/shared/log/LogQLAwait.cpp#L32)) and then opens each in turn ([`:43`](../../libs/app/shared/log/LogQLAwait.cpp#L43)). Nothing removes a day today, so a missing file is an error. With a sweep running, a day is looked for plain, zipped, then plain again, since one can be unzipped between the first two looks, and is skipped if all three miss. A trimmed day simply has fewer entries.

**Failures.** A day that can't be read, or isn't the record layer's, is not trimmed or zipped. The sweep says so in one Error line, with a count and the first one's cause, and counts a day once per process. Purge goes by the directory's date and the archive's last write, and removes it all the same; the days it can't remove are one Error line a sweep, with their count and the first one's cause. A year or a month directory that can't be listed is passed over, in one Error line a sweep for each action, and a purge that fails holds no trim back. A sweep logs one Information line for each action that changed anything: the days, and the bytes freed on disk. A day a trim had nothing to drop from is marked and not counted.

## Historian

[#727](https://github.com/Jde-cpp/opc-hub/issues/727), in three PRs, all built: the purge, a group's own age, and the zip. Its eight questions were ruled 2026-12-18, each as recommended. The design is the historian spec's *Retention* and *Zip*.

What carries over as it is: `Period`, the cutoff, `Chrono::ToAge` with its `P2D` floor, the day walk, `RemoveDay`, and the keys `retention` and `zip`. What differs:

- **The sweep is the historian's own**, on its clock. A day's files go inside their group's flush, between its writes, so no rewrite of the day is under way.
- **Off unless set.** The historian spec ruled that every day is kept, so `hist.retention` is hidden at `null`.
- **By the day's date alone**, not the file's last write. An edit or a start-value correction rewrites old days, and would keep them another term.
- **The clock guard** looks at the newest day before today's, an age at a time: the groups of an age it holds keep their days, and those of a longer one still go. Today's directory is the suspect clock's own.
- **Bad settings** stop the host at its start, as the `hist` block's other keys do.
- **Trim.** History has no tags or levels. Its counterpart is a group's own `retention`, a column on `hist_groups`, longer or shorter than the historian's, which applies with `hist.retention` off. Setting or clearing it needs Delete on the group, since it can remove history. The gateway hands every row's figure in at its start, and the sweep waits for them. A deleted group keeps its figure while its row is there; once purged, its files take `hist.retention`.
- **Zip.** A `history` read seeks to a byte offset, and its continuation holds one, where a log query reads a whole day. A zipped day keeps the archive's bytes, so the offsets hold, and a read inflates it into a scratch file. It is the historian's alone, with no group column.
- **Zip goes by the last write too**, as here, though the purge doesn't: an archive is written the morning after its day, so a day is zipped a day later than its date says, and one a late record rewrote waits out the age again.
- **A write unzips.** A late record's rewrite reads the inflated archive and leaves the day plain. An edit goes to the modifications file, which is never zipped, so its day stays zipped.
- **A day made again** after its purge takes its first generation from the clock, so a continuation into the file that went resumes by time.
- **No size cap**, as here.

The flows' trace keeps its own `retention` and `maxSize`.

## Pieces

Each is a PR useful alone. The first closes #719 as filed.

| # | Piece | Size | Notes |
| --- | --- | --- | --- |
| 1 | Purge | M | `Period` and the cutoff, the sweep, `NextDayStart`'s move, `retention`, the query's missing day, the three configs, the install notes, the help |
| 2 | Trim | M | the levels by age, the `Trimmed` record, the strings, the round's rewrite of a trimmed day |
| 3 | Zip | M | the `.gz` file, the query's and the round's reads of it, the crash between the two files |
| 4 | Historian | L | #727, in three PRs, built: `hist.retention`, a group's own, and `hist.zip` |

**Tests**, in `Jde.App.Tests` on planted day directories and a set "today":

- Cutoffs across month ends, leap days and clock changes.
- Each action on either side of its age, and all three together.
- A trim by tag and by level, and the strings it drops.
- A round into a zipped, a trimmed and a purged day.
- A leftover temp file, and both files present.
- A bad setting removing nothing.
- A query whose day is removed or zipped between the listing and the read.

## Open questions

All six ruled 2026-12-17, each as recommended.

1. **Defaults.** Recommended: `retention` `P1Y`, `trim` `{ "P1M": { default: "Information", exception: "Debug" } }`, `zip` off. Those are the levels the shipped configs write, so a stock install loses nothing for a year, and one left at Debug loses it after a month. The alternative is all three off, today's behaviour and the historian's, which leaves #719's growth to whoever notices it.
2. **Trim's shape.** Recommended: ages, each with levels, as above, since it is the `tags` block an operator already edits. The alternative is tags, each with an age per level, `sql: { Debug: "P7D", Warning: "P1Y" }`, which answers "how long do I keep this" directly but needs its own matching rules.
3. **Where it is set.** Recommended: the settings file, with a restart to change it. The alternative adds it to the Log Settings tab, which needs a table, an edit path and a right, and lets a browser user delete history. It could follow as a piece of its own.
4. **Purging by hand.** Recommended: none. An operator can delete a day's directory while the process runs. The alternative is a mutation, `purgeLogs(before)`, under a right on the `logs` resource.
5. **Zip's unit.** Recommended: one `.gz` per day, which keeps a read to the days it asks for. The alternative is a `.zip` per month, fewer files to copy off the box, but every read of a day opens the month and every late entry rewrites it.
6. **A size cap.** Recommended: not now. The trace has `maxSize` because hops are large, and here a trim bounds the case that grows. The alternative adds it to the sweep, oldest days first, for a site whose disk matters more than its dates.