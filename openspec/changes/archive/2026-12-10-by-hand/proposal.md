# By hand

Item 16 of the 1.0 list.

## Why

Four things a person does by hand were missing or half done:

- A series had no manual import page. A movie's download that Axis could not place, or a folder a person put in a downloads folder, could be imported by hand for a chosen movie; a series' could not, though the import pipeline already places a series' files by their names, file by file.
- A series' import that placed what it could read ended imported, and the files it left (a name that says no episode, a forced pack's file whose name does not say which claimed episode it is) said to assign them by hand, but an imported import did not offer "Assign by hand".
- A file linked by hand on a links page keeps the name it had, so a media server may read it as something else ("The links pages never rename a file").
- A duplicate removed on the Duplicates page stays in the recycle folder for two days, and the list of recycled duplicates said to move it back by hand and scan the library ("there is no restore action").

## What changes

- **Import a series by hand.** The manual import pages serve a series as well as a movie (`/imports/manual?for=series`): the downloads and folders, what Axis reads from one, the series to choose, and the tick "Assign by hand". The import is the series' file-by-file import of `axis_import_manual()`, which needed nothing new. The Imports page links to it while the TV module is on.
- **Assign by hand on an import that ended imported.** A series' import that ended imported with a video file it did not place offers "Assign by hand" while the files it left are where they were by its records: no removal of its download was asked and no deletion of its folder is due or done (a folder imported by hand, a torrent left seeding or at its client), or a rule left its folder. Assigning opens it again as a partly imported one is opened. Once the download was removed with its files, the page offers nothing and the review says why.
- **Rename a file to match a link made by hand.** On the links pages, a file linked by hand ("linked") offers "Rename it to match its link": a review (`/imports/rename`) shows the name the import's naming gives it now, and each subtitle's beside it; confirmed, the names change in the folder, never over a name that is taken, the inode and the link stay, and the index takes the new paths.
- **Put a removed duplicate back.** Recycled duplicates offers "Put it back" while a file is in the recycle folder and more than two minutes from being deleted: a review (`/duplicates/recycled/restore`) shows where it goes and what it is linked to; confirmed, it goes back to its place by one rename, is indexed and linked again to the movie or to every episode it held, with the standing it had when it was removed (see the design's "After the owner's decision on standing"). The removal now records on the recycle row what the file was linked to.
- Every disk step has a record of intent made before it and a record after it made with `axis_db_pool_record()`, and the hourly cleanup finishes a record cut short from what is on the disk. `axisd --check-database` reports one left long after (`step-unfinished`).

## What does not change

- The rules of what is kept by hand: a link made by hand (or a put back) is kept by hand, a file brought over by migration is not. `quality.upgrades` stays `never` by default.
- How an import decides, names and places files; the movie's manual import page, except that its code is shared.
- When a download is removed from its client after its import: a run that leaves files still removes the download by the existing rules, so in the default settings a Usenet download's or a removed torrent's leftover files are gone after the import (see the known limits).

## Impact

- Schema: `0090_by_hand.sql` (columns and two states on `import_recycle`, the table `library_rename`).
- Code: `src/import/axis-import-rename.c` and `axis-import-restore.c` (new), `axis-import-assign.c`, `axis-import-duplicates.c`, `axis-import-run.c`, `axis-import-cleanup.c`, `axis-import.c`; `src/storage/axis-volume-write.c` (`axis_volume_write_rename()`, `axis_volume_write_restore()`); the owners' new `file_link()` (`src/modules/movies/axis-movies-import.c`, `src/modules/tv/axis-tv-import.c`) and the links pages; `src/web/axis-web-imports-byhand.c` (new), `axis-web-imports-pages.c`, `axis-web-imports-duplicates.c`; `src/check/axis-database-check.c`.
- Specs: import, storage-volumes, database.
- Documents: `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/04-find-and-download-a-movie.md`, `docs/07-add-a-series.md`, `docs/14-back-up-restore-and-repair-the-database.md`, `openspec/project.md`.
