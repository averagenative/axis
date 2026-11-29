# Tasks

## 1. The schema check

- [x] 1.1 `src/db/axis-db-schema.c`: one read-only statement that reads every fact of the session's schema (tables, columns, constraints, indexes, triggers, functions, views, enumerated types, sequences, extensions), with a lock timeout of 2 s and a statement timeout of 30 s; the comparison by kind and name; one warning for each difference, one info line for each note, a summary line.
- [x] 1.2 `data/schema-manifest.txt`, compiled in as a GResource (`Makefile`, `rules.mk`); `make schema-manifest` writes it from the migrations through `tests/test-db-schema.c`.
- [x] 1.3 The facts read the same on PostgreSQL 15, 16, 17 and 18: the manifest written on each is the same file (design.md).
- [x] 1.4 The daemon checks after the migrations; `/readyz` answers `not ready: schema check` while a strict check found a difference (`AxisWebHealthHooks.blocked`); `/livez` and `/healthz` unchanged.
- [x] 1.5 `[database] schema_check` and `AXIS_DATABASE_SCHEMA_CHECK` (`strict` or `warn`), in `axis_config_describe()` and `data/axis.conf.example`.
- [x] 1.6 The page **Database schema** (`/admin/schema`) and the notice `database.schema` under **Needs attention**.
- [x] 1.7 Tests: `/db/schema/manifest`, `/db/schema/clean`, `/db/schema/drift/*` (fourteen kinds and `/db/schema/drift/invalid-index`), `/db/schema/foreign-objects`, `/db/schema/foreign-objects-that-interfere`, `/db/schema/warn`, `/db/schema/locked`, `/db/schema/compare`, `/daemon/database/schema-check`, `/web-health/probe-words`, `/web-settings/schema/page`, `/config/database/schema-check`.

## 2. Indexes for foreign keys

- [x] 2.1 Every foreign key without a serving index found by a catalog query; each indexed or exempted with its reason (design.md).
- [x] 2.2 `data/migrations/0088_foreign_key_indexes.sql`: sixteen indexes, plain `CREATE INDEX` in the migration's transaction.
- [x] 2.3 Tests: `/db/schema/foreign-keys-indexed` (the list of exemptions lives in it, a reason for each), `/db/schema/foreign-keys-unindexed-caught`; `/db/scale/key-indexes` (each index's build time and size on the generated database, and the look-up of a deleted parent row before and after).

## 3. Retention for searches

- [x] 3.1 What search history is, what grows, what the pages read of it (design.md).
- [x] 3.2 `history.keep_searches` on the **History settings** card: a week by default, a day to a year, or 0.
- [x] 3.3 The prune of each module's follow-up reads it, keeps a search an open grab names and (`search_kept_sql`, TV) an episode's latest automatic search that grabbed nothing, and logs one line when anything went.
- [x] 3.4 Tests: `/movies/prune-keeps-open-grabs`, `/movies/prune-follows-the-setting`, `/tv/prune-keeps-episode-latest`; `/movies/prune`, `/movies/prune-paced` and `/movies/prune-failed-is-tried-again` unchanged.

## 4. Records

- [x] 4.1 `deploy/README.md`: the variable, the probe's word, "The schema check", migration 0088 under "Upgrading".
- [x] 4.2 `docs/14-back-up-restore-and-repair-the-database.md`: the row for "not ready: schema check", "Choose how long Axis keeps searches".
- [x] 4.3 `openspec/project.md`: points 3 and 4 of "Database resilience" built; the known limits of the database corrected.
