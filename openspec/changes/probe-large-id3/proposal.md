# Read MP3s whose ID3v2 tag fills ffmpeg's guessing window

## Why

An MP3 that plays everywhere was recorded as **Could not be read: ffprobe could not read the file: Invalid argument.** Its ID3v2.3 tag, mostly a large cover picture, ended 1,454 bytes before the end of the first megabyte. ffmpeg guesses a container from that megabyte and skips the tag to do so, so it guessed from the 1,454 bytes of audio left. MP3 scored low on so little, a chance pattern in the audio scored higher as raw H.263 video, and the format whitelist refused H.263 (error -22). With `-f mp3` the same ffprobe read the file whole, both its picture and its sound, and its length.

Measured with ffprobe 7.1.6 (the image's) and 9.0.3 on generated files: the fault comes from the bytes after the tag, not from the tag, and both versions fail in the same way. The guess can be worse than a refusal. An ordinary MP3 made by ffmpeg itself (192 kbit/s, a cover of 1 MiB written by ffmpeg into its tag, which ends 934 bytes before the end of the megabyte) is guessed as raw VVC video, which the whitelist allows, by both versions. Axis recorded it as read: container `vvc`, one video stream, no sound and no length.

## What changes

- **The probe names the demuxer of a tagged audio file.** Before ffprobe runs, the probe reads the start of the file through the descriptor it hands to ffprobe (pread, never by name, its offset left where it was). When the file starts with a valid ID3v2 tag, and after at most four such tags and less than 4 KiB of zero padding the first bytes are two MPEG audio frame headers of the same stream, one frame apart, FLAC's `fLaC` with its STREAMINFO header, or two ADTS headers of the same stream, one frame apart, the command names the demuxer (`-f mp3`, `-f flac`, `-f aac`), as ffmpeg names it when it guesses right. Only a demuxer on the whitelist is named.
- **Every such file, not only those with large tags.** One rule that does not depend on how one ffmpeg weighs its guesses. Measured field by field on generated files, naming the demuxer changes nothing that Axis stores for an ordinary MP3, FLAC or AAC file, in both ffmpeg versions.
- **Bounded.** At most ten reads of at most 4 KiB, into one buffer on the stack, whatever the tag's size says. A tag's size is checked against the file's size and only ever added to an offset. A file without a tag, a tag that says it is larger than the file, more than four tags, or anything else after the tag is probed exactly as before.
- **One place.** The rule is in the command of the probe: the library's probe, an import's check of a download (films and music), music recognition, the description of a file for a conversion (its source, its sample and its output), and the check of a DVD title's assembled file.
- **Probed again.** Migration `20261226221014_probe_tagged_audio_again.sql` marks as changed every present audio file whose stored probe failed with exactly "ffprobe could not read the file: Invalid argument.", or was stored as read with no sound stream, as **Read this file again** does, and lets go of a probe it had put off. The background probe reads each once more. The stored record stays until then. The probe's version is not raised: that would read every file again. An audio file recorded with no sound stream is wrong whatever the cause, so reading such files once more costs little.

## What does not change

- A file that does not start with an ID3v2 tag. A Matroska, MP4 or AVI file never does, so videos are probed as before. The migration leaves videos alone: their failure has another cause, and the new rule would not change what is read.
- The sentence of the failure. ffprobe's report gives the same code (-22) and words ("Invalid argument") for a guess the whitelist refused and for an option or a file it could not open; only its standard error says "Format not on whitelist". Axis does not read ffprobe's prose to tell them apart.
- How ffmpeg reads the source of a conversion (`src/transcode/axis-convert-plan.c` and the checks that run ffmpeg on the source): it guesses as before.

## Impact

- Capability: `media-probe`.
- Code: `src/probe/axis-probe-sniff.c` and `.h` (new), `axis-probe-model.c` and `.h` (`axis_probe_format_listed()`, `axis_probe_tool_argv()` takes the demuxer), `axis-probe.c`, `axis-probe-private.h`, `axis-probe-job.c`, `axis-probe-describe.c`, `axis-probe.h` (`AxisProbeTuning.guess_format`, for tests); `src/disc/axis-disc-assemble.c`; `Makefile`.
- Migration: `data/migrations/20261226221014_probe_tagged_audio_again.sql`.
- Tests: `tests/test-probe-sniff.c` (new), `tests/test-probe-job.c`; `tests/axis-test-media.c` (`axis_test_media_write_id3v2()`, `axis_test_media_plant_h263()`, the clips `bare320.mp3`, `bare192.mp3` and `tone.aac`); `tests/fuzz/fuzz-probe-sniff.c` and its seeds.
- Risk: a named demuxer reads a file that ffmpeg would have guessed otherwise. The rule names one only after a valid tag and two consistent headers of one stream, a frame apart, which no other container starts with.
