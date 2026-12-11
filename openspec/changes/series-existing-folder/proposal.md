# A series' new episodes go into its own folder on disk

## Why

A series that is on disk already, in a folder of its own such as `Harbour Lights`, got every new or replacement episode in the folder Axis names, such as `Harbour Lights (2024) {tvdb-360002}/Season 02/`. The series was then split between two folders, and a media server could show it twice. On a real installation, 23 of 202 series were split after three weeks (issue 65). The owner decided: an episode goes into the series' existing folder; the folder Axis names is only for a series that has no folder yet.

## What changes

- Before a series' import places a file, the TV module finds the series' own folder from what is on disk: the series' present video files (`series_file` joined to `library_file`, state `present`), grouped by library folder and by the folder directly in it. A file directly in the library folder makes no group. A folder is shared, and never used, when a present file under it is linked to another series or a movie, or when identification linked the folder or something under it to another title.
- One folder: that one. Several: the one with the most files; on a tie, the one whose name is not in the form Axis gives the series' folder (under any of the three layouts) when exactly one is not; then the one whose newest file is newest; then the lowest library folder and the name byte by byte. On a real installation, series were seen with their files in three folders on different disks (323, 219 and 14 files): the rule takes the 323.
- The season folder: the one in that folder whose name reads as the season (`Season 2`, `Season 02`, `S02`, `Series 2`, `Specials` for season 0) and that holds present files of that season; with two, the one with the most of them; on a tie, `Season NN` when it is one of them, else the first name byte by byte. None: Axis makes `Season NN` there.
- The folder's name is the recorded name, byte for byte, never rebuilt. A name that is not valid UTF-8 or cannot be written exactly is not used.
- The core keeps every rule of the import: the choice is made before the run opens its library folder, so the write guard, read-only storage and disks, the room for a copy, a rename or hard link against a copy, "Never copy", the rename that never replaces a name, and one copy per place all apply to the folder chosen. A folder in the series' own library folder is used as it is. A folder in another library folder for TV is used only when its disk can be written now (not read-only, not offline), when the download is not on the disk of the series' library folder (where the file would be renamed or hard-linked, and a copy would take its place), when the download is not inside that library folder, and, for a copy, when the disk has room for the download and the free-space floor. Otherwise the file goes to the folder Axis names, in the series' library folder, and the import says why.
- The file's name stays the name Axis gives it. Only the folder is the series' own.
- The import says where the files went and why in one sentence, on its page and in the series' history, for example "Imported into the series' own folder Harbour Lights, where its other episodes are." Nothing is said when the files go to the folder Axis names because the series has no files yet, or when the series' own folder is the folder Axis names.
- A run that finds a file that an earlier run of the same import placed and did not record yet finishes in that library folder and folder, so that the file is found where it is.

## What does not change

- Nothing already in the library is moved, and series that are split already stay split. Merging them is a separate step that a person reviews, not part of this change.
- Movies: a film's replacement still goes to the folder Axis names (see "Movies" below). This change only reports what happens.
- No table, column, setting or migration.

## Movies (found, not changed)

A movie brought over in a folder of another name, such as `Hearth 1995 1080p` from Radarr, keeps that folder until its file is replaced. Then:

- An upgrade by an import: `name_film()` names the folder from the title (`axis_import_names_for()`), and `place_film()` makes that folder in the movie's library folder (`target->root_id`, from `movie.root_id` in `resolve()` in `src/modules/movies/axis-movies-import.c`). `retire_list()` moves the old file into the recycle folder, and `retire_sidecars()` moves the subtitles whose names begin with the old file's stem with it. The old folder stays with everything else in it: other subtitles, extras, `.nfo` files and pictures. The movie then has a second folder, and the old one holds no video.
- Delete and search for a replacement, or Delete this file: `axis_import_retire_duplicate()` (`src/import/axis-import-run.c`, called from `retire_ticked()` in `src/import/axis-import-duplicates.c`) moves only the file into the recycle folder. Its subtitles stay in the old folder. The replacement's import has no file to replace, and `place_film()` puts it in the folder Axis names: again a second folder, with the old one keeping the subtitles and extras.
- A lost file (gone from the disk, the index marks it missing) is the same: the replacement goes to the folder Axis names, beside whatever is left of the old folder.

Proposed rule for movies (not built): a film's replacement goes into the folder that holds the film's present file, or, when it has none, the folder that held its last file (the recycle record of the file it replaced, or identification's folder linked to the film), when that folder is directly in a library folder for movies, holds no other title's files, and has a name that is valid UTF-8; the same checks as a series' folder on another disk apply, and the import says which folder it used and why. The file keeps the name Axis gives it. A folder Axis does not use is left as it is, and nothing is moved or merged.

## Impact

- Code: `src/import/axis-import.h` and `src/import/axis-import.c` (`AxisImportTarget`: `folder_root_id`, `folder`, `folder_files`, `folder_others`, `folder_places`, `folder_seasons`, `folder_refused`; `AxisImportSeasonFolder`; the owner's `own_folder()`), `src/import/axis-import-decide.c` (`axis_import_series_folder_name()`), `src/import/axis-import-run.c` (`adopt_folder()`, `elsewhere_refusal()`, `adopted_season()`, `name_unit()`, `finish_units()`), `src/modules/tv/axis-tv-import.c` (`own_folder()`), `src/modules/movies/axis-movies-import.c` (no `own_folder()`).
- Tests: `tests/test-tv.c` (`/tv/own-folder/*`), `tests/test-import-mounts.c` (`/import/mounts/own-folder/*`).
- Docs: `docs/07-add-a-series.md` (Where new episodes go, What can go wrong, Verified), `docs/16-migrate-from-radarr-and-sonarr.md`, `docs/21-use-plex-or-jellyfin-beside-axis.md`.
- Specs: import.
- No migration.
