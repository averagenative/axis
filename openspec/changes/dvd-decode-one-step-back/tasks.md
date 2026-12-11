# Tasks

## 1. The rule

- [x] 1.1 `axis_verify_equal_dts_line()` (`src/transcode/axis-verify-judge.c`): a line whose first number is the second, or exactly one more than it, written so that nothing overflows at the ends of 64 bits; everything else about the line read as strictly as before. The bounds of a line's length are unchanged (a step back is no longer than an equal pair).
- [x] 1.2 The sentences of `axis_verify_judge_decode()`: "a decoded frame's timestamp is the same as the one before it or one step earlier", in the pass, the count over the bound, and the count beside another line; `axis_verify_judge_whole()` (allowance 0) unchanged.
- [x] 1.3 Check 3's note for a title of one cell or a file of ffmpeg's DVD reader (`src/disc/axis-disc-assemble.c`); the documentation of the functions, the bound and `AxisVerifyRun.equal_dts` (`src/transcode/axis-verify.h`, `src/disc/axis-disc-assemble.h`).
- [x] 1.4 The words elsewhere: the eligibility reason's description (`src/transcode/axis-estimate-eligibility.c`), the import page's note (`src/web/axis-web-imports-pages.c`), the worker's log line (`clients/worker/axis-worker-run.c`).

## 2. Tests

- [x] 2.1 `tests/test-verify.c`: one step back taken (at the ends of 64 bits too), two steps back, forward, and the ends of 64 bits against each other refused; one count for both kinds in the classification; the judge's sentences, the bound shared by both kinds, a conversion's check 5 still refusing them; measured through the runner.
- [x] 2.2 `tests/test-disc-assemble.c`: a title of two cells passes with lines one step back among equal ones and counts them together; two steps back and forward fail with the line quoted; a step back is not allowed in a title of one cell; the bound, then one more, with both kinds.
- [x] 2.3 `tests/test-import-disc.c`: a worker's decode with a timestamp two steps back fails check 3 (it was one step back before this change); one with three equal lines and one a step back is imported with the count of four kept by the library file; one line over the bound, both kinds, fails.
- [x] 2.4 A fuzz seed for `fuzz-verify-evidence` with lines one and two steps back at the ends of 64 bits.

## 3. Documents

- [x] 3.1 `docs/05-imports-leftovers-and-cleanup-jobs.md` (The checks; What Axis does not do with discs), `docs/23-troubleshoot-by-symptom.md`, `deploy/README.md` (Upgrade order), `openspec/project.md` (Known limits).
