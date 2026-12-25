# Check each kept track's start and length

## Why

The review of pull request 196 found two faults in the checks of a converted file.

1. **A wrong pass.** Check 6, **The converted file is as long as the original**, compares each stream's duration as the container states it, within 500 ms or 0.1%, and counts the picture's packets in both files. A copied sound track moved as a whole by 3 s against the picture passes it, and it passes checks 5, 7 and 8 too: its packets are bit for bit the original's, only their times moved. A Matroska file states one duration for every stream, so a copied track cut short at its end passes check 6 as well while the file lasts as long. Task 7.5 of `convert-source-already-damaged` left this open.
2. **A wrong rejection.** Check 5's second look compares each packet's duration with the original's within a tick. An ffmpeg-written Matroska file that ends on a short sound packet (made-up example: 13 ms, where every other packet is 34 ms) is copied with that last packet at the track's usual duration (34 ms), so an honest copy of a damaged track is rejected.

## What changes

- **Check 6 measures each track by its own packets.** One ffprobe run per file lists every packet of every stream (stream, timestamps, duration, size) and the streams' kinds and clocks, bounded by the check's time limit, a 4 GiB output cap and the standard error cap. It replaces the run that counted the picture's packets: the count and the bytes come from the same list. For each stream the conversion keeps (the picture, every sound track, copied or made anew, and every copied subtitle), the daemon asks that it starts, against the file's first picture packet, where it starts in the original, and that it lasts, from its first packet's start to its last packet's end, as long as in the original:
  - a copied track within two ticks of the coarsest of the four clocks (the track's and the picture's, in both files), plus, for its start, a frame of the original's picture where the picture is made anew;
  - a sound track made anew within its own largest packet's duration more and the same frame (start), or two of its packets more (length), never more than 49 ms;
  - a copied subtitle by its first packet's start and its last packet's start;
  - the picture's own length within two ticks and a frame of the original's picture; its packets are counted exactly as before.
  A shift or cut of 100 ms or more is then rejected (for a picture of 11 frames a second or more on clocks of a millisecond or finer). A subtitle made anew (`text_only`), an attachment, an attached picture and a data stream are not measured. The file's own start is not compared: honest conversions move it by the original's start.
- **Check 5's last packet.** In the second look, the last packet's duration of a copied track may differ in one way only: the converted file's last packet has the track's common duration (the duration most of its packets have) and the original's is shorter. Its note says so. Nothing else is loosened.
- **On a worker.** A worker measures the same list with the same code and reports eleven figures per stream in an optional member `spans` of its check result, without a new protocol version. A daemon of an earlier release refuses the member as one it does not know; on that refusal only, the worker reports again without it, once, before it drops `copied` the same way. A daemon that reads the member and refuses its figures is not answered without it: the job is left to its lease. A worker of an earlier release never sends it; this daemon then judges check 6 as before, says "each track's start and own length not measured (a worker of an earlier release)", and records the pass as one by version 2 of the checks' rules.
- **The checks' version is 3, with a lenient mark of check 6 before 3.** A trial that passed before 3 no longer counts towards proving its revision (a recorded proof stays), and a conversion that passed before 3 but is not yet placed is checked again from the start. No strict mark for check 5: it would clear every rejection by check 5 judged before, almost all right.

## What does not change

- Checks 1 to 4 and 7 to 10, and check 5 outside its last-packet rule.
- Check 6's comparison of the stated durations and of the picture's packet count, and their tolerances.
- The worker protocol's version (4), the database (no migration), the pages and the API.
- Files that a conversion already replaced: their originals are gone, and nothing is checked again.

## Impact

- Capabilities: `conversion-execution`, `worker-protocol`.
- Code: `src/transcode/axis-verify.h`, `axis-verify-measure.c`, `axis-verify-judge.c`, `axis-conversion-verify.c`, `axis-conversion.c`, `axis-conversion.h`; `src/api/axis-worker-proto.c`, `axis-worker-proto.h`; `clients/worker/axis-worker-run.c`, `axis-worker-work.c`.
- Tests: `tests/test-verify.c`, `tests/test-worker-proto.c`, `tests/test-conversion.c`, `tests/test-conversion-runs.c`, `tests/test-web-conversion-runs.c`, `tests/tools/axis-demo.c`.
- Docs: `docs/09`, `docs/10`, `docs/11`.
- Risk: a conversion that moves a track by less than the tolerance still passes (a frame and 2 ms for a copied track in Matroska where the picture is made anew, 43 ms at 23.976 frames a second; at most 49 ms for any track). Some honest conversions that this rule cannot tell from a 100 ms shift or a cut are rejected (design: What cannot be told apart), among them MPEG-TS recordings whose clock jumps by 10 s or more. Until every worker is upgraded, a replacement checked by a worker of an earlier release is placed by the earlier rule of check 6 (design: The checks' version and the marks).
