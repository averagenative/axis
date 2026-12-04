# Migrations named by time

## Why

A migration is `data/migrations/NNNN_name.sql`, and the numbers must run from 0001 without a gap: the build refuses a gap, and so does the migrator (`src/db/axis-db-migrate.c`, "migrations must be numbered from 1 without gaps"). Two branches developed side by side that each add a migration both take the next free number. The second to merge must renumber its file and write the schema manifest again, and a branch that wants to start from the other's number cannot even be built until the other is merged. On 2026-12-03 one branch held `0102` (`notices-outside-axis`), and another could not be built with `0103` because of the gap.

A contributor proposed timestamps, and the owner agreed, with two rules:

- (a) The migrator records which migrations were applied by name, and applies those that are missing in name order. The numbered migrations that exist keep their names and their place, and every numbered name sorts before every timed name.
- (b) One order everywhere. A new installation applies the migrations in name order, and an upgraded one applies them in the order they were merged. The two must never differ, so a check in `make check` (and so on GitHub for every pull request) refuses a tree in which a migration added after the numbered ones does not sort after every migration already on `main`.

## What changes

- **A new migration is named by the UTC time it was made:** `YYYYMMDDHHMMSS_name.sql`, such as `20261203162159_migration_names_by_time.sql`. The numbered migrations `0001` to `0101` keep their names, and so do `0102` and `0103`, which are merged first; no migration is numbered after them, and the build refuses a numbered name after `0103`. A numbered name starts with `0` and a timed name with the year, so every numbered name sorts before every timed name, as text and as a number. Each number and each time is used once.
- **`make new-migration NAME=...`** writes the file with the current time and adds its name to the end of a new file, `data/migration-order.txt`.
- **`data/migration-order.txt`** lists every migration in the order it reached `main`. A pull request adds its migrations at the end. Two pull requests that both add one change the same place in the file, so git stops the second with a conflict, and the person who resolves it sees that another migration landed first.
- **`make check-migration-order`**, part of `make check`, refuses a list that leaves out a file or names one that is not there, a list that is not in name order, and a new migration named more than a day in the future. Where git can say what is on `main` (on GitHub, `main` before the pull request or the push; on a developer's machine, the merge base with `origin/main`), it also refuses a migration of the tree that does not sort after every migration on `main`, and a migration of `main` that the tree no longer has.
- **The migrator** sorts the migrations by name and checks that what the database records is the first of them, by number (the part before `_`), name and checksum. It applies the rest in order, as today. It refuses a database that records a migration this build does not have, now naming it, and a database in which a migration of this build that is not applied sorts before one that is. Each message says what to do. When the migration it does not have is one of its own under an earlier name, with the same bytes (a migration that reached `main` out of order and was renamed), the message says so and gives the one-row statement that moves the record.
- **The record carries over by a migration.** `axis_schema_migration.version` holds the part of the file name before `_`, and a time does not fit in an `integer`. The first timed migration, `20261203162159_migration_names_by_time.sql`, makes the column a `bigint`, and its own row is written after that in the same transaction. A table that a new installation creates is a `bigint` from the start.
- **The schema's version** is the number or the time of the newest applied migration, written as in its file name (`0101`, `20261203162159`). The start's log lines, the Database page and `axisd --check-database` show it so. The readiness check also compares how many migrations the database records with how many this build has.

## Left out

- Renaming the numbered migrations to times. They keep their names, as rule (a) says.
- A way to apply a migration that sorts before an applied one. The migrator refuses it. The fix is a build in which it is renamed with its bytes kept, and, for an installation that applied it under its old name, a one-row move of the record by hand, which the refusal spells out.
- Migrations of a module or a plugin of their own. There is one list today, in `data/migrations`, and it stays one.

## Impact

- Capabilities: `database` (the order, the names, the refusals, the version).
- Code: `src/db/axis-db-migrate.c` and `.h`, `src/db/axis-db-migrate-parse.c` (the two forms, a 64-bit version, `axis_db_migration_format_version()`), `src/web/axis-web-database.c`, `src/check/axis-database-check.c`, `rules.mk` (the build's name rule), `Makefile` (`new-migration`, `check-migration-order`, `check`), a new `tests/tools/migration-order.py`, a new `data/migration-order.txt`, the migration `data/migrations/20261203162159_migration_names_by_time.sql`, `data/schema-manifest.txt` written again, and `.github/workflows/checks.yml` (the base of a pull request).
- Tests: `tests/test-db-migrate.c`, `tests/test-db-unit.c`, `tests/fuzz/fuzz-migration-name.c`, `tests/test-daemon.c`, and the tests that build a list of the first migrations (`test-import-folder.c`, `test-conversion.c`, `test-compat-jellyfin-db.c`, `test-profile-db.c`, `test-meta-sources.c`) for the 64-bit version.
- Documentation: `README.md` (Contributing: how to add a migration), `openspec/project.md` (the migration rules, the source layout, the known limits), `deploy/README.md` (Upgrading), `docs/14-back-up-restore-and-repair-the-database.md` (what the schema version looks like).
- Behavior that differs: an older build of Axis refuses a database that this one migrated, as for any release with a migration; going back means restoring the backup taken before the upgrade. A developer's database that applied a migration which was renamed before it was merged is refused, and is made again.
- Open pull requests with a numbered migration: one merged before this change keeps its number, and this change lists it before its own. One merged after this change takes a time with `make new-migration`, because `make check-migration-order` refuses a numbered name after a timed one.
