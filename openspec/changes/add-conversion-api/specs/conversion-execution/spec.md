## MODIFIED Requirements

### Requirement: Gates
A replacement SHALL require, besides its other conditions, a player verdict for the file's library folder that is safe, or that is unknown with an acceptance in force: for every media server library behind the folder whose verdict is unknown, or, when no media server library maps the folder, for the folder itself (see client-compatibility, "An administrator may accept the unknown verdict of a folder no media server library maps"). A risky verdict SHALL never pass, and an acceptance SHALL count for the profile's current version only.

#### Scenario: A folder no media server maps, accepted
- **WHEN** a replacement with the profile's current version is requested in a folder no media server library maps, whose unknown verdict an administrator accepted for that version
- **THEN** the condition holds, and its words name who accepted it and when

#### Scenario: A folder no media server maps, not accepted
- **WHEN** the same replacement is requested and no acceptance is in force
- **THEN** it is refused, as before
