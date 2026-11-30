# Conversion runs: standing runs that take newly imported files

## Why

A conversion run is a snapshot. Its list holds the files of its scope when it was made, and it finishes when they are done. A library keeps growing: every movie or episode Axis imports after the run arrives in the codec it was downloaded in, and an administrator who wants the whole library in the efficient codec has to plan a new run every few weeks and read a list that is mostly files left out as converted already. Item 20 of the 1.0 list.

## What changes

- **Standing is chosen when a run is planned**, with the tick **Keep this run standing: convert the files that arrive later too**, off by default. Only with a proven profile version that is its profile's current one: a standing run converts files that no person looks at first, so it replaces originals once it is started, and a start with trials is refused. It can be switched off at any time (**Switch standing off**): the run then takes no new file and ends when its list is done. It is never switched on afterwards, and an ordinary run never stands: a new standing run is planned instead, and its list leaves out what the first converted.
- **A standing run done with its list waits for new files** (state **Waiting for new files**) rather than finishing. It asks the workers for nothing. A job looks for new files every 15 minutes and when an import has placed files.
- **New files are decided as the list's files are**, by the same code: already efficient, HDR kinds, pinned or hard-linked, kept by hand, the minimum saving on the corrected estimate, remembered as converted or not worth it with the version. Each file is decided once: a file taken out of the list stays out, and a file left out is not looked at again. Files kept by hand are left out of the new files even in a run with **Also convert files Axis keeps**: that choice covers the files kept when it was made.
- **A new file settles first.** It is not decided while its import is open, while another import that replaces it is open, while a file its import replaced is in the recycle folder (a person can put it back), while a rename by hand of it is not recorded, while another conversion of it is in flight, before it is probed, before identification has looked at it (a TV file), or sooner than **Before a standing run takes a new file, wait** (`convert.run_quiet`, a day by default) after it was linked or found.
- **Where a new file goes**: after every file of the list. An episode of a series in the list joins that series; other files make new movies and series after those there are, ranked among themselves in the run's order. The places are stored, so the order holds across a restart.
- **One standing run takes the new files of each kind of library folder** (movie, TV, other video). A second one is refused, and the database refuses it too.
- **The run's page** says that the run stands, when it last looked for new files, how many it added, how many wait for their quiet period (and when the first may be taken) and how many for something else, and how many files it took since its list was made and converted. A file added later says when. The list of runs marks standing runs.
- **Needs attention**: conversion work held after a restart counts a standing run that waits for new files; a run that paused itself because its version cannot replace any more says that a new run with the current version takes over.
- **Caps and limits are the run's**: files at once, the caps (counting the files added later), the time budget and the hours apply as to any run; a standing run finishes when a cap is reached or its time budget is used up. Pausing, resuming and cancelling are as for any run. One run runs at a time; a standing run waiting for new files is not running, and goes on with its new files when no other run is.

Migration `0095` adds standing and what its looks found to the run, the state "idle", and when an entry was added to the entry. Every run there was is not standing.

## Impact

- Capabilities: `conversion-runs`.
- Code: `src/transcode/axis-conversion-run.h`, `axis-conversion-run.c`, `axis-conversion-run-list.c`, `axis-conversion-run-step.c`, `axis-conversion-run-read.c`, `axis-conversion.c`, `axis-conversion.h`; `src/web/axis-web-conversion-runs.c`, `axis-web-conversions.c`; `src/import/axis-import.h`, `axis-import.c`, `axis-import-private.h`, `axis-import-run.c`; `src/axisd/main.c`.
- Database: `data/migrations/0095_standing_conversion_runs.sql`, `data/schema-manifest.txt`.
- Tests: `tests/test-conversion-runs.c`, `tests/test-web-conversion-runs.c`, `tests/test-db-migrate.c`.
- Documents: `docs/10-convert-a-whole-library.md`, `openspec/project.md`.
- Not run: no standing run has taken a real import, and its page has not been looked at in a browser.
