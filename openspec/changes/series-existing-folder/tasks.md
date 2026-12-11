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
`choose_place()`, `elsewhere_refusal()`, `folder_refusal()`, `root_settled()`
and `elsewhere_full()` in `src/import/axis-import-run.c` (`adopt_folder()`
before the review fixes), used by `name_unit()` and said by `finish_units()`
(`Run.place_note`).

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

## 5. Review fixes (pull request 66)

- [x] 5.1 Anchoring: once a run placed or recorded a file (a temporary name
  included), later runs keep its library folder, series' folder and season
  folders; `import.root_id` is written only when not anchored, and the import
  waits when that library folder cannot be used (`choose_place()`,
  `root_settled()`, `set_owner()`, `adopted_season()`).
- [x] 5.2 A download of unknown size is measured (`download_need()`); when
  neither size can be had, the other disk is not used. A copy into another
  disk that finds no room falls back when nothing is placed there yet
  (`elsewhere_full()`).
- [x] 5.3 True sentences: the folder Axis names shared with another title; each
  name refusal its own reason (`axis_import_folder_name_problem()`); the
  sentence only when a file was imported; a resumed run says where the files
  are.
- [x] 5.4 The choice made once the run holds the series (`choose_place()`
  after `set_owner()`); the `import.decide` plugins are told the series'
  library folder, as before this change.
- [x] 5.5 A folder whose name carries another title's identifier is not used
  (`foreign_id()`).
- [x] 5.6 The next folder when the first's name cannot be used; "at least"
  past the cap of 20000 files (read in library file order); a folder gone
  from the disk or a symbolic link now is not used (`folder_refusal()`); no
  cap on the seasons of a file.
- [x] 5.7 Tests: `/tv/own-folder/` replace-across, symlink, gone,
  shared-axis-folder, chosen-when-held, resumed-season-folder, foreign-id,
  foreign-id-other, next-candidate, tie-root, tie-name, shared-movie,
  specials, partial, two-disks, capped; `/import/mounts/own-folder/`
  in-flight-choice-gone, in-flight-choice-moved, in-flight-temporary,
  in-flight-waits, pack-stays, size-unknown, size-measured, full-after-all,
  download-inside, not-tv; `/import/name/folder-name-problem`.
- [x] 5.8 In `build/gcc-debug-asan-ubsan`, against a throwaway PostgreSQL: the
  whole of `test-tv` (153), `test-import` (153), `test-import-mounts` (34, none
  skipped), `test-import-name` (19), `test-import-disc` (27),
  `test-tv-numbering` (17), `test-web-imports` (50), `test-web-tv-youtube` (13)
  and `test-daemon-stop` (2); `make check-documents`,
  `make check-migration-order`, `openspec validate --all`.

## 6. Second review fixes (pull request 66)

- [x] 6.1 The look at the earlier runs comes first in `choose_place()`; a
  failed lookup of the series' library folder fails the run; the UPDATE of
  `root_settled()` is guarded by `NO_PLACED_ROW`, shared with the look.
- [x] 6.2 `set_owner()` sets the series' library folder when `root_id` is
  NULL and nothing is placed, so that `import.started` has a library.
- [x] 6.3 A database error reading the download's size fails the run
  (`download_need()`, `elsewhere_refusal()`); only an unmeasurable download
  falls back, with the sentence.
- [x] 6.4 The `no_root` sentence says that the library folder is gone and
  the import is to be dismissed.
- [x] 6.5 Tests: `/import/mounts/own-folder/` lookup-fails,
  first-run-library, size-db-error, no-root, bad-name (steps `root_lookup`
  and `download_size` of the test hook). The guard of the UPDATE itself is
  not reachable from the code while the look comes first, so it has no test of
  its own.
