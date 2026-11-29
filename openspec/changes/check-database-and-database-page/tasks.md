# Tasks

## 1. `axisd --check-database`

- [x] 1.1 What each of the four groups covers, read against the code that makes and removes it; the nine kinds kept and what was left to the daemon (design.md).
- [x] 1.2 `src/check/axis-database-check.c`: the schema version first (`axis_db_migrate_check_current()`); each reading in a read-only transaction of its own with a lock timeout of 2 s and a statement timeout of 30 s; `job-without-holder`, `job-for-nothing` (the jobs that name a record, `job_references`), `folder-without-parent`, `unlink-without-title`; then each volume.
- [x] 1.3 `src/check/axis-database-check-disk.c`: one volume's look on a helper thread with a deadline (`axis-storage-probe.h`): the marker at its path, then, when it is the volume's own, the recycle folder and every library folder but the downloads folders, by descriptors, without following a link or entering another filesystem; the bounds of entries, time and depth; the second look at what the records do not account for.
- [x] 1.4 `recycle-file-unrecorded`, `partial-file-unrecorded`, `recycle-row-without-file`, `volume-without-marker`, `volume-marker-not-its-own` judged from the look, the records read after it, and the second look.
- [x] 1.5 The report: a line a finding under its group, at most 100 of a kind and the rest counted, what was not looked at, the summary and the exit status (0, 1, 2).
- [x] 1.6 `src/axisd/main.c`: `--check-database` reads the configuration, makes a pool of two connections with the configured timeouts, prints the report on standard output and exits with its status; a configuration without a database URL exits 2.
- [x] 1.7 Tests: `/db/check/clean` (nothing found, only reads sent, the disk unchanged), one for each kind (`/db/check/job-without-holder`, `/db/check/job-for-nothing`, `/db/check/recycle-file-unrecorded`, `/db/check/partial-file-unrecorded`, `/db/check/recycle-row-without-file`, `/db/check/folder-without-parent`, `/db/check/unlink-without-title`, `/db/check/volume-without-marker`, `/db/check/volume-marker-not-its-own`), `/db/check/not-looked-at`, `/db/check/listing-bound`, `/db/check/walk-bound`, `/db/check/schema-version`, `/db/check/beside-a-lock`; `/daemon/database/check-database` (no URL, a database no build migrated, beside a daemon that serves, a finding).

## 2. The Database page

- [x] 2.1 `axis_db_error_trouble()`: refused, no answer, disk full, another error; the pool counts the refusals for a full disk and keeps the last one's time and message (`AxisDbPoolUsage.disk_full`, `disk_full_at_us`, `axis_db_pool_get_disk_full_text()`).
- [x] 2.2 `src/web/axis-web-database.c`: `/admin/database`, one statement bounded at 5 s on a thread of its own, at most four readings at once; the Health, Server, Axis's connections and Longest open transaction cards; stopped with the other pages before the pool goes.
- [x] 2.3 **Database** in the System row (`axis-web-page.c`); the Server card links to **Database schema**.
- [x] 2.4 Tests: `/db/unit/trouble`; `/web-settings/database/page`, `/web-settings/database/disk-full`, `/web-settings/database/refused`, `/web-settings/database/no-answer`.

## 3. Records

- [x] 3.1 `docs/14-back-up-restore-and-repair-the-database.md`: "Check the database", "See how the database is doing", the rows of "Find out what is wrong" for the page's words, "Repair the database".
- [x] 3.2 `deploy/README.md`: "Checking the database" under Compose, Kubernetes and Quadlet, and the exit statuses.
- [x] 3.3 `openspec/project.md`: points 5 and 6 of "Database resilience" built, items 9 and 10 of the 1.0 table, `src/check/` in the source layout, the known limits of the database corrected.
