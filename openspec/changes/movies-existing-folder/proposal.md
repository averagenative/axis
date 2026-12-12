# A film's replacement goes into its own folder on disk

## Why

A movie on disk in a folder of another name, such as `Hearth 1995 Remastered` from Radarr, got its replacement file in the folder Axis names, such as `Hearth (1995) {tmdb-6001}`. The movie then had two folders: the old one kept its subtitles, extras, `.nfo` files and pictures but no video, and the new one held the video. The proposal of `series-existing-folder` found this for upgrades, for Delete and search for a replacement, for Delete this file and for a lost file, and proposed a rule. The owner decided that rule: a film's replacement goes into the film's existing folder.

## What changes

- Before a film's import places its file, the Movies module finds the film's own folder:
  1. the folder that holds the film's present video file (`movie_file` joined to `library_file`, state `present`); with files in several folders, the one with the most of them, then by the series' order (the one not in Axis's own name form when exactly one is not, the newest file, the lowest library folder, the name byte by byte);
  2. when the film has no present file, the folder that held its last one: the newest of the recycle records of its files (a file an import replaced, or one a person deleted with Delete this file or Delete and search for a replacement) and of its files a scan found missing; else the folder identification linked to the film.
- That folder is used only when it is directly in a library folder for movies (a file directly in the library folder gives no folder), holds no other title's present file and is not linked by identification to another title, carries no other title's identifier in its name, and has a name that is valid UTF-8 and can be written exactly. Otherwise the file goes to the folder Axis names, as before, and the import says why in one sentence.
- The core uses the machinery of `series-existing-folder` for films: the choice is made once the run holds the film and before it opens its library folder, so the write guard, read-only storage and disks, the room for a copy and the free-space floor, a rename or hard link before a copy, "Never copy", a rename that never replaces a name, and one copy per place all apply to the folder chosen. A folder in another library folder for movies (another disk) gets the same checks as a series' folder there. A folder that is gone is not made again, and a symbolic link is not used.
- The file keeps the name Axis gives it. Only the folder is the film's own.
- The import says which folder it used and why in one sentence, on its page and in the movie's history, for example "Imported into the movie's own folder Hearth 1995 Remastered, the folder of its file on disk." Nothing is said when the film has no folder yet, or when its folder is the one Axis names.
- A rerun of an import that placed or recorded a file finishes in the same library folder and folder, whatever the film's files say then.
- Plugins: `import.name` gets the folder the file goes into (the film's own folder when it is used) in `folder`.

## What does not change

- Axis replaces no file by itself: this change decides only where a replacement that happens anyway goes ("No upgrades, ever").
- Nothing already in the library is moved, merged or renamed, and a movie that is split already stays split.
- A module without `own_folder()` places films in the folder Axis names, as before.
- No table, column, setting or migration.

## Impact

- Code: `src/import/axis-import.h` (`AxisImportFolderFrom`, `AxisImportTarget.folder_from`, `axis_import_film_folder_name()`), `src/import/axis-import-decide.c`, `src/import/axis-import-run.c` (`choose_place()`, `folder_refusal()`, `elsewhere_refusal()`, `elsewhere_full()`, `set_owner()`, `name_film()`, `finish()`), `src/modules/movies/axis-movies-import.c` (`own_folder()`, `last_folder()`).
- Tests: `tests/test-import.c` (`/import/own-folder/*`, `/import/upgrade-of-a-brought-file`), `tests/test-import-mounts.c` (`/import/mounts/film-own-folder/*`).
- Docs: `docs/04-find-and-download-a-movie.md`, `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/16-migrate-from-radarr-and-sonarr.md`, `docs/21-use-plex-or-jellyfin-beside-axis.md`, `docs/PLUGIN-EVENTS.md`, `openspec/project.md` (known limits).
- Specs: import.
- No migration.
