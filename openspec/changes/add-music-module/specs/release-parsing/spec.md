# release-parsing Specification (delta)

## ADDED Requirements

### Requirement: A music release name is read into its own fields
Axis SHALL read a release name for music with a reader of its own, beside the film reader and the book reader, into: the artist or artists, the album title, the edition's note, the year, the format (codec, a bitrate or a LAME quality, a bit depth and a sample rate), the source (CD, WEB, vinyl, a live source), the number of discs, the marks of a kind (single, EP, soundtrack, live, bootleg, Various Artists), a discography or an image with a cue sheet, the catalogue number and the group. It SHALL read both the scene form, words joined by hyphens and underscores ("Artist-Album-WEB-2019-GRP"), and the tracker form ("Artist - Album (Year) [FLAC]"). It SHALL infer nothing that the name does not state.

#### Scenario: A scene name
- **WHEN** the name `Bo_Sample-Copperfen_Nights-WEB-2019-GRP` is read
- **THEN** the artist is "Bo Sample", the album "Copperfen Nights", the source WEB, the year 2019, the group GRP, and the format is not stated

#### Scenario: A tracker name
- **WHEN** the name `Bo Sample - Copperfen Nights (2019) [FLAC 24-96]` is read
- **THEN** the artist is "Bo Sample", the album "Copperfen Nights", the year 2019, and the format FLAC at 24 bits and 96 kHz

#### Scenario: Two discs
- **WHEN** the name `The Saltmere Lights - Example Harbour (2CD) (2018) [MP3 320]` is read
- **THEN** the number of discs is 2 and the format MP3 at 320 kbit/s

#### Scenario: Various Artists
- **WHEN** the name `VA-Sample_Harbour_Vol_3-2CD-2020-GRP` is read
- **THEN** the release is a compilation of Various Artists whose album is "Sample Harbour Vol 3"

#### Scenario: A discography
- **WHEN** the name `Bo Sample - Discography 2010-2020 [FLAC]` is read
- **THEN** it is marked as a discography, and no album title is read from it

#### Scenario: A bitrate alone
- **WHEN** the name `Bo Sample - Copperfen Nights (2019) [320]` is read
- **THEN** the format is MP3 at 320 kbit/s

### Requirement: Reading a music name is bounded and fuzzed
The music reader SHALL read at most 512 bytes of valid UTF-8, SHALL treat the name as text and never as a path, and SHALL have a fuzz target with seeds of every form it reads.

#### Scenario: Too long
- **WHEN** a name of 600 bytes is read
- **THEN** it is refused as too long, and nothing of it is matched

#### Scenario: Not UTF-8
- **WHEN** a name holds bytes that are not valid UTF-8
- **THEN** it is refused, and nothing of it is matched
