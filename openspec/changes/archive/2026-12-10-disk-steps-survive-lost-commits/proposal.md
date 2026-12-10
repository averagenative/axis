# Database resilience 2: disk steps that survive a lost commit

## Why

A conversion and an import change files on a disk between database transactions: a converted file is settled (given the original's owner, mode and modification time), moved into the original's folder and given its name; an original is retired into the recycle folder; an import's file is published under its name; an upgrade's old file is moved into the recycle folder. Each step is recorded after it is taken. When that record fails, or its outcome is unknown (the connection lost, the client deadline of `timeouts-and-retries` reached during COMMIT), the disk and the database disagree until something settles them.

The review of the database layer, and the review of `timeouts-and-retries` (findings 4 and 7), found four places where that ended badly:

- A converted file settled whose stamp was not recorded was checked again from the start, its decode and picture comparisons made again on the server, because nothing said which stamp settling had given it.
- An upgrade whose record of a retired file failed said that the old file "could not be moved into the recycle folder", carried on and recorded the import. The file was in the recycle folder with its row left "moving" (never removed from there), and its old index row and its link to the title stayed.
- The ends of a conversion that removed its output first (a rejection, a conversion not judged, failed checks) recorded the end after: a record lost left a later finish job to judge a file that was gone, with the wrong check named and check 9's memory lost.
- A session-level advisory lock whose unlock failed on a connection that stayed open went back to the pool with the connection, and stayed held for as long as that connection lived: a scan's volume lock held so would stop every scan, placement and probe of that volume.

This is the second of the planned changes under "Database resilience" in `openspec/project.md`.

## What changes

- **A record that must be made.** `axis_db_pool_record()` makes the record of a step already taken outside the database, in a transaction, run again after a deadlock, a serialization failure or a lock not had in time (`axis_db_pool_transact()`). When its answer was lost (`axis_db_error_is_unknown_outcome()`: the connection lost, no answer in time), it reads, on another connection, what became of the record's transaction (`pg_xact_status()`) before it makes it again or says it failed. `axis_db_pool_check()` does the reading alone, for a record made on a connection that holds a lock.
- **A conversion records its settled stamp before it settles.** Before the output is settled, the stamp settling gives it (its inode and size, the original's modification time) is recorded as intended, its change time left empty, with the whole file's SHA-256; settling waits until that record is known to be made. A finish job after a stop between settling and the record of the full stamp knows the settled file by that intent, reading it whole again, and places it without measuring anything again.
- **A conversion's end is recorded before its output is removed.** A rejection (with check 9's memory), a conversion not judged, failed checks and settling refused the original's owner are recorded in one transaction first; the output is removed after, and a removal that does not happen leaves a file that the tidy job removes after its grace time.
- **The records of a placement.** The record of a replacement (the index row, the conversion done, its memory) and of a placement given up are run again after a deadlock, and read again when their answer was lost; a record that is still not made is the next finish job's, which decides from the disk as before.
- **A failed retire transaction is retried, and finished by the next run.** The record of a retired file, of an upgrade's old file linked into the recycle folder, and of a placed file's link use `axis_db_pool_record()`. A retired file whose record still cannot be made stops the run instead of being reported as not moved; the next run's recovery finishes that record by where the file is: its recycle row kept, its old index row dropped when the file is no longer at its place, and it is not retired again.
- **A session lock whose unlock fails closes its connection.** `axis_db_conn_note_session_lock()` and `axis_db_conn_unlock()`: a connection whose session-level lock could not be let go of (the unlock refused, its answer lost, or no such lock held) is closed on release, and so is one released still holding a noted lock, with a warning. Applied to every session-level lock in the daemon.
- **Faults made by tests.** `axis_db_test_fault()` and `axis_db_test_fault_after()`: statements of the calling thread that match a text are refused with a SQLSTATE, or their connection is lost before they are sent or after they are answered.

## Impact

- Capabilities: `database` (the record of a step outside the database, session locks), `conversion-execution` (the settling's intent, the ends recorded before the output is removed, a replacement's record whose answer was lost), `import` (a retired file's record finished by the next run).
- Code: `src/db/` (`axis-db-conn.c`, `axis-db-pool.c`, `axis-db-retry.c`, `axis-db-error.c`, `axis-db-private.h`), `src/storage/axis-volume-write.c` (a switch for tests), `src/transcode/axis-conversion.c`, `axis-conversion-tidy.c`, `axis-conversion-place.c`, `axis-conversion-verify.c`, `src/import/axis-import-run.c`, `src/import/axis-import-delete.c`, `src/library/axis-library-index.c`, `src/probe/axis-probe-job.c`, `src/requests/axis-requests.c`.
- Tests: `tests/test-db-pool.c`, `tests/test-conversion.c`, `tests/test-import.c`, `tests/test-library-scan.c`, `tests/test-requests.c`.
- Behaviour that differs: a finish job after a stop between settling and its record no longer measures the checks again; an upgrade whose retire record fails stops and is finished by its next run instead of being recorded imported with its old file half retired; the output of a rejected conversion may stay in the work area for the tidy job's grace time when its removal fails, as before. No page shows different data.
- Upgrade: nothing to do; no migration. A conversion settled by an older daemon whose stamp was not recorded is checked from the start, as before.
