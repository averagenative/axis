# Tasks

## 1. The grab

- [x] 1.1 `AxisAcquireHandPreview.n_holes` and `keeps_text`, filled by the series' `hand_preview()` through `axis_tv_keeps_read()` and `axis_tv_keeps_text()`.
- [x] 1.2 `axis_acquire_grab_stored()`: a one-click grab over files no release may replace by itself goes on when the release fills a part with no file, records each such file as `{"keep": id}` (`axis_acquire_keeps_json()`), and adds the module's sentence to its reason; one that fills nothing new is refused as before.

## 2. The import

- [x] 2.1 The series' `resolve()` reads the grab's keep entries (`ImportData.stays`); the readers of the ticks never take one for a tick.
- [x] 2.2 `keep_beside()` in `match()`: the recorded files out of the unit's existing ones; a file with no episode that lacks a file left in the download with its reason; `AxisImportUnit.beside`.
- [x] 2.3 The file's reason and the import's text (the series' history) say which episodes have two files now and that the Duplicates page lists them, a few named and the rest counted.

## 3. The pages

- [x] 3.1 The releases page reads each candidate's episode ids, and what a one-click grab of it fills and keeps.
- [x] 3.2 Beside Grab it anyway (or Grab) on a row and in the box "What you can do": the sentence. A release no click takes: no button, "Only by a manual search" and why, with the link.
- [x] 3.3 The film's page: checked, it offers no button over a protected file already; unchanged.

## 4. Tests

- [x] 4.1 `/tv/anyway/fills-missing-episode`, `/tv/anyway/fills-nothing-new`, `/tv/anyway/pack`, `/tv/anyway/profile-unchanged`, `/tv/anyway/accepted-then-kept`, `/tv/unit/keeps-words`.
- [x] 4.2 `/web/tv/anyway-fills-missing`; `/web/movies/kept-grab-anyway` asserts the film's sentence.
- [x] 4.3 Seen to fail with the keep rule off (the import blocks; with "import anyway" forced the old file is retired) and with the grab's hole test off (the release is sent).

## 5. Records

- [x] 5.1 Spec deltas for tv and import; `openspec/project.md` (Better releases, Series, Grab by force and Duplicates); `docs/07-add-a-series.md`.
