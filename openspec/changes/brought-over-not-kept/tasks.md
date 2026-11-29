# Tasks

## 1. The representation

- [x] 1.1 `AXIS_LIBRARY_SQL_BROUGHT`, `AXIS_LIBRARY_SQL_KEPT_BY_HAND` and `AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND` in `axis-library-keep.h`; no migration.
- [x] 1.2 `axis_library_conversion_may_replace()` for the conversion side.
- [x] 1.3 `axis_library_release_may_replace()`, `axis_library_release_needs_tick()` and `axis_library_upgrades_never()`.

## 2. The setting

- [x] 2.1 `quality.upgrades`, "Better releases", `never` by default, `profile` as the other value, in Settings under Quality profiles.
- [x] 2.2 The quality decision reason `upgrades_never`, a proper or a repack included, waived by a person's grab.

## 3. Every path

- [x] 3.1 Film search `load()`, Search now, search after approval or a change of profile; the films list shows no "Upgrade wanted" (`/movies/unit/upgrades-never`).
- [x] 3.2 The one-click grab, the manual search's rejection and Grab this one with the file it replaces (`/web/movies/upgrades-never`).
- [x] 3.3 Episodes, packs and the scheduler's due list (`/tv/unit/upgrades-never`, `/tv/brought-and-never`).
- [x] 3.4 The quality decision (the never block in `/quality/upgrades`).
- [x] 3.5 Import of a grab Axis made over a file (`/import/upgrade-never`).

## 4. Conversions

- [x] 4.1 The gate "The file is not kept by hand" (gate-kept in `tests/test-conversion.c`).
- [x] 4.2 A run's list, its left-out reason "Kept by hand" and the run pages; the history of an old run is not recomputed (`/conversion-runs/list/kept`).

## 5. Pages

- [x] 5.1 "Brought over: not upgraded automatically" on the film and series pages, the links pages, the Migrate pages, duplicates and imports.
- [x] 5.2 "Let Axis upgrade it again" and "Let Axis upgrade these files" only while the setting is `profile`; "Keep it by hand" and "Stop keeping it by hand".
- [x] 5.3 The quality profile editor and a profile's page say when the setting switches the rules off.

## 6. Records

- [x] 6.1 Spec deltas, the wording fix in convert-kept-files, `openspec/project.md`, the user guide.
- [x] 6.2 The fixtures of the database tests set `quality.upgrades` to `profile`.
