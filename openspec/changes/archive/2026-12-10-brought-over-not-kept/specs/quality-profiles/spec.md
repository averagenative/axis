## ADDED Requirements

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
