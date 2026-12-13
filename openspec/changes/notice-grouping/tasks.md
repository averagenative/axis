# Tasks: notices that say what failed, grouped by title

One slice. Tests use a real database, a local server, the tests' own clock and made-up titles only (The Lantern Keepers).

## 1. Why a download failed

- [x] 1.1 `src/download/axis-download-words.[ch]`: `axis_download_failure_words()` (the plain sentence and the kind) and `axis_download_text_without_addresses()`.
- [x] 1.2 `src/download/axis-download-track.c`: a failure is recorded in the plain words, with its kind in `download.failure`; `src/acquire/axis-acquire-follow.c` and `src/web/axis-web-downloads-pages.c` show the same words.
- [x] 1.3 Migration `20261213194955_notice_grouping.sql`: `download.failure` and its check.

## 2. What a notice names

- [x] 2.1 The migration: `plugin_series_missing()`, `plugin_grab_facts()`, `plugin_import_facts()`, and the grab, download, import and file triggers with the new fields.
- [x] 2.2 `src/plugin/axis-plugin-catalogue.c` and `docs/PLUGIN-EVENTS.md`: the new fields, what counts as by hand, and the kinds of failure.

## 3. The tick

- [x] 3.1 `src/plugin/include/axis-plugin.h`: `tick`, appended; `src/plugin/axis-plugin-deliver.c`: called about every 30 seconds and at the start; `axis_plugin_manager_tick()` for the tests.
- [x] 3.2 The other built-in plugins and the examples set the new member; `tests/plugins/test-all.c` keeps a description shorter than the first version's.

## 4. The Webhook notifier

- [x] 4.1 The line of a grab, a download or an import: the episodes, the release, why, what Axis does, and the link.
- [x] 4.2 The three settings of each destination, and grouping by title in the plugin's store, sent by `tick()`.
- [x] 4.3 The JSON summary.
- [x] 4.4 The migration sets **By title** on the destinations in use.

## 5. The Notices page

- [x] 5.1 `src/web/axis-web-notify.c`: the three settings on a destination's form, their checks, and how each destination groups in its row.

## 6. Tests

- [x] 6.1 `tests/test-download-words.c`: SABnzbd's texts, a torrent client's and none, and a text that Axis does not know, without its addresses; idempotent.
- [x] 6.2 `tests/test-plugin-builtins.c`, `/plugin-builtins/webhook/group/*`: the line and its link, by hand at once, the first at once and the next held, the quiet time, the longest wait, a summary of one, a restart, Off, what is never held, the JSON summary, a series' imports.
- [x] 6.3 `tests/test-plugin-events.c`, `/plugin-events/notice-facts`: the fields of a failed download, a grab and an import, for a series and a movie, by hand and not; the search that adding a movie starts is by hand for 15 minutes, and the search that adding a series starts is not.
- [x] 6.4 `tests/test-web-notify.c`, `/web-notify/grouping`; `tests/test-db-migrate.c`, `/db/migrate/notice-grouping`; `tests/test-download-sabnzbd.c` and `tests/fuzz/fuzz-download-sabnzbd.c` for the plain words.

## 7. Documentation

- [x] 7.1 `docs/26-get-notices-outside-axis.md`: the line of a grab, a download or an import, "Group repeated events", the JSON summary, what can go wrong, and the **Verified** note.
- [x] 7.2 `docs/PLUGIN-API.md` (`tick`), `docs/28-write-a-plugin.md` (the samples), `openspec/project.md` (the roadmap row and the known limits).
