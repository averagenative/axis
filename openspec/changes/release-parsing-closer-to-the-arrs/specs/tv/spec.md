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
