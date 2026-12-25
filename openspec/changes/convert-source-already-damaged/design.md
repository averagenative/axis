# Design: check 5's second look at copied tracks

## What "no worse" means

The converted file is no worse than the original for a track that fails to decode when the track's packets are the original's, byte for byte, in the same order. A decoder given the same packets fails in the same places. The proof is the SHA-256 of the track's packet data in both files: ffmpeg's `streamhash` muxer over the converted file's copied tracks (in the same reading as the decode without them), and check 7's measurement of the original's. This is the strongest cheap means the sandboxed helper offers, and it is what check 7 already trusts. A muxing fault that drops, adds, reorders or changes a packet changes the hash. Packet counts and sizes alone could be fooled by a damaged packet of the same size; the error count alone by a different fault that happens to make as many errors.

The hash says nothing of timestamps, and the original's track must fail too. So the second look also decodes each failing copied track alone in both files, with `-xerror` as the full decode, and compares how each run ended (status and exit code) and a signature of its standard error: the SHA-256 of its lines with every address (`0x...`), stream number (`#0:1`, `stream 1`) and the numbers of a timestamp line taken out. The same fault of the same data in two files then has the same signature, though the track has another number in each. A standard error cut at Axis's cap, or not read to its end, has no signature and is never excused.

## Timestamps that do not increase

The null muxer's complaint "Application provided invalid, non monotonically increasing dts to muxer in stream N: X >= Y" does not stop a decode, even with `-xerror`, but it is an error line, so check 5 fails on it. On copy, the Matroska muxer may clamp such a timestamp, so the converted file has the complaint less often, or not at all. A copied track whose standard error alone holds nothing but such lines is excused when the original's track alone holds nothing but such lines too, at least as many, and the packets are equal. Its note says how many times in each file.

## Why the picture is never excused

`[vist#0:N/...]` before a decoder's words names the input picture stream. When the full decode names it, there is no second look (the daemon's judge refuses one a worker reports). When the full decode stopped at a copied track before it reached a picture fault, the decode without the copied tracks finds the fault, and check 5 rejects the file. A copied picture track (a conversion that copies the picture) that fails alone is never excused.

## The worker

The worker measures with the same code (`axis_verify_measure_copied()` in `libaxis-core.a`) and reports figures only: how each run ended, its standard error cleaned and cut, the timestamp lines counted, the other bytes, and the signature. The daemon checks that the figures agree with each other and with the plan (a look only after a decode that failed, an original's track only where the converted file's failed, the original's tracks hashed when one was decoded) and judges. The member `copied` is optional, so the protocol's version stays 4; the compatibility follows the change `run-projection-orderings-estimates` (not smaller): a daemon of an earlier release refuses the member with 400, and the worker drops the look and reports again, which that daemon judges as before. The worse case of that fallback is a rejection, never a wrong pass.

## No mark

A mark that check 5 was wrongly strict before version 2 would clear every rejection by check 5 judged by version 1, and the trials it cleared would count neither way. Almost all of those rejections are right (a picture fault, a track made anew, a track the conversion damaged), and a mark cannot tell them apart. So the version is raised with no mark, and a trial rejected before for a track damaged in its original is set aside by a person, or the file is converted again.
