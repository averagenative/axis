## ADDED Requirements

### Requirement: Released means out to buy, rent or stream
With the minimum availability "released", a film SHALL be available from its home release date (the day it came out to buy, rent or stream, as its full record gives it) when that is sooner than its release date plus `movies.released_after`, and otherwise from its release date plus `movies.released_after`, as before. A film with no home release date SHALL keep the rule it had before. A home release date SHALL never make a film unavailable that the rule before would call available: a film whose release date plus `movies.released_after` has passed, and a film with no release date that its provider calls released, SHALL stay available. A film with no release date that its provider does not call released SHALL be available from its home release date when it has one. The minimum availabilities "in cinemas" and "announced" SHALL NOT use the home release date. The films list's state, its counts and its tabs SHALL agree with the film's own state in every case. While a film is not available, its reason SHALL say in one sentence which day counts and why: "Not searched for before 2031-03-04: it is out to buy or stream then (TMDb).", "Not searched for before 2031-05-17: no date to buy or stream it is known, so Axis assumes 90 days after the cinema.", or, when the home release date is later, "Not searched for before 2031-05-17, 90 days after the cinema, which is sooner than the date TMDb gives to buy or stream it, 2031-06-10.". With "released" and no home release date known, the film's settings card SHALL show "Out to buy or stream" as "Not known: Axis assumes 90 days after the cinema," and the day.

#### Scenario: Out to buy or stream before the 90 days
- **WHEN** a film with "released" came out in cinemas 30 days ago and its home release date was yesterday
- **THEN** it is wanted and searched for, and the films list counts it as wanted

#### Scenario: A home release date ahead
- **WHEN** a film with "released" came out in cinemas on 2031-02-20 and its home release date is 2031-03-04, still ahead
- **THEN** it is not available, and its reason is "Not searched for before 2031-03-04: it is out to buy or stream then (TMDb)."

#### Scenario: None known
- **WHEN** a film with "released" came out in cinemas on 2031-02-16 and has no home release date
- **THEN** it is not available, its reason is "Not searched for before 2031-05-17: no date to buy or stream it is known, so Axis assumes 90 days after the cinema.", and its settings card says "Not known: Axis assumes 90 days after the cinema, 2031-05-17"

#### Scenario: Never later than before
- **WHEN** a film with "released" came out in cinemas 200 days ago and its home release date is ahead
- **THEN** it stays available

#### Scenario: In cinemas
- **WHEN** a film with "in cinemas" has a home release date before its release date, and its release date is ahead
- **THEN** it is not available until its release date

## MODIFIED Requirements

### Requirement: A film waits for a better quality as its profile says
A film with no file SHALL wait as its profile's waits say, counted from the later of when it became wanted (when it was added, or its monitoring was last switched on) and the day it is searched from by its minimum availability (its release date for "announced" and "in cinemas"; for "released", its home release date when that is sooner than `movies.released_after` after its release date, and that day otherwise); with no release date known, from when it became wanted. The start SHALL be worked out from the film's facts each time, so a release date that moves moves it. A search that accepts nothing and finds releases rejected only for the wait SHALL end "waiting", and the film SHALL be wanted, not one that needs attention. Its next automatic search SHALL be no later than the moment the next step of its wait is over, and never sooner than its pacing makes it otherwise. While it waits, its reason (its page, and Wanted movies) SHALL say what it waits for and from which day each lower quality is accepted. A manual search SHALL list a release held by the wait with that reason, and an administrator SHALL be able to grab it by hand as any release the profile rejects.

#### Scenario: Waiting
- **WHEN** a film whose profile takes BluRay 2160p at once and BluRay 1080p after 14 days became wanted ten days ago, and a search finds only a BluRay 1080p release
- **THEN** nothing is grabbed, the search ends "waiting", the film is wanted and says "Waiting for 2160p: BluRay 1080p is accepted from" the day, and its next search is 14 days after it became wanted, not the week its floor says

#### Scenario: Not more often
- **WHEN** the same film's floor is 6 hours
- **THEN** its next search is 6 hours on

#### Scenario: Settled
- **WHEN** the same film became wanted fifteen days ago and the search finds the BluRay 1080p release and a WEB-DL 1080p release that waits 45 days
- **THEN** the BluRay 1080p is grabbed

#### Scenario: Wanted again
- **WHEN** a film is switched off and on
- **THEN** its wait starts again from that moment

#### Scenario: By hand
- **WHEN** an administrator grabs a release the wait holds, from a manual search
- **THEN** it is grabbed with the profile set aside

#### Scenario: From its home release
- **WHEN** a film with "released", wanted for a year, came out in cinemas on 2026-11-01 and to buy or stream on 2026-11-10
- **THEN** its wait counts from 2026-11-10
