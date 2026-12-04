# Release parsing closer to the arrs

## Why

Axis reads release names with its own parser, written from first principles. A private study on 2026-12-03 ran 2,186 names from the parser tests of two other media managers, Sonarr and Radarr, through Axis's parser at `3586c8c`. Axis read 1,342 of them as those tests expect (61 percent). Of the rest, it read 86 wrongly and 494 not at all; 209 differ by a choice Axis made on purpose, and 55 expect what only those programs do.

The wrong readings matter most. Axis never replaces a file with a better release by itself, so a wrong grab stays, and a release read as more than it is (a part read as the whole season) does more harm than one not read at all. Today a season search can take half a season as the whole, a search of season 1 a pack of six seasons, and a search of the whole series a batch of twelve episodes. A double or triple episode is read short, so the episode left out is downloaded again beside it.

The names not read cost releases that would have been taken: fansub resolutions such as `540p`, groups after a space, episode words in other languages, Chinese fansub forms, and names that carry two titles (finding 7 of the check of anime searches).

Sonarr and Radarr are published under GPL-3.0, and Axis is AGPL-3.0-or-later. This change adopts some of their behaviour, described in our own words and tested with made-up names of our own; it ports no code, no regular expression and no test case text of theirs.

## What changes

The work is in three groups, ordered by harm. Each slice is one pull request.

### A. Misreads that can cause a wrong grab, or refuse a good release

- **A part or a volume of a season** (`S02.Part.1`, `S04.Vol.1`, `S05.P1`, `S02 - Vol.02`) is read as that season and that part, never as the whole season. It holds nothing a search can take: it is refused with its own reason, and a person can still grab it by force for the episodes they name.
- **Several seasons** (`S01 - S06`, `Season 01 - Season 06`, `S02 S03 S04`, `Complete Series S01 S05`) are read as the range of seasons. Seasons listed with a gap (`S01 S02 S04`), and two seasons with nothing that says the ones between are there (`S01 S05`), are refused.
- **A batch** (`Ep01-12 Complete`, `01 - 119 [Batch]`) is read as its range of absolute numbers, never as the complete series.
- **Every episode a name states** is read: chains (`S02E06-07-08`, `04-05-06`), repeats of the same season (`S03E04.S03E05`, `3x07.3x08`, `S05E10 - S05E11`, `6x03_04`, `2x01-x03`). A chain that skips a number, and a repeat in another season, are refused.
- **No absolute number from an episode's own title**: `S02E21 - 40 Lanterns` and `[03x02] - Episode 2` state no absolute number. `- 07 - S01E07` keeps both numbers. A decimal (`- 12.5`) and a date with hyphens (`- 04-07-2024`) give no episode number.
- **Quality words that are not what they seem**: a final `.ts` after another source or a group is a file extension, not a telesync; HD DVD is read as BluRay, not DVD; `Remux` in a group or beside WEB-DL is no disc remux; `[www.site.tld]` at the end is no group; and a full Blu-ray disc that names no disc word (`Blu-ray AVC DTS-HD MA`, no encoder) is read as a disc, which every built-in profile but Any quality refuses.

### B. Names that are not read today

- **Quality words**: `360p` and `540p` (as 480p), `1440p` (as 1080p), `FHD`, `HD TV`, `SD TV`, the UHD Blu-ray forms (`UHDBD`, `UHDBDRip`, `UHDRemux`, `MBluRay`, `BDLight`), disc images (`2xDVD9`, `BDISO`), recordings (`TeleSynch`, `HDCAMRip`) and a streaming service's name joined to HD, SD or UHD (`AmazonHD`, `NetflixUHD`), and `[Web]`. A `540p` fansub release today has no resolution, and its title runs on into its checksum, so it matches nothing.
- **The front of a name**: a site without `www` (`example.org - `), `(example.org)`, an index's `[digits]`, and a second short bracket before the title.
- **Groups**: after ` - ` at the end, after a codec word with a dot, with dots in it (`-G.R.P`), with a hyphen in it (`-Some-Group`), a reposter's suffix after the group (`-GROUP-Pre`), a trailing `[Group]` after quality brackets, and the checksum in a later bracket.
- **Episode words**: `S01.Ep07`, `S01.E.02`, `S01EP02`, `S4.E1E3`, `S40 Ep10501 - Ep10505`, NxM with one digit (`1x1`, `3x9-3x10`), a year as a season (`2018x07`), `{01}`, `#812`, `Season 2 - Episode 03`, and words in other languages (`Temporada`, `Saison`, `Stagione`, `Sezon`, `Cap.203`, `Se.2 afl.5`, `Episodio 21`, `42. Bolum` with or without its accents).
- **A mini-series' episode**: for a series not marked as anime whose data has one season, `E07`, `Part 2` or `5of9` after its name is that season's episode.
- **Chinese fansub forms**: a group, a title and an episode number each in its own bracket (`[Group][<Chinese title>/The Lantern Keepers][12END][720p]`), the CJK lenticular brackets for square ones, an episode written in Chinese with no season word before it, and a number with the character for "episode" after it.
- **The tail**: unambiguous dates in other orders (`2019.17.03`, `03.27.2019`, `29-03-2024`, `190314`, `7th Apr 2025`), a language word that ends a title (`Copper.Lanterns.2.German.DL.720p`), and edition words (`Fan Edit`, `2in1`, `Despecialized`).

### C. Names that carry two titles

- `A AKA B`, `A (aka B)`, `A / B`, `Romaji (English)` and a title in Chinese, Japanese or Korean script before a Latin one are read into parts, besides the whole title.
- A name whose whole title fits no title is matched on its parts: it matches when the parts fit one title and no other, with the name's year held to every part, and a part of one word or of digits never matched alone. This covers finding 7 of the check of anime searches: `Rantan no Mamoribito (The Lantern Keepers) - S02E09`.

### The regression guard

- In the repository: a table of made-up names, one row per shape, read field by field by `tests/test-release.c` as the other corpora are, with rows that must keep today's reading beside each new one; seeds and words for the fuzz targets.
- On the owner's machine only: the 2,186 names and the study's harness, run by a script outside the repository, give one number, the names read as those tests expect. Each slice must raise it and never lower it. The baseline is 1,342 of 2,186; the target is about 1,414 after group A, 1,614 after B1 to B4 and B7, and 1,666 after C1 and B6 (design.md, "Baseline and targets"). Matching on parts and a mini-series' episode change matching, not reading, and are measured by their own tests.

## What does not change

- Axis's rules for what it takes: no upgrade by itself, one copy of each title, a pack only when all it holds is wanted, and an ambiguous name never a match.
- Nothing is inferred, but for the one form of a full Blu-ray disc, read as a disc so that a disc is never taken for an encode.
- What a name reads as when it is already read well: every line of the existing corpora keeps its reading, except the lines a slice names with its reason.
- The anime rules of `anime-names-and-quality` (merged as documents; not built yet) and of the anime matcher. Their refusals stay; this change only reads more of what they judge.

## Left out

- Scene mappings from TheXEM and Sonarr's own service: an outside dependency with no stated terms of use, data Axis could not ship, and someone else's numbering. Findings 6 and 9 of the anime check stay known limits.
- Upgrade and preference logic: counts of `REAL` and `REPACK2`, versions as upgrades. Axis does not upgrade by itself.
- Languages as a preference (112 names). Axis has no language preference; reading more language words would feed nothing. They do not break the reading of the rest of a name, except a title-cased language word before the quality words, which group B ends the title at.
- What the study counts as by design (209 names): a resolution or a source inferred from another word, a codec or an extension (133); tracker collectives' tags read as tags, with the encoder as the group (32); random text read as a title (29); a bare number after a title read only after a known title (16); dates before 1970 or far ahead (9); middle articles kept in the title key (4); `S1E1-6 of 6` read as episodes (2); a RAWHD quality (1).
- Compact numbering (`Series.104` as S01E04, 18 names): see open question 2 in `design.md`.
- Dates whose day and month cannot be told apart (`04-07-2024`): read as nothing, on purpose.
- Names of Japanese variety shows that begin with a broadcast date and a channel's code (7 names): their expected reading assumes season 1 when no season is stated, which Axis does not.
- An indexer's identifier alone as a match, and the native Newznab search by title after an empty search by identifier: not parsing; each would be a change of its own.

## Impact

- Capabilities: `release-parsing` (the readings, title parts, matching on parts, the one form of a full disc), `tv` (a part of a season, a list of seasons and a mini-series' episode, matched or refused).
- Code: `src/release/axis-release.h`, `axis-release-parse.c`, `axis-release-tables.c`, `axis-release-episodes.c`, `axis-release-match.c`, `axis-release-after.c`; `src/modules/tv/axis-tv-state.c`, `axis-tv-search.c`; `src/identify/axis-identify-rules.c` (the words of two new codes); `src/acquire/axis-acquire-search.c` (the titles compared for a name in parts); `tests/tools/axis-release-audit.c` (the new fields in `--json`).
- Database: none. No migration.
- Tests: `tests/test-release.c` with a new table `tests/fixtures/release/shapes.json`; `tests/test-tv-unit.c`; `tests/test-movies.c` and `tests/test-tv.c` for matching on parts; `tests/fuzz/fuzz-release-parse.c` and `fuzz-release-match.c`, their dictionaries and seeds.
- Documentation: `docs/07-add-a-series.md`, `docs/04-find-and-download-a-movie.md`, `docs/23-troubleshoot-by-symptom.md`; `openspec/project.md` (known limits, Release names, Series and Anime).
- Behavior that differs: some releases that were taken are refused (a part of a season, a list of seasons, a full disc, a chain that skips), some that were refused are taken (a `540p` fansub release, a name with a group after a space, a double episode written as a chain, a name in two titles), and a grab of a chain claims every episode it holds.
- Risk: a wrong match grabs a wrong file that no upgrade replaces. The slices that widen what is taken (matching on parts, a mini-series' episode, the season range) each have a test that fails with the rule switched off, and are reviewed by someone who did not write them.
