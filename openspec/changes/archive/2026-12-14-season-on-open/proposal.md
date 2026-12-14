# A season's episodes when it is opened

## Why

A series' page (`GET /series/<id>`) read the facts of every episode of every season and drew every one of them, each with three or four forms, though only one season is open when the page arrives. On a made-up series of 26 seasons and 1,570 episodes the first view was 3,026,044 bytes, 48,690 tags, 1,570 episode rows and 4,798 forms, and took 763 ms in the debug build; the page's live fragment, which it fetches on every change of its series, was 1,515,889 bytes and read the same 1,570 episodes again. A long-running series in a real library is of that size.

## What changes

- **The first view reads the seasons as counts.** The page reads the series and, in one statement grouped by season, the counts it shows: the series' header ("76 of 79 aired episodes in the library"), its state and reason, and each season's heading (monitored or not, "56 of 60 episodes in the library, 4 wanted"). One more statement counts, by season, the gone episodes, those a change of numbering kept, the held ones and the downloads. Each state is still derived by the one rule (`axis_tv_episode_derive_attention()`), from the facts a state depends on, as the TV list and Wanted do.
- **One season's rows.** The page reads the episodes of the one season it opens, and no others. The season it opens is unchanged: the one `?season=N` names, else the latest (never the specials). New: `?episode=ID` opens the season that holds that episode, and a post that comes back to an episode's row opens that row's season when the redirect does not name one.
- **A closed season is fetched when it is opened.** Each closed season's `<details>` has its heading as before, and an `hx-get` to `GET /series/<id>/season/<n>` with `hx-trigger="toggle once"`, `hx-target="find .season-body"` and `hx-swap="outerHTML"`: the first time a person opens it, its body (its line, its buttons, its rows) takes the place of a plain link, "Show the episodes of season N" ("Show the specials" for season 0), to `/series/<id>?season=N#season-N`, which a browser without scripts follows. The new route answers the season's body to htmx, the page with that season open (a redirect) to anything else, and 404 for a series or season that is not there. These are attributes of the htmx library the pages already load; no script is added.
- **The live fragment draws the seasons the page has.** Each drawn season's body holds a hidden field `open=N` of the class `season-shown`; the page's probe includes them (`hx-include=".season-shown"`, with an empty one of its own). `GET /series/<id>/activity` reads the episodes of the seasons named, once each, at most 1,000, and draws the series' line and those seasons' lines; a closed season's lines wait until it is opened. A season opened since the page loaded stays open and current.
- **What needs attention is read in a bound.** The page reads the facts of at most 100 (`AXIS_TV_ATTENTION_READ`) of the episodes that need attention, the first by season and number, to name them and their reasons; the count in the lead ("102 episodes need attention.") is the exact one from the counts, and the episodes not read are counted in "And 2 more episodes:" with the link to every episode that needs attention. The box already showed at most three reasons and four episodes of each.
- **The anime card** reads the places of the listed episodes (season, number, absolute number) and nothing more; **the card of episodes a change of numbering kept** reads those episodes alone, and only when the counts say there are some.
- No migration. The statements use the indexes there are (`series_episode_number`).

## What does not change

- The other users of the statements changed: the TV list, Wanted, the dashboard's figures and the series list keep their statement (`classes`), byte for byte; the page's statement is a second one from the same text (`classes-by-season`).
- Every count, sentence and state on the page, which the tests check against the ones derived from every episode's facts.
- The anchors and the post redirects (`?season=N#episode-ID` and the notice in the row), the season-level buttons, the history, the cards below.

## Impact

- Capabilities: `tv` (a series' page).
- Code: `src/modules/tv/axis-tv-store.c` (the counts by season, the facts by season, the episodes a change of numbering kept, the places), `src/modules/tv/axis-tv.c`, `src/modules/tv/axis-tv.h`, `src/modules/tv/axis-tv-private.h`, `src/modules/tv/axis-tv-web-view.c` (the page, the season route, the fragment), `src/modules/tv/axis-tv-web-status.c` and `src/modules/tv/axis-tv-web.c` (the lines and the attention box from counts).
- Tests: `tests/test-web-tv-scale.c` (`/web/tv-scale/series-seasons`, `/web/tv-scale/figures-as-derived`), `tests/test-web-tv.c`.
- Documents: `docs/07-add-a-series.md`.
- Behaviour that differs for a person: the browser's find (Ctrl+F) finds only the episodes of the seasons that are open, or were opened; a closed season's line does not change by itself until it is opened; a closed season shows its rows a moment after it is opened; `?episode=ID` opens its season.
