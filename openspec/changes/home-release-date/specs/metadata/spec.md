## ADDED Requirements

### Requirement: A film's full record keeps its home release date
A film's full record from TMDb SHALL keep its home release date: the earliest digital (type 4) or physical (type 5) release date in the region setting, or, when the region has none, the earliest such date in any country. Premiere, theatrical and television dates SHALL NOT give one. The date SHALL be read from the `release_dates` member that the film's one request already appends, with no further request. An entry whose country is not a two-letter code, whose type is not a number of TMDb's, or whose date is not a date SHALL be passed over, and at most 1,000 dates SHALL be looked at. A search's answer, a list's answer and a series' record SHALL NOT give one, and SHALL NOT replace or clear the one a full record stored. A full record with no such date SHALL clear the stored one. The title's page SHALL show it as the fact "Out to buy or stream".

#### Scenario: The region's date
- **WHEN** a film's record gives, in the region, a theatrical date, a disc date of 2031-06-10 and a digital date of 2031-04-22
- **THEN** its home release date is 2031-04-22

#### Scenario: Another country's date
- **WHEN** a film's record gives no digital or disc date in the region, one of 2031-07-01 in GB and one of 2031-05-15 in DE
- **THEN** its home release date is 2031-05-15

#### Scenario: The region first
- **WHEN** a film's record gives a digital date of 2031-04-01 in GB and of 2031-05-01 in the region
- **THEN** its home release date is 2031-05-01

#### Scenario: None
- **WHEN** a film's record gives only premiere, theatrical and television dates
- **THEN** it has no home release date

### Requirement: A film that waits for its home release is refreshed daily
A released film whose release date plus the Movies module's `movies.released_after` is still ahead, and that has no home release date on or before today, SHALL be refreshed as often as a film not yet out (`metadata.fresh_unreleased`), so that a home release date the provider adds is read within a day. Once its home release date has come, or `movies.released_after` after its release date has passed, it SHALL be refreshed as a released film again. With `movies.released_after` at 0, released films SHALL be refreshed as before.

#### Scenario: Waiting
- **WHEN** a released film came out in cinemas ten days ago, has no home release date, and its full record was fetched two days ago
- **THEN** the refresh job reads its full record again

#### Scenario: Out to buy or stream
- **WHEN** the same film's home release date was yesterday
- **THEN** the refresh job leaves it until `metadata.fresh_released` has passed

#### Scenario: The 90 days are over
- **WHEN** a released film came out in cinemas 90 days ago and has no home release date
- **THEN** the refresh job leaves it until `metadata.fresh_released` has passed
