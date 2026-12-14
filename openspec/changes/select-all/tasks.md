# Tasks: Select all and Select none on the lists with tick boxes

Tests use made-up titles and files only (Lantern Orchard, Quiet Meridian, Copper Kettle Lane, Harbour Watch, Alder).

## 1. The helper

- [x] 1.1 `src/web/axis-web-picks.h` and `.c`: `axis_web_picks_read()` (`all`, `none`, else the default), `axis_web_picks_ticked()`, `axis_web_picks_add()` (the box in a column's heading, the table's id, the htmx attributes, the words), `axis_web_picks_links()` (Select all, Select none, at the card).
- [x] 1.2 `data/web/axis.css`: the heading's box drawn before the heading's words.

## 2. The lists

- [x] 2.1 `src/web/axis-web-imports-pages.c`: Blocked imports, ticked by default; the help says "ticked unless you selected none".
- [x] 2.2 `src/web/axis-web-unmonitor.h` and `.c`: the row's box takes `ticked`.
- [x] 2.3 `src/modules/tv/axis-tv-web-view.c`: TV Wanted, the address with its tab, reason, series, search and page (`axis_web_list_href()`).
- [x] 2.4 `src/modules/movies/axis-movies-web-view.c`: Movies Wanted, with its reason.
- [x] 2.5 `src/web/axis-web-browser-pages.c`, `-view.c`, `-actions.c`, `-private.h`: All files, the filter with its order and page; `picks` taken out before the filter is read, for the page and for the post's filter.

## 3. Tests

- [x] 3.1 `tests/test-web-imports.c`, `/web/imports/anyway-select-all`: the default, `none`, `all`, a bad value and an empty one; the htmx answer; a viewer; the post from a `picks=none` page and its redirect; no script or inline handler (web-shell, "A list of tick boxes can tick every row or none"). `/web/imports/anyway-all`: the heading Include keeps its word.
- [x] 3.2 `tests/test-web-attention.c`, `/web-attention/person/wanted-select-all`: Movies and TV, the default, `all`, `none`, a bad value, the reason, the series, the search and the page kept, a row in flight without a box, a viewer, the htmx answer, the posts and their redirects.
- [x] 3.3 `tests/test-web-browser.c`, `/web/browser/actions/forget-select-all`: the default, `all`, `none`, a bad value, the order and the page kept, a viewer, a list of present files, the htmx answer, a post whose filter names `picks`.
- [x] 3.4 `tests/test-web-tv-scale.c`: the Wanted pages stay within their budget.

## 4. Documents

- [x] 4.1 `docs/04-find-and-download-a-movie.md`, `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/07-add-a-series.md`: one sentence where each list's boxes are described, a row under What can go wrong, the Verified notes.
