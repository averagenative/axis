# Tasks

## 1. The measurement

- [x] 1.1 `axis_verify_packets_argv()`: one ffprobe run per file listing every packet's stream, times, duration and size, and every stream's kind, `has_b_frames` and clock.
- [x] 1.2 `AxisVerifySpanList`: the list read as it comes, each stream's figures kept, `program` lines passed over, anything else unread; bounded by the plan's time limit, a 4 GiB output cap and the standard error cap.
- [x] 1.3 `axis_verify_measure_packets()`: the picture's count and bytes and every stream's span from the same run, in both files.

## 2. The judge

- [x] 2.1 `axis_verify_judge_spans()`: each kept stream's start against the picture and its own length, with the tolerances of the design and the cap of 49 ms; the last-packet excuse.
- [x] 2.2 The spans checked against each other and the plan (`axis_verify_evidence_fits()`, `axis_verify_evidence_complete()`).
- [x] 2.3 Check 6 judges the spans after the picture's packets, and says so; without spans, says they were not measured.
- [x] 2.4 Check 5's second look: a copied track's last packet at the common duration where the original's is shorter.
- [x] 2.5 `AXIS_CONVERSION_CHECKS_VERSION` 3, with a lenient mark of check 6 before 3 and the reason; no strict mark for check 5.

## 3. The worker

- [x] 3.1 The optional member `spans` of the check result, written and read strictly.
- [x] 3.2 A refused result with `spans` is reported again without it, once, before `copied` is dropped.

## 4. Tests and docs

- [x] 4.1 `tests/test-verify.c`: the judge and each rejection, the list's reading, the protocol, a limit hit and a list not read whole, real conversions moved, cut and honest, and the short last packet.
- [x] 4.2 `tests/test-worker-proto.c`: `spans` round trip and refusals.
- [x] 4.3 `tests/test-conversion.c`: moved and cut tracks rejected by check 6 on a clean and a damaged original, on this server and on a worker; a worker of an earlier release judged as before.
- [x] 4.4 Guide pages 09, 10 and 11.
