# Tasks

Issue 65.

## 0. Research (done)

- [x] 0.1 Where the destination is decided today: the owner's `resolve()`
  (`src/modules/tv/axis-tv-import.c`) sets `target->root_id` to the series'
  library folder (`series.root_id`); the core (`src/import/axis-import-run.c`)
  opens that root once per run (`axis_import_run()`: `run.root`,
  `take_guards()`, `run.root_fd`), and `name_unit()` builds the folder and
  season folder with `axis_import_names_for()`; `place_unit()` makes them
  (`folder()`) and places the file; `link_unit()` records `dest_dir`,
  `root_id` and `dest_volume_id` on the import.
- [x] 0.2 The series' files: `series_file` joined to `library_file` (state
  `present`), each with `root_id`, `volume_id` and `rel_path` (stored form,
  `src/library/axis-library-name.h`; `name_invalid_utf8` marks a path that is
  not valid UTF-8). The folders identification linked (`library_identity`,
  state `linked`) are what a series on disk shows as its folders.
- [x] 0.3 `series.season_folders` is always true (a CHECK), so episodes always
  go to a season folder.

## 1. Choosing the series' folder (done; the design is in design.md)

The owner's part is `own_folder()` in `src/modules/tv/axis-tv-import.c` (a new
last member of `AxisImportOwnerInfo`, called by the run only); the core's is
`adopt_folder()` and `elsewhere_refusal()` in `src/import/axis-import-run.c`,
used by `name_unit()` and said by `finish_units()` (`Run.place_note`).

- [x] 1.1 The owner reads the series' present files, grouped by library folder
  and top-level folder, and picks one by the rule (most files; on a tie the
  one not in Axis's own name form when exactly one is not; then the newest
  file; then the lowest library folder id and the name, byte-wise).
- [x] 1.2 Not adopted: files directly in the library folder; a top-level folder
  where another series (or any other title) has present files, or that
  identification linked to another title; a name that is not valid UTF-8 or
  cannot be represented exactly.
- [x] 1.3 New fields of `AxisImportTarget` (the folder's library folder, its
  stored name, its season folders, the counts, why one was not adopted); the
  core uses them in `name_unit()` and chooses the run's root before
  `take_guards()`.
- [x] 1.4 Fallback to Axis's own folder on the series' library folder, with one
  sentence, when the adopted folder's disk is read-only, offline, unknown or
  full, or when using it would make a copy where the series' library folder
  gets a rename or a hard link.
- [x] 1.5 Season folder under another spelling (`Season 2`, `S02`): the one
  that holds that season's present files; with two, the one with most; none:
  Axis's `Season NN`.
- [x] 1.6 The sentence on the import's page, in its reason text and in the
  series' history.
- [x] 1.7 A file in flight keeps the run in its library folder and folder; in
  the very folder chosen, without the disk checks (the run's guards wait).

## 2. Tests (done)

- [x] 2.1 `tests/test-tv.c`, `/tv/own-folder/*`: none, one, season-spelling,
  most-files, tie-not-axis, tie-newest, shared, shared-identified, loose,
  not-utf8, season-pack, double-episode, resumed, resumed-elsewhere.
- [x] 2.2 `tests/test-import-mounts.c`, `/import/mounts/own-folder/*` (real
  tmpfs disks in a user namespace, a stand-in series owner): other-disk,
  read-only, offline, full, would-copy, in-flight.

## 3. Spec, docs

- [x] 3.1 Proposal and the spec delta (import: "Episodes are imported file by
  file"); `openspec validate --all`.
- [x] 3.2 `docs/07-add-a-series.md`, `docs/16-migrate-from-radarr-and-sonarr.md`,
  `docs/21-use-plex-or-jellyfin-beside-axis.md`; the limits in
  `openspec/project.md`.
- [x] 3.3 Movies: what happens to a replacement file of a movie brought over in
  a folder of another name (report only, in proposal.md).

## 4. Checks (done)

- [x] 4.1 In `build/gcc-debug-asan-ubsan`, against a throwaway PostgreSQL
  (`tests/with-postgres.sh`): the whole of `test-tv` (137 tests) and
  `test-import-mounts` (24), and `test-import`, `test-import-disc`,
  `test-import-name`, `test-tv-numbering`, `test-web-imports`,
  `test-web-tv-youtube`, `test-web-attention` and `test-daemon-stop`.
- [x] 4.2 `make check-documents`, `make check-migration-order`.
- [x] 4.3 The pull request (Fixes #65).
