# Play a file of a download from its import's page

## Why

An import is blocked, for example because "the file runs 23 min; S11E14 runs 11 min". It is probably a double episode, and playing the file settles the question in seconds. Today the owner has to find the download's folder on a disk and open the file with another program, then come back and decide.

## What changes

- Each video file in an import's **Files in the download** table, and in the list of **Assign by hand**, has a **Play** link, for an administrator, while the import's files are where it recorded them: blocked, waiting, partly imported and dismissed imports, and an imported one with its files left (the same test as "Assign by hand" uses).
- `GET /imports/:id/files/:position/play` is the page: the import, the file, what the import read from it (its runtime, picture size and codec), the player, and a link back. For a series' file it shows the episodes Axis reads from the file's name and the runtime they should have, beside the file's.
- `GET /imports/:id/files/:position/stream` is the file's bytes, answered by the same code as the library's players (`axis-web-preview.c`): byte ranges, the cap of 8 answers at once shared with them, the stall time-out, the headers, and no caching.
- The file is named by the import's number and its position in the import's own list, never by a path. The import module opens it as the import does (`axis_import_play_open()`): the source's volume through a read guard, every folder with `O_NOFOLLOW`, the file with `O_RDONLY | O_NOFOLLOW | O_CLOEXEC`, a regular file with the inode and size the import recorded (and the modification time when it recorded one).
- A part of a disc (`.vob`, or a file in `VIDEO_TS`, `BDMV` or the like) and a file that is not a video show no link; a disc's part says why.
- Nothing is converted, and no link for a media player or download link is added for these files.

## What does not change

- The library's and trials' players, their links for a media player, their routes and who may use them.
- The decision an import makes, and nothing is written when a file is played.

## Impact

- Capability: `file-preview`.
- Code: `src/import/axis-import-play.c` (new), `axis-import-walk.c` (`axis_import_open_found_why()`), `src/web/axis-web-imports-play.c` (new), `axis-web-imports-pages.c`, `axis-web-imports-assign.c`, `axis-web-preview.c` (the route and the opening), `axis-web-preview-pages.c`, `axis-web-preview-parse.c`, `src/axisd/main.c`.
- Tests: `tests/test-web-imports.c` (`/web/imports/play/*`), `tests/test-web-preview-unit.c`.
- Docs: `docs/05-imports-leftovers-and-cleanup-jobs.md`, `openspec/project.md`.
- No migration: the import's own records (`import_file.position`, `size`, `inode`, `source_mtime_ns`) are enough.
