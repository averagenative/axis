# Design

## The problem, and the rule kept

A step on a disk (a file settled, renamed, moved into the recycle folder, removed) sits between database transactions. Every step either has a record of intent made before it, from which a run after a stop can tell what was meant, or is decided again from the disk by the next run. What can go wrong is the record made after the step: it fails, or its outcome is unknown (the connection was lost, or the client deadline of `timeouts-and-retries` gave up a COMMIT that may still commit). The rules kept by every change here:

- No disk step runs without its record of intent, and none runs twice: a step that is taken again (a settling) is the same taken twice as once.
- A record that follows a step that is done is made again when that is safe (it is the same made twice as made once), and an unknown outcome is not taken for a failure: what became of its transaction is read on another connection first.
- When the record cannot be made even so, the state is left so that the recovery that already runs at the next start, or the next run of the job, finishes it from the disk and the records.

## The record of a step outside the database

`axis_db_pool_record(pool, what, work, check, data, error)` in `src/db/axis-db-retry.c`:

1. The work runs as `axis_db_pool_transact()` runs it: in a transaction, run again after a deadlock, a serialization failure or a lock not had in time. Each transaction first reads its own id (`SELECT pg_current_xact_id()`).
2. Any other failure is returned as it came, except an unknown outcome (`axis_db_error_is_unknown_outcome()`: `AXIS_DB_ERROR_CONNECTION_LOST` or `AXIS_DB_ERROR_TIMEOUT`; a statement the server cancelled is a timeout too, which only costs a look). Then what became of that transaction is read on another connection of the pool's (the one the work ran on is closed) with `pg_xact_status()`, which is exact (PostgreSQL 13 and later; Axis needs 15):
   - Committed: the record is there, once the caller's `check`, when given, also finds it. That check is only a second witness: a server that took over from another (a failover with asynchronous replication) may not have the lost transaction, and may have given its id to a new one.
   - Aborted, or lost before its id was read (its COMMIT was never sent): not there. The work is made once more, from the start, and its outcome looked at the same way (two rounds in all).
   - In progress: a COMMIT the server is still making (it waits for a synchronous standby, or the client gave it up at its deadline before the server answered), or a session whose client has gone and that the server has not yet ended. It is looked at again, after waits of 10 ms doubled up to 500 ms, until the pool's answer grace (30 s by default) has passed; not on the main loop's thread, nor once the thread's database work is called off. Still in progress, the record is neither taken for made nor made again: the work's error is returned, and the step's own recovery finishes it.
   - Not known: an id older than the server keeps outcomes for (NULL; never seconds after), or one it never gave (an error, "in the future": a server that took over without this transaction). The work's error is returned, as when the outcome cannot be read at all.

`axis_db_pool_check()` runs a caller's check alone: for a record made on a connection of the caller's that must stay its own (the placement of a converted file holds the scan's volume lock on its connection). The caller then makes it again only under that lock, at the next run. Its two callers read what only their record sets (`state = 'done' AND step = 'recorded'`; the state and `step IS NULL` of a placement given up).

The first version of this change had the caller's check decide alone, on the claim that it reads the last effect of the transaction or a column set only by it. The link's check (`linking_there()`: the import's row of the file names an index row) did not: an earlier run of the same import sets that column, so a run taken up again whose own link was lost before its COMMIT took the earlier run's link for its own and recorded the import with the movie linked to nothing (review finding 1; `/import/relink-lost`). The transaction's outcome decides now, for every caller of `axis_db_pool_record()`.

## Faults made by tests

The tests needed a way to lose a COMMIT after the server committed it, and to refuse an unlock on a connection that stays open; neither the relay of `timeouts-and-retries` nor `pg_terminate_backend` can aim at one statement. `axis_db_test_fault(match, skip, times, fault, sqlstate)` and `axis_db_test_fault_after(after, ...)` (`src/db/axis-db-conn.c`) act on the statements of the calling thread only (thread-local, as the interrupt of a thread's database work is), so that a test's fault never touches another thread's work:

- `AXIS_DB_TEST_FAULT_REFUSE`: a `DO` block that raises the SQLSTATE asked for is sent instead, so the error comes from the server, aborts a transaction open, and is mapped as any error is (40P01 a deadlock, a general error by default).
- `AXIS_DB_TEST_FAULT_LOST_BEFORE`: the connection is closed before the statement is sent: nothing of it is done, the server rolls back a transaction open and lets go of the session's locks.
- `AXIS_DB_TEST_FAULT_LOST_AFTER`: the statement is sent and answered, and the connection is closed before the answer is returned: a COMMIT has committed, and the caller is told the connection was lost.

`after` makes the fault count only once a statement holding that text was sent, to aim at the COMMIT of one transaction. In a daemon no fault is set, and a statement costs one thread-local read more.

`axis_volume_write_test_refuse_owner()` (`src/storage/axis-volume-write.c`) has settling refused its change of owner and group, as the system refuses it (EPERM), which a test run by one user cannot have otherwise.

## The conversion: from the checks passed to done

The records (R) and steps on the disk (D) of a replacement, in order. "Lost" is a record that failed, or whose answer was lost and that was not made; "made, answer lost" is one the server committed whose answer was lost. A stop of the daemon between two steps is the same as the record after the first lost.

| # | Step | Lost (or a stop just before it) | Made, answer lost | Changed | Test |
| --- | --- | --- | --- | --- | --- |
| R1 | The checks passed recorded (`record_passed()`), before anything changes the file | The job fails; the next checks from the start; nothing was changed | The next places it without judging again (AGAIN) | No | `recover-same-name` at `settle` |
| R2 | New: the settling's intent (`record_settling()`): output inode, size and the original's modification time, change time NULL, and the whole file's SHA-256 (`passed_digest`, below) | Read, made again; still lost: the job fails and nothing is settled; the next settles the file whose checks passed (its times are the ones they saw) | Read: made; the job goes on | New | `settle-intent-lost` |
| D1 | Settling (`axis_volume_write_settle()`: owner, mode, modification time, fsync) | - | - | No | - |
| R3 | The settled stamp (`record_output()`) | Before: a file checked on the server was checked from the start (decode and picture comparisons again); one checked on a worker was known by the shape settling gives. Now: read, made again; still lost, the next finish job knows the file by the intent when the intent is enough (below) and places it without measuring again; otherwise it is checked from the start | Before: the job failed, the next placed it. Now: read, made, placed in the same turn | Yes | `settle-record-lost`, `settle-record-answer-lost`; `recover-same-name` and `recover-new-name` at `settle-done` |
| R4 | Placing (state, step and temporary name), before anything in the folder | The job fails; the next settles again (the same values; the change time moves), records the stamp, and places | The next recovers the placement from the disk | No | `recover-*` at `placing` |
| D2, R5 | Adopted (work area to a temporary name in the folder), step `adopted` | The loop decides from the disk (which inode each name holds), never from `step`: a lost step is a stop after the step | The same | No | `recover-*` at `adopt-done` and the step after it |
| D3, R6 | Same name: the original linked into the recycle folder, its place recorded with step `linked` | The next finds the second name by inode (`find_recycled()`) | The same | No | `recover-same-name` at `link-done`, `swap` |
| D4, R7 | Same name: the names exchanged, step `swapped` | Decided from the disk | The same | No | `recover-same-name` at `swap-done`, `unlink` |
| D3', R6' | New name: published, step `published` | Decided from the disk | The same | No | `recover-new-name` at `publish-done`, `retire` |
| D4', R7' | New name: the original retired, its place and step `retired` | `find_recycled()` | The same | No | `recover-new-name` at `retire-done`, `record` |
| D5 | Same name: the original's temporary name removed | - | - | No | `recover-same-name` at `unlink-done` |
| R8 | The replacement recorded (`bookkeeping()`: the index row, done, the memory), one transaction on the placement's connection, under the scan lock | Before and now: the next finds the new file under its name and records it (the same made twice); now also run again after a deadlock | Before: the job failed, and the next found it done and did nothing: the original went with the tidy job when its time came, and the new file's probe waited for the next scan. Now: read on another connection: done, and the original is removed at once | Yes | `place-record-lost`; `recover-*` at `record` |
| D6, R9 | The recycled original removed, `recycle_state` | The next tidy job finds it gone and records `gone` | The same | No (a known limit) | `recover-*` at `remove-original` |

### The settled stamp lost: when the intent is enough

A finish job after a stop, or a lost record, between settling (D1) and the record of its stamp (R3) places the file without measuring it again only when all of these hold (`is_passed_file()`, `as_intended`):

- Its checks passed (R1), and the intent was recorded (R2) with a whole-file SHA-256 of the file whose checks passed (`passed_digest`).
- The file in the work area has the recorded inode and size, the intended modification time (the original's) and a change time not earlier than its checks saw, and its eight sampled MiB are the recorded ones.
- Read whole on this server, it has that SHA-256: the evidence the path of a worker's checks requires. A file written in place after settling, outside the eight samples, its size and modification time put back (`cp -p` or `rsync -a` over the same inode, `touch -r`), is not taken (review finding 2).
- `convert.checks_where` is not "Only on a worker" at that time: reading the file whole is the server's work, which that setting keeps off the server.

The SHA-256 recorded with the intent is the one the checks already have when there is one: the server's whole read of the file when it confirmed a worker's checks (`convert.confirm_whole_file`), or the one recorded with the pass in an earlier turn. For a file whose checks this server measured, with none recorded, it is read whole on the server just before the intent is recorded, once more after the checks (which have just read the file, so much of it is in the page cache). None is read on the server under "Only on a worker", nor for a file checked on a worker without its whole file confirmed (that setting's choice not to read it whole). Without one the intent is not enough: the file is checked from the start (measured on a worker under "Only on a worker"), as before this change; a file checked on a worker is still known by the shape settling gives (`as_settling`, unchanged, which reads the file whole when a digest was recorded, whatever the setting, as before). A conversion in flight across the upgrade has no intent, or none with a digest, and is checked from the start; no migration (the column `passed_digest` holds the digest). Tests: `settle-record-lost` (the digest recorded, the file known by it), `settle-intent-no-digest`, `settle-intent-worker-only`.

The ends that do not place:

| Step | Lost before | Now | Test |
| --- | --- | --- | --- |
| A rejection, a conversion not judged, failed checks: the output removed, then the end recorded (`reject()`, `not_judged()`, `fail_checks()`) | The next finish job judged a file that was gone: rejected by check 1 ("not there") or failed, the real reason and check 9's memory (not worth it with this revision) lost | The end is recorded first, in one transaction (the state, the reason, the rules' version, check 9's memory) with `axis_db_pool_record()`, then the output is removed (`drop_output()`). Lost: nothing removed, the next finish job judges the file again. A removal that fails leaves a file no conversion accounts for, which the tidy job removes after its grace time, as before | `reject-record-lost` |
| A placement given up (`abandon()`): the new file's names removed while the original is under its name, then the end | The next finish job gives it up again for what it finds (a known limit below) | Run again after a deadlock, and read when its answer was lost; one still not made is the next finish job's, as before. Its order is kept: the new file's temporary name is in the library's folder, and a record made first would leave that name there when the removal fails | `abandon-record-lost` |
| Settling refused the original's owner and group (`convert.allow_other_owner` off, a worker of another user) | The output was removed, then the rejection recorded: a record lost left the next finish job to reject the file by check 1 ("not in the work area"), the real reason lost (review finding 3) | Recorded first (`record_end()`), then the output removed (`drop_output()`); lost: nothing removed, and the next finish job is refused the same and records it | `owner-refused-record-lost` |
| A trial kept | Its name recorded before the rename; the next run finds the file under it | No change | none stops it there |

Settling is the one step taken again (R4 lost, or R3 lost and the intent then forgotten because the file changed): it gives the same owner, mode and modification time again, and the record that follows it records the stamp it gave.

A conversion settled by a daemon older than this change whose stamp was not recorded has no intent: it is checked from the start, as before.

## The import: the records between disk steps

Each step of an import, of a series' import (`link_unit()`, the same records) and of a duplicate removed by hand, and what a lost record leads to now. Item 1 listed these as left for this change.

| Step | Record | Before | Now | Test |
| --- | --- | --- | --- | --- |
| The decisions (`store_found()`) | Before anything is placed | The run fails; the next decides again | No change: no step precedes it | - |
| The temporary name | Its row (`step 'temp'`, names, the folder's inode) recorded before it is made | `recover()` settles it from the disk | No change | `/import/crash`, `/import/upgrade-crash` |
| Published (`step 'published'`) | After the rename | `recover()`: the final name leads to the recorded inode | No change | `/import/upgrade-crash` at `published` |
| Linked (`link_film()`, `link_unit()`): the index, the owner's link, the import's mode, the file's row | After the publish | The run fails; the next (`recover()`, the film published) links again: the same made twice | `axis_db_pool_record()`: run again after a deadlock or a lock not had in time (a scan's end can hold the index rows for a while); answer lost: its transaction's outcome decides (the file's row naming its index row only confirms a committed one: alone it was not exact) | `retire-record-answer-lost` (round 3), `relink-lost`, `/import/upgrade-crash` at `linked` |
| An upgrade to the same name: the old file linked into the recycle folder, then its row kept (`place_film()`, `place_unit()`) | Its recycle row `moving` before the link | The run fails; `recover_recycled()` finds the name | `axis_db_pool_record()` | `/import/same-name` |
| An upgrade's old file and its subtitles moved into the recycle folder (`retire_file()`): the recycle row kept and the old index row dropped (`retire_record()`) | Its recycle row `moving` before the move | The run said "could not be moved into the recycle folder" (false), went on and recorded the import: the row stayed `moving` (the file never removed from the recycle folder), the old index row and its link to the title stayed | `axis_db_pool_record()`; still not made: the run stops, the import stays running and is taken up again; its `recover_recycled()` finds the file in the recycle folder, and when it is no longer at its place keeps its row and drops its old index row in one transaction (as `retire_record()` would have), and `retire_list()` does not retire it again | `retire-record-lost` (the subtitle's and the film's record, failed and stopped), `retire-record-answer-lost` (rounds 1 and 2) |
| The import recorded (`finish()`) | After everything | Run again (item 1); lost: the next run finds everything placed and records it | No change | `/import/upgrade-crash` at `retired` |
| A duplicate removed by hand (`axis_import_record_duplicate()`) | Its recycle row `moving` before the move | Tried twice on the title's connection (a savepoint), then once on a connection of its own; the cleanup finishes a row left `moving` after 5 minutes (`axis_import_recover_duplicates()`); a repeat is the same as one (`state IN ('moving', 'kept')`) | No change: already right | test-web-imports, the duplicates' lost database (L1) |
| The cleanup's finish of a duplicate's record (`axis_import_recover_duplicates()`) | After looking at the disk | Only while the row is `moving`; lost: the next hourly run does it | No change | test-web-imports |

Not changed, with its reason: the single-statement records of an import's steps (`set_step()`, `forget_step()`, `keep_source()`) are decided again from the disk by `recover()`; the recycle row written before a move (`recycle_row()`) is a record of intent: when its answer is lost after it was made, nothing is moved, and the row is forgotten by the import's next run (a known limit when the import goes on to be recorded).

## Session locks

Every session-level lock in the daemon (`pg_advisory_lock()`, `pg_try_advisory_lock()` and their `_shared` forms; the `_xact_` forms end with their transaction and are not concerned):

| Lock | Where | Connection | Now |
| --- | --- | --- | --- |
| The migration lock | `take_lock()`, `drop_lock()` in `src/db/axis-db-migrate.c` | The runner's, always closed on release | No change: already closed |
| The daemon lock | `src/db/axis-db-lock.c` | A dedicated connection, never pooled; let go of by closing it | No change |
| The scan's volume lock, exclusive | `axis_library_index_lock()`, `axis_library_index_unlock()` in `src/library/axis-library-index.c` | Pooled, for the whole scan | Noted, let go of by `axis_db_conn_unlock()` |
| The scan's volume lock, shared, by the placement of a converted file | `scan_lock()`, `scan_unlock()` in `src/transcode/axis-conversion-place.c` | Pooled, for the placement | The same |
| The scan's volume lock, shared, looked at by the probe | `scan_running()` in `src/probe/axis-probe-job.c` | Pooled | The same |
| The probe's volume lock | `probe_lock_try()`, `probe_lock_release()` in `src/probe/axis-probe-job.c` | Pooled, for one probe | The same |
| The claim on an import's step of "Delete this download" | `step_claim()`, `step_release()` in `src/import/axis-import-delete.c` | Pooled, for the step | The same |
| The placing of an approved request | `axis_requests_lock_placing()`, `axis_requests_unlock_placing()` in `src/requests/axis-requests.c` | Pooled, for the placing | The same; and a COMMIT refused after the lock was taken (review finding 7) lets go of it through the same call |

`axis_db_conn_note_session_lock()` counts a lock taken on the connection. `axis_db_conn_unlock()` runs the unlock and expects `true`: when the statement fails for any reason (refused, the answer lost: the outcome unknown) or answers that the session held no such lock, the connection is marked to be closed on release. `axis_db_pool_release()` closes a connection that still has a lock noted, with a warning (a caller that did not let go). Closing the connection ends the session, and the server lets go of every lock it held. The count is reset when the connection is closed or opened again.

## Known limits

- **A recycled original removed whose record is lost.** The next tidy job finds it gone and records `gone` instead of `removed`; the file is gone either way.
- **A placement given up whose record stays lost.** The next finish job gives it up again for what it finds: for the same reason when the original changed, but as "the new file is gone from the work area" (failed) when it was the new file that changed, or a file of the new name that appeared. Nothing is lost.
- **A recycle row of intent whose answer was lost after it was made.** Nothing is moved; the import's next run forgets the row (`recover_recycled()`), but an import that goes on to be recorded keeps it, naming a file that is still at its place.
- **The check after a lost answer takes a second connection** while the placement holds its own: with the pool exhausted it waits at most the acquire timeout and then reports the failure, as a lost record.
- **A COMMIT that the client gave up at its deadline while the server still makes it** (waiting for a synchronous standby, say) is looked at until the pool's answer grace has passed and then reported failed although it may commit afterwards, for the step's recovery to find made; this is tested on the database layer alone (`/db/pool/record-in-progress`), not through a conversion's or an import's records.
- **After a failover**, a lost transaction's outcome is read from a server that may never have had it: an id it never gave is an error, reported as a failure, but one it has given since to another transaction can read committed, which only the caller's check then catches (each caller of `axis_db_pool_record()` passes one).
- **Records other than these** (a person's edits, the single statements of most jobs) still report a lost answer as a failure, though the change may have been made.
