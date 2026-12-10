# Design

## A series imported by hand

`axis_import_manual()` and `open_manual()` were already module-agnostic: the TV owner's `resolve()` takes a series chosen by a person with no grab (`download_id` 0, or a download whose grab was for another series), and the run imports a series' download file by file. What was missing was the page. The three handlers of `/imports/manual` (the list, the look, the post) take a kind, `manual_kind()`: a movie by default, a series with `for=series` (in the query, and as a hidden field of the form). The kind carries the module and the words; the movie's page is as it was, and the series' has no choice of "the movie's file" (each file is read by its own name). The Imports page shows the link while the TV owner is added (`axis_import_has_owner()`).

## "Assign by hand" on an import that ended imported

The review (`axis-import-assign.c`, `review()`) takes an import that is `imported` as it takes a partly imported one, when three things hold: its owner places file by file (`match()`; a movie's import ends with its one file in the library, so a movie keeps the old refusal), a video file of it was not placed, and the files it left are where they were by its records, `AXIS_IMPORT_FILES_LEFT()`:

```
folder_removal = 'left' OR ((client_removal IS NULL OR client_removal = 'kept') AND folder_removal IS NULL)
```

That is: a folder imported by hand (no download), a torrent left seeding or left at its client (not ours, or a run whose files were assigned), or a leftover folder a rule left. Otherwise the review says that the files it left are not where they were. The page shows the card by the same rule, `axis_import_assign_offered()`, from the import's row (`AxisImportInfo.files_left`, `AxisImportFileInfo.placed`).

Applying is unchanged: the import is set `waiting` with `finished_at` NULL (as for a partly imported one); the run keeps what it placed, places the assigned files and leaves the rest alone; at its end `leaves_files()` holds (an assignment), so the download is kept at its client and its folder is not deleted.

Not changed, on purpose: a run that ends imported with files left still removes its download as before. In the default settings a Usenet job's folder and a torrent removed after its import are deleted with what they held, so a file left there cannot be assigned afterwards. Keeping such a download for a person would leave a torrent seeding with no "Delete this download" for an imported import (that action closes an import as dismissed); see the known limits.

## The owner's file_link()

A new owner hook, the last member of `AxisImportOwnerInfo` (nullable): how one library file is linked to one title, as `AxisImportFileLink` (the episodes it holds, in the order of the data; the quality and release name its link records; `hand_how`, `hand_by`, `kept`). Both the rename (what a file is named after) and the removal of a duplicate (what a file goes back to) read it. Movies read `movie_file`; series `series_file` and `series_file_episode`. The owners' `link()` now writes no `import_id` for 0 (a put back has no import).

## The disk steps and their records

Each step on a disk has a record of intent made before it and committed, and a record after it made with `axis_db_pool_record()` (run again after a deadlock or a lock not had in time; an unknown outcome read on another connection with `pg_xact_status()`, the caller's check a second witness). A record that is not made is finished by the hourly cleanup (`axis_import_run_cleanup()`, after the duplicates' own recovery), only for records at least `BY_HAND_RECOVER_AFTER_S` (300 s) old, so that a step under way is never taken for one cut short. The recovery moves nothing: it decides from where the recorded inode is, through a read guard, looked at again with the guard's check before it writes.

### Renaming a file to match its link

| # | Step | Lost (or a stop just before it) | Made, answer lost | Test |
| --- | --- | --- | --- | --- |
| R1 | The review judged again in the transaction that holds the title (`assign_lock()`), then one `library_rename` row for each name (root, file, folder, old and new name, inode, person), committed | Nothing renamed; the post fails | The rows stay; nothing renamed; the cleanup forgets each (the inode is at the old name, the new one free) | - |
| D1 | Each name renamed in its folder (`axis_volume_write_rename()`), the video file first; one that fails stops the rest | - | - | `/storage/write/rename-and-restore` |
| R2 | The record: each renamed name's index row takes its new path (by id, or by its old path for a subtitle, only while it is that inode at that path), every row of intent deleted, the title's history | The rows stay; the cleanup (`axis_import_recover_renames()`) finds the inode at the new name and gives the index row the new path, then deletes the row; a scan would also find the move by the inode | Read on another connection: committed, done | `/web/imports/by-hand/rename` (the hook's `rename_moved`, then the recovery; `LOST_AFTER` on the COMMIT) |

The rows of intent are deleted with the record, so `library_rename` holds only steps in flight. A row whose inode is in neither place, or at the old name while something else has the new one, is left (and `step-unfinished` after two hours).

### Putting a removed duplicate back

| # | Step | Lost (or a stop just before it) | Made, answer lost | Test |
| --- | --- | --- | --- | --- |
| R1 | The row and the title locked, the review judged again, then the row `restoring` (only while `kept` and more than `AXIS_IMPORT_RESTORE_MARGIN_S` from its time), committed | Nothing moved; the post fails | The row is `restoring`, the file in the recycle folder; the cleanup (`axis_import_recover_restores()`) makes it `kept` again, its time as it was | - |
| D1 | The rename back (`axis_volume_write_restore()`); when it fails, the row `kept` again | - | - | `/storage/write/rename-and-restore` |
| R2 | The record, in one transaction: the row read `FOR UPDATE` (only a `restoring` row is finished, so the recovery and the put back never both make it), the title locked, the file indexed at its place (`axis_import_index_file()`, the import's own), linked by the owner's `link()` with `hand_how` "linked" by the person, the row `restored`, the title's history | The row stays `restoring` and the file is at its place: the cleanup makes the record as the put back would have | Read on another connection: committed, done | `/web/imports/by-hand/restore` (the hook's `restore_moved`, then the recovery; `LOST_AFTER` on the COMMIT) |

While a row is `restoring` the cleanup's removal of due files (`remove_due()`, only `kept` rows) never touches it, so a file on its way is never deleted; the margin of two minutes keeps the put back from beginning on a row the cleanup has already read as due (the margin is judged by the clock at the update, `clock_timestamp()`, not by the start of the transaction, which a stalled disk can leave minutes old).

## Why a migration

A put back needs a state the cleanup leaves alone while the file is on its way (`restoring`), an end the list can show (`restored`, with who and when), and what the file was a file of. Without them the only record of intent would be the `moving` state, which the duplicates' recovery reads as a removal cut short (and forgets the row when the file is at its place, losing the link). The rename's records of intent had no table to go in. `0090_by_hand.sql` adds to `import_recycle` the owner (`owner_module`, `owner_id`, `owner_items`), the link's quality and release name, `restored_by` and `restored_at`, and the two states; and the table `library_rename`. A row an older version wrote has no owner: it goes back unlinked, and the review says why.

## A put back is a link made by hand

(Superseded by "After the owner's decision on standing" below: a file put back gets the standing it had.) The quality and release name the link had are carried over, so that the title's upgrades judge the file as before.

## What the rename names a file

The import's own naming (`axis_import_names_for()`) for the title the file is linked to: for a series the unit of its episodes (`assigned()`), as an assignment by hand names a file; the quality and release name its link records; its own name parsed; what the analysis read of it (video codec, HDR, audio codec, channels) when the analysis is of the file as it is now. Only the file name is used, never the folder: the file stays where it is. Subtitles are named as an import names a film's (`axis_import_subtitle_name()`), a number telling apart two that would get one name. A subtitle is the file's when its name begins with the file's name and a dot, and no other video in the folder has a longer name it begins with.

Only a link made on a links page (`hand_how` "linked") is offered: an import names what it places, and the names of files found on the disk or brought over are left as they are.

## The database check

`step-unfinished`, in a fifth group ("Steps left unfinished"): a `library_rename` row, or an `import_recycle` row `restoring`, more than two hours old (`AXIS_DATABASE_CHECK_STEP_GRACE_S`). A file in the recycle folder of a row that is `restoring` is accounted for by its row.

## Known limits

- A file left in a download whose client removed it after its import is gone, so "Assign by hand" on an imported import works only while the files are where they were. A partly placed forced pack, in the default settings, still loses the files it left.
- The rename never moves a file into the import's folder layout, only its name; a file in a shared folder stays there.
- The rename's records and the put back's are finished only by the hourly cleanup; until then the library lists a renamed file under its old name, and a file put back is not listed or linked.
- The rename and the put back hold the title's lock while they judge, not while they rename: a change to the title between the record of intent and the record is not seen by the record (the put back links the file all the same).
- A removed duplicate whose recycle row was written again by the removal's own record (the row gone when the move ended) has no owner and goes back unlinked.

## After the review

A review of this change found five things, all fixed.

1. The margin used `now()`, the start of the transaction, which a stall on the row lock or on the disk look can leave minutes old: a row the cleanup had read as due could be committed `restoring` and its file deleted before the rename. Both the review's check (`in_time`) and the intent's UPDATE now use `clock_timestamp()`. No test can stall the disk; the existing test of the margin still holds.
2. The recovery could take over a put back that was only slow, set its row `kept`, and leave the file at its place unrecorded. The put back now holds a session advisory lock on its row (`axis.import.restore`, taken with `pg_try_advisory_lock()` on a connection of its own before the intent, let go after the record, as `step_claim()` does for a deletion) and the recovery passes any row it cannot claim, reading it again under the claim. Tested: a test holds the claim, the recovery recovers nothing, and recovers once it is let go. A put back that cannot take the claim is refused as changed.
3. A `restoring` row whose library folder no longer resolves was skipped by the recovery for good. Only the at-place branch needs the folder; a file still in the recycle folder now makes the row `kept` again whatever the folder. Tested by changing the folder's media type to downloads.
4. A put back revived a stale index row (and what was tied to it). The review now refuses while `library_file` lists a row at the place ("scan the library, then look again"), as the rename does. Tested.
5. "Assign by hand" on an imported import offered a file it had placed once its step was cleared and its index row gone. For an import that is `imported`, a row with `dest_inode` counts as placed, in the review and in the files the page lists (`placed`). Tested, and seen to fail with the change removed.

## After the owner's decision on standing

The first design linked every file put back as a link made by hand by the person who put it back, kept by hand, whatever it was before. The owner decided that a file put back gets its original standing:

- An ordinary import's file comes back ordinary: no `hand_how`, not kept, so it is not "kept by hand" for a conversion or an upgrade.
- A file brought over by migration comes back brought over (`hand_how` and `kept_how` "brought", kept), so it stays out of "kept by hand" and is not upgraded automatically.
- A file linked or kept by hand comes back so, with the hand facts it had (`hand_how`, `hand_by`, `hand_at`), not the facts of the person who puts it back.
- The history of the title still says who put it back, and when, and now says how the file is linked.

What is stored: migration `0091_restore_standing.sql` adds five nullable columns to `import_recycle`, filled at the removal from the link that `file_link()` reads (which now also reads `hand_at` and `kept_how`): `link_kept`, `link_kept_how`, `link_hand_how`, `link_hand_by`, `link_hand_at`. `link_kept` NULL means that no standing was stored: a row recycled before this migration, or one whose link could not be read. Such a row comes back ordinary, and the review says so ("an ordinary link, not kept by hand (Axis did not record how it was linked when it was removed)"). A row recycled before 0090 has no owner and still comes back unlinked. Migration 0090 is not changed.

At the put back, `record_work()` passes the stored standing to the owner's `link()` through `AxisImportLinked` (`hand_how`, `hand_by`, `hand_at`, `kept_how`). The direct record and the recovery of a lost record both use `record_work()`, so both give the stored standing. The two modules' `link()` now insert `hand_at` and `kept_how` when given, and a series' hand link no longer falls back to the person's name when `hand_by` is empty (a link brought over has none). The review's sentence, the result page and the title's history say the same words, made by one function, and the review's digest includes them. No check of the restore is weakened: the claim, the clock, the never-replace rename and the stale-row refusal are as before.
