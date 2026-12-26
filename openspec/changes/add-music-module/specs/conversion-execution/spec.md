# conversion-execution Specification (delta)

## ADDED Requirements

### Requirement: An album being imported is converted as one unit, never in the daemon's process
The conversion layer SHALL convert the songs that an import files for one album as one job of the kind `convert.audio` on the queue `remote`, claimed whole by one worker: this server's own worker, or a worker that registered the download's volume and lists the kind. `axisd` SHALL NOT encode in its own process, and SHALL have no path by which it converts a unit itself. A worker SHALL list the kind only when its ffmpeg lists `libmp3lame`, and SHALL be given the kind only when it lists it. The worker protocol SHALL stay at version 4. This server's own worker SHALL NOT take the kind while it is off by `convert.on_this_server` or under `convert.checks_where` `worker_only`.

#### Scenario: This server's own worker
- **WHEN** only this server's own worker is connected, it is on, and an import's album is to be converted
- **THEN** this server's own worker claims the unit and converts every song of it in one claim

#### Scenario: A worker of an older release
- **WHEN** a worker that does not list `convert.audio` claims work while a unit waits
- **THEN** it is not given the unit, and the work of the kinds it lists goes on as before

#### Scenario: Only workers of a person
- **WHEN** `convert.checks_where` is `worker_only` and no worker of a person lists the kind and registered the download's volume
- **THEN** this server's own worker does not take the unit, and the import files the album as it came with the reason

### Requirement: An audio plan has one form
The daemon SHALL make each song's arguments in the one form of `design.md` section 14 (MP3 V0 by `libmp3lame` at `-q:a 0`, an explicit trim and `-ignore_editlist 1` for an M4A, a rate of 44100 or 48000 only when the source's is higher, the front cover copied, the tags carried with a fixed drop list and rename table, ID3v2.3 without ID3v1, the source as descriptor 3 and the output as descriptor 4), and SHALL check them against the audio grammar, which is apart from the video grammar. The worker SHALL check them against the same grammar before it runs ffmpeg, and SHALL fail the job without running it when they do not pass. A tag value that the plan would write SHALL be at most 1000 bytes of UTF-8 without control characters; a source whose tags need another SHALL be filed as it came.

#### Scenario: A vector out of form
- **WHEN** a description's arguments for a song hold a second `-i`, a path, or a muxer other than `mp3`
- **THEN** the worker fails the job without running ffmpeg, and no output is made

#### Scenario: A hostile tag value
- **WHEN** a source's tag to be renamed holds a control character
- **THEN** no plan is made, and the import files the album as it came with the reason

#### Scenario: A rate kept
- **WHEN** a FLAC song is at 44.1 kHz
- **THEN** its plan has no `-ar`, and its result is at 44.1 kHz

#### Scenario: A rate lowered
- **WHEN** a FLAC song is at 96 kHz
- **THEN** its plan has `-ar 48000`, and its result decodes to half the source's samples

### Requirement: A song's gapless facts are read and cross-checked before its plan
Before a song's plan, the daemon SHALL read its first sample of music and its number of samples of music through ffprobe under the probe profile, never by a parser of its own. For FLAC they SHALL come from the stream's length at the time base of its rate. For an M4A they SHALL come from the edit list as ffprobe applies it and from `iTunSMPB`; when both are present they SHALL agree, and a song for which they disagree, for which neither is present, or whose time base is not its rate SHALL make the import file the album as it came, with the reason.

#### Scenario: An AAC with both records
- **WHEN** an AAC song's first packet skips 1024 samples, its length is 145530 samples, and its `iTunSMPB` says 1024 and 145530
- **THEN** its plan trims from sample 1024 to sample 146554

#### Scenario: An AAC whose records disagree
- **WHEN** an AAC song's edit list says 145530 samples of music and its `iTunSMPB` says 144000
- **THEN** no song of the album is converted, and the album is filed as it came

#### Scenario: A FLAC without a stated length
- **WHEN** a FLAC song's STREAMINFO states no total of samples
- **THEN** the album is filed as it came, with the reason

### Requirement: The checks of an audio result
Before any song of a unit is filed, the daemon SHALL decide, for each song, the checks of `design.md` section 14, `AXIS_AUDIO_CHECKS_VERSION` 1: the output is the file asked for, with the reported size and SHA-256, read whole; the source is unchanged; the streams are one MP3 audio stream at the planned rate and channels and at most the planned picture; the file has an ID3v2.3 tag and no ID3v1 tag; it decodes whole without error; it decodes to the planned number of samples; its tags are those expected; its picture has the source's SHA-256 and is of the type front cover; the difference between it and its source is at least 12 dB below the source's level; it holds a gapless frame; the unit has one result for each of its songs; and the import still waits for this unit. The decode, the count of samples and the difference MAY be measured by the worker in the same job when `convert.checks_where` says so, bound to the file by its SHA-256; every check SHALL nevertheless be decided by the daemon, and a measurement that could not be made SHALL fail its check. The unit SHALL pass only when every song passes every check.

#### Scenario: No gapless frame
- **WHEN** a result has no LAME frame, so it decodes to more samples than its source holds of music
- **THEN** the length's check fails, the unit fails, and no song of it is filed

#### Scenario: A shifted song
- **WHEN** a result decodes to the right count of samples but starts 2 samples late
- **THEN** the check of the difference fails, and no song of the unit is filed

#### Scenario: A cover of the wrong type
- **WHEN** a result's picture is of the type "Other"
- **THEN** the cover's check fails

#### Scenario: A measurement not bound
- **WHEN** a worker's measurements name a SHA-256 other than the output's
- **THEN** the checks they would have passed fail

#### Scenario: A song not reported
- **WHEN** a worker's report of a unit of 12 songs gives 11 results
- **THEN** the album's check fails, and no song of the unit is filed

### Requirement: A unit's work writes only in the work area, under the daemon's names
A worker SHALL write each song's output only in the work area of the download's volume, under the name `audio-<unit>-<attempt>-<k>.tmp` that the daemon chose, never over an existing file, within a size limit of 320 kbit/s over the song's length, the picture's bytes and 64 KiB, in place of the source's size. When its lease ends, or its job fails, it SHALL stop ffmpeg and remove every output of the job. The outputs of an attempt that ended SHALL be removed by the daemon or by the tidy job after its grace, and SHALL count as the open import's until then.

#### Scenario: The lease lost
- **WHEN** a worker's lease of a unit ends while it encodes its sixth song
- **THEN** it stops ffmpeg and removes all six outputs of that attempt

#### Scenario: A name that exists
- **WHEN** an output name the worker was given exists already
- **THEN** the worker fails the job without writing over it

#### Scenario: Larger than an MP3 can be
- **WHEN** a song's output reaches its size limit
- **THEN** ffmpeg is stopped, the attempt fails with "larger than an MP3 of its length can be", and its outputs are removed

### Requirement: Each step of a unit is recorded before it is taken
The import SHALL record each step of a unit before it takes it (the unit and its songs, the plans, the job and the output names, the report, the checks, each placing), so that a crash of `axisd` or of a worker at any step leaves a state that the next run continues or ends without a half-converted album. A unit that ends without passing SHALL have its outputs removed and SHALL make the import file the album as it came in the same run. A song of a unit that passed SHALL be placed from its checked output, opened by its recorded name and inode in the work area. Every output SHALL be checked again before the first song is placed, and each again just before it is published. Once a unit's first song is published, the import SHALL NOT file a song of the album as it came: a placing that cannot go on SHALL block the import as a half-placed import is blocked, and its retry SHALL convert again what the album still lacks.

#### Scenario: A crash after the job was queued
- **WHEN** `axisd` stops after a unit's job was queued and before the worker reported
- **THEN** on its start the unit is still queued, the worker's report is taken when it comes, and the import goes on from there

#### Scenario: A crash during the check
- **WHEN** `axisd` stops while it checks a unit's results
- **THEN** the check runs again from the start, and no song is filed until it passes

#### Scenario: A crash between two songs' placing
- **WHEN** `axisd` stops after 5 of a unit's 12 checked songs were published
- **THEN** the next run settles the sixth from its recorded names and inodes, publishes the other 7, and files none of the album's songs as they came

#### Scenario: An output changed after its check
- **WHEN** a checked output in the work area has another size or inode when the placing starts
- **THEN** no song of the unit is published, the unit fails, and the album is filed as it came

#### Scenario: An output changed during the placing
- **WHEN** the sixth output of a unit of 12 has another size or inode after 5 songs were published
- **THEN** it is not published, no song of the album is filed as it came, the import is blocked with the reason, and its retry converts the 7 songs the album still lacks
