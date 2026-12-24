# media-probe Specification (delta)

## ADDED Requirements

### Requirement: The values of an audio file's tags are kept
For an audio file, the probe's map SHALL keep, beside whether they are present, the values of: the track number and its total, the disc number and its total, the title, the artist, the album artist, the album, the date and the original date, the ISRC, and the MusicBrainz ids of the release, the release group, the recording, the release track and the artists, read under the names that each tag format uses. Each value SHALL be at most 1,000 bytes of valid UTF-8, an id SHALL be kept only when it is a UUID, and a number only when it is a whole number from 1 to 999. A value that breaks a bound SHALL be left out, and the rest kept. The probe SHALL also keep, for each audio stream, its codec, channels, sample rate, bit depth, bitrate and duration.

#### Scenario: The numbers of a track
- **WHEN** an MP3 file whose TRCK is "4/9" and TPOS is "1/2" is probed
- **THEN** the map keeps the track number 4 of 9 and the disc number 1 of 2

#### Scenario: MusicBrainz ids in Vorbis comments
- **WHEN** a FLAC file whose comments hold `MUSICBRAINZ_ALBUMID`, `MUSICBRAINZ_RELEASEGROUPID` and `MUSICBRAINZ_TRACKID` is probed
- **THEN** the map keeps them as the release id, the release group id and the recording id

#### Scenario: A value that breaks a bound
- **WHEN** a file's album tag is 5,000 bytes and its track number is "abc"
- **THEN** neither value is kept, and the file's other values are

#### Scenario: An id that is not a UUID
- **WHEN** a file's release id is "not-an-id"
- **THEN** it is not kept
