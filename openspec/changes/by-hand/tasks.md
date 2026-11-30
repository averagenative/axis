# Tasks

## 1. Storage and schema

- [x] 1.1 `axis_volume_write_rename()` and `axis_volume_write_restore()`: one rename that never replaces a name, by the move's own `rename_checked()`.
- [x] 1.2 `0090_by_hand.sql`: the owner and the link on `import_recycle`, the states `restoring` and `restored`, the table `library_rename`; `data/schema-manifest.txt` written again.

## 2. Import a series by hand, and assign what an import left

- [x] 2.1 The manual import pages serve a series (`for=series`); the Imports page links to them while the TV module is on.
- [x] 2.2 The review of an assignment takes a series' import that ended imported with a video file left, while the files it left are where they were (`AXIS_IMPORT_FILES_LEFT()`); the import's page offers it by the same rule (`axis_import_assign_offered()`).

## 3. Rename to match a link

- [x] 3.1 The owners' `file_link()`.
- [x] 3.2 `axis_import_rename_preview()`, `axis_import_rename()`, `axis_import_recover_renames()`; the cleanup calls the recovery.
- [x] 3.3 The links pages offer it for a file linked by hand; `/imports/rename`.

## 4. Put a removed duplicate back

- [x] 4.1 The removal records the owner and the link on the recycle row.
- [x] 4.2 `axis_import_restore_preview()`, `axis_import_restore()`, `axis_import_recover_restores()`; the cleanup calls the recovery.
- [x] 4.3 Recycled duplicates offers it, and says which were put back; `/duplicates/recycled/restore`.

## 5. The database check

- [x] 5.1 `step-unfinished`; a file of a row that is being put back is accounted for.

## 6. Tests

- [x] 6.1 `/storage/write/rename-and-restore`: a name that is taken, another inode, names of Axis's own, read-only storage; renamed and put back.
- [x] 6.2 `/web/imports/by-hand/manual-series`: the pages, a double episode imported by hand from a folder, the file left assigned on the imported import, nothing offered once the download is gone.
- [x] 6.3 `/web/imports/by-hand/rename`: the links page's link, the review, a new name that is taken, the rename with a subtitle, the record lost after the renames and finished by the cleanup, the answer lost, an episode's file.
- [x] 6.4 `/web/imports/by-hand/restore`: the owner on the row, the list's link, the review, a place taken again, the record lost after the move (the cleanup does not delete it, the recovery links it), the answer lost.
- [x] 6.5 `/web/imports/by-hand/restore-double`: a series' file that held S01E01 and S01E02, removed from S01E01, put back linked to both.
- [x] 6.6 `/db/check/step-unfinished`.

## 7. Documents

- [x] 7.1 `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/04-find-and-download-a-movie.md`, `docs/07-add-a-series.md`, `docs/14-back-up-restore-and-repair-the-database.md`.
- [x] 7.2 `openspec/project.md`: item 16 built, the roadmap, the known limits.
