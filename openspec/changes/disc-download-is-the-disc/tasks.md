# Tasks

## 1. Placing the title in the work area

- [x] 1.1 `place()` (`src/import/axis-import-disc.c`): a title whose disc folder is the download itself (`disc->stored` is "") goes to `place_in_work()`. It renames the checked output `disc-<row>-<attempt>.tmp` to `disc-<row>-<attempt>.mkv` within the work area (`axis_volume_write_rename_work()`, never replacing a name), after `still_checked()`, and records the title placed at `.axis-work/disc-<row>-<attempt>.mkv`. A run taken up again finds the `.mkv` name with the output's inode, size and time and records it without renaming.
- [x] 1.2 `axis_volume_write_work_name_valid()`: `disc-<1-19 digits>-<1-3 digits>.mkv` is a name of Axis's in the work area; nothing else is added.
- [x] 1.3 The sentences of a title placed there: the blocked text says "retry the import to take it from there" (a disc in a folder of its own keeps "to move it"), and the run's debug line says "in the work area of the download's disk".

## 2. The import takes it from there

- [x] 2.1 `add_work_titles()` (`src/import/axis-import-run.c`): each placed title whose place is a work-area path, and whose file is there with its inode and size, is added after the walk's entries in `read_source()` and in a run taken up after the film was published.
- [x] 2.2 The work-area path opened where a found file or a row's path is opened: `axis_import_open_found_why()` (placing, probing, Play, a copy's source), `open_source_of()` (recovery of a move), `axis_import_moved_sources()` (a move across disks).
- [x] 2.3 `with_work_note()`: the sentence on the import's page and in the title's history, in `finish()` and `finish_units()`, only when a file came from the work area.
- [x] 2.4 The disc's card (`src/web/axis-web-imports-pages.c`): "In the work area of the download's disk as NAME: ..." for such a title; the series' help says where the files stay when the download is the disc folder itself.

## 3. The tidy job

- [x] 3.1 `accounted()` (`src/transcode/axis-conversion-tidy.c`): `disc-<row>-<attempt>.mkv` is the import's while it is open and the title is assembled or placed.

## 4. Tests

- [x] 4.1 `tests/test-import-disc.c`: the download is the disc folder (hardlink, and move for a Usenet download); a run taken up after the rename and before the record; a Retry of an import blocked with `disc_place` by the earlier release; read-only storage and a library folder that cannot be written; the names; the tidy job leaves the file while the import is open and removes the second name after it; the sentences of a disc in a folder of its own unchanged.
- [x] 4.2 `tests/test-web-imports.c`: the disc's card for a title in the work area and for one beside its disc folder.

## 5. Documents

- [x] 5.1 `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/23-troubleshoot-by-symptom.md`, `openspec/project.md` (Known limits).

## 6. The download's folder after the import

- [x] 6.1 `moved_identity()` (`src/import/axis-import-folder.c`): a file with the reason "disc" goes with the folder when it is a DVD's file straight in a disc folder from which every chosen title is placed and its file taken (`disc_folders()`, `disc_part_taken()`); any other disc's file of feature size keeps the folder, said in words of a disc (`disc_kept_why()`).
- [x] 6.2 `still_imported_from()`: such a disc's file at its place with its inode tells the folder imported from, for a hardlinked download that is the disc folder itself.
- [x] 6.3 `disc_member_reason()` (`src/import/axis-import-decide.c`): a sentence when the disc folder is the download itself.
- [x] 6.4 `tests/test-import-disc.c`: the download that is the disc folder (moved, hardlinked) and a disc folder in a download (moved) deleted; a title not placed, a title chosen and not taken, a second disc folder, a Blu-ray folder and a disc image keep it; the reason's sentence.
- [x] 6.5 `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/23-troubleshoot-by-symptom.md`, `openspec/project.md`.
