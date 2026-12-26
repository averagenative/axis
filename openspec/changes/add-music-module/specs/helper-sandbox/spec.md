# helper-sandbox Specification (delta)

## ADDED Requirements

### Requirement: The music tag writer runs in the daemon, bounded, and no program
Axis SHALL write the tags of a song with its own reader and writer of MP3 and FLAC files, in the daemon and never on a worker, and SHALL run no helper program for them. They SHALL read the download's file and write the song's temporary file only through the two descriptors the import opened, opening no file by its name. They SHALL read at most 16 MiB of a file's tags, refusing a larger tag from its header before reading it, at most 4,096 frames, blocks or comments, and the audio in pieces of 1 MiB, without recursion, and each value they write SHALL be cleaned and bounded first. A file they refuse SHALL be filed as it came, with the reason on the album's page.

#### Scenario: A hostile file
- **WHEN** a song's file declares an ID3v2 tag of 100 MiB, or a FLAC metadata block that runs past the end of the file
- **THEN** the writer refuses it from the headers that declare it, before reading what they declare, nothing it wrote gets a name, and the song is filed as it came, with the reason on the album's page

#### Scenario: Hostile words
- **WHEN** a track's title from MusicBrainz is "-i /etc/passwd", holds a control character or a newline, is not valid UTF-8, or is longer than 1,000 bytes
- **THEN** the written title is that text, without the control character or the newline, cut to 1,000 bytes at a character's boundary, or the file's own title when it is not valid UTF-8

#### Scenario: Under the sanitizers
- **WHEN** the fuzz target `fuzz-music-tag` feeds the reader, the writer and the proof with arbitrary files and values, built with AddressSanitizer and UndefinedBehaviorSanitizer
- **THEN** every file the writer makes reads back and passes the proof, and a finding ends a run with SIGABRT and fails the check naming the input
