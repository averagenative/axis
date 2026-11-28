## MODIFIED Requirements

### Requirement: Gates
A conversion SHALL proceed only while storage is not read-only, the volume is online and writable, the file is a present, unpinned video, the revision's definition is valid, the file is eligible for the revision, a plan can be made, no other conversion of the file is in flight, the file is not remembered as not worth it or already converted with the revision, and free space stays above the floor. A replacement SHALL additionally require a proven revision that is its profile's current one, a player verdict for the file's library root that is safe, or that is unknown with an administrator's acceptance in force for every media server library behind the root whose verdict is unknown (see client-compatibility, "An administrator may accept an unknown verdict"; no setting relaxes this, and a risky verdict SHALL never pass, accepted or not), a local filesystem unless a setting accepts a network one, and, for a new extension, that no file of the new name exists. The gates SHALL be evaluated at request, when a worker claims the work, and immediately before placement, each time with the verdict and the acceptances as they are then. A replacement requested while the verdict was unknown and accepted SHALL record who accepted it and when, and its page SHALL show the verdict when it was asked as unknown and accepted by that person on that day. Where the verdict's condition refuses a replacement, the refusal SHALL say where the verdict and its acceptance are (Player compatibility, Playback verdicts).

#### Scenario: Read-only storage
- **WHEN** storage is read-only
- **THEN** no conversion can be requested and nothing is written

#### Scenario: Locked profile
- **WHEN** a replacement is requested with a revision that has not been proven
- **THEN** it is refused, at request, at claim and before placement

#### Scenario: Unknown verdict
- **WHEN** a replacement is requested and the player check's verdict for the file's root is unknown, and no administrator accepted it
- **THEN** it is refused, and the refusal points at Player compatibility, Playback verdicts

#### Scenario: Risky verdict
- **WHEN** a replacement is requested and the player check's verdict for the file's root is risky
- **THEN** it is refused, whether or not an administrator accepted the unknown verdict before

#### Scenario: Unknown verdict accepted
- **WHEN** a replacement with the profile's current version is requested, the verdict for the file's root is unknown, and an administrator accepted it for every media server library behind the root that is unknown
- **THEN** the condition holds, its words say "The verdict is unknown; accepted by" with the person and the day, and the conversion records that acceptance

#### Scenario: Accepted, but not the current version
- **WHEN** a replacement is requested with a revision that is not its profile's current one, and the unknown verdict was accepted
- **THEN** it is refused

#### Scenario: Acceptance withdrawn before a worker takes it
- **WHEN** a replacement was requested with the unknown verdict accepted, and the acceptance is withdrawn before a worker takes the work
- **THEN** the conversion is refused when a worker takes it, and nothing is replaced

#### Scenario: Trial with a locked profile
- **WHEN** a trial is requested with a revision that has not been proven
- **THEN** it is accepted

#### Scenario: Gate fails later
- **WHEN** a file becomes pinned after its conversion was requested
- **THEN** the conversion stops before placement, its output is removed and the original is unchanged

#### Scenario: Not enough space
- **WHEN** the estimated output would take the volume below its free-space floor
- **THEN** the conversion is refused

#### Scenario: Two requests for one file
- **WHEN** a conversion of a file is requested while another of it is in flight
- **THEN** the second is refused
