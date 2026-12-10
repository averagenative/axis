# Tasks

## 1. The import module

- [x] 1.1 `axis_import_open_found_why()` in `axis-import-walk.c`: the import's own opening, saying whether the file is gone, changed, or a link or other thing is in the way; `axis_import_open_found()` is that function.
- [x] 1.2 `axis_import_play_open()`, `axis_import_play_state_allows()` and `axis_import_play_file_ok()` in `axis-import-play.c`; the series' episodes and runtime read as "Assign by hand" reads them.

## 2. The stream

- [x] 2.1 `GET /imports/:id/files/:position/stream` (`AXIS_WEB_ROUTE_ADMIN`) and `open_import_file()` in `axis-web-preview.c`, through the same `serve_at()`, cap and answer.
- [x] 2.2 `axis_web_preview_set_import()`, and the module's `axis_web_imports_set_preview()` called by the daemon.

## 3. The pages

- [x] 3.1 The Play link beside each video file on the import's page and on "Assign by hand"; none for a viewer, a non-video, or an import whose files are not left; a part of a disc says why.
- [x] 3.2 `GET /imports/:id/files/:position/play`: the file, what was read from it, the episode and its runtime, the player and its note, a link back; a notice instead of the player when the file cannot be played.
- [x] 3.3 `AxisPreviewMedia.no_link`: the note says to open the file in a media player.

## 4. Tests (`tests/test-web-imports.c`, `tests/test-web-preview-unit.c`)

- [x] 4.1 Play link for a blocked import's videos and not a subtitle; waiting; imported with and without files left; not for a viewer.
- [x] 4.2 The bytes, whole and by range, and the headers; the page's content.
- [x] 4.3 A viewer and nobody refused; another import's position, none, a path or a number with a leading zero. Seen to fail with the stream route not an administrator's.
- [x] 4.4 A file changed (size, inode, recorded time).
- [x] 4.5 A symbolic link as the file, as the download's folder, as a folder inside it; a FIFO. Seen to fail with `O_NOFOLLOW` taken out.
- [x] 4.6 A file gone; a part of a disc; the cap shared with a library file; a series' double episode on the import's page, the by-hand page and the player page.

## 5. Records

- [x] 5.1 `docs/05-imports-leftovers-and-cleanup-jobs.md`, `openspec/project.md`.
