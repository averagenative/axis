## ADDED Requirements

### Requirement: A film waits for a better quality as its profile says
A film with no file SHALL wait as its profile's waits say, counted from the later of when it became wanted (when it was added, or its monitoring was last switched on) and the day it is searched from by its minimum availability (its release date for "announced" and "in cinemas", and `movies.released_after` after it for "released"); with no release date known, from when it became wanted. The start SHALL be worked out from the film's facts each time, so a release date that moves moves it. A search that accepts nothing and finds releases rejected only for the wait SHALL end "waiting", and the film SHALL be wanted, not one that needs attention. Its next automatic search SHALL be no later than the moment the next step of its wait is over, and never sooner than its pacing makes it otherwise. While it waits, its reason (its page, and Wanted movies) SHALL say what it waits for and from which day each lower quality is accepted. A manual search SHALL list a release held by the wait with that reason, and an administrator SHALL be able to grab it by hand as any release the profile rejects.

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

#### Scenario: Waiting outranks a failed release
- **WHEN** a film's only release that the profile takes now is on its blocklist, and another that a later step accepts is held back
- **THEN** its search ends "waiting", the film is wanted and not one that needs attention, and its text names the blocklisted release and does not advise to clear the blocklist

#### Scenario: A profile saved with shorter waits
- **WHEN** an administrator saves a profile with shorter waits, and a film whose last search ended "waiting" has that profile
- **THEN** that film is searched again soon, and then paced by the new waits; a film of another profile, or one that does not wait, is not touched
