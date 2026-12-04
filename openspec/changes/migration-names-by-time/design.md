# Design

## Decided by the owner

On 2026-12-03 the owner agreed to name new migrations by time, with the two rules of the proposal: (a) applied migrations are recorded by name and the missing ones are applied in name order, with the numbered ones kept and sorted first; (b) one order everywhere, enforced by a check that runs on every pull request. The rest of this document is how.

After the review of the built change, also on 2026-12-03: `0102` and `0103` (`notices-outside-axis`) are merged before this change and keep their numbers, and nothing is numbered after them.

## What there is today

- One list of migrations: `data/migrations/*.sql`, compiled into the binary as a GResource. Modules do not register migrations of their own (`AxisModule` has no such field), and plugins have none. So there is one sequence, and this change keeps it one.
- `rules.mk` refuses a file whose name is not `NNNN_name.sql`, a number used twice, and a gap. `axis_db_migration_parse_filename()` applies the same name rule at run time, and `validate_list()` the "from 1 without gaps" rule.
- The record is the table `axis_schema_migration (version integer PRIMARY KEY CHECK (version > 0), name text, checksum text, applied_at timestamptz)`, created by the migrator itself. `verify_history()` refuses a recorded version above the newest the binary has ("written by a newer version of Axis"), a gap, and a name or a checksum that differs.
- The version number is compared in four places: the downgrade refusal above; the readiness check (`axis_db_migrate_check_current()`: the largest recorded version equals the newest compiled one), which `/readyz` and `axisd --check-database` use; the Database page (`max(version)` against the newest, as `%04u`); and the start's log lines ("database schema is up to date at version 0101", "migrated from version 0099 to 0101"). The worker protocol and the plugin interface carry no schema version. A backup holds the table like any other.

## The name

A migration is one of two forms:

- **Numbered:** `NNNN_name.sql`, four digits from `0001` to `0103`. These are the migrations that exist (`0001` to `0101`), and `0102` and `0103`, which two pull requests add that the owner decided are merged before this change. No new migration is numbered.
- **Timed:** `YYYYMMDDHHMMSS_name.sql`, fourteen digits that are a UTC date and time: the year from 2000 to 9999, a month and a day that exist in that year, the hour from 00 to 23, the minute and the second from 00 to 59.

The name part is as today: 1 to 63 lower-case ASCII letters, digits and `_`, starting with a letter. The version of a migration is the number its digits spell: `101` for `0101_plugins.sql`, `20261203162159` for `20261203162159_migration_names_by_time.sql`.

**Why every numbered name sorts first.** A numbered name starts with `0`. A timed name starts with the first digit of its year, which is `2` or more. So as text, the order of the file names, every numbered name comes before every timed name. As numbers, every numbered version is below 1,000 and every timed version is above 20,000,000,000,000. Within a form, the digits have a fixed width, so the text order and the number order agree. The two orders are the same for every pair of valid names, which is why the migrator can sort by the file name (as the build and `ls` do) and compare versions as numbers (as SQL does with `max(version)` and `ORDER BY version`). The migrator checks it anyway: a list whose versions do not rise in the order of the names is refused before the database is touched.

The numbered form could go up to `0999` for that reason alone: a numbered `2000_x.sql` would sort after `20261203162159_y.sql` as text and before it as a number. It stops at `0103`, the last numbered migration, so that a stray numbered name is refused by the build, with or without git. The ceiling has one place, `AXIS_DB_MIGRATION_MAX_NUMBERED` in `src/db/axis-db-migrate.h`, which the build's name rule (`rules.mk`) and the order check read from there.

**The year 10000** does not fit in fourteen digits. It is not a concern.

**Two migrations in the same second.** Each version is used once: the build refuses a second file with the same digits, as it refuses a number used twice today, and so does the migrator. `make new-migration` refuses a time that a file already has, and says to run it again a second later. Two contributors who make a migration in the same second on two branches meet at the merge, through the order list (below), and one renames.

## How "applied" is recorded

The record stays the table `axis_schema_migration`, one row for each applied migration, and the row is written in the migration's own transaction, as today. Its columns do not change in meaning:

- `version`: the number the digits before `_` spell. It stays the primary key, because the build makes it unique.
- `name`: the part after `_`, without `.sql`.
- `checksum`: the SHA-256 of the file's exact bytes, in lower-case hex.

So a row names its migration's file: `version` written as in the file name, `_`, `name`, `.sql`. A migration is applied when a row has its version, and that row must carry its name and its checksum, or the database is refused. Only the column's type changes: a time does not fit in an `integer`, so `version` becomes a `bigint`.

A new table that recorded the whole file name as its key was considered. It would need the old rows copied, a second table to keep in step or to drop, and a way to make an older build refuse the database, which would otherwise find its own table unchanged and start on a schema it does not know. Keeping the table and widening one column needs none of that.

## The carry-over

The first start of a build with this change widens the column, by a migration and not by code in the migrator:

```sql
ALTER TABLE axis_schema_migration ALTER COLUMN version TYPE bigint;
```

That is the whole of `data/migrations/20261203162159_migration_names_by_time.sql`. It is the first timed migration, and it bootstraps itself: the migrator runs a migration and then inserts its row in the same transaction, so when the row with the version 20261203162159 is written, the column is already a `bigint`. A table created by a build that has this change is a `bigint` from the start (the migrator's `CREATE TABLE`), and there the statement changes nothing.

- **No large table is rewritten.** The `ALTER` rewrites `axis_schema_migration` alone, which has one row for each migration, about a hundred, and its primary key. It holds an `ACCESS EXCLUSIVE` lock on that table for a moment. Nothing else is touched.
- **Safe if interrupted.** The statement and the row run in one transaction. A daemon killed, a connection lost or a server stopped in the middle leaves the column an `integer` and every row as it was, and no row for the migration; the next start applies it again. PostgreSQL makes the rewritten table visible only at the commit.
- **Safe with two daemons.** The daemon lock lets one daemon at a time migrate, and the migration advisory lock does the same for any other runner. A second runner that waits for the lock finds the migration recorded, and applies nothing.
- **An older build refuses the database afterwards.** It finds a recorded version that it does not have, 20261203162159, and refuses the database as written by a newer version, with its own words, as for any release with a migration. A widening done in code instead would have left an older build starting on the database, with its schema check reporting the column's type and `/readyz` not ready, which is harder to understand than a refusal.
- **What is kept.** Every row keeps its version, name, checksum and `applied_at`. The conversion from `integer` to `bigint` is exact.
- **Why it can always run first.** On a database recorded up to any numbered migration, the timed migrations come after every numbered one, and this one is the first timed migration on `main`; rule (b) keeps every later one after it. So it runs before any other timed version has to be written. A list of migrations made by hand in a test that has a timed migration and not this one works on a new database (whose column is a `bigint`), and fails on an old one with "integer out of range" in that migration's transaction, which leaves nothing behind.

The migration follows the rules of every migration: it is never edited once released, `data/schema-manifest.txt` is written again with it (the column's type), and it is safe on a live database.

## What the migrator checks

Before it touches the database, as today, `validate_list()` checks the list it was given: every name valid in one of the two forms (the version written back and the name must parse to the same), the SQL present, the no-transaction marker in agreement, and the versions rising strictly in the list's order. "Numbered from 1 without gaps" is gone.

Then, under the lock, `verify_history()` reads the recorded rows in the order of their versions and checks, in this order:

1. **A recorded migration this build does not have.** Refused, naming it as a file name: "the database records migration 20261205090000_made_up_later, which this build of Axis does not have: the database was written by a newer version of Axis, or by a build with a migration that this one lacks. Run that version, or restore a backup taken before it." This is the downgrade refusal, now by name. It also covers a migration that was renamed after it was applied, and then, when the bytes are the same, it says so and gives the statement that moves the record ("When a migration reaches main out of order", below).
2. **A recorded name or checksum that differs** from the migration of the same version. Refused as today.
3. **A migration of this build that is not applied and sorts before one that is.** Applying it now would apply the migrations in another order than a new installation does, which rule (b) forbids. Refused, naming both: "migration 20261204120000_made_up_early is not applied, but 20261205090000_made_up_later, which sorts after it, is: applying it now would apply the migrations in another order than a new installation does. This build breaks the rule that a new migration sorts after every migration already released. Go on with the build you ran before: the build that mends this gives the migration a later time. If you built this one, give the migration a later time (make new-migration) and build again." It replaces the refusal of a gap.

Given 1 and the primary key, 3 means the recorded rows are exactly the first migrations of the list, in its order. The migrator then applies the rest in order, each in its own transaction with its row, as today. Nothing is applied when any check fails.

There is no switch to apply a migration out of order. Rule (b) is meant to make the third refusal impossible on a released build.

### When a migration reaches main out of order

If it happens anyway (a pull request merged with its check red, or a push that skipped the check), `main` has a migration E merged after a migration L that sorts after it. The build with both splits the installations in two groups:

- **Those that applied L with an earlier build** are refused by it (the third refusal), and nothing is applied. They go on with the build they ran before.
- **Those that cross the gap with it**: a new installation, or one that had applied neither. That build applies E, then L, in name order, with no refusal.

The build that mends it renames E to a time after every migration on `main` (E'), with `git mv`, and keeps the file's bytes exactly, the header included, although the header names the old file: the checksum is over the bytes. The first group then applies E' and goes on. The second group is refused by the mending build: its record has E, which that build does not have. A rename alone does not repair it.

The migrator tells this case apart from a database written by a newer build. When every recorded migration that it does not have has the checksum of one of its own that is not recorded, and the record so moved would be exactly its first migrations, the refusal says that the migration was renamed after the database applied it, names both, and gives the statement that moves the record:

```sql
BEGIN; UPDATE axis_schema_migration SET version = 20261204000000, name = 'made_up_early' WHERE version = 20261202000000; COMMIT;
```

The administrator backs up the database, stops every Axis that uses it, runs the statement, and starts the build (`docs/14-back-up-restore-and-repair-the-database.md`, "A migration renamed after it was applied"). It changes the record only: the database already has E's changes. The migrator does not run it itself: it can see that the bytes are the same, not that E' was meant as E, and a hand edit of the record is a person's decision, after a backup. When the bytes were not kept, or a migration of the mending build that the database does not record sorts before E', the refusal is the plain one, and the way out is a backup taken before E.

The second group applied E before L, where a new installation applies L before E'. Moving the record does not change that; it is the cost of the broken rule, and the reason the check runs on every pull request and every push.

## The schema's version

The schema's version is the version of the newest applied migration, written as in its file name: `0101`, `20261203162159`, and `0000` when nothing is applied. `axis_db_migration_format_version()` writes it.

- **The log at start** keeps its words: "database schema is up to date at version 20261203162159", and "database schema migrated from version 0101 to 20261203162159 (1 applied)". The count is new: with times, the two versions no longer say how many migrations ran. The guide quotes the beginnings of these lines, which do not change.
- **The Database page** shows the version so, with "as this version of Axis expects" or "this version of Axis expects" and the newest compiled version, as today.
- **The readiness check** (`/readyz`, `axisd --check-database`) reads the number of recorded rows and the largest version in one statement, and the database is current when both are this build's: its newest version, and how many migrations it has. The count catches a recorded migration that this build does not have and that sorts before its newest, which the largest version alone no longer catches. The migrator at start refuses such a database anyway; the readiness check also notices one written while the daemon runs.
- **`axisd --check-database`** names the version it expects in the same form.
- **The downgrade refusal** is by name, as above. A database written by a newer build is refused by the newer build's migrations, which this build does not have, whatever their numbers.

## Checksums

Nothing changes. The checksum is the SHA-256 of the file's bytes, recorded when the migration is applied, and compared for every applied migration at every start. A timed migration renamed before any installation applied it has no row, so its checksum was never recorded. A migration renamed after it was applied is refused by the first check, not the second, and the checksum is how the first check tells that the bytes are the same.

## One order everywhere: the check of rule (b)

A new installation applies the migrations in name order. An installation that follows `main` applies each migration when the merge that brought it is deployed, so in the order of the merges. The two orders are the same only if every migration that reaches `main` sorts after every migration already there. Since a timed name is the time the file was made, and a pull request can be merged days after another one that was opened later, this does not hold by itself; something must refuse the pull request that would break it.

### What "already on main" is, without the network

`data/migration-order.txt` lists every migration, one file name to a line, in the order it reached `main`. `make new-migration` adds the new name at the end. Its header says to add lines at the end only, and never to change or move one.

The check, `tests/tools/migration-order.py`, run by `make check-migration-order`:

1. Every line is a valid migration file name, and no line is there twice.
2. The lines are the files of `data/migrations`, each once: none left out, none that is not there.
3. The lines are in name order. So the merge order (the list) is the name order (a new installation's).
4. Where git can say what `main` holds: every migration on `main` is in the tree, and every migration of the tree that is not on `main` sorts after the newest on `main`.
5. No migration that is not on `main` is named more than a day after the time now (UTC). Once on `main`, such a name would make every later migration wait for its date (`make new-migration` refuses a clock behind the list), and an applied migration is never renamed. A day leaves room for a clock that is a little ahead.

**Why the list is needed.** Two pull requests that each add a migration change different files in `data/migrations`, and git merges them without a word. GitHub runs a pull request's checks on a merge with `main` as it was then, and does not run them again when `main` moves, unless the branch protection requires branches to be up to date. So a pull request checked green before another one landed could be merged after it, with an earlier time, and no check would have seen the two together. The list makes them meet: both pull requests add a line at the same place, the end of the file, so the second has a conflict there, and GitHub does not merge a pull request with a conflict and runs no checks on it. The person who resolves the conflict keeps `main`'s lines and puts theirs after them; check 3 then refuses their migration if it no longer sorts last, and they rename it with `make new-migration`. The list must never get a `merge=union` attribute, which would join the two lines without a conflict.

**Why check 4.** A conflict resolved the wrong way, with the pull request's line put before `main`'s, gives a list that is sorted and complete, and checks 1 to 3 pass. Only a comparison with `main` sees it. Check 4 also refuses a migration of `main` that a pull request renamed or removed.

- On GitHub, the job "check, all but the tests" (`make check-without-tests`, which the required "make check" waits for) checks out the commit with its parents (`fetch-depth: 2`) and gives the check its first parent (`AXIS_MIGRATION_BASE=HEAD^1`). For a pull request, the commit is the merge of the pull request into `main`, and its first parent is `main` as the merge sees it. For a push to `main`, it is `main` before the push: for a merge or a squash, `main` without the change; for several commits pushed at once, the one before the last. A run started by hand gives no base.
- A base given that git does not have, or that is the checked commit itself, is an error. A comparison with the commit itself cannot fail, and a run that made one would read as if it had checked something.
- On a developer's machine, with no base given, the check uses the merge base of `HEAD` and `origin/main`, when git and that branch are there. That is the `main` the branch started from or last merged. A branch that has not merged a newer `main` is checked against the older one; its pull request is checked against the newer one on GitHub. On `main` itself the merge base is `HEAD`, and the check says that only migrations not committed can differ.
- Without git, or without `origin/main`, or with `AXIS_MIGRATION_BASE=none`, check 4 is not made, and the check says so in one line. Checks 1 to 3 still run.

The check needs Python 3, which `make check` already needs, and git, and no build. It is one of the checks `make check` runs before the test programs (`CHECK_FIRST`), so a pull request that breaks the rule fails within a second. It is not one of `make check-documents`: a change of documents alone touches nothing under `data/`, `src/` or `tests/` (`tests/documents-only.sh`), so it cannot change the migrations or their order.

The build itself does not read the list: `make` works on a tree whose list is not finished, and only the gate refuses it. The build keeps its own name rule, now for the two forms, and refuses a version used twice.

### What the check does not catch

- A pull request merged by a person who ignores the red check, or pushed to `main` by its owner without running `make check`. The run for the push to `main` then fails and names the migration, but the migration is on `main` by then. The migrator refuses the database of every installation that had applied the later migration, with the message above, and nothing is applied out of order; the mending is described under "When a migration reaches main out of order".
- A wrong resolution on a machine where the check has no base, before the pull request reaches GitHub. GitHub's check has one.

## Adding a migration

```sh
make new-migration NAME=series_names
```

writes `data/migrations/<now in UTC>_series_names.sql` with a header to fill in, and adds its name to the end of `data/migration-order.txt`. It refuses a name that breaks the name rule, a time that a file already has, and a time that does not sort after the last line of the list (a clock that is behind). Then the contributor writes the SQL, runs `make schema-manifest`, and commits the three files together.

When a pull request's merge with `main` has a conflict in `data/migration-order.txt`, another migration landed first. Keep `main`'s lines, put this branch's after them, and run `make check-migration-order`. If it says the migration does not sort after the one before it, give it a new time: run `make new-migration` with the same name, move the SQL into the new file, delete the old file and its line, and run `make schema-manifest` again. A renaming is needed only when another migration landed in between.

## Open pull requests with a numbered migration

There are two, both of `notices-outside-axis`: `0102_attention_told.sql` and `0103_plugin_data_written_at.sql`. **Decided by the owner:** both are merged before this change and keep their numbers. They were, and this change was brought up to date with `main` on 2026-12-04: its list holds `0102` and `0103` before `20261203162159_migration_names_by_time.sql`, which sorts after them, and the schema manifest was written again from a database this tree migrated. The ceiling of numbered names is `0103`, so nothing can be numbered after them.

Merged after this change instead, either would be refused: `0102` and `0103` sort before the timed migration, so check 3 refuses the line at the end and check 4 refuses it in name order. Its pull request would rename it with `make new-migration`.

Other changes' documents that say "the next free number" (`anime-names-and-quality`, `add-automation-api`) mean a timed name once this change is merged. They are not edited here.

## What could lose or corrupt the record of applied migrations

- **The widening.** One `ALTER TABLE` in a transaction, with the migration's own row. Interrupted, it leaves the old table whole; completed, every row is converted exactly. It runs once, under both locks.
- **A row for a migration that did not apply, or no row for one that did.** As today, a migration and its row are one transaction, and a no-transaction migration is recorded only after its statement succeeds.
- **A migration applied out of order.** Refused by the migrator before anything is applied, whatever the build.
- **A database written by a newer build.** Refused by name before anything is applied, by this build and by the builds before it (they do not have the newer migrations either).
- **A row rewritten or removed.** The migrator never updates or deletes a row. The widening changes the column's type, not its values.
- **A hand edit of the record.** The documents describe one: the move of a renamed migration's row, which the refusal gives only when the bytes are the same and the moved record would be the build's first migrations, run in one transaction after a backup. Nothing runs it by itself.

## Tests

In `tests/test-db-migrate.c`, each against its own database:

- A new database: every file of `data/migrations` recorded in name order, with its version, name and checksum, and the column a `bigint`.
- A database at `0101` with the old record: the table created as before this change (`integer`), the numbered migrations applied; then the built-in list widens the column, keeps every row as it was, and records the timed migration; the schema check finds nothing different from the manifest.
- A timed migration applied after it, and two timed migrations in one start, with the log line's count.
- An unknown applied migration refused, named, with nothing applied.
- A timed migration that sorts before an applied one refused, naming both, with nothing applied.
- A migration renamed after it was applied, with the same bytes: refused with the statement that moves the record, nothing applied; after the statement, the build goes on. With other bytes, or with a migration of the build that the database does not record before it: the plain refusal, with no statement.
- An interrupted carry-over: the widening waits for a lock that another session holds on the table, its connection is ended, and the column, the rows and the lock are as before; then the widening runs and its row is refused (a trigger), with the same result; the next run carries over and records one more timed migration in the same run.
- The readiness check with an unknown version below the newest.

`tests/test-db-unit.c` for the two forms of name (none numbered after `0103`) and the version's text, `tests/fuzz/fuzz-migration-name.c` for the parser, `tests/test-daemon.c` for the newest version a daemon records and for a newer database not ready, and the self-test of `tests/tools/migration-order.py` for the check of rule (b) (a base that is `HEAD` or that git does not have, a name in the future, the ceiling) and `make new-migration`.

## Ways not taken

- **The list as the order the migrator applies.** The migrator could apply the migrations in the list's order and never compare names. Rule (a) asks for name order, and a list compiled into the binary would be one more thing to keep right.
- **A check against `main` only, without the list.** It needs git and the network, or a base that GitHub does not check again when `main` moves (see "Why the list is needed").
- **A file that holds only the newest name.** Two pull requests conflict there too, but the resolution "keep the larger name" passes a check that compares the file with the newest file, and that is the wrong resolution.
- **A migrator that moves the record of a renamed migration itself.** It could, when the bytes are the same, from a list of renames in the build. A hand step after a backup, which the refusal spells out, is enough for a mistake that the check exists to prevent, and keeps the code that runs at every start smaller.

## Decided with the owner on 2026-12-04: each as recommended

1. **Going back across this change needs the backup.** After the first start of a build with this change, the release before it refuses the database, though the only change to the schema is the type of one bookkeeping column. Widening the column in code instead would let the older release start, but not be ready (its schema check reports the type), which is a worse way to fail. **Recommendation: accept it**, as for any release with a migration; `deploy/README.md` says so under Upgrading.
2. **A switch to apply a migration out of order.** An administrator whose installation applied a migration that a later build placed before another could want to go on without waiting for a fixed build. **Recommendation: no switch.** Rule (b) and its check exist so that this never reaches a release. When it does, the installations that were refused need nothing but the mending build, and those that applied the migration under its old name need a one-row move of the record, which the refusal spells out. A switch would only move installations from the first group to the second.
