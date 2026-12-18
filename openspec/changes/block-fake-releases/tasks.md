# Tasks: block fake releases

## 1. Build

- [x] 1.1 `src/import/axis-import-name.c` and `.h`: the one list of the extensions of programs, scripts and shortcuts, with why each is on it; `axis_import_program_kind()` and `axis_import_is_program()` read the last extension without regard to case, after any dots and spaces at the end of the name.
- [x] 1.2 `src/import/axis-import-run.c`: `fake_program()` holds the rule: a program makes a download a fake only when nothing would be imported (rule 1, after the decision, `program_after_decision()`), the program is larger than `AXIS_IMPORT_PROGRAM_LARGE` (16 MiB, rule 2) or its name carries the release's or the title's name (rule 3, `program_carries_name()`, with the import's own release parser and title key); rules 2 and 3 are checked after the walk, before discs, probes and decisions. A fake ends the import dismissed, reason `fake_release`, every file recorded with why and the rule named, in one statement that requires a running import with nothing placed; the hook step `fake_release` before it; blocked for a person when there is no grab of Axis's or something was placed. Any other program is left alone: never imported, its row says "NAME: a program, not imported" (`programs_left_alone()`).
- [x] 1.3 `src/acquire/axis-acquire-follow.c`: `handle_fakes()` gives up on the open grab whose download's latest import ended so, through `axis_acquire_handle_failure()` with the close reason and blocklist reason `fake`, removal with the files, and a search as after a failed download; `retry_removals()` asks again for a fake's completed download and queues its search once the removal is done; the history kind `blocklisted`.
- [x] 1.4 `src/acquire/axis-acquire.c` and `.h`: a `fake` entry matches the same name from any indexer; its words; `AXIS_ACQUIRE_HAND_FAILED_SQL` takes `fake`.
- [x] 1.5 Migration `fake_releases`: the check constraints of `movie_blocklist`, `series_blocklist`, `book_blocklist` (reason) and `movie_grab`, `series_grab`, `book_grab` (close reason) take `fake`; the three partial indexes of grabs by hand that failed are made again with it; `data/schema-manifest.txt` written again.
- [x] 1.6 Pages: the badge "Fake release" on the import's page and the list of imports; the download's line under "Finished lately"; the origin "Fake release" on the blocklists of movies and series, the words on a book's; the grab's end words; a request's last grab that was a fake reads as a failed download.

## 2. Documentation

- [x] 2.1 The guide pages on blocked imports and leftovers, troubleshooting by symptom, the blocklist, and the Books pages on downloads.
- [x] 2.2 `openspec/project.md`, Known limits: what the check does not see (archives nobody unpacked, the folders the import leaves out), and that no file list is read before the import.

## 3. Tests

- [x] 3.1 `tests/test-import-name.c`, `/import/name/programs`: every listed extension in any case, double extensions, dots and spaces at the end; video, subtitle, notes, archives, disc images and every book format not caught.
- [x] 3.2 `tests/test-import.c`, `/import/fake-release/torrent`: blocked by hash and name, removed with its files, nothing imported, grab closed, search queued, history once.
- [x] 3.10 `tests/test-import.c`, `/import/fake-release/marker-*`, `rule-*` and `lure`; `tests/test-tv.c`, `/tv/import/program-marker` and `/tv/import/program-lure`; `tests/test-books.c`, `/books/import/program-marker`: a small unrelated program (RARBG's dummy, `www.example.com`, one of exactly 16 MiB) beside a good file is left alone, and each of the three rules makes a fake. `tests/test-web-attention.c`, `/web-attention/n3/hand-grabs-fake`: a hand-chosen fake is named as one.
- [x] 3.3 `tests/test-import.c`, `/import/fake-release/usenet`: a program in a folder, behind a double extension, in capitals, two folders down.
- [x] 3.4 `tests/test-import.c`, `/import/fake-release/not-caught`: what real releases carry is imported.
- [x] 3.5 `tests/test-import.c`, `/import/fake-release/restart`: a run stopped before the end, and a client that does not answer at first: blocked, removed and searched once.
- [x] 3.6 `tests/test-import.c`, `/import/fake-release/by-hand` and `/import/fake-release/blocklist-match`.
- [x] 3.7 `tests/test-tv.c`, `/tv/import/fake-release`: the series case, and the next search refuses the fake from another indexer.
- [x] 3.8 `tests/test-books.c`, `/books/import/fake-release` and `/books/import/fake-release-not-caught`.
- [x] 3.9 `tests/test-web-imports.c`, `/web/imports/fake-release`: the badge, the list, and the Downloads line for an administrator and a viewer.
