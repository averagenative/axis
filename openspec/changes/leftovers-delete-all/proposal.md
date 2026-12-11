# Delete a client's empty folders, or every leftover, after one review

## Why

The page "Leftovers in the download folders" deletes one entry at a time: a Delete on the row, a page that shows the entry, a box to tick, a button. A client's folder for Axis can hold hundreds of leftovers, many of them empty folders that a client left behind, and clearing them one at a time takes hundreds of confirmations. The owner asked for two buttons on each client's card: one that deletes the empty folders, and one that deletes every leftover that can be deleted, each after a page that shows what would go.

## What changes

- Each client's card on the Leftovers page, for an administrator and when the card has at least one entry that can be deleted, gains "Delete every leftover that can be deleted (N, SIZE)" and, when it has at least one, "Delete the empty folders (N)". An empty folder is a folder with no entry at all; a folder that holds only empty folders is not empty. Each button is a GET form, so the page it opens writes nothing.
- Each button opens a review (`GET /downloads/leftovers/delete-many?client=ID&what=empty|all`) that shows the client, its folder for Axis, the disk, the number of entries and their size, and the first 50 entries by name (and how many more), says that deleting is for good and cannot be undone, and has one box to tick ("Delete these N empty folders for good" or "Delete these N leftovers for good") and one button.
- The review is kept by the server under a random identifier of 128 bits that the form carries, with the person who opened it, the client and the action, and every reviewed entry by its stored name and inode, with the client's folder for Axis (its volume and path) as it was. The post (`POST /downloads/leftovers/delete-many`, an administrator's session, the CSRF field, the same origin) must name a review kept for the same person, client and action. A review can be confirmed once, within 30 minutes; Axis keeps at most 8, and none across a restart. A confirmation that names no kept review, or another client's, the other action's or another person's, is refused with 409 and deletes nothing.
- The post deletes only what the review listed, one entry at a time, each through the function that deletes one entry (`axis_import_leftover_delete_full()`, the body of `axis_import_leftover_delete()`): the client and every other client whose mappings reach the folder are asked again, and every rule is checked again, as the entry is reached. An entry that became a download's or an import's, is in use at the client, cannot be told apart from what the client has, or is not Axis's to delete is left and counted under its reason; an entry that changed (another inode at its name; for every leftover, another modification time than the review saw, so a file written to or a folder with a name added or removed directly in it; for the empty folders, a folder that holds something now) is left; an entry deleted by something else is counted as gone. An entry that appears after the review is never deleted, since only reviewed names are tried. When something stops the whole folder (the client or another client cannot be asked, the folder is not the client's own any more, the client's folder for Axis is not the reviewed one, storage is read-only, the disk is away or read-only), the run stops there and deletes nothing more.
- An empty folder is removed by a new write-layer step, `axis_volume_write_remove_empty_folder()`: one `rmdir` of the folder's own name (`unlinkat` with `AT_REMOVEDIR`), after checking the inode the review saw and that the folder is on the volume's filesystem, so that the kernel refuses a folder that holds anything and nothing in it is ever removed.
- The result page says how many were deleted (and their size), how many were left, grouped by reason with the first entry's sentence, the failures with their errors (the first 20), how many were not reached and why, and what is left in the client's folder now. The post writes one line to the audit log for the whole action, with the counts; the deletion of each entry keeps its own line in the daemon's log, as before.
- A run works for at most 30 seconds and begins no entry after that; it stops when Axis stops. The page then says how many were not reached, and a new review goes on with them. One client has one run at a time. Nothing runs by itself: there is no schedule and no setting.
- The list now describes every counted entry (the first 200 shown, as before), so that the buttons can say how many and how much. A folder's size is added up within a budget of 100000 names for the whole list; past it, sizes say "at least".

## What does not change

- The deletion of one entry, its page, its checks and its outcomes.
- The list's limits (at most 10000 entries counted, 200 shown) and its rules. A review holds at most the 10000 entries counted; what lies past them waits for a later review.
- No table, column or job: the review is held in memory, and the run is part of the request.

## Impact

- Code: `src/storage/axis-volume-write.c` and `.h` (`axis_volume_write_remove_empty_folder()`, `AXIS_VOLUME_FOLDER_NOT_EMPTY`), `src/import/axis-import-leftovers.c` and `src/import/axis-import.h` (`axis_import_leftover_delete_full()`, `axis_import_leftovers_review()`, `axis_import_leftovers_delete_reviewed()`, the report, the counts of the list), `src/web/axis-web-imports-leftovers.c` (the buttons, the review, the post, the result), `src/web/axis-web-imports.c` and `src/web/axis-web-imports-private.h` (the reviews kept, the runs, cancelled when Axis stops), `data/web/axis.css`.
- Tests: `tests/test-web-imports.c` (`/web/imports/leftovers-many/*`), `tests/test-volume-write.c` (`remove-empty-folder`).
- Docs: `docs/05-imports-leftovers-and-cleanup-jobs.md` (Delete many leftovers at once, the troubleshooting rows, Verified).
- Specs: import, storage-volumes.
- No migration.
