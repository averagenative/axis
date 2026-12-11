# Tasks

## 1. The write layer

- [x] 1.1 `axis_volume_write_remove_empty_folder()` (`src/storage/axis-volume-write.c`): one `rmdir` of one name directly in a folder, only the inode looked at, only on the volume's filesystem, with the outcomes removed, gone, not a folder, changed, another filesystem and the new `AXIS_VOLUME_FOLDER_NOT_EMPTY`; refused while storage is read-only or the volume is mounted read-only.

## 2. The import layer

- [x] 2.1 `axis_import_leftover_delete_full()`: the deletion of one entry, with the reason it was left (`AxisImportLeftoverWhy`), only an empty folder when asked, only with the modification time the review saw when given (a separate flag says that it was, so the epoch is a time too) and with the review's start: a file, or a folder or anything in it, whose change time is at or after it is left (`axis_volume_write_remove_file_since()`, `axis_volume_write_remove_folder_since()`, whose survey finishes before the first name goes), and bound to the client's folder for Axis as it was reviewed; `axis_import_leftover_delete()` calls it.
- [x] 2.2 The folder-wide doubts are checked before the entry's own, so that a page-level block is told apart from an entry's.
- [x] 2.3 `axis_import_leftovers_review()`: the entries that can be deleted, or the empty folders among them, with their count and size; it writes nothing.
- [x] 2.4 `axis_import_leftovers_delete_reviewed()`: each reviewed entry through 2.1, a stop at the first page-level block, a deadline, a cancellable, and the report.
- [x] 2.5 The list counts the entries that can be deleted, their size (within a budget of names) and the empty folders among them.

## 3. The pages

- [x] 3.1 The two buttons on each client's card, as GET forms, with their counts.
- [x] 3.2 The review page, the reviews kept under a random identifier (30 minutes, 8 at most, once each), and the post's checks (the review, its person, client and action, the box).
- [x] 3.3 The run off the main loop, one per client, 30 seconds at most, cancelled when Axis stops; the result page; one audit line.
- [x] 3.4 The phone layout: the buttons' labels wrap inside them.

## 4. Tests

- [x] 4.1 `tests/test-web-imports.c`: the buttons and their counts; the review writes nothing; a viewer is refused; the empty folders' deletion leaves a folder that got a file after the review and one that got it as Axis came to it; the deletion of every leftover leaves an entry that became a download's, a folder that got a file after the review, and one that appeared after the review; the client that cannot be asked, read-only storage and a shared folder stop everything; a made-up, foreign or used confirmation is refused; the deadline, the stop and an entry gone since.
- [x] 4.2 `tests/test-volume-write.c`: `remove-empty-folder`, `remove-since`.
- [x] 4.3 `tests/test-web-imports.c`, `leftovers-many/*`: a change deeper inside a reviewed folder, a file written to in place, the client's folder for Axis no longer the reviewed one, a second confirmation while a run is going (409) and a busy one (503) with the review kept, an entry replaced by a symbolic link (and the single Delete's), a block in the middle of a run, an empty folder replaced by a file, and the read-only reason on a review opened by its address.

## 4a. Fixes after review

- [x] 4a.1 The review's start time (`CLOCK_REALTIME_COARSE`, the clock the filesystem stamps with) is kept with the review and compared by change time, not modification time.
- [x] 4a.2 A confirmation Axis cannot take (busy, stopping) puts the review back; the 30 seconds start when the run starts; a stopping Axis skips the recount; a name that is no longer a folder at the removal of an empty folder is "no longer a folder", left and counted as changed; a read-only review says why.

## 5. Documents

- [x] 5.1 `docs/05-imports-leftovers-and-cleanup-jobs.md`: Delete many leftovers at once, the troubleshooting rows, Verified.
