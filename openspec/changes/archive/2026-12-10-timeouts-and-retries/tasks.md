# Tasks

## 1. Timeouts

- [x] 1.1 `lock_timeout` on every pooled session with the other settings; the statement and lock timeouts given to `axis_db_pool_new_full()`, 60 s and 15 s by default.
- [x] 1.2 `[database] statement_timeout` and `lock_timeout`, `AXIS_DATABASE_STATEMENT_TIMEOUT` and `AXIS_DATABASE_LOCK_TIMEOUT`; a lock timeout not shorter than the statement timeout refused at start; both in the start-up line and `axis_config_describe()`.
- [x] 1.3 The migration runner turns both off for its session; the placing of a request waits for its lock without the lock timeout.
- [x] 1.4 Tests: `/db/pool/session-settings`, `/db/pool/timeouts-configured`, `/db/pool/lock-timeout`, `/db/review/lock-timeout` (finding F-10), `/config/database/timeouts`, and `/db/migrate/statement-timeout-disabled` as before.

## 2. Errors

- [x] 2.1 `AXIS_DB_ERROR_DEADLOCK`, `AXIS_DB_ERROR_SERIALIZATION`, `AXIS_DB_ERROR_LOCK_TIMEOUT` from SQLSTATE 40P01, 40001 and 55P03; `axis_db_error_is_retryable()`.
- [x] 2.2 Tests: `/db/review/deadlock-retryable` (finding F-11), `/db/review/serialization-retryable`, `/db/pool/lock-timeout`.

## 3. The bounded retry

- [x] 3.1 `axis_db_conn_transact()`, `axis_db_conn_retry()`, `axis_db_pool_transact()`, `axis_db_pool_exec_retry()` (`src/db/axis-db-retry.c`): three attempts, a jittered wait, a budget of 30 s, a debug line for each new attempt, one warning a minute for each operation when they run out.
- [x] 3.2 Applied: a worker's result and the end of a job it holds, an in-process job's result, the cancel of a conversion and of a run, a conversion given back to its run, the record of an import (movies and series), the decisions on requests, the deletes of old searches, history and jobs.
- [x] 3.3 Examined and left, each with its reason (design.md): the import's and the conversion's transactions between disk steps (item 6), the worker's claim, the long single-writer transactions, a person's edits on the pages.
- [x] 3.4 Tests: `/db/retry/deadlock`, `/db/retry/runs-out`, `/db/retry/not-retried`, `/db/retry/statement`.

## 4. One lock order

- [x] 4.1 The rule in `src/jobs/axis-job-lifecycle.h`; `axis_job_lock()`.
- [x] 4.2 Every transaction that locks a job and a module's row found (design.md); the cancel of a conversion, a conversion given back to its run and the cancel of a run lock the job first.
- [x] 4.3 Test: `/conversion/lock-order`, seen to fail with SQLSTATE 40P01 with the old order put back.

## 5. Keep-alives and the client deadline

- [x] 5.1 libpq `keepalives`, `keepalives_idle`, `keepalives_interval`, `keepalives_count`, `tcp_user_timeout` before the URL, which may set its own.
- [x] 5.2 The client deadline: the statement timeout followed (the pool's, a transaction's `SET LOCAL`, none when it is off or changed otherwise) and the answer grace of 30 s.
- [x] 5.3 Tests: `/db/pool/keepalives`, `/db/pool/client-deadline` (a stalled relay).

## 6. The pool in the metrics

- [x] 6.1 `axis_db_pool_get_usage()`; `axis_database_connections{state}`, `axis_database_connections_max`, `axis_database_waiting`, `axis_database_wait_timeouts_total`.
- [x] 6.2 Tests: `/db/pool/usage`, `/web-metrics/render-pool`.

## 7. Records

- [x] 7.1 `deploy/README.md` (the settings and the metrics), `data/axis.conf.example`, `openspec/project.md` (the "Database resilience" list and the known limits of the database).
