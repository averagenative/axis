## ADDED Requirements

### Requirement: Audio after an ID3v2 tag is read as what it is
When a file starts with a valid ID3v2 tag and what follows the tag is unmistakably MPEG audio, FLAC or ADTS AAC, the probe SHALL name that demuxer to ffprobe, and only a demuxer on the format whitelist. The look SHALL read the file only through the descriptor that ffprobe is given, make at most ten reads of at most 4 KiB, and allocate nothing for it, whatever the tag's size says. A file without such a tag, or with anything else after it, SHALL be probed as before. Audio files recorded as failed with exactly "ffprobe could not read the file: Invalid argument.", or recorded as read with no sound stream, SHALL be probed once more.

#### Scenario: Tag larger than the window
- **WHEN** an MP3 starts with an ID3v2.3 tag of 1.25 MiB
- **THEN** it is recorded as MP3 with one sound stream and its length

#### Scenario: Tag that ends just before the end of the window
- **WHEN** an MP3's tag ends 1,454 bytes before the end of the first megabyte, and its first frame holds what ffmpeg takes for raw H.263
- **THEN** it is recorded as MP3 with its length, where ffprobe left to guess refuses it with "Invalid argument"

#### Scenario: Ordinary MP3 taken for raw video
- **WHEN** an MP3 at 192 kbit/s made by ffmpeg has a tag that ends 934 bytes before the end of the first megabyte
- **THEN** it is recorded as MP3 with one sound stream, where ffprobe left to guess reads it as raw VVC video with no sound

#### Scenario: FLAC behind a tag
- **WHEN** a FLAC file starts with an ID3v2 tag
- **THEN** it is recorded as FLAC

#### Scenario: Ordinary files are recorded the same
- **WHEN** an ordinary tagged MP3, FLAC or AAC file is probed with the demuxer named and with it guessed
- **THEN** both records are the same, field by field, but for when they were made

#### Scenario: Hostile tag
- **WHEN** a file's tag says it is 256 MiB, larger than the file, or is followed by thousands of empty tags
- **THEN** the look makes at most ten small reads and the file is probed as before

#### Scenario: A video file
- **WHEN** a Matroska file is probed
- **THEN** the command is the same as before, without a named demuxer

#### Scenario: Earlier failures probed again
- **WHEN** Axis is upgraded with an audio file recorded as failed with "Invalid argument", and another recorded as raw VVC with no sound
- **THEN** both are probed again once, and a video with the same failure or with no sound, or an audio file with another failure, is not
