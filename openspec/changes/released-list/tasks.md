# Tasks: a Discover list of released movies

One slice. Tests use the fake TMDb of `tests/axis-test-discover.c` and made-up titles only (The Larkspur Inventory, Two Kettles East).

## 1. The list

- [x] 1.1 `src/meta/axis-meta-model.h` and `.c`: `AXIS_META_LIST_RELEASED` after trending, named `released`; `AXIS_META_N_LISTS` 7.
- [x] 1.2 `src/meta/axis-meta-tmdb-parse.h` and `.c`: released in `AXIS_META_TMDB_FILM_LISTS` and not in the series lists; its path `/3/discover/movie`; `axis_meta_tmdb_list_query()` makes the query of every list (language, page, region where regional), and for released movies the release types, the window of 120 days that ends on the day given (UTC), the first release two years back at most, the order and no adult titles, each value escaped.
- [x] 1.3 `src/meta/axis-meta-tmdb.c`: the list's request uses that query with the current time.
- [x] 1.4 Migration `20261212165421_discover_released_list.sql`: `discover_list_name` allows `released`; `data/schema-manifest.txt` written again.

## 2. The pages

- [x] 2.1 `src/web/axis-web-discover.c`: the tab **Released** (movies only) and its sentence; the page's introduction and the module's description name it.
- [x] 2.2 `clients/portal/axis-portal-view.c`: the portal names `released` **Released**.
- [x] 2.3 `tests/tools/axis-demo.c`: the demo's stand-in TMDb answers `/3/discover/movie` from its catalogue.

## 3. Tests

- [x] 3.1 `tests/test-discover-unit.c`, `/discover/tmdb/paths`: released is `/3/discover/movie` and regional for movies, and has no path for series.
- [x] 3.2 `tests/test-discover-unit.c`, `/discover/tmdb/queries`: the query of each list, the released query on a fixed day, a day that is another date in UTC, two years before 29 February, and no query without a day (metadata, "Released in the region").
- [x] 3.3 `tests/test-discover.c`, `/discover/refresh/released`: the request sent with the region GB and the day's window, one list of movies kept, asked again once old and still one, refused for series (discover, "One list whatever the day", "Not for series"); `/discover/refresh/lists` and the others count the new list.
- [x] 3.4 `tests/test-web-discover.c`, `/web/discover/movies-page`: the tab after **Trending this week**, its sentence and its movies, and no such tab for TV (discover, "Released on the Discover page").
- [x] 3.5 `tests/test-portal.c`, `/portal/pages/list-names`: the tabs and the browse of `released` (discover, "In the request portal").
- [x] 3.6 `tests/test-portal-api.c`, `/portal/api/fields/answers` (the browse block): `released` is a list's name, and of series it holds nothing.
- [x] 3.7 Fixture `tests/fixtures/discover/discover-movie.json`, and its entry in the fixtures' README.

## 4. Documentation

- [x] 4.1 `docs/04-find-and-download-a-movie.md`: "Find a movie that is out to buy or stream", with how Axis's own availability rule can differ from the list, and what has run.
- [x] 4.2 `docs/20-let-other-people-ask-for-titles.md`: what a requester finds under **Released**.
- [x] 4.3 `README.md`: the Discover line names the list.
- [x] 4.4 `openspec/project.md`, "Known limits", "Discover": TMDb's discover search makes Released; neither Released nor the list of what is coming is offered for series, and both are empty on the portal's TV tab; Axis's own availability against the list.
