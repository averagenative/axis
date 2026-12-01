# TheTVDB fixtures

Two sets. The files here are hand-written answers for the tests' own
made-up series, *Wobbly Lighthouse* (TheTVDB 81001, TMDb 7051, IMDb
tt9000081), with a second series (81002) for searches. They were written
before Axis had a key, in the shape TheTVDB's documentation gives; since the
live session of 2026-11-30 their episode pages have the shape TheTVDB really
gives (the series' own record in `data`, beside `episodes`, not under
`data.series`). Some tests still write their own episode pages inline with a
`data.series` member, which Axis does not read either way.

The files under `recorded/` have the shape of TheTVDB's answers of that
session (`tvdb-keys-and-default-source`) and nothing else of them. They keep
**shape only**: the member names and their order, the nesting, the types,
which members are null, empty or absent, the envelope (`status`, `data`,
`message`) and the paging members (`links` with `prev`, `self`, `next`,
`total_items`, `page_size`). Every value is made up, and
`tests/tools/make-tvdb-recordings.py` writes all of them, deterministically,
from four made-up series (TheTVDB 81011 to 81014, TMDb 7061 and 7062, IMDb
`tt0000001` to `tt0000004`) and a made-up film (6061):

- the dates are generated week by week from made-up first days, with breaks
  of invented lengths between seasons; none is a real date moved;
- the long series that is paged has an invented layout of nineteen seasons,
  long enough for three pages of 500 (1,069 episodes in all), with one
  special that takes a number of the absolute sequence (642, which the
  regular episodes skip) and one special that is a film; each page is cut to
  the episodes the tests read;
- the counts, running times, scores, genres, networks, air days and times,
  ratings, tags and image paths are made up or generic.

`make check-made-up` runs the generator with `--check`, so a file that is
not exactly what it writes fails. To change a recording, change the
generator and run it (`python3 -I tests/tools/make-tvdb-recordings.py`). A
new answer of TheTVDB's is first put through `python3 -I
tests/tools/scrub-fixture.py --tvdb SAVED OUT`, which keeps its shape and
makes up every value, to see the shape to add to the generator; the saved
answer is never committed.

| File in `recorded/` | Answer of |
|---|---|
| `login.json` | `POST /v4/login` (the token made up) |
| `seasons-types.json` | `GET /v4/seasons/types`, as given |
| `search-series.json` | a search by name: a result with a poster in TheTVDB's older path and its thumbnail, one with TheTVDB's "no poster" placeholder, one with the newer path |
| `series-ended.json` | the extended record of a series that ended, with specials and a DVD order |
| `series-continuing.json` | the extended record of a long series still airing, with four orders |
| `episodes-official-0.json` to `-2.json` | its aired order's three pages, cut to a few episodes each: a special that is a film, a special with a number of the absolute sequence, the regular episodes around that number, and the last |
| `episodes-dvd-0.json` | the DVD order of the series that ended, one page |
| `remoteid-imdb.json`, `remoteid-tmdb.json` | the remote-id lookup by an IMDb id, and by a TMDb id (a film answers too) |
| `not-found.json`, `refused-login.json`, `unauthorized.json` | the bodies of a 404, of a login with a refused key, and of a request with a token that is not good |

The hand-written set:

| File | Answer of |
|---|---|
| `login.json` | `POST /v4/login` |
| `search-series.json` | `GET /v4/search?query=...&type=series` |
| `series-81001.json` | `GET /v4/series/81001/extended?meta=translations&short=true` |
| `episodes-81001-official-0.json` to `-2.json` | the three pages of `GET /v4/series/81001/episodes/official/eng?page=N` |
| `remoteid-imdb.json` | `GET /v4/search/remoteid/tt9000081` |
| `seasons-types.json` | `GET /v4/seasons/types` |
| `failure.json` | an answer that says it failed |

The aired order holds what the motivating case needs: a season 2 of
half-hour episodes (24 minutes) where TMDb has none, and episodes dated
where TMDb has no date.
