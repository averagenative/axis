# Stop monitoring many at once, from Wanted

## Why

A person who no longer wants Axis to look for titles that need attention (old films no indexer has, a series' early episodes nobody releases) has to open each one and clear its monitoring. With dozens that is dozens of pages. And for a film, clearing its monitoring did not end its need for attention: a film's attention ignored whether it is monitored, so the list kept it.

## What changes

- **Movies, Wanted, Needs attention**: a row under the tabs names each reason with its count, each a link to `/films/wanted?state=attention&reason=<kind>`. For an administrator the list is one form: a tick box on each row that not monitoring puts right, and the button "Stop monitoring the selected". With a reason chosen, a second button "Stop monitoring all N that need attention for this reason" takes every film the page listed (N, at most 500).
- **TV, Wanted, Needs attention and Waiting for Grab this one**: the same, by episode, with a filter by series (`&series=<id>`, reached from the series' page; the list then names the series and links back to every series, and draws no list of every series, which on a large library would outweigh the page's rows) as well. The second button takes every episode the filter lists on every page, at most 500; on Waiting for Grab this one it is there without a reason (the tab is one). A series' page whose episodes need attention links an administrator to that series' list.
- **The post** (`POST /films/wanted/unmonitor`, `POST /series/wanted/unmonitor`, an administrator's, with the CSRF check): the ids are the ticked rows (`pick_<id>`) or the list the page carried (`all`), at most 500, each once. Each is looked at again: it is changed only when it still needs attention for a reason that not monitoring it ends (for the second button, the same reason). The change is the title's own: for a film the edit's transaction (`axis_movies_set_monitored()`, the history line "Changed by NAME: not monitored."), for an episode `axis_tv_set_episode_monitored()` (the series' history, "S01E02 not monitored by NAME."). The answer is a redirect back to the list with the counts, and the list says how many were changed and how many were left and why (no longer needed attention, needs attention for another reason now, in flight, removed since the page was shown, could not be changed). The Needs attention count follows (`axis_web_attention_titles_changed()`).
- **A film that is not monitored no longer needs attention for a reason about finding it** (no destination, a profile that cannot be used, what its last search found), as an episode that is not monitored: it is Wanted, "Not monitored". What is in flight (a blocked import, a download left at its client) still needs attention, and its row has no tick box.

## What does not change

- What a title that is monitored needs attention for, and the single forms on the film's and the series' pages.
- No hand-written script: tick boxes and buttons of a plain form; the filters are links and a GET form.

## Impact

- Capabilities: `movies` (modified: "A film that needs attention says why and where"; added: "Many films stop being monitored at once from Wanted"), `tv` (added: "Many episodes stop being monitored at once from Wanted").
- Code: `src/web/axis-web-unmonitor.{c,h}` (new: the tick box, what a post names, the counts and the notice, the buttons), `src/modules/movies/axis-movies-web-view.c`, `src/modules/tv/axis-tv-web-view.c` (the pages and the posts), `src/modules/movies/axis-movies.{c,h}` (`axis_movies_set_monitored()`), `src/modules/movies/axis-movies-state.c` and `axis-movies-list.c` (not monitored, in C and in SQL), `src/acquire/axis-acquire.{c,h}` (a kind's name in an address, and which kinds not monitoring ends), `src/modules/tv/axis-tv-{private.h,store.c}` (a member's kind), `src/web/axis-web-titles.{c,h}` (a list address keeps a page's own filters).
- Tests: `tests/test-web-attention.c`, `/web-attention/person/wanted-unmonitor-movies` and `/web-attention/person/wanted-unmonitor-series`.
- Documentation: `docs/04-find-and-download-a-movie.md`, `docs/07-add-a-series.md`.
- No migration.
- Not run: a real server and a browser.
