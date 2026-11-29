# Design

## 1. The schema check

### What "what the migrations make" is

Three ways were weighed:

- **A second description of the schema**, written by hand in C or SQL. It would drift from the migrations the first time someone forgot to edit it, and then the check would cry wolf, or worse, agree with a mistake.
- **Applying the migrations to a scratch schema at every start** and comparing the two catalogs. No file to keep, but every start creates and drops a second copy of 2,900 objects, needs the rights to create a schema, and cannot run on a database the daemon may only read.
- **A manifest generated from the migrations**, committed, compiled into the binary, and held current by a test. Chosen. `make schema-manifest` starts a throwaway PostgreSQL, migrates an empty database with the migrations compiled in, and writes what `axis_db_schema_read()` reads of it to `data/schema-manifest.txt`. The check at start runs that same function on the live database. `/db/schema/manifest` reads a freshly migrated database the same way and fails, naming each difference and `make schema-manifest`, when the file in the tree is not exactly that text. So the migrations stay the one source of the schema: the manifest is their reading, and it cannot be edited by hand without the test failing.

A migration added (or renumbered by a merge) needs `make schema-manifest` run and the file committed with it. The manifest names no migration and no version, so renumbering a migration changes it only when the schema changes.

### The facts

One line a fact, `KIND NAME FIELD=VALUE ...`, tab-separated, sorted with the C collation (2,944 facts today):

| Kind | Name | Fields |
| --- | --- | --- |
| table | `movie` | none |
| column | `movie.title_id` | `type` (`format_type()`), `null`, `default`, `identity`, `generated`, `collation` when it is not the type's |
| constraint | `movie.movie_pkey` | `type`; for keys, `columns` and `nulls` (distinct or not); for foreign keys, `columns`, `references` (table and columns), `on update`, `on delete`, `match`; for checks, `definition` (`pg_get_constraintdef()`); `deferrable`, `valid` |
| index | `movie_search.movie_search_movie` | `unique`, `definition` (`pg_get_indexdef()` from `USING` on), `valid` (valid and ready) |
| trigger | `quality_profile.quality_profile_guarded` | `timing`, `events`, `columns`, `level`, `function`, `arguments`, `when`, `enabled` |
| function | `library_dir_of(path text)` | `returns`, `language`, `volatility`, `strict`, `security`, `body` (SHA-256 of `prosrc`) |
| view | `library_episode_file` | `columns` (names and types), `uses` (the table columns its rule depends on) |
| type | `job_state` | `labels`, in order |
| sequence | `movie.id` (the column it numbers) | `type`, `increment`, `minimum`, `maximum`, `cycle` |
| extension | `pg_trgm` | none (the version is the server's) |

Only `current_schema()` is read (the schema Axis's unqualified names resolve to), and nothing that belongs to an extension (`pg_depend` with `deptype = 'e'`: `pg_trgm`'s 37 functions are not Axis's). Constraints that back an index are facts once, as constraints; their index is not listed again. PostgreSQL 18 keeps NOT NULL constraints in `pg_constraint` (`contype = 'n'`); they are left out, the column's `null` says the same.

### The same on every supported major version

PostgreSQL 15 or later is supported; the gates run 17. Normalized facts were chosen over deparsed DDL wherever the catalog has the fact itself: keys, actions and triggers come from catalog columns and bits (`confdeltype`, `tgtype`), types from `format_type()`, the index from `USING` on (`pg_get_indexdef()` always writes the table with its schema), the function from a hash of its source. Deparsed text remains for check constraints, index conditions, defaults and a trigger's `WHEN`, with each run of white space made one space, because `pg_get_constraintdef()` breaks long expressions over lines.

The one fact that read differently was a view's definition: PostgreSQL 15 qualifies every column with its table's alias, 16 and later do not. Views are therefore compared by their columns and by the columns their rule depends on (`pg_depend` of the view's `pg_rewrite` row), which catches a view made to read other columns or tables, and not a changed constant in its condition.

Checked: `make schema-manifest` was run against `postgres:15-alpine` (15.20), `16-alpine` (16.16), `17-alpine` (17.10) and `18-alpine` (18.7) with every migration up to 0088 applied; the four files were the same, byte for byte.

### Comparing

By kind and name. A fact of the manifest the catalog lacks is missing; one whose fields differ is different, and each field that differs is named with both values ("its type is "integer" where the migrations make "bigint""); a function's body is said to differ without its hashes. A fact the catalog has beyond the manifest is extra:

| Extra | Judged |
| --- | --- |
| a table, view, function, type, sequence or extension | a note (info): left alone |
| an index on a table of Axis's | a note when it is not unique; a difference when it is (it can refuse Axis's rows) |
| a column on a table of Axis's | a note when it allows NULL, or has a default, identity or generation; a difference when it is NOT NULL without one (Axis's inserts fail) |
| a constraint or a trigger on a table of Axis's | a difference: it can refuse or change what Axis writes |
| anything on a table Axis does not make | not said apart from that table |

What is on a missing table is said with it ("the table attention_dismissal is missing, and with it its 6 columns, 2 constraints"), so that one dropped table is one line.

### What a difference does

One warning a difference and one summary warning, in the start thread, after the migrations and before the built-in profiles are brought up to date. The start goes on: the check never stops the daemon. In `strict` mode (the default) `/readyz` answers `503` and `{"status":"not ready: schema check"}` from then on, known without asking the database (a new `blocked` hook of `AxisWebHealthHooks`, beside the lock's `held`). `/livez` and `/healthz` are unchanged: `/livez` is the liveness and startup probe of the Kubernetes example, and `/healthz` is what `axisd --healthcheck`, the Compose and the Quadlet checks ask; they still say alive and the database answers, so no orchestrator restarts the daemon in a loop for something a restart does not fix.

The daemon still serves and runs its jobs. Keeping the job queue stopped was considered: a schema that differs can make some statements fail, but most differences (a missing index, an extra unique index of the administrator's) leave Axis working, and a stopped queue would hide the problem behind a different one. Under Kubernetes, not ready means the Service sends no traffic, which is the signal; under Compose, where readiness gates nothing, the log, the notice and the page are.

An administrator who logs in sees the notice `database.schema` ("The database differs from what Axis's migrations make in 1 place, so Axis reports itself not ready to a container platform"), "Not working" in strict mode and "Worth a look" in warn mode, which leads to **Database schema** (`/admin/schema`, administrators only, not in the navigation): each difference, what was left alone, and what to do. The page and the notice read the report kept from the start and run no statement. The check runs at start only: after mending the schema, restart.

`[database] schema_check = warn` (`AXIS_DATABASE_SCHEMA_CHECK=warn`) keeps the log lines, the notice and the page, and reports ready. It is a bootstrap setting, not one of the database's settings, because it decides how the start behaves before the settings are read.

### Cost and locks

The reading is one statement in a `READ ONLY` transaction of its own, with `SET LOCAL lock_timeout = 2000` and `statement_timeout = 30000`.

| | Time |
| --- | --- |
| The statement in the database, PostgreSQL 17, a migrated test database (`EXPLAIN ANALYZE`; the server's own log of an `axis_db_schema_read()`) | planning 9 to 11 ms, execution 47 to 67 ms |
| The same through `psql`, in the database's container | 50 to 77 ms |
| `axis_db_schema_read()` as the test sees it, a build without sanitizers (`/db/schema/clean`, three runs) | 325 to 347 ms on a new connection, 299 to 325 ms on an open one |
| The whole check, comparison and log lines included, the same build | 329 to 358 ms |
| The same, sanitized build | about 300 ms reading, about 500 ms in all |

The difference between the database's 60 ms and the client's 300 ms is not the client's work: the server's log shows about 210 ms between the end of the statement before (`SET LOCAL statement_timeout`) and the end of the facts statement's parse (3 ms), so the 8 KB statement reached the server late. The tests reach their PostgreSQL through a port that rootless Podman publishes, and its forwarder is the likely cause; a daemon in a container network does not go through it. This was not measured further. The statement's planned cost (4,390) is far below `jit_above_cost`, so JIT plays no part.

The catalogs are read with `ACCESS SHARE` locks, which wait only behind `ACCESS EXCLUSIVE`. So does the reading of a column's default (`pg_get_expr()` with a relation opens it). Another session's `VACUUM FULL` or `ALTER TABLE` of a table of Axis's would therefore make the check wait: the lock timeout ends that wait after 2 s, the check logs "not made, so nothing is held back for it" with the reason, and the daemon goes on as if it had passed. `/db/schema/locked` holds an `ACCESS EXCLUSIVE` lock on `library_file` and sees the check give up in about 2 s. At start, after the migrations, nothing of Axis's own holds such a lock.

## 2. Indexes for foreign keys

### What was found

A catalog query (the one `/db/schema/foreign-keys-indexed` runs) lists each foreign key that no valid index serves: the index's first columns are the key's columns, in any order, and the index has no condition or only "one of them IS NOT NULL", which the look-up `column = value` implies. Of 177 foreign keys, 33 had none. Each was judged by whether its parent's rows are deleted (or their key changed) and how large the referencing table grows.

Indexed by 0088 (the parent's rows are deleted, and the table grows with the library or its history):

| Key | Parent deleted by |
| --- | --- |
| `download.volume_id`, `import.source_volume_id`, `import.dest_volume_id`, `import_recycle.volume_id`, `conversion.volume_id`, `conversion_run_entry.volume_id`, `youtube_video.volume_id` | a person removing a disk |
| `import.root_id`, `conversion.root_id`, `conversion_run_entry.root_id`, `conversion_run_unit.root_id`, `youtube_video.root_id`, `request.root_id` | a person removing a library folder, and every folder of a disk that is removed (`DELETE FROM library_root WHERE volume_id = $1`): one look-up a table for each folder |
| `conversion_run_unit.title_id` | a title merged into another (`meta_title`) |
| `download.client_id` | a person removing a download client |
| `request.quality_profile_id` | a person removing a quality profile |

Partial (`WHERE column IS NOT NULL`) where the column may be NULL; `import_recycle.volume_id` is NOT NULL and plain.

Exempted, each with its reason in the test:

| Key | Reason |
| --- | --- |
| `compat_session (server_kind, device_id)` | served by `compat_session_device_idx (device_id, last_seen)`, whose first column is the device's own id |
| `meta_episode (title_id, season_number, source)` | served by `meta_episode_pkey (title_id, season_number, number, source)`, whose first columns narrow the look-up to one season |
| the five keys to `conversion_profile_revision`, the three to `conversion_profile` | revisions and profiles are never deleted or changed (their guard triggers refuse it) |
| `conversion_memory.conversion_id` | conversions are never deleted |
| `conversion_profile_proof.carried_from` | proofs are never deleted |
| `conversion_run.title_id` | a run is started by a person: tens of rows |
| `conversion_run_wait.volume_id`, `download_path_map.volume_id`, `worker_volume.volume_id`, `quality_profile.copied_from` | a few rows |

The strict rule (the leading columns are the key's) is what the test applies; the two keys served by a narrower prefix are listed rather than accepted by a looser rule, which would also accept an index that leads with a column nobody selects on (`server_kind`).

### The migration and its locks

`0088_foreign_key_indexes.sql`: sixteen plain `CREATE INDEX` in the migration's transaction, as 0080 and 0082. Each takes a `SHARE` lock on its table, which blocks writes to it (reads go on) while it builds, and the transaction holds every lock until its last index is built. The daemon applies migrations before it starts anything that writes, so nothing of its own waits. `CREATE INDEX CONCURRENTLY` was not used: it needs a migration of one statement each outside a transaction (`-- axis:no-transaction`), sixteen files, and leaves an invalid index behind when interrupted (which the schema check would now report), for builds of a fraction of a second.

`/db/scale/key-indexes` drops the sixteen, generates the database of `tests/test-db-scale.c`, builds each again, and prints its time, its size, and the look-up the database makes for each parent row deleted (`SELECT 1 FROM ONLY t x WHERE column = $1 FOR KEY SHARE OF x`) before and after; it fails when a table with rows still reads itself whole. The figures are in section 4.

## 3. Retention for searches

### What search history is

| Table | What | Bounded today by |
| --- | --- | --- |
| `movie_search`, `series_search` | each search of a title: when, why (`cause`), its outcome and counts | the prune of each module's follow-up |
| `movie_candidate`, `series_candidate` | every release a search considered (up to 1,000 a search), its verdict and reasons | the same: they go with their search (`ON DELETE CASCADE`) |
| `indexer_search`, `indexer_release`, `indexer_release_secret` | what an indexer answered, and the fetch addresses | expiry after 15 minutes, swept every 5 minutes (`indexers.expire`) |
| `meta_search` | what a details provider answered to a title search | 30 days (the metadata refresh) |
| `movie_event`, `series_event` (`kind = 'searched'`) | the line in a title's history | `history.keep_events` (`scale-database-second-batch`) |

So the known limit "search history has no retention" was out of date: the searches were pruned. What was wrong with the prune:

- Its time, a week, was a constant: an administrator could not keep searches longer to see why a release was grabbed, nor shorter on a large library.
- It deleted the search that an open grab was downloading from (setting the grab's `search_id` and `candidate_id` to NULL), while the grab's page links to what was found.
- For a series it kept the five latest searches of the series. An episode's state on the pages (the outcome "nothing found" or "nothing acceptable", and "only a person can grab what was found", which the notices read too) is read from that episode's own latest automatic search (`axis-tv-store.c`). A series whose episodes are searched one by one kept five of them after a week; the others lost their state.
- It said nothing in the log.

What the pages read: a film's latest automatic search (the film's state); an episode's latest automatic search (its state); the latest manual search of a title (its **Releases found** page); a grab's search and release (its page). Nothing reads a closed grab's `search_id` or `candidate_id` for a decision: `axis-acquire-replace.c` compares a standing grab's `candidate_id` with the release chosen, and falls back on the release's name; the TV claim reads the spec it is given, not the stored row.

### The rules

The prune stays where it was, in each module's follow-up (once an hour, at most 1,000 searches a statement and ten statements, each its own transaction, retried on a deadlock), so that its pacing and the tests of it (`/movies/prune-paced`, `/db/scale/second`) are unchanged. It now:

- reads `history.keep_searches` at each time, a setting of the History module (on the **History settings** card beside the other keeping times): `7d` by default, the time it had; `1d` to `365d`; `0` keeps every search. Days, not months: the buttons of the card, which set the other four to the same months, leave it alone. Without a settings store (tests, tools) the default applies.
- keeps, besides the five latest automatic and five latest manual searches of each title (as before): a search that an open grab names, by its `search_id` or by its `candidate_id`; and what the module's new `search_kept_sql` keeps. TV's keeps the latest finished automatic search of each episode when its outcome is not `grabbed`, which is exactly the search the episode's state reads, while that state comes from it (once it grabbed, the grab, its download and its import explain the episode).
- logs one info line when it deleted anything: "deleted 3 old searches of movies, with the releases each considered: they ended more than 14 days ago (history.keep_searches)", and "; older ones are left for the next hour" when it stopped at its bound.

A closed grab's search goes, and the grab stays with its link emptied, as before. This is the one place where `ON DELETE SET NULL` is taken as leave to delete, against the history module's rule, because nothing reads the link once the grab is closed and keeping it would keep a search, with up to a thousand releases, for each of a year's grabs.

The new checks are two uncorrelated sub-queries over the open grabs (a few at a time; `movie_grab_one_open` and its TV counterpart hold them) and, for TV, a look-up by `series_search_episode (episode_id, id DESC)` for each old search. No index was added: the statement still reads the search table from its start until it has found its batch (`/db/scale/second`).

What still grows with the library and not with time: an episode's latest search that grabbed nothing, kept for as long as the episode is (one an episode at most), and the floor of each title.

## 4. Figures

`/db/scale/key-indexes` on the generated database of `tests/test-db-scale.c`, PostgreSQL 17 of `tests/with-postgres.sh`, one desktop machine. The generated database fills downloads and imports; it has no conversions, run entries, YouTube videos or requests, so those indexes are built on empty tables there. "Look-up" is the statement the database runs for each referencing table at the delete of one parent row (`SELECT 1 FROM ONLY t x WHERE column = $1 FOR KEY SHARE OF x`), for a parent that nothing names.

At the default share of the scale (10 %: 24,240 downloads, 29,660 imports):

| Index | Build | Size | Look-up without, with |
| --- | --- | --- | --- |
| `download_volume` | 10 ms | 184 kB | 4.43 ms, 0.03 ms |
| `import_source_volume` | 9 ms | 216 kB | 5.13 ms, 0.04 ms |
| `import_dest_volume` | 5 ms | 8 kB | 2.93 ms, 0.02 ms |
| `import_root` | 5 ms | 8 kB | 4.27 ms, 0.03 ms |
| `download_client_id` | 6 ms | 184 kB | 1.69 ms, 0.05 ms |
| the other eleven, on empty tables | 1 ms each | 8 kB | 0.01 to 0.02 ms |
| all sixteen | 44 ms | | |

At the design scale (`AXIS_DB_SCALE=100`: 242,040 downloads, 292,460 imports):

| Index | Build | Size | Look-up without, with |
| --- | --- | --- | --- |
| `download_volume` | 50 ms | 1,648 kB | 30.8 ms, 0.02 ms |
| `import_source_volume` | 52 ms | 2,000 kB | 24.7 ms, 0.03 ms |
| `import_dest_volume` | 29 ms | 8 kB | 30.9 ms, 0.02 ms |
| `import_root` | 29 ms | 8 kB | 30.6 ms, 0.02 ms |
| `download_client_id` | 46 ms | 1,648 kB | 20.0 ms, 0.03 ms |
| the other eleven, on empty tables | 0 to 1 ms each | 8 kB | 0.01 ms |
| all sixteen | 212 ms | | |

So the migration holds its locks for about a fifth of a second at that scale. A disk removed with five library folders made seven reads of the whole import table (two for the volume, one for each folder) and one of the download table, about 240 ms there inside the person's transaction; it now makes as many index look-ups. The conversion, run and YouTube tables were empty in the generated database; their look-ups grow the same way with their rows.

`/db/scale/fixes`, `/db/scale/second`, `/db/scale/report` and `/db/scale/retention` passed with the new indexes in place: no plan they hold changed.

## What a reviewer should check

- The manifest is generated, never edited: `make schema-manifest` after any migration; `/db/schema/manifest` holds it.
- The rules for extra objects: a unique index, a constraint, a trigger or a NOT NULL column without a default on Axis's tables is a difference; anything else extra is a note.
- A check that cannot be made (a lock held for more than 2 s) holds nothing back. Strict readiness depends on the check having run.
- `/healthz` stays `ok` on a schema difference, on purpose.
- The exemptions of `/db/schema/foreign-keys-indexed` and their reasons.
- The TV prune's `search_kept_sql` mirrors the lateral join of `axis-tv-store.c` that reads an episode's latest search; if that join changes, so must this.

## After the dry run on a restored copy

Before the first deploy, the check was run against a copy of a long-lived database's structure, made with `pg_dump --schema-only` and restored. It reported 54 differences, all check constraints, all the same in meaning: PostgreSQL keeps the nesting an expression was written with (`a BETWEEN 1 AND 2 AND b` is stored as two nested ANDs), and a restore reads the deparsed text again and stores the ANDs flat. A restored backup is an ordinary database, so the check must pass it. A check constraint's definition is therefore compared without its brackets (`NO_BRACKETS` in `src/db/axis-db-schema.c`), and the manifest was generated again. The cost: a check changed only in how its ANDs and ORs are grouped is not seen as a difference. `/db/schema/restored-checks` makes every check again from its deparsed text and expects no difference. Index definitions, defaults and generated columns showed no such difference on that copy and are compared as before.
