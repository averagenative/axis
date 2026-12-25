# Design: each kept track's start and length

## What is measured

One ffprobe run per file, in the sandbox that already runs ffprobe for check 6:

```
ffprobe -v error -show_entries packet=stream_index,pts,dts,duration,size:stream=index,codec_type,has_b_frames,time_base -of csv FILE
```

ffprobe writes the packets first, then the streams. Axis reads the output as it comes and keeps, per stream: the packet count, how many packets have a time, the clock, the first packet's start, the latest start, the largest end, the last packet's duration, the common duration (the one most packets have, of up to 16 counted) and the largest. A packet without a presentation time (AVI, MPEG-PS) is placed at its decoding time plus the stream's `has_b_frames` common durations, which is where a decoder shows it. Times are kept in nanoseconds, rounded, within 2^52. MPEG-TS adds `program` lines, which are passed over, however long. Anything else (a line Axis does not know, a second description of a stream that differs, a carriage return, more than 512 streams, a stream index over 65535) makes the list unread, and check 6 rejects the file, as for a run stopped by its time limit or by the 4 GiB output cap. The picture's packet count and bytes come from the same list, so check 6 reads each file once, as before.

## The rule

For each stream the conversion keeps, against the same stream of the original:

- `tick` is the coarsest of the four clocks: the track's and the picture's, in both files. A start is counted from the file's first picture packet, so both clocks round it.
- `F` is one frame of the original's picture: the duration most of its packets have or, where its packets carry none, the mean step from its first start to its latest. It is the original's only, so a converted file cannot widen its own tolerances by the durations it writes. `A` is the converted track's largest packet duration, for a track made anew only.
- **Start**: the difference of the starts must be at most `min(2 tick + (picture made anew ? F : 0) + A, 49 ms)`. A re-encoded picture may start up to half a frame elsewhere, because the encoder puts its first frame on its own grid. Where the input starts off that grid, half a frame is the honest difference itself, and that is almost every file on ffmpeg 7.1: it moves the whole output by the input's start, and AAC's priming puts the sound 21 ms before the picture. A whole frame leaves as much room again. A sound encoder adds a packet of priming.
- **Length** (last packet's end minus first packet's start):
  - a copied track: `2 tick`, after the last-packet excuse below;
  - a sound track made anew: `min(2 tick + 2 A, 49 ms)`;
  - the picture: `2 tick + (made anew ? F : 0)`, not capped, with `F` the original's; its packet count must be equal, which is exact;
  - a copied subtitle: its last packet's start minus its first's, within `min(2 tick, 49 ms)`, since a subtitle packet's duration is its display time.
- **Last packet of a copied track**: when the converted last packet has the converted track's common duration and the original's last packet is shorter, the difference is taken off the length difference first. This is the same case as check 5's.

- **Figures that agree**: the picture's figures in both files, and those of every stream the rule judges, must lie as a listing gives them: the first start before the latest start, that before the largest end, the last and common durations no longer than the largest, and the last packet starting at or after the first. Each figure is its own rounding of a whole number of ticks to the nanosecond, so a relation of three of them can be 1 ns off. An MP4 stream of one packet at 3 ticks of 1/1024, lasting one tick, has a start of 2929688 ns, an end of 3906250 ns and a last packet of 976563 ns, so its last packet starts 1 ns before its first. Each relation holds within a tick of the stream's clock, and at least 2 ns. Figures that do not fail check 6. A stream the conversion does not keep is not judged, so its figures refuse and reject nothing.

The cap of 49 ms keeps a shift or cut of 100 ms or more a rejection. A whole track moved by 100 ms measures 100 ms, give or take the picture's snap (up to half a frame) and the rounding (up to two ticks): at least 51 ms, so more than 49 ms, for any picture of 11 frames a second or more on clocks of a millisecond or finer (Matroska, MP4, MPEG-TS). An original on a coarser clock (an AVI's picture ticks a frame at a time) is judged within the same 49 ms, and its rounding can bring a 100 ms shift closer to it, as before the review.

The frame instead of half a frame changes which shifts under 100 ms pass. At 23.976 frames a second in Matroska, a copied track may be 43 ms apart (measured: moved by 40 ms it passes; by 45 ms it is rejected), where half a frame allowed 22.5 ms. That is the price of the room below: with half a frame, honest files on ffmpeg 7.1 passed by 0.5 ms to 1.5 ms, and only while ffmpeg rounds the first frame to the nearest point of its grid.

## Measurements

ffmpeg 9.0.3, generated clips (lavfi), each converted by the plans of `space_saver`, `balanced` and `max_compat` and by variants with Vorbis made anew and with NVENC into Matroska and MP4. The originals: Matroska (H.264 with B-frames, E-AC-3 5.1, AC-3, SubRip), Matroska with tracks starting 0.5 s after and 0.3 s before the picture, MP4 at 23.976 fps with AAC (edit list), MPEG-TS at 25 fps (AC-3, ADTS AAC at 44.1 kHz) and one whose clock starts at 600 s, HEVC 10-bit with DTS, TrueHD and FLAC, H.264 at 29.97 with AAC, Opus, Vorbis and MP3, AVI (MPEG-4 part 2 with B-frames and MP3; H.264; one without B-frames and MP3 at 22.05 kHz), MPEG-PS (MPEG-2, AC-3), 60 fps with a short last E-AC-3 packet, and clips whose sound starts 20.5 ms to 350 ms off a frame boundary. Differences are converted minus original.

| Stream | Cases | Largest start difference (allowed there) | Largest length difference (allowed there) |
| --- | --- | --- | --- |
| Sound copied, picture made anew | 145 | -21 ms (22.5 ms) | -1 ms (2 ms) |
| AAC made anew | 84 | -46.44 ms (49 ms) | +46.44 ms (49 ms) |
| Vorbis made anew | 29 | +26 ms (43.5 ms) | -33 ms (48 ms) |
| Subtitle copied | 5 | 0 | 0 |
| Picture made anew | 126 | the reference | +41.67 ms (125 ms, an AVI at 1/24) |

- The largest start difference of a copied track is a picture snapped to its frame: the sound starts 20.5 ms off a frame in the original, and the re-encoded picture starts on one.
- The largest of AAC made anew is MP3 at 22.05 kHz from an AVI: AAC's priming of 1024 samples is 46.44 ms at that rate.
- Copies of a short last packet at the track's common duration (11 ms to 19.85 ms longer) pass only by the last-packet excuse.
- Remuxes between Matroska, MP4 and MPEG-TS (no profile does this, the picture is always made anew): start within 0.33 ms, length within 0.5 ms.
- Every honest case passes. (The allowances in this table are those of the first rule, with half a frame; the review's measurements below are with a frame.) Moved and cut conversions of three of the originals (Matroska, MP4, and sound 20.5 ms off a frame; 59 cases: copied and made-anew sound, +100 ms, -100 ms, +3 s, and the last 10 packets dropped or the track trimmed by 0.4 s) are all rejected. A copied track moved by 100 ms measures 99.7 ms to 100.3 ms apart, or 79 ms to 121 ms where the picture snaps (allowed 20.9 ms to 22.9 ms). AAC made anew moved by 100 ms measures 63 ms to 137 ms apart (allowed 42.3 ms to 45.5 ms). A copy cut short is 213 ms to 320 ms shorter (allowed 0.1 ms to 2 ms), and AAC made anew 284 ms to 300 ms shorter (allowed 42.8 ms to 44.7 ms).

### Measured again for the review of pull request 200

The review's generated clips (74 originals: Matroska at 23.976, 25, 29.97 and 59.94 frames a second with AC-3, E-AC-3, DTS, AAC at 48 kHz and 44.1 kHz, TrueHD, FLAC, Opus, Vorbis and MP3; MP4 with and without edit lists; MPEG-TS, also remuxed to Matroska; MPEG-2 interlaced; hard telecine; VOB; AVI; WebM; subtitles; sound up to 1.2 s off the picture), converted by the live profile's arguments (`hevc_nvenc`, every other stream copied, into Matroska) with ffmpeg 9.0.3 on the test machine and with ffmpeg 7.1.6 of the Axis image, and judged by this rule; each 7.1 encode is judged on the lists of both ffprobe versions. 222 judgments:

| | Largest start difference of a copied track (allowed there) | Least room left |
| --- | --- | --- |
| 23.976 frames a second, AAC on 7.1, or AC-3 20.5 ms before the picture on 9.0 | 21 ms (43 ms) | 22 ms |
| 25 frames a second (MPEG-TS, sound 0.3 s early; half-frame ties) | 20.42 ms (42 ms) | 21.6 ms |
| 59.94 frames a second on 7.1 | 5 ms (18 ms) | 13 ms |

- The least room of any honest judgment is 13 ms, and the room is about half a frame or more at every rate, on both ffmpeg versions. With half a frame, it was 0.5 ms to 1.5 ms at 23.976 and 25 frames a second on 7.1.
- A copied track's length differs by at most 1 ms (2 ms allowed): the clocks' own rounding, which the ffmpeg version does not change.
- The daemon's check of a worker's figures accepts both lists of every judgment.
- 198 judgments pass. The 24 rejections are 18 by the picture's packet count, as on main (variable frame rate, a lost first IDR frame, cuts made by stream copy), and 6 of the MPEG-TS clock jumps below.
- Faults made from the Matroska original at 23.976 frames a second with ffmpeg 9: a copied AC-3 track moved by +45 ms, -45 ms, +60 ms, +100 ms and -100 ms is rejected, and by +20 ms, +25 ms and +40 ms passes; the picture moved by 100 ms measures 83 ms after its snap and is rejected, and by 30 ms measures 42 ms and passes; a subtitle moved by 1 s is rejected, and by 40 ms passes; cuts at the end are rejected as before.

## The file's own start

Check 6 does not compare where the file starts, the first picture packet's own time, with the original's. Honest conversions move it: 85 of the 198 passing judgments above move it by more than 1 ms. An MPEG-TS original whose picture starts at 1.48 s or 101.4 s starts at 0 in Matroska, and ffmpeg 7.1 moves a Matroska output by the input's start (the picture's first packet at 42 ms where it was at 0, once snapped). A tolerance that honest conversions meet would have to be seconds wide, so the comparison is left out. The starts against the picture show instead that every track moved alike: a conversion that moves every stream by 5 s passes, and is then the original with its clock started elsewhere. What it could still upset is timed against the file's own clock from outside: copied chapters, which ffmpeg moves with the streams, and subtitles kept beside the file. That is not measured.

## What cannot be told apart

These honest conversions measure as far apart as a shift or cut that the rule has to reject, so they are rejected:

- A sound track made anew from sound below about 40 kHz while the picture is made anew: AAC's priming (1024 samples, 46.4 ms at 22.05 kHz) plus up to half a frame of snapping can pass 49 ms.
- AAC made anew at 11.025 kHz or 8 kHz: its priming alone is 93 ms to 128 ms.
- A picture made anew at under about 10 frames a second: half a frame alone is over 49 ms.
- An MPEG-TS recording whose clock jumps by 10 s or more. ffmpeg's correction of discontinuities (its `-dts_delta_threshold`, 10 s) removes the jump, so every track that runs past it is shorter by the jump by its own packets (longer, for a jump back). Measured: jumps of +12 s and -40 s at 30 s of a 60 s clip, on both ffmpeg versions. The new rule rejects them by the picture's length. The figures do not say where a jump was, and an allowance for the same change on every track would also pass a picture sped up by a thousandth with its copied sound unchanged, or a gap closed in one track only. Main's comparison of the stated durations rejects the same files unless the jump is under 0.1% of the file's length, so the rejections that are new are of recordings longer than 2.8 hours whose jump is between 10 s and a thousandth of their length. A jump under 10 s, which ffmpeg keeps, and a wrap of the 33-bit clock pass. Passing them safely would take each jump's place and size, per stream, in the list and in the protocol; that is not done.
- A raw elementary stream (an `.h264` file): its packets have no times, so check 6 says "The picture's packets have no times in one of the files". Main passes it.

The safe side is taken: such a file is rejected and its original kept. They are rare in a film library (the rule passes every 48 kHz, 44.1 kHz and 32 kHz case measured), so this does not reject ordinary conversions wholesale. Not measured: VOB and AVI originals whose sound is copied while their picture is copied, since no profile copies the picture; subtitles made anew (`text_only`), which move by seconds (`mov_text`) and are not measured.

## Check 5's last packet

The second look's list of the converted track counts the packets' durations and remembers the last. The original's list holds back its last packet's duration difference instead of judging it at once. When both lists end with as many packets, the converted last packet has the converted track's common duration (counted without that last packet) and the original's is shorter in seconds, the difference is not counted; anything else is counted as before. Only the last packet's duration is concerned; its size, CRC and timestamps are compared as before. Measured: a 20 s E-AC-3 track at 44.1 kHz whose last packet is 13 ms in Matroska is copied with a 34 ms last packet.

## The worker

The worker measures with the same code (`axis_verify_measure_packets()`) and reports figures only: `spans.source` and `spans.output`, one array of eleven integers per stream (index, packets, packets with a time, the clock's numerator and denominator, and in nanoseconds the start, latest start, end, last, common and largest durations). The daemon checks them against the plan (unique indexes, the counts, the clocks, the bounds, the picture's count equal to the packet count it was given) and judges; the order of the times is judged with the streams the rule measures (The rule, Figures that agree). The member is optional, so the protocol's version stays 4, as for `copied`:

- A daemon of an earlier release (1.1.0 knows neither member) refuses an unknown member with 400, the word `malformed` and the sentence its reader writes then: "the measurements has a member it may not have" (with ", or one twice" when the result has more members than it knows). Every release since protocol 3 writes it so. On that answer only (`axis_verify_result_member_unknown()`), the worker drops `spans` first, logs that the daemon does not read each track's start and length, and reports again; if that is refused the same way, it drops `copied`. That daemon judges check 6 as it always did.
- A daemon that knows the member and refuses what it says (its form, or figures that do not fit the plan) answers with another sentence. The worker then reports nothing without the member: it logs that the daemon read the checks' measurements and refused them, and leaves the job to its lease, which the daemon tries again or, after its last attempt, fails. Before the review, the worker dropped `spans` after any 400, so this daemon's own refusal (a 1 ns rounding of an honest MP4's stream that the conversion does not keep, for one) ended as a pass by the earlier rule. `copied` follows the same rule; its fallback was safe before (without the second look, check 5 is stricter), but a refusal of its figures is not a daemon of an earlier release either.
- A worker of an earlier release sends no `spans`. This daemon judges check 6 as before (the stated durations and the picture's packets), and the check's sentence says the tracks were not measured. That is how check 6 was judged before this change, so it never rejects a file that the earlier rule passes. How such a pass is recorded is below.

## The checks' version and the marks

Version 3 judges check 6 otherwise: a file with a moved or cut track that passed by version 2 is rejected by version 3. That is the lenient mark: `{ 6, LENIENT, 3 }`. Its effects, by the existing code:

- A trial that passed by version 2 or earlier no longer counts towards proving its revision, and its page says why. A revision already proven stays proven.
- A conversion whose checks passed by version 2 and that was not yet placed (a scan held the volume, a database error, a daemon that stopped) is measured and checked again from the start by its next finish job.
- Files already placed are not touched.

The relaxation of check 5 gets no strict mark, for the reason version 2 had none: it would clear every rejection by check 5 judged before 3, almost all of them right.

A standing run on an installation that upgrades goes on. Its replacements are of a proven revision, so they still go ahead. A conversion that passed but was not yet placed is checked again before it is placed, which costs one more decode where it happens.

A pass judged without the tracks' figures is recorded as version 2 (`AXIS_CONVERSION_CHECKS_VERSION_UNSPANNED`), the version of the rule that judged its check 6, and its check 6 sentence says so. A rejection is recorded as version 3 whatever measured it: version 3's check 6 rejects whatever version 2's did, and the other checks are version 3's. Only a check 6 that was judged counts: a pass with quick checks only, where check 6 is not made, is version 3. In a mixed fleet, with this daemon and some workers of an earlier release:

- A replacement whose checks an older worker measured is judged by version 2's check 6 and placed in the same turn, as before the upgrade. Until every worker is upgraded, such originals are replaced without the tracks measured. To have every file measured by this release, upgrade the workers, or set **Where converted files are checked** to **On this server**.
- A pass by an older worker that is not placed in that turn (a scan held the volume, the daemon stopped) is checked again from the start in its next turn, measured by whoever checks it then: a worker of this release, an older one again, or this server.
- A trial that an older worker checked counts towards proving nothing, and its page says that check 6 was found too lenient before version 3. A revision whose trials are all checked by older workers is not proven by them.
- Measurements stored by the earlier daemon before the upgrade are of an older worker too, and are judged and recorded the same way.
