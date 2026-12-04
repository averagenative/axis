# Tasks: migrations named by time

One slice. The code that touches every installation's database at start is the migrator, so where it can be done, each new behaviour's test is seen to fail with the behaviour undone before it is committed.

## 1. Names and the list

- [x] 1.1 `src/db/axis-db-migrate.h` and `src/db/axis-db-migrate-parse.c`: `AxisDbMigration.version` a `gint64`; `axis_db_migration_parse_filename()` takes the numbered form (`0001` to `0103`) and the timed form (a valid UTC date and time, year 2000 to 9999); `AXIS_DB_MIGRATION_MAX_NUMBERED`; `axis_db_migration_format_version()` (`0000`, `0101`, `20261203162159`).
- [x] 1.2 `rules.mk`: the build's name rule for the two forms, each version once, no rule about gaps.
- [x] 1.3 `tests/tools/migration-order.py`: the check (design.md, checks 1 to 4, the base from `AXIS_MIGRATION_BASE` or the merge base with `origin/main`), `new NAME`, and `--self-test`.
- [x] 1.4 `Makefile`: `check-migration-order` (the self-test and the check) as a prerequisite of `check`; `new-migration NAME=...`.
- [x] 1.5 `data/migration-order.txt`: its header, and every migration of `data/migrations` in order.
- [x] 1.6 `.github/workflows/checks.yml`: the job that runs `make check-without-tests` checks out with `fetch-depth: 2` and runs it with `AXIS_MIGRATION_BASE=HEAD^1` for a pull request and a push to `main` (moved there from the single check job when `checks-in-shards` was merged); `check-migration-order` is in `CHECK_FIRST`.

## 2. The migrator

- [x] 2.1 `validate_list()`: names of either form, versions that rise strictly; no "without gaps".
- [x] 2.2 `verify_history()`: an unknown recorded migration refused by name; a name or checksum that differs; a migration not applied that sorts before an applied one refused, naming both.
- [x] 2.3 The table created with a `bigint` version; the rows written with 64-bit versions.
- [x] 2.4 The log lines: the versions in their file-name form, and how many were applied.
- [x] 2.5 `axis_db_migrate_latest_version()` a `gint64`; `axis_db_migrate_check_current()` compares the count and the newest version.
- [x] 2.6 `data/migrations/20261203162159_migration_names_by_time.sql`: the widening; `data/schema-manifest.txt` written again.
- [x] 2.7 `src/web/axis-web-database.c` and `src/check/axis-database-check.c`: the version in its file-name form.

## 3. Tests

- [x] 3.1 `/db/migrate/builtin-from-empty`: every file in name order with its parsed version; the column a `bigint` (scenario "Empty database is brought up to date").
- [x] 3.2 `/db/migrate/carry-over`: the old `integer` record at `0101`, then the built-in list: rows kept, the widening recorded, the schema check without a difference (scenario "A database at 0101").
- [x] 3.3 `/db/migrate/timed-after-numbered`: two timed migrations in one run after numbered ones, and one more in a later run, with the log line (scenario "Timed migrations after the numbered ones", "The log at start").
- [x] 3.4 `/db/migrate/newer-database`: an unknown timed migration recorded, refused by name, nothing applied (scenario "Database is newer than the binary").
- [x] 3.5 `/db/migrate/out-of-order`: a timed migration that sorts before an applied one refused, both named, nothing applied (scenario "A migration that sorts before an applied one"); replaces `/db/migrate/history-gap`.
- [x] 3.6 `/db/migrate/carry-over-interrupted`: the widening waits for another session's lock, its connection is ended, the record is as before; the widening runs and its row is refused, the record is as before; the next run carries over and records one more timed migration (scenario "The carry-over is interrupted").
- [x] 3.7 `/db/migrate/invalid-lists`: out of order, a version twice, names of neither form (scenario "A list out of order").
- [x] 3.8 `/db/migrate/check-current`: an unknown version below the newest is not current (scenario "An unknown migration below the newest").
- [x] 3.9 `tests/test-db-unit.c`: both forms, the bounds, invalid dates and times, the version's text.
- [x] 3.10 `tests/fuzz/fuzz-migration-name.c`: a name that parses writes back as itself.
- [x] 3.11 `tests/test-daemon.c`: the newest version a daemon records, and a newer database not ready, with timed versions.
- [x] 3.12 The tests that build a list of the first migrations, for the 64-bit version: `test-import-folder.c`, `test-conversion.c`, `test-compat-jellyfin-db.c`, `test-profile-db.c`, `test-meta-sources.c`.
- [x] 3.13 The self-test of `tests/tools/migration-order.py`: a list in order passes; a missing line, an extra line, a line twice, a list out of order, a numbered name after a timed one, a wrong resolution against a base, a migration of the base removed, each fail; `new` refuses a bad name, a time taken and a clock behind (scenarios of "One order of migrations for every installation").
- [x] 3.14 Each new refusal seen to fail its test once with the refusal undone: the unknown migration, the order, the count of the readiness check, the rising versions, the widening, the bigint table, the applied count in the log, the widening and its row in one transaction (3.6, with the row written after the commit), and checks 2, 3 and 4 of `migration-order.py`.

## 4. Documentation

- [x] 4.1 `README.md`, Contributing: how to add a migration, and what to do on a conflict in the list.
- [x] 4.2 `openspec/project.md`: the migration rules, the source layout, and the known limits (what the check does not catch; a developer's database with a renamed migration).
- [x] 4.3 `deploy/README.md`, Upgrading: migrations named by time, and the first one.
- [x] 4.4 `docs/14-back-up-restore-and-repair-the-database.md`: what the schema version looks like.

## 5. After the review (2026-12-03)

- [x] 5.1 M1: a migration renamed after it was applied, with the same bytes: the refusal says so and gives the statement that moves the record, when the moved record would be the build's first migrations (`renamed_hint()`); `/db/migrate/renamed-after-applied`, with other bytes and with a migration between them; the out-of-order refusal says to go on with the build run before; design.md ("When a migration reaches main out of order"), the spec, `project.md` and `docs/14` ("A migration renamed after it was applied") say what a rename repairs and what it does not.
- [x] 5.2 M2: `.github/workflows/checks.yml` compares a push to `main` with `HEAD^1` too; `migration-order.py` fails on a base given that is `HEAD` or that git does not have, and says when the merge base is `HEAD`; self-test cases.
- [x] 5.3 L1: the ceiling of numbered names is `0103`, in `AXIS_DB_MIGRATION_MAX_NUMBERED` only, which `Makefile` (for `rules.mk`) and `migration-order.py` read; `axis_db_migration_format_version()` writes four digits below 10000; `tests/test-db-unit.c`, the self-test and the fuzz corpus.
- [x] 5.4 L2: check 5, a migration not on `main` named more than a day after now; self-test cases.
- [x] 5.5 L3: the header of `checks.yml` says that it runs on pull requests.
- [x] 5.6 L4: the spec's scenario of a numbered migration after a timed one, with its line in name order.
- [x] 5.7 L5: `/db/migrate/carry-over-interrupted` allows only the wait for the ended session's migration lock.
- [x] 5.8 Each fix's test seen to fail with the fix undone: the hint (and its guard against a migration between), the ceiling (`test-db-unit`, self-test), a base that is `HEAD` (self-test), the future (self-test).

## 6. Not done here

- [x] 6.1 The open pull requests with a numbered migration (`0102_attention_told.sql`, `0103_plugin_data_written_at.sql`) are merged first (decided); this change then adds their lines to `data/migration-order.txt` before the timed one and writes the schema manifest again (design.md, "Open pull requests with a numbered migration"). Done 2026-12-04 by merging `main`.
- [ ] 6.2 The four gates, on the final code, by whoever merges it.
