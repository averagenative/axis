## MODIFIED Requirements

### Requirement: A name numbered absolutely is matched for an anime series through TheTVDB's numbers
For a series of the kind anime whose absolute numbers are usable, a release's or a file's name that states an absolute episode number SHALL be matched to the one episode that has that number, and what it holds SHALL be said in the series' season and episode with the number it came from. For a series that is not marked as anime, such a name SHALL be rejected because it states only an absolute episode number, in the words used for any series; for an anime series whose numbers are not usable, it SHALL be rejected with the state of the numbers. Every number a name states SHALL map, or the name SHALL be rejected whole. A name SHALL be rejected, with a reason a person can read, and never resolved by a guess, when: it states a season together with a bare number; it states a season and an episode that season does not have; it states both numberings and they are not the same episode; a number is on no episode; a number is on an episode that has not aired or has no air date; a number is not a whole number from 1 to 9999; or it names a special by a word such as OVA. A four-digit year SHALL never be read as an absolute number. A name that states a season and an episode SHALL be matched by them, under any of the series' names; when it also states an absolute number, both SHALL be the same episode. The mapping SHALL be a lookup of the number among the series' episodes as they are when the name is read, never arithmetic and never the nearest number. A number written with three or four digits directly after the series' name, with no hyphen and no "E" before it, SHALL be rejected as ambiguous when the series also has the season and episode those digits spell (`101`: S01E01). A range of absolute numbers that is exactly every episode of one or more whole seasons SHALL be taken as their pack. Any other range is a batch: a search judging a release SHALL take it as the episodes it holds (see the requirement on searching and batches), and it SHALL be rejected as the name of a file, of a file on disk or of a release a person grabs by force, so that no file is placed on a range of episodes by its name. A release matched through an absolute number SHALL leave a line in the series' history, when it is grabbed by a search or by a person, that names both numbers; a line that cannot be written SHALL NOT fail the grab.

An absolute number SHALL be read only under the series' own names: its title, its original title and the names an administrator added by hand (see the requirement on a series' other names). Under a name that holds one of the series' names as whole words with more words before it, after it or both, and is not one of the series' own names (a season's or a sequel's name that the provider lists among the series' other names, such as `Tenkuu Rangers 2nd Season`, `Tenkuu Rangers II`, `Tenkuu Rangers Rising` or `Zoku Tenkuu Rangers`), the number counts that part's episodes: the name SHALL be rejected with a reason of its own. A second number after the one read (`- 05 - 06`, `- 05 [06]`, `- 05 & 06`, `- 05 [1080p][06]`), a season stated with a bare number and no hyphen (`S2 05`, `2nd Season 05`, `S2 #05`), a word right after the number that says it is not one episode (`Movie`, `BD`, `PV`, `Complete`, `Vol`, `Part 2`, `of 12`), a year in the name more than one off the series' year, and a name that reads as two different numbers under two of the series' names (`Tenkuu Rangers - 3 - 05` when "Tenkuu Rangers 3" is one of them) SHALL be rejected.

Under a name that is not one of the series' own names, a search SHALL take an absolute number by itself only when the series has one season, specials apart, or the number (a range's first) is higher than the episode count of every season after the first; otherwise the release SHALL be listed with what it holds and left to a person's own grab, since the name may be a part's and the number that part's own count, and its reason SHALL say that adding the name under "Other names" on the series' page makes it a name of the whole series. Under a name added by hand, an absolute number SHALL count the whole series' episodes, as under the title. A name whose title key is one of the own names' but that has punctuation that name does not have (`Tenkuu Rangers!!`) SHALL count as not that name for this; a hyphen, a colon, a comma, a dot and an underscore SHALL NOT count as such punctuation.

A release whose number or range is read only because it follows the series' name, with nothing in the name that marks it as an episode's (`Tenkuu Rangers 137 [1080p]`), SHALL be listed with what it holds and SHALL NOT be grabbed by any search, scheduled or started by a person: only a person's own grab of that release takes it, whichever request of a search returned it. Such a name SHALL NOT be read at all when it states a year more than one off the series', or when another title the search compared could own it: one whose name the release's name also begins with (the same name, or a longer one that takes the number in), or one whose name is the series' name followed by that very number (`Tenkuu Rangers 2` for `Tenkuu Rangers 02`).

The page of a series that is not marked as anime SHALL count the releases its kept searches found that state only an absolute episode number, and SHALL say to mark the series as anime if it is one. The page of an anime series SHALL count the releases its kept searches found that state a season with a bare number.

#### Scenario: Mapped
- **WHEN** absolute 137 of *Tenkuu Rangers* is S06E12 and a release is named `[Tsuki] Tenkuu Rangers - 137 [1080p]`
- **THEN** it holds S06E12, and the page says it came from the absolute number 137

#### Scenario: Not an anime series
- **WHEN** the same release is found for a series that is not marked as anime
- **THEN** it is rejected because it states only an absolute episode number, and the series' page counts it and says to mark the series as anime if it is one

#### Scenario: Both numberings disagree
- **WHEN** a release is named `[NekoFansub] Kumo Academy - S01E05 - 006` and absolute 6 is S01E06
- **THEN** it is rejected because its two numberings name different episodes

#### Scenario: A season and a bare number
- **WHEN** a release is named `[Tsuki] Tenkuu Rangers S2 - 05 [1080p]`
- **THEN** it is rejected because it states a season and an absolute episode number, and it is not read as S02E05

#### Scenario: Not aired
- **WHEN** absolute 140 is an episode whose air date is ahead
- **THEN** a release numbered 140 is rejected, and the reason names the episode and says it has not aired

#### Scenario: A special
- **WHEN** a release of an anime series is named `[Tsuki] Tenkuu Rangers - OVA 2 [1080p]`
- **THEN** it is rejected as a special to assign by hand

#### Scenario: A bare number that is also a season and an episode
- **WHEN** a release is named `[Tsuki] Tenkuu Rangers 101 [1080p]`, and the series has both S01E01 and an episode with the absolute number 101
- **THEN** it is rejected as ambiguous, while `[Tsuki] Tenkuu Rangers - 101 [1080p]` is the episode with the absolute number 101

#### Scenario: A number above the highest
- **WHEN** a release is numbered 300 and the highest absolute number TheTVDB gives the series is 291
- **THEN** it is rejected, the reason names both numbers, and no episode is chosen for it

#### Scenario: A batch of part of a season
- **WHEN** a file of a download is named `[Tsuki] Tenkuu Rangers - 01-12 [1080p].mkv` and season 1 has 24 episodes
- **THEN** it is rejected as a batch of part of a season, the reason says which episodes it would hold and that only a search takes a batch, and the file is placed on nothing

#### Scenario: Numbers that are not usable
- **WHEN** TheTVDB gives two episodes of an anime series the same absolute number
- **THEN** no name is matched through an absolute number for that series, and each such release says that the numbers cannot be used

#### Scenario: A name of part of the series
- **WHEN** the other names of *Tenkuu Rangers* include "Tenkuu Rangers 2nd Season", and a release is named `[Tsuki] Tenkuu Rangers 2nd Season - 05 [1080p]`
- **THEN** it is rejected, and the reason says it is numbered under a name of a part of the series; it is not read as absolute 5

#### Scenario: A word before the series' name
- **WHEN** the other names of *Tenkuu Rangers* include "Zoku Tenkuu Rangers", and a release is named `[Tsuki] Zoku Tenkuu Rangers - 05 [1080p]`
- **THEN** it is rejected as numbered under a name of a part of the series

#### Scenario: Two readings that disagree
- **WHEN** the other names include "Tenkuu Rangers 3", and a release is named `[Tsuki] Tenkuu Rangers - 3 - 05 [1080p]`
- **THEN** it is rejected, and the reason gives both readings

#### Scenario: A low number under another name
- **WHEN** *Tenkuu Rangers* has three seasons of twelve, "Sora no Senshi" is one of its other names, and a search finds `[Tsuki] Sora no Senshi - 05 [1080p]` and `[Tsuki] Sora no Senshi - 17 [1080p]`
- **THEN** the first is listed as holding S01E05 and no search grabs it, its reason says that adding "Sora no Senshi" under "Other names" makes it a name of the whole series, a person's "Grab this one" takes it, and the second is a search's to grab for S02E05

#### Scenario: A low number under a name added by hand
- **WHEN** *The Lantern Keepers* has two seasons of twelve, its original title is in Japanese script, an administrator added "Rantan no Mamoribito" under "Other names", and a search of S01E05 finds `[Group] Rantan no Mamoribito - 05 (1080p) [0A1B2C3D].mkv`
- **THEN** it holds S01E05, and the search may grab it

#### Scenario: A batch under a name added by hand
- **WHEN** the same series' season 1 is wanted and a search finds `[Group] Rantan no Mamoribito (01-12) (1080p) [Batch]`
- **THEN** it holds the whole of season 1, and the search may grab it

#### Scenario: A part's name beside a name added by hand
- **WHEN** "Rantan no Mamoribito" was added by hand, the provider lists "Rantan no Mamoribito 2nd Season" among the other names, and a release is named `[Group] Rantan no Mamoribito 2nd Season - 09 (1080p)`
- **THEN** it is rejected as numbered under a name of a part of the series, as before

#### Scenario: A bare number is a person's to grab
- **WHEN** S06E12 is wanted and the only release a search finds is `[Tsuki] Tenkuu Rangers 137 [1080p]`, which the profile accepts
- **THEN** the search grabs nothing, the release is listed as holding S06E12 with the reason that no search takes it, and a person's "Grab this one" takes it for S06E12

#### Scenario: A year that is not the series'
- **WHEN** *Tenkuu Rangers* is of 2023 and a release is named `[Tsuki] Tenkuu Rangers 05 (2011) [1080p]`
- **THEN** it is not this series' release, and the reason names both years

#### Scenario: Another title could own the name
- **WHEN** the search also looked up a title named "Tenkuu Rangers 2", and a release is named `[Tsuki] Tenkuu Rangers 02 [1080p]`
- **THEN** it is not read as absolute 2, and the reason names the other title

#### Scenario: Two numbers after the hyphen
- **WHEN** a release is named `[Tsuki] Tenkuu Rangers - 05 - 06 [1080p]`
- **THEN** it is rejected, because two numbers follow the series' name

#### Scenario: A season and a bare number with no hyphen
- **WHEN** a release is named `[Tsuki] Tenkuu Rangers S2 05 [1080p]`
- **THEN** it is rejected as a season with a bare number, and is not taken as the whole of season 2


## ADDED Requirements

### Requirement: A series' other names can be added and left out by hand
The page of a managed series SHALL have a card "Other names" that lists the names a release of the series is matched by besides its title and its original title: the names an administrator added by hand, with who added each and when, and the names the details providers list (TMDb's alternative titles, TheTVDB's aliases and name translations), with those left out marked as such, by whom and when. An administrator SHALL be able to add a name, remove a name added by hand, add a provider's name as a name added by hand, leave out a provider's name, and put a left-out name back. Each change SHALL be written in the series' history with the person. The title and the original title SHALL NOT be left out. A name SHALL be stored cleaned (control and invisible characters dropped, runs of spaces made one, none at the ends) and SHALL be compared by its title key. A name SHALL be refused, with a reason a person can read and nothing stored, when it has fewer than three letters or digits, when it has digits and no letter, when it is longer than 200 characters, when its key is the title's, the original title's or that of a name already added, when it holds one of the series' names as whole words with more words before it, after it or both (the name of a season or a sequel), when another series in the library has a name of that key, and when the series already has ten names added by hand. When the details provider lists other series under a name being added, the name SHALL be added and the page SHALL say how many, and that a release under that name alone is taken by a search only when its year or its indexer's identifier says it is this series. A provider's refresh SHALL NOT change what was added or left out. The names SHALL be removed with the series. A user who is not an administrator SHALL see the names and no form.

#### Scenario: A name added
- **WHEN** an administrator adds "Rantan no Mamoribito" to *The Lantern Keepers*
- **THEN** the card lists it with the administrator's name and the time, and the series' history says it was added and by whom

#### Scenario: Too short
- **WHEN** an administrator adds "LK"
- **THEN** it is refused because it has fewer than three letters or digits, and nothing is stored

#### Scenario: The name of a part
- **WHEN** an administrator adds "The Lantern Keepers 2nd Season" to *The Lantern Keepers*
- **THEN** it is refused because it holds the series' name with more words, as the name of a season or a sequel does

#### Scenario: Another series has the name
- **WHEN** *The Lantern Keepers* and *Copper Lanterns* are both in the library, *Copper Lanterns* lists "Rantan" among its other names, and an administrator adds "Rantan" to *The Lantern Keepers*
- **THEN** it is refused, and the reason names *Copper Lanterns*

#### Scenario: The provider knows other series of the name
- **WHEN** an administrator adds "Lantern Watch" and the details provider lists two other series named "Lantern Watch"
- **THEN** the name is added, and the page says that the provider lists two other series of that name and that a release under it alone is taken by a search only when its year or its indexer's identifier says it is this series

#### Scenario: Left out, and kept so
- **WHEN** an administrator leaves out the provider's name "Lantern" and the series' details are refreshed with the same names
- **THEN** "Lantern" stays left out, is listed so with the administrator's name, and "Put back" brings it back

#### Scenario: Ten at most
- **WHEN** a series has ten names added by hand and an administrator adds another
- **THEN** it is refused, and the reason says to remove one first

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator opens the series' page
- **THEN** the card lists the names, and has no form and no button

### Requirement: A series' names are one list for matching and searching
Wherever a series' releases and files are matched by name (its searches, scheduled or a person's, its manual searches, the import of its downloads and the reading of its files by absolute number), the names SHALL be its title, its original title, the names added by hand, and the providers' other names that are not left out. A left-out name SHALL NOT be matched, read after or asked by. A search SHALL compare, besides the series and the series of its title that the provider lists, the series that the provider lists under each name added by hand and every other series in the library that has one of the series' names, at most twenty, so that a release whose name fits one of those as well is ambiguous and is not taken by a search unless its year or an identifier its indexer states settles it. No name SHALL add a request. An episode search of an anime series SHALL make at most three requests of each indexer, in this order: the request of any series (by the series' identifier with the season and episode where the indexer takes it, which needs no name, else by the title's words with the season and episode), the title's words with the episode's absolute number, and one more name's words with the absolute number. That name SHALL be the first name added by hand that is written in Latin letters, whose key is not the title's and does not hold it; when there is none, it SHALL be chosen as before among the names not left out. A search of a season and a search of the whole series SHALL ask by the title as before. A search of a series that is not marked as anime SHALL ask by no name added by hand.

#### Scenario: Matched by a name added by hand
- **WHEN** the providers do not list "Rantan no Mamoribito" for *The Lantern Keepers*, an administrator added it, and a search finds `[Group] Rantan no Mamoribito - 21 (1080p) [0A1B2C3D].mkv` where absolute 21 is S02E09
- **THEN** it holds S02E09, matched by the name added by hand

#### Scenario: A name left out
- **WHEN** an administrator left out the provider's name "Lantern", and a search finds `Lantern.S01E05.1080p.WEB-DL.x264-GRP`
- **THEN** it is not this series' release, and nothing is asked by "Lantern"

#### Scenario: Asked by the name added by hand
- **WHEN** an anime episode with absolute number 21 is searched, and "Rantan no Mamoribito" was added by hand
- **THEN** each indexer is asked at most three times: by the series' identifier with season and episode, by "The Lantern Keepers 21", and by "Rantan no Mamoribito 21"

#### Scenario: Two series of the library share a name
- **WHEN** *The Lantern Keepers* and *Copper Lanterns* are both in the library and the provider lists "Lantern Tales" among the other names of both, and a search of *The Lantern Keepers* finds `Lantern.Tales.S01E05.1080p.WEB-DL.x264-GRP` with no identifier stated
- **THEN** it is ambiguous, names both series, and no search grabs it

#### Scenario: A standard series asks nothing more
- **WHEN** a series that is not marked as anime has a name added by hand and an episode is searched
- **THEN** each indexer is asked once, as before, and a release under the name added by hand is matched
