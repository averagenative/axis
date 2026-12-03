## MODIFIED Requirements

### Requirement: A name is matched to a title without guessing
A read name SHALL be matched to a known title by its cleaned title, original title or other names, and its year, with the year allowed to differ by one. A title of that name whose known year differs by more SHALL NOT fit, and neither a title of that name with no year known nor one a year off SHALL stand in the way of the one title whose year is the name's; two titles of the name's own year SHALL be ambiguous. The result SHALL be a match, no match or ambiguous, ambiguous SHALL NOT be treated as a match, and the reason SHALL name each title with its year, or say it has none. In a search, the only thing that settles an ambiguous name SHALL be an identifier the release's indexer states, as the requirement "An identifier the indexer states on a release settles its title" says.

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

## ADDED Requirements

### Requirement: An identifier the indexer states on a release settles its title
When a search of a movie or a series reads a release, the identifiers its indexer states on it (IMDb, TMDb, TheTVDB) SHALL be compared with the identifiers of the same kinds of the title asked for, each as a number: an IMDb identifier with or without "tt" and leading zeros, a TMDb or TheTVDB identifier as digits. A value that is not such a number SHALL NOT be compared. Then:
- An identifier that is the title's own, with none that differs from the title's of its kind and none that is another compared title's where the title has none of that kind, SHALL settle a name that more than one title fits when the title asked for is among them by its name alone; the release SHALL then be this title, and its reason SHALL say that the indexer's identifier decided it.
- An identifier that differs from the title's own of the same kind SHALL make the release another title, whatever its name fits, with a reason that names both identifiers and, when it is one of the titles compared, the other title; except for a series, when the name fits the series asked for alone and states the series' year: the release SHALL then be this series, and its reason SHALL name both identifiers and say that its name and year are this series'.
- A name that matches another title, or no title, SHALL stay so whatever identifier is stated, and every other rule (a sample, a password, an archive's or a program's extension, the blocklist, the quality profile) SHALL apply as to any release.
- With no identifier stated, or only identifiers of kinds the title has none of, the release SHALL be matched by its name alone.

That a search asked an indexer by the title's identifier SHALL count for nothing. A release a search stored SHALL keep the verdict it was stored with.

#### Scenario: Two films of one name and year
- **WHEN** a wanted film *The Tin Meridian* (2026) has the IMDb identifier tt0900001, another *The Tin Meridian* (2026) is in the store by its TMDb identifier alone, and a release named `The.Tin.Meridian.2026.1080p.WEB-DL.DDP5.1.H.264-SAME` is found with its indexer stating tt0900001
- **THEN** the release is the film, its reason ends with "its indexer says it is this movie (IMDb tt0900001), and that decided it", and an automatic search grabs it when the profile accepts it

#### Scenario: The other film's identifier
- **WHEN** a release with the same name is found with its indexer stating the other film's TMDb identifier
- **THEN** it is ruled out as another movie, and its reason names that TMDb identifier, the other film with its year, and the film's own TMDb identifier

#### Scenario: Another identifier
- **WHEN** a release with the same name is found with its indexer stating the IMDb identifier tt0900009
- **THEN** it is ruled out as another movie, with "its indexer says it is IMDb tt0900009, another movie than this one (IMDb tt0900001)"

#### Scenario: No identifier
- **WHEN** a release with the same name is found and its indexer states no identifier
- **THEN** it could be more than one title, and is not taken

#### Scenario: A name of another title
- **WHEN** a release named `The.Tin.Meridian.1987.1080p.BluRay.x264-YEAR` is found, its indexer stating tt0900001, and a *The Tin Meridian* (1987) is among the titles compared
- **THEN** it is another movie, as its name says

#### Scenario: Settled and still a program
- **WHEN** the film's own identifier settles a release whose name ends in `.exe`, or whose quality the profile does not allow
- **THEN** it is the film, and it is rejected for that rule

#### Scenario: Two series of one name and year
- **WHEN** a series *Harbour Lights* (2024) with the TheTVDB identifier 360002 is searched, another *Harbour Lights* (2024) is known by the TheTVDB identifier 345678, and releases of S01E02 state 360002, 345678 or none
- **THEN** the release stating 360002 is the series and is judged for the episode it holds, the release stating 345678 is ruled out as another series that is named, and the release stating none could be more than one title

#### Scenario: A series filed under an older one of its name
- **WHEN** a series *Harbour Lights* (2024) with the TheTVDB identifier 360002 is searched, a *Harbour Lights* (1998) is known by the TheTVDB identifier 345678, and releases of S01E02 named `Harbour.Lights.2024.S01E02...`, `Harbour.Lights.S01E02...` and `Harbour.Lights.1998.S01E02...` all state 345678
- **THEN** the release with 2024 in its name is the series, its reason names both identifiers and says that its name and year are this series', and it can be grabbed; the other two are ruled out

#### Scenario: Not a number
- **WHEN** an indexer states an identifier that is not a number of its kind
- **THEN** it is not compared, and the release is matched by its name alone
