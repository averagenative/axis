# Tasks: release parsing closer to the arrs

The work is in fifteen slices. Each slice is one pull request: built, tested with its own test programs, and merged alone. The four gates run on each pull request on GitHub, as for any change. Every scenario in the spec deltas has a task for its test. Where it can be done, see the test fail with the rule switched off before the slice is committed.

Size says who can build a slice: **simple** is a slice a cheaper agent can build from this file and `design.md`; **hard** needs one that reads the code around it closely.

Order: by harm, then by dependency. Slice 1 comes first. Slices 2 to 11 change the parser and the words of what it reads, and do not depend on each other except where a slice says so. Slice 12 needs 11. Slices 13 and 14 change matching and come after the readings. Slice 15 comes last. If the owner takes the recommendation of open question 1, slices 7, 10 and 14 are after 1.0.

Every title, group and release name in a test, a fixture, a fuzz seed, a commit message or a document is made up, in the shape of the form it stands for (design.md, "Where this comes from"). None comes from the private study. Run `make check-made-up` and read `--titles` by eye before each commit.

Every slice also does these, which are not repeated below:

- **Rows first.** Its rows in `tests/fixtures/release/shapes.json` before its code: the new readings, the guards that keep today's reading for the near forms, and the refusals (design.md, "The regression guard"). See the new rows fail.
- **The corpora.** `/release/corpus/films`, `episodes` and `regressions`, `/release/after/corpus` (the anime corpus) and `/release/anime-forms-today` pass unchanged. A line whose reading the slice changes on purpose is changed in the same commit, and the commit names it with the reason.
- **The fuzz targets.** Its new words in `tests/fuzz/fuzz-release-parse.dict` and one seed in `tests/fuzz/corpus/fuzz-release-parse/`.
- **The private guard.** On the owner's machine, `axis-worker/arr-guard/run.sh` with the slice's branch and its base. The number must rise by about the slice's gain (design.md, "Baseline and targets") and no name may be lost without a reason given in the commit. The pull request states the two numbers, never a name. An agent without that folder asks the owner to run it.
- **project.md.** The known limits under Release names, Series or Anime say what the slice changes, in the same commit.

## 1. The guard (simple)

Build:

- [x] 1.1 `tests/test-release.c`: `/release/corpus/shapes` reads `tests/fixtures/release/shapes.json` as the other corpora are read, with two new labels: `holds` (what `axis_release_states()` says, written `seasons 1-6`, `episodes 2: 6,7,8`, `absolute 1-12`, `complete`, `date 2024-03-29` or `nothing <code>`) and `shape` (the slice and the form, for the reader; not compared). A line with `shape` and no `holds` is refused, so every row states what the name holds.
- [x] 1.2 `tests/fixtures/release/shapes.json`: rows for what each later slice keeps as it is today: `S01-S06`, `Seasons 1-3`, `S02E05.Part.2`, `Copper.Lanterns.Vol.2.2019`, `Glass.Harbour.Part.Two.2024`, `S04E14-2.Cooks`, `S01E02-04`, `Copper.Lanterns.2018.TS.x264-GROUP`, `[Group] The Lantern Keepers S03 - EP15 [1080p]`, `Copper.Lanterns.AKA.2019.DVDRip.x264-GROUP`, `The Lantern Keepers (US) S01E01`. These must pass before any slice changes the parser.
- [x] 1.3 `tests/tools/axis-release-audit.c --json`: prints `holds` with its code; later slices add their fields there in the same commit as the field.
- [x] 1.4 Not in the repository, on the owner's machine: `axis-worker/arr-guard/` with `run.sh`, the cases and the harness copied from the study's folder, and the number measured again on the current `main`, which holds more than `3586c8c` (the anime names change, once built, reads `BD1080`). The number on `main` is the baseline of slice 2.

Tests:

- [x] 1.10 `/release/corpus/checker` gains a line with `holds` that is wrong, and sees the checker report it.

## 2. A part, a range or a list of seasons, and batches (hard)

Build:

- [x] 2.1 `src/release/axis-release.h`: `AxisRelease.season_part` (0 when none, else 1 to 99) and `AxisRelease.seasons_listed`, with comments; the codes `partial_season` and `season_list`.
- [x] 2.2 `src/release/axis-release-parse.c`, after `season_words()` and the `S01` form of `token_season_episode()`: the part's words right after a season-only mark, with or without a lone hyphen between (design.md, A1, "A part"). Nowhere else.
- [x] 2.3 The same file, in `apply_mark()` or where marks are joined: the range from two season-only marks joined by a lone hyphen; from three or more in a row, each one more; from two with `Complete` before or after. Any other run of season-only marks keeps the first season and sets `seasons_listed`.
- [x] 2.4 `Ep`, `EP` and `Episodes` joined to a range are a range of absolute numbers; `Complete` after an absolute number, a range or an episode mark does not set `complete`; `NN - NNN` with `Batch` after it is a range, and the title ends before it (`strip_title_tail()`).
- [x] 2.5 `src/release/axis-release-episodes.c`: `axis_release_states()` gives nothing with `partial_season` or `season_list` before it looks at seasons.
- [x] 2.6 `src/modules/tv/axis-tv-state.c`: `axis_tv_match_release()` and `axis_tv_match_release_anime()` refuse both codes with the words of design.md, A1. Neither is counted in `held->mismatched` or among the absolute-only releases.
- [x] 2.7 `src/modules/tv/axis-tv-search.c`, the reasons' short phrases: "a part of a season", "a list of seasons".
- [x] 2.8 `src/identify/axis-identify-rules.c`: the words for a file on disk with either code.
- [x] 2.9 Read how a season's search falls back to its episodes, and check that a search whose only packs are refused as a part of a season falls back. Read how Grab it by force chooses the releases it is offered for, and check that both codes are among them. Fix either if not, in this slice.
- [x] 2.10 `tests/tools/axis-release-audit.c --json`: `season_part`, `seasons_listed`.

Tests:

- [x] 2.20 `shapes.json`, A1: every form of design.md, A1's table, with `holds`; the guards of 1.2 still pass.
- [x] 2.21 `/release/scenarios` or `/release/states`: the release-parsing scenarios A part of a season; A part's word in a film's title or an episode's title; Several seasons; Several seasons said to be complete; A list of seasons; A batch said to be complete; A batch by its word.
- [x] 2.22 `/tv/unit/match-shapes` (`tests/test-tv-unit.c`), a new table: for a standard series and an anime series, each A1 shape with what it holds or its code. The tv scenarios A part of a season (the refusal and the words), A range of seasons, A range beyond the data, A list of seasons. See the part's row fail with 2.2 switched off.
- [x] 2.23 `/tv/season-pack` (`tests/test-tv.c`) or a test beside it: a season's search where the stand-in indexer offers only `The.Lantern.Keepers.S02.Part.1...` and `...S02.Part.2...` falls back to the episodes, and the series' page counts nothing for them (tv scenario A part of a season).
- [x] 2.24 A test of Grab it by force with that release for S02E01 to S02E05: exactly those five are claimed (tv scenario A part of a season grabbed by force).
- [x] 2.25 `tests/test-identify-unit.c`: a file on disk named with a part of a season is not identified as an episode, with its words.
- [x] 2.26 `tests/fuzz/fuzz-release-parse.c`: a part only with one season and no episode; a range rises within its limit; `seasons_listed` never with a range.

Documentation:

- [x] 2.30 `docs/07-add-a-series.md`, "Season packs": a part or a volume of a season is refused, and why; the season's episodes are searched instead; Grab it by force for the episodes a part holds. The "What can go wrong" table: a row for each new reason.

## 3. Every episode a name states (hard)

Build:

- [ ] 3.1 `src/release/axis-release-parse.c`, `token_season_episode()`, `token_cross()` and `absolute_after_hyphen()`: chains of three or more numbers, each one more; a chain that skips gives nothing from the mark (design.md, A2, "Chains"). `S04E14-2.Cooks` stays episode 14.
- [ ] 3.2 `apply_mark()`: a repeat of the same season adds its episode, or the range with a lone hyphen between; `_NN` after `NxM` and `-xNN`; a repeat in another season makes the name hold two seasons (`cross_season`).
- [ ] 3.3 No absolute number after an `SxxEyy` or `NxM` mark from a lone hyphen or `Episode`; an `SxxEyy` or `NxM` mark after an absolute number is read too.
- [ ] 3.4 A decimal after a lone hyphen gives no number; `NN-NN-yyyy` is never a range of absolute numbers.
- [ ] 3.5 `src/modules/tv/axis-tv-state.c`: with no absolute number read for `- 12.5`, the anime matcher still refuses it as a half episode, with the words it uses today ("12.5 is not an episode number"). `name_has_half()` moves to where the refusal now happens, or goes if nothing calls it.
- [ ] 3.6 Read how a grab claims the episodes a release holds, and how an import records them: a chain of three claims and records all three.

Tests:

- [ ] 3.20 `shapes.json`, A2: every form of design.md, A2's table.
- [ ] 3.21 `/release/anime-forms-today`: the row `- 12.5` changes (no absolute number); the commit says so.
- [ ] 3.22 The release-parsing scenarios A chain; A chain of absolute numbers; A repeated mark; A chain that skips; A repeat in another season; An absolute number, then the episode; The start of an episode's title; A number in an episode's title; Half an episode; A date written with hyphens.
- [ ] 3.23 `/tv/unit/match-shapes`: a chain claims three episodes; `S01E24.S02E01` is refused as two seasons; `S02E21 - 40 Lanterns` for an anime series is no longer refused as `numberings_differ`; `- 07 - S01E07` for a standard series holds S01E05. The tv scenarios A double episode written as a chain and Episodes of two seasons. See the chain's row fail with 3.1 switched off.
- [ ] 3.24 `tests/test-tv.c`: an import of `The Lantern Keepers S02E06-07-08 720p HDTV-GROUP` records one file for three episodes, and a later search of S02E08 finds it held.
- [ ] 3.25 `tests/fuzz/fuzz-release-parse.c`: episodes stay in order without repeats, at most the limit of today.

## 4. Quality words that are not what they seem (simple)

Build:

- [ ] 4.1 `src/release/axis-release-parse.c`, `strip_extensions()`: the lowercase `.ts` rule of design.md, A3. Capitals and any other place stay telesync.
- [ ] 4.2 `src/release/axis-release-tables.c`: `HDDVD`, `HD-DVD`, `HD.DVD` as BluRay; `BD-25`, `BD-50`, `BD-66`, `BD-100` as Disc.
- [ ] 4.3 `Remux` loses to a stated WEB-DL or WEBRip, and is no source inside the group's word.
- [ ] 4.4 A last bracket that is a site is taken off before the group is read (`take_hyphen_group()` and `site_like()`).
- [ ] 4.5 The full disc rule of design.md, A3, in one function with a comment that says it is the one exception to "Nothing is inferred".

Tests:

- [ ] 4.20 `shapes.json`, A3: every form of design.md, A3's table, and the guards `Copper.Lanterns.2018.TS.x264-GROUP`, `Copper.Lanterns.2018.TS`, `Copper.Lanterns.2014.1080p.BluRay.x264.DTS-HD.MA.5.1-GROUP`, `Copper.Lanterns.2014.1080p.BluRay.REMUX.AVC.DTS-HD.MA.5.1-GROUP`.
- [ ] 4.21 `/release/nothing-inferred`: the scenarios No resolution in the name; A full disc that names no disc word; An encode. See the disc row fail with 4.5 switched off.
- [ ] 4.22 The scenarios A recording's file extension; A real telesync; HD DVD; Remux beside a stream; A site after the group.
- [ ] 4.23 `/quality/ladder/corpus` (`tests/test-quality.c`): a full disc is placed as Disc and taken only by Any quality.

## 5. Quality words (simple)

Build:

- [ ] 5.1 `src/release/axis-release-tables.c`: the words of design.md, B1. `NTSC` and `PAL` as soft DVD words. No word infers another field.
- [ ] 5.2 The two-word `HD TV` and `SD TV`, and a service joined to `HD`, `SD` or `UHD`, where the tables cannot hold them.

Tests:

- [ ] 5.20 `shapes.json`, B1, with the guards: a title with the word "Pal" keeps it; `[360p]` states no source.
- [ ] 5.21 The scenarios A fansub's 540p; A service joined to HD; A UHD Blu-ray encode.
- [ ] 5.22 `/quality/ladder/corpus`: 540p placed as 480p, 1440p as 1080p.

## 6. The front of a name (simple)

Build:

- [ ] 6.1 `take_front()` and `site_like()`: a site without `www` before a lone hyphen; `(site.tld)` at the front; a bracket of digits alone; a second short bracket after a leading group's bracket; a streaming service's word in a leading bracket read as the service.
- [ ] 6.2 A year in round brackets at the very front; a checksum bracket and a version that end the title; the checksum from the last bracket of eight hex digits.

Tests:

- [ ] 6.20 `shapes.json`, B2, with the guards: a title that holds a word ending in a domain's letters (`Copper.Lanterns.Co.2019`) keeps it; `[2019]` at the front of a film's name is not an index's number.
- [ ] 6.21 The scenario A site before the name.

## 7. Groups (simple; after 1.0 if open question 1 is taken)

Build:

- [ ] 7.1 `take_hyphen_group()`, `after_group()` and `take_bracket_group()`: the group forms of design.md, B3.
- [ ] 7.2 `src/release/axis-release-tables.c`: the short table of reposters' suffixes, our own, with no list copied from another project.
- [ ] 7.3 A tracker collective's tag stays a tag; a language word after the group is passed over.

Tests:

- [ ] 7.20 `shapes.json`, B3, with the guards: `-x264` and `-1080p` are no group; a title that ends in a hyphenated word before the year keeps it.
- [ ] 7.21 The scenarios A group after a lone hyphen; A reposter's suffix; A group with a hyphen.
- [ ] 7.22 `/release/group-guards`: still passes.

## 8. Episode words (hard)

Build:

- [ ] 8.1 `token_season_episode()`, `token_absolute()` and `season_words()`: the forms of design.md, B4. `S02 - E04` and `S03 - EP15` are read as today.
- [ ] 8.2 `token_cross()`: one digit after the `x` only when the mark stands alone; a year before the `x` is the season.
- [ ] 8.3 The words in other languages, each with its guard (`Series` and `S N` only where design.md says).
- [ ] 8.4 `NCOP` and `NCED` after a lone hyphen are specials' words.

Tests:

- [ ] 8.20 `shapes.json`, B4, with the guards: `The.Lantern.Keepers.Series.2019` is a title and a year; `Copper.Lanterns.S.2019` is no season; `1x1` inside a word is nothing.
- [ ] 8.21 `/release/anime-forms-today`: the row `- NCOP 01` changes; the commit says so.
- [ ] 8.22 The scenarios An episode word after a season; A season beside a hyphenated number; Words in other languages; One digit after the x.
- [ ] 8.23 `/tv/unit/match-shapes`: `S01.Ep07` holds S01E07 for a standard series; `S03 - EP15` is still refused as `season_and_absolute` for an anime series.

## 9. A language word that ends a title, and dates (simple)

Build:

- [ ] 9.1 `strip_title_tail()`: a language word written as a title word right before the quality words, `DL` or `Dubbed`, ends the title.
- [ ] 9.2 `token_date()`: the orders and forms of design.md, B7, each only when unambiguous.

Tests:

- [ ] 9.20 `shapes.json`, B7, with the guards: a film titled with a language word in the middle (`The.German.Lantern.2019`) keeps it; `04-07-2024` reads nothing.
- [ ] 9.21 The scenarios A language word after the title; Day and month in the other order; Day and month that cannot be told apart.
- [ ] 9.22 `/release/years`: still passes.

## 10. Edition words (simple; after 1.0 if open question 1 is taken)

Build:

- [ ] 10.1 `src/release/axis-release-tables.c`: `Fan Edit`, `2in1`, `Despecialized`, `Assembly Cut`, and `Directors` alone after the year.

Tests:

- [ ] 10.20 `shapes.json`, B7 editions, with the guard: a film titled "Directors" keeps its title.

## 11. Title parts (hard)

Build:

- [ ] 11.1 `src/release/axis-release.h`: `AxisRelease.title_parts` (up to four) and their count, with comments; `title` unchanged.
- [ ] 11.2 `src/release/axis-release-parse.c`, after `title_text()`: the splits of design.md, C1, and the forms that do not split.
- [ ] 11.3 `tests/tools/axis-release-audit.c --json`: `parts`.

Tests:

- [ ] 11.20 `shapes.json`, C1, with a `parts` label: each split, and each form that does not split.
- [ ] 11.21 The scenarios Two names joined by AKA; A romanised name and its English one; The word first or last; A country after the title.
- [ ] 11.22 `tests/fuzz/fuzz-release-parse.c`: at most four parts, each a piece of the title in order and not empty.

## 12. Chinese fansub forms (hard; needs 11)

Build:

- [ ] 12.1 `take_bracket_group()` and `read_name()`: the CJK lenticular brackets read as square ones; the title's own bracket; the number's bracket and its words (design.md, B6).
- [ ] 12.2 `cjk_episode()`: an episode written in Chinese with no season word before it, in its own bracket or right after the title.
- [ ] 12.3 The season-of-broadcast bracket and the subtitle brackets are neither title nor group.

Tests:

- [ ] 12.20 `shapes.json`, B6, every title in made-up words, with a title in CJK script made up for the test (no title of a real work), and the guard: a film whose title is in a bracket and has no number keeps it.
- [ ] 12.21 The scenario A title, then a number in its own bracket.
- [ ] 12.22 `/tv/unit/match-shapes`: an anime series' search takes `[Group][The Lantern Keepers][12END][720p]` for absolute 12.

## 13. Matching on parts (hard; reviewed)

Build:

- [ ] 13.1 `src/release/axis-release-match.c`, `axis_release_match()`: the three steps of design.md, C2, and the reason that names the part.
- [ ] 13.2 `src/acquire/axis-acquire-search.c`: for a search whose releases have parts, the store's titles whose name keys hold a part's key, at most twenty, in one query, added to the titles compared. Read how the lists' name filter fills `meta_title.name_keys` and do the same.
- [ ] 13.3 The imports (`axis-tv-import.c`, `axis-movies-import.c`) compare with one title: a release grabbed by its part is imported by it.

Tests:

- [ ] 13.20 `/release/match/parts` (`tests/test-release.c`): the scenarios Matched by a part; Parts that fit two titles; A part of one word; The whole first; and Another name, Two candidates and the two year scenarios unchanged. See Parts that fit two titles fail with the ambiguity across parts switched off.
- [ ] 13.21 `/tv/anime/romaji-english` (`tests/test-tv.c`): an anime series' search of S02E09 takes `[Group] Rantan no Mamoribito (The Lantern Keepers) - S02E09 [1080p]` (finding 7).
- [ ] 13.22 `/tv/parts-ambiguous`: when the store also holds a series named "Rantan no Mamoribito", the same release is ambiguous and not taken.
- [ ] 13.23 `/movies/search/aka-parts` (`tests/test-movies.c`): `Copper.Lanterns.AKA.Lantern.Hill.1965` is taken for one film and refused as ambiguous with both in the store.
- [ ] 13.24 `tests/fuzz/fuzz-release-match.c`: matching on parts agrees with a plain count done the other way round; no part is used when the whole fits.

Before the merge:

- [ ] 13.30 Reviewed by someone who did not write it, for a release matched to the wrong title. Findings fixed, each with a test.

## 14. A mini-series' episode (hard; reviewed; after 1.0 if open question 1 is taken)

Build:

- [ ] 14.1 `src/release/axis-release-after.c`: a function of its own, beside `axis_release_read_after()`, that reads `Part N`, `Part` and a word from One to Ten, `PartNN` and `N of M` right after one of a series' names (release-parsing, "A mini-series' episode can be read after a known title").
- [ ] 14.2 `src/modules/tv/axis-tv-state.c`, `axis_tv_match_release()`: for a series not marked as anime with exactly one season above 0, an absolute number alone, or the number of 14.1, names that season's episode when it exists, and the year, when stated, is the series' or one off.
- [ ] 14.3 Such a release is not counted among the absolute-only releases on the series' page.

Tests:

- [ ] 14.20 `/release/after/mini-series`: the scenarios A part after the series' name; A count of parts; A film's title by itself. `/release/after/leaves-parser` still passes.
- [ ] 14.21 `/tv/unit/match-shapes`: the tv scenarios A mini-series' episode; Beyond a mini-series' episodes; A one-season series marked as anime; An absolute number for a standard series (two seasons). See the first fail with 14.2 switched off.
- [ ] 14.22 `tests/fuzz/fuzz-release-parse.c` or a target of its own: the reading of 14.1 never fails and stays bounded.

Before the merge:

- [ ] 14.30 Reviewed by someone who did not write it, for the wrong episode: a series that gains a second season after a release was matched, a film of the series' name, a year off.

## 15. The guide and project.md (simple)

Documentation, each with a pass of the Google developer documentation style, in plain ASCII:

- [ ] 15.1 `docs/07-add-a-series.md`, "Grab a release that Axis cannot match by its name" and "What can go wrong": the reasons a part of a season, a list of seasons and episodes of two seasons; that a name with two titles matches by either; its Verified note.
- [ ] 15.2 `docs/04-find-and-download-a-movie.md`: a full Blu-ray disc is read as a disc and taken only by Any quality; a film's name in two titles.
- [ ] 15.3 `docs/23-troubleshoot-by-symptom.md`: rows for "a season pack in parts is never taken" and "a release with two titles is ambiguous".
- [ ] 15.4 `openspec/project.md`, Known limits, Release names: what is read now; what stays not read (compact numbering, a resolution or source inferred, dates that cannot be told apart, a tracker's tag as the group); the private count at the end of the change, as a count only.
- [ ] 15.5 `openspec/project.md`, Known limits, Anime: finding 7 is read; findings 6 and 9 stay; scene mappings are not planned.
- [ ] 15.6 `openspec/project.md`, Smaller items or Later: the slices left after 1.0, and compact numbering under the guards of open question 2.

Before the change is archived:

- [ ] 15.10 The private count on the last merge, stated in project.md as a count.
