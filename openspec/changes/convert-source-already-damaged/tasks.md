# Tasks

## 1. The measurement

- [x] 1.1 `axis_verify_rest_argv()` and `axis_verify_alone_argv()`: the decode without the copied tracks, with their hashes; one track decoded alone (a subtitle or data track passed through).
- [x] 1.2 `axis_verify_measure_copied()`: made only after a decode that ended by itself, not cleanly, of a plan that copies tracks, not naming the picture's decoder; the original's tracks hashed once.
- [x] 1.3 `axis_verify_alone_said()`: the standard error kept, its timestamp lines counted, the other bytes, the signature; `axis_verify_dts_line()`.

## 2. The judge

- [x] 2.1 `axis_verify_judge_whole_copied()`: the pass with its note, and each reason it gives none; the picture and a limit refused whatever is reported.
- [x] 2.2 The evidence's copied part checked against itself and the plan (`axis_verify_evidence_fits()`, `axis_verify_evidence_complete()`).
- [x] 2.3 `AXIS_CONVERSION_CHECKS_VERSION` 2, no mark, with the reason.

## 3. The record

- [x] 3.1 Migration `20261225123234_conversion_damaged_in_original.sql`; the schema manifest.
- [x] 3.2 The note recorded with the pass and forgotten with it; read with the conversion's record.
- [x] 3.3 The run's file settled done with the code `damaged_in_original` and the note; listed with the skips' reasons, shown apart.

## 4. The worker

- [x] 4.1 The worker makes the second look after its decode, and hashes the original's tracks once.
- [x] 4.2 The optional member `copied` of the check result, written and read strictly.
- [x] 4.3 A refused result with the look is reported again without it, once.

## 5. Pages and API

- [x] 5.1 The conversion's page: **Damaged in the original**.
- [x] 5.2 The run's page: the card **Converted with a track already damaged in the original** and its list page; the help of **Files finished last**.
- [x] 5.3 The API's `reason` of a run's file says what it holds for a file done; `docs/api/` written again.

## 6. Tests and docs

- [x] 6.1 `tests/test-verify.c`: the signature and the timestamp lines, the judge's pass and each refusal, the protocol, and real decodes of a clip with damaged E-AC-3 packets.
- [x] 6.2 `tests/test-conversion.c`: damaged in the original converts and replaces; a clean original damaged by the conversion, other packets and a damaged picture are rejected; on a worker, and without the look as an earlier worker reports.
- [x] 6.3 `tests/test-conversion-runs.c`: three in a row do not pause the run; `tests/test-web-conversion-runs.c` and `tests/test-web-conversions.c`: the pages.
- [x] 6.4 Guide pages 09, 10 and 11.

## 7. Review of pull request 196

- [x] 7.1 Each failing copied track decoded alone to its end, without `-xerror`, in both files, and its packets listed in the same reading (`axis_verify_whole_argv()`, `AxisVerifyList`); each run bounded by the check's time limit, the output cap and a 256 KiB cap on standard error.
- [x] 7.2 The packets' count, sizes, CRCs and times compared with the original's, within one tick of the coarser clock; the timestamp lines' path compared the same way.
- [x] 7.3 The pass tied to the full decode: its signature equal to that of an excused track decoded up to its first error; only a copied sound track excused.
- [x] 7.4 Tests: a limit in the second look, a list not read whole, a track cut short, timestamps moved forward and back, a failing subtitle beside a damaged sound track, a full decode that said more, and honest copies between Matroska and MP4.
- [x] 7.5 Follow-up, done by the change `convert-track-start`: check 6 measured every stream of a Matroska file by the container's duration, so it did not see a copied track that is shorter than the others; it now measures each kept track's own length and its start against the picture by its packets.
