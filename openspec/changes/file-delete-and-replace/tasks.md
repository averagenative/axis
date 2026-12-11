# Tasks

## 1. Deleting one file

- [x] 1.1 The owners say what a library file is a file of (`file_title` in `AxisImportOwnerInfo`: the movie, or the series and the episodes it holds, its page, and why no search can be asked now) and ask a person's Search now (`search_now`), for movies and TV.
- [x] 1.2 `axis_import_file_title()`, `axis_import_file_delete_review()` and `axis_import_file_delete()` (`src/import/axis-import-duplicates.c`): the file as a group of one, ticked, held as a duplicate's removal holds its files (the owner's `dup_guard()`, read again under the lock; a file of no title, its row locked), judged by `look()`, `import_open()`, an open import that placed the file, `converting_refused()` and `axis_import_library_file_seen()`, then retired by `retire_ticked()` and told by `tell_history()`. A file in a downloads root is held. The title keeping a file is not asked.
- [x] 1.3 The search after the deletion, outside the title's transaction, only when asked; a post that asks for one that cannot be asked deletes nothing.
- [x] 1.4 `axis_import_file_search()`: a missing file's title searched for, under the same conditions.

## 2. A missing file's record

- [x] 2.1 `axis_library_index_remove_missing()`: the scan's removal of a file missing for 30 days, factored out, for one file or for a root.
- [x] 2.2 `axis_library_forget_missing()`: that statement for one missing file at once, under the root's lock, refused while a scan of its disk runs.

## 3. The pages

- [x] 3.1 `src/web/axis-web-imports-file.c`: the routes (`GET`/`POST /library/file/:id/delete`, `POST /library/file/:id/search`, `GET`/`POST /library/file/:id/forget`, administrators only) and the card on the file's page.
- [x] 3.2 The file's page takes several modules' cards (`axis_web_probe_add_file_card()`), and offers no "Read this file again" for a missing file; a post of it is answered 409.
- [x] 3.3 The recycled duplicates page says that it lists the files deleted from their own page too.
- [x] 3.4 The box that carries the file's name wraps on a phone (`.file-delete-form`); the buttons' labels are short.

## 4. Tests

- [x] 4.1 `tests/test-web-imports.c`, `/web/imports/file/delete`: the card for an administrator only, the review writes nothing, a viewer and a post without the token are refused, the box, an out-of-date digest, read-only storage, a conversion queued, an import open, a grab open, another file at its name, the recycle folder unusable; the deletion (the recycle folder, the record, the link, the history, no search); put back.
- [x] 4.2 `/web/imports/file/delete-and-search`: the module off, a file of no title (deleted and put back unlinked), a file in a downloads root, delete and search for a movie and for an episode.
- [x] 4.3 `/web/imports/file/missing`: present and suspected refused, a viewer refused, no Read this file again, the search queued once, the confirmation writes nothing, the record removed with nothing on the disk touched, an episode's missing file.

## 4a. Fix pass after review

- [x] 4a.1 The false promise corrected (review page, docs 05, import spec): a monitored title is searched for at its next scheduled search.
- [x] 4a.2 `axis_library_index_remove_missing()` refuses file 0 with fewer days than the retention; the missing-file test keeps a second missing file of the same root.
- [x] 4a.3 An open import that placed the file (its destination inode and disk) refuses the deletion, for a file of no title too.
- [x] 4a.4 No search when the file moved but its record was not written; a failed search start is shown as a problem, with counts for a series.
- [x] 4a.5 `axis_library_forget_missing()` refuses an out-of-range disk id.
- [x] 4a.6 Tests: retention 0 (and a review that no longer holds), the disk's lock held by a scan, the symbolic link, the placed-not-linked import.
- [x] 4a.7 A symbolic link is not offered for deletion; the review says when the file is kept by hand or brought over; the done page for a file of no title reads right; a refused search post shows its reason once.

## 5. Documents

- [x] 5.1 `docs/05-imports-leftovers-and-cleanup-jobs.md`: Delete or replace one file, the put back, What can go wrong; `docs/23-troubleshoot-by-symptom.md`.
