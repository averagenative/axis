# Anime names and quality

## Why

Item 22 of the 1.0 table asks that the anime searches be confirmed against a real indexer. A check against a public Torznab anime indexer on 2026-12-03 found the search logic mostly sound, and the small faults were fixed the same day. Two findings remain, and the owner put both in 1.0:

- **The default profile refuses the most common anime names.** A fansub name such as `[Group] The Lantern Keepers - 21 (1080p) [0A1B2C3D].mkv` states a resolution and no source. Its quality is unknown, and every built-in profile but Any quality refuses unknown quality. In the check, 5 of the 14 releases matched to one episode were refused for this alone, and 6 of 17 for another. Of 707 names, 264 had no source word.
- **Releases under the romanised name of an earlier season are never taken by a search.** A series whose title is English and whose original title is in Japanese script has its romanised name only among the providers' other names. Under such a name, a low number that a later season could count (`- 05`, in a series with a second season of twelve) is left to a person's grab, by a rule written to be loosened later. The most common groups name every release that way, so a search of a finished season takes none of them.

## What changes

### A release that states a resolution and no source

- For a series marked as anime, a release whose name states a resolution and no source is placed as WEBRip of that resolution: its place in the profile, its size limits and the profile's rules. The decision says so in words. This holds in the series' searches, in "which profile would take them", and in the import of its downloads, which judges the profile again.
- Such a release is never an upgrade over a file on disk. Its import records the file as of an unknown source at its resolution, which no built-in profile upgrades.
- The parser reads `BD1080` and the like (`BD` joined to 480, 576, 720, 1080 or 2160, with or without `p`) as BluRay and that resolution. `BD25` to `BD100` stay disc images.

### Other names of a series

- The series' page gets a card, **Other names**. It lists the names a release is matched by besides the title and the original title: the names the details providers list (TMDb's alternative titles, TheTVDB's aliases and name translations, which Axis already stores), and names added by hand.
- An administrator can add a name, remove one added, add a provider's name in one step, leave out a provider's name, and put it back. Each change is in the series' history. At most ten names are added by hand for a series.
- A name added by hand is one of the series' own names, with the title and the original title: an episode number under it counts from the series' first episode. So `[Group] Rantan no Mamoribito - 05 (1080p)` is taken by a search once "Rantan no Mamoribito" is added. Under a provider's name the rule for a low number stays, and the held release's reason says that adding the name makes it a name of the whole series.
- A left-out name is not matched and not asked by: the remedy for a provider's name that is wrong or a common word.
- A name is refused when it is shorter than three letters or digits, digits alone, the series' name with more words (a season's or a sequel's), or a name of another series in the library. When the provider lists other series of the name, the page says so.
- A search also compares the series the provider lists under each name added by hand, and the other series of the library that share one of the series' names. A release that fits one of them as well is ambiguous and is not taken by a search, unless its year or its indexer's identifier settles it.
- No name adds a request. An anime episode search still makes at most three requests of each indexer: the request of any series, the title with the number, and one more name with the number. That name is now the first name added by hand, else the romanised name as before.
- One reader, `axis_tv_series_names()`, gives the names to the searches, the anime reading and the import.

## What does not change

- Films: their quality and their matching.
- A series not marked as anime: a name with no source is of unknown quality, as before. Its searches make the requests they made.
- The parser infers nothing. The placement is a rule of the decision.
- No upgrade by itself, and one copy of each episode.
- The details providers, their requests and their keys. The providers' names are fetched and stored as before.
- The rule for a low number under a provider's name, the reading of a part's name, and every other rule for names numbered absolutely.

## Left out

- `Rantan no Mamoribito 2nd Season - 09` read as S02E09 (finding 6).
- `Rantan no Mamoribito (The Lantern Keepers) - S02E09` matched on either name (finding 7).
- A streaming service's continuing numbering, `S02E21` for S02E09 (finding 9).
- A preference for audio or subtitle language (finding 3).
- Names by hand for films, on the add form, from Sonarr, or for identification; the placement for anime films; a season search by the romanised name.

## Impact

- Capabilities: `quality-profiles`, `release-parsing`, `tv`.
- Code: `src/quality/axis-quality.h`, `axis-quality-decide.c`; `src/release/axis-release-tables.c` or `axis-release-parse.c`; `src/acquire/axis-acquire.h`, `axis-acquire-search.c`; `src/import/axis-import.h`, `axis-import-decide.c`; `src/modules/tv/axis-tv-names.c` (new), `axis-tv-absolute.c`, `axis-tv-search.c`, `axis-tv-state.c`, `axis-tv-import.c`, `axis-tv.h`, `axis-tv-private.h`, `axis-tv-web.c`, `axis-tv-web-view.c`.
- Database: one migration, `NNNN_series_names.sql`, the table `series_name`. Its number is the next free one on `main` when it is built: `0102`, unless `notices-outside-axis` takes it first. `data/schema-manifest.txt` is written again.
- Tests: `tests/test-release.c` with `tests/fixtures/release/regressions.json`, `tests/test-quality.c`, `tests/test-tv-unit.c`, `tests/test-tv.c`, `tests/test-web-tv.c`, `tests/test-db-migrate.c`.
- Documentation: `docs/07` (the series guide), `docs/04` (one sentence on the profiles), `docs/23`; `openspec/project.md` (item 22 of the 1.0 table, the Later list, the roadmap's Anime line, the known limits).
- Behavior that differs: anime fansub releases are acceptable under the built-in profiles; a series can have names by hand; two series of the library that share a name no longer both claim a release under it.
- Risk: a wrong match grabs a wrong file, which no upgrade replaces. The two places that widen what is taken (the placement, and a low number under a name added by hand) each have a test that fails with the rule switched off, and slices 2, 3 and 6 are reviewed by someone who did not write them.
