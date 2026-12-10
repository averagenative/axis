## MODIFIED Requirements

### Requirement: Navigation entries carry a group
A module's navigation entry SHALL be able to state the group it belongs to and whether it is for administrators only. An entry that states no group SHALL be placed in the system group. An entry of the media group SHALL be able to name its media type, and an entry of the system group SHALL name one of System's groups (General, Sources, Access and network, Health); an entry of the system group that names none SHALL be reported by a warning when the daemon starts.

#### Scenario: Default group
- **WHEN** a module registers an entry without a group
- **THEN** it appears in the system group

#### Scenario: A System page names its group
- **WHEN** a module registers an entry of the system group that names Sources
- **THEN** the entry appears under System, in Sources

#### Scenario: A System page names no group
- **WHEN** a module registers an entry of the system group that names none of System's groups
- **THEN** the daemon logs a warning at start that names the entry, its path and the module
