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

#### Scenario: A worker without libmp3lame
- **WHEN** a person's worker whose `ffmpeg -encoders` does not list `libmp3lame` registered the download's volume, and is the only worker connected
- **THEN** its claims do not name `convert.audio`, it is never given the unit, and the import files the album as it came with "No worker can convert to MP3"

#### Scenario: Only workers of a person
- **WHEN** `convert.checks_where` is `worker_only` and no worker of a person claims the kind and registered the download's volume
- **THEN** this server's own worker does not take the unit, and the import files the album as it came with the reason

### Requirement: A unit's waits and times are bounded
A queued unit SHALL be given up, and its album filed as it came, only after 30 minutes in which it waited with no able worker connected, counted from the first look of the import that found it queued with no able worker since it last became queued, never from its first queueing. Each song SHALL have an encode limit of 120 seconds plus twice its length, and, when the worker measures, a limit of 60 seconds plus its length for each of its three measurements; ffmpeg past its limit SHALL be stopped and the attempt SHALL fail. Each attempt SHALL have a deadline of the sum of its songs' limits and 5 minutes from its claim, past which the import SHALL cancel the attempt's job, so that a worker still running is told to stop and removes what it wrote, and SHALL fail the unit and file its album as it came. A worker's report SHALL change a unit only while the unit is queued for that attempt and that job. A unit that lacks room for its outputs SHALL wait at most 24 hours from the first look that found too little, and then its album SHALL be filed as it came, with the reason.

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
- **THEN** the import's look cancels the job, the worker stops ffmpeg and removes every output of the attempt, the unit fails, and the album is filed as it came with "The conversion did not finish in time"

#### Scenario: A report after the deadline
- **WHEN** a worker reports a unit's results after the import ended the attempt at its deadline
- **THEN** the report changes nothing, the outputs it names are removed, and the album stays filed as it came

#### Scenario: Waiting for room
- **WHEN** the download's disk lacks room for a unit's outputs for 24 hours
- **THEN** the album is filed as it came, its page says how much room was needed and how much was free, and no job was queued for it

### Requirement: An audio plan has one of two forms
The daemon SHALL make each song's arguments in one of the two forms of `design.md` section 14: for a FLAC, the input `-protocol_whitelist fd -format_whitelist flac -f flac -fd 3 -i fd:` with no trim; for an M4A, `-ignore_editlist 1 -flags2 +skip_manual` and the input `-protocol_whitelist fd -format_whitelist mov -f mov -fd 3 -i fd:` with the trim from P to P + N; in both, the video plan's head, MP3 V0 by `libmp3lame` at `-q:a 0`, the source's tags carried by `-map_metadata 0` less the fixed drop list of 49 names given as `-metadata NAME=`, at most one picture copied as the front cover, ID3v2.3 without ID3v1, and the output `-f mp3 -protocol_whitelist fd -fd 4 fd:`. The rate SHALL be kept for a source at 32000, 44100 or 48000 Hz, lowered to 44100 Hz for one at 88200 or 176400 Hz, and lowered to 48000 Hz for one at 96000 or 192000 Hz. A source at any other rate, of a depth other than 16 or 24 bits, of more than two channels, or with a video stream that is not an attached picture, SHALL NOT be planned, and the import SHALL file its album as it came, with the reason. No argument SHALL hold the value of a tag. The daemon SHALL check the arguments against the audio grammar, which is apart from the video grammar and compares the drop list with its fixed list; the worker SHALL check them against the same grammar before it runs ffmpeg, and SHALL fail the job without running it when they do not pass.

#### Scenario: A vector out of form
- **WHEN** a description's arguments for a song hold a second `-i`, a path, a muxer other than `mp3`, an input without the protocol and format whitelists, a format in `-f` other than the one in `-format_whitelist`, or a `-metadata` argument that is not on the drop list
- **THEN** the worker fails the job without running ffmpeg, and no output is made

#### Scenario: No tag value in an argument
- **WHEN** a FLAC song's comments hold line breaks, a value of 2000 bytes and a name with a space
- **THEN** the plan is made, it has from 134 to 148 arguments, and no argument holds a value of a tag

#### Scenario: A file that is not its format
- **WHEN** a song probed as FLAC is a playlist or an M4A that the forced format `flac` cannot open
- **THEN** ffmpeg ends without opening anything else, the attempt fails, and no song of the album is filed converted

#### Scenario: A rate kept
- **WHEN** a FLAC song is at 44.1 kHz
- **THEN** its plan has no `-ar`, and its result is at 44.1 kHz

#### Scenario: A rate lowered
- **WHEN** a FLAC song of 480001 samples is at 96 kHz
- **THEN** its plan has `-ar 48000`, and its result decodes to 240001 samples, its count rounded half up

#### Scenario: Another rate
- **WHEN** one song of an album is a FLAC at 22.05 kHz, or at 384 kHz
- **THEN** no plan is made for the album, and the album is filed as it came with a reason that names the song and its rate

#### Scenario: More than two channels
- **WHEN** one song of an album is a FLAC of six channels
- **THEN** no plan is made for the album, and the album is filed as it came with the reason

#### Scenario: A video stream that is not a picture
- **WHEN** an M4A song holds a video stream that is not an attached picture
- **THEN** no plan is made for the album, and the album is filed as it came with the reason

### Requirement: A song's gapless facts are read, bounded and never trusted alone
Before a song's plan, the daemon SHALL read its first sample of music, P, and its number of samples of music, N, through ffprobe under the probe profile with the plan's input form, never by a parser of its own. For FLAC they SHALL come from the stream's length at the time base of its rate, with P 0. For ALAC they SHALL be P 0 and the stream's length, and an ALAC with an edit list or `iTunSMPB` SHALL be filed as it came. For AAC-LC they SHALL come from the edit list, told by a difference between ffprobe's run with it and its run with `-ignore_editlist 1`, and from `iTunSMPB` read strictly; when both are present they SHALL agree, and P SHALL be from 1024 to 4096. A time base other than 1/rate SHALL make the song unplanned. For every format, the matched MusicBrainz track's length SHALL be known, and N divided by the rate SHALL be within the album decision's grace of it, whatever linked the song to the track; a song outside it SHALL make the import file the whole album as it came, with a reason that names the track, and no album SHALL be converted in part. After the encode, the source's count of samples decoded raw, T, SHALL equal N for FLAC and ALAC; for AAC-LC, P + N SHALL be at most T, and T - P - N SHALL be from 0 to 2047. No rule SHALL test the loudness of the samples that the trim drops. A song that fails any of these SHALL make the import file the album as it came, with the reason, and its source SHALL be filed with it.

#### Scenario: An AAC with both records
- **WHEN** an AAC song's edit list and its `iTunSMPB` both give 1024 samples of priming and 145530 samples of music
- **THEN** its plan trims from sample 1024 to sample 146554

#### Scenario: An AAC with iTunSMPB only, before its cover
- **WHEN** an AAC song has no edit list, its `iTunSMPB` comes before its cover and says 1024 and 145530, and the stream holds 147456 samples
- **THEN** its plan trims from sample 1024 to sample 146554, and its result decodes to 145530 samples with ffmpeg 7.1.6 and with 9.0.3

#### Scenario: True records from two encoders
- **WHEN** an AAC song made by ffmpeg's `aac` (priming 1024) and one made by `libfdk_aac` (priming 2048) are loud from their first sample to their last, and their true records state paddings of 0, 1, 902 and 1023 samples
- **THEN** the check of their records passes for every one of them

#### Scenario: An empty end
- **WHEN** an AAC song's priming and samples of music add up to exactly its decoded count, so that its padding is 0
- **THEN** the check of its records passes

#### Scenario: An AAC whose records disagree
- **WHEN** an AAC song's edit list says 145530 samples of music and its `iTunSMPB` says 144000
- **THEN** no song of the album is converted, and the album is filed as it came

#### Scenario: An iTunSMPB shorter than the song
- **WHEN** an AAC song with no edit list holds 147456 samples, its `iTunSMPB` says 1024 and 72765, and its matched track is 3.3 seconds long
- **THEN** the check of its records fails after the encode, since its padding would be 73667 samples, the album is filed as it came with the M4A files, and its page says that the song says its music ends long before its file does

#### Scenario: A trim that drops music
- **WHEN** an AAC song of priming 1024 and padding 902 has records that agree on a priming of 2048 and its true number of samples of music
- **THEN** its priming and samples of music add up to more than its decoded count, the check of its records fails, and the album is filed as it came

#### Scenario: A record that halves a long song
- **WHEN** a song's records give 120 seconds of music and its matched track is 240 seconds long
- **THEN** no plan is made, nothing is encoded, and the album is filed as it came

#### Scenario: A song linked although its length differs
- **WHEN** recognition linked a downloaded song of 3:12 to a track that MusicBrainz lists at 4:57, beyond the grace of 3 seconds, and the album's other songs are within it
- **THEN** no song of the album is converted, and the album is filed as it came with a reason that names song 4 and its track's length

#### Scenario: A track with no length
- **WHEN** the MusicBrainz track matched to a song has no length
- **THEN** no plan is made, and the album is filed as it came, with the reason

#### Scenario: A priming out of bounds
- **WHEN** an AAC song's records agree on a priming of 0 samples
- **THEN** the album is filed as it came

#### Scenario: A time base other than the rate
- **WHEN** ffprobe shows an M4A song's stream with a time base of 1/90000 at a rate of 44100 Hz
- **THEN** no plan is made, and the album is filed as it came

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

### Requirement: A source that does not decode cleanly is never converted
The daemon SHALL decode each source raw for its checks with `-xerror -err_detect crccheck` at `-v repeat+error`. A FLAC whose STREAMINFO states an MD5 other than zeros SHALL pass only when it decodes to the count of samples it states and its decoded samples, as integers of its depth, have that MD5; its exit status and its lines SHALL be recorded and SHALL NOT decide. Any other source SHALL fail when its decode ends with a status other than 0 or writes any line. A source that fails SHALL make the import file the album as it came, with a reason that names the song and what was wrong, and the source SHALL be filed with it. A line shown SHALL be ffmpeg's first line without its leading `[NAME @ 0x...] ` and without ` at PTS -9223372036854775808`, cut at 160 bytes.

#### Scenario: A decode error
- **WHEN** one frame of a FLAC song whose STREAMINFO MD5 is all zeros has a CRC error, so that ffmpeg writes `[flac @ 0x5617b97c20c0] CRC error at PTS -9223372036854775808` and goes on
- **THEN** the check fails, no song of the album is converted, and the album is filed as it came with "song 4 does not decode cleanly: CRC error"

#### Scenario: An MD5 that does not match
- **WHEN** a FLAC song decodes with no error and no line, and its samples' MD5 is not the MD5 of its STREAMINFO
- **THEN** the check fails, and the album is filed as it came

#### Scenario: A FLAC that states no MD5
- **WHEN** a FLAC song's STREAMINFO MD5 is all zeros and it decodes with no error and no line
- **THEN** the check passes

#### Scenario: A FLAC with a tag after its last frame
- **WHEN** a FLAC song whose STREAMINFO states an MD5 is followed by a 128-byte ID3v1 tag, so that ffmpeg exits with status 183 and writes 7 lines, and it decodes to its stated count with that MD5
- **THEN** the check passes, and the song is converted

#### Scenario: A FLAC with no MD5 and a tag after its last frame
- **WHEN** a FLAC song whose STREAMINFO MD5 is all zeros is followed by a 128-byte ID3v1 tag
- **THEN** the check fails, and the album is filed as it came

### Requirement: The checks of an audio result compare it with its source
Before any song of a unit is filed, the daemon SHALL decide, for each song, the checks of `design.md` section 14, `AXIS_AUDIO_CHECKS_VERSION` 1, each against the source as decoded or against the album's decision, never against a number that only the plan holds: the output is the file asked for, with the reported size and SHA-256, read whole; the source is unchanged; the streams are one MP3 audio stream at the planned rate with the source's channels and at most the planned picture; the file has an ID3v2.3 tag and no ID3v1 tag; it decodes whole with no error and no line; it decodes to N', its source's samples of music at its rate rounded half up, or to the count that ffmpeg's MP3 muxer gives when N' mod 1152 is from 1 to 46 (N' - (N' mod 1152) + 47); the source's records are bounded as the gapless requirement says; the source decodes cleanly; the unit has one result for each of its songs; and the import still waits for this unit under the settings of its plan. Its sound SHALL be compared, both sides low-passed at 12 kHz, over the whole song for each channel of the source at or above -90 dBFS over the whole song: the difference at lag 0 SHALL be smaller than at a lag of one sample either way, and at most -10 dB of the source's energy; the levels SHALL differ by at most 0.5 dB; and a quieter channel's result SHALL stay below -80 dBFS. For two channels whose source's side is at most 30 dB below its mid, the side's difference SHALL be at most -3 dB of the source's side. Within the song, the sound SHALL be judged by level alone, for gross faults only, in windows of 100 ms at the output's rate starting every 50 ms, with one more window over the last 100 ms: in each window whose source is at or above the channel's whole-song level less 20 dB, the result's level SHALL be above the source's less 10 dB; and in each window whose source, over the window widened by 50 ms on each side, is below -70 dBFS, the result SHALL be below -55 dBFS. The windows' numbers SHALL be values in the unit's description and the two thresholds values of the daemon; the result SHALL carry, for each channel, the counts of windows, the lowest difference of level of a sounding window and the highest level of a silent window, each with its first frame, and no pass or fail, so that a change of a threshold or of a window's number changes no field. The measurements MAY be made by the worker in the same job when `convert.checks_where` says so, bound to the source and the output by their identities and SHA-256; every check SHALL nevertheless be decided by the daemon, and a measurement that could not be made SHALL fail its check. The unit SHALL pass only when every song passes every check, and a check that fails SHALL NOT be tried again.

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

#### Scenario: A dropout of a quarter of a second
- **WHEN** a result of a 4-minute song of dense sound is right but for a quarter of a second of silence at 2:00.037
- **THEN** the check of the dropout fails, and no song of the unit is filed

#### Scenario: One channel muted
- **WHEN** a stereo result is right but its right channel is silent for one second at 2:00, where the source's right channel sounds
- **THEN** the check of the dropout fails

#### Scenario: Other sound for 15 seconds
- **WHEN** a result of a 4-minute song is right but for 15 seconds replaced by the song's own sound from 37 seconds later, at the same level
- **THEN** the whole-song check of the difference fails

#### Scenario: A silent last second
- **WHEN** a result of a 4-minute song has the right count, and its last second is silent
- **THEN** the check of the dropout fails at its last windows

#### Scenario: Noise in a silence
- **WHEN** a song has a silence of 2 seconds below -70 dBFS, and its result holds noise at -45 dBFS for a quarter of a second there
- **THEN** the check of the silent windows fails

#### Scenario: Sparse and percussive songs
- **WHEN** songs of dry clicks, castanets and sparse percussion with silence between their sounds, and a song gated to silence with fades, are converted correctly at 32, 44.1 and 48 kHz
- **THEN** every check of the sound passes for each

#### Scenario: A check that fails is not tried again
- **WHEN** a unit's check of its results fails for one song
- **THEN** no new attempt of the encode is queued, and the album is filed as it came in the same run

#### Scenario: A measurement not bound
- **WHEN** a worker's measurements name a SHA-256 other than the output's
- **THEN** the checks they would have passed fail

#### Scenario: A song not reported
- **WHEN** a worker's report of a unit of 12 songs gives 11 results
- **THEN** the album's check fails, and no song of the unit is filed

### Requirement: A unit's description and result are bounded
A unit SHALL have at most 200 songs; a song at most 160 arguments and 2048 bytes of arguments, each argument at most 512 bytes; the description as written at most 960 KiB, measured by the daemon before it queues the job; and the result at most 1 KiB for each song. The description SHALL carry the windows' five numbers once for the unit, each within a fixed range, and a worker SHALL refuse a job whose numbers are outside it. A unit over a bound SHALL NOT be queued, and its album SHALL be filed as it came, with the reason. The header comment of the worker protocol SHALL say that a worker names its kinds in its claim.

#### Scenario: Other window numbers
- **WHEN** a unit's description gives windows of 200 ms in place of 100 ms
- **THEN** the worker measures with them, its result has the same fields named with the numbers it used, and the daemon decides from them

#### Scenario: A description over its bound
- **WHEN** a unit's description as written would be larger than 960 KiB
- **THEN** no job is queued, and the album is filed as it came, with "The album has too many songs, or names too long, to convert in one job"

### Requirement: A unit's work writes only in the work area, under the daemon's names
A worker SHALL write each song's output only in the work area of the download's volume, under the name `audio-<unit>-<attempt>-<k>.tmp` that the daemon chose, never over an existing file, within a size limit of 320 kbit/s over the song's bounded length, the picture's bytes and 64 KiB, in place of the source's size. When its lease ends, or its job fails, it SHALL stop ffmpeg and remove every output of the job. The outputs of an attempt that ended SHALL be removed by the daemon or by the tidy job after its grace, and SHALL count as the open import's until then. When placing begins, the import SHALL rename each checked output to `audio-<unit>-<attempt>-<k>.mp3` in the work area, by its recorded inode and without replacing a name that exists.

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
The import SHALL record each step of a unit before it takes it (the unit and its songs, the plans, the job and the output names, the report, the checks, the start of placing with the outputs' names, each placing), so that a crash of `axisd` or of a worker at any step leaves a state that the next run continues or ends without a half-converted album. A unit that ends without passing SHALL have its outputs removed and SHALL make the import file the album as it came in the same run. The settings as they stand in the transaction that marks the unit `placing` SHALL decide it. A song of a unit that passed SHALL be placed from its checked output as a file that the import found in the work area, by the mode `move_copy` whatever the run's mode, and its placing row SHALL record the song's unit; before its placing row gets a step, the output SHALL be read whole, its SHA-256 and size SHALL be those of its check, and the placing SHALL read that same file, unchanged. The import's recovery SHALL settle such a row from its output in the work area, and SHALL NOT move or write anything into the download for it. The output SHALL be removed by the import's cleanup once the import is recorded; when the song's folders were not known to be on the disk, it SHALL be kept until a later flush of them succeeds or a person removes it, and the tidy job SHALL NOT remove a work name that a placing row holds as pending, or as kept for that reason, in any state of its import. An output kept for any other reason, and every output of a dismissed import, SHALL be removed in the end. Placing SHALL begin in this order: the room for copies of the outputs on the library's disk, for which the import SHALL wait as any import that copies waits, never placing a song without Axis's fields for lack of room; one transaction that checks that the import still waits for the unit under the settings of its plan, checks every output again, records the outputs' `.mp3` names and marks the unit placing; the renames; and the album's decision over the download with the outputs added, which SHALL fail the unit before anything is placed when it gives a source another place than at the plan. Once a unit's first song is published, the import SHALL NOT file a song of the album as it came: a unit that cannot be finished SHALL be ended as failed, with the outputs of its unpublished songs removed and the import partly imported, and a person's retry SHALL convert again, as a new unit, the songs the album still lacks. When that unit fails too, the import SHALL end partly imported again and file none of them as it came. Only a copy left between two steps whose output is gone SHALL block the import as a half-placed import is blocked.

#### Scenario: A crash after the job was queued
- **WHEN** `axisd` stops after a unit's job was queued and before the worker reported
- **THEN** on its start the unit is still queued, the worker's report is taken when it comes, and the import goes on from there

#### Scenario: A crash during the check
- **WHEN** `axisd` stops while it checks a unit's results
- **THEN** the check runs again from the start, and no song is filed until it passes

#### Scenario: A crash while naming the outputs
- **WHEN** `axisd` stops after 4 of a unit's 12 checked outputs were renamed to their `.mp3` names
- **THEN** the next run renames the other 8 by their recorded inodes and goes on to place the songs

#### Scenario: A crash between two songs' placing
- **WHEN** `axisd` stops after 5 of a unit's 12 checked songs were published and while the sixth's copy was under its temporary name, with its output still in the work area
- **THEN** the next run removes the sixth's temporary copy, places it again from its checked output, publishes the other 7, and files none of the album's songs as they came

#### Scenario: A crash between two songs' placing, the sixth output removed
- **WHEN** `axisd` stops while the sixth song's verified copy was under its temporary name, and the sixth output was then removed from the work area
- **THEN** the next run publishes the sixth copy from its record, puts nothing into the download, and publishes the other 6

#### Scenario: The download's file removed during the placing
- **WHEN** `axisd` stops while the sixth song's copy was being written, and the sixth FLAC file was then removed from the download
- **THEN** the next run removes the partial copy and places the song again from its output, since the row's source is the output and it still holds

#### Scenario: One disk or two
- **WHEN** one unit's album is filed into a library on the download's disk, and another's into a library on another disk
- **THEN** both are placed by `move_copy` from their outputs, and each output is removed by the import's cleanup once its import is recorded

#### Scenario: Folders not known to be on the disk
- **WHEN** a converted song is published, its folders could not be flushed, the import is recorded, and the torrent is then removed with its data
- **THEN** its output is kept with the reason, the tidy job never removes it, and the import's cleanup removes it only after a later flush of the song's folders succeeds

#### Scenario: No room for the converted copies
- **WHEN** a unit has passed its checks and the library's disk lacks room for copies of its outputs
- **THEN** the import waits for room with the unit checked, no song of the album is filed without Axis's fields, and the songs are placed once there is room

#### Scenario: The outputs named before the decision
- **WHEN** a unit begins placing
- **THEN** its outputs are renamed to their `.mp3` names before the album is decided with them, and no `.tmp` name is ever added to what the import found or probed

#### Scenario: The download changed after the first publish
- **WHEN** 6 songs of a unit of 12 were published and the seventh FLAC is then removed from the download
- **THEN** no song of the album is filed as it came, the unit is ended, the import is partly imported, and a person's retry decides the album again

#### Scenario: A song that cannot be placed
- **WHEN** 11 songs of a unit of 12 are published, the twelfth's name is taken on every try, and a person frees the name and retries the import two days later
- **THEN** the twelfth song is converted again as a new unit and filed as MP3, and no FLAC file is filed

#### Scenario: The retry's unit fails
- **WHEN** 11 songs of an album are filed as MP3, and the new unit of the twelfth fails a check
- **THEN** the twelfth is not filed as FLAC, the import is partly imported, and the album's page says that 11 of 12 songs are filed as MP3 V0 and why the twelfth is not

#### Scenario: An output changed after its check
- **WHEN** a checked output in the work area has another size or inode when the placing starts
- **THEN** no song of the unit is published, the unit fails, and the album is filed as it came

#### Scenario: An output changed during the placing
- **WHEN** the sixth output of a unit of 12 has the same size and inode but another SHA-256 after 5 songs were published
- **THEN** it is not placed, no song of the album is filed as it came, the unit is ended, the import is partly imported with the reason, and a person's retry converts the 7 songs the album still lacks as a new unit

#### Scenario: The decision differs at placing
- **WHEN** the album's decision at placing, after the outputs are renamed, gives one of the unit's sources another track than at the plan
- **THEN** no song of the unit is placed, the unit fails, and the album is decided again and filed as it came

#### Scenario: A dismissal during the encode
- **WHEN** a person dismisses the import while its unit's sixth song is encoding
- **THEN** the job is cancelled, the worker stops ffmpeg and removes every output of the job, nothing is filed, and the import closes as dismissed
