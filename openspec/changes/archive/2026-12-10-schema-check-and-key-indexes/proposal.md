# Database resilience 3 and 4: a schema check at start, indexes for foreign keys, retention for searches

## Why

The start-up and readiness checks read only the migration table. A table, an index or a trigger dropped or changed outside Axis (by hand, by a restore that went wrong, by another tool) went unnoticed until a page or a job failed, or until a delete took minutes, or, for a dropped trigger or constraint, never.

Bulk deletes (the folders of a volume, a title merged into another) cascade through foreign keys that no index leads, so that each parent row deleted reads the whole referencing table once. Nothing stopped a new migration from adding another such key.

The searches of movies and series, each with every release it considered, were pruned once an hour by a rule fixed in the code: a week, and the five latest of each title. Nobody could change that time, the prune said nothing in the log, it deleted the search that an open grab was downloading from, and for a series it kept five searches in all, so that most episodes of a series lost the search that their state on the pages is read from.

These are points 3 and 4 of "Database resilience" in `openspec/project.md`.

## What changes

- **The schema check.** After the migrations, the daemon reads its catalog in one read-only statement and compares it with `data/schema-manifest.txt`, which is generated from the migrations by the same statement (`make schema-manifest`) and compiled into the binary. Each object of Axis's that is missing or differs is one warning that says what is missing or how it differs; a summary line counts them. While there is one, `/readyz` answers `503` with `{"status":"not ready: schema check"}`; `/livez` and `/healthz` are unchanged, and the daemon serves and runs its jobs. The page **Database schema** (`/admin/schema`) and a notice under **Needs attention** say what was found. `[database] schema_check = warn` (`AXIS_DATABASE_SCHEMA_CHECK=warn`) logs and shows the differences and reports ready all the same; the default is `strict`. An administrator's own tables, views, functions, plain indexes, and columns that allow `NULL` or have a default are noted at info level and left alone; a unique index, a constraint, a trigger, or a `NOT NULL` column without a default added to a table of Axis's is a difference.
- **The manifest's test.** `/db/schema/manifest` fails when the file in the tree is not what the migrations make.
- **Indexes for foreign keys.** `0088_foreign_key_indexes.sql` adds sixteen indexes, for the keys a volume's removal, a folder's removal, a title merge, and the removal of a download client or a quality profile follow. `/db/schema/foreign-keys-indexed` fails on a foreign key that no index serves unless it is on the test's list of exemptions, each with its reason (seventeen today).
- **Retention for searches.** A new setting on the **History settings** card, `history.keep_searches` ("Keep the searches of movies and series, with every release they considered, for"), a week by default, from a day to a year or 0 for forever. The hourly prune of each module's follow-up reads it, keeps (besides the five latest automatic and five latest manual searches of each title, as before) a search that an open grab names and an episode's latest automatic search that grabbed nothing, and logs one line when it deleted anything.

## Impact

- Capabilities: `database` (the schema check, the indexes of foreign keys), `deployment` (readiness and the schema check), `history-retention` (the searches' keeping time).
- Code: `src/db/axis-db-schema.c` (new), `src/web/axis-web-schema.c` (new), `src/web/axis-web-health.c`, `src/axisd/main.c`, `src/core/axis-config.c`, `src/acquire/axis-acquire-follow.c`, `src/acquire/axis-acquire.h`, `src/jobs/axis-history.c`, `src/modules/tv/axis-tv-search.c`, `src/modules/movies/axis-movies-search.c`, `Makefile`, `rules.mk`.
- Data: `data/schema-manifest.txt` (generated), `data/migrations/0088_foreign_key_indexes.sql`.
- Tests: `tests/test-db-schema.c` (new), `tests/test-daemon.c`, `tests/test-web-health.c`, `tests/test-web-settings.c`, `tests/test-config.c`, `tests/test-movies.c`, `tests/test-tv.c`, `tests/test-db-scale.c` (`/db/scale/key-indexes`).
- Behaviour that differs: a database changed outside Axis makes `/readyz` answer not ready until it is mended and Axis restarted, or the check is set to warn. An open grab's search and an episode's latest search that grabbed nothing are no longer pruned. The prune logs a line when it deleted searches.
- Upgrade: migration 0088 builds its indexes in the migration's transaction, before Axis starts anything that writes. A migration added later needs `make schema-manifest`, committed with it.
