## ADDED Requirements

### Requirement: A season mark that is not one whole season is read as what it is
Right after a mark that names one season and no episode, with or without a lone hyphen between, the word `Part`, `Pt`, `Vol` or `Volume` with a number from 1 to 99 or a word from One to Ten, or the joined forms such as `Part1`, `Vol2` and `P1`, SHALL be read as a part of that season, and what the name holds SHALL be nothing, with the code `partial_season`. These words SHALL be read as before anywhere else: in a film's title, after an episode mark, and after an absolute number. Two marks that each name one season and no episode, joined by a lone hyphen with the second higher, three or more such marks in a row each one more than the last, and two such marks with `Complete` before or after them, SHALL be read as the range of seasons from the first to the last. Season marks in a row in any other form SHALL be read as a list, and what the name holds SHALL be nothing, with the code `season_list`. `Ep`, `EP` or `Episodes` joined to a range SHALL be read as a range of absolute numbers. `Complete` after an absolute number, a range or an episode mark SHALL NOT make the name the complete series. Two numbers of two or more digits joined by a lone hyphen, the second larger, followed by the word `Batch`, SHALL be read as a range of absolute numbers, and the title SHALL end before the first.

#### Scenario: A part of a season
- **WHEN** `The.Lantern.Keepers.S02.Part.1.1080p.WEB-DL.DD5.1.x264-GROUP`, `The.Lantern.Keepers.S04.Vol.1.1080p.WEBRip.x264-GROUP`, `The.Lantern.Keepers.S05.P1.1080p.BluRay.x265-GROUP` or `[Group] The Lantern Keepers S02 - Vol.02 [BD 1080p]` is read
- **THEN** the season and its part are read, and it holds nothing, with the code `partial_season`

#### Scenario: A part's word in a film's title or an episode's title
- **WHEN** `Copper.Lanterns.Vol.2.2019.1080p.BluRay.x264-GROUP` or `The.Lantern.Keepers.S02E05.Part.2.1080p.WEB-DL.x264-GROUP` is read
- **THEN** the first is the film "Copper Lanterns Vol 2" of 2019, and the second holds episode 5 of season 2, as before

#### Scenario: Several seasons
- **WHEN** `The Lantern Keepers S01 - S06 BluRay 1080p x264-GROUP`, `The Lantern Keepers Season 01 - Season 06 BluRay 1080p x264-GROUP` or `The Lantern Keepers S02 S03 S04 1080p BluRay x265-GROUP` is read
- **THEN** it holds the seasons from the first to the last

#### Scenario: Several seasons said to be complete
- **WHEN** `The Lantern Keepers Complete Series S01 S05 1080p BluRay x265-GROUP` is read
- **THEN** it holds seasons 1 to 5

#### Scenario: A list of seasons
- **WHEN** `The Lantern Keepers S01 S02 S04 1080p BluRay-GROUP` or `The Lantern Keepers S01 S05 1080p BluRay-GROUP` is read
- **THEN** it holds nothing, with the code `season_list`

#### Scenario: A batch said to be complete
- **WHEN** `The.Lantern.Keepers.Ep01-12.Complete.1080p.BluRay.x264-GROUP` is read
- **THEN** the absolute numbers are 1 to 12, and it is not the complete series

#### Scenario: A batch by its word
- **WHEN** `[Group] The Lantern Keepers 01 - 119 [1080p] [Batch]` is read
- **THEN** the title is "The Lantern Keepers" and the absolute numbers are 1 to 119

### Requirement: Every episode a name states is read
After an `SxxEyy` mark, an `NxM` mark or an absolute number, three or more numbers joined by hyphens, each one more than the one before, SHALL be read as those episodes; a chain that skips a number SHALL make the mark not believed. Another mark of the same season after an `SxxEyy` or `NxM` mark SHALL add its episodes: with a lone hyphen between, the range to it; otherwise that episode. `_NN` after an `NxM` mark and `-xNN` SHALL add the episode or the range. A mark of another season SHALL make the name hold episodes of two seasons. An `SxxEyy` or `NxM` mark after an absolute number SHALL be read as well. A number lower than the episode after a hyphen SHALL still begin the episode's title.

#### Scenario: A chain
- **WHEN** `The Lantern Keepers S02E06-07-08 720p HDTV-GROUP` is read
- **THEN** it holds episodes 6, 7 and 8 of season 2

#### Scenario: A chain of absolute numbers
- **WHEN** `[Group] The Lantern Keepers - 004-005-006 - Title [720p]` is read
- **THEN** the absolute numbers are 4, 5 and 6

#### Scenario: A repeated mark
- **WHEN** `The.Lantern.Keepers.S03E04.S03E05.720p.HDTV.x264-GROUP`, `The.Lantern.Keepers.3x07.3x08.720p.HDTV-GROUP`, `The Lantern Keepers S05E10 - S05E11 720p HDTV-GROUP`, `The.Lantern.Keepers.6x03_04.720p.HDTV-GROUP` or `The.Lantern.Keepers.2x01-x03.720p.HDTV-GROUP` is read
- **THEN** every episode it names is read

#### Scenario: A chain that skips
- **WHEN** `The.Lantern.Keepers.S01E01-03-05.720p.HDTV.x264-GROUP` is read
- **THEN** no episode is read from the mark

#### Scenario: A repeat in another season
- **WHEN** `The.Lantern.Keepers.S01E24.S02E01.720p.HDTV.x264-GROUP` is read
- **THEN** it holds nothing, with the code `cross_season`

#### Scenario: An absolute number, then the episode
- **WHEN** `[Group] The Lantern Keepers - 07 - S01E07 - Title (BD 1080p)` is read
- **THEN** the absolute number is 7 and it holds episode 7 of season 1

#### Scenario: The start of an episode's title
- **WHEN** `The.Lantern.Keepers.S04E14-2.Cooks.720p.HDTV-GROUP` is read
- **THEN** it holds episode 14 of season 4, as before

### Requirement: An episode's own title gives no episode number
Once a name has an `SxxEyy` or `NxM` mark, a number after a lone hyphen, or after `Episode` or `Ep`, SHALL be read as a word of the episode's title, not as an absolute number. A number with a decimal part after a lone hyphen SHALL give no episode number. Three numbers joined by hyphens whose last is a year believed SHALL NOT be read as a range of absolute numbers.

#### Scenario: A number in an episode's title
- **WHEN** `The Lantern Keepers S02E21 - 40 Lanterns 1080p WEB-DL-GROUP`, `The Lantern Keepers - [03x02] - Episode 2` or `The Lantern Keepers 10x12 - 7 Bells 720p HDTV-GROUP` is read
- **THEN** no absolute number is read, and the episode is read as before

#### Scenario: Half an episode
- **WHEN** `[Group] The Lantern Keepers - 12.5 [1080p]` is read
- **THEN** no episode number is read

#### Scenario: A date written with hyphens
- **WHEN** `The Lantern Keepers - 04-07-2024 HDTV 1080p` is read
- **THEN** no absolute number is read

### Requirement: A word is read as what it is where it stands
A final `.ts` written in lower case after a dot SHALL be read as a file's extension when the name before it states another source, an interlaced resolution or MPEG-2, or ends in a group after a hyphen; `TS` anywhere else, and a final `.TS` with none of these, SHALL stay a telesync mark. `HDDVD`, `HD-DVD` and `HD.DVD` SHALL be read as the source BluRay. A stated WEB-DL or WEBRip SHALL win over `Remux`, and `Remux` that is part of the group's word SHALL NOT be a source. A last bracket that is a site's name SHALL be taken off before the group is read.

#### Scenario: A recording's file extension
- **WHEN** `The.Lantern.Keepers.S07E11.1080i.HDTV.DD5.1.MPEG2-GROUP.ts` is read
- **THEN** the source is HDTV, the resolution 1080i, and the group "GROUP"

#### Scenario: A real telesync
- **WHEN** `Copper.Lanterns.2018.TS.x264-GROUP` is read
- **THEN** the source is telesync, as before

#### Scenario: HD DVD
- **WHEN** `The.Lantern.Keepers.S01E01.720p.HDDVD.x264-GROUP` is read
- **THEN** the source is BluRay and the resolution 720p

#### Scenario: Remux beside a stream
- **WHEN** `Copper.Lanterns.2014.1080p.WEB-DL.DD5.1.H.264.Remux-GROUP` is read
- **THEN** the source is WEB-DL

#### Scenario: A site after the group
- **WHEN** `The.Lantern.Keepers.S01E01.720p.HDTV.XviD-GROUP[www.example.org]` is read
- **THEN** the group is "GROUP" and no word of the site is reported

### Requirement: More quality words are read
`360p` and `540p` SHALL be read as 480p, `1440p` as 1080p, and `FHD` as 1080p. `HD TV` and `SD TV` written as two words SHALL be read as HDTV. The UHD Blu-ray forms (`UHDBD`, `UHD2BD`, `UHDBDRip`, `MBluRay`, `BDLight`) SHALL be read as BluRay, `UHDRemux` as Remux and 2160p, `BDISO` and the counted DVD images (`2xDVD9`, `2DVD5`, `MDVDR`) as a full disc, `TeleSynch` as telesync and `HDCAMRip` and `NEWCAM` as cam. A streaming service's name joined to `HD`, `SD` or `UHD` SHALL be read as WEB-DL from that service, with 2160p for `UHD` and no resolution for `HD` or `SD`; `[Web]` in a bracket SHALL be read as WEB-DL. None of these SHALL make the parser infer a field the name does not state.

#### Scenario: A fansub's 540p
- **WHEN** `[Group] The Lantern Keepers (540p) [0A1B2C3D].mkv` is read
- **THEN** the title is "The Lantern Keepers", the resolution 480p, the checksum "0A1B2C3D", and no source is read

#### Scenario: A service joined to HD
- **WHEN** `The.Lantern.Keepers.S01E08.720p.AmazonHD.x264-GROUP` is read
- **THEN** the source is WEB-DL, the service amazon and the resolution 720p

#### Scenario: A UHD Blu-ray encode
- **WHEN** `Copper.Lanterns.2019.1080p.HDR.UHDBDRip.x265-GROUP` is read
- **THEN** the source is BluRay and the resolution 1080p

### Requirement: More of a name's front, end and group are read
A site's name without `www` before a lone hyphen at the front, a site in round brackets at the front, a bracket of digits alone before the title, and a second short bracket after a leading group's bracket SHALL be taken off the front. A year in round brackets at the very front SHALL be the year. A trailing checksum bracket and a version SHALL end the title. The group SHALL also be read: as the last word after a lone hyphen at the end, after at least one quality word; as the last word after a codec word joined by a dot; with dots in it, or with a hyphen in it, when no part is a known word or a number; and before a reposter's suffix from the parser's table, which SHALL be taken off. A tracker collective's tag SHALL stay a tag, as before.

#### Scenario: A site before the name
- **WHEN** `example.org - The.Lantern.Keepers.S03E14.720p.HDTV.x264-GROUP` is read
- **THEN** the title is "The Lantern Keepers"

#### Scenario: A group after a lone hyphen
- **WHEN** `The Lantern Keepers S01 1080p Blu-ray Remux AVC FLAC 2.0 - SomeGroup` is read
- **THEN** the group is "SomeGroup"

#### Scenario: A reposter's suffix
- **WHEN** `The.Lantern.Keepers.S01E01.720p.HDTV.x264-GROUP-Pre` is read
- **THEN** the group is "GROUP"

#### Scenario: A group with a hyphen
- **WHEN** `The.Lantern.Keepers.S01E01.1080p.WEB-DL.AAC2.0.x264-Some-Group` is read
- **THEN** the group is "Some-Group"

### Requirement: More episode forms are read
After a mark that names one season and no episode, with no lone hyphen between, `Ep06`, `EP06`, `E.02` and `Ep.02` SHALL be read as that season's episode; with a lone hyphen between, the reading SHALL stay as before. `NxM` with one digit after the `x` SHALL be read when the mark stands alone between separators, and a year before the `x` SHALL be the season. `{01}` and `#812` after the title SHALL be absolute numbers. `Season N - Episode M` written out SHALL be season N, episode M. `Temporada`, `Saison`, `Stagione` and `Sezon` with a number SHALL be read as `Season` is; `Series N` only after a lone hyphen and before the end, a year in brackets or a quality word; and `S N` with a space only before a quality word. `Cap.` with three or four digits SHALL be the season and the episode (the last two digits), and `Cap.` with two such numbers joined by an underscore a range of that season. `Se.N afl.M` SHALL be season N, episode M, with `afl.` taking a chain and `en`. `Episodio N` SHALL be absolute N, and so SHALL a number before `Bolum` (with or without its accents) or `BLM`. A bare number right after `SxxEyy` or `NxM`, followed only by brackets or the end, SHALL be an absolute number beside the episode.

#### Scenario: An episode word after a season
- **WHEN** `The.Lantern.Keepers.S01.Ep07.1080p.BluRay.x264-GROUP` is read
- **THEN** it holds episode 7 of season 1

#### Scenario: A season beside a hyphenated number
- **WHEN** `[Group] The Lantern Keepers S03 - EP15 [1080p]` is read
- **THEN** it is read as before: season 3 and the absolute number 15

#### Scenario: Words in other languages
- **WHEN** `The Lantern Keepers - Temporada 2 [HDTV 720p][Cap.203]` is read
- **THEN** it holds episode 3 of season 2

#### Scenario: One digit after the x
- **WHEN** `The_Lantern_Keepers_-_7x6_-_A_Title_[SDTV]` is read
- **THEN** it holds episode 6 of season 7

### Requirement: A mini-series' episode can be read after a known title
Besides the reading of a bare number after a known title, the daemon SHALL be able to read, against the names of one known series, `Part N`, `Part` with a number written as a word from One to Ten, `PartNN` and `N of M` (with or without spaces) right after one of the names, compared by title key at the end of a word, as episode N. This reading SHALL be bounded, SHALL NOT fail on any input, and SHALL NOT change what reading a name by itself, or the reading of a bare number after a known title, reports. Which series it is used for is the caller's rule.

#### Scenario: A part after the series' name
- **WHEN** `The.Lantern.Keepers.Part.2.720p.HDTV.x264-GROUP` is read against the series named "The Lantern Keepers"
- **THEN** the episode is 2

#### Scenario: A count of parts
- **WHEN** `The.Lantern.Keepers.5of9.720p.HDTV.x264-GROUP` is read against "The Lantern Keepers"
- **THEN** the episode is 5

#### Scenario: A film's title by itself
- **WHEN** `Glass.Harbour.Part.Two.2024.2160p.UHD.BluRay.x265-GROUP` is read by itself
- **THEN** the title is "Glass Harbour Part Two", as before

### Requirement: Chinese fansub forms are read
In a name that begins with a group in a bracket (square, or the CJK lenticular brackets, read as square ones) and has its title in a bracket of its own, a later bracket of one to four digits, alone or followed by `END`, the character for "finished" or the character for "episode", SHALL be read as the absolute number. An episode written in Chinese (the ordinal prefix, the number, and the character for "episode") SHALL be an absolute number with no season word before it when it stands in its own bracket or right after the title. A bracket that announces a season of broadcast, and the brackets of subtitle languages and scripts after the number, SHALL be neither the title nor the group; the group SHALL be the leading bracket.

#### Scenario: A title, then a number in its own bracket
- **WHEN** `[Group][The Lantern Keepers][12END][720p][BIG5]` is read
- **THEN** the title is "The Lantern Keepers", the absolute number 12, the resolution 720p and the group "Group"

### Requirement: Unambiguous dates in other orders are read, and a language word ends a title
A date SHALL be read in the orders year, day, month and month, day, year and day, month, year (with dots or hyphens), as a two-digit year, month and day joined in six digits after the title, as eight digits at the front, and as a day with its ordinal, a month's short name and a year, when the date is valid and the day is above 12 or written with its ordinal or the month by name. A date whose day and month are both 12 or less in a numeric order other than year, month, day SHALL NOT be read. A language word written as a title word right before the quality words, or before `DL` or `Dubbed`, SHALL end the title, as a language tag in capitals does. `Fan Edit`, `2in1`, `Despecialized`, `Assembly Cut`, and `Directors` alone after the year SHALL be read as editions.

#### Scenario: Day and month in the other order
- **WHEN** `The Lantern Keepers - 29-03-2024 HDTV 1080p H264 AAC` is read
- **THEN** the date is 2024-03-29

#### Scenario: Day and month that cannot be told apart
- **WHEN** `The Lantern Keepers - 04-07-2024 HDTV 1080p` is read
- **THEN** no date and no episode number is read

#### Scenario: A language word after the title
- **WHEN** `Copper.Lanterns.2.German.DL.720p.BluRay.x264-GROUP` is read
- **THEN** the title is "Copper Lanterns 2" and the language German

### Requirement: A name with two titles is read in parts
Besides the whole title, the reader SHALL report the title's parts, at most four, each a piece of the title in order, when the title holds two names: around the word `AKA` or `a.k.a.` between two runs of words that each hold a letter; around `(aka ...)`; around a slash with a space on each side, or between a run of CJK script and a run of Latin letters; around a bracket at the end of the title that is not a year, not two or three capitals and not a known word; and where a title that begins in CJK script continues in Latin letters. `AKA` as the first or the last word, a slash with no spaces between Latin words, and a bracket of two or three capitals SHALL NOT split a title. The whole title SHALL be reported as before.

#### Scenario: Two names joined by AKA
- **WHEN** `Copper.Lanterns.AKA.Lantern.Hill.1965.DVDRip.XviD-GROUP` is read
- **THEN** the title is "Copper Lanterns AKA Lantern Hill", and its parts are "Copper Lanterns" and "Lantern Hill"

#### Scenario: A romanised name and its English one
- **WHEN** `[Group] Rantan no Mamoribito (The Lantern Keepers) - S02E09 [1080p]` is read
- **THEN** the parts are "Rantan no Mamoribito" and "The Lantern Keepers", and it holds episode 9 of season 2

#### Scenario: The word first or last
- **WHEN** `Copper.Lanterns.AKA.2019.DVDRip.x264-GROUP` or `Aka Lantern (2008).avi` is read
- **THEN** the title is "Copper Lanterns AKA" or "Aka Lantern", with no parts

#### Scenario: A country after the title
- **WHEN** `The Lantern Keepers (US) S01E01 720p HDTV x264-GROUP` is read
- **THEN** there are no parts

## MODIFIED Requirements

### Requirement: Nothing is inferred
A field SHALL be reported only when the name states it, with one exception: a name that states Blu-ray, states a disc's video codec by its own name (AVC, VC-1, MPEG-2, or HEVC with `Blu-ray` written with a hyphen or a space), and states no encoder and no copy word (`x264`, `x265`, `H.264`, `H.265`, `BDRip`, `BRRip`, `Rip`, `Remux`, `Encode`) SHALL be read as a full disc, so that a disc is never taken for an encode. `BD-25`, `BD-50`, `BD-66` and `BD-100` SHALL be read as a full disc, as `BD50` is. The parts of a name that were not understood SHALL be reported.

#### Scenario: No resolution in the name
- **WHEN** a name states a source and no resolution
- **THEN** the resolution is not found

#### Scenario: A full disc that names no disc word
- **WHEN** `Copper Lanterns 2014 1080p Blu-ray AVC DTS-HD MA 5.1-GROUP` is read
- **THEN** the source is a full disc

#### Scenario: An encode
- **WHEN** `Copper.Lanterns.2014.1080p.BluRay.x264.DTS-HD.MA.5.1-GROUP` or `Copper.Lanterns.2014.1080p.BluRay.REMUX.AVC.DTS-HD.MA.5.1-GROUP` is read
- **THEN** the source is BluRay, or Remux, as before

### Requirement: A name is matched to a title without guessing
A read name SHALL be matched to a known title by its cleaned title, original title or other names, and its year, with the year allowed to differ by one. A title of that name whose known year differs by more SHALL NOT fit, and neither a title of that name with no year known nor one a year off SHALL stand in the way of the one title whose year is the name's; two titles of the name's own year SHALL be ambiguous. When no title fits the whole title and the name has parts, each part of two or more words that hold a letter, or of three or more CJK characters, SHALL be fitted to every title by the same rule; the name SHALL match when its parts fit one title and no other, and SHALL be ambiguous when they fit more than one. A part of one word or of digits SHALL NOT be matched alone, and the parts SHALL NOT be used when any title fits the whole. The result SHALL be a match, no match or ambiguous, ambiguous SHALL NOT be treated as a match, and the reason SHALL name each title with its year, or say it has none, and SHALL name the part a match was made by.

#### Scenario: Another name
- **WHEN** a release uses a title's other name from the metadata store
- **THEN** it matches that title

#### Scenario: Two candidates
- **WHEN** a name without a year fits two known titles
- **THEN** the result is ambiguous, and its reason names both with their years

#### Scenario: Same-named titles of other years
- **WHEN** a name states a year, and of several titles of that name one has that year while the others have other years or no year known
- **THEN** it matches the one with that year

#### Scenario: A same-named title with no year, a year off
- **WHEN** a name states a year one off the only known year of its name, and another title of that name has no year known
- **THEN** the result is ambiguous

#### Scenario: Matched by a part
- **WHEN** `[Group] Rantan no Mamoribito (The Lantern Keepers) - S02E09 [1080p]` is matched against the series "The Lantern Keepers" (2024), and no title has the name "Rantan no Mamoribito The Lantern Keepers"
- **THEN** it matches "The Lantern Keepers", and the reason names the part it was matched by

#### Scenario: Parts that fit two titles
- **WHEN** `Copper.Lanterns.AKA.Lantern.Hill.1965.DVDRip.XviD-GROUP` is matched against the film "Copper Lanterns" (1965) and the film "Lantern Hill" (1965)
- **THEN** the result is ambiguous, and the reason names both

#### Scenario: A part of one word
- **WHEN** `Lantern.AKA.Copper.Hill.Road.2019.1080p.WEB-DL-GROUP` is matched against the film "Lantern" (2019) alone
- **THEN** there is no match

#### Scenario: The whole first
- **WHEN** a name's whole title fits a title, and one of its parts fits another
- **THEN** the result is the whole title's, as before
