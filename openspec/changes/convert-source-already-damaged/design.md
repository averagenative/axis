# Design: check 5's second look at copied tracks

## What "no worse" means

The converted file is no worse than the original for a track that fails to decode when the track's packets are the original's, byte for byte, in the same order. A decoder given the same packets fails in the same places. The proof is the SHA-256 of the track's packet data in both files: ffmpeg's `streamhash` muxer over the converted file's copied tracks (in the same reading as the decode without them), and check 7's measurement of the original's. This is the strongest cheap means the sandboxed helper offers, and it is what check 7 already trusts. A muxing fault that drops, adds, reorders or changes a packet changes the hash. Packet counts and sizes alone could be fooled by a damaged packet of the same size; the error count alone by a different fault that happens to make as many errors.

The hash says nothing of timestamps, and the original's track must fail too. So the second look also decodes each failing copied track alone in both files, to its end, without `-xerror`: with `-xerror` a decode stops at the first error, and a fault after it would go unseen. It compares how each run ended (status and exit code) and a signature of its standard error: the SHA-256 of its lines with every address (`0x...`), stream number (`#0:1`, `stream 1`) and the numbers of a timestamp line taken out. The same fault of the same data in two files then has the same signature, though the track has another number in each. A standard error cut at Axis's cap (256 KiB for a decode to the end), or not read to its end, has no signature and is never excused.

## The packets' times

In the same reading as each decode to the end, the track's packets are copied to ffmpeg's `framecrc` muxer, which writes each packet's timestamps, duration, size and CRC. Both files go through the same copy path as a conversion, so the original is listed as an honest copy of it would be written: a timestamp that goes back is put on the one before, as the conversion's muxer puts it. The converted file cannot hold a timestamp that goes back: the decode without the copied tracks hashes them with `-xerror`, and ffmpeg refuses such a timestamp there. The measuring side keeps the converted file's list, compactly (at most 64 MiB, about four bytes a packet), reads the original's against it as it comes, and reports figures only: each list's packet count, clock and the SHA-256 of its sizes and CRCs, and the largest difference of a timestamp or a duration, counted from each track's first packet, with how many values are known in one file and not in the other. A list that Axis does not read whole (a line it does not know, a second stream, a value out of range, more than 1 GiB) is not listed, and the track is not excused.

The daemon allows one tick of the coarser of the two clocks. A copy onto another clock rounds each value to that clock, by up to half a tick, so two values counted from the first packet are at most a tick apart. Measured with ffmpeg 9 on generated clips: Matroska to Matroska, no difference; MP4 at 1/48000 to Matroska, durations of 21.333 ms written as 21 ms and timestamps within 0.67 ms; E-AC-3 at 44.1 kHz between Matroska and MP4, durations of 34.83 ms written as 34 ms (0.83 ms); MPEG-TS at 1/90000 to Matroska, within a millisecond. A clock that ticks more slowly than every 100 ms is not compared. A copy that loses a packet's duration, or moves a timestamp by more than a tick, is a rejection, which keeps a good original.

## What the full decode said

The second look proves things of each copied track. The pass also has to cover what the full decode itself found. So the converted file's failing track is decoded once more alone, with `-xerror`, as the full decode decodes it, and its standard error is signed with the stream numbers kept. The full decode stops at its first error, so its standard error, signed the same way, has to equal one such track's, with the same status and exit code. Anything more, such as a picture's error, a muxer's complaint about the tracks read together or another track's words, makes them differ, and the file is rejected. This compares two signatures, not the words of one decoder.

## Sound tracks only

The full decode maps the picture and the sound. Only a copied sound track is excused. A copied subtitle or data track that fails alone is a rejection, even where its original fails the same way.

## Timestamps that do not increase

The null muxer's complaint "Application provided invalid, non monotonically increasing dts to muxer in stream N: X >= Y" does not stop a decode, even with `-xerror`, but it is an error line, so check 5 fails on it. On copy, the Matroska muxer may clamp such a timestamp, so the converted file has the complaint less often, or not at all. A copied track whose standard error alone holds nothing but such lines is excused when the original's track alone holds nothing but such lines too, at least as many, and the packets are equal at the same times. Its note says how many times in each file.

## Why the picture is never excused

`[vist#0:N/...]` before a decoder's words names the input picture stream. When the full decode names it, there is no second look (the daemon's judge refuses one a worker reports). When the full decode stopped at a copied track before it reached a picture fault, the decode without the copied tracks finds the fault, and check 5 rejects the file. A copied picture track (a conversion that copies the picture) that fails alone is never excused.

## The worker

The worker measures with the same code (`axis_verify_measure_copied()` in `libaxis-core.a`) and reports figures only: how each run ended, its standard error cleaned and cut, the timestamp lines counted, the other bytes, the signature, the packet lists' figures and the times compared, and the full decode's signature. The daemon checks that the figures agree with each other and with the plan (a look only after a decode that failed, an original's track only where the converted file's failed, the original's tracks hashed when one was decoded) and judges. The member `copied` is optional, so the protocol's version stays 4; the compatibility follows the change `run-projection-orderings-estimates` (not smaller): a daemon of an earlier release refuses the member with 400, and the worker drops the look and reports again, which that daemon judges as before. The worse case of that fallback is a rejection, never a wrong pass.

## No mark

A mark that check 5 was wrongly strict before version 2 would clear every rejection by check 5 judged by version 1, and the trials it cleared would count neither way. Almost all of those rejections are right (a picture fault, a track made anew, a track the conversion damaged), and a mark cannot tell them apart. So the version is raised with no mark, and a trial rejected before for a track damaged in its original is set aside by a person, or the file is converted again.
