# Select all and Select none on the lists with tick boxes

## Why

Three lists have a tick box on each row for one button: **Blocked imports** on the Imports page (**Import the selected anyway**), **Wanted** for Movies and TV under **Needs attention** (**Stop monitoring the selected**), and **All files** with the scan state suspected or missing (**I removed these: forget them now**). To tick or untick a hundred rows, a person clicks a hundred times. The owner asked for one box in the table's heading that ticks every row and, clicked again, unticks every row, as other interfaces have.

Axis runs no hand-written script: the content security policy allows only the vendored htmx, and the owner refuses every exception.

## What changes

- **A page parameter.** Each of the four pages reads `picks` from its own address: `all` ticks every row's box on the page, `none` ticks none, and any other value is the list's default (Blocked imports ticked, the others unticked). It is a GET, nothing is stored, and the post is the ticked boxes, validated as before. No address the list writes (its tabs, its pages, its forms, the redirect after a post) carries `picks`. All files strips `picks` before it reads the filter, which refuses a name it does not know.
- **The box in the heading.** The heading of the boxes' column (Include, Movie, Episode, Name) keeps its words and gets one box, `<input type="checkbox">` without a name, ticked when every row's box is, named for a screen reader "Select all imports on this page" (movies, episodes, files). Its htmx attributes ask for the same page with `picks` the other way (`hx-get`, on `change`) and swap the table for the one in the answer (`hx-target` and `hx-select` the table's id, `hx-swap="outerHTML"`), so that the rest of the page, its filter, tab, reason, series search, order and page stay, and htmx keeps the focus on the box by its id. The answer is the page's content as for any htmx request (`axis_web_page_respond()`). The stylesheet draws the box before the heading's words.
- **The links.** Above the table, the line **Select all** and **Select none**: plain links to the page with `picks=all` and `picks=none`, at the list's card. They are always there: on a phone a table's headings are not drawn, and without htmx the box does nothing. The project has no `<noscript>` and adds none.
- **One helper.** `src/web/axis-web-picks.h` and `.c`: reading `picks`, the box, the links, and their words, for the four pages. The rows' boxes take a `ticked` argument (`axis_web_unmonitor_tick()`, the Imports page's own tick).
- No migration.

## What does not change

- The rows that have a box, and what each button takes: only a row with a box is affected.
- What a post accepts, refuses and does, and where it comes back to.
- The budget of a Wanted page in `tests/test-web-tv-scale.c`: one box and one line of links a page.

## Impact

- Capabilities: `web-shell`.
- Code: `src/web/axis-web-picks.h` and `.c` (new), `src/web/axis-web-unmonitor.h` and `.c`, `src/web/axis-web-imports-pages.c`, `src/modules/tv/axis-tv-web-view.c`, `src/modules/movies/axis-movies-web-view.c`, `src/web/axis-web-browser-pages.c`, `src/web/axis-web-browser-view.c`, `src/web/axis-web-browser-actions.c`, `src/web/axis-web-browser-private.h`, `data/web/axis.css`.
- Tests: `tests/test-web-imports.c`, `tests/test-web-attention.c`, `tests/test-web-browser.c`.
- Documents: `docs/04-find-and-download-a-movie.md`, `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/07-add-a-series.md`.
