# conversion-execution Specification (delta)

## ADDED Requirements

### Requirement: An album being imported is converted as one unit, never in the daemon's process
The conversion layer SHALL convert the songs that an import files for one album as one job of the kind `convert.audio` on the queue `remote`, claimed whole by one worker: this server's own worker, or a worker that registered the download's volume and claims the kind. `axisd` SHALL NOT encode in its own process, and SHALL have no path by which it converts a unit itself. A worker SHALL claim the kind only when its ffmpeg lists `libmp3lame`, and SHALL be given the kind only when its claim names it. The worker protocol SHALL stay at version 4. This server's own worker SHALL NOT take the kind while it is off by `convert.on_this_server` or under `convert.checks_where` `worker_only`.

#### Scenario: This server's own worker
- **WHEN** only this server's own worker is connected, it is on, and an import's album is to be converted
- **THEN** this server's own worker claims the unit and converts every song of it in one claim

#### Scenario: A worker of an older release
- **WHEN** a worker whose claim does not name `convert.audio` claims work while a unit waits
- **THEN** it is not given the unit, and the work of the kinds it claims goes on as before

#### Scenario: Only workers of a person
- **WHEN** `convert.checks_where` is `worker_only` and no worker of a person claims the kind and registered the download's volume
- **THEN** this server's own worker does not take the unit, and the import files the album as it came with the reason

### Requirement: A unit's waits and times are bounded
A queued unit SHALL be given up, and its album filed as it came, only after 30 minutes in which it waited with no able worker connected, counted from the first look of the import that found it queued with no able worker since it last became queued, never from its first queueing. Each song SHALL have an encode limit of 120 seconds plus twice its length, and, when the worker measures, a measurement limit of 60 seconds plus its length; ffmpeg past its limit SHALL be stopped and the attempt SHALL fail. Each attempt SHALL have a deadline of the sum of its songs' limits and 5 minutes from its claim, past which the import SHALL end the attempt as a lost lease ends one. A unit that lacks room for its outputs SHALL wait at most 24 hours from the first look that found too little, and then its album SHALL be filed as it came, with the reason.

#### Scenario: Unclaimed after a worker went
- **WHEN** a unit encoded for an hour on a person's worker that then stopped, its job went back to the queue, and the import's next look finds no able worker
- **THEN** the unit is not given up at that look, and is given up only at a look at least 30 minutes after it, if no able worker connected in between

#### Scenario: An able worker in between
- **WHEN** a unit waits queued, no able worker is connected for 20 minutes, then one connects for a look and goes again
- **THEN** the 30 minutes start again from the next look that finds no able worker

#### Scenario: A song past its limit
- **WHEN** ffmpeg runs longer than 120 seconds plus twice a song's length
- **THEN** the worker stops it, removes every output of the attempt, and the attempt fails with "Song 4 took longer than its limit"

#### Scenario: An attempt past its deadline
- **WHEN** a worker still holds an attempt, renewing its lease, past the attempt's deadline
- **THEN** the import's look ends the attempt, its outputs are removed, and the next attempt, if any is left, converts every song again

#### Scenario: Waiting for room
- **WHEN** the download's disk lacks room for a unit's outputs for 24 hours
- **THEN** the album is filed as it came, its page says how much room was needed and how much was free, and no job was queued for it

### Requirement: An audio plan has one of two forms
The daemon SHALL make each song's arguments in one of the two forms of `design.md` section 14: for a FLAC, the input `-protocol_whitelist fd -format_whitelist flac -f flac -fd 3 -i fd:` with no trim; for an M4A, `-ignore_editlist 1 -flags2 +skip_manual` and the input `-protocol_whitelist fd -format_whitelist mov -f mov -fd 3 -i fd:` with the trim from P to P + N; in both, the video plan's head, MP3 V0 by `libmp3lame` at `-q:a 0`, a rate of 44100 or 48000 only when the source's is higher, the front cover copied, the tags carried with a fixed drop list and rename table, ID3v2.3 without ID3v1, and the output `-f mp3 -protocol_whitelist fd -fd 4 fd:`. It SHALL check them against the audio grammar, which is apart from the video grammar. The worker SHALL check them against the same grammar before it runs ffmpeg, and SHALL fail the job without running it when they do not pass. An argument SHALL be at most 512 bytes; only a renamed tag and Axis's own fields SHALL be passed by argument, each value UTF-8 without control characters; a song with a value that does not fit SHALL make the import file the album as it came, with the reason.

#### Scenario: A vector out of form
- **WHEN** a description's arguments for a song hold a second `-i`, a path, a muxer other than `mp3`, an input without the protocol and format whitelists, or a format in `-f` other than the one in `-format_whitelist`
- **THEN** the worker fails the job without running ffmpeg, and no output is made

#### Scenario: A hostile tag value
- **WHEN** a source's tag to be renamed holds a control character, or would make an argument longer than 512 bytes
- **THEN** no plan is made, and the import files the album as it came with the reason

#### Scenario: A lyric with line breaks
- **WHEN** a FLAC song's LYRICS comment holds line breaks and is not renamed
- **THEN** it is carried by `-map_metadata 0` from the file, no argument holds it, and the plan is made

#### Scenario: A file that is not its format
- **WHEN** a song probed as FLAC is a playlist or an M4A that the forced format `flac` cannot open
- **THEN** ffmpeg ends without opening anything else, the attempt fails, and no song of the album is filed converted

#### Scenario: A rate kept
- **WHEN** a FLAC song is at 44.1 kHz
- **THEN** its plan has no `-ar`, and its result is at 44.1 kHz

#### Scenario: A rate lowered
- **WHEN** a FLAC song of 480001 samples is at 96 kHz
- **THEN** its plan has `-ar 48000`, and its result decodes to 240001 samples, its count rounded half up

### Requirement: A song's gapless facts are read, bounded and never trusted alone
Before a song's plan, the daemon SHALL read its first sample of music, P, and its number of samples of music, N, through ffprobe under the probe profile with the plan's input form, never by a parser of its own. For FLAC they SHALL come from the stream's length at the time base of its rate, with P 0. For ALAC they SHALL be P 0 and the stream's length, and an ALAC with an edit list or `iTunSMPB` SHALL be filed as it came. For AAC-LC they SHALL come from the edit list, told by a difference between ffprobe's run with it and its run with `-ignore_editlist 1`, and from `iTunSMPB` read strictly; when both are present they SHALL agree, and P SHALL be from 1024 to 4096. For every format, the matched MusicBrainz track's length SHALL be known, and N divided by the rate SHALL be within the album decision's grace of it. After the encode, the source's count of samples decoded raw, T, SHALL equal N for FLAC and ALAC; for AAC-LC, P + N SHALL be at most T, T - P - N SHALL be below 2048, and each part that the trim drops SHALL be at least 15 dB below as many kept samples next to it, or below -60 dBFS. A song that fails any of these SHALL make the import file the album as it came, with the reason, and its source SHALL be filed with it.

#### Scenario: An AAC with both records
- **WHEN** an AAC song's edit list and its `iTunSMPB` both give 1024 samples of priming and 145530 samples of music
- **THEN** its plan trims from sample 1024 to sample 146554

#### Scenario: An AAC with iTunSMPB only, before its cover
- **WHEN** an AAC song has no edit list, its `iTunSMPB` comes before its cover and says 1024 and 145530, and the stream holds 147456 samples
- **THEN** its plan trims from sample 1024 to sample 146554, and its result decodes to 145530 samples with ffmpeg 7.1.6 and with 9.0.3

#### Scenario: An AAC whose records disagree
- **WHEN** an AAC song's edit list says 145530 samples of music and its `iTunSMPB` says 144000
- **THEN** no song of the album is converted, and the album is filed as it came

#### Scenario: An iTunSMPB shorter than the song
- **WHEN** an AAC song with no edit list holds 147456 samples, its `iTunSMPB` says 1024 and 72765, and its matched track is 3.3 seconds long
- **THEN** the check of its records fails after the encode, since 73667 samples would be dropped, the album is filed as it came with the M4A files, and its page says that the song says its music ends long before its file does

#### Scenario: A record that halves a long song
- **WHEN** a song's records give 120 seconds of music and its matched track is 240 seconds long
- **THEN** no plan is made, nothing is encoded, and the album is filed as it came

#### Scenario: A track with no length
- **WHEN** the MusicBrainz track matched to a song has no length
- **THEN** no plan is made, and the album is filed as it came, with the reason

#### Scenario: A priming out of bounds
- **WHEN** an AAC song's records agree on a priming of 0 samples
- **THEN** the album is filed as it came

#### Scenario: A plain ALAC
- **WHEN** an ALAC song in M4A has no edit list and no `iTunSMPB`, and its stream's length is 145530 samples
- **THEN** its plan trims from sample 0 to sample 145530, and its result decodes to 145530 samples

#### Scenario: An ALAC with an edit list
- **WHEN** ffprobe's run with an ALAC song's edit list applied differs from its run with `-ignore_editlist 1`
- **THEN** the album is filed as it came

#### Scenario: A FLAC without a stated length
- **WHEN** a FLAC song's STREAMINFO states no total of samples
- **THEN** the album is filed as it came, with the reason

#### Scenario: A FLAC that decodes short
- **WHEN** a FLAC song's STREAMINFO states 145530 samples and the file decodes to 100000
- **THEN** the check of its records fails, and the album is filed as it came

### Requirement: The checks of an audio result compare it with its source
Before any song of a unit is filed, the daemon SHALL decide, for each song, the checks of `design.md` section 14, `AXIS_AUDIO_CHECKS_VERSION` 1, each against the source as decoded or against the album's decision and rows, never against a number that only the plan holds: the output is the file asked for, with the reported size and SHA-256, read whole; the source is unchanged; the streams are one MP3 audio stream at the planned rate with the source's channels and at most the planned picture; the file has an ID3v2.3 tag and no ID3v1 tag; it decodes whole without error; it decodes to N', its source's samples of music at its rate rounded half up, or to the count that ffmpeg's MP3 muxer gives when N' mod 1152 is from 1 to 46 (N' - (N' mod 1152) + 47); its tags are the source's tags, less the drop list, renamed by the table, with Axis's fields from the album's rows, and its track and disc numbers those of the album's decision; its picture has the source's SHA-256 and is of the type front cover; for each channel of the source at or above -90 dBFS, both low-passed at 12 kHz, the difference at lag 0 is smaller than at a lag of one sample either way, is at most -10 dB of the source's energy, and the levels differ by at most 0.5 dB, while a quieter channel's result stays below -80 dBFS; for two channels whose source's side is at most 30 dB below its mid, the side's difference is at most -3 dB of the source's side; the source's records are bounded as the gapless requirement says; it holds a gapless frame; the unit has one result for each of its songs; and the import still waits for this unit under the settings of its plan. The measurements MAY be made by the worker in the same job when `convert.checks_where` says so, bound to the source and the output by their identities and SHA-256; every check SHALL nevertheless be decided by the daemon, and a measurement that could not be made SHALL fail its check. The unit SHALL pass only when every song passes every check.

#### Scenario: No gapless frame
- **WHEN** a result has no LAME frame, so it decodes to 1105 samples and the padding more than its source holds of music
- **THEN** the length's check fails, the unit fails, and no song of it is filed

#### Scenario: A length that ends within 46 samples of a frame
- **WHEN** a FLAC song of 145153 samples at 44.1 kHz is converted, and its result decodes to 145199 samples
- **THEN** the length's check passes, as it does for a result of 145153 samples

#### Scenario: A song shifted by one sample
- **WHEN** a result decodes to the right count of samples but starts 1 sample late
- **THEN** the alignment's check fails, and no song of the unit is filed

#### Scenario: Dual mono
- **WHEN** a stereo song whose side is 15 dB below its mid comes back with both channels the same mix
- **THEN** the stereo check fails, and no song of the unit is filed

#### Scenario: Swapped channels of a near-mono song
- **WHEN** a stereo song whose side is 25 dB below its mid comes back with its channels swapped
- **THEN** the stereo check fails

#### Scenario: A gain change
- **WHEN** a result is the right song 1.5 dB quieter
- **THEN** the level's check fails, and no song of the unit is filed

#### Scenario: A silent channel
- **WHEN** a stereo song's right channel is silent, and its result's right channel is silent too
- **THEN** the checks of the sound pass for that channel by its level alone

#### Scenario: A trim that drops music
- **WHEN** an AAC song's records agree on a priming 1024 samples larger than its true one
- **THEN** the check of its records fails, since the dropped start is not 15 dB below the kept samples, and the album is filed as it came

#### Scenario: A track number off
- **WHEN** a result's TRCK says 4 for the album's third track
- **THEN** the tags' check fails, whatever the plan's arguments said

#### Scenario: A cover of the wrong type
- **WHEN** a result's picture is of the type "Other"
- **THEN** the cover's check fails

#### Scenario: A measurement not bound
- **WHEN** a worker's measurements name a SHA-256 other than the output's
- **THEN** the checks they would have passed fail

#### Scenario: A song not reported
- **WHEN** a worker's report of a unit of 12 songs gives 11 results
- **THEN** the album's check fails, and no song of the unit is filed

### Requirement: A unit's description and result are bounded
A unit SHALL have at most 200 songs; a song at most 160 arguments and 4096 bytes of arguments; the description as written at most 960 KiB, measured by the daemon before it queues the job; and the result at most 1 KiB for each song. A unit over a bound SHALL NOT be queued, and its album SHALL be filed as it came, with the reason. The header comment of the worker protocol SHALL say that a worker names its kinds in its claim.

#### Scenario: A description over its bound
- **WHEN** a unit's description as written would be larger than 960 KiB
- **THEN** no job is queued, and the album is filed as it came, with "The album has too many songs, or names too long, to convert in one job"

### Requirement: A unit's work writes only in the work area, under the daemon's names
A worker SHALL write each song's output only in the work area of the download's volume, under the name `audio-<unit>-<attempt>-<k>.tmp` that the daemon chose, never over an existing file, within a size limit of 320 kbit/s over the song's bounded length, the picture's bytes and 64 KiB, in place of the source's size. When its lease ends, or its job fails, it SHALL stop ffmpeg and remove every output of the job. The outputs of an attempt that ended SHALL be removed by the daemon or by the tidy job after its grace, and SHALL count as the open import's until then.

#### Scenario: The lease lost
- **WHEN** a worker's lease of a unit ends while it encodes its sixth song
- **THEN** it stops ffmpeg and removes all six outputs of that attempt

#### Scenario: A name that exists
- **WHEN** an output name the worker was given exists already
- **THEN** the worker fails the job without writing over it

#### Scenario: Larger than an MP3 can be
- **WHEN** a song's output reaches its size limit
- **THEN** ffmpeg is stopped, the attempt fails with "larger than an MP3 of its length can be", and its outputs are removed

### Requirement: Each step of a unit is recorded before it is taken, and recovered from its own record
The import SHALL record each step of a unit before it takes it (the unit and its songs, the plans, the job and the output names, the report, the checks, the start of placing, each placing), so that a crash of `axisd` or of a worker at any step leaves a state that the next run continues or ends without a half-converted album. A unit that ends without passing SHALL have its outputs removed and SHALL make the import file the album as it came in the same run. A song of a unit that passed SHALL be placed as a verified copy from its checked output, opened by its recorded name and inode in the work area, whether the library is on the download's disk or another, and its placing row SHALL record the song's unit. The import's recovery SHALL settle such a row from its output in the work area, and SHALL NOT move or write anything into the download for it. Every output SHALL be checked again before the first song is placed, and each again as it is copied. Once a unit's first song is published, the import SHALL NOT file a song of the album as it came: a placing that cannot go on SHALL block the import as a half-placed import is blocked, and its retry SHALL convert again what the album still lacks.

#### Scenario: A crash after the job was queued
- **WHEN** `axisd` stops after a unit's job was queued and before the worker reported
- **THEN** on its start the unit is still queued, the worker's report is taken when it comes, and the import goes on from there

#### Scenario: A crash during the check
- **WHEN** `axisd` stops while it checks a unit's results
- **THEN** the check runs again from the start, and no song is filed until it passes

#### Scenario: A crash between two songs' placing
- **WHEN** `axisd` stops after 5 of a unit's 12 checked songs were published and while the sixth's copy was under its temporary name, with the download's FLAC files still there
- **THEN** the next run removes the sixth's temporary copy, copies it again from its checked output, publishes the other 7, and files none of the album's songs as they came

#### Scenario: A crash between two songs' placing, the download's file gone
- **WHEN** `axisd` stops while the sixth song's verified copy was under its temporary name, and the sixth FLAC file was then removed from the download
- **THEN** the next run publishes the sixth copy from its record, puts nothing into the download, and publishes the other 6

#### Scenario: A copy not yet verified, the output still there
- **WHEN** `axisd` stops while the sixth song's copy was being written, and the sixth FLAC file was then removed from the download
- **THEN** the next run removes the partial copy and copies the song again from its output, since the output still holds it

#### Scenario: One disk or two
- **WHEN** one unit's album is filed into a library on the download's disk, and another's into a library on another disk
- **THEN** both are placed as verified copies of their outputs, and both outputs are removed once every song of their unit is published

#### Scenario: An output changed after its check
- **WHEN** a checked output in the work area has another size or inode when the placing starts
- **THEN** no song of the unit is published, the unit fails, and the album is filed as it came

#### Scenario: An output changed during the placing
- **WHEN** the sixth output of a unit of 12 has another size or inode after 5 songs were published
- **THEN** it is not published, no song of the album is filed as it came, the import is blocked with the reason, and its retry converts the 7 songs the album still lacks
