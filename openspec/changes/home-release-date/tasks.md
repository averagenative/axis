# Tasks: released means out to buy, rent or stream

Tests use the fixture provider, the fake TMDb and made-up titles only (Iron Orchard, A Film To Come, The Brass Orchard).

## 1. The home release date

- [x] 1.1 Migration `20261212171339_home_release_date.sql`: `meta_title.home_release_date date`, nothing filled; `data/schema-manifest.txt` written again.
- [x] 1.2 `src/meta/axis-meta-model.h` and `.c`: `AxisMetaTitle.home_release_date`; the check refuses it on anything but a film's full record.
- [x] 1.3 `src/meta/axis-meta-tmdb-parse.c`: the earliest digital or physical date in the region, else anywhere, from `release_dates`; entries not of TMDb's form passed over; at most 1,000 dates looked at.
- [x] 1.4 `src/meta/axis-meta-store.c`: kept from a full record only (one with none clears it), read back with the title.
- [x] 1.5 `src/meta/axis-meta.h`, `axis-meta.c`, `axis-meta-refresh.c`: a released film in its first `movies.released_after` days with no home release date that has come is refreshed as one not yet out, in the period of one title and in the job's statement alike.

## 2. The rule

- [x] 2.1 `src/modules/movies/axis-movies-state.c`: `axis_movie_available()` takes the earlier of the home release date and the release date plus `movies.released_after` for "released"; a film available before stays available; the wait for a better quality counts from the same day.
- [x] 2.2 `src/modules/movies/axis-movies-list.c`: the list's state SQL gives the same answer; `axis-movies-store.c` reads the date into the facts.
- [x] 2.3 `src/discover/axis-discover-read.c`: Hide unreleased uses the date with the default "released" only.

## 3. Saying it

- [x] 3.1 `src/modules/movies/axis-movies-state.c`: the reason of a film not available says which day counts and why; `axis_movie_home_assumed()` for the settings card.
- [x] 3.2 `src/modules/movies/axis-movies-web-view.c`: **Out to buy or stream** on the settings card when the 90 days are assumed; `src/web/axis-web-title.c`: a known date among the title's facts.
- [x] 3.3 `src/modules/movies/axis-movies-follow.c`: the event of a changed date names the day the film is searched from.
- [x] 3.4 `src/modules/movies/axis-movies.c`: the descriptions of **Search a new movie from** and `movies.released_after`.

## 4. Tests

- [x] 4.1 `tests/test-meta-tmdb.c`, `/meta/tmdb/parse/home-release`: the region's date, another country's, the region first, none from other types, entries not of TMDb's form, the bound of 1,000, none from a search or a series (metadata, "A film's full record keeps its home release date"); `/meta/tmdb/film/details` and `/meta/tmdb/film/region-setting`: kept and read back from a real-shaped answer.
- [x] 4.2 `tests/test-meta-unit.c`, `/meta-unit/freshness`, and `tests/test-meta.c`, `/meta/refresh/referenced-only`: the daily refresh while a film waits, and not once its date has come or the 90 days are over (metadata, "A film that waits for its home release is refreshed daily").
- [x] 4.3 `tests/test-movies-unit.c`, `/movies/unit/home-release` and `/movies/unit/wait-since`: every case of the rule, its reasons and the wait's start (movies, "Released means out to buy, rent or stream").
- [x] 4.4 `tests/test-movies.c`, `/movies/home-release`: the same from real rows, the list's SQL held against the derivation each time, a manual search refused and then allowed.
- [x] 4.5 `tests/test-web-movies.c`, `/web/movies/pages`: the sentence and the settings card's fact, and a known date among the title's facts.
- [x] 4.6 `tests/test-web-discover.c`, `/web/discover/hide-unreleased`: a film in its 90 days shown once its home release date has come, and with "in cinemas" by its release date alone (discover, "Hide unreleased").
- [x] 4.7 `tests/fuzz/fuzz-meta-tmdb.c`: no home release date from a search or a series; seed `title-film-home`.

## 5. Documentation

- [x] 5.1 `docs/04-find-and-download-a-movie.md`: "Know when a movie counts as released", the Released list's differences (now rare), the troubleshooting row.
- [x] 5.2 `docs/AGENTS-setup.md`, `openspec/project.md` ("Known limits": Details providers, Discover).

## 6. An approved movie that is not out (issue 80)

- [x] 6.1 `src/requests/axis-requests-read.c`: whether a movie is out, and from which day Axis looks for it and why, for a managed movie by its own "Search from" and for one not had by the one an approval gives (one statement); `AxisRequestInfo` and `AxisRequestTitleState` carry it; `axis-requests-decide.c` shares the default.
- [x] 6.2 `src/requests/axis-requests.c`: "Approved: Axis looks for it when it is released, expected" the day, or "; no date is known yet"; `src/web/axis-web-requests.c`: the message after a request approved at once.
- [x] 6.3 `src/api/axis-portal-proto.h` and `.c`, `src/api/axis-portal-api.c`: `looks_from` and `looks_by` on `title` for a movie and on an approved movie's request.
- [x] 6.4 `clients/portal/axis-portal-wire.h` and `.c`: read strictly (both or neither, a day of the calendar, a word of the list, only where they belong); `clients/portal/axis-portal-view.c`: the sentence on the title's page and among the requests.
- [x] 6.5 `deploy/README.md`: "Changed since the review"; `tests/tools/check-portal-review.py`: a member the review did not see must be named there, with its self-test.
- [x] 6.6 `tests/test-requests.c`, `/requests/state/movie-not-out`: every reason, the words, the title's state before anyone asks, and none in flight (requests, "An approved movie that is not out says when Axis looks for it").
- [x] 6.7 `tests/test-web-requests.c`, `/web/requests/switches-and-limits`: the Requests page's words for a movie approved automatically and not out.
- [x] 6.8 `tests/test-portal-api.c`, `/portal/api/fields/not-out`: the members on `title` and `requests`, never in a list, none once it is out (portal, "Answers carry a fixed set of fields", "A movie that is not out says from when Axis looks for it").
- [x] 6.9 `tests/test-portal.c`, `/portal/wire/looks`: every form read and refused, and the sentences of both pages.
- [x] 6.10 `tests/fuzz/fuzz-portal-answer.c`: the members' promises; seeds `title-looks` and `requests-looks`; the words in its dictionary.
- [x] 6.11 `docs/20-let-other-people-ask-for-titles.md`, `openspec/project.md` ("Known limits", Requests).

