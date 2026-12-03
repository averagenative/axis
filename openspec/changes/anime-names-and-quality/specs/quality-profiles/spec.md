## MODIFIED Requirements

### Requirement: Qualities form a fixed ladder
The daemon SHALL place every release and file on a fixed, ordered ladder of qualities derived from its source and resolution. A release whose source or resolution is not known SHALL be of unknown quality, except a release of a series marked as anime whose name states a resolution, as the requirement on such releases says.

#### Scenario: Order
- **WHEN** a WEB-DL 1080p release and a BluRay 1080p release are compared on the ladder
- **THEN** the BluRay is the higher

#### Scenario: Unknown
- **WHEN** a release name states no resolution
- **THEN** its quality is unknown

## ADDED Requirements

### Requirement: An anime series' release that states a resolution and no source is placed as a web release
When a release is judged for a series marked as anime, in its searches (scheduled, a person's and its manual searches), in "which profile would take them", and in the import of its downloads, a name that states a resolution and no source SHALL be placed as WEBRip of that resolution: that quality's place in the profile's order, that quality's size limits, and the profile's rules as for any release of that quality. The decision SHALL say in words that the name states the resolution and no source, and that for an anime series it is taken as WEBRip of that resolution. Such a release SHALL never be an upgrade over a file on disk, whatever the profile and Settings, Better releases, say. The import of such a release for an anime series SHALL record the file as of an unknown source at its resolution (the picture's, else the name's), so that it is replaced by nothing but a profile that upgrades a file of unknown source. A name that states a source SHALL be placed by it as before, and a name with no resolution SHALL stay of unknown quality. For a film, for a series not marked as anime, and for "Try a release name", nothing SHALL change.

#### Scenario: Taken under the default profile
- **WHEN** a search of S02E09 of an anime series, whose absolute 21 is S02E09 and whose episodes run 24 minutes, finds `[Group] The Lantern Keepers - 21 (1080p) [0A1B2C3D].mkv` of 1.4 GiB, under Balanced 1080p
- **THEN** it is accepted as WEBRip 1080p, and its decision says that the name states 1080p and no source and that for an anime series it is taken as WEBRip 1080p

#### Scenario: A name in the encoder's form
- **WHEN** the same search finds `[Group] The Lantern Keepers - 21 [1080p HEVC x265 10Bit][AAC]` of 350 MiB
- **THEN** it is accepted as WEBRip 1080p, and Balanced 1080p's preference for HEVC counts for it

#### Scenario: The size limits apply
- **WHEN** the same release of 1.4 GiB is judged under Small 1080p
- **THEN** it is rejected as above that profile's limit for a 24-minute episode at WEBRip 1080p, not as of unknown quality

#### Scenario: Never an upgrade
- **WHEN** S02E09 has a file and Settings, Better releases, lets the profiles upgrade, and a search finds the release
- **THEN** it is not an upgrade, and the reason says that its source was taken from its resolution, so it is not known to be better than the file on disk

#### Scenario: A series not marked as anime
- **WHEN** a series that is not marked as anime is searched and finds `[Group] The Lantern Keepers - S02E09 (1080p) [0A1B2C3D].mkv`
- **THEN** its quality is unknown and Balanced 1080p rejects it, as before

#### Scenario: A film
- **WHEN** a film's search finds `Copper.Lanterns.2026.1080p.x264-GRP`
- **THEN** its quality is unknown, as before

#### Scenario: A source stated
- **WHEN** an anime series' search finds `[Group] The Lantern Keepers - S02E09 [CR WEB-DL 1080p]`
- **THEN** it is WEB-DL 1080p, as before

#### Scenario: The import
- **WHEN** a search grabbed `[Group] The Lantern Keepers - 21 (1080p) [0A1B2C3D].mkv` for S02E09 of an anime series, and its download holds that file with a 1080p picture
- **THEN** the import is not held for its quality, the file is placed on S02E09, and it is recorded as of an unknown source at 1080p, which no built-in profile upgrades

#### Scenario: Try a release name
- **WHEN** an administrator tries `[Group] The Lantern Keepers - 21 (1080p) [0A1B2C3D].mkv` on the Quality page
- **THEN** its quality is unknown, as before
