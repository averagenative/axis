## MODIFIED Requirements

### Requirement: Ordered, atomic migrations
The migration runner SHALL apply pending migrations in the order of their file names, each atomically together with its bookkeeping record. A migration's file name SHALL be numbered, `NNNN_name.sql` with four digits from 0001 to 0103, the last numbered migration, or timed, `YYYYMMDDHHMMSS_name.sql` with fourteen digits that are a UTC date and time from the year 2000 to 9999. Its version SHALL be the number its digits spell. Every numbered name SHALL sort before every timed name, no new migration SHALL be numbered, and each version SHALL be used once. The record of a migration SHALL be its version, name and checksum.

#### Scenario: Empty database is brought up to date
- **WHEN** the runner runs against an empty database
- **THEN** every compiled-in migration is applied in the order of the file names and recorded with its version, name and checksum

#### Scenario: Running again changes nothing
- **WHEN** the runner runs against an up-to-date database
- **THEN** no migration is applied and it reports success

#### Scenario: Failing migration leaves no trace
- **WHEN** a migration fails part-way through
- **THEN** none of its statements take effect, it is not recorded, earlier migrations remain applied, and the runner reports an error naming the migration

#### Scenario: Timed migrations after the numbered ones
- **WHEN** a database records every numbered migration and the binary has two timed migrations besides
- **THEN** one run applies both in the order of their names, and the log says the version it migrated from, the version it migrated to and that two were applied

#### Scenario: A list out of order
- **WHEN** the runner is given migrations whose versions do not rise in the order of their names, a version used twice, or a name of neither form
- **THEN** it applies nothing, touches no table, and reports the entry at fault

### Requirement: Schema history is verified
The migration runner SHALL refuse to proceed, applying nothing, when the database's recorded history is inconsistent with the migrations compiled into the binary: a recorded migration that the binary does not contain, a recorded name or checksum that differs from the compiled-in migration of the same version, or a compiled-in migration that is not applied and sorts before one that is. Each refusal SHALL name the migrations as file names and say what to do. When every recorded migration that the binary does not contain has the checksum of a compiled-in migration that is not recorded, and moving those records to the compiled-in versions and names would leave exactly the binary's first migrations recorded, the refusal SHALL say that the migration was renamed after the database applied it and give the statement that moves its record; the runner SHALL NOT move it itself.

#### Scenario: Applied migration was edited
- **WHEN** a recorded migration's checksum differs from the compiled-in migration of the same version
- **THEN** the runner applies nothing and reports an error naming that migration

#### Scenario: Database is newer than the binary
- **WHEN** the database records a migration, numbered or timed, that the binary does not contain
- **THEN** the runner applies nothing and reports, naming that migration, that the database was written by a newer version and that the newer version or a backup is needed

#### Scenario: A migration renamed after it was applied
- **WHEN** the database records a migration that the binary has, with the same bytes, under a later time, and the binary has no other migration that is not recorded before that one
- **THEN** the runner applies nothing, and reports both names, that the migration was renamed after the database applied it, and the statement that moves its record; after that statement, the runner applies the rest

#### Scenario: A renamed migration with other bytes
- **WHEN** the database records a migration that the binary does not contain, and no compiled-in migration that is not recorded has its checksum
- **THEN** the runner refuses as for a database written by a newer version, and gives no statement

#### Scenario: A migration that sorts before an applied one
- **WHEN** a compiled-in migration is not applied and sorts before a migration that is
- **THEN** the runner applies nothing and reports both migrations, that applying it would apply the migrations in another order than a new installation does, that the build run before can go on, and that the migration needs a later time

## ADDED Requirements

### Requirement: The record takes timed versions
The record of applied migrations SHALL hold a timed version. The first timed migration SHALL carry over a record written by a build from before timed names, in its own transaction together with its own record: every recorded migration SHALL keep its version, name, checksum and time. A record that a new installation creates SHALL hold timed versions from the start. After the carry-over, a build from before timed names SHALL refuse the database as written by a newer version.

#### Scenario: A database at 0101
- **WHEN** the runner runs against a database whose record a build from before timed names wrote, with every migration up to 0101 applied
- **THEN** every recorded row is kept as it was, the first timed migration is applied and recorded, and the database's schema is the one a new installation has

#### Scenario: The carry-over is interrupted
- **WHEN** the carry-over's connection is lost before it commits
- **THEN** the record and its rows are as they were before, the timed migration is not recorded, and the next run carries the record over

### Requirement: The schema's version
The schema's version SHALL be the version of the newest applied migration, written as in its file name (`0101`, `20261203162159`), and `0000` when none is applied. The log at start, the Database page and the database check SHALL show it in that form. The database SHALL count as at the expected schema version only when it records as many migrations as the binary has and its newest recorded version is the binary's newest.

#### Scenario: The log at start
- **WHEN** the runner applies migrations from a database at `0101` to the newest, a timed one
- **THEN** the log says "database schema migrated from version 0101 to" the newest's digits and how many were applied

#### Scenario: An unknown migration below the newest
- **WHEN** the database records every compiled-in migration and one more whose version sorts before the newest
- **THEN** the database is not at the expected schema version, and the readiness check says so

### Requirement: One order of migrations for every installation
A new installation applies the migrations in the order of their names, and an installation that is upgraded applies them in the order they reached `main`; the project SHALL keep the two orders the same. `data/migration-order.txt` SHALL list every migration in the order it reached `main`, and a change SHALL add its migrations at the end. `make check-migration-order`, run by `make check` before the test programs and needing no network and no build, SHALL fail, naming the line or the file, when the list leaves out a migration of `data/migrations`, names a file that is not there or names one twice, or is not in name order; and, where git can say what `main` holds, when a migration on `main` is not in the tree or a migration of the tree that is not on `main` does not sort after every migration on `main`; and when a migration that is not on `main` is named more than a day after the current UTC time. On GitHub, the check of a pull request and of a push to `main` SHALL compare with the commit's first parent, which is `main` before the change. A base given to the check that git does not have, or that is the checked commit itself, SHALL fail the check. Without a base (no git, or no `origin/main`), the check SHALL say in one line that it did not compare with `main`. `make new-migration NAME=...` SHALL write a migration named by the current UTC time and add it to the end of the list.

#### Scenario: Another migration landed first
- **WHEN** a pull request adds a timed migration, and another one with a later time reached `main` after the pull request was opened
- **THEN** git reports a conflict in `data/migration-order.txt`, and once it is resolved by putting the pull request's line after `main`'s, `make check-migration-order` fails and names the migration that does not sort after the line before it

#### Scenario: A conflict resolved the wrong way
- **WHEN** the conflict is resolved by putting the pull request's line before `main`'s, and the check has `main` to compare with
- **THEN** `make check-migration-order` fails and names the migration of the tree that does not sort after the newest migration on `main`

#### Scenario: A numbered migration after a timed one
- **WHEN** a change adds a numbered migration to a tree that holds a timed migration
- **THEN** the build and `make check-migration-order` refuse its name when its number is after 0103; otherwise `make check-migration-order` fails because the list is not in name order when its line is at the end, or, when its line is in name order, because it does not sort after the newest migration on `main`, where the check has `main` to compare with

#### Scenario: A push to main out of order
- **WHEN** a push to `main` brings a migration that does not sort after every migration on `main` before the push
- **THEN** the run of the checks for that push fails and names the migration

#### Scenario: A base that cannot show anything
- **WHEN** the check is given, as `main`, the commit it checks, or a commit that git does not have
- **THEN** it fails and says so, instead of passing

#### Scenario: A migration named in the future
- **WHEN** a migration that is not on `main` is named more than a day after the current UTC time
- **THEN** `make check-migration-order` fails and names it

#### Scenario: A migration left out of the list
- **WHEN** a file of `data/migrations` is not in `data/migration-order.txt`, or a line names a file that is not there
- **THEN** `make check-migration-order` fails and names it

#### Scenario: A new migration
- **WHEN** a contributor runs `make new-migration NAME=made_up_names`
- **THEN** `data/migrations/` gets one file named by the current UTC time and `made_up_names`, and its name is the last line of `data/migration-order.txt`; and when that time is already a file's, or does not sort after the last line, nothing is written and the reason is given
