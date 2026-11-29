# Database resilience 1: timeouts and retries

## Why

A review of how Axis behaves when its database fails found that a database session waited for a lock as long as the statement timeout allowed (a minute), that a deadlock, a serialization failure and a lock wait that ran out came back as the error of any failed statement, so that nothing could tell them from a bug and run the work again, and that a statement sent to a server that went silent without closing the connection waited for ever on the thread that sent it. Two transactions that lock a job and a module's own row did so in opposite orders, so that a cancel by a person and a worker's report at the same moment could end one of them as a deadlock. The metrics did not say how the connection pool was used.

This is the first of the six planned changes under "Database resilience" in `openspec/project.md`. It is hardening: what a page or a job does on the happy path does not change.

## What changes

- **Timeouts.** Every pooled session has a `lock_timeout` (15 s by default) below its `statement_timeout` (60 s by default). Both are settings, `[database] statement_timeout` and `lock_timeout` (or `AXIS_DATABASE_STATEMENT_TIMEOUT`, `AXIS_DATABASE_LOCK_TIMEOUT`), in seconds, 0 for none; a lock timeout that is not shorter than the statement timeout stops the daemon at start. Migrations run with neither.
- **Errors of their own.** A deadlock (SQLSTATE 40P01), a serialization failure (40001) and a lock not had in time (55P03) are `AXIS_DB_ERROR_DEADLOCK`, `AXIS_DB_ERROR_SERIALIZATION` and `AXIS_DB_ERROR_LOCK_TIMEOUT`, and `axis_db_error_is_retryable()` says that they are worth running again.
- **A bounded retry.** `axis_db_conn_transact()` and `axis_db_pool_transact()` run a piece of work in a transaction and run it again, in a new one, when it fails with one of those errors: at most three times, after a wait of 25 to 50 ms and then 50 to 100 ms, and never starting later than 30 s after the first. `axis_db_conn_retry()` and `axis_db_pool_exec_retry()` do the same for statements that are atomic on their own. A new attempt is logged at debug level; when they run out, one warning names the operation, at most once a minute for each. The retry is applied to the worker's report and the end of a job a worker holds, the record of an in-process job's result, the cancel of a conversion and of a conversion run, a conversion given back to its run, the record of an import, the decisions on requests, and the deletes of old searches, history and jobs.
- **One lock order.** A transaction that locks a job's row and a module's own row locks the job's first. The cancel of a conversion, a conversion given back to its run and the cancel of a run now do so; the rule is written in `src/jobs/axis-job-lifecycle.h`.
- **Keep-alives and a client deadline.** Every connection asks for TCP keep-alives (30 s idle, then every 10 s, given up after 3) and a TCP user timeout of 60 s, unless the database URL sets its own. A statement given no deadline of its own fails with `AXIS_DB_ERROR_TIMEOUT`, its connection closed, once the statement timeout it runs under and 30 s more have passed without an answer.
- **The pool in `/metrics`.** `axis_database_connections{state="in_use"|"idle"}`, `axis_database_connections_max`, `axis_database_waiting` and `axis_database_wait_timeouts_total`.

## Impact

- Capabilities: `database` (timeouts, errors, the retry, the client deadline, keep-alives), `job-queue` (the lock order), `deployment` (the pool in the metrics).
- Code: `src/db/` (`axis-db-conn.c`, `axis-db-pool.c`, `axis-db-error.c`, `axis-db-migrate.c`, the new `axis-db-retry.c`), `src/core/axis-config.c`, `src/axisd/main.c`, `src/jobs/axis-job-lifecycle.c`, `src/jobs/axis-job-queue.c`, `src/jobs/axis-job-builtin.c`, `src/jobs/axis-history.c`, `src/api/axis-worker-api.c`, `src/transcode/axis-conversion.c`, `src/transcode/axis-conversion-run.c`, `src/import/axis-import-run.c`, `src/requests/axis-requests-decide.c`, `src/requests/axis-requests.c`, `src/acquire/axis-acquire-follow.c`, `src/web/axis-web-metrics.c`.
- Tests: `tests/test-db-pool.c`, `tests/test-db-resilience.c` (findings F-10 and F-11 become ordinary tests), `tests/test-conversion.c` (`/conversion/lock-order`), `tests/test-config.c`, `tests/test-web-metrics.c`.
- Behaviour that differs: a statement that waits more than 15 s for a lock fails as a lock wait instead of waiting up to a minute; in the callers listed it is run again. A statement whose server stopped answering fails after 90 s instead of never. No page shows different data.
- Upgrade: nothing to do. The new settings have defaults; no migration.
