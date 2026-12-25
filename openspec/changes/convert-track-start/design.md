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
- `F` is the larger of the two pictures' common durations (one frame). `A` is the converted track's largest packet duration, for a track made anew only.
- **Start**: the difference of the starts must be at most `min(2 tick + (picture made anew ? F/2 : 0) + A, 49 ms)`. A re-encoded picture may start up to half a frame elsewhere (the encoder snaps to frames); a sound encoder adds a packet of priming.
- **Length** (last packet's end minus first packet's start):
  - a copied track: `2 tick`, after the last-packet excuse below;
  - a sound track made anew: `min(2 tick + 2 A, 49 ms)`;
  - the picture: `2 tick + (made anew ? F : 0)`, not capped; its packet count must be equal, which is exact;
  - a copied subtitle: its last packet's start minus its first's, within `min(2 tick, 49 ms)`, since a subtitle packet's duration is its display time.
- **Last packet of a copied track**: when the converted last packet has the converted track's common duration and the original's last packet is shorter, the difference is taken off the length difference first. This is the same case as check 5's.

The cap of 49 ms keeps every shift or cut of 100 ms or more a rejection, whatever the clocks: a tolerance under 50 ms cannot be met by a 100 ms difference, even with half a tick of rounding on each side.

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
- Every honest case passes. Moved and cut conversions of three of the originals (Matroska, MP4, and sound 20.5 ms off a frame; 59 cases: copied and made-anew sound, +100 ms, -100 ms, +3 s, and the last 10 packets dropped or the track trimmed by 0.4 s) are all rejected. A copied track moved by 100 ms measures 99.7 ms to 100.3 ms apart, or 79 ms to 121 ms where the picture snaps (allowed 20.9 ms to 22.9 ms). AAC made anew moved by 100 ms measures 63 ms to 137 ms apart (allowed 42.3 ms to 45.5 ms). A copy cut short is 213 ms to 320 ms shorter (allowed 0.1 ms to 2 ms), and AAC made anew 284 ms to 300 ms shorter (allowed 42.8 ms to 44.7 ms).

## What cannot be told apart

These honest conversions measure as far apart as a shift that the rule has to reject, so they are rejected:

- A sound track made anew from sound below about 40 kHz while the picture is made anew: AAC's priming (1024 samples, 46.4 ms at 22.05 kHz) plus up to half a frame of snapping can pass 49 ms.
- AAC made anew at 11.025 kHz or 8 kHz: its priming alone is 93 ms to 128 ms.
- A picture made anew at under about 10 frames a second: half a frame alone is over 49 ms.

The safe side is taken: such a file is rejected and its original kept. They are rare in a film library (the rule passes every 48 kHz, 44.1 kHz and 32 kHz case measured), so this does not reject ordinary conversions wholesale. Not measured: VOB and AVI originals whose sound is copied while their picture is copied, since no profile copies the picture; subtitles made anew (`text_only`), which move by seconds (`mov_text`) and are not measured.

## Check 5's last packet

The second look's list of the converted track counts the packets' durations and remembers the last. The original's list holds back its last packet's duration difference instead of judging it at once. When both lists end with as many packets, the converted last packet has the converted track's common duration (counted without that last packet) and the original's is shorter in seconds, the difference is not counted; anything else is counted as before. Only the last packet's duration is concerned; its size, CRC and timestamps are compared as before. Measured: a 20 s E-AC-3 track at 44.1 kHz whose last packet is 13 ms in Matroska is copied with a 34 ms last packet.

## The worker

The worker measures with the same code (`axis_verify_measure_packets()`) and reports figures only: `spans.source` and `spans.output`, one array of eleven integers per stream (index, packets, packets with a time, the clock's numerator and denominator, and in nanoseconds the start, latest start, end, last, common and largest durations). The daemon checks them against each other and the plan (unique indexes, the order of the times, the picture's count equal to the packet count it was given) and judges. The member is optional, so the protocol's version stays 4, as for `copied`:

- A daemon of an earlier release (1.1.0 knows neither member) refuses an unknown member with 400. The worker drops `spans` first, logs that the daemon does not read each track's start and length, and reports again; if that is refused too, it drops `copied` as before. That daemon judges check 6 as it always did.
- A worker of an earlier release sends no `spans`. This daemon judges check 6 as before (the stated durations and the picture's packets), and the check's sentence says the tracks were not measured. That is today's behaviour, never a pass that today's code would reject.

## The checks' version and the marks

Version 3 judges check 6 otherwise: a file with a moved or cut track that passed by version 2 is rejected by version 3. That is the lenient mark: `{ 6, LENIENT, 3 }`. Its effects, by the existing code:

- A trial that passed by version 2 or earlier no longer counts towards proving its revision, and its page says why. A revision already proven stays proven.
- A conversion whose checks passed by version 2 and that was not yet placed (a scan held the volume, a database error, a daemon that stopped) is measured and checked again from the start by its next finish job.
- Files already placed are not touched.

The relaxation of check 5 gets no strict mark, for the reason version 2 had none: it would clear every rejection by check 5 judged before 3, almost all of them right.

A standing run on an installation that upgrades goes on. Its replacements are of a proven revision, so they still go ahead. A conversion that passed but was not yet placed is checked again before it is placed, which costs one more decode where it happens. A conversion whose checks were measured by a worker of an earlier release, or stored by the earlier daemon before the upgrade, is judged without the tracks' figures and recorded as version 3: an upgrade of the workers with the daemon closes that gap.
