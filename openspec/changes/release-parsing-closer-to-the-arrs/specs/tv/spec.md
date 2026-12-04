## MODIFIED Requirements

### Requirement: A release is matched to the episodes it holds, never by guessing
A release SHALL be grabbed only for episodes of the series that its name states and that exist in the series' data. A release whose numbers do not exist for the series SHALL be rejected with that reason. A release whose name states a part or a volume of a season, or a list of seasons, SHALL be rejected with that reason, and SHALL NOT be taken for the whole of any season; a range of seasons SHALL be matched as every season of the range, each of which must exist. A release whose name states episodes of two seasons SHALL be rejected with that reason. A release that states only an absolute number SHALL be rejected with that reason, unless the series is of the kind anime and its absolute numbers are usable, in which case it SHALL be matched through them and through nothing else; or unless the series is not of the kind anime and its data has exactly one season above 0, in which case the number, or a part's number read after one of the series' own names, SHALL name that season's episode of that number when it exists, and the name's year, when it states one, SHALL be the series' or one off. A rejection for a part of a season, a list of seasons or episodes of two seasons SHALL NOT be counted on the series' page as a numbering the series' data does not have, and an administrator SHALL still be offered "Grab it by force" for such a release.

#### Scenario: Double episode
- **WHEN** a release holds episodes 2 and 3
- **THEN** it satisfies both

#### Scenario: Numbering does not fit
- **WHEN** a release is numbered for an episode the series' data does not have
- **THEN** it is rejected, and the series page counts such releases

#### Scenario: An absolute number for a standard series
- **WHEN** a release of a series that is not marked as anime and has two seasons states only an absolute episode number
- **THEN** it is rejected with that reason

#### Scenario: A file that also holds another episode
- **WHEN** an episode's file is below the cutoff and also holds another episode, and a search finds a release that holds the first episode but not the other
- **THEN** the release is rejected with the reason "replacing a file that also holds another episode" (an import would leave that file in place), unless something else it holds is wanted

#### Scenario: A part of a season
- **WHEN** a search of season 2 of The Lantern Keepers finds `The.Lantern.Keepers.S02.Part.1.1080p.WEB-DL.DD5.1.x264-GROUP`
- **THEN** it is rejected because it is part 1 of season 2 and its name does not say which episodes that is; no episode is claimed, the season's wanted episodes are searched one by one, and the series' page counts nothing for it

#### Scenario: A part of a season grabbed by force
- **WHEN** an administrator grabs that release by force for S02E01 to S02E05
- **THEN** exactly those five episodes are claimed

#### Scenario: A range of seasons
- **WHEN** a search of the whole of The Lantern Keepers, whose data has seasons 1 to 6 and every monitored episode wanted, finds `The Lantern Keepers S01 - S06 BluRay 1080p x264-GROUP`
- **THEN** it holds seasons 1 to 6, and its grab claims every episode of them

#### Scenario: A range beyond the data
- **WHEN** the data has seasons 1 to 4 and the release states seasons 1 to 6
- **THEN** it is rejected because the data has no season 5

#### Scenario: A list of seasons
- **WHEN** a search finds `The Lantern Keepers S01 S02 S04 1080p BluRay-GROUP`
- **THEN** it is rejected as a list of seasons, and season 1 is not taken from it

#### Scenario: A double episode written as a chain
- **WHEN** a search of S02E06 finds `The Lantern Keepers S02E06-07-08 720p HDTV-GROUP` and episodes 6, 7 and 8 are wanted
- **THEN** it holds all three, and its grab claims all three

#### Scenario: Episodes of two seasons
- **WHEN** a release is named `The.Lantern.Keepers.S01E24.S02E01.720p.HDTV.x264-GROUP`
- **THEN** it is rejected because it states episodes of two seasons, and S01E24 is not taken from it

#### Scenario: A mini-series' episode
- **WHEN** a search of S01E07 of Lantern Bay, a series not marked as anime whose data has one season of eight episodes, finds `Lantern.Bay.E07.720p.HDTV.x264-GROUP` or `Lantern.Bay.Part.7.720p.HDTV.x264-GROUP`
- **THEN** it holds S01E07

#### Scenario: Beyond a mini-series' episodes
- **WHEN** the same series finds `Lantern.Bay.E09.720p.HDTV.x264-GROUP`
- **THEN** it is rejected because the data has no S01E09

#### Scenario: A one-season series marked as anime
- **WHEN** the series is marked as anime and its absolute numbers are not usable
- **THEN** a release that states only an absolute number is rejected, as before

## ADDED Requirements

### Requirement: A release a series' search is not sure of is held, and a person asked
A search of a series that may grab (any search but a manual search's list) SHALL keep a release as a question for a person when all of these hold: the search accepted nothing and nothing waits for the profile's wait; the release would have been taken for what the search asked for but for exactly one doubt; and every episode the question names is wanted, has no file and has no grab in flight. The doubts SHALL be only these: the name fits this series and another title, or fits this series alone and the series' year is not known; the name lists two seasons and nothing between them, found by a search of the whole series, and every season between is in the data; the indexer's identifier is another title's while the name fits this series alone; or, for a series of the kind anime whose absolute numbers are usable, the number can be read two ways (a season with a bare number, two numberings that disagree, three digits that are also a season and an episode, a number read only after the series' name, a low number under a provider's name, or a season and an episode beyond that season's count whose number is the absolute number of an episode of that season) and exactly one reading is an episode the search wants. Any other reason, alone or beside a doubt, SHALL refuse the release as before and SHALL NOT make a question. No search SHALL take a release because it is a question, and a question SHALL NOT stop, delay or add a search or a request to an indexer. At most three questions SHALL stand for one episode, one season or the whole series, and one for one release. A question SHALL end when what it names is grabbed, when an episode it names gets a file or is no longer wanted, when the series' numbering changes, when its release is blocked, and 14 days after a search last found its release, and each end SHALL leave a line in the series' history. A release that no search takes only because of such a doubt SHALL NOT be counted among the releases that wait for "Grab this one".

#### Scenario: The indexer says another series
- **WHEN** a scheduled search of S01E05 of The Lantern Keepers finds only `The.Lantern.Keepers.S01E05.1080p.WEB-DL.x264-GROUP`, which the profile accepts and the indexer tags with another series' identifier
- **THEN** nothing is grabbed, and the series' page asks whether to take it for S01E05

#### Scenario: A clean release beside it
- **WHEN** the same search also finds a release of S01E05 that the profile accepts and nothing puts in doubt
- **THEN** that release is grabbed, and nothing is asked

#### Scenario: Found later
- **WHEN** a question about S01E05 stands and a later search grabs a release of S01E05 that nothing puts in doubt
- **THEN** the question ends, and the series' history says that S01E05 was grabbed

#### Scenario: A season with a bare number
- **WHEN** season 1 of the anime series Tenkuu Rangers has twelve episodes, S01E05 is wanted, S02E05 has its file, and a search of S01E05 finds only `[Tsuki] Tenkuu Rangers S2 - 05 [1080p]`
- **THEN** nothing is grabbed, and the series' page asks whether to take it for S01E05 by its absolute number 5

#### Scenario: Both readings wanted
- **WHEN** both S01E05 and S02E05 are wanted and a search finds only that release
- **THEN** it is refused as a season stated with a bare number, as before, and nothing is asked

#### Scenario: Numbered on from the season before
- **WHEN** season 1 of Tenkuu Rangers has twelve episodes and season 2 has twelve, S02E09 is wanted, and a search of S02E09 finds only `[Tsuki] Tenkuu Rangers S02E21 [1080p]`
- **THEN** nothing is grabbed, and the series' page asks whether to take it for S02E09 by its absolute number 21

#### Scenario: A bare number is asked about
- **WHEN** absolute 137 of Tenkuu Rangers is S06E12, S06E12 is wanted, and the only release a scheduled search finds is `[Tsuki] Tenkuu Rangers 137 [1080p]`, which the profile accepts
- **THEN** nothing is grabbed, the series' page asks whether to take it for S06E12, and the series is not counted among those with episodes that only a person can take

#### Scenario: Two seasons and nothing between
- **WHEN** a search of the whole of The Lantern Keepers, whose seasons 1 to 3 are all wanted, finds only `The Lantern Keepers S01 S03 1080p BluRay x264-GROUP`
- **THEN** nothing is grabbed, and the series' page asks whether to take it for every episode of seasons 1 to 3; a search of season 1 that finds it asks nothing

#### Scenario: Clearly wrong
- **WHEN** the only release a search finds fits another series alone, or is password-protected
- **THEN** it is refused as before, and nothing is asked

#### Scenario: A manual search
- **WHEN** an administrator's manual search of S01E05 lists the release the indexer tags with another series' identifier
- **THEN** nothing is asked, and the release is offered "Grab it by force" as before

#### Scenario: An episode with a file
- **WHEN** S01E05 has a file below its profile's cutoff and the only release found is in doubt
- **THEN** nothing is asked

### Requirement: A series' question is answered with one click
The series' page SHALL show an administrator a card "Needs your answer" while a question stands, with one row for each: the release's name, its doubt in one sentence, what a yes does, the indexer, the size, the quality, when it was published and last found, each episode's title and air date, and the buttons "Yes, take this one" and "No, never this one". TV's Wanted page SHALL have a tab "Needs your answer" with every standing question, grouped by series. A yes SHALL be a person's grab by hand with the rules of "Grab this one" and only the question's doubt set aside: bound to the episodes the question names, checked as any grab against the blocklist, a grab in flight, the destination, a client and the plugins, recorded with the person's name and the doubt set aside, and refused with nothing sent when what the card showed has changed. A failed download of it SHALL be followed by no automatic search, as for any grab by hand. When the search that found the release has expired, the yes SHALL be kept, a search of what the question names SHALL start at once, and a search that finds the same release (by its info-hash, or by its folded name and protocol) while the yes stands SHALL take it before any other release, as that person's grab; "Forget this answer" SHALL make a kept yes a question again. A yes for this series SHALL end every other title's question about the same release. A no SHALL put the release on the series' blocklist as a person's block, which "Unblock" undoes, and SHALL NOT block other releases of its group. Only an administrator SHALL see a question or answer one. Every answer SHALL be a post that carries the session's CSRF token, and no answer SHALL be taken from a GET, a notice, a plugin or the API.

#### Scenario: Yes while the search lives
- **WHEN** an administrator answers yes to the question about S01E05 ten minutes after the search that found the release
- **THEN** it is sent for S01E05 alone, the history says that person chose it with the indexer's identifier set aside, and the card no longer lists it

#### Scenario: Yes after the search expired
- **WHEN** the administrator answers yes a day later
- **THEN** the yes is kept on the card with "Forget this answer", a search of S01E05 starts at once, and when it finds the same release it grabs it as that person's choice

#### Scenario: Not found again
- **WHEN** that search does not find the release but finds another release of S01E05 that nothing puts in doubt
- **THEN** the other release is grabbed, and the kept yes ends

#### Scenario: No
- **WHEN** an administrator answers no
- **THEN** the release is on the series' blocklist as a block by that person, no search takes it from any indexer, and "Unblock" removes it

#### Scenario: Changed meanwhile
- **WHEN** S01E05 gets a file after the card was shown, and the administrator then answers yes
- **THEN** nothing is sent, and the card is shown again without the question

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator opens the series' page and TV's Wanted page, and posts a yes
- **THEN** they see no card, no tab and no count, the tab answers 403, and the post is refused with nothing sent

#### Scenario: Without the token
- **WHEN** an administrator's yes is posted without the session's CSRF token, or the yes's address is requested with GET
- **THEN** it is refused, and nothing is sent
