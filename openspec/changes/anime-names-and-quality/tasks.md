# Tasks: anime names and quality

The work is in seven slices, and one check is owed after the merge. Each slice is built, tested with its own test programs, and committed alone; the four gates run on the change's final code before the merge. Every scenario in the spec deltas has a task for its test, named by the test's path. Where it can be done, see the test fail with its check switched off before the slice is committed.

Size says who can build a slice: **simple** is a slice a cheaper agent can build from this file and `design.md`; **hard** needs one that reads the code around it closely.

Order: slices 1, 2 and 4 do not depend on each other. Slice 3 needs 2. Slices 5 and 6 need 4. Slice 7 comes last. The migration takes the next free number on `main` when slice 4 is built (`0102` unless `notices-outside-axis` took it, then `0103`).

Every title and release name in a test is made up (design.md, "Tests, with made-up names"). Run `make check-made-up` and read `--titles` by eye before each commit.

## 1. A Blu-ray mark with a resolution (simple)

Build:

- [ ] 1.1 `src/release/axis-release-tables.c`, or the parser where `1920x1080` is read if the table cannot hold it: `BD` joined to 480, 576, 720, 1080 or 2160, with or without `p`, is the source BluRay and that resolution. `BD25`, `BD50`, `BD66`, `BD100` and `BDMV` are unchanged.
- [ ] 1.2 `tests/fuzz/fuzz-release-parse.dict`: `"BD1080"`, `"BD720p"`; a seed with `[BD1080]` in `tests/fuzz/corpus/fuzz-release-parse/`.

Tests:

- [ ] 1.10 `tests/fixtures/release/regressions.json`: `The Lantern Keepers S1 [BD1080][Dual-Audio][Group]` (season 1 whole, BluRay, 1080p), `[Group] The Lantern Keepers - 05 [BD720p]` (BluRay, 720p), `[Group] The Lantern Keepers - 05 [BD2160]` (BluRay, 2160p), read by `/release/corpus/regressions`.
- [ ] 1.11 `/release/bd-resolution` (`tests/test-release.c`): A pack in a fansub's form; With the p; A disc's size (`The.Lantern.Keepers.2026.BD50` is a disc image).
- [ ] 1.12 `/quality/ladder/corpus` still passes: `BD1080` lines are placed as BluRay 1080p.

## 2. A release placed by its resolution: the decision and the searches (hard)

Build:

- [ ] 2.1 `src/quality/axis-quality.h`: `AxisQualityTitle.web_from_resolution`, with its comment (design.md, "The rule").
- [ ] 2.2 `src/quality/axis-quality-decide.c`: where `v->quality` is set, with the field set, no source and a resolution of 480p to 2160p, the quality is `axis_quality_of(AXIS_RELEASE_SOURCE_WEBRIP, resolution)` and the verdict has the note of design.md; a flag on the verdict says it was placed so.
- [ ] 2.3 `check_upgrade()`: a release placed so is never an upgrade, with the reason `not_better` and the words of design.md, before any other upgrade rule and whatever `upgrades_never` says.
- [ ] 2.4 `src/acquire/axis-acquire.h`: `AxisAcquireWant.web_from_resolution`; `decide()` and the profile trial in `axis-acquire-search.c` copy it into `AxisQualityTitle`.
- [ ] 2.5 `src/modules/tv/axis-tv-search.c`, `prepare()`: the field set from the series' kind.
- [ ] 2.6 The stored candidate keeps the quality (`webrip_1080p`) and the note's words where its other words are kept; the manual search page shows them. Read how a verdict's notes reach `series_candidate` before choosing the column.

Tests, `tests/test-quality.c`:

- [ ] 2.10 `/quality/anime/placed`: Taken under the default profile (Balanced 1080p, a 24-minute runtime, 1.4 GiB). See it fail with the field ignored.
- [ ] 2.11 `/quality/anime/encoder-form`: A name in the encoder's form (350 MiB; the HEVC preference counts).
- [ ] 2.12 `/quality/anime/size-limits`: The size limits apply (Small 1080p, too large, not of unknown quality).
- [ ] 2.13 `/quality/anime/never-upgrade`: Never an upgrade, with `upgrades_never` off and the profile upgrading. See it fail with 2.3 switched off.
- [ ] 2.14 `/quality/anime/source-stated`: A source stated (`[CR WEB-DL 1080p]` is WEB-DL 1080p).
- [ ] 2.15 `/quality/anime/no-resolution`: a name with neither stays unknown.
- [ ] 2.16 `/quality/anime/resolutions`: 480p and 576p are WEB 480p; 720p, 1080p and 2160p are WEBRip of each.
- [ ] 2.17 `/quality/anime/off`: the same names with the field off are unknown and rejected by Balanced 1080p.

Tests, other programs:

- [ ] 2.20 `/tv/anime/from-resolution` (`tests/test-tv.c`): an anime series' search of S02E09 with the stand-in indexer finds `[Group] The Lantern Keepers - 21 (1080p) [0A1B2C3D].mkv` and grabs it; the stored candidate says WEBRip 1080p and the note.
- [ ] 2.21 `/tv/from-resolution-standard`: A series not marked as anime (`[Group] The Lantern Keepers - S02E09 (1080p) [0A1B2C3D].mkv` is unknown and rejected).
- [ ] 2.22 `/tv/anime/from-resolution-which-profile`: "which profile would take them" agrees with the search.
- [ ] 2.23 `/movies/search/no-source-unknown` (`tests/test-movies.c`): A film (`Copper.Lanterns.2026.1080p.x264-GRP` is unknown).
- [ ] 2.24 `/web/quality/try-no-source` (`tests/test-web-quality.c`): Try a release name.

## 3. The import of a release placed by its resolution (hard)

Build:

- [ ] 3.1 `src/import/axis-import.h`: `AxisImportTarget.web_from_resolution`; `unit_quality()` in `axis-import-decide.c` copies it into `AxisQualityTitle`.
- [ ] 3.2 `src/modules/tv/axis-tv-import.c`: the field set from the series' kind when the import starts.
- [ ] 3.3 The `INSERT INTO series_file` of an import: for an anime series, a file of unknown quality whose resolution is known (the picture's, else the file's name, else the release name) gets `resolution`; for any other series nothing changes.

Tests, `tests/test-tv.c`:

- [ ] 3.10 `/tv/anime/import-from-resolution`: The import (not held; placed on S02E09; `series_file.quality` unknown and `resolution` 1080p). See it fail with 3.1 switched off.
- [ ] 3.11 `/tv/anime/import-from-resolution-kept`: with Settings, Better releases letting profiles upgrade, a later search under Balanced 1080p does not take `[Group] The Lantern Keepers - S02E09 [CR WEB-DL 1080p]` over that file.
- [ ] 3.12 `/tv/anime/import-unmarked`: the anime mark cleared between the grab and the import: the file is held as unknown quality, and "Import anyway" takes it.
- [ ] 3.13 `/tv/import-unknown-standard`: a standard series' import of a file of unknown source records no resolution, as before.

## 4. A series' names: the table and one reader (hard)

Build:

- [ ] 4.1 Migration `NNNN_series_names.sql`: the table of design.md, "Storage", with a header comment in the form of the other migrations. `data/schema-manifest.txt` written again (`make schema-manifest`).
- [ ] 4.2 `src/modules/tv/axis-tv-names.c` (new) and `axis-tv-private.h`: `axis_tv_series_names()`: the own names (title, original title, names added by hand in the order added), the other names (the providers' names, at most 100, whose key is neither an own name's nor a left-out name's), the left-out names; `added` wins over `left_out` of the same key.
- [ ] 4.3 The store's changes, each under the series' row lock and in one transaction with its line in the series' history (`changed`, with the person): add, remove, leave out, put back. The refusals of design.md, "What a name must be", in its words; the library check over `meta_title.name_keys` (filled first where empty) and the other series' names added by hand; the counts (ten added, 200 left out).
- [ ] 4.4 The provider's count for a name being added: `axis_meta_search()` for the series' provider and kind, from the store while fresh; its failure adds the name and says the count could not be read.
- [ ] 4.5 The reader in `axis_tv_anime_init()` (`axis-tv-absolute.c`: `n_own` counts the names added by hand), in the series import (`axis-tv-import.c`, the query of `meta_alt_title`) and in `prepare()` (the series' own record copied with the names added and without the left-out ones, as the first title matched). Nothing else of the TV module reads `meta_alt_title`.
- [ ] 4.6 `src/modules/tv/axis-tv-state.c`: the reason of a low number under a provider's name gains the sentence of design.md, "Matching".

Tests:

- [ ] 4.10 `/db/migrate/series-names-on-series` (`tests/test-db-migrate.c`): on a database with series, the table is made and empty; a bad standing, a control character and an empty name are refused; a removed series takes its names. `/db/schema/manifest` and `/db/schema/foreign-keys-indexed` pass.
- [ ] 4.11 `/tv/unit/series-names` (`tests/test-tv-unit.c`): the reader's three lists; a left-out key drops every provider name of that key; `added` wins.
- [ ] 4.12 `/tv/unit/match-anime-name-added`: A low number under a name added by hand (`[Group] Rantan no Mamoribito - 05 (1080p) [0A1B2C3D].mkv` holds S01E05 and is not a person's only). See it fail with `n_own` not counting the names added.
- [ ] 4.13 `/tv/unit/match-anime-batch-name-added`: A batch under a name added by hand (`[Group] Rantan no Mamoribito (01-12) (1080p) [Batch]` is season 1 whole, not a person's only).
- [ ] 4.14 `/tv/unit/match-anime-part-beside-added`: A part's name beside a name added by hand (`[Group] Rantan no Mamoribito 2nd Season - 09 (1080p)` is refused as a part's name).
- [ ] 4.15 `/tv/unit/match-anime-other-name` (as it is): A low number under another name, now with the reason's sentence.
- [ ] 4.16 `/tv/names/add` (`tests/test-tv.c`): A name added (the row, the history line with the person).
- [ ] 4.17 `/tv/names/refused`: each refusal of design.md's table, nothing stored: Too short; digits alone; 201 characters; the title's key; The name of a part; Another series has the name (by its provider's name, and by its name added by hand).
- [ ] 4.18 `/tv/names/ten`: Ten at most.
- [ ] 4.19 `/tv/names/left-out-kept`: Left out, and kept so (a refresh of the record with the same names leaves the row); put back.
- [ ] 4.20 `/tv/names/provider-knows`: The provider knows other series of the name (the count in the answer).
- [ ] 4.21 `/tv/names/import`: the import places a file named `[Group] Rantan no Mamoribito - 21 (1080p) [0A1B2C3D].mkv` when the name was added by hand, and not when it is a left-out provider name.

## 5. The card "Other names" (simple)

Build:

- [ ] 5.1 `src/modules/tv/axis-tv-web-view.c`: the card of design.md, "The card", after "Settings for this series", with the id `other-names`.
- [ ] 5.2 `src/modules/tv/axis-tv-web.c`: `POST /series/:id/names` (`action`, `name`), an administrator's route with the CSRF check, answering with the card and its notice (htmx) or the page (no script); the route in the list at the head of the file.

Tests, `tests/test-web-tv.c`:

- [ ] 5.10 `/web/tv/other-names/add`: A name added (the card lists it with the person and the time; the history says so).
- [ ] 5.11 `/web/tv/other-names/refused`: Too short, The name of a part and Another series has the name, each with its words on the card.
- [ ] 5.12 `/web/tv/other-names/provider-knows`: the notice with the count.
- [ ] 5.13 `/web/tv/other-names/left-out`: Left out, and kept so; Put back; Add as a name of the whole series.
- [ ] 5.14 `/web/tv/other-names/ten`: Ten at most.
- [ ] 5.15 `/web/tv/other-names/not-admin`: Not an administrator (the names, no form; the POST refused).
- [ ] 5.16 `/web/tv/other-names/csrf`: a POST without the token is refused and nothing is stored.
- [ ] 5.17 `/web/tv/other-names/anime-line`: an anime series' card names the name searches ask by; a standard series' card has no such line.

## 6. Names in the searches (hard)

Build:

- [ ] 6.1 `src/modules/tv/axis-tv-search.c`, `prepare()`: the titles compared gain the series the provider lists under each name added by hand (`axis_meta_search()`, from the store while fresh) and the other series of the library that share one of the series' names (by `meta_title.name_keys` and names added by hand), at most twenty, each read with `axis_meta_get_title()`.
- [ ] 6.2 `axis_tv_anime_second_name()` (`axis-tv-absolute.c`, `axis-tv.h`): it takes the series' names: the first name added by hand in Latin letters whose key is not the title's and does not hold it; else as before, passing over left-out names. Its comment says so.
- [ ] 6.3 The search's record names each request's words, as before.

Tests:

- [ ] 6.10 `/tv/unit/anime-search-words` (`tests/test-tv-unit.c`, extended): a name added by hand comes first; one in Japanese script is passed over; a left-out provider name is passed over.
- [ ] 6.11 `/tv/names/matched-by-added` (`tests/test-tv.c`): Matched by a name added by hand (`[Group] Rantan no Mamoribito - 21 (1080p) [0A1B2C3D].mkv` holds S02E09).
- [ ] 6.12 `/tv/names/left-out-search`: A name left out (`Lantern.S01E05.1080p.WEB-DL.x264-GRP` is not this series'; no request has "Lantern").
- [ ] 6.13 `/tv/anime/asks-name-added`: Asked by the name added by hand: the stand-in indexer receives exactly three requests, in the order of the spec.
- [ ] 6.14 `/tv/names/shared-in-library`: Two series of the library share a name (ambiguous, both named, nothing grabbed); with the series' TheTVDB identifier stated by the indexer, it is grabbed. See it fail without 6.1's library part.
- [ ] 6.15 `/tv/names/standard-asks-once`: A standard series asks nothing more (one request; the release under the name added is matched).
- [ ] 6.16 `/tv/anime/low-number-added`: end to end, an automatic search of S01E05 grabs `[Group] Rantan no Mamoribito - 05 (1080p) [0A1B2C3D].mkv` once the name is added, and grabs nothing before.

## 7. The guide and project.md (simple)

Documentation, each with a pass of the Google developer documentation style, in plain ASCII:

- [ ] 7.1 `docs/07-add-a-series.md`: a section "Give a series other names" (the card, adding, leaving out, the refusals, that a name added is the whole series'); under "Anime series" a section "Releases that state a resolution and no source"; "A low number under another name" rewritten (add the name; the reason says so); "How Axis searches for an anime series" (the other name is the first added by hand); "Batches" (what stays yours); "How Axis tells two series of the same name apart" (series of the library that share a name); its Verified note.
- [ ] 7.2 `docs/04-find-and-download-a-movie.md`, under the built-in profiles: one sentence that for an anime series a release with a resolution and no source is taken as WEBRip, with a link to docs/07.
- [ ] 7.3 `docs/23-troubleshoot-by-symptom.md`: two rows: "its quality is unknown (no source ...)" on an anime series' release (mark the series as anime); "No search takes it" under another name (add the name under Other names).
- [ ] 7.4 `openspec/project.md`, the 1.0 table, item 22: what the check found, what was fixed on 2026-12-03, this change, and the rerun (counts only, no real name).
- [ ] 7.5 `openspec/project.md`, "Later" and the roadmap's Anime line: a low number under a provider's name stays a person's unless the name is added by hand; the ways of open question 1 are later.
- [ ] 7.6 `openspec/project.md`, "Known limits", Anime: not read or not matched, and left to a person: `Title 2nd Season - 09` (finding 6), `Romaji (English) - S02E09` (finding 7), a streaming service's continuing numbering such as `S02E21` for S02E09 (finding 9); no preference for audio or subtitle language, so an English dub or another language's subtitles can rank first (finding 3); a season search does not ask by the romanised name, so an indexer that takes no identifier misses romanised batches; a short name added by hand that a longer name of the whole series holds makes the longer one read as a part's; a broadcast capture that names a channel and no source is taken as WEBRip; an anime mark cleared between a grab and its import holds the import; names added by hand are not used for films or by identification; TheTVDB's names are missing from a refresh of TMDb's record until TheTVDB's next.
- [ ] 7.7 `openspec/project.md`, "Known limits", Quality profiles and Release names: the placement is for anime series only; `BD` with a resolution is read; "The parser reads only what a name states" stays true.

Before the merge:

- [ ] 7.10 The four gates on the change's final code.
- [ ] 7.11 Slices 2, 3 and 6 reviewed by someone who did not write them, for the wrong file and the wrong episode: a release placed by its resolution that replaces a file, a low number under a name added by hand that maps to another season's episode, a name of two series that one series' search takes. Findings fixed, each with a test.

## 8. Owed on a real indexer after the merge

Not a slice of code. The check of 2026-12-03 is run again with its harness, against the same indexer (design.md, "What is owed on a real indexer"):

- [ ] 8.1 Replay the answers the check stored: no request.
- [ ] 8.2 Live: at most 40 requests in all, at least 2.5 seconds apart, `t=caps`, `t=search` and `t=tvsearch` only, nothing downloaded; the requests logged.
- [ ] 8.3 Compare with the report: S02E09 accepts the releases of finding 2; S01E05 and season 1 take the romanised `- 05` releases and the `(01-12)` batch once the name is added; finding 6's names stay refused.
- [ ] 8.4 The result to the private reviews folder; item 22 in project.md updated with the counts, and no real name.
