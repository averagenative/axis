## MODIFIED Requirements

### Requirement: Gates
A replacement SHALL require, besides its other conditions, a player verdict for the file's library folder that is safe, or that is unknown with an acceptance in force: for every media server library behind the folder whose verdict is unknown, or, when no media server library maps the folder, for the folder itself (see client-compatibility, "An administrator may accept the unknown verdict of a folder no media server library maps"). A risky verdict SHALL never pass, and an acceptance SHALL count for the profile's current version only.

#### Scenario: A folder no media server maps, accepted
- **WHEN** a replacement with the profile's current version is requested in a folder no media server library maps, whose unknown verdict an administrator accepted for that version
- **THEN** the condition holds, and its words name who accepted it and when

#### Scenario: A folder no media server maps, not accepted
- **WHEN** the same replacement is requested and no acceptance is in force
- **THEN** it is refused, as before

#### Scenario: Read-only storage
- **WHEN** storage is read-only
- **THEN** no conversion can be requested and nothing is written

#### Scenario: Locked profile
- **WHEN** a replacement is requested with a revision that has not been proven
- **THEN** it is refused, at request, at claim and before placement

#### Scenario: Unknown verdict
- **WHEN** a replacement is requested and the player check's verdict for the file's root is unknown or risky
- **THEN** it is refused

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
