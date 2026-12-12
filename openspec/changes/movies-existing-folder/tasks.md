# Tasks

The rule the owner decided after `series-existing-folder` reported what happens to movies.

## 0. Research (done)

- [x] 0.1 Where a film's folder is decided today: `name_film()` names it with `axis_import_names_for()`, `place_film()` makes it in the film's library folder (`target->root_id`, from `movie.root_id` in `resolve()`), and `retire_list()` and `retire_sidecars()` move the old file and its own subtitles to the recycle folder.
- [x] 0.2 The film's present files: `movie_file` joined to `library_file`, state `present`.
- [x] 0.3 The film's last file: `import_recycle` keeps the path of every file retired (`original_path`, from the volume's top), with `import_id` for an import's upgrade and `owner_module`, `owner_id` for a person's deletion (`retire_ticked()`, `axis_import_retire_duplicate()`); records are not deleted once kept. A lost file stays linked in `movie_file` with `library_file` state `suspected` or `missing`. `library_identity` links folders to titles. No new table or column is needed.

## 1. Choosing the film's folder (done; the design is in design.md)

- [x] 1.1 The core runs `choose_place()` for every owner with `own_folder()`, with the film's media type and words; `set_owner()` keeps the film's library folder until a file is placed.
- [x] 1.2 `own_folder()` for movies: present files grouped by library folder and folder; directly in a library folder for movies; not shared, no other title's identifier, a name written exactly; the series' order.
- [x] 1.3 No present file: the newest recycle record of a video or missing file of the film, else the folder identification linked to it.
- [x] 1.4 `name_film()` uses the recorded name; the file keeps Axis's name; `import.name` gets that folder.
- [x] 1.5 The sentence on the import's page and in the movie's history (`finish()`).

## 2. Tests (done)

- [x] 2.1 `tests/test-import.c`, `/import/own-folder/*`: present, axis-named, axis-named-shared, loose, nested, shared, shared-identified, foreign-id, not-utf8, recycled, recycled-by-import, missing, identified, gone, other-root, not-movies, two-places, rerun; `/import/plugin/name/own-folder`; `/import/upgrade-of-a-brought-file` now expects the old folder.
- [x] 2.2 `tests/test-import-mounts.c`, `/import/mounts/film-own-folder/*`: other-disk, read-only, offline, full, would-copy, not-movies, in-flight, none.

## 3. Spec and docs (done)

- [x] 3.1 import spec: the naming requirement says when the film's own folder is used; a new requirement for the film's own folder.
- [x] 3.2 `docs/04-find-and-download-a-movie.md` (Where the movie's file goes, What can go wrong, Verified), `docs/05-imports-leftovers-and-cleanup-jobs.md` (Delete a file, Replace a missing file), `docs/16-migrate-from-radarr-and-sonarr.md`, `docs/21-use-plex-or-jellyfin-beside-axis.md`, `docs/PLUGIN-EVENTS.md` (`import.started`, `import.name`).
- [x] 3.3 `openspec/project.md`: the known limit "Movies are not changed" is gone; the film's limits are said.

## 4. Checks (done)

- [x] 4.1 `openspec validate movies-existing-folder --strict`.
- [x] 4.2 `make check-documents`, `make check-made-up`.
- [x] 4.3 test-import, test-import-mounts, test-tv, test-plugin-events, test-movies, test-import-disc, test-import-name, test-web-imports, test-web-attention, test-web-arr.
