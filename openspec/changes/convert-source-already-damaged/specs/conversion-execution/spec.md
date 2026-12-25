## MODIFIED Requirements

### Requirement: Verification by the daemon
Before any placement the daemon SHALL itself verify, and SHALL require all of: the output is the file it asked for and is a plain single-linked file on the volume; the source's size, times, inode and link count are unchanged and it is not pinned; the plan made again equals the one the worker was given and the output has exactly the planned streams with the planned flags, languages, attachments and chapters; its picture size, bit depth, colour properties and HDR format equal the plan's and, for HDR10, its mastering-display and content-light values equal the source's exactly, in the bitstream; it decodes completely without error, or its only faults are those of sound tracks it copied that fail in the same way in the original, with packets bit for bit the original's at the original's times (A copied track damaged in the original); each stream's duration is within tolerance of the source's and the picture's packet count is equal; every track the plan copies has packet data bit for bit equal to the source's track (timestamps and container framing aside) and every copied attachment the source's data exactly; sampled pictures are similar to the source's above a floor; it is smaller by at least the profile's minimum saving; the gates still hold. The measurements of the full decode, the packet counts, the copied tracks' data and the sampled pictures MAY be made by a worker (Where the checks run); every check SHALL nevertheless be decided by the daemon, from the measurements against its own plan and thresholds, with the same conditions in every mode, and a measurement that could not be made SHALL fail its check. On any failure the output SHALL be removed when it is a plain file with one name in the work area (a link SHALL be left where it is), the original SHALL be left unchanged, and the failed check SHALL be recorded, with the checks after it recorded as not run.

#### Scenario: Truncated output
- **WHEN** the output is incomplete
- **THEN** it is rejected, removed, and the original is unchanged

#### Scenario: Missing stream
- **WHEN** the output lacks a stream the plan expected
- **THEN** it is rejected and the original is unchanged

#### Scenario: HDR values lost
- **WHEN** the output of an HDR10 source lacks or alters the source's static metadata
- **THEN** it is rejected and the original is unchanged

#### Scenario: Wrong picture
- **WHEN** the output's sampled pictures do not match the source's (another movie of the same length, wrong colour)
- **THEN** it is rejected and the original is unchanged

#### Scenario: Copied track replaced
- **WHEN** a track the plan copies is in the output with other content of the same codec, channels and length (silence, another track, a subtitle with changed text, another attachment of the same name)
- **THEN** it is rejected by the copied-tracks check and the original is unchanged

#### Scenario: Copied tracks from Matroska into MP4
- **WHEN** a Matroska source's AAC and AC-3 tracks are copied into an MP4 output
- **THEN** they are found equal to the source's, and a track the plan made anew is said to be compared by structure, length and a clean decode only

#### Scenario: Source changed
- **WHEN** the source's size, times, inode or link count differ from those recorded at request
- **THEN** the conversion is rejected and the original is unchanged

#### Scenario: Not smaller enough
- **WHEN** the output is not smaller than the source by the profile's minimum saving
- **THEN** it is rejected, the original is kept, and the file is not offered again with that revision

#### Scenario: Worker reports a different file
- **WHEN** a worker reports an output name other than the one it was given, or the file of that name is not a plain single-linked file in the work area
- **THEN** the conversion is rejected and nothing outside the work area is touched

#### Scenario: A worker's measurements judged by the daemon
- **WHEN** a worker reports a decode that wrote an error, or a sampled picture below the floor
- **THEN** the daemon rejects the output by that check, with the same sentence it would have written had it measured itself

## ADDED Requirements

### Requirement: A copied track damaged in the original
When the full decode of a converted file (check 5) did not end cleanly but ended by itself (not stopped by a time limit, the output cap or a signal), the plan copies tracks, and what the decode said does not name the picture's decoder, the measurement SHALL look again, in the same place as the decode (this daemon, or the worker that measured it). It SHALL decode the converted file whole without its copied tracks, hashing their packets in the same reading. When that ends cleanly, it SHALL decode each copied track alone in the converted file to its end, without stopping at an error, and list its packets in the same reading: each packet's size, CRC, timestamps and duration, as ffmpeg's `framecrc` muxer writes them through the same copy path as a conversion. For each track that does not end cleanly, it SHALL decode and list the same track of the original in the same way, and then decode the converted file's track alone up to its first error, as the full decode does. It SHALL then measure the original's copied tracks' hashes (check 7's measurement, made once). Each run SHALL be bounded by the check's time limit, the output cap and a cap on the standard error that Axis keeps; a run stopped by a limit is not compared.

The daemon SHALL pass check 5 by that look only when all of these hold:

- The decode without the copied tracks ended cleanly, and at least one copied track failed alone.
- Each track that failed is a sound track. The full decode reads only the picture and the sound, so a copied subtitle or data track that fails is never excused.
- That track and its original's track were each decoded to the end without being stopped, ended with the same status and exit code, and had their standard errors read whole. Both standard errors are the same once addresses, stream numbers and timestamps are taken out, or both hold nothing but the null muxer's complaint about a timestamp that did not increase, the converted file's no more often than the original's.
- Both packet lists were read whole and hold the same number of packets, with the same sizes and CRCs in the same order.
- Each packet's timestamps and duration, counted from the track's first packet, differ between the two files by no more than one tick of the coarser of the two clocks (one millisecond for Matroska), no such value is known in one file and unknown in the other, and neither clock ticks more slowly than every 100 ms. Moving a track onto another container's clock rounds each value to that clock, by up to half a tick, so a difference counted from the first packet is at most one tick; ffmpeg's honest copies between Matroska, MP4 and MPEG-TS measure within that.
- The SHA-256 of the track's packet data is the same in both files.
- The full decode's standard error was read whole, and is the same, with the same status and exit code, as that of one such track decoded alone up to its first error, once addresses and timestamps are taken out (stream numbers kept). Every fault that the full decode found is then one of those tracks'.

Otherwise check 5 SHALL fail as before, its detail adding why the look did not excuse it. On a pass, check 5's detail SHALL name each such track by its number in the original and its codec and say what its decoder said ("Sound track 2 (E-AC-3) has the same decode errors in the original; it was copied unchanged."), the other checks SHALL be made as for any file, a replacement SHALL take the original's place as any other, and the conversion SHALL keep the note (with its pass, forgotten with it), its page showing it as **Damaged in the original**. A worker's report that says it made the look where none was to be made, or whose figures do not agree with each other or the plan, SHALL be refused; a judge given a look whose decode named the picture's decoder or was stopped by a limit SHALL NOT excuse it. The rules of the checks are version 2 (AXIS_CONVERSION_CHECKS_VERSION), with no mark.

#### Scenario: Damaged in the original, copied
- **WHEN** an original's E-AC-3 track has bytes damaged inside three of its packets, and a replacement re-encodes the picture and copies the track
- **THEN** check 5 passes with the note "Sound track 2 (E-AC-3) has the same decode errors in the original; it was copied unchanged.", every check passes, the converted file takes the original's place, and the conversion's page shows **Damaged in the original**

#### Scenario: Damaged by the conversion
- **WHEN** the original's copied track decodes cleanly and the converted file's has damaged packets
- **THEN** check 5 rejects the file, saying that the same track of the original decodes without an error, and the original is unchanged

#### Scenario: Not the original's packets
- **WHEN** the original's copied track is damaged and the converted file's has other packets damaged too
- **THEN** check 5 rejects the file, saying how its packets or its fault differ from the original's

#### Scenario: The picture fails too
- **WHEN** the converted file's picture does not decode cleanly, after the copied track's fault
- **THEN** the decode without the copied tracks fails, and check 5 rejects the file

#### Scenario: Timestamps that go back
- **WHEN** a copied track alone says nothing but that timestamps did not increase, twice, and the original's track alone three times, with the same packets at the same times
- **THEN** check 5 passes with a note that says how many times in each file

#### Scenario: Timestamps moved by the conversion
- **WHEN** the original's copied track is damaged, and the converted file's track has the same packets with their timestamps a second later from the 60th packet on
- **THEN** check 5 rejects the file, saying that its packets' times are not the original's and by how much

#### Scenario: Timestamps put back by the conversion
- **WHEN** the original's copied track is damaged, and the converted file's track has the same packets with their timestamps a second earlier from the 60th packet on
- **THEN** check 5 rejects the file, saying that the same track of the original does not fail the same way

#### Scenario: Cut short
- **WHEN** the original's copied track is damaged, and the converted file's track lacks every packet after the 100th
- **THEN** check 5 rejects the file, saying how many packets the track has in each file

#### Scenario: A copied subtitle that fails too
- **WHEN** a copied subtitle track fails alone, as it does in the original, beside a sound track damaged in the original
- **THEN** check 5 rejects the file, saying that only a copied sound track is excused

#### Scenario: The full decode said more
- **WHEN** the full decode said something that the excused track does not say alone up to its first error, or what it said was cut at Axis's cap
- **THEN** check 5 rejects the file, saying that not every fault it found is shown to be the original's

#### Scenario: A limit in the second look
- **WHEN** a run of the second look is stopped by its time limit or the output cap, writes more standard error than Axis keeps, or writes a packet list that Axis cannot read whole
- **THEN** check 5 rejects the file, and the original is unchanged

#### Scenario: Another container's clock
- **WHEN** a damaged sound track of an MP4 original is copied into a Matroska file, or of a Matroska original into an MP4
- **THEN** its times differ from the original's by less than a millisecond, and check 5 passes with the note

#### Scenario: A worker of an earlier release
- **WHEN** a worker reports a failed decode of such a file without the look
- **THEN** check 5 rejects it as before
