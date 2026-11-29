# Design

## The timeouts

Every pooled session gets `statement_timeout` and `lock_timeout` at connect, with the session's other settings (`apply_settings()` in `src/db/axis-db-pool.c`). The defaults are 60 s and 15 s.

- **Why 15 s.** A lock in Axis is held for milliseconds on the happy path: its transactions are short, and the long ones (the Analysis and estimate refreshes, a conversion run's list) take try-locks or write rows of their own. A wait of 15 s means that something holds a lock for far longer than it should. Well above `deadlock_timeout` (1 s), so a deadlock is still reported as a deadlock. Well below the statement timeout, so that a lock wait is reported as a lock wait (55P03), which is worth running again, and not as a slow statement (57014), which is not. With the retry, a wrapped caller that waits on one lock at a time waits at most about 30 s (two attempts of 15 s; a third does not start 30 s after the first). The lock timeout applies to each lock wait, not to each attempt, and the budget only stops an attempt from starting: the cancel of a conversion waits on two locks (the job, then the conversion), so one attempt can take about 30 s, a second can start at 29 s, and the whole call can take about 60 s, which is the minute a single wait could take before.
- **Settings.** `[database] statement_timeout` and `lock_timeout`, or `AXIS_DATABASE_STATEMENT_TIMEOUT` and `AXIS_DATABASE_LOCK_TIMEOUT`, in seconds from 0 to 86400, 0 for none, as the other durations of the bootstrap configuration. When both are set, the lock timeout must be shorter: `axis_config_check_required()` refuses the configuration otherwise, before anything connects. `axis_db_pool_new_full()` takes them; `axis_db_pool_new()` keeps the defaults for the tests and tools that call it.
- **Exempted.**
  - Migrations: the migration runner's session turns both off (`axis_db_conn_set_session_timeouts(conn, 0, 0)`), and its connection is closed on release as before. A migration may be long, and its DDL may wait for the locks of a backup that runs (`pg_dump` holds an `ACCESS SHARE` lock on every table it dumps). The wait for the migration lock of another runner is exempt with it.
  - The placing of an approved request: `axis_requests_lock_placing()` waits on a session advisory lock that another placing of the same title holds while its module adds the title, which may ask a details provider. That one wait runs with `SET LOCAL lock_timeout = 0` (`set_config(..., true)` in a transaction of its own; the session's lock outlives the transaction, the setting does not), so it waits as long as the statement timeout allows, as before.
  - Transactions that set their own statement timeout with `SET LOCAL statement_timeout` (the Analysis refresh and the estimates, 180 s; the end of a library scan, 600 s; the library and estimate lists, 5 s) keep it. The lock timeout of 15 s applies within them; none of them waits for a lock held by another writer on the happy path.
  - Retention deletes were already batched (at most 1,000 searches, a bounded number of history rows, the finished jobs) and are now run again when one batch meets a lock it does not get or a deadlock.
  - Index builds happen in migrations only.
- **The daemon lock and the listener.** Their connections are opened with the pool's settings (`axis_db_pool_connect_dedicated()`), the lock timeout included. Neither ever waits for a lock: the daemon lock is taken with `pg_try_advisory_lock()`, the holder is read from `pg_locks`, and every command has its own deadline; the listener's `LISTEN` takes no lock that another session holds for long, and a `NOTIFY` waits only for another commit's notification lock. So neither can be made to fail by the lock timeout, and neither needed an exemption.

## The errors

`conn_set_result_error()` maps the SQLSTATE of a failed result: 40P01 to `AXIS_DB_ERROR_DEADLOCK`, 40001 to `AXIS_DB_ERROR_SERIALIZATION`, 55P03 to `AXIS_DB_ERROR_LOCK_TIMEOUT` (a lock wait past `lock_timeout`, and `NOWAIT` finding a lock taken, are the same SQLSTATE). The codes are appended to `AxisDbError`; none is renumbered. The message is unchanged, SQLSTATE included, so `axis-movies-links.c`, which reads "SQLSTATE 55P03" in a `NOWAIT`'s message, works as before. No caller matched `AXIS_DB_ERROR_QUERY` for these states; the daemon lock's own reader maps its errors itself and is not affected.

`axis_db_error_is_retryable()` is true for those three codes only: not for a lost connection (a commit may have happened), a statement timeout, or any other failure.

## The retry

`src/db/axis-db-retry.c`:

- `axis_db_conn_transact(conn, what, work, data, error)`: `BEGIN`, the work, `COMMIT`. On a retryable error, at the work or at the commit, it rolls back, waits, and runs the work again in a new transaction.
- `axis_db_conn_retry()`: the same for work that is one statement, or statements each atomic on their own whose second run after a first that failed part-way is the same as one run (the job prune's two deletes). No `BEGIN` or `COMMIT` is sent, so the statements a page or a job costs do not change. Inside a caller's transaction it does not run anything again: that transaction is aborted.
- `axis_db_pool_transact()` and `axis_db_pool_exec_retry()` acquire a connection for it and release it.

Terms: at most `AXIS_DB_RETRY_ATTEMPTS` (3) in all; the wait before the second attempt is drawn at random between 25 and 50 ms, and twice that before the third, so that two transactions that met do not meet again at once; no attempt starts later than `AXIS_DB_RETRY_BUDGET_MS` (30 s) after the first; none once the thread's database work is called off (`AxisDbInterrupt`). The wait is `g_usleep()` on the calling thread, which is never the main loop's: every wrapped caller already ran on a job's thread, a worker API task or an htmx-glib threaded response, as every database call must (the pool says so in a debug build). If it were the main loop's, the retry would not sleep.

The work must be safe to run again: statements on the connection only, nothing on a disk, no request to another service, no message to the main loop, and what it hands back set afresh at each start (`AxisDbWork` in `axis-db-conn.h`). It never begins, commits or rolls back.

Logging: each new attempt is a debug line naming the operation, the error and the wait. When the attempts run out, one warning names the operation and the last error; for each operation at most one a minute, and the next says how many were not logged. The caller's own handling of the error is unchanged.

## Where the retry is applied, and where not

Every transaction that changes rows (`axis_db_conn_begin()`, about 125 of them in 70 files) was looked at for whether it meets another writer and whether a disk step, a request or anything else outside the database happens inside it. The ones wrapped:

| Operation | Where | What it locks or changes | Why it can meet another |
| --- | --- | --- | --- |
| recording a worker's result | `op_complete()`, `axis-worker-api.c` | the job (`FOR UPDATE`), then the conversion (`axis_conversions_encoded()`, `axis_conversions_verified()`), an estimate's samples, the job's end | a person's cancel of the conversion; the tidy job's look at conversions whose job is back in the queue |
| ending a job a worker holds | `end_held()`, `axis-worker-api.c` | the job, then its end | the lease sweep; a cancel |
| recording a job's result | `record_result()`, `axis-job-queue.c` (one statement, `axis_db_conn_retry()`) | the job, under its lease | a cancel; a module's transaction that locks the job (the cancels below) |
| cancelling a conversion | `axis_conversions_cancel()` | the job, then the conversion (the order changed, below) | a worker's report |
| giving a conversion back to its run | `axis_conversions_give_back_for_run()` | the job, the conversion, the run's entry | a worker's claim and report; the run's step |
| cancelling a conversion run | `axis_conversion_runs_cancel()` | the list job, then the run | the run's list job and its step |
| recording an import | `finish()` and the series' finish, `axis-import-run.c` | the import, its recycled files, the download, the title's history | the download tracker, which changes the download; a person's actions on the import |
| approving, declining, withdrawing a request; withdrawing a deleted account's | `in_transaction()`, `axis-requests-decide.c` | the title's and the person's advisory locks, the request, its followers | another person's request for the same title; the portal |
| deleting old searches | `axis_acquire_prune_searches()` (statement) | searches, their stored releases, the grabs that name them (`SET NULL`) | a search being stored; a grab |
| deleting old history | `prune_part()`, `axis-history.c` (statement) | events, grabs, downloads, imports, by batch | the writers of those rows |
| deleting old jobs | `prune_handler()`, `axis-job-builtin.c` (statements) | finished jobs | the lease sweep, a retry by a person |

A withdrawal handed back whether the request went to a follower through its data; it is now set afresh at each attempt.

Left as they are:

- **Transactions between disk steps of an import** (item 6, "Disk steps that survive a lost commit"): `store_found()` (before anything is placed), `link_film()` and `link_unit()` (each indexes the file it placed through its descriptor inside the transaction, and the next step relies on what it recorded), `retire_record()` (item 6 names it: "a failed retire transaction is retried"), `axis_import_record_duplicate()` (after the move to the recycle folder), and the records of `axis_import_recover_duplicates()` (after a removal by hand). Today a failure there fails the run, and `recover()` settles the files on the next one.
- **The conversion state machine around disk steps** (item 6): the tidy job's records after it removes an output (`reject()`, `not_judged()`, `fail_checks()`), a trial kept, and the placing of a converted file (`axis-conversion-place.c`, the swap and the retire of the original).
- **The worker's claim** (`op_claim()`): the claim is one statement that skips locked rows, and its description (`axis_conversions_describe_encode()` and `_verify()`) locks the conversion alone; a failure hands the job back, and the worker asks again.
- **Long transactions that write their own rows**: a conversion run's list (`REPEATABLE READ`, minutes; a serialization failure there means the run was cancelled under it, and the list job's own retry finds it cancelled), the Analysis and estimate refreshes (try-locks: one at a time).
- **A person's edits on the pages** (movies, series, profiles, indexers, settings, accounts, library folders and volumes): one person's action, its error shown on the page; they can try again. Not wrapped in this change.
- **Statements on their own** (most of the daemon's writes): atomic already; a deadlock there fails the statement, and its caller handles the error as before.

## One lock order

The rule, at its home in `src/jobs/axis-job-lifecycle.h`: a transaction that changes a job and a row of a module's own locks the job's row first. A module that holds only the job's id reads it from its row without a lock, locks the job (`axis_job_lock()`, new), locks its own row, and checks that its job is still the one it locked; a job that changed between the two reads fails the attempt as a serialization failure, and the retry runs it again.

Every transaction that locks both was found by reading every call of the job lifecycle outside `src/jobs/` (`axis_job_cancel`, `_succeed`, `_fail`, `_hand_back`, `_lock_remote`, `_enqueue`):

| Transaction | Order before | Now |
| --- | --- | --- |
| a worker's report (`op_complete()`) | job, then conversion or samples | unchanged |
| the end of a job a worker holds (`end_held()`) | the job only | unchanged |
| the tidy job's conversions whose job is back (`given_back()`, one statement) | job (`FOR UPDATE OF j`), then conversion | unchanged |
| cancelling a conversion | conversion (`FOR UPDATE`), then job | job, then conversion |
| giving a conversion back to its run | conversion, then job | job, then conversion |
| cancelling a conversion run | run (`FOR UPDATE`), then list job | list job, then run |
| a worker's claim and the description of its work | the job alone (one statement, committed), then the conversion alone | unchanged |
| creating a job in a module's transaction (`axis_job_enqueue()`: a conversion, a run's step, an estimate, a probe, a scan, metadata, a request's title) | a new row; a wait only on another transaction that inserted the same de-duplication key | unchanged |
| the cancels of YouTube downloads, a migration's reading, an estimate's measurement | the module's row in one statement, committed, then the job in another | unchanged: no transaction holds both |

The cancel of a conversion against a worker's report is the pair that could deadlock: the report locks the job and then the conversion, the cancel locked the conversion and then the job. The run's cancel has no partner that locks the run after its list job's row (the list job's progress is written on another connection, outside its transaction, and the queue records its end in one statement); it was changed so that the rule has no exception. The list job does hold the run's row in a weaker way: each entry it inserts takes `FOR KEY SHARE` on the run's row through its foreign key, until the list commits. `lock_run()` therefore takes `FOR NO KEY UPDATE`, which does not conflict with it (no caller changes the run's `id` or deletes the run), so a cancel does not wait for a list that takes minutes; the list's final update then fails as a serialization failure, which is the path that means the run was cancelled under it.

In-process jobs: the queue changes a job's row in single statements (claim, lease renewal, progress, end), never in a handler's transaction, so a handler's own transaction never holds a job's row.

`/conversion/lock-order` in `tests/test-conversion.c` holds the order: the report's session locks the job, a cancel starts and waits for a lock, the report goes on to the conversion and commits. Its session looks for deadlocks after 50 ms (the server's default is 1 s), so with the old order it would be the one PostgreSQL ends. With the old order put back by hand, the report failed with SQLSTATE 40P01; with the new one, the report commits and the cancel is refused because the conversion is past encoding.

## Keep-alives and the client deadline

Queries were already sent with libpq's asynchronous calls and waited for with `poll()` (`axis_db_conn_run()`), with a deadline when the caller gave one (the probes, the metrics) and none otherwise. So the smallest sound mechanism was a deadline for the others.

- **Keep-alives.** `pool_connect_counted()` passes libpq `keepalives=1`, `keepalives_idle=30`, `keepalives_interval=10`, `keepalives_count=3` and `tcp_user_timeout=60000` before the URL, so a URL that sets any of them keeps its own (libpq keeps the last value of a keyword, and the URL's are applied where the URL is). They notice a host or a network that is gone within about a minute, whether the connection is idle or a statement waits for its answer. They do not notice a server whose kernel still answers but whose process does not (a process that hangs, a proxy that holds the connection open). Over a Unix socket libpq ignores them.
- **The client deadline.** A statement given no deadline (every `axis_db_conn_exec()`, `begin`, `commit` and `rollback`) is given up once the statement timeout it runs under and the pool's answer grace (30 s, `axis_db_pool_set_answer_grace()` for tests) have passed without an answer: it fails with `AXIS_DB_ERROR_TIMEOUT` and a message that says so, and its connection is closed on release, as at any deadline. A server that is alive answers within the statement timeout, with the result or with its own cancellation, so the deadline never cuts short a statement the server would have let finish. The exception is a `COMMIT` that waits for the disk for more than the grace: it is reported as not done though it may commit, as a commit lost with its connection already is.
- **Which statement timeout.** The pool's, set at connect; a `SET LOCAL statement_timeout = '<n>'` (s, ms, min or h, quoted or not) in a transaction is followed for the rest of that transaction; any other statement that sets it (`SET`, `RESET`, `set_config()`) leaves the session's unknown, and the connection without a client deadline until it is closed. A statement timeout of 0 means no client deadline. The migration runner sets its session's through `axis_db_conn_set_session_timeouts()`, so it is known to be none.
- **The bound a caller can rely on.** A call on a pooled connection returns within the acquire timeout (30 s), a connection attempt (10 s, when one is made) and the statement timeout and 30 s more: 90 s for a statement under the default. A statement in a transaction that set its own timeout: that timeout and 30 s more. A migration, and a session whose timeout was changed otherwise or is off: no client bound, the keep-alives only.

The test (`/db/pool/client-deadline`) puts `tests/axis-test-relay.c` between the pool and PostgreSQL and stalls the connection (nothing passes, both ends stay open), with a statement timeout of 1 s and a grace of 0.5 s: the statement fails after 1.5 s, the next acquire opens a new connection, and a transaction's `SET LOCAL statement_timeout = '3s'` makes its bound 3.5 s.

## The pool in the metrics

`axis_db_pool_get_usage()` reads, at one moment and without a question to the database: the pool's size, the connections acquired, the free ones that are open, the callers waiting, and the waits that ran out (counted where `pool_acquire()` gives up at its deadline; a wait called off by an interrupt is not counted). `/metrics` reports them after its database questions, so its own connection is back:

```
axis_database_connections{state="in_use"} 1
axis_database_connections{state="idle"} 2
axis_database_connections_max 3
axis_database_waiting 0
axis_database_wait_timeouts_total 1
```

The names follow `axis_database_up` and the other series: gauges without a suffix, a counter with `_total`.

## Known limits

- **Storage operations hold the storage advisory lock through disk work.** `begin_locked()` in `src/storage/axis-volume.c` takes the storage advisory lock, and adding a volume, relocating one, restoring a marker and writing a late marker keep it while they probe or write on the disk (up to 10 s for a probe and 30 s for a marker). A second storage operation at the same moment now fails after the 15 s lock timeout with "lock not had in time" where it used to wait, a volume guard writing a late marker included. It needs two storage operations at once on a slow disk, and the code is older than this change, so it is left as it is; the fix would be a longer `SET LOCAL lock_timeout` in those transactions.
- **A commit that notifies waits under the lock timeout.** A transaction that sends a notification (a job's enqueue or cancel) takes the database-wide notification lock at `COMMIT` and holds it through the commit's flush to disk. That wait is a lock wait, so during a disk stall of more than 15 s other notifying commits fail with a lock timeout where they used to wait for the statement timeout. They are rolled back, so this is safe, and the wrapped callers run again.
