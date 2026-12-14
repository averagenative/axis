# Tasks

## 1. Two buttons for a removal

- [x] 1.1 `axis_web_title_files_remove_choice()`: exactly one of `keep_files=yes` and `delete_files=yes`; both, neither, another value or `files=`/`files_confirm=` refused with 400.
- [x] 1.2 `axis_web_title_files_remove_buttons()`: the removal's tick, a sentence for each button, **Remove, and keep its files** and **Remove, and delete its N files** (second, dangerous, only when the files can be deleted).
- [x] 1.3 The series' and the movie's removal pages and posts use them; the radio group and the files' tick are gone.
- [x] 1.4 After a removal with files, the list of series (movies) says what became of the files, from the job (`axis_import_title_files_job_get()`), with a link to it; after one without, that the files were not touched and how to delete them.
- [x] 1.5 Tests: `/web/imports/title-files/series`, `/web/imports/title-files/movie`, the removals in `test-web-tv`, `test-web-movies`, `test-web-tv-disk` and `test-web-attention`.
- [x] 1.6 Guides 04, 06 and 07.

## 2. The confirmation pages in cards

- [x] 2.1 **What is deleted: N files (size)**, its list below the folder the heading names; then the confirmation in a card of its own; then **What stays**.
- [x] 2.2 The removal pages and the season's page.
- [x] 2.3 Tests and guides.

## 3. The files on no episode

- [x] 3.1 One rule for a series' files on no episode (`AXIS_TV_NO_EPISODE_WHERE`), used by the series' counts and by the removal.
- [x] 3.2 A series removed with its files takes them, with their subtitles, each re-checked by the job as still tied to the title; the page lists them under their own heading.
- [x] 3.3 A season's page says how many the series has and where to delete them; the series' page links each of them to its file's page.
- [x] 3.4 A series on disk that Axis does not manage: **Delete its files**.
- [x] 3.5 Tests in `tests/test-tv.c` (`/tv/files/no-episode`, `/tv/files/on-disk`) and `tests/test-web-imports.c`; guide 07.

## 4. The job's page in words

- [x] 4.1 A per-kind card on the job's page (`axis_web_jobs_add_describe()`); the raw payload folded for every kind.
- [x] 4.2 The deletion's job writes its outcome into its payload when its run ends.
- [x] 4.3 The card for `import.title_files`: what was asked, what was done, the files, the links.
- [x] 4.4 Tests (`tests/test-web-imports.c`, `/web/imports/title-files/job-page`) and guides 04 and 07.

## 5. Blocked imports picked one by one

- [x] 5.1 A tick box per overridable row, ticked, in one form that wraps the table; **Import the selected anyway**; none ticked refused; no hidden list of ids.
- [x] 5.2 The post takes the ticked ids still blocked and overridable; the notice counts what was left and why (not ticked, cannot be overridden, refused, no longer blocked).
- [x] 5.3 Tests (`tests/test-web-imports.c`, `/web/imports/anyway-all`) and guides 05 and 23.

## 6. Summary notices count episodes

- [ ] 6.1 Distinct episodes, ranges and season packs counted; unknown when they cannot be.
- [ ] 6.2 The true remainder after "and"; a window saved by 1.0.0 still loads.
- [ ] 6.3 Tests and guide 26.
