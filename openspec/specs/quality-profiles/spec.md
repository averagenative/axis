# quality-profiles Specification

## Purpose
How Axis decides which releases are acceptable, which is best, and whether one is worth replacing the file on disk: a fixed quality ladder, user profiles over it, and decisions that state their reasons.
## Requirements
### Requirement: Qualities form a fixed ladder
The daemon SHALL place every release and file on a fixed, ordered ladder of qualities derived from its source and resolution. A release whose source or resolution is not known SHALL be of unknown quality.

#### Scenario: Order
- **WHEN** a WEB-DL 1080p release and a BluRay 1080p release are compared on the ladder
- **THEN** the BluRay is the higher

#### Scenario: Unknown
- **WHEN** a release name states no resolution
- **THEN** its quality is unknown

### Requirement: A profile says what is acceptable and what is preferred
A quality profile SHALL state the allowed qualities in order of preference, the quality at which upgrading stops, size limits, and preference rules that require, reject, prefer or avoid releases by their parsed fields.

A profile's sizes per minute SHALL be measured against the runtime of everything a release holds. Its largest size for any release SHALL apply once for each episode a release holds, as the series' data counts them, so that a release of several episodes is not rejected for a size at which its episodes would each be accepted. A film, a single episode, and a release whose count of episodes is not known SHALL have the largest size once. "Try a release name" SHALL count the episodes a name states, and SHALL check a whole season once and say so, since it matches no series.

#### Scenario: Largest release for a pack
- **WHEN** a profile's largest release is 24 GiB and a release holds four episodes
- **THEN** it is accepted by that limit up to 96 GiB, and its rejection above that names both figures

#### Scenario: Largest release for one
- **WHEN** a profile's largest release is 24 GiB and a film or a single episode is one byte larger
- **THEN** it is rejected as above the profile's limit for any release

#### Scenario: Not allowed
- **WHEN** a release's quality is not among the profile's allowed qualities
- **THEN** it is rejected

#### Scenario: Required field
- **WHEN** a profile requires a video codec and a release has another
- **THEN** it is rejected

### Requirement: Every decision states its reasons
For each release the daemon SHALL say whether it is accepted or rejected and SHALL state every reason for a rejection in plain words.

#### Scenario: Several reasons
- **WHEN** a release is both too large and of a rejected codec
- **THEN** both reasons are stated

### Requirement: Some releases are never accepted
Samples, password-protected releases, releases with no readable title and releases that do not match the title asked for SHALL be rejected whatever the profile says. Cinema recordings and the like SHALL be accepted only when a profile's separate switch allows them. No search SHALL grab a release rejected by such a fixed rule. An administrator's grab by force, and nothing else, SHALL be able to take a release whose only fixed rules are about its name: it does not match the title asked for, it could be more than one title, its year differs, its indexer states another title's identifier, no title can be read from it, or no episode of the series' data can be read from it. A sample, a password-protected release, a name that ends in an archive's or a program's extension and a Usenet subject line for one part of an upload SHALL NOT be taken by anyone.

#### Scenario: Ambiguous match
- **WHEN** a release's match to the title is ambiguous
- **THEN** it is rejected

#### Scenario: Cinema recording
- **WHEN** a profile lists every quality as allowed but has not switched on unwanted sources
- **THEN** a cam release is rejected

#### Scenario: A rule about the name
- **WHEN** a stored release is rejected only because it could be more than one title
- **THEN** it may be grabbed by force by an administrator, and by no search

#### Scenario: A rule that protects the system
- **WHEN** a stored release is password-protected and also could be more than one title
- **THEN** it may not be grabbed by force

### Requirement: Accepted releases are ranked
Accepted releases SHALL be ranked with a torrent whose indexer reports 0 seeders after every other accepted release, whatever its quality, and then by quality preference, then preference score, then revision, then the remaining tie-breakers, and the ranking SHALL be explainable. A torrent whose seeders are not known SHALL NOT be ranked as one with 0 seeders. A torrent with 0 seeders SHALL still be accepted, and SHALL be taken when no release above it can be had. Among torrents with 0 seeders the order SHALL be the one the remaining keys give. Where the ranking is explained, a release ranked above a torrent with 0 seeders for that reason SHALL be said to be so because the other is a torrent with no seeders.

#### Scenario: Quality first
- **WHEN** one accepted release has a higher quality and another a higher preference score
- **THEN** the higher quality ranks first

#### Scenario: A torrent with no seeders of a higher quality
- **WHEN** a search for Example Movie (2010) finds `Example.Movie.2010.1080p.BluRay.x264-GRP`, a torrent with 0 seeders, and `Example.Movie.2010.1080p.WEB.H264-OTHER`, a torrent with 52 seeders, and the profile accepts both and ranks BluRay 1080p above WEB-DL 1080p
- **THEN** the WEB-DL ranks first and is grabbed, and the grab's reason says that the other is a torrent with no seeders, which ranks after every other acceptable release, whatever its quality

#### Scenario: One seeder is not none
- **WHEN** the BluRay has 1 seeder and the WEB-DL 52
- **THEN** the BluRay ranks first, by quality, as before

#### Scenario: Seeders not known
- **WHEN** a torrent whose seeders are not known and a torrent with 0 seeders of a higher quality are accepted
- **THEN** the one whose seeders are not known ranks first, and against a torrent of its quality with seeders it ranks as before

#### Scenario: Several torrents with no seeders
- **WHEN** a BluRay 1080p and a WEB-DL 1080p are accepted, each a torrent with 0 seeders
- **THEN** the BluRay ranks first, as before

#### Scenario: The only one accepted
- **WHEN** the only accepted release is a torrent with 0 seeders
- **THEN** it ranks first and is grabbed

#### Scenario: The next best after a failure
- **WHEN** the WEB-DL with 52 seeders was grabbed and fails, and the BluRay with 0 seeders is the one acceptable release left
- **THEN** the search for the next best grabs the BluRay

#### Scenario: Usenet of a lower quality
- **WHEN** a Usenet release of HDTV 1080p and a torrent of BluRay 1080p with 0 seeders are accepted, whichever kind of indexer is preferred
- **THEN** the Usenet release ranks first

#### Scenario: The smaller first
- **WHEN** a profile takes the smaller release first, and a smaller torrent with 0 seeders and a larger one with seeders of the same quality are accepted
- **THEN** the larger one with seeders ranks first

#### Scenario: A plugin's rank
- **WHEN** a plugin prefers a torrent with 0 seeders over a release of the same quality with seeders
- **THEN** the torrent with 0 seeders still ranks after it

#### Scenario: By hand
- **WHEN** a person grabs a torrent with 0 seeders from a manual search, where it is listed under the acceptable releases below one with seeders
- **THEN** it is grabbed

### Requirement: Upgrades stop at the cutoff
A release SHALL be an upgrade only when it is better than the file on disk by the profile's rules, and no upgrade SHALL be sought once the file on disk is at or above the cutoff.

#### Scenario: At the cutoff
- **WHEN** the file on disk is at the profile's cutoff
- **THEN** no release is an upgrade

#### Scenario: A file Axis converted
- **WHEN** the file on disk was converted by Axis from a Remux
- **THEN** it counts as a Remux, and a BluRay encode is not an upgrade

### Requirement: Profiles are edited and tried on a page
The daemon SHALL provide a page listing quality profiles, where administrators copy and edit them, and where a release name can be tried against a quality profile to see how it was read and decided. The trial SHALL be offered as "Try a release name".

#### Scenario: Try a release name
- **WHEN** a release name is tried against a quality profile
- **THEN** the page shows what the release name says and the decision with its reasons

#### Scenario: Built-in
- **WHEN** an administrator tries to change a built-in profile
- **THEN** it is refused, and copying it is offered

### Requirement: Better releases decides whether a file is replaced by another release
The settings SHALL have a setting "Better releases" (key `quality.upgrades`, under the Quality profiles module) with two values: `never` ("Never replace a file Axis has with another release") and `profile` ("As each quality profile says"). Its default SHALL be `never`, for a new installation and for an existing database, which has no stored value and reads the default. The setting SHALL be read first: with `never`, a release SHALL NOT be an upgrade for any title that has a file, whatever the profile's rules say, a proper or a repack included, and the quality decision SHALL give the reason "upgrades_never": "a file is on disk, and Axis never replaces a file it has with another release (Settings, Better releases)". The marks kept by hand and brought over SHALL bind further and SHALL NOT release a file that the setting binds. A title without a file SHALL be decided as before. A person's own grab SHALL stay possible, with the profile set aside. Axis has no feed (RSS) path that could bypass the setting. While the setting is `never`, the quality profile editor SHALL say beside its upgrade rules that they are switched off, with a link to the setting, and a profile's page SHALL say "Upgrades: switched off for every profile".

#### Scenario: Default
- **WHEN** a database made before the setting is read
- **THEN** Better releases is "Never", and no migration ran for it

#### Scenario: A proper over a file
- **WHEN** the setting is `never` and a repack of the release on disk is judged
- **THEN** it is rejected with the reason "upgrades_never"

#### Scenario: As each profile says
- **WHEN** the setting is `profile` and a release is better than the file by the profile's rules and the file is below its cutoff
- **THEN** it is an upgrade, as before

#### Scenario: The editor says the rules are off
- **WHEN** the setting is `never` and a person opens a profile in the editor
- **THEN** the page says the upgrade rules are switched off and links to Better releases in Settings

### Requirement: A profile may wait for a better quality before it takes a lower one
A quality profile SHALL be able to give each place (tier) of its order a wait of 0 to 365 days, stored as the optional member `wait` of its definition, one number for each place. The first place SHALL wait 0 days, and no place SHALL wait fewer days than the place above it; a profile that breaks either SHALL be refused, with the problem beside the place it is about. A profile with no wait (every profile stored before waits existed) SHALL decide exactly as before, and its stored definition SHALL be unchanged. A release of unknown quality, when the profile allows it, SHALL wait as the last place.

With no file on disk and the start of the title's wait given, a release whose place waits more days than have passed since that start SHALL be rejected with the reason "wait", of the profile's kind, that says the day it is accepted from (the wait is over at 00:00 UTC of the day after its days have passed, so the day named is true for all of it) and what the profile waits for first ("accepted from 2026-12-14: this profile waits 14 days for 2160p first"), with every other reason it has. With a file on disk the wait SHALL NOT apply: the upgrade rules decide. With no start given (trying a name, an import), the wait SHALL NOT be applied, and the decision SHALL note that.

#### Scenario: Above the first step
- **WHEN** a profile takes 2160p at once and 1080p after 14 days, and a 2160p release is judged three days into the title's wait
- **THEN** it is accepted

#### Scenario: Below a step before it is over
- **WHEN** the same profile judges a 1080p release three days into the wait
- **THEN** it is rejected with the reason "wait", which says the day 14 days after the start of the wait and that the profile waits for 2160p first

#### Scenario: After the step
- **WHEN** the same release is judged 14 days into the wait
- **THEN** it is accepted

#### Scenario: The day is the day it lifts
- **WHEN** a title became wanted at 23:59 UTC on 2026-11-30 and the profile waits 14 days, and a 1080p release is judged at 10:00 UTC on 2026-12-14
- **THEN** it is rejected with "accepted from 2026-12-15", and it is accepted from 00:00 UTC on 2026-12-15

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
The built-in profile with the slug `anything` SHALL be called Any quality, and SHALL keep accepting every quality but cinema recordings and pre-release copies, best first, then releases of unknown quality and disc images. A built-in profile Small preferred (`small_preferred`) SHALL accept WEB-DL and WEBRip 1080p first with HEVC preferred, then any other 1080p but a remux, then 720p, within size limits of its own, and SHALL NOT upgrade. What the other built-ins accept SHALL NOT change. No built-in SHALL wait.

#### Scenario: Small preferred takes the smaller first
- **WHEN** a 97-minute film has two H.264 1080p WEB-DL torrents, 6.3 GiB with 150 seeders and 1.9 GiB with 30, and an HEVC one
- **THEN** Small preferred ranks the HEVC one first, then the 1.9 GiB one, then the 6.3 GiB one; Small 1080p, which has no such option, ranks by seeders; and a release below the minimum size is rejected, never ranked

#### Scenario: Small preferred settles
- **WHEN** a film's only releases are a 1080p WEB-DL in H.264 of 5 GiB and a 720p WEB-DL
- **THEN** Small preferred accepts both, the 1080p first, and Small 1080p accepts neither

#### Scenario: The old name
- **WHEN** a film's profile is the built-in once called Anything
- **THEN** it is still its profile, called Any quality

### Requirement: A profile may take the smaller release first within a place
A quality profile SHALL have an option, stored as the member `small` only when set, that ranks the smaller of two releases of the same place, score, revision and protocol preference before the one with more seeders or a younger post, for releases of a known quality when the runtime is known. The option SHALL be a switch in the profile editor, with a sentence of help, and Small preferred SHALL have it set.

#### Scenario: The smaller of two releases of one place
- **WHEN** a profile has the option set, and two accepted releases of the same place, score, revision and protocol are 4 GB with 12 seeders and 9 GB with 80 seeders, for a movie whose runtime is known
- **THEN** the 4 GB release ranks first; with the option not set, the 9 GB release ranks first

### Requirement: The editor keeps each place's wait with the place
When the editor removes, joins, splits or moves a place, each place SHALL keep its own wait. A wait that would then break the rules (the first place 0, none fewer than the place above) SHALL be raised in the obvious direction, and the form SHALL say so; the places SHALL NOT be reordered.

#### Scenario: A place removed
- **WHEN** the places wait 0, 14, 45 and 90 days and the second is removed
- **THEN** the places wait 0, 45 and 90 days

#### Scenario: A place moved past a longer wait
- **WHEN** the third place (45 days) is moved above the second (14 days)
- **THEN** the places wait 0, 45 and 45 days, and the form says that the place that waited 14 days now waits 45

