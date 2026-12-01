# Design

## What a standing run is

A run with `conversion_run.standing` on. It is made, listed, reviewed and started like any run, and its first list is made by the same job in the same way: a person reads it before the start, so the settling rules below are for the files that arrive afterwards, unattended. What differs:

- when its list is done it waits for new files (state `idle`) instead of finishing;
- a job adds the files that arrived in its scope since it last looked (the pick-up);
- it is started replacing originals only.

Everything a run asks of a conversion is unchanged: every file, first list or new, is asked for through `axis_conversions_request_for_run()`, with the same gates, checks and placement. Nothing in a standing run lifts a gate.

### Chosen when planned; switched off, never on

Standing is a choice on the plan page, stored with the run (a run of the same selection with the other choice is another run, as with the order and the kept files). It may be switched off at any time while the run is not over (`axis_conversion_runs_stop_standing()`): the run takes no new file from then on and ends when its list is done, as any run. One that waits for new files with nothing left within its caps finishes at once, saying who switched it off, and that every file of its list (within its caps) was done or skipped by then. One that waits with files left within its caps (added while another run ran, or waiting for its hours, a worker or a disk) is not finished: those files were added for conversion, and a sentence saying the list was done would be false. It stays idle, now an ordinary run that waits for its turn (the check allows `idle` for a run whose standing was switched off), is made running by the step as soon as it can convert, converts them, and ends with "Every file of the list is done or was skipped". The confirmation on the page says so. Who and when are kept (`standing_off_by`, `standing_off_at`).

It is never switched on afterwards, and an ordinary run never stands. The simplest honest answer: an ordinary run's list was a snapshot that a person reviewed as such, and it may hold trials, caps reached or a revision since retired; a person who wants the new files converted plans a standing run. Its list leaves out the files the first run converted ("Converted with this version already", from `conversion_memory`), so nothing is converted twice.

### Proven, current, replacing

A standing run converts files no person looks at first. So it is refused at planning with a revision that is not proven, or not its profile's current one (the playback verdict is for that one only), and its start with trials is refused. The database holds the second (`conversion_run_standing`: a standing run that is not listing, ready, cancelled or failed replaces). Once it runs, the step's existing checks apply: a revision that is no longer usable, proven or current pauses a running run. A run that waits for new files is paused the same way by the pick-up (pause code `revision`), so that it does not sit waiting with a version that cannot replace: when the version is no longer proven, when a new version of its profile was made, and when its profile is archived. Its words say to cancel the run (or switch its standing off) first, and then plan a new standing run with the current version: planning is refused while this run still claims its kinds.

## One standing run for each kind of library folder

Two standing runs must never both take a file. The rule: a standing run claims the kinds of library folder its scope reaches, and at most one live standing run (listing, ready, running, idle or paused) claims each kind.

| Scope | Claims |
| --- | --- |
| Every movie library folder | movie |
| Every TV library folder, one series | TV |
| The library folders ticked | the kinds of those folders (movie, TV, other video) |

The claim is stored when the run is planned (`standing_media`), and three partial unique indexes (`conversion_run_standing_movies`, `_tv`, `_other`) hold it in the database, whatever writes the row. The plan refuses first with a sentence that names the run that holds the kind; a run planned at the same moment loses on the index and is refused with the same meaning. A run that finishes, is cancelled or whose standing is switched off passes out of the indexes.

This is coarser than it needs to be: two standing runs on two different series, or on two movie folders that share no file, would not overlap, and are refused. It was chosen because it is the rule the database can hold by itself with indexes, needs no trigger, and costs nothing to understand ("one standing run for movies, one for TV"). A finer rule (scopes that share no file) is an owner's question below. An ordinary run beside a standing one is allowed, as two ordinary runs are today: the gates (a conversion in flight, a file converted with the version) keep one file from being converted twice.

## The library folders it covers

A standing run covers the library folders its scope reached when it was planned, stored then (`standing_roots`): every movie folder, every TV folder (for a series too), or the folders ticked. Its first list and every file it takes later come from those folders only (`scope_sql()`). A folder of the same kind added afterwards is not read: a library brought over from Radarr, or a disk added, would otherwise be indexed whole past the run's mark and converted file after file, replacing originals, with no person having read a list of it. That is not the kind of arrival the design is for: a person reads the first list, and only the files that arrive one by one later go unattended. The run's page names such folders ("Library folders it does not cover"), read as one more column of the row, and says that a new run is planned for them. A new ordinary run of those folders can be planned at once; a new standing run of the kind can be planned once this one is over.

## Many files at once wait for a person

Within the folders it covers, files can still arrive in bulk: a whole series imported at once, a season pack, a folder moved in by hand. A look that would add more files than `convert.run_pickup_limit` (**Hold new files for a person when more arrive at once than**, 100 by default, 0 for no limit) adds them, so that they can be read where every file of the run is read, and holds the run: it is paused with the code `added`, its text says "N new files were found at once; read the list before they are converted", and `held_from` keeps the first list place of those files. A paused run asks a worker for nothing, so none of the run's files is converted, and the pick-up does not look at a paused run, so nothing more is added while it is held. Needs attention says it as a notice for a person (not a run that waits by itself), with the number. The run's page lists those files (one more statement, for a held run only), each with **Take out of the run**, and one button, **Convert these files, replacing their originals**, on an administrator's route with the form's token as its neighbours (`axis_conversion_runs_confirm_added()`). Resume is refused for this pause, so that the files are confirmed as such: the confirmation is recorded on each file (`confirmed_by`, `confirmed_at`), and its original is replaced on it, in the confirming person's name. Taking every held file out leaves nothing to read, and ends the hold too. Either way the run becomes idle and waits for its turn, as below. 100 is many more files than a day's imports and fewer than a library folder; it can be set lower for a person who wants to read every batch.

## The state "idle"

A standing run done with its list, or one that cannot convert now, is `idle`, not `running`. There is one running run at a time (the unique index `conversion_run_one_running`), and a standing run would otherwise hold that place for ever, or for as long as it waits for its hours, a worker or a disk, and keep every other run from starting. An idle run asks for nothing and holds no place.

- **Running to idle**: the step, when nothing within the caps waits or is in flight and the run stands with no cap reached (a cap reached ends it, below). And the step, for a standing run with nothing in flight that cannot convert now: conversion work held, storage read-only, outside its hours, no worker connected, every file left on a disk that is away or full, or every file left waiting to settle (`rest()`). It keeps the reason (`wait_code`, `wait_text`), which its page shows.
- **Idle to running**: the step, and only the step, when no run is running and the idle run has files waiting within its caps (not waiting to settle) that it can convert now: nothing holds conversion work, storage is not read-only, it is within its hours, a worker is connected, and one of those files is on a disk that is online, proved by a connected worker, and has room for its high estimate above the free-space floor as the storage last found it (the figures gate 12 reads). The first condition is part of the statement that finds the running run (`load_running()`), so an idle run with nothing to do costs the step no statement more; the others are checked only for an idle run with files waiting (`can_convert_now()`), and one that cannot convert now stays idle and records why, rather than be made running only to wait. A run started by a person at that moment wins or loses on the unique index: the step that loses takes it as "not now" and tries at the next step. It is the one place a run becomes running by itself, and only a run a person started replacing can be idle.
- **A person's run first**: a person's start or resume of another run takes the place of a standing run that is running with nothing in flight (`other_running()`): that run is made idle in the same transaction and goes on by itself once the person's run is done or paused. A start that meets the step making a standing run running at the same moment fails on the unique index; it is answered with a sentence ("Another conversion run started at the same moment ... Try again"), never the database's error, and a second press finds the standing run converting nothing yet and takes its place.
- **Pause, resume, cancel**: an idle run can be paused (nothing is added while it is paused, and it looks again once resumed; none is asked for), resumed (to running, as any run: the step makes it idle again when it cannot convert, and resume is refused while another run that converts runs, as for any run) and cancelled. The limits and taking files out work while it is idle.
- **Switched off with files left**: such a run stays idle, as above, and is woken by the same rules; once running it is an ordinary run.

## The pick-up

### When

A job, `convert.run.pickup`, on the maintenance queue, every 15 minutes (`AXIS_CONVERSION_RUN_PICKUP_INTERVAL_S`), de-duplicated with its schedule's key; and queued after an import that placed files. The import calls a hook (`axis_import_set_on_imported()`) after its finishing transaction committed, outside it; the daemon's hook queues the job. Nothing of the pick-up runs inside an import. A file found by a scan waits for the next quarter of an hour: scans are periodic themselves. With the quiet period of two days, the nudge mostly updates what the page says waits; with a quiet period of 0 it takes an import's files within moments.

### What it reads: the mark

Each standing run keeps a mark, `standing_after`: every library file whose id is at most the mark was looked at (in the list, left out, or out of the scope then). A look reads only the present video files past the mark that the run has neither listed nor left out.

- **The first mark** is set by the list job, in its own transaction.
- **The mark moves** to just below the first file that waited (it is read again next time), and never past a file younger than an hour (`AXIS_CONVERSION_RUN_STANDING_MARGIN_S`). Ids come from a sequence, and a transaction can commit a lower id after a higher one: a mark set to the highest id seen could pass a file that committed later, and never see it. A row's `created_at` is its transaction's start, and no transaction that writes the index lasts near an hour (the scan writes in short batches; sessions end a transaction left idle), so every file older than the margin was in view when the mark moved. The files of the last hour are read again each time, and the anti-joins on the entries' and the left-outs' file index pass by those decided.
- **A paused run** is not looked at: it takes no new file until it is resumed (a run held for a person is paused too). Its mark stays where it is, so the files that arrived meanwhile are read at the first look after it is resumed, and the limit above applies to them.
- **With no present video file past its mark**, a run has looked: one statement for every standing run, which also moves each mark past the files older than the margin (all of them non-video or gone, or the statement would have found them) and records the look. That is all an idle standing run costs the pick-up. The tests assert one statement, and that the step reads with an idle standing run what it reads with no run at all (8 statements).
- **With files past its mark**, the run's row is locked (a person's action on the run waits for the pick-up), and the files are read through a cursor, a batch at a time, with the list's own columns and loader, in one READ COMMITTED transaction. Not REPEATABLE READ, as the first list is: the step updates a running run's row every minute, and a snapshot taken before that update would fail the lock with a serialization error. The cursor keeps its own snapshot, and the mark only counts files older than the margin, so nothing the reads see differently matters.

### A file settles before it is decided

A file past the mark is not decided, only counted, and the mark stays below it, while:

| It waits for | Because |
| --- | --- |
| its import (waiting, running or blocked) | the import has not finished with it: it may still retire, rename or record it |
| another open import whose decision replaces it (`import_file.replaces`) | it may be retired in moments |
| a file its import replaced, still in the recycle folder (`import_recycle` moving, kept or restoring) | a person may put the old file back, and remove this one |
| a rename by hand not recorded yet (`library_rename`) | its name and record are changing |
| identification, for a TV file (no `library_identity_file`) | a series' episode is grouped with its series by identification; taken before, it would be a folder of its own, and a series run would never see it. A run of one series reads such a file only in a folder of that series (where its identification put the series): an episode of another series is that series' matter, and neither counts as waiting nor holds the mark |
| another conversion of it in flight | gate 11 would refuse it; it would be left out for good |
| its probe, missing or stale | without it the estimator says "not probed", which would leave it out for good |
| its probe, for a pinned file (other hard links, a download still seeding) | the estimator says "pinned" before it looks at the probe; a file seen before its probe would be judged on half its facts |
| `convert.run_quiet` after it was linked or found | below |

An import that ended partly imported is over for the files it placed: what remains is a person's matter, and could stay so for good.

The rules of the table but probe and identification are one SQL expression, `AXIS_CONVERSION_SETTLE_SQL`, with the quiet period's timestamp `AXIS_CONVERSION_SETTLED_AT_SQL` (`axis-conversion-private.h`), so that the pick-up and the hand-out below read the same rules.

#### Checked again when the file's turn comes

An entry can wait a long time after the look that added it: behind another run, behind its own list, or held for a person. An import can replace the file under the same name meanwhile (the index row is kept, its content changes, the old file goes to the recycle folder), or open again. So the request for a run's file (`request()` in `axis-conversion-gates.c`) checks the rules again for a run that stands or stood, once before its gates (so that what is only passing is not taken for the file's own matter and skipped for good), and again in the transaction that inserts the conversion and its job, the hand-out itself: an open import, a replaced file in the recycle folder, a rename by hand, another conversion of it in flight, a probe that is missing or stale, its quiet period, and, for a file added later, identification. A file of the first list, which a person read before the start, waits only for what happened to it since the list was made: its quiet period counts only when its content changed or it was linked after `listed_at`, and identification is not asked of it (the first list did not need it). A file that does not pass is refused with the gate `settling` (or `in_flight`); the step puts it back to waiting with the reason in its `reason_code` (`settle`, `settle_in_flight`) and `reason_text`, and `waits_until` a pick-up interval later, and goes on with other files. The step does not ask for it before then, the wake does not count it, and a run whose every file left waits so rests idle saying so; its row on the page says why it waits and when it is asked for again. The check reads a handful of indexed rows of one file.

#### The quiet period

`convert.run_quiet`, **Before a standing run takes a new file, wait**, default two days, measured from the latest of when the file was indexed, when its content last changed, and when it was linked to a movie or a series. A replacement retires the original into the recycle folder and, with **Keep replaced originals for** at its default of 0, deletes it as soon as the converted file is in place. A person who regrets an import in the first hours (the wrong release, the wrong cut, a file they want to look at, compare or keep as downloaded) would otherwise find the original's bytes gone, replaced by a re-encode. Two days is the owner's recycle window: **Keep files replaced by an upgrade for** (`import.recycle_retention`) keeps the file an import replaced for two days by default, and the two horizons are meant to agree, so that a new file is not converted while the file it replaced can still be put back, and a person who regrets an import has the same time for the new file as for the old one. The setting's help says so; a person who changes one should change the other. It also keeps worker time from going to a file that is about to be replaced. 0 is allowed: a person who wants files converted as soon as they are settled says so.

### A file is decided once, by the list's code

A settled file is decided by `decide()`, the function that made the list, with the model, the target and the corrections the list uses (the results of the revision are read once a file is to be decided). It is listed, or left out with its one reason, exactly as in the first list, and either way never looked at again: the entries and the left-outs are what "decided" means. One exception: a file the pick-up left out as pinned (marked by `conversion_run_excluded.added_at`) is looked at again when its links drop (`NOT pinned AND nlink = 1`), in a second pass of the same look (`relooking`). The import indexes a hard-linked file with its link count, and the client removes its copy minutes later, but the index says so only after the next scan: a file seen early must not be left out for good. Its exclusion goes when it is decided again, and the reasons are counted again from the files left out (`recount_reasons()`). The first list's pinned files, which a person read, are not looked at again, and neither is a file left out for any other reason. A file the run left out for its own matter (already efficient, pinned, an HDR kind, would not save the minimum on its corrected estimate) stays out, as in any list. A file remembered as converted or not worth it with the version (`conversion_memory`) is left out for that and never listed. A file taken out of the list by a person stays out: its entry is there, taken out; a new file of a series taken out of the list is taken out with it (a series' unit is its title), and so is a new file of a movie a person took out, its unit or a file of it (`add_units()`: a movie's unit made now for a title whose entry a person took out is taken out with it). A movie's unit is keyed by its file, so without that a movie deleted and wanted again would come back unasked.

**Kept files**: the choice to convert kept files covers the files kept when it was made. A new file kept by hand (a grab by force, a link by hand) is left out as kept even in a run with the choice, so that a choice a person made about the files they saw does not reach a file they never saw.

The reasons' counts are added to (`ON CONFLICT ... DO UPDATE`), and `scope_files` counts the files decided, so "Files left out, and why" still adds up.

## Where a new file goes

After every file there is, by `add_units()`, the code that adds kept files to a list:

- an entry of a unit the list has (an episode of a series in the list) joins that unit, after its files; a unit taken out takes it out;
- the others make new units after the units there are, ranked among themselves in the run's order (for the fullest disk first, by the disks' free space when they are added), ties by the unit's key;
- entry places are the next after the last entry of the list.

The step asks for files by entry place (and finishes a unit it started first), so a new file is asked for after every file that waited before it. The places are stored, so the order is the same after a restart, and the same files added in the same look always take the same places. A file added later carries `added_at`, which its row on the page shows.

**Caps** count the whole list, the files added later included: a cap of files or of saving is reached as files are added, and the list ends after the unit where it is reached, as for any list. An episode that joins an early series counts in that series' place, so a cap can end the list a unit sooner than before; nothing done is undone. When a cap is reached and every file within it is settled, the run finishes ("A standing run ends when its caps are reached: a file added later would be beyond them"): by the step, which finishes only when nothing within the caps waits or is in flight, and by the pick-up for an idle run, with the same test (`capped` is a cap reached and no entry within it waiting or asked). A run that reached its cap with the look that added the files, while another run runs, is not finished by its next look: it converts them first. A run whose time budget is used up finishes too (by the step while it runs, by the pick-up while it waits). The time budget counts from the start, idle time included, as paused time is counted today.

## Nothing faster than an ordinary run

The step asks for a standing run's files exactly as for any run's: at most **Files at once**, never more than the connected workers can take, within its hours, one file of a series after another. A standing run adds no hand-out, no second running run and no way round a gate. Conversion work held after a restart (`convert.wait_after_start`) holds it as any run: the pick-up may still add files (it converts nothing), the step does not make it running (it cannot convert now) and it says so, and it runs once a person resumes conversion work.

## Needs attention

- **Held conversion work**: the existing notice counts started runs that wait for the work to be resumed; a standing run counts when it has files waiting within its caps, not when it waits for new files with nothing to convert (`axis_conversions_held_work()`).
- **A version that cannot replace**: a standing run that paused itself for its version is a paused run, the existing source; for the pause code `revision` its words say that resuming does not help and to make a new run with the current version (they hold for an ordinary run, or a run of trials, paused for the same reason).
- **Held for a person**: a run paused with the code `added` is a notice for a person (not one that waits by itself), saying how many new files were found at once (a count of the entries from `held_from` in the same statement that reads the paused runs).

## The page

The run's row gains its standing facts, read by the statement that reads the row (no new statement): whether it stands or who switched it off, its last look (when, added, waiting for the quiet period and for something else, when the first quiet file may be taken), where a hold begins, the library folders of its kinds it does not cover, and, for a run that waits, the run that is running instead. An idle run with files waiting says how many and why it does not convert them now: another run is running, or what it waits for (the reason the step recorded); its state reads "Waiting". The counts of the files added later and of those done are two more columns of the statement that counts the files by state. The statement that read the run's scope again (its series and folders, for planning it again) was folded into the run's row, so a run's page at 50,000 files takes 15 statements, one fewer than before; the limit of the scale test stays 16. A held run's page reads its held files with one more (16).

**Corrections and the space table** work as the list grows: each new file's estimate is corrected from the results there are when it is added, and the projection reads whatever entries the run has; an idle run's waiting files count as still to come.

## What was left out

- A finer rule for overlap than one standing run for each kind of library folder.
- Looking again at a file left out (an unreadable probe, facts missing, kept by hand) when that changes; a file is decided once, as in any list. Only a file left out as pinned after the list was made is looked at again.
- Waiting for identification when no details provider serves series: a TV file identification never looks at waits for good, and holds the mark below it (identified files after it are still taken). The page counts it as waiting to be identified.
- A file already in the index that enters the scope later: an episode linked to the series by a person after a review, a file moved between folders, a file found again after it was missing. The mark has passed it. Planning a new standing run lists it.
- An import that replaces a file under the same name keeps the file's index row: a standing run that decided that file does not look at it again.
- Settling on what an import's owner still holds for a file beyond the import's state (a grab still seeding is pinned, and gate 5 refuses it).
- Switching standing on for a run planned without it.

## Owner's questions

1. **The overlap rule.** One standing run per kind of library folder (chosen). Finer: allow two standing runs whose scopes share no file (two series, two movie folders), enforced by a trigger or a claims table.
2. **The quiet period's default.** Two days, the owner's recycle window (decided in review). The two settings are meant to agree; they are separate settings, so one can be changed without the other.
3. **Kept files in a standing run with the choice.** Left out (chosen). Converting them would follow the run's choice, but reach files no one saw when choosing.
4. **Partly imported imports.** Over for the files they placed (chosen), so that an import nobody finishes does not hold its files back for good.
5. **Files at once.** 100 before a run is held for a person (chosen in review). A lower figure makes a person read more batches; 0 reads none.
