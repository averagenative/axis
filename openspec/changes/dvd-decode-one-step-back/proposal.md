# A DVD title's decode may step back once at a join

Decided by the owner on 2026-12-11, after a real disc failed check 3.

## Why

Check 3 of an assembled DVD title (the full decode) excuses, in a file Axis made from the cells of a title of two cells or more, a bounded number of lines of ffmpeg's null muxer complaint where a decoded frame's timestamp equals the one before:

```
[null @ 0xHEX] Application provided invalid, non monotonically increasing dts to muxer in stream N: X >= X
```

A real disc of three VOB parts and seven cells failed the check. Its decode said 15 such lines, and 3 lines where the timestamp is one step (one unit of the stream's clock) before the one before, at the cell joins where chapters start, such as `stream 0: 40 >= 39`. Those three lines come from the same correction of a clock that starts again where ffmpeg joins two cells, and the file plays as well as one with equal timestamps only. The check refused the title, and a retry makes the same file.

## What changes

- A line whose first number is exactly one more than its second (the timestamp goes back by one step) is excused the same way as a line whose two numbers are equal, read as strictly: the same text, the same muxer, the same number format, the same streams.
- Both kinds are counted together, against the same allowance: 16 for each join and each decoded stream, 64 in all, only in a file the cells' way made of a title of two cells or more.
- A timestamp that goes back by two steps or more, one that goes forward, `NOPTS`, any other text, more lines than the allowance, standard error that was cut or not read to its end, and any such line in a file ffmpeg's DVD reader made or in a title of one cell still fail the check.
- The check's sentences say what is now allowed: "a decoded frame's timestamp is the same as the one before it or one step earlier". So do the import page's note, the eligibility reason's description, the guide and the worker's log line.

## What does not change

- A conversion's check 5 (`axis_verify_judge_whole()`, allowance 0) excuses nothing, as before.
- The count's names (`equal_dts` in the worker protocol, the title's evidence, `library_file.equal_dts`), the protocol, the JSON, the database and the bounds of a line's length. No migration.
- A file whose check 3 allowed such lines keeps the count and is not converted ("Repeated timestamps from a DVD").
- A worker of an earlier release counts only the equal lines and quotes a line one step back as unexplained, so its measurement of such a title fails check 3 here. Update the worker after this server, as for every change of the measurement.

## Order

The requirement this change modifies is added by `dvd-disc-folders`, which is not archived yet. Archive `dvd-disc-folders` first, then this change.

## Impact

- Code: `src/transcode/axis-verify-judge.c` (`axis_verify_equal_dts_line()`, the sentences of `axis_verify_judge_decode()`), `src/transcode/axis-verify.h`, `src/disc/axis-disc-assemble.c` and `.h`, `src/transcode/axis-estimate-eligibility.c`, `src/web/axis-web-imports-pages.c`, `clients/worker/axis-worker-run.c` (a log line), comments in `src/api/axis-worker-proto.c`, `src/import/axis-import.h` and `src/transcode/axis-estimate.h`.
- Tests: `tests/test-verify.c`, `tests/test-disc-assemble.c`, `tests/test-import-disc.c`, a fuzz seed under `tests/fuzz/corpus/fuzz-verify-evidence/`.
- Specs: import, worker-protocol.
- Documents: `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/23-troubleshoot-by-symptom.md`, `deploy/README.md`, `openspec/project.md`.
