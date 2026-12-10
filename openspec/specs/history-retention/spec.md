# history-retention Specification

## Purpose
TBD - created by archiving change schema-check-and-key-indexes. Update Purpose after archive.
## Requirements
### Requirement: Searches have a keeping time
A setting on the **History settings** card, `history.keep_searches`, SHALL say how long the searches of movies and series are kept, each with every release it considered, counted from when the search ended: a week by default, from a day to a year, or 0 for forever. The "Keep history for" buttons SHALL NOT change it. The follow-up of each module SHALL delete, once an hour and in bounded batches, the searches older than that, and SHALL log one line saying how many went when any did. Whatever its age, it SHALL keep:

- the 5 latest automatic and the 5 latest manual searches of each movie and series;
- a search that an open grab names, by the search or by one of the releases it stored;
- for a series, the latest automatic search of each episode when that search grabbed nothing, which the episode's state is read from.

A closed grab whose search goes SHALL stay, with its link to the search emptied.

#### Scenario: The default
- **WHEN** a film has eight automatic searches that ended ten days ago and nothing is set
- **THEN** the three oldest go with their releases, the five latest stay, and the log says "deleted 3 old searches of movies"

#### Scenario: Another time, or forever
- **WHEN** the setting is 30 days, or 0, and the searches ended twenty days ago
- **THEN** none goes; at 14 days the three oldest go

#### Scenario: An open grab
- **WHEN** an open grab names an old search that is not among its film's latest five, by the search or by one of its releases
- **THEN** that search stays until the grab is closed, and an old search that a closed grab named goes, the grab staying

#### Scenario: Many episodes of a series searched apart
- **WHEN** each of a series' episodes has two old automatic searches that found nothing
- **THEN** the older search of each episode goes and the latest of each stays, beyond the series' latest five; once those latest ones grabbed, only the series' five latest stay

