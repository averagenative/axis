# Design

## Addressing

A file is `(import id, position)`. The position is the file's place in the import's own list (`import_file.position`), which every page that lists files already holds, so no new identifier is made. A position that the import does not have, or a number that is not plain digits (no sign, no leading zero, at most six digits), is a 404. A file of another import cannot be reached by construction: the position is looked up under the import in the address. The page and the stream both read the row `import JOIN import_file WHERE import.id = $1 AND position = $2`.

## Who and what is allowed

Both routes are `AXIS_WEB_ROUTE_ADMIN`. The page and the stream are GET and write nothing, so they need no CSRF token. They are registered by the imports module when it has a preview object (`axis_web_imports_set_preview()`), so a daemon without one has no routes and no link.

`axis_import_play_state_allows()` is the rule: blocked, waiting, partial and dismissed imports, and an imported one only while `files_left` (the test `axis_import_assign_offered()` uses: no removal of the download was asked and no deletion of its folder is due or done). A running import is refused: its files are being moved.

`axis_import_play_file_ok()` is the rule for the file: kind `video`, not a `.vob`, and no folder of its path called `VIDEO_TS`, `BDMV`, `HVDVD_TS` or `AUDIO_TS` (in any case). The pages use the same function to show no link, with the reason for a part of a disc.

## Resolving the path

`axis_import_open_found_why()` is the import's own `axis_import_open_found()` with the reason for a failure. The import uses that function for the files it places, so playing and importing resolve a place the same way:

1. A read guard on the source's volume (`axis_volume_guard_acquire()` with the read intent): it proves the volume is the one recorded.
2. The source's parent through the guard (`axis_volume_guard_open_dir()`, which refuses a symbolic link or an escape), then the source and each folder under it with `openat(O_RDONLY | O_DIRECTORY | O_NOFOLLOW)`, checking the device of the last.
3. The file with `openat(O_RDONLY | O_NOFOLLOW | O_NOCTTY | O_NONBLOCK | O_NOATIME | O_CLOEXEC)` (`O_NOATIME` is dropped when the process may not use it), and checked with `fstat()`: a regular file on the volume's device, the recorded inode and size. Then the modification time, when `import_file.source_mtime_ns` has one.

**Symbolic links are never followed**, the rule of the walk and the import: a link in the file's place, in a folder of its path, or as the download's own folder is refused (403, "a symbolic link ... is where the file should be"). A file that is not regular (a FIFO, a device) is refused the same way; the `O_NONBLOCK` keeps the opening of a FIFO from waiting, and it is cleared once the file is known to be regular.

Failures say what happened: nothing there (404, "The file is not where the import found it any more", after the guard's check that the volume is still the proven one; else 503), or something there that is not the file the import read (409, "The file has changed since the import read it (its size or its time differs) ..."). A file still being downloaded is the usual cause.

## Reading a file a client is writing or seeding

The descriptor is read-only and nothing else is done to it: no lock, no write, no `utimes`. `O_NOATIME` stops the read from updating the access time where the process owns the file. The stream reads with `pread()` as every other stream does.

## Sharing the streaming

`serve()` of `axis-web-preview.c` became `serve_at()` with a position (`-1` for a library file or a trial). The opening on a thread has a third kind, `open_import_file()`, which calls `axis_import_play_open()` and maps its status to the answers above. From there the head, the range, the pieces, the cap (shared: one counter), the stall time-out, the headers and the end of an answer are the library's code. No link for a media player is made for an import's file: the links are signed for a library file or a trial only.

## The page

The page opens the file once (without keeping it) to say whether it is there as the import read it. If it is, it shows the player and the note on whether a browser probably plays it (`axis_preview_playable_note()` with `no_link`, which says to open the file in a media player from where it is on the disk, because there is no link to offer). The import does not store a container or a sound codec, so the note is from the picture's codec and the file's name only. If it is not, the page says why in a notice and shows no player: a gone file gives a page, not an error.

For a series' file the page shows the episodes the owner reads from the file's name (the owner's `match()`, as "Assign by hand" does) and their runtime, beside what was read from the file.

## What was left out

- No download link, and no link for a media player.
- The modification time is checked only for files whose import recorded it (`source_mtime_ns`, set when a file was copied or moved). For the others, the inode and size are the test.
- Nothing was tried in a browser.
