# A Discover list of released movies

## Why

The owner tried the request portal as a person who only asks for titles. Its lists are Popular, Trending, the movies in cinemas, Upcoming and Top rated. He chose a movie from the cinema list, thinking that it was out, and Axis then did not search for it, rightly: it had no home release yet. He asked for a list of what is out: "A released category would be good. Stuff that is actively available for download."

TMDb has no ready list of movies that came out to buy, rent or stream. Its discover search can make one: movies with a digital or a physical release in a region between two dates, the most popular first.

## What changes

- **A new list, Released.** Discover keeps one more list of movies, `released`: the movies with a digital or a physical release in the TMDb region in the last 120 days, up to today, the most popular first. It is fetched, kept and refreshed as every other list is: one snapshot for each kind, `discover.pages` pages, fetched again once it is older than `discover.refresh_after`.
- **The question to TMDb.** `/3/discover/movie` with the language and the page, the region, `with_release_type=4|5` (digital or physical; the `|` is sent escaped), `release_date.gte` 120 days before today and `release_date.lte` today (dates in UTC), `primary_release_date.gte` two years before today, `sort_by=popularity.desc` and `include_adult=false`. With the region given, TMDb reads the release dates as the region's.
- **Why 120 days.** Most movies come out to buy, rent or stream a few weeks to three months after the cinema. Four months hold those of what was in cinemas lately, and leave enough titles to fill the pages Axis keeps in a small region. A longer window lets older popular movies push the new ones out.
- **Why a first release two years back at most.** TMDb records a new disc or a new streaming date of an old film as one more release of that kind. Without this condition, a classic with a new 4K disc would be on the list, and a popular one at its top. Two years leave room for a film that came out abroad, or at a festival, well before it came out in the region.
- **Each day's window.** The dates are worked out when the list is asked for, so each refresh asks for the window of its own day. The list is kept as one, under its name, whatever the dates were.
- **On Axis's Discover page.** A tab **Released** after **Trending this week**, with one sentence: "Movies that came out to buy, rent or stream in the last four months, in the TMDb region set in Settings, under Movie and TV details, the most popular first." The page's introduction and the module's description name it.
- **In the request portal.** The daemon offers the list with the others, in the same order, and the portal names it **Released**.
- **Not for series.** TMDb knows no home release of a series. The list is not offered for series, as Coming soon is not.
- **Migration** `20261212165421_discover_released_list.sql`: the rule on `discover_list.list` allows the name `released`.

## What does not change

- How Axis decides that a movie is available. With the default **Search a new movie from** (Released), Axis searches from 90 days after the movie's earliest release in the region, whatever kind of release that is (usually the cinema). A movie that came out to buy or stream sooner than that is on the list but "Not available yet" in Axis until the 90 days are over, and **Hide unreleased** hides it there. The guide says so, and how to search for such a movie at once (**Search from** In cinemas on its page). Using the home release date when TMDb has one is a change of its own, to the Movies module. In rare cases the dates also differ because TMDb's list and the movie's own record were read at different times.
- Every other list, its question and its words.
- The Discover pages and the portal still never ask TMDb themselves.

## Impact

- Capabilities: `discover` (the list, its tab and words, the portal), `metadata` (TMDb's lists).
- Code: `src/meta/axis-meta-model.h` and `.c` (the list and its name), `src/meta/axis-meta-tmdb-parse.h` and `.c` (its path and the query of every list), `src/meta/axis-meta-tmdb.c` (the query sent), `src/web/axis-web-discover.c` (the tab, its sentence, the introduction), `src/discover/axis-discover.h` (a comment), `clients/portal/axis-portal-view.c` (the name in the portal), `tests/tools/axis-demo.c` (the demo's stand-in TMDb answers the list).
- Database: migration `20261212165421_discover_released_list.sql`, and `data/schema-manifest.txt`.
- Tests: `tests/test-discover-unit.c` (the paths and the queries), `tests/test-discover.c` (the list fetched and kept), `tests/test-web-discover.c` (the tab), `tests/test-portal.c` (the name in the portal), `tests/test-portal-api.c` (the name known to `browse`); a new fixture `tests/fixtures/discover/discover-movie.json`.
- Documentation: `docs/04-find-and-download-a-movie.md`, `docs/20-let-other-people-ask-for-titles.md`, `README.md`, `openspec/project.md` ("Known limits", "Discover"), the Discover fixtures' README.
- Not run: no part of it has run against TMDb. The parameter names and values are taken from TMDb's published API reference (Discover Movie, and the release types of Movie Release Dates); how TMDb combines the release-date filters with the region and the release types is believed from that reference, not seen.
