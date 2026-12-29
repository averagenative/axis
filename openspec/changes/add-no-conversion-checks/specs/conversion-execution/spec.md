## ADDED Requirements

### Requirement: No checks before converting, by choice
The setting `convert.no_checks` SHALL be off by default and changed on the Settings page only. While it is on, nothing about a file's picture and none of the estimate's refusals SHALL keep it from being listed or planned, and a file the estimate cannot size SHALL be counted at its own size.

#### Scenario: A 10-bit picture with no colour signalling
- **WHEN** the setting is on and a file's 10-bit picture has no transfer and no HDR metadata
- **THEN** it is listed and planned as SDR

#### Scenario: Already efficient
- **WHEN** the setting is on and a file is already in the profile's codec below its threshold
- **THEN** it is listed

#### Scenario: Off
- **WHEN** the setting is off
- **THEN** every check before converting is made as before

### Requirement: What no checks still refuses
While `convert.no_checks` is on, files with other hard links, what the output cannot carry, HDR a profile would tone-map to SDR, and files not probed or offline SHALL still be refused, and every check after the encode SHALL be made as before.

#### Scenario: Other hard links
- **WHEN** the setting is on and a file has another hard link
- **THEN** it is left out as pinned

#### Scenario: Not smaller
- **WHEN** the setting is on and the converted file is not smaller by the profile's saving
- **THEN** check 9 fails and the original is kept

### Requirement: Left out before the setting was on

A standing run SHALL look again, at its next look, at each file it left out after its list was made for a reason `convert.no_checks` lifts, once that setting is on, and decide it as it is now. It SHALL NOT look again at a file of its first list.

#### Scenario: Already efficient, then the setting is switched on
- **WHEN** a standing run left out a new file as already efficient, and the setting is then switched on
- **THEN** its next look adds the file, and the exclusion goes

#### Scenario: Setting off
- **WHEN** the setting stays off
- **THEN** the file stays left out, and its next look changes nothing
