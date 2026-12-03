# Design

## Where this comes from

A private study on 2026-12-03 compared how Axis reads release names with how Sonarr and Radarr do. It read their parser tests as data, extracted 2,187 cases, and ran 2,186 of them through Axis's parser at `3586c8c` with a small harness. A case counts as read as they expect when every field the test states agrees: the title by its key, seasons, episodes, absolute numbers, date, source and resolution, group, checksum, revision, edition and languages.

| Class | Names |
| --- | --- |
| Read as they expect | 1,342 |
| Axis reads wrongly | 86 |
| Axis reads nothing where they read something | 494 |
| Different by Axis's design | 209 |
| Their expectation is specific to them | 55 |

The study, its harness and its data hold real titles and stay outside the repository, in the owner's private working folder (`axis-worker/`). This change states counts from it and no name. Every name here is made up, in the shape of the form it stands for.

Sonarr and Radarr are GPL-3.0. Nothing of theirs is ported: no code, no regular expression, no test name. Each rule below is written from what a form of name means, in our own words, and tested with our own names.

## The rules that order the work

- **No upgrade by itself.** Once an episode or a film has a file, Axis takes no other release for it unless a person does. A wrong grab stays.
- **A misread is worse than no reading.** A name not read is refused, and a person can still grab it by force. A name read as more than it is (a part read as the whole season) is taken, and stays.
- **One copy of each title.** A double episode read as one leaves the other episode wanted, and it is downloaded again beside the file that already holds it.

So group A (misreads) comes first, and every new reading in groups B and C has a guard: the near forms that must keep today's reading are rows of the same test table.

## What the code does today

- `src/release/axis-release-parse.c` reads a name with a tokeniser and fixed tables, no regular expressions. `mark_at()` reads the episode marks: `token_season_episode()` (`SxxEyy`, ranges, `E05` repeats), `token_cross()` (`NxM`), dates, `season_words()`, `absolute_after_hyphen()`, `token_absolute()` (`E123`, `EP123`), specials and bracketed batches. `apply_mark()` lets the first mark set the episodes; a later mark adds only what does not contradict them, and the rest becomes words not understood.
- `axis_release_states()` (`axis-release-episodes.c`) says what a name holds: a date, episodes of one season, whole seasons (a range), "Complete", or nothing with a code (`absolute_only`, `cross_season`, `no_episode`). The TV matcher (`axis_tv_match_release()` and `axis_tv_match_release_anime()` in `src/modules/tv/axis-tv-state.c`) and the identification of files on disk (`src/identify/axis-identify-rules.c`) both use it.
- `axis_release_match()` (`axis-release-match.c`) compares the title's key with each candidate's title, original title and other names, with the year rule. A name that fits two titles is ambiguous, and ambiguous is never a match.
- `axis_release_read_after()` (`axis-release-after.c`) is a second reading against one series' names. The TV module uses it for anime only, and only for a person's grab.

## A. Misreads

Each row says what a name reads as today, what it will read as, and what then happens to such a release. "Refused" means a search does not take it and its reason says why; every refusal here is about the name, so **Grab it by force** stays offered to an administrator.

### A1. A season mark that is not one whole season

| Form | Today | New reading | Afterwards |
| --- | --- | --- | --- |
| `The.Lantern.Keepers.S02.Part.1.1080p.WEB-DL-GROUP`, `S04.Vol.1`, `S05.P1`, `S02 - Vol.02`, `S04 Part 2`, `Season 2 Part 1` | The whole of season 2 | Season 2, part 1 (a new field, `season_part`) | Holds nothing: refused as `partial_season`, "it is part 1 of season 2, and its name does not say which episodes that is". A season search finds no pack and searches the episodes one by one, as it does today when no pack is acceptable. |
| `S01 - S06`, `Season 01 - Season 06` | Season 1 | Seasons 1 to 6 | A pack of seasons 1 to 6, judged as `S01-S06` is today: each season must exist, and a pack is taken only when every monitored episode it holds is wanted. |
| `S02 S03 S04` (each one more than the last) | Season 2 | Seasons 2 to 4 | As above. |
| `Complete Series S01 S05`, `S01 S05 Complete` | Season 1, complete | Seasons 1 to 5 | As above: "Complete" says the seasons between are there. |
| `S01 S05` with no hyphen and no "Complete"; `S01 S02 S04` | Season 1 | Nothing: a list (a new flag, `seasons_listed`) | Refused as `season_list`, "it names seasons 1, 2 and 4 and does not say it holds those between: a list of seasons is not matched". |
| `The.Lantern.Keepers.Ep01-12.Complete.1080p.BluRay.x264-GROUP` | Absolute 1, the complete series | Absolute 1 to 12; not complete | For a series not marked as anime, refused as any absolute number is (`absolute_only`). For an anime series, a batch judged by the anime rules: taken only as the episodes 1 to 12 map to, when all of them are wanted. |
| `[Group] The Lantern Keepers 01 - 119 [1080p] [Batch]` | Title "The Lantern Keepers 01", absolute 119 | Title "The Lantern Keepers", absolute 1 to 119 | As above. |

The reading, in detail:

- **A part.** Right after a mark that names one season and no episode (`S02`, `Season 2`), with or without a lone hyphen between, the word `Part`, `Pt`, `Vol` or `Volume` (any case, with or without a dot) and a number from 1 to 99 or a word from One to Ten, or the joined forms `Part1`, `Pt2`, `Vol2`, `P1`, is the season's part. Elsewhere these words are read as before: in a film's title (`Copper.Lanterns.Vol.2.2019.1080p` is the film "Copper Lanterns Vol 2"), after an episode mark (`S02E05.Part.2` is an episode whose own title has "Part 2"), and after a number for an anime series (the anime rules refuse `- 05 (Part 2)` already).
- **A range of seasons.** Two marks that each name one season and no episode, joined by a lone hyphen, the second higher (`S01 - S06`, `Season 01 - Season 06`); or three or more such marks in a row, each one more than the last; or two such marks with "Complete" before or after them. Today's `S01-S06` and `Seasons 1-3` are unchanged.
- **A list.** Season marks in a row that are not one of those forms. The parser keeps the first season, as today, and sets `seasons_listed`, so that no caller can take the first for the whole.
- **A batch.** `Ep`, `EP` or `Episodes` joined to a range (`Ep01-12`, `EP01-EP12`) is a range of absolute numbers, as `Episodes 01-12` is today. "Complete" after an absolute number, a range or an episode mark says that the batch is complete, not the series. Two numbers of two or more digits joined by a lone hyphen, the second larger, with the word `Batch` after them (bare or in a bracket), are a range of absolute numbers, and the title ends before the first. Without `Batch`, `Title 01 - 119` is read as today.
- **States.** `axis_release_states()` gives nothing, with the code `partial_season` or `season_list`, before it looks at whole seasons. The TV matcher and the anime matcher refuse them with the words above; the search's short phrase is "a part of a season" or "a list of seasons". Identification says "its name says it is part 1 of season 2, not an episode" and "its name lists seasons, not an episode". Neither is counted on the series' page (see open question 3).

### A2. Every episode a name states, and no number from an episode's title

| Form | Today | New reading | Afterwards |
| --- | --- | --- | --- |
| `The.Lantern.Keepers.S02E06-07-08.720p.HDTV.x264-GROUP` | Episodes 6 and 7 | Episodes 6, 7 and 8 | The grab claims all three, and the import records the file as holding all three, so episode 8 is not downloaded again. |
| `- 004-005-006 -` | Absolute 4 and 5 | Absolute 4, 5 and 6 | As above, for an anime series. |
| `S03E04.S03E05`, `3x07.3x08`, `S05E10 - S05E11`, `6x03_04`, `2x01-x03`, `S4.E1-S4E2` | The first episode only | Every episode named | As above. |
| `S01E01-03-05` (a chain that skips) | Episodes 1 to 3 | Nothing from that mark | Refused as `no_episode`: what lies between is not known. |
| `S01E24.S02E01` (a repeat in another season) | S01E24 | Episodes of two seasons | Refused as `cross_season`, as `S01E24-S02E01` is today. |
| `The Lantern Keepers S02E21 - 40 Lanterns`, `- [03x02] - Episode 2`, `5x09 - 250 Keys [720p]`, `S01E27 - 7-Bell Night` | The episode, and absolute 40 (or 2, 250, 7) | The episode only | For an anime series no longer refused as `numberings_differ`. For any other series nothing changes: the stray number was not used. |
| `[Group] The Lantern Keepers - 07 - S01E07 - Title (BD 1080p)`, `- 09 (S01E09)` | Absolute 7; `S01E07` dropped | Absolute 7 and S01E07 | A series not marked as anime takes it as S01E07 (refused today as `absolute_only`). For an anime series both numberings must name the same episode, as the anime rules require. |
| `[Group] The Lantern Keepers - 12.5 [1080p]`, `- 18.5.1` | Absolute 12 | No number | Refused as `no_episode`; for an anime series the second reading refuses it as a half episode, as it does today. |
| `The Lantern Keepers - 04-07-2024 HDTV 1080p` | Absolute 5 and 6 | No number (slice B7 reads the forms whose day is above 12 as dates) | Refused as `no_episode`. |

The reading, in detail:

- **Chains.** After an `SxxEyy`, an `NxM` or an absolute number, numbers joined by hyphens continue it when there are three or more and each is exactly one more than the one before. Two numbers stay a range, as today (`S01E02-04` is 2, 3 and 4). A chain that skips makes the whole mark not believed. A number lower than the episode after a hyphen still begins the episode's title (`S04E14-2.Cooks` is episode 14).
- **Repeats.** After `SxxEyy`, another mark of the same season adds its episodes: with a lone hyphen between, the range to it; otherwise that episode. The same holds for `NxM` and `_NN` after it (`6x03_04`), and for `-xNN` (`2x01-x03`). A mark of another season makes the name hold episodes of two seasons.
- **No absolute number after an episode mark.** Once a name has an `SxxEyy` or `NxM` mark, a number after a lone hyphen, or after `Episode` or `Ep`, is a word of the episode's title. Slice B4 adds the one form where a bare number after `SxxEyy` is an absolute number.
- **An absolute number first.** An `SxxEyy` or `NxM` mark after an absolute number is read as well, instead of being dropped.
- **Decimals and dates.** A number with a decimal part after a lone hyphen gives no number; the decimal stays a word not understood. Three numbers joined by hyphens whose last is a year believed are never a range.

### A3. Quality words that are not what they seem

| Form | Today | New reading | Afterwards |
| --- | --- | --- | --- |
| `The.Lantern.Keepers.S07E11.1080i.HDTV.DD5.1.MPEG2-GROUP.ts` | Telesync; no group | HDTV 1080i, the group GROUP | Judged as HDTV 1080p; today every built-in profile refuses it as a cinema recording. |
| `Copper.Lanterns.2018.DVDRip.ts` | Telesync | DVD | As above. |
| `Copper.Lanterns.2018.TS.x264-GROUP`, `Copper.Lanterns.2018.TS` | Telesync | Telesync, as today | Refused by the profiles, as today. |
| `The.Lantern.Keepers.S01E01.720p.HDDVD.x264-GROUP`, `1080p.HD-DVD.VC1` | No source, or DVD | BluRay of the stated resolution | Placed as a BluRay encode of that resolution. |
| `Copper.Lanterns.2014.1080p.WEB-DL.DD5.1.H.264.Remux-GROUP`; `[Group-Remux]`; `-GROUP-Remux` | Remux | WEB-DL; no source from the group's word | A stream is never taken for a disc remux. |
| `...HDTV.XviD-GROUP[www.example.org]` | The group "www.example.org" | The group GROUP; the site's tag taken off | Only the group changes. |
| `Copper Lanterns 2014 1080p Blu-ray AVC DTS-HD MA 5.1-GROUP`; `2160p UHD Blu-ray ... HEVC-GROUP`; `BD-50` | BluRay (an encode) | Disc | Refused by every built-in profile but Any quality, which takes a disc last. Today a disc of 40 GiB can be taken as an encode, and its import then stops with a message, since Blu-ray folders and disc images are recognised, not assembled. |

The reading, in detail:

- **`.ts`.** A final `.ts` written in lower case after a dot is a file extension, taken off as `.mkv` is, when the name before it states another source, an interlaced resolution or MPEG-2, or ends in a `-GROUP`. `TS` anywhere else, and a final `.TS` in capitals with none of these, stay telesync: when unsure, the release is refused.
- **HD DVD.** `HDDVD`, `HD-DVD` and `HD.DVD` are the source BluRay. Axis has no HD DVD quality, and HD DVD is the other high-definition disc of its time; reading it as DVD placed a 1080p encode below 480p.
- **Remux.** A stated WEB-DL or WEBRip wins over `Remux`. `Remux` that is part of the group's word (in the leading bracket, or after the group's hyphen) is not a source.
- **A site at the end.** A last bracket that is a site's name (`[www.site.tld]`, `[site.tld]`) is taken off as the front's is, before the group is read.
- **A full disc.** A name is read as the source Disc when it states Blu-ray (`Blu-ray`, `Blu ray`, `Blu.ray`, `BluRay`, `UHD Blu-ray`), states the disc's video codec by its own name (AVC, VC-1, MPEG-2, or HEVC with a hyphenated or spaced `Blu-ray`), and states no encoder and no copy word: not `x264`, `x265`, `H.264`, `H.265`, `BDRip`, `BRRip`, `Rip`, `Remux`, `Encode`. `BD-25`, `BD-50`, `BD-66` and `BD-100` join the disc words. This is the one place the parser goes beyond what a name states (the `release-parsing` delta changes "Nothing is inferred" to say so), and it errs to refusal: an encode named this way is refused rather than a disc taken.

## B. Names that are not read

Each slice adds readings where there were none. A reading still needs the title to match before anything is taken. The counts are the names in the study whose every gap is in that slice.

### B1. Quality words (54 names)

- Resolutions: `360p` and `540p` are read as 480p, the ladder's lowest; `1440p` as 1080p, the class below it. `FHD` is 1080p. These name a resolution; the class chosen is the one Axis has.
- Sources: `HD TV`, `HD.TV`, `SD TV` and `SD.TV` written as two words are HDTV, as `HDTV` and `SDTV` are. `MBluRay`, `BDLight`, `UHDBD`, `UHD2BD`, `UHDBDRip` are BluRay; `UHDRemux` is Remux and 2160p; `BDISO`, `2xDVD9`, `2DVD5` and `MDVDR` are Disc; `xvidvd` is DVD; `TeleSynch` is telesync; `HDCAMRip` and `NEWCAM` are cam.
- A streaming service joined to HD, SD or UHD (`AmazonHD`, `AmazonSD`, `NetflixHD`, `NetflixUHD`, `iTunesHD`, `HBOMaxHD`, `DisneyHD`, `MaxdomeHD`, `WebHD`) is WEB-DL and that service; `UHD` states 2160p, `HD` and `SD` state no resolution. `[Web]` in a bracket is WEB-DL.
- `NTSC` and `PAL` are DVD only when the name states no other source; they are soft words, so a title such as "Robo Pal" keeps its word.
- Why first in B: a `540p` fansub release has no resolution today, so the title runs on into the brackets after it (`[Group] The Lantern Keepers (540p) [0A1B2C3D].mkv` reads as the title "The Lantern Keepers 540p 0A1B2C3D", with no checksum), and it matches nothing.
- Not read, by design: a source from a resolution alone (`[360p]` is no HDTV), a resolution from a source (`NTSC` is no 480p). About five of the 54 names expect that, and stay apart.

### B2. The front and the end of a name (22 names)

- A site without `www` before ` - ` (`example.org - `, `example-site.co.za - `): a word with a known top-level domain, taken off the front. `(example.org) ` at the front likewise.
- A bracket of digits alone before the title (an index's number, `[123456]`), and a second short bracket after a leading group bracket (`[Group]_[XY]_The_Lantern_Keepers`), are taken off; a leading bracket that holds a streaming service's word (`[CR]`) is the service, not part of the title.
- A year in brackets at the very front (`(1995) Copper Lanterns`) is the year.
- A trailing checksum bracket and a version (`v2`) end the title when no quality word does (`[Group] Copper Lanterns - The Long Night v2 [0A1B2C3D].mkv`).
- The checksum is read from the last bracket of eight hex digits, also when another bracket comes before it.

### B3. Groups (about 73 names)

- After ` - ` at the end, after at least one quality word: `... FLAC 2.0 - SomeGroup` is the group SomeGroup.
- After a codec word joined by a dot, as the last word: `...H.264.GROUP`.
- With dots in it after the hyphen, when no part is a known word: `-G.R.P`, `-SOME.GROUP`.
- With a hyphen in it, when no part is a known word or a number: `x264-Some-Group`, `x264-X-GRP`.
- A reposter's suffix after the group: `-GROUP-Pre` and the like are taken off, and the group is the word before. The suffixes are a short table of our own in `axis-release-tables.c`, not copied from another project's list; a suffix not in it is read as the group, as today.
- A trailing `[Group]` after the quality brackets of a film's name, and a language word after the group (`-GROUP English`), which is passed over.
- Not changed, by design: a tracker collective's tag at the end stays a tag, and the encoder before it is the group. Seven of the names expect the tag as the group, and stay apart.

### B4. Episode words (66 names)

- After a season-only mark with no lone hyphen between, `Ep06`, `EP06`, `E.02`, `Ep.02` are that season's episode, as `S01 E02` and `S01.E02` are today: `S01.Ep07` is S01E07 (today season 1 and absolute 7, refused). `S01EP02` joined likewise. With a lone hyphen between (`S02 - E04`, `S03 - EP15`), the reading stays as today, because the anime rules refuse a season beside a hyphenated number on purpose.
- `S4.E1E3` (episodes 1 to 3 when joined by `E`), `S40 Ep10501 - Ep10505` (a range of five-digit episodes; the limit of four digits grows to five after a season mark only), `grp-lanterns01e11e12` (a mark joined to the end of a word after a hyphen, only when a quality word follows).
- `NxM` with one digit after the `x` (`1x1`, `7x6`, `3x9-3x10`), only when the mark stands alone between separators. A year as the season (`2018x07`), as season 2018.
- `{01}` after the title, and `#812`, are absolute numbers.
- `Season 2 - Episode 03` (the words written out, with a lone hyphen between) is S02E03.
- Words in other languages: `Temporada`, `Saison`, `Stagione`, `Sezon` and a number are a season, as `Season` is; `Series 1` only after a lone hyphen and before the end, a year in brackets or quality words; `S 01` (a lone `S` and a number) only before quality words. `Cap.203` is S02E03, `Cap.1204` S12E04, `Cap.211_220` S02E11 to S02E20. `Se.2 afl.5`, `afl.5-6-7` and `afl.5 en 6` are Dutch season and episode words. `Episodio 21` is absolute 21, as `Episode 21` is. A number before `Bolum` (with or without its accents) or `BLM` is an absolute number.
- A bare number right after `SxxEyy` or `NxM`, with nothing after it but brackets or the end (`S11E04 228`), is an absolute number beside the episode, which the anime rules check against it.
- `Title-03[`, `Title_2_[03]_`: an absolute number joined to the title by a hyphen or in its own bracket after an underscore.
- The slash form `(2024/S01E07/DSNP/WEB-DL/1080p/...)`: the bracket's parts read as words.
- `NCOP` and `NCED` after a lone hyphen are specials' words, not the title.

### B5. A mini-series' episode (17 names, after a known title)

- For a series not marked as anime whose data has exactly one season above 0, an absolute number alone (`Lantern.Bay.E07.720p`, `Lantern Bay - 07`, `Lantern Bay Episode 7`) names that season's episode of that number, when it exists. With one season, an absolute number and the episode's number are the same.
- A second reading after the series' own name (title, original title, and names added by hand once `anime-names-and-quality` is built) reads `Part 2`, `Part.Two`, `Part02` and `5of9` (`N of M`) right after the name as episode N. It is a function of its own beside `axis_release_read_after()` and changes nothing that reading reports. By itself the parser reads these as today: `Glass.Harbour.Part.Two.2024` stays a film's title.
- Not when the series has two seasons or more, is marked as anime, or the name states a year more than one off the series' or an air date that is not the episode's. A release matched this way is not counted among those that "state only an absolute episode number" on the series' page.
- The private count does not change: the parser's own reading is the same. These shapes are measured by their rows in the tests.

### B6. Chinese fansub forms (56 names; needs C1)

- A name that begins with a group in a bracket (square, or the CJK lenticular brackets U+3010 and U+3011, read as square ones) and has the title in a bracket of its own: a later bracket of one to four digits, alone or with `END`, the character for "finished" (U+5B8C) or the character for "episode" (U+96C6) after it, is the absolute number.
- An episode written in Chinese (U+7B2C, the number, then U+8BDD, U+8A71 or U+96C6) is an absolute number also with no season word before it, when it stands in its own bracket or after the title.
- A bracket that announces a season of broadcast ("new in October", with stars) and the brackets of subtitle languages and scripts after the number are not the title and not the group: the group is the leading bracket.
- The title's bracket is split by slice C1 where it holds two titles.

### B7. The tail (38 names)

- Dates in other orders, read only when unambiguous: `2019.17.03` (year, day above 12, month), `03.27.2019` (month, day above 12, year), `29-03-2024` and `14.01.2025` (day above 12, month, year), `190314` (two-digit year, month, day: a six-digit number after the title, a valid date not ahead of next year), `20190314` at the front, `7th Apr 2025`. A date whose day and month are both 12 or less is not read.
- A language word written as a title word right before the quality words, or before `DL` or `Dubbed` (`Copper.Lanterns.2.German.DL.720p`), ends the title, as a language tag in capitals does today. The language itself is read as before.
- Edition words: `Fan Edit`, `2in1`, `Despecialized`, `Assembly Cut`, and `Directors` alone after the year.

## C. Names that carry two titles

### C1. Title parts (15 names, and finding 7)

- `AxisRelease` gets `title_parts`, up to four, each a piece of the title, and their count. `title` stays the whole, so nothing that matches today changes.
- The title is split at: the word `AKA` or `a.k.a.` between two runs of words that each hold a letter (not when it is the first or last word: `Copper.Lanterns.AKA.2019` is the title "Copper Lanterns AKA", `Aka Lantern (2008)` the title "Aka Lantern"); `(aka ...)` inside the title; a slash with a space on each side; a slash between a run of CJK script and a run of Latin letters; a bracket at the end of the title that is not a year, not two or three capitals (a country: `The Lantern Keepers (US)` keeps one title) and not a known word (`Rantan no Mamoribito (The Lantern Keepers)`); and the change from CJK script to Latin letters at the start of a title (`<Chinese title>.The.Lantern.Keepers.S01E01`).
- A slash with no spaces between Latin words (`Lantern/Keepers`) stays one title.

### C2. Matching on any part

In `axis_release_match()`:

1. The whole title is matched first, exactly as today. When any candidate fits it, the answer is today's, and the parts are not used.
2. Otherwise each part that has two or more words with a letter, or three or more CJK characters, is fitted to every candidate with the name's year, by the same rule as a whole title. A part of one word, or of digits, is never matched alone.
3. When the parts fit one title and no other, it is a match; its reason names the part ("matches 'The Lantern Keepers' (2024) by the part 'The Lantern Keepers' of its name"). When they fit two or more titles, it is ambiguous, and its reason names them. When they fit none, it is no match.

The searches give the matcher the titles a part could mean. Today a search compares the title with the provider's titles of its name. For a release with parts, `axis-acquire-search.c` also compares the titles in the store whose name keys hold a part's key (`meta_title.name_keys`, filled where empty, as the lists' name filter does), at most twenty, with one query for all the parts of a search's releases. A part that is another known title's name then makes the release ambiguous, never a match for the wrong one.

This covers finding 7 of the anime check: `[Group] Rantan no Mamoribito (The Lantern Keepers) - S02E09 [1080p]` matches the series whose title is "The Lantern Keepers". It also covers films named `A AKA B` and a CJK title before a Latin one. The anime rules then judge the numbers, as for any name.

Risk: a shorter part can be another title's name. The guards are the whole first, the year on every part, no part of one word, ambiguity across every part, and the store's titles of each part's name. The slice is reviewed by someone who did not write it, for a release matched to the wrong title.

## D. Unsure: held, and a person asked

The owner agreed this on 2026-12-03, in a narrow form. When a search has no release it trusts, and a release would be taken but for one doubt of a short list, Axis keeps that release as a question and asks a person. Nothing else changes: a search takes what it takes today, refuses what it refuses today, and runs when it runs today.

A private survey classed every reason Axis refuses or holds a candidate today, and the reasons groups A to C add: 64 rows. 36 stay refused, 12 become questions, 6 are held for a person today (two of them become questions), 10 are preferences, and 2 are a plugin's. The survey names real releases and stays in the owner's private working folder, with the counts it took from the check of anime searches and the study.

### What the code does today

- A candidate passes, in order: the title match (`axis_release_match()`), the indexer's stated identifier (`axis_acquire_stated()`), the module's `judge()` (only when the title matched) or `unmatched()` (only when it did not), the blocklist, `axis_quality_decide()`, and last the plugins' `release.judge`, which sees accepted releases only (`read_releases()` and `evaluate()` in `src/acquire/axis-acquire-search.c`). Every reason is stored with the candidate (`movie_candidate.reasons`, `series_candidate.reasons`) and shown on the manual search page.
- A doubt about the title (`ambiguous`, or `no_match` from the indexer's identifier) is a fixed rule. Grab this one refuses every fixed rule. Grab it by force sets aside the rules about the name, after a tick that the person checked the release, and binds the grab to what the person names (`axis_acquire_grab_by_force()`).
- For a series, `judge()` does not run when the title did not match, so a search never learns what an ambiguous release would hold.
- The TV module already holds some releases for a person: one numbered beyond the data in part (`not_in_data`), one in the place of a file kept by hand or when Axis never replaces a file, an anime release whose number is read only after the series' name or under a provider's name (`bare_number`), and one downloaded before without a file (`had_before`). `axis_tv_reject_is_person_only()` counts them in `series_search.n_person_only`, and the notice `tv.held` counts the series whose episode's last search of that episode alone found one. A season's or a whole series' search that finds one holds it with no notice. Films have no such hold.
- A stored release can be grabbed for fifteen minutes (`indexers.cache_life`). Its fetch reference and its magnet are secrets, deleted with the stored search. After that a grab is refused: "the search that found it has expired: search again".

### The doubts that become questions

| Kind (`doubt`) | Today's reason | A question when | Never a question |
| --- | --- | --- | --- |
| 1. A name that fits two titles (`two_titles`) | `ambiguous` | This title is among the titles it fits, or it is the one title that fits and its year is not known. This covers a name whose parts fit two titles (C2), and the series of the library that share a name (`anime-names-and-quality`). | A name that fits no title, or only others |
| 2. A pack that may be partial (`season_list`) | `season_list`, from A1 | Two seasons and nothing between (`S01 S05`), found by a search of the whole series, with every season between in the data. The question names every episode of the seasons from the first to the last. | A list with a gap (`S01 S02 S04`), a part of a season, and any season search |
| 3. The indexer says another title (`identifier`) | `no_match` from the stated identifier | The name fits this title alone, and the indexer's identifier is another title's. | A name that fits several titles, or another title |
| 4. A number read two ways (`two_readings`), anime series only | `season_and_absolute`, `numberings_differ`, `absolute_ambiguous`, `bare_number`, and `no_such_episode` for continuing numbering | The name can be read as two episodes, or as one episode or none, and exactly one reading is an episode the search wants. The question names that reading. | Both readings wanted; neither; a reading that maps to no episode |

Kind 4 in detail, with *Tenkuu Rangers*, three seasons of twelve, an anime series whose absolute numbers are usable:

- **A season with a bare number.** `[Tsuki] Tenkuu Rangers S2 - 05 [1080p]`: S02E05, if the group's season is TheTVDB's, or absolute 5, which is S01E05.
- **Two numberings that disagree.** `[Tsuki] Tenkuu Rangers - S01E05 - 006 [1080p]`: S01E05, or absolute 6, which is S01E06.
- **Three digits after the name.** `[Tsuki] Tenkuu Rangers 101 [1080p]`: absolute 101, or S01E01, when the series has both.
- **A number read only after the series' name.** `[Tsuki] Tenkuu Rangers 137 [1080p]`: absolute 137, or no episode at all, since another title's name could carry the number. Held for Grab this one today.
- **A low number under a provider's name.** `[Tsuki] Sora no Senshi - 05 [1080p]`, when "Sora no Senshi" is one of the series' other names: absolute 5, which is S01E05, or episode 5 of a later season counted under that season's own name. Held for Grab this one today. With `anime-names-and-quality`, a name an administrator added under "Other names" is the whole series', and raises no question.
- **Continuing numbering.** `[Tsuki] Tenkuu Rangers S02E21 [1080p]`: the data has no S02E21, and absolute 21 is S02E09. Refused today as `no_such_episode` (finding 9 of the check of anime searches). The TV matcher reads it this second way only for an anime series whose absolute numbers are usable, only when the episode is beyond the season's count, and only when the absolute number is an episode of that same season.

There is no fifth kind. Two doubts were weighed and left out. `ambiguous_date` (two episodes aired on the date the name gives) is rare and is often a double bill. A part of a season (`partial_season`, A1) names no episodes, so a yes would have to name them, and naming them is what Grab it by force does. Both stay refused, with Grab it by force.

### What is not a question

- A fixed rule that protects the system: a sample, a password, an archive's or a program's extension, one part of an upload. And a name with no readable title.
- A release on the blocklist.
- A name that fits no title, another title, or a title a year more than one off. An identifier of another title on a name that fits several titles.
- A preference: the profile's qualities, a size, a rule, a language, retention, the profile's wait, an upgrade, a file kept by hand, Axis never replacing a file.
- What the search did not ask for: another episode, a season search's single episode, a pack that holds something not wanted, a grab in flight.
- A part of a season, a list of seasons with a gap, episodes of two seasons, a chain that skips, a decimal, a zero, a number not aired, a number no episode has, a special named by a word, a name under a part's own name (finding 6), two numbers after the name, and the other refusals of the reading after a series' name.
- `not_in_data` and `had_before`. They stay held for Grab this one and counted in `tv.held`: the first needs the numbering's tick, the second a person's judgment of a download that already failed.
- A plugin's refusal.
- A manual search's list, an upgrade, and a doubt at an import or about a file on disk.

### When a question is raised

A search raises questions after it has decided, and changes nothing it decided. All of these must hold:

1. **A search that may grab.** Any search but a manual search's list (`cause = 'list'`): scheduled, Search now, a retry, a new title's first search, a new profile's search, a season's fall back to its episodes. A manual search is a person's own look, and its page already offers Grab it by force.
2. **No clean candidate.** The search's own rules accepted nothing: its outcome is "none acceptable", and nothing waits for the profile's wait. A release a plugin refused after Axis accepted it counts as accepted, so a plugin's refusal never becomes a question. A search that grabbed, or whose grab failed, raises nothing.
3. **One doubt, and only it.** The release's only failing reason is one doubt of the list. Everything else passed: no other fixed rule, not on the blocklist, the profile accepts it, and the module's `judge()` accepts what the reading names for this search.
4. **What it fills is wanted.** The film, or every episode it names, is wanted, has no file and has no grab in flight. A question is never about an upgrade.
5. **Few.** At most three questions stand for one film, one episode, one season or one whole series: the three the profile would rank first. At most one question stands for one release and one title (its folded name, `name_key`).

What the search computes. For a film, nothing new: the decision is whole today. For a series, `read_releases()` calls the module's `judge()` as if the title matched when the only failing reason is a doubt of kind 1 or 3, and keeps what it says apart from the candidate's verdict. The candidate's verdict, reasons and rank stay as they are today. For kinds 2 and 4, the TV matcher returns, beside its refusal, the one other reading the doubt allows, and `judge()` judges that reading as it would a matched release; for a bare number, `judge()` already has its one reading. A question is raised only when `judge()` would accept that reading.

A later search that finds the same release again updates the question: `found_at` and the candidate move to that search, and nothing else changes.

### What is kept

One migration, named by the scheme of its day when it is built (`migration-names-by-time` is in progress), adds two tables of one form, `movie_question` and `series_question`:

| Column | What |
| --- | --- |
| `id` | `bigint` identity |
| `movie_id` or `series_id` | the title, `ON DELETE CASCADE` |
| `episode_ids` (series) | `bigint[]`: the episodes a yes is for, in order, at most as many as a grab by force may name |
| `scope`, `season_number` (series) | the search that raised it: `episode`, `season` or `series` |
| `numbering` (series) | the numbering the series followed when it was raised |
| `doubt` | `two_titles`, `season_list` (series), `identifier`, `two_readings` (series) |
| `doubt_text` | the doubt in one sentence |
| `reading_text` | what a yes takes it for, in words ("S02E09, by its absolute number 21") |
| `release_name`, `name_key`, `info_hash`, `protocol`, `size_bytes`, `quality`, `indexer`, `indexer_id`, `published_at` | the release, as its candidate has them |
| `candidate_id` | the latest search's candidate, `ON DELETE SET NULL`, with an index |
| `raised_at`, `found_at` | when it was raised, and when a search last found its release |
| `answer`, `answered_by`, `answered_at` | `yes` when a person said yes and the release could not be grabbed at once; else null |

- A unique constraint on the title and `name_key`. A question that ends is deleted, so the constraint is plain.
- No fetch reference and no magnet. They stay secrets of the stored search, deleted with it, as today.
- The texts have the candidates' limits and are cut by `axis_acquire_text_cut()`.
- `data/schema-manifest.txt` is written again, and the schema check's rule that a foreign key has an index passes.

### How long a question stands

A question stands while all of these hold:

- It has no answer, or its answer is yes and nothing took the release yet.
- Its release is not on the title's blocklist.
- What it fills is still wanted: the film, or every episode it names, is monitored, wanted, has no file and has no grab in flight. For a series, the numbering is the one it was raised under.
- A search found its release in the last 14 days (open question 1).

The readers (the card, the tab, the notice) apply these conditions in their query, so a question that no longer stands is never shown. The module's follow-up, where the prune of searches runs, deletes the questions that no longer stand and writes one line in the title's history for each: "The question about `[Tsuki] Tenkuu Rangers 137 [1080p]` ended: S06E12 was grabbed." A clean release found later is grabbed by the search, as today, and that grab ends the question.

A yes for one title ends the same release's question for every other title: a release is of one title. A no ends it for this title only.

### Yes, take this one

The yes is a person's grab with Grab this one's rules, where only the doubt is set aside.

- **At once, while the stored release lives.** When the question's candidate belongs to a search that has not expired, the yes grabs it through the path of Grab it by force (`axis_acquire_grab_by_force()`), with these differences:
  - The rules set aside are exactly the question's doubt. Any other fixed rule refuses the grab.
  - The person's yes is the tick that they checked the release.
  - It is bound to what the question names: the film, or the question's episodes.
  - Nothing is replaced, since what a question fills has no file and no grab in flight.
  - The checks are those of any grab: the blocklist, in flight, the destination online, a client for the protocol, and the plugins' `grab.before`. A digest of the question (its release, what it names, the series' numbering, the title's profile) makes a post sent after any of it changed send nothing and show the card again.
  - It is recorded as by hand, with the person's name and the doubt set aside, in the history and the audit. Its import is a forced grab's: bound, and its file is marked as made by a person.
  - A failure is followed by no automatic search, as for any grab by hand (`movies.hand_failed`, `tv.hand_failed`).
- **Later.** When the stored release has expired, the yes is kept on the question (`answer = 'yes'`), and a search of what the question fills is queued at once, as Search now does. That search, and any search while the yes stands, takes the release when it finds it again: by its info-hash, or without one by its folded name and protocol, from any indexer. It is taken first, before any other accepted release, as the person's grab, by the same function and with the same checks. The history says "Taken by a search on root's yes of 2026-12-03". When the search does not find it, nothing is taken for the yes, and the search goes on as any search does: a clean release it finds is taken, and the yes ends.
- **Forget this answer.** A yes that waits is shown on the card with the date and the person, and the button **Forget this answer**, which makes it a question again.

Before the click, the row says what a yes does: "Axis downloads it for S06E12 of Tenkuu Rangers, as if you chose it with Grab this one." A person who wants other episodes uses Grab it by force from the manual search, as today.

### No, never this one

- The release goes on the title's blocklist as a person's block (`AXIS_ACQUIRE_BLOCK_PERSON`), with the text "Answered no to a question:" and the doubt's sentence, the person's name, its info-hash and its folded name. It then matches from any indexer, for the whole film or the whole series, as any person's block does.
- **Unblock** on the blocklist undoes it. The question does not come back by itself; the next search that finds the release may raise it again.
- A no does not cover the release group (open question 2).

### Where a person answers

- **The card.** On a film's page and a series' page, a card **Needs your answer** (anchor `#questions`), shown to administrators while a question stands. Each question is one row:
  - the release's name;
  - the doubt in one sentence ("Two titles have this name: Copper Heron (1995) and Copper Heron (2011), and the name has no year.");
  - what a yes does;
  - what helps a person tell: the indexer, the size, the quality, when it was published, when a search last found it, and for a series the episode's title and air date;
  - **Yes, take this one** and **No, never this one**.

  For a low number under a provider's name, the row also says that adding the name under "Other names" makes Axis take such releases itself, with a link to that card (`anime-names-and-quality`).
- **The list.** A tab **Needs your answer** on Movies, Wanted and on TV, Wanted (`?state=questions`), beside **Needs attention**, with its count (open question 3). It lists every standing question, grouped by title, newest first, each row as on the card, with a link to the title's card.
- **Who.** Administrators only. A viewer sees no card, no tab and no count, and the tab answers 403. Each answer is a form post with the session's CSRF token and the question's digest: `POST /films/{id}/questions/{qid}/yes`, `/no` and `/forget`, and the same under `/series/{id}`. A GET of those addresses is refused. No answer comes from a link, a notice, a plugin or the API.
- **After the answer.** The card comes back with the row gone, or with the yes that waits, and a line says what was done: "Sent to the download client for S06E12", "Blocked for Tenkuu Rangers", "Axis takes it when a search finds it again: a search starts now".
- **The manual search page.** A release that is a question says "Asked on the series' page" (or the film's) in its row. Nothing else on that page changes.

### The notice

- **Kinds.** `movies.question` and `tv.question`, under "Waiting for you".
- **One for each title.** The subject is the title's id, the number is its standing questions, and "newest" is its highest question id. The sentence says "Axis is not sure of 2 releases of Tenkuu Rangers: answer whether to take them." The link opens the title's card: "Answer on the series' page". A second question on the same title raises the number, which brings back a notice a person dismissed.
- **More than five titles** are one notice with their number, as the bell does for every kind (`AXIS_ATTENTION_MAX_OF_A_KIND`): "Axis is not sure of releases for 7 series", linking to the Wanted tab. The source applies it itself, as the others do.
- **One cause, one notice.** A film or an episode with a standing question is not counted in `movies.attention` or `tv.attention`, and an episode is not counted in `tv.held` for its question.
- **The end.** The notice ends when the title has no standing question.
- **Outside Axis.** Through `notices-outside-axis`, a new notice is told as `attention.raised` and its end as `attention.ended`, with nothing new built for it. A title's further questions change its number, which tells nothing outside, so one message stands for a title however many questions follow. The message carries the sentence and the link; the answer is given on the page, after signing in.
- **One statement.** Each source is one bounded statement over the question table and the title's state, within the reading's deadline, as the other sources are.

### What does not change

- **Scheduled searches.** Their pace, their back-off and their requests are today's. A search that raised a question grabbed nothing, so its back-off doubles as for any such search.
- **Indexer requests.** A question, its end and a no make no request. A yes makes what a person's grab makes and, when the stored release has expired, the one search Search now would make.
- **What a search takes.** No search takes a doubtful release, except on a person's yes.

### The anime holds, the anime change and plugins

- **The anime holds.** `bare_number`, in both its forms, leaves `axis_tv_reject_is_person_only()`: such a release is a question of kind 4, or nothing. `tv.held` keeps `not_in_data`, `kept_by_hand`, `upgrades_never` and `had_before`. The attention requirement "Releases that wait for a person have their own notice" changes to say so (the attention delta). The tv requirement on names numbered absolutely is unchanged: such a release is still taken only by a person's own grab, and a yes is one.
- **With `anime-names-and-quality`** (recommended: build it first). Its "Other names" card ends the low-number question for good: a name added there is the whole series', so a search reads its low numbers. Its comparison with the library's series that share a name makes more releases ambiguous, and each that would be taken but for that becomes a question of kind 1, not a silent refusal. Its sentence about adding a name under "Other names" is shown on the question's row. Group D modifies no requirement that change modifies: its tv requirements are added ones.
- **Plugins.** A plugin never sees a question's release (`release.judge` is asked of accepted releases only), cannot answer a question, and is asked `grab.before` for a yes's grab as for any grab.

## The regression guard

Two guards that do different jobs.

### In the repository

- **A table of shapes.** `tests/fixtures/release/shapes.json`, one made-up name a line, read by a new test `/release/corpus/shapes` in `tests/test-release.c` exactly as the other corpora are: every field the line labels must be read as labelled, and every field it does not label must be not found. Each line names its slice and its form (`"shape": "A1 part of a season"`). Two labels are new: `holds`, what `axis_release_states()` says (`"seasons 1-6"`, `"episodes 2: 6,7,8"`, `"nothing partial_season"`), and `parts`.
- **Three kinds of row.** A new reading for each form a slice fixes; beside it, a guard that keeps today's reading for the near form that must not change (a film titled "Part Two", `S04E14-2.Cooks`, a real `TS`, a title that ends in "AKA", `Title (US)`, `S02 - E04`); and a refusal (`S01 S02 S04`, `- 04-07-2024`).
- **Rows first.** Each slice adds its rows before its code, sees them fail, then makes them pass. The existing corpora (films, episodes, regressions and anime: 508 lines) must pass unchanged, except a line the slice names in its commit with the reason (`S01E01-03-05`, read today as episodes 1 to 3, reads as nothing).
- **The TV side.** `tests/test-tv-unit.c` gets a table for `axis_tv_match_release()` and `axis_tv_match_release_anime()`: one row per shape, with what it holds or its refusal code, for a standard series, an anime series and a one-season series.
- **Fuzzing.** Each slice adds its words to `tests/fuzz/fuzz-release-parse.dict` and a seed to its corpus. `fuzz-release-parse.c` checks the new fields: a part from 1 to 99 only with a season and no episode, a season range that rises within its limit, at most four parts, each a piece of the title in order and not empty. `fuzz-release-match.c` checks that matching on parts agrees with a plain count done the other way round, and that no part is used when the whole fits a candidate.
- **The audit tool.** `tests/tools/axis-release-audit.c --json` prints the new fields (`season_part`, `seasons_listed`, `holds`, `parts`), so the private harness can read them.
- **Made-up names.** `make check-made-up`, and `--titles` read by eye, before each commit.

### On the owner's machine only

- **Where.** `axis-worker/arr-guard/` in the owner's private working folder, outside the repository: a script `run.sh` and a copy of the study's cases (`cases.jsonl`, `names.txt`) and harness (`build.sh`, `extra.c`, `compare.py`). Nothing of it is committed, and its output stays there.
- **What it does.** `run.sh <checkout> [<base>]` builds the audit tool from a checkout as the study did, reads the 2,186 names, compares each reading with the expectation, and prints one number: the names read as those tests expect, out of 2,186. With a base commit it prints the base's number too, and the names whose reading changed, gained and lost, to a file in that folder. It takes a few minutes at most and is not part of `make check` or of GitHub's checks.
- **The rule.** A slice's number must be higher than its base's, and no name may be lost unless the slice's commit says why (the four two-season forms of A1, for instance, are refused on purpose). A slice that reads nothing new by itself (B5, C2) must leave it unchanged. The pull request states the two numbers; never a name.
- **A new field.** When a slice adds a field to the audit tool, `compare.py` learns to read it in the same step (a part of a season against their partial season, a season range against their seasons, a part against their title), and the base is measured again with the new script, so that both numbers use one rule.
- **What the repository may say.** Counts, such as "1,342 of 2,186". Never a name, a group or a release from the study.

### Baseline and targets

The baseline is 1,342 of 2,186 (61 percent) at `3586c8c`. "No other gap" counts the names whose every gap is in the slice; the target leaves out the names that stay apart on purpose. Each slice's number is measured again on its own base, so these are a guide, not a promise.

| Slice, in the order of work | No other gap | Target | Count after |
| --- | --- | --- | --- |
| A1 seasons | 16 | 12 (four two-season forms without "Complete" are refused on purpose) | 1,354 |
| A2 episodes | 37 | 32 (four half episodes they map to specials from their own data; one date they refuse whole) | 1,386 |
| A3 quality misreads | 29 | 28 (a UHD disc they place at 1080p) | 1,414 |
| B1 quality words | 54 | 45 (about five expect a source inferred from a resolution) | 1,459 |
| B2 the front | 22 | 18 | 1,477 |
| B3 groups | 73 | 57 (seven expect a tracker's tag as the group; the narrowest forms may stay) | 1,534 |
| B4 episode words | 66 | 50 | 1,584 |
| B7 a language word that ends a title, and dates | 22 | 18 (ambiguous dates refused on purpose) | 1,602 |
| B7 editions | 16 | 12 | 1,614 |
| C1 title parts | 15 | 12 | 1,626 |
| B6 Chinese fansub forms | 56 (45 without B3) | 40 | 1,666 |
| C2 matching on parts | 0 (matching, not reading) | 0 | 1,666 |
| B5 a mini-series' episode | 17 | 0 (read after a known title; measured by its tests) | 1,666 |

With every slice, about 1,666 of 2,186 (76 percent). The most the slices' names could add is 406, to 1,748 (80 percent), and about 22 of those expect what Axis refuses on purpose. The other 438 names are the 394 with a gap by design, specific to them or in language words; the 35 compact numbers and mini-series' episodes, read after a known title if at all; and 9 left out (variety shows, a year after the quality words).

## Order of the work

Group A first, then B, then C, with one exception for a dependency: the slices that change the reading alone come first (A1 to A3, B1 to B4, B7, C1, then B6, which needs C1 and gains more after B3), and the two that change matching come last (C2 in the matcher and the searches, B5 in the TV matcher). A1 also gives the TV module and identification the words of its two new codes, and nothing else outside the parser. Each slice is one pull request, built, tested and merged alone; `tasks.md` lists them in order.

Group D reads no name differently, so the private count does not apply to it. It may be built beside B and C, after slice 1, with two dependencies: kind 2 needs A1 (slice 2), and kind 1 gains the names in parts once C2 (slice 13) is built. It comes after `anime-names-and-quality` where both touch the anime holds.

## Decided with the owner on 2026-12-03: each as recommended

1. **Is all of group B in 1.0, or is the tail cut?** Every slice of B has 16 names or more, so a cut by count would keep almost all of it, and would keep the groups (73 names), which change no grab. **Recommendation: cut by effect, not by count.** In 1.0, the slices that let a release be found or matched: all of A, B1, B2, B4, the language word and the dates of B7, C1, B6 and C2, about 1,590 of 2,186. After 1.0: B3 (a group changes the group in a file's name and a profile rule that names a group, and nothing else), the editions of B7 (names and identification only), and B5 (it widens what a search takes, for a rare form that Grab it by force already covers). With those, about 1,666.
2. **Compact numbering (`Series.104` as S01E04, 18 names).** By itself it must never be read: `104` can be an anime's absolute number, the end of a title ("Lantern Keepers 104" could be a film), or the 104th episode of a long single season. It would be safe only after the series' own name, for a series not marked as anime, with three digits (season 1 to 9) or four (season 10 to 99) right after the name and before a quality word or the group, no other episode mark in the name, the season and episode in the series' data, and fewer episodes in the whole series than the number, so that it cannot be an absolute number. **Recommendation: not in 1.0; keep the known limit.** Such names are rare today, and Grab it by force covers them. If it is wanted later, read it under those guards as a person's grab only, as a bare anime number is.
3. **Should a refused part of a season say so on the series' page?** Today the page counts releases numbered for episodes the data lacks. **Recommendation: no count.** The release's reason on the manual search page says what it is, and a season search that finds only parts searches the episodes one by one, so nothing waits for a person. Revisit if owners ask why a split season is never taken whole.

## Group D, decided with the owner on 2026-12-03: each as recommended

1. **How long does a question live?** It could live until what it fills is filled, for a fixed time after it was raised, or for a time after a search last found its release. **Recommendation: 14 days after the last search that found its release.** That is twice the longest time between searches by default (7 days), so one slow week does not end it, and a release an indexer dropped stops being asked about. When the back-off is set longer than 7 days, a question may end before the next search; that search raises it again if it finds the release.
2. **Does "No, never this one" cover the release group?** **Recommendation: no.** A group that mislabels one release labels most of its releases rightly, and a person's no is about one release. The block matches the release by its info-hash and its folded name from any indexer, as a person's block does today. A rule against a group is a profile rule, which a person can already write.
3. **What is the list called, and where is it?** It could be a menu entry of its own, a tab of Wanted, or a part of the Needs attention page. **Recommendation: a tab "Needs your answer" on Movies, Wanted and TV, Wanted, beside "Needs attention".** The menus stay as they are, Wanted is where a person looks for what is missing, and the notice opens the title's card anyway. "Needs your answer" says what to do; "Unsure", "Held" and "Questions" say less.
