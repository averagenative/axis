# Tasks

## 1. Store

- [x] 1.1 Count a series' episodes by class and season in one statement from the same text as the list's (`classes-by-season`), and derive each class's state with the one rule.
- [x] 1.2 Count by season the gone episodes, those a change of numbering kept, the held ones and the downloads, and whether each season is monitored (`season-facts`).
- [x] 1.3 Read the facts of at most `AXIS_TV_ATTENTION_READ` episodes that need attention, the first by season and number.
- [x] 1.4 Read the episodes of named seasons, the gone episodes a change of numbering kept, an episode's season, and the places of the listed episodes.

## 2. Page

- [x] 2.1 Draw every season's heading from the counts; the open season's body with its rows; a closed season with `hx-get`, `hx-trigger="toggle once"`, `hx-target`, `hx-swap` and a link for a browser without scripts.
- [x] 2.2 Open the season `?season=N` names, else the one that holds `?episode=ID` or the row a post came back to, else the latest.
- [x] 2.3 `GET /series/:id/season/:number`: the season's body to htmx, a redirect to the page with it open otherwise, 404 for a series or season that is not there.
- [x] 2.4 The probe sends the seasons the page has (`open=N`); the fragment reads and draws those alone.
- [x] 2.5 The series' line, the trigger, the facts card, the start page and the notices from the counts; the attention box's lead and its "more" line from the exact count.

## 3. Tests

- [x] 3.1 On a made-up series of 26 seasons and 1,570 episodes: the first view has the open season's 60 rows and no other's, reads at most the open season's and the attention episodes' facts; the season route answers one season's rows to an administrator and to a viewer; a redirect without htmx; 404 for a season or series that is not there; `?season=N`, `?episode=ID`, the specials; the fragment reads the seasons named; more episodes need attention than are read (`/web/tv-scale/series-seasons`).
- [x] 3.2 The counts by season, the gone, kept, held and downloading counts, and the summary agree with those derived from every episode's facts for every series of the varied library (`/web/tv-scale/figures-as-derived`).
- [x] 3.3 The series page's tests: the first view, the no-script links, `?season=1`, `?season=0`, `?season=7`, `?episode=ID`, the season route for an administrator and a viewer, the redirect, a post that comes back to a row of a season that is not the latest (`/web/tv/pages`, `/web/tv/activity`, `/web/tv/repeated-clicks`).

## 4. Documents

- [x] 4.1 `docs/07-add-a-series.md`: which season opens, how a folded season loads, the links, the browser's find, the live lines, two rows of what can go wrong, and the Verified note.
