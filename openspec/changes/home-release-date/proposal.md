# Released means out to buy, rent or stream

## Why

With **Search from** at **Released**, the default, Axis counted a movie as released 90 days (`movies.released_after`) after its first release, which is as a rule the cinema. The owner wants "released" to mean what a person means by it: the movie is out to buy, rent or stream, so that a release can be downloaded. Many movies come out to stream a few weeks after the cinema, and Axis waited for the rest of the 90 days for no reason. The Discover list **Released** (`released-list`) made this plain: a movie on that list could still say **Not available yet** in Axis.

TMDb records each country's release dates by type, and the film's one request already appends them (`append_to_response=...,release_dates`). Types 4 (digital) and 5 (physical) are the home release.

## What changes

- **The home release date is kept.** A film's full record from TMDb keeps a new date, `meta_title.home_release_date`: the earliest digital or physical release date in the region setting, or, when the region has none, the earliest in any country. Premiere, theatrical and television dates do not count. No request is added: the dates are in the answer Axis already asks for. The parser passes over an entry whose country, type or date is not of TMDb's form, and looks at no more than 1,000 dates. A search's or a list's answer gives none and leaves the stored one alone.
- **Why another country's date when the region has none.** A release that an indexer offers comes from any country's shop, so a film that came out to stream abroad can as a rule be downloaded. The region still comes first, because it is the administrator's choice and the other dates Axis keeps are of it.
- **The rule.** With **Released**, a film is available from its home release date when that is sooner than its first release plus `movies.released_after`, and otherwise from that day, as before. A film with no home release date keeps today's rule unchanged. A home release date never makes a film unavailable that today's rule calls available, so a film is never searched for later than before. **In cinemas** and **Announced** do not change. The single-film state code (`axis_movie_available()`) and the films list's SQL agree, and the tests hold them against each other. The wait for a better quality counts from the same day. Discover's **Hide unreleased** uses the same rule.
- **Saying which.** While a film waits, its reason says which day counts and why, in one sentence: "Not searched for before 2031-03-04: it is out to buy or stream then (TMDb).", or "Not searched for before 2031-05-17: no date to buy or stream it is known, so Axis assumes 90 days after the cinema.". With **Released** and no home release date known, the film's settings card shows **Out to buy or stream**: "Not known: Axis assumes 90 days after the cinema, 2031-05-17". The title page's facts show a known home release date as **Out to buy or stream**. The settings' descriptions say what **Released** and `movies.released_after` mean now. The event a changed date writes names the day the film is searched from.
- **Films already stored.** The migration fills nothing. A released film in its first `movies.released_after` days with no home release date that has come is refreshed daily, as a film not yet out is, so it gets its date at the next refresh run that reaches it (the job runs every 15 minutes, 200 titles a run), and a date TMDb adds later is seen within a day. Every other film gets its date at its next ordinary refresh, within `metadata.fresh_released` (30 days); for those the date changes nothing, because they are out by the 90 days already.
- **Migration** `20261212171339_home_release_date.sql`: the column `meta_title.home_release_date date`, empty.

## What does not change

- Axis never replaces a file it has with a better release by itself; nothing here touches upgrades.
- Series. TMDb records no home release of a series.
- **In cinemas** and **Announced**.
- The Discover list **Released** and its question to TMDb.

## Impact

- Capabilities: `metadata` (the date, and the refresh of a film that waits for it), `movies` (the rule, its words, the wait for a better quality), `discover` (Hide unreleased).
- Code: `src/meta/axis-meta-model.h` and `.c`, `src/meta/axis-meta-tmdb-parse.c`, `src/meta/axis-meta-store.c`, `src/meta/axis-meta.h` and `.c`, `src/meta/axis-meta-refresh.c`, `src/modules/movies/axis-movies.h`, `axis-movies.c`, `axis-movies-state.c`, `axis-movies-store.c`, `axis-movies-list.c`, `axis-movies-follow.c`, `axis-movies-web.h`, `axis-movies-web.c`, `axis-movies-web-view.c`, `src/web/axis-web-title.c`, `src/discover/axis-discover-read.c`.
- Database: migration `20261212171339_home_release_date.sql`, and `data/schema-manifest.txt`.
- Tests: `tests/test-meta-tmdb.c`, `tests/test-meta-unit.c`, `tests/test-meta.c`, `tests/test-movies-unit.c`, `tests/test-movies.c`, `tests/test-web-movies.c`, `tests/test-web-discover.c`, the fixture provider (`tests/axis-test-meta-fixture-parse.c`), and the fuzz target `fuzz-meta-tmdb` with a new seed.
- Documentation: `docs/04-find-and-download-a-movie.md`, `docs/AGENTS-setup.md`, `openspec/project.md` ("Known limits").
- Not run: no part of it has run against TMDb. The form of `release_dates` and its types were checked against TMDb's API reference (Movie Release Dates); the member's name under `append_to_response` is the one Axis already reads for the year in the region.
