## Why
A person who set up a conversion run could not find it again, nor what it
was set to do: that is on the run's own page, and the dashboard showed only a
running or paused run, as a line under "Running now", and never one that was
set up and not started.

## What Changes
- A card **Conversion runs** on the dashboard, for administrators, while at
  least one run is not finished: for up to three runs, its state and why it
  waits, what it was set to do, its progress, the space it saved, and the file
  converted now, with a button that opens the run.
- The card takes the place of the run's line under "Running now".
- The run's page and the card make their words with the same functions. A run
  that has not started says that trials or replacements are chosen when it is
  started, where its page said "Trials".
- The Conversions page links to each run that is not finished.

## Impact
- Code: `src/web/axis-web-conversion-runs.c`, `src/web/axis-web-dashboard.c`,
  `src/web/axis-web-conversions.c`, `src/transcode/axis-conversion-run-read.c`,
  `data/web/axis.css`.
- No migration, no new route, no action on the dashboard.
