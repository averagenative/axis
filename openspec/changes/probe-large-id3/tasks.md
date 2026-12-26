# Tasks

## 1. The rule

- [x] 1.1 `axis_probe_sniff_read()`: the ID3v2 header (versions 2 to 4, the flags each defines, a syncsafe size, version 4's footer), up to four tags, zero padding within a block, then two MPEG audio headers of one stream a frame apart, `fLaC` with STREAMINFO, or two ADTS headers of one stream; bounds as constants.
- [x] 1.2 `axis_probe_sniff_format()`: pread through the descriptor, a regular file only, its offset left.
- [x] 1.3 `axis_probe_format_listed()`, and `axis_probe_tool_argv()` names a listed demuxer only.

## 2. The callers

- [x] 2.1 The probe job (library, import walk, music recognition): the look made once per probe, used for both of its calls.
- [x] 2.2 `axis_probe_describe_fd()` (conversion source, sample and output) and the DVD title's check.
- [x] 2.3 `AxisProbeTuning.guess_format` for tests.

## 3. The record

- [x] 3.1 Migration `20261226221014_probe_tagged_audio_again.sql`: audio files failed with exactly that error, or read with no sound stream, marked changed, their put-off probe let go; the schema manifest.

## 4. Tests

- [x] 4.1 `tests/test-probe-sniff.c`: the rule's cases, hostile tags and their reads, the descriptor, the command, a file near the window through `axis_probe_describe_fd()`, and ffprobe's whole report the same with the demuxer named and guessed.
- [x] 4.2 `tests/test-probe-job.c`: the library's probe of a 1.25 MiB tag, two tags near the window (H.263 after one, an ordinary MP3 after the other) and a tagged FLAC; the stored records the same, field by field, named and guessed; the migration.
- [x] 4.3 `tests/fuzz/fuzz-probe-sniff.c` and its seeds.
- [x] 4.4 Field by field in the image's ffprobe (7.1.6), by hand.
