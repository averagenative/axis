## ADDED Requirements

### Requirement: A profile may wait for a better quality before it takes a lower one
A quality profile SHALL be able to give each place (tier) of its order a wait of 0 to 365 days, stored as the optional member `wait` of its definition, one number for each place. The first place SHALL wait 0 days, and no place SHALL wait fewer days than the place above it; a profile that breaks either SHALL be refused, with the problem beside the place it is about. A profile with no wait (every profile stored before waits existed) SHALL decide exactly as before, and its stored definition SHALL be unchanged. A release of unknown quality, when the profile allows it, SHALL wait as the last place.

With no file on disk and the start of the title's wait given, a release whose place waits more days than have passed since that start SHALL be rejected with the reason "wait", of the profile's kind, that says the day it is accepted from and what the profile waits for first ("accepted from 2026-12-14: this profile waits 14 days for 2160p first"), with every other reason it has. With a file on disk the wait SHALL NOT apply: the upgrade rules decide. With no start given (trying a name, an import), the wait SHALL NOT be applied, and the decision SHALL note that.

#### Scenario: Above the first step
- **WHEN** a profile takes 2160p at once and 1080p after 14 days, and a 2160p release is judged three days into the title's wait
- **THEN** it is accepted

#### Scenario: Below a step before it is over
- **WHEN** the same profile judges a 1080p release three days into the wait
- **THEN** it is rejected with the reason "wait", which says the day 14 days after the start of the wait and that the profile waits for 2160p first

#### Scenario: After the step
- **WHEN** the same release is judged 14 days into the wait
- **THEN** it is accepted

#### Scenario: A file on disk
- **WHEN** a title has a file and the profile upgrades it
- **THEN** a release is judged by the upgrade rules, and never rejected for the wait

#### Scenario: No wait
- **WHEN** a profile has no wait
- **THEN** every release is decided as before

#### Scenario: A wait that goes down
- **WHEN** an administrator saves a profile whose third place waits 7 days and whose second waits 14
- **THEN** the profile is not saved, and the third place says that a lower quality is never accepted sooner than one above it

### Requirement: Built-in profiles for settling
The built-in profile with the slug `anything` SHALL be called Best available, and SHALL keep accepting every quality but cinema recordings and pre-release copies, best first, then releases of unknown quality and disc images. A built-in profile Small preferred (`small_preferred`) SHALL accept WEB-DL and WEBRip 1080p first with HEVC preferred, then any other 1080p but a remux, then 720p, within size limits of its own, and SHALL NOT upgrade. What the other built-ins accept SHALL NOT change. No built-in SHALL wait.

#### Scenario: Small preferred settles
- **WHEN** a film's only releases are a 1080p WEB-DL in H.264 of 5 GiB and a 720p WEB-DL
- **THEN** Small preferred accepts both, the 1080p first, and Small 1080p accepts neither

#### Scenario: The old name
- **WHEN** a film's profile is the built-in once called Anything
- **THEN** it is still its profile, called Best available
