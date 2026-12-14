# Fixes for 1.0.1: removal with files, its pages, its job, blocked imports and summary notices

## Why

The owner found six faults on 1.0.0 on the day it was released:

1. Removing a series "with its files" removed the series and deleted nothing. The page had a choice of two radio buttons and a second tick for the files, and a single **Remove** button: a person who chose the files but did not tick their box, or ticked the box but left the choice on "the series only", got a removal without the files, or a 400, with nothing on the page that followed to say which.
2. The confirmation pages list what is deleted and what stays in one card, and the button comes after the list of what stays, so the last list a person reads before the button is the one that does not go.
3. Removing a series with its files left its files that are on no episode: the files that Identify ties to the series but that hold no episode Axis knows. The series' own page lists them under "Files on disk on no episode".
4. The page of a deletion's job shows its input as raw JSON, and says nothing in words of what was asked or what was done.
5. **Import all anyway** on the Blocked imports card takes every overridable blocked import; a person cannot leave one out.
6. A summary notice of the Webhook notifier counts downloads as episodes ("74 more downloads failed for 74 episodes" when 10 episodes were tried 74 times), and "and N more" counts the episodes kept, not the episodes left out.

## What changes

- **Two buttons, no choice.** `GET /series/<id>/remove` and `GET /films/<id>/remove` lose the radio group and the files' tick. The form has the removal's tick ("Yes, remove this series"), a sentence for each button, and two buttons: **Remove, and keep its files** (`keep_files=yes`, first) and **Remove, and delete its N files** (`delete_files=yes`, second, drawn as dangerous; only when the files can be deleted). The post must carry exactly one of the two, with `yes`; both, neither, another value, or a field of the earlier form (`files=`, `files_confirm=`) is refused with 400 and nothing is removed. After a removal with files the list of series (movies) opens with "Harbour Lights (2024) was removed. Its 3 files are being deleted (they wait in the recycle folder for 2 days).", read from the job, with a link to it; after one without files the notice says the files were not touched, and how to delete them.
- **The confirmation pages in cards.** The removal pages and `GET /series/<id>/season/<n>/delete` show **What is deleted: N files (size)** first, its list short (the path below the folder the heading names), then the confirmation in a card titled for the action, then **What stays**. Nothing that stays is between the list of what goes and the button.
- **The files on no episode go with the series.** A series removed with its files also takes the video files that Identify ties to the series and that are on no episode, by the same rule as the series' page (`AXIS_TV_NO_EPISODE_WHERE`), with their subtitles, every safety rule, and the job's check under lock. The page lists them under "N files of the series that are on no episode". A season's page does not take them, and says how many the series has and where to delete them. A series on disk that Axis does not manage gets **Delete its files** on its page: the same confirmation, for the files Identify ties to it.
- **The job's page in words.** A per-kind card on `/jobs/<id>`: for `import.title_files`, what was asked (the title or the season, how many files, by whom), what was done (moved into the recycle folder on which disk, until when, left and why, gone already, folders removed and kept), the files (at most 50 named), and links to the title's page and to **Recycled duplicates**. The job writes its outcome into its own payload (`outcome`). The raw payload is folded in a `<details>` for every kind.
- **Blocked imports picked one by one.** Each overridable row of the Blocked imports card has a tick box, ticked. The button reads **Import the selected anyway**; none ticked is a 400. The post takes the ticked ids that are still blocked and overridable; the notice counts what was queued and what was left, and why.
- **Summary notices count episodes.** The grouping window counts distinct episodes (`S01E02`, a range `S01E02-E03`, a season pack by its count) and says "74 more downloads failed for 10 episodes"; `episode_count` in the JSON summary is that count, or is left out when it is not known. "and N more" is the true remainder. A window saved by 1.0.0 still loads.
- No migration.

## What does not change

- What the job checks and how it moves a file: one at a time, under lock, into the recycle folder of its disk, never a file with a second name, a link, or a file in a downloads folder.
- Removing without files: the same post (now with `keep_files=yes`), the same removal.
- The job table: no new column; the outcome is a member of the job's payload.

## Impact

- Capabilities: `tv`, `movies`, `import`, `job-ui`, `plugins`.
- Code: `src/web/axis-web-title-files.c` and `.h`, `src/modules/tv/axis-tv-web-files.c`, `src/modules/tv/axis-tv-web.c`, `src/modules/tv/axis-tv-web-view.c`, `src/modules/tv/axis-tv.c`, `src/modules/tv/axis-tv-library.c`, `src/modules/tv/axis-tv-private.h`, `src/modules/movies/axis-movies-web-files.c`, `src/modules/movies/axis-movies-web.c`, `src/modules/movies/axis-movies-web-view.c`, `src/import/axis-import-title-files.c`, `src/import/axis-import.h`, `src/web/axis-web-jobs.c`, `src/web/axis-web-jobs.h`, `src/web/axis-web-jobs-private.h`, `src/web/axis-web-jobs-view.c`, `src/web/axis-web-imports.c`, `src/web/axis-web-imports-pages.c`, `src/axisd/main.c`, `plugins/webhook.c`.
- Tests: `tests/test-web-imports.c`, `tests/test-web-tv.c`, `tests/test-web-movies.c`, `tests/test-web-tv-disk.c`, `tests/test-web-attention.c`, `tests/test-tv.c`, `tests/test-web-jobs.c`, `tests/test-plugin-builtins.c`.
- Documents: `docs/04-find-and-download-a-movie.md`, `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/06-identify-movies-and-series-on-disk.md`, `docs/07-add-a-series.md`, `docs/23-troubleshoot-by-symptom.md`, `docs/26-get-notices-outside-axis.md`.
