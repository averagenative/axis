# Convert files whose copied track is damaged in the original

## Why

A conversion run of trials paused itself after three files in a row were rejected by check 5, **The converted file decodes whole**. Each of the three had a sound track that the conversion copied unchanged (`-c:1 copy`), and the decode of the converted file stopped at errors of that track's decoder (made-up example: `[eac3 @ 0x...] expacc 125 is out-of-range`). A fourth file was rejected the same way for "non monotonically increasing dts" in its copied track. The originals were damaged in the same places before they reached Axis: the conversion did not make the fault, it copied it.

Check 5 asked for a decode without any error, so such files could never be converted, and a run that met three in a row stopped for a person. The owner's decision: such files are to be converted, not skipped, as long as the converted file is shown to be no worse than the original, and a person can see which files were accepted that way.

## What changes

- **Check 5 looks again where its decode fails.** When the full decode of the converted file did not end cleanly but ended by itself (no time limit, no crash), the plan copies tracks, and what the decode said does not name the picture's decoder, Axis makes a second look:
  1. The converted file decoded whole without its copied tracks, hashing the copied tracks' packets in the same reading. The picture and every track made anew must decode cleanly.
  2. Each copied track decoded alone in the converted file, to its end, its packets listed in the same reading (size, CRC, timestamps and duration).
  3. For each copied track that does not decode cleanly alone, the same track of the original decoded and listed in the same way, the converted file's track decoded alone up to its first error, as the full decode does, and the original's copied tracks hashed (check 7's measurement, made once).
- **Check 5 passes only on proof.** Each copied track that fails alone must be a sound track and fail in the same way in the original (the same exit, and the same standard error once the addresses, stream numbers and timestamps are taken out; or nothing but timestamps that do not increase, no more often than in the original). Its packets must be the original's bit for bit (the same SHA-256 of their data in both files), as many, with the same sizes and CRCs, at the same times within one tick of the coarser clock. What the full decode said must be what one such track says alone up to its first error, so that every fault it found is the original's. Anything else is a rejection by check 5 as before: a fault of the picture or of a track made anew, a copied picture or subtitle track, an original that decodes cleanly, a different fault, other packets or times, a full decode that said more, a run stopped by a limit, or a look that could not be made.
- **It says so.** The check's detail names the track and what its decoder said ("Sound track 2 (E-AC-3) has the same decode errors in the original; it was copied unchanged."). The note is kept with the conversion (`conversion.damaged_in_original`), shown on its page as **Damaged in the original**, and given to the run's file as its reason text.
- **A run counts it as done.** The run's file is done with the reason code `damaged_in_original`: it starts both counts in a row again, as any file done does, so such files never pause a run. The run's page has a card of its own, **Converted with a track already damaged in the original**, with how many and a link to their list (each file with its note and its conversion), apart from the skips. The API's `reason` of a run's file carries the note.
- **On a worker.** A worker makes the same second look where it measures the checks and reports it in an optional member `copied` of its check result, without a new protocol version. A daemon of an earlier release refuses the member as malformed; the worker then reports the result without it, once, and that daemon judges the decode as it always did. A worker of an earlier release never sends it, and this daemon judges its decode as before (a rejection).
- **The checks' version is 2.** No mark: a strict mark on check 5 would clear every rejection by check 5 judged before, almost all of them right. A trial rejected before for a track damaged in its original is set aside by an administrator, or converted again.
- Migration `20261225123234_conversion_damaged_in_original.sql`: the column `conversion.damaged_in_original` (text, 1 to 2000 characters, null by default).

## What does not change

- Check 5 of a converted file that decodes cleanly, and every other check. The second look adds runs of ffmpeg only where the decode already failed.
- A re-encoded track, or the picture, that fails is a rejection as before. A copied track that the original has clean and the conversion damaged is a rejection as before.
- Nothing is skipped for this reason, and no check is made before the encode: the files are converted.
- `convert.run_failures` and the pause for failures in a row: a rejection still counts, a file done never did.
- The DVD title's decode check (check 3 of an import) and its allowance for equal timestamps.
- The worker protocol's version (4).

## Impact

- Capabilities: `conversion-execution`, `conversion-runs`, `worker-protocol`.
- Code: `src/transcode/axis-verify.h`, `axis-verify-measure.c`, `axis-verify-judge.c`, `axis-conversion-verify.c`, `axis-conversion-tidy.c`, `axis-conversion.c`, `axis-conversion.h`, `axis-conversion-private.h`, `axis-conversion-run.c`, `axis-conversion-run.h`, `axis-conversion-run-read.c`, `axis-conversion-run-step.c`; `src/api/axis-worker-proto.c`, `axis-worker-proto.h`, `axis-api-ops-conversions.inc`; `clients/worker/axis-worker-work.c`, `axis-worker-run.c`; `src/web/axis-web-conversions.c`, `axis-web-conversion-runs.c`; `data/migrations/20261225123234_conversion_damaged_in_original.sql`.
- Tests: `tests/test-verify.c`, `tests/test-conversion.c`, `tests/test-conversion-runs.c`, `tests/test-web-conversions.c`, `tests/test-web-conversion-runs.c`; the helper `axis_test_media_damage()` in `tests/axis-test-media.c`.
- Docs: `docs/09`, `docs/10`, `docs/11`, `docs/api/`.
- Risk: this lets a converted file with a decode error replace its original. The excuse needs the original's same track to fail in the same way, the converted file to have that track's packets bit for bit at the same times, and the full decode to have found nothing else, so the converted file is no worse than the original; the picture and every track made anew must still decode cleanly.
