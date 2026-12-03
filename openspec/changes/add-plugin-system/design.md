# Design

## What the fault guard recovers, and what it must not

The guard (`src/plugin/axis-fault-guard.c`) is adapted from gowl's. Four rules differ, each from something that was tried or read:

- **Damage the C library reports is not recovered.** glibc reports a double free while it holds the arena's lock. A prototype unwound it, and the next allocation that used the arena waited for ever. "Disable the plugin and restart cleanly" does not work either, because a clean stop allocates. The process ends with the crash report. `/fault-guard/fatal/double-free` keeps it so.
- **Only the plugin's own frames are unwound.** The first version unwound any fault and probed a few locks afterwards. The review froze the daemon three ways with locks that were not probed. The handler now walks the stack, and unwinds only when nothing but the plugin (and leaf functions of the C library) is on it. The probe stays as a second net.
- **Nothing unwinds a call that runs too long.** gowl's watchdog signal lands on any instruction. Here the thread is abandoned.
- **A fault inside Axis is Axis's.** When a plugin has called the host, a lock may be held, and the fault goes to the crash report.

A forked child, and a signal that another process sent, are never unwound.

## Believed and not confirmed

- The walk of the stack relies on the unwind tables. Code without them, or built by hand without frames, is not unwound, and its faults end the process. Run with glibc 2.41 and GCC 14 only.
- aarch64 has not been run. musl has not been built.

## Where it differs from what was planned

- **Triggers instead of calls.** About forty places in the code change a state that plugins hear of, several with set-based statements. Triggers see all of them, cannot be forgotten by the next one, and are rolled back with the change. Each body ends in an exception block: an event that cannot be written is lost with a warning, and never fails the change.
- **Delivery threads instead of a job queue.** A script may run for an hour, and would hold a worker of the queue.
- **Damage to the heap ends the process.** The plan was to quarantine and restart cleanly. A clean stop allocates, and cannot.
- **Run scripts** deals with four events at once. A rule has no order or concurrency of its own.
- **A delayed grab** is passed over until the next search. It is not kept for the moment the delay ends.
- **A preferred release** is preferred among those of one quality only.
- **`metadata.title`** may change the description and nothing else. A title or a year that changed would be matched against.
- **Page blocks** are on the dashboard and on a plugin's own page.
- **No timers** in the host's functions.
- **`convert.before`** may refuse or delay and not change options: a conversion is made of a profile that was proved, and one with other options was not.

## What was run

After the review, at `fa21d31`, whose program code is what the branch ends with (what came after is one test and these pages), on the machine and in the container named below:

- `make check`: 167 of 169 programs passed. `test-db-scale` and `test-portal-process` failed.
- The release build's tests: 166 of 169. `test-db-scale`, `test-web-arr` and `test-web-tv-youtube` failed.
- All four fail on `main` too. `test-db-scale` in a full run, with the same message. `test-web-arr` alone in 3 runs of 4 (4 of 4 on the branch) and `test-web-tv-youtube` in 3 of 8 (4 of 8), with the same messages. `test-portal-process` when its random token begins with `h`, since `-h` is the help: in none of 20 runs on either, and shown by hand with the program of `main`.
- `make check-release`: passed. `make fuzz`: 67 targets, nothing found.
- The test that was added afterwards: 25 runs under load, and the whole of `test-plugin-manager` three times, passed.
- 62 changes that undo one fix or safety rule each were made one at a time: 60 made a test fail, one of them only after a test was added for it. Two did not, because a second layer still holds: a guard that stays armed, and public pages counted together with the administrator's while their own lower limit stands. With that limit gone as well, a test fails. For the first there is no such proof.
- ThreadSanitizer, `make check-examples` and the suite with a plugin listening for every event were not run again after the review's fixes.

Before the review:

On one x86-64 machine, in a Debian 13 container (gcc, glibc 2.41), with a throwaway PostgreSQL 17, on 2026-12-01:

- `make check` (AddressSanitizer and UndefinedBehaviorSanitizer), three times near the end. Once, some commits before the last, all 169 programs passed. At the last code change, 166 of 169: `test-db-scale`, `test-web-arr` and `test-web-tv-youtube` failed. Each fails on `main` too on this machine: the first in a full run, the second in 3 runs of 3 alone, the third in 8 runs of 25 alone (8 of 25 on the branch). **So `make check` does not pass reliably here, with the change or without it.**
- `make fuzz`: every target, the six new ones among them. Nothing was found.
- `make check-release`: passed.
- The release build's tests at the last code change: 166 of 169, the same three failing. `test-portal-process` `/refuses-to-start` fails now and then as well, when its random token begins with a letter that is an option; its code and its program are unchanged.
- `make check-container`: passed, with Axis's own plugins in the image and no compiler. Afterwards code was changed in tests and in three places of `axis-plugin-manager.c` (reads of a plugin's state under its lock); the image was not built again.
- `make check-examples`: the part `compose` only (43 passed). The parts `full`, `traefik`, `quadlet` and `worker` were not run: no file of theirs was changed, and the machine serves other things.
- `make container-plugins`, and by hand, in throwaway containers: plugins off by default; Axis's own listed; a source refused without a compiler; two sources compiled by crispy and run; a script on an event and at the start; a plugin crashed with the pages answering meanwhile; a clean stop.
- ThreadSanitizer: the guard, the threads and the journal clean. The manager's 90 cases, the one with sixteen threads among them: no report but in GLib's own logging, which is not instrumented; two cases lacked their plugin in that build.
- Twenty-two changes that break a safety rule (a hold, a hash, a route, a hook, the order of a deletion) were made one at a time, and each made a test fail. Four did not at first, and tests were added or mended.
- The suite with a plugin listening for every event (164 of 166 programs; the other two are named above or had the same row twice): no event failed to be written.

Not run: arm64, musl, a real server, the real Discord, ntfy and Gotify, a phone.

## Independent review

On 2026-12-01, at 730d1e5, five automated reviewers who had not written the code and did not see each other's work read it and attacked it: trust and compiling; the guard and threads; holds, imports, conversions and triggers; pages, scripts and secrets; a running instance. **No person has reviewed it.** The reviewers are likely of the same kind as the author, and may share what it does not see.

They found, with much overlap, 4 blockers, 18 high, and 76 lesser things. The worst: a crash reported as contained could freeze the daemon; guards let files go while they were restarted, after the stop, and when an approval could not be stored; "Import anyway" set aside more than was shown; the Keep list did not know titles where files are deleted; an object compiled from an approved source was loaded unchecked.

What they found is changed, but for what is listed below. While the tests were mended one more thing was found that no reviewer had: a plugin's file that was cut short was mapped beyond its end, and whatever looked through what is loaded died of it.

**The changes have not been reviewed by anybody else.** Undoing them one at a time is reported under "What was run".

Without a test of their own: that a request of a plugin and the stop do not meet (a lock), and that a start that fails keeps the pool for a call that was abandoned. Loading under SELinux was not tried: the machine has it disabled.

Not changed, on purpose:

- A plugin that was switched on and never loaded guards nothing (the guide says so).
- `.incbin` in a source is not refused: it is in what was approved, and what it names may change.
- A trigger is cancelled with its statement when the database's own timeout cancels that.
- A script that an administrator set unconfined can read what Axis's user can, its environment included (the guide says so). A confined one cannot (the second review).
- A plugin that closes Axis's descriptors stops it serving: no promise covers it.

## Second review, and the move onto main

On 2026-12-01, at 9a9294d, three more automated reviewers, working for the owner and not seeing each other's work, read the branch against main at c06f675: the guard and the threads (with a stand-in daemon and a plugin built as Axis builds them), trust, loading and the pages (read only), and the database, the hooks in Axis's code and the merge (with main's migrations and timings on made-up data). No person has read it. They found one blocker (main's helper sandbox confined what plugins start, so that scripts had no network and sources did not compile), five high (a plugin's yes approved requests; a statement over many rows became quadratic once one plugin listened; Webhook notifier and Run scripts subscribed to every event, and subscriptions lived through migrations; a plugin that loops on the database was never taken out of service; a call that was given up kept acting), and many lesser things. Their recommendation was to drop the recovery of faults inside the daemon; the owner of this branch chose to keep it and harden it.

The branch was squashed onto main (c06f675) and the two migrations folded into one, 0101. What they found is fixed but for what is listed here:

- The guard's recovery is wider (calls through NULL and wild function pointers, the checked string functions, recursion bounded by the stack) and still narrow: a bad pointer given to GLib or to the host's functions, `abort()`, a damaged heap, a plugin's own threads end the daemon. It runs only where `_dl_find_object()` is (glibc 2.35 and later), on x86-64 (aarch64: see "Third review").
- Process-wide state a call changes (locale, environment, working directory, umask, limits) is not put back.
- A thread a hung call holds is never given back (twelve a plugin, 32 in all).
- crispy stays: it is compiled with Axis's warnings, for its compiler interface, its cache and a hash.
- The DVD assembly that main added is told by the events of its import; it has none of its own.

### What was run after it

On the same machine and container as above, at fe29405 (5baf6be adds two tests and no code):

- `make check` (AddressSanitizer and UndefinedBehaviorSanitizer): 172 of 174 programs passed; `test-db-scale` and `test-disc` failed. The release build's tests: 172 of 174; `test-db-scale` and `test-web-arr` failed. `test-db-scale` and `test-web-arr` fail on main too, as before. `test-disc` is main's: under AddressSanitizer it copies one byte past its own buffer (tests/test-disc.c:429), a file this change does not touch.
- `make fuzz`: 68 targets, nothing found. `make check-release`: passed.
- Every test program of the plugins, with the helper programs' sandbox enforced where the machine has its layers (this one has Landlock and seccomp): passed.
- 34 changes that undo one fix of the second review each, made one at a time in the release build: 31 made a test fail at first; tests were added for two, and they fail now. The one left is that the main context is popped.
- A statement that changes 50,000 films with one plugin listening: 1.5 s (106 s before), in a test now; removing a library folder of 20,000 films: 0.7 s (18 s before), by hand.
- An Axis database at the branch's old numbering (0095 and 0096 of the plugins) was moved to main's 0095 to 0100 and this 0101 by hand, on a copy, and kept what plugins had stored.

Not run again after the second review: `make check-examples`, the suite with a plugin listening for every event.

### ThreadSanitizer, and tests for the fixes that had none

On 2026-12-02, the whole suite was built with ThreadSanitizer (gcc, GLib's mutexes and conditions told to it by a header that the build includes; GLib itself is not instrumented) and run:

- 102 of 174 programs report races, across all of Axis and not only the plugins: nearly all of them have one side inside GLib (a GTask handing its data to its thread, the thread pool, logging, GCancellable's file descriptor), whose own locking ThreadSanitizer cannot see. Each report that names the plugins' code was read.
- Two were real, in the plugins' code, and are fixed. A build of a plugin's source read the compiler's usual deadline before it took the lock, so that one begun while a build with a shorter deadline ran kept that shorter deadline for every build after it (a test now shows it, and fails without the fix). The journal's record of what could not be stored was written by two threads at once with plain reads of slots that the calls' threads take; it is written by one at a time now, and a call's slot is never written as owed.
- One was a test's: the probe's hooks set while the probe's thread ran. They are set under its lock.
- Afterwards the guard, the threads, the journal, the compiler, events, providers and trust report nothing, and every case of the manager, Axis's own plugins and the plugins' pages passes; what they still report has one side in GLib or the C library. Under ThreadSanitizer two tests that want a process killed by a signal see it end otherwise (a double free that ThreadSanitizer reports itself, a fault inside GLib); they pass in the other builds. One test counted the calls that earlier tests had given up as its own when the run was slow; it counts its own now.

The fixes that had no test have one, and each fails when its fix is undone:

- A plugin's search (`host->request()`), moved out of `axisd` into `src/plugin/axis-plugin-requests.c` so that it can be tested: a film or series that is not due, or not monitored, is not searched; one that is gets the scheduled kind of job and no person's search event; asking again adds nothing; a held film keeps its hold and a held series is left alone, as the scheduler leaves it; nothing is asked once the daemon has taken it away.
- A conversion's kept trial goes when it is due though a plugin keeps the original.
- Each call on a plugin's thread has the thread's own context as its default, and only one: the second call on the thread finds the first's and nothing beneath it.

## Third review

On 2026-12-02 three automated reviewers read c77391e against what the second review asked for. They found the rebase clean and most of it done, one blocker left, and smaller things. Each is fixed, with a test that fails when its fix is undone (24 such undoings, each made one at a time, 22 in the AddressSanitizer build and the two of the stop's signal handlers in the release build; all 24 fail a test, three only after their tests were mended):

- **A large UPDATE was still quadratic on a used connection.** PL/pgSQL plans a trigger function's query once for each connection, at its first statement, most often over one row; the nested loop of that plan, kept for a later statement over 50,000 rows, took minutes. The nine statement triggers that match old rows to new ones have nested loops off (`SET enable_nestloop = off`), in 0101 itself. A test updates one film and then 50,000 on the same connection, and checks that every such function has the setting.
- **A crash in Axis's own code during a plugin's call** was never counted against the plugin, so that a plugin whose input trips a bug in Axis, or that damaged the heap, could crash it at every start. Three such ends in a row, with no clean run between, put the plugin in quarantine.
- **Taken out of service, a plugin's other calls and scripts went on.** `fail()` now changes the plugin's epoch and cancels its scripts, as switching it off does.
- **Signal handlers put back with two calls at once** could be one plugin's, and the other blamed. What is put back is Axis's own, read when a call begins with no other running (but those given up); only a call that ran alone is blamed. Axis's own changes (a signal's source added, removed, or removing itself when it fires, as when Axis stops) are bracketed by `axis_plugin_thread_signals_changing()`/`_changed()`: no call is blamed for them and the new handlers become Axis's own. The gates found this: a plugin with a call still running when Axis was stopped was blamed at its deactivate for the SIGTERM handler GLib had just let go (`/daemon/plugins/clean-stops`); `/plugin-thread/handlers-axis` covers it now.
- **Run scripts held every decision it declared**, whatever its settings. A setting kind of its own, `AXIS_PLUGIN_SETTING_HOOKS` (appended to the enum), names the hooks a plugin is asked at and holds; Run scripts' "Decisions to ask a script for" is one, and naming decisions without a decision script keeps it from starting.
- **Scripts writable by one of Axis's groups** were run. A script and every folder on the way to it must not be writable by its group, whichever; the own-group rule stays for plugins, which run only as an approved SHA-256.
- **aarch64**: the guard refuses to be set up there. Where it cannot be set up, `axisd` now starts as with `--no-plugins` (it did not start before) and says why.
- The library check refuses `DT_FILTER`, `DT_AUXILIARY`, `DT_AUDIT` and `DT_DEPAUDIT`, reads the table at `p_vaddr` as the loader does, and refuses two tables or a table or names it cannot read there.
- YouTube: a fetch for the library is asked as a person's grab (`manual` true), an episode's only once (as the series' grab), and `import.decide` before the download.
- `*reason` is copied and never freed: a literal no longer ends the daemon (`host->reason()` is the way for a text made at run time).
- Comments that said exit 0 is a yes; the guide's list of what recovery covers is now the exact list of functions, with the tail call through NULL that it does not cover.
- After merge, done now as well: the help of "confined" says it holds only with Landlock; "unconfined" needs `AXIS_PLUGINS_SCRIPTS_UNCONFINED` (an administrator's choice in the deployment, not a plugin's); a trial load runs under the probe profile, as the specs now say, and the helper sandbox's spec has five profiles; `tests/test-daemon.c` reads the newest migration; Axis's own plugins are recognised by what the loader loads of them (`axis-plugin-loadsum.c`, also the build's tool), so that a stripped file keeps its approval; a plugin's yes to a replacement is not asked again at the retirement in the same run; a delivery whose event is gone is dropped and said; a call given up while one request to the database has lasted two seconds or more is the database's stall, and its plugin stays in service.

Gates on this work (a copy of the tree, PostgreSQL 17 of its own, 2026-12-02):

- `make check` (AddressSanitizer and UBSan): every program passes but `test-disc`, which fails on main as well.
- `make test` (release): every program passes but `test-web-arr` (intermittent on main too; alone it passed two runs of three) and `test-web-sonarr`, whose pacing test measured 227 ms against 230 under eight programs at once (alone it passed three of three; nothing of this branch is in it).
- `make check-release` passes; `make fuzz`: 69 targets, nothing found.
- ThreadSanitizer, the plugin suites: `test-plugin-thread`, `-events`, `-compile`, `-journal`, `-providers`, `-trust` and `-docs` report nothing. The races reported in `-manager`, `-builtins` and `test-web-plugins` are each a hand-over GLib makes (a `GTask`, a thread's start, its pool), which ThreadSanitizer cannot see in an uninstrumented GLib; each was read. `/fault-guard/ends/quark` and `/plugin-quarantine/fatal` end otherwise under ThreadSanitizer only, whose own handlers take the signal first.
- Not run this time: `make check-container`, `make check-examples`, the listening-to-everything run, any aarch64 build. No person has reviewed this code.

### A database that ran 0101 before ac23cce

ac23cce changed migration 0101 in place: the nine functions named below got `SET enable_nestloop = off`, and the file's header got a comment. No release has 0101, and no installation but the branch author's own ran it. A database that a build of c77391e (or 12235b7, the same 0101) migrated records 0101's earlier checksum, and Axis refuses to start on it: "migration 0101_plugins has been changed since it was applied".

The migrator stores each migration's SHA-256, taken over the file's exact bytes (`axis_db_migration_checksum()` in `src/db/axis-db-migrate-parse.c`), in `axis_schema_migration.checksum`. To bring such a database to ac23cce's 0101, stop Axis, take a backup, and run this in one transaction:

```sql
BEGIN;
ALTER FUNCTION plugin_on_import() SET enable_nestloop = off;
ALTER FUNCTION plugin_on_conversion() SET enable_nestloop = off;
ALTER FUNCTION plugin_on_run_entry() SET enable_nestloop = off;
ALTER FUNCTION plugin_on_movies() SET enable_nestloop = off;
ALTER FUNCTION plugin_on_series() SET enable_nestloop = off;
ALTER FUNCTION plugin_on_episodes_changed() SET enable_nestloop = off;
ALTER FUNCTION plugin_on_request() SET enable_nestloop = off;
ALTER FUNCTION plugin_on_identity() SET enable_nestloop = off;
ALTER FUNCTION plugin_on_setting() SET enable_nestloop = off;
UPDATE axis_schema_migration
   SET checksum = '3e143d74e758b1d157f87677ddf0c9f67c424c4005f46d577180f2b38d60471a'
 WHERE version = 101
   AND checksum = '92ed6dbdbaa7f2ca85d5e589f0157f3027f06821713086d6788d9530333db695';
COMMIT;
```

The `UPDATE` must change one row; if it changes none, the database ran another 0101 (an earlier commit of the branch), and these statements do not fit it. Do not update the checksum without the `ALTER FUNCTION` statements: the schema check at start compares the functions' bodies but not their settings, so such a database starts, and its large statements stay quadratic. If 0101 changes again before it is merged, the new checksum replaces the one above.
