# Tasks

## 1. The grab

- [x] 1.1 `AxisAcquireHandPreview.n_holes` and `keeps_text`, filled by the series' `hand_preview()` through `axis_tv_keeps_read()` and `axis_tv_keeps_text()`.
- [x] 1.2 `axis_acquire_grab_stored()`: a one-click grab over files no release may replace by itself goes on when the release fills a part with no file, records each such file as `{"keep": id}` (`axis_acquire_keeps_json()`), and adds the module's sentence to its reason; one that fills nothing new is refused as before.

## 2. The import

- [x] 2.1 The series' `resolve()` reads whether the grab has keep entries (`ImportData.replaces_nothing`); the readers of the ticks never take one for a tick.
- [x] 2.2 `keep_beside()` in `match()`, for every file of such a download: every file of the unit's episodes out of its existing ones; a file with no episode that lacks a file left in the download with its reason; `AxisImportUnit.beside`.
- [x] 2.3 The file's reason and the import's text (the series' history) say which episodes have two files now and that the Duplicates page lists them, a few named and the rest counted.

## 3. The pages

- [x] 3.1 The releases page reads each candidate's episode ids, and what a one-click grab of it fills and keeps.
- [x] 3.2 Beside Grab it anyway (or Grab) on a row and in the box "What you can do": the sentence. A release no click takes: no button, "Only by a manual search" and why, with the link.
- [x] 3.3 The film's page: checked, it offers no button over a protected file already; unchanged.

## 4. Tests

- [x] 4.1 `/tv/anyway/fills-missing-episode`, `/tv/anyway/fills-nothing-new`, `/tv/anyway/pack`, `/tv/anyway/profile-unchanged`, `/tv/anyway/accepted-then-kept`, `/tv/unit/keeps-words`.
- [x] 4.2 `/web/tv/anyway-fills-missing`; `/web/movies/kept-grab-anyway` asserts the film's sentence.
- [x] 4.3 Seen to fail with the keep rule off (the import blocks; with "import anyway" forced the old file is retired) and with the grab's hole test off (the release is sent).

## 5. The review's fixes

- [x] 5.1 A grab that recorded keeps replaces nothing at all at import: every file stays, whatever episodes the grab claimed, and the hole rule applies to every file of the download (findings 1, 2 and 3).
- [x] 5.2 `replaced_files()` reads 201 and sets `replaces_more`; a one-click grab that would leave files in place is refused when there are more, pointing to the manual search (finding 1).
- [x] 5.3 `AxisTvKeeps` counts and names every episode with a file; the import's note says "its file was not replaced" of the episodes it names (finding 2).
- [x] 5.4 The releases page says "Grab this one, which shows what it replaces" (finding 4).
- [x] 5.5 `/tv/anyway/profile-unchanged` uses a release the profile rejects and asserts the click's path; `/tv/anyway/accepted-then-kept` asserts the old file by its id; new `/tv/anyway/more-files-than-read`, `/tv/anyway/file-arrives-after-grab`, `/tv/anyway/profile-keeps-every-file` and `/tv/anyway/unclaimed-episode`, each seen to fail with the fix off (finding 5).

## 6. Records

- [x] 6.1 Spec deltas for tv and import; `openspec/project.md` (Better releases, Series, Grab by force and Duplicates); `docs/07-add-a-series.md`.
