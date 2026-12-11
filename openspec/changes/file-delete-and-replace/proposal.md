# Delete or replace a file from its page

## Why

The page of one library file (`/library/file/ID`) offers only "Read this file again". Two cases need more:

- A file that ffprobe cannot read. The owner wants to delete it, or to delete it and fetch a replacement. Today the only way to delete a library file through Axis is the Duplicates page, and only while the title has another file.
- A file that is marked missing. The page offers "Read this file again", which cannot help, and nothing to fetch a replacement or to drop the record before the scans drop it 30 days later.

## What changes

- For an administrator, the page of a file that is present gets a card "Delete or replace this file" with two links: "Delete this file" and "Delete and search for a replacement".
  - Each link opens a review page that writes nothing. It shows the path, the library folder, the disk, the size, the title the file belongs to (the movie, or the series and its episodes), and that the file goes to the recycle folder of its disk and for how long. The review then posts once, with its digest and a box to tick that carries the file's name.
  - The file is deleted by the path a removed duplicate takes: the title locked by its module, the same checks, `axis_import_retire_duplicate()` (the write guard, the inode, size and link-count checks, the move into `.axis-recycle`), the record and the link removed with it, the title's history told. The one rule of the Duplicates page that it does not take is that the title keeps a file: a person asks for this very file to go. No new deletion code.
  - It is refused, with nothing changed and a plain reason, when storage is read-only or the disk cannot be written; when a conversion of the file is queued, encoded, verified or placed; when an import of the title is open, or an import that placed the file is still open; when a download of the title is on the way; when the file on disk is not the one recorded (its inode and size, one name only); when the recycle folder cannot be used; when the file is pinned or lies in a downloads folder; when it is linked to more than one title; and when the page is out of date.
  - "Delete and search for a replacement" then asks for a search at once, by the path of a person's Search now on the title's page (`axis_movies_ask_search()`, `axis_tv_ask_search()` for each episode the file held). It is offered only while such a search can be asked: the file is linked to a title, the title's module is on, a movie is available by its settings, and no download of it is on the way. Otherwise the card says why in one sentence, and a post that asks for it deletes nothing.
  - A deleted file can be put back from Duplicates, Recycled duplicates, as a removed duplicate is, linked again as it was. A file of no title goes back unlinked.
- For an administrator, the page of a file marked missing does not offer "Read this file again", and a post of it is refused. It gets a card "Replace this missing file":
  - "Search for a replacement" asks for a person's Search now, under the same conditions.
  - "Remove this record now" opens a confirmation, and then removes the record at once by the statement the scans use for the 30-day removal (`axis_library_index_remove_missing()`, factored out of the scan for this). Nothing on any disk is looked at or touched. It is refused while a scan of the disk is running.
- A file that one complete scan missed (suspected) gets one sentence: the next complete scan decides.
- Viewers see none of these cards, and every route refuses them (403).
- The recycled duplicates page says that it also lists the files deleted from their own page.

## What does not change

- Nothing replaces a file by itself. A search is asked only when a person asks for it.
- The Duplicates page, its rules and its put back.
- When a scan marks a file missing, and when it removes the record by itself.
- Whether Axis searches by itself for a monitored title whose file goes missing. It already does: a movie or an episode whose only file is suspected or missing counts no file (only present files count), so it is wanted, and the module's scheduler (every 15 minutes) searches for it when it is due, before the record is removed.
- The database. No migration.

## Impact

- Code: `src/import/axis-import-duplicates.c` (a file as a group of one: `axis_import_file_title()`, `axis_import_file_delete_review()`, `axis_import_file_delete()`, `axis_import_file_search()`), `src/import/axis-import.h` (`AxisImportFileTitle`, the owners' `file_title` and `search_now`), `src/modules/movies/axis-movies-import.c`, `src/modules/tv/axis-tv-import.c`, `src/library/axis-library-index.c` (`axis_library_forget_missing()`), `src/web/axis-web-imports-file.c` (new: the routes and the card), `src/web/axis-web-imports.c`, `src/web/axis-web-probe.c` (several cards on the file page; no "Read this file again" for a missing file), `src/axisd/main.c`, `data/web/axis.css`.
- Tests: `tests/test-web-imports.c` (`/web/imports/file/delete`, `/web/imports/file/delete-and-search`, `/web/imports/file/missing`).
- Docs: `docs/05-imports-leftovers-and-cleanup-jobs.md` (a new section "Delete or replace one file", the put back, What can go wrong), `docs/23-troubleshoot-by-symptom.md`.
- Specs: import, library-browser, library-scan.
