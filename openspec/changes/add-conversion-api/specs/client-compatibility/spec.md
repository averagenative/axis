## ADDED Requirements

### Requirement: An administrator may accept the unknown verdict of a folder no media server library maps
An administrator SHALL be able to accept, for one library folder and one conversion profile, the unknown playback verdict of a folder that no media server library maps, given for the profile's current version, recording who and when. It SHALL be refused for a folder that a media server library maps, for another version than the one shown, for a profile that does not apply to the folder, and without a person. It SHALL count only while that version is the profile's current one and no media server library maps the folder. Whether a library maps the folder SHALL be read from the stored media server libraries and path maps, whether Player compatibility is on or off. Withdrawing it SHALL delete it; a folder or a profile that is removed SHALL take it with it.

#### Scenario: A folder no media server maps
- **WHEN** no media server library maps the Movies folder and an administrator accepts its unknown verdict for the current version of a profile
- **THEN** the verdict stays unknown, and the gate of a replacement reads it as accepted by that person on that day, for a folder no media server maps

#### Scenario: Player compatibility switched off after mapping
- **WHEN** a media server library maps a folder and Player compatibility is then switched off
- **THEN** a new acceptance of the folder is refused, an acceptance given before does not count, and the gate of a replacement reads the verdict as unknown and not accepted

#### Scenario: Mapped later
- **WHEN** a media server library comes to map a folder whose unknown verdict was accepted
- **THEN** the folder's acceptance no longer counts, the library's verdict decides, and a new acceptance of the folder is refused

#### Scenario: A new version
- **WHEN** a new version of the profile becomes current
- **THEN** the acceptance of the old version does not count
