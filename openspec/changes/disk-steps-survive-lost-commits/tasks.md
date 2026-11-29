# Tasks

## 1. The database layer

- [x] 1.1 `axis_db_error_is_unknown_outcome()`: a lost connection or no answer in time.
- [x] 1.2 `axis_db_pool_record()` and `axis_db_pool_check()` (`src/db/axis-db-retry.c`): run again after a deadlock, read on another connection after a lost answer, made once more when not there.
- [x] 1.3 `axis_db_test_fault()` and `axis_db_test_fault_after()` (`src/db/axis-db-conn.c`): a statement of the calling thread refused with a SQLSTATE, or its connection lost before it is sent or after it is answered.
- [x] 1.4 Tests: `/db/pool/test-fault`, `/db/pool/record`.

## 2. Session locks

- [x] 2.1 `axis_db_conn_note_session_lock()`, `axis_db_conn_unlock()`; `axis_db_pool_release()` closes a connection that still holds a noted lock.
- [x] 2.2 Every session-level lock found (design.md) and applied: the scan's volume lock (the scan, the placement of a converted file, the probe's look), the probe's volume lock, the claim of "Delete this download", the lock on placing an approved request (and its COMMIT refused after the lock was taken); the migration lock and the daemon lock already close their connections.
- [x] 2.3 Tests: `/db/pool/session-lock`, `/library/scan/unlock-fails`, `/requests/decide/placing-unlock-fails`; each seen to fail with the closing switched off.

## 3. The conversion

- [x] 3.1 The settling's intent recorded before settling (`record_settling()`); the settled stamp recorded with `axis_db_pool_record()`; the row says when only the intent is there (`output_settling`).
- [x] 3.2 A file settled after its intent is known for the one whose checks passed (`is_passed_file()`), the whole file's digest required when one was recorded.
- [x] 3.3 A rejection, a conversion not judged and failed checks recorded first, in one transaction, then the output removed (`record_end()`, `drop_output()`).
- [x] 3.4 The replacement's record and a placement given up: run again after a deadlock, read on another connection after a lost answer.
- [x] 3.5 Every step walked, crash and lost record before and after each (design.md, the tables).
- [x] 3.6 Tests: `/conversion/settle-record-lost` (seen to fail with the intent ignored: the checks measured again), `/conversion/settle-record-answer-lost`, `/conversion/settle-intent-lost`, `/conversion/place-record-lost`, `/conversion/reject-record-lost`, `/conversion/abandon-record-lost`; `/conversion/recover-same-name`, `/conversion/recover-new-name` and `/conversion/recover-on-worker` for every other step, as before.

## 4. The import

- [x] 4.1 The records of a placed file's link (`link_film()`, `link_unit()`), of an old file linked into the recycle folder, and of a retired file (`retire_record()`) with `axis_db_pool_record()`.
- [x] 4.2 A retired file moved and not recorded stops the run (`moved_unrecorded()`); `recover_recycled()` finishes the record of a file moved into the recycle folder (its index row dropped when it is not at its place), and `retire_list()` does not retire it again.
- [x] 4.3 Every record between an import's disk steps walked (design.md), with what was already right.
- [x] 4.4 Tests: `/import/retire-record-lost` (the subtitle's and the film's record, failed and stopped; seen to fail with the index row left), `/import/retire-record-answer-lost` (a lost answer, a deadlock, the link's lost answer); `/import/upgrade-crash` as before.

## 5. Records

- [x] 5.1 `openspec/project.md`: point 2 of "Database resilience" built; the known limits of the database corrected.

## 6. The review's findings

- [x] 6.1 Finding 1: `axis_db_pool_record()` decides a lost answer by its transaction's outcome (`pg_current_xact_id()` read in the transaction, `pg_xact_status()` on another connection; in progress waited for until the answer grace, then a failure); a caller's check only confirms a committed one. Tests: `/db/pool/record`, `/db/pool/record-in-progress`, `/import/relink-lost` (the review's probe), each seen to fail with the caller's check deciding alone.
- [x] 6.2 Finding 2: the settling's intent records the whole file's SHA-256 (the one the checks have, or read on the server that measured them, never under "Only on a worker"), and the intent is enough only with it, read again, and not under "Only on a worker". Tests: `/conversion/settle-record-lost` (the digest recorded), `/conversion/settle-intent-no-digest`, `/conversion/settle-intent-worker-only`, each seen to fail with the digest not made or not required.
- [x] 6.3 Finding 3: settling refused the original's owner records the rejection first, then removes the output (`axis_volume_write_test_refuse_owner()` for the test). Test: `/conversion/owner-refused-record-lost`, seen to fail with the old order.
- [x] 6.4 `axis_conversion_record_there()`, never called, removed; the design note corrected (the claim that every check read what only its record sets), the settled stamp's shortcut stated exactly, and the limits of a COMMIT given up while the server makes it and of a failover added.
