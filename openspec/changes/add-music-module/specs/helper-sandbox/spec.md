# helper-sandbox Specification (delta)

## ADDED Requirements

### Requirement: The music tag writer runs ffmpeg under the probe profile
Axis SHALL write the tags of a song with ffmpeg, and read the written file with ffprobe and ffmpeg, only through the helpers' sandbox under the probe profile, in the daemon and never on a worker. ffmpeg SHALL be given the download's file as descriptor 3, opened read only, and the temporary file it writes as descriptor 4, which the import made in the album's folder; it SHALL open no file by its name, and SHALL read only through the `fd` protocol and the format whitelist of the audio containers (MP3, FLAC, Ogg and MP4). Its limits SHALL be 120 seconds, 60 seconds of CPU, 1 GiB of memory, and a written file at most 8 MiB larger than its input. Each tag SHALL be one argument `key=value` after `-metadata`, its key from a fixed table and its value cleaned and bounded, and the command SHALL never pass through a shell.

#### Scenario: What the writer may do
- **WHEN** the writer's program, under the sandbox, reads descriptor 3, writes descriptor 4, opens a file of the library by name, writes a file by name, makes a socket, and writes past its size limit
- **THEN** reading descriptor 3 and writing descriptor 4 within the limit are allowed, and the rest are refused or end the run

#### Scenario: A hostile file
- **WHEN** ffmpeg is given a file that keeps it busy past its time limit
- **THEN** it is ended at its limit, nothing written by it gets a name, and the song is filed as it came, with the reason on the album's page

#### Scenario: Hostile words
- **WHEN** a track's title from MusicBrainz is "-i /etc/passwd", holds a control character, is not valid UTF-8, or is longer than 1,000 bytes
- **THEN** the command holds it as the value of its one `title=` argument, without the control character, cut to 1,000 bytes at a character's boundary, or not at all when it is not valid UTF-8

#### Scenario: Under the sanitizers
- **WHEN** the fuzz target `fuzz-music-tag` feeds Axis's reading of ffprobe's answers and its builder of the command with arbitrary input, built with AddressSanitizer and UndefinedBehaviorSanitizer
- **THEN** a finding ends a run with SIGABRT and fails the check naming the input
