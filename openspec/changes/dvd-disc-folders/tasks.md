# Tasks

## 1. A disc's information files

- [x] 1.1 `src/disc/axis-disc-ifo.c`: the video manager and a title set read strictly from bytes, every count bounded, nothing read outside the buffer.
- [x] 1.2 `src/disc/axis-disc.c`: names of a DVD's files, a Blu-ray index and disc images; a folder read through a descriptor (the backup file when the file cannot be read); a disc's titles with their time, cells, chapters, streams and languages; what cannot be assembled; scrambling by the packs' PES bits.
- [x] 1.3 `src/disc/axis-disc-lang.c`: ISO 639-1 to 639-2 (bibliographic), names, the two forms counted as one.
- [x] 1.4 `tests/fuzz/fuzz-disc-ifo.c` and its seeds; run for 60 seconds (138,842 runs, no crash).
- [x] 1.5 `tests/axis-test-dvd.c`: made-up discs (information files libdvdread accepts; VOBs by ffmpeg's DVD muxer, split into parts), with angles, several chains, interleaved cells, scrambling bits and a claimed time; `tests/tools/axis-make-dvd.c` writes one and the fuzz seeds.
- [x] 1.6 `tests/test-disc.c`: names, times, languages, one title and its variants, a short part, every prefix and 3,000 random changes of both files, lying counts, scrambled packs, folders made with ffmpeg (scrambled, damaged, a missing part, a link).

## 2. Assembly and its checks

- [x] 2.1 `src/disc/axis-disc-assemble.c`: the plan and its check; the DVD reader's and the cells' vectors; the feeder, with the audio fragment taken out at each jump; the DVD reader that fails, crashes or reads nothing falls back to the cells.
- [x] 2.2 The measurements (ffprobe, the full decode) and the six numbered checks; a check switched off in tests.
- [x] 2.3 `tests/test-disc-assemble.c`: the vectors, the plan's check, the judge on figures; a title from its cells, a second title starting inside the VOBs, a wrong length (check 2, and passing with it switched off), a stream the VOBs do not have, the DVD reader's fallback; the DVD reader where the machine's ffmpeg has it.

## 3. The import

- [x] 3.1 `0097_disc_folders.sql` (provisional; wants 0098): `import.discs`, `import_disc_title`, the actions `disc_title` and `disc_here`; `data/schema-manifest.txt` written again.
- [x] 3.2 The walk's entries grouped into discs before the probe; no VOB probed; the discs kept for the page.
- [x] 3.3 The decision: a disc's files folded; the assembled file recognised (DVD, its name not judged); a title by the runtime rule or a person's choice; encrypted, unreadable and refused titles blocked; a VOB chosen as the film refused; Blu-ray folders and images; a series' disc.
- [x] 3.4 A title advanced: to a worker (the work area made first), to this server when asked and allowed, or blocked saying what to mount; a job that failed; the checks judged; a passed file moved beside the disc folder with its names recorded first, and found again by a run taken up again; two rounds in one run.
- [x] 3.5 The job on this server (`import.disc`), and the actions: choose a title, choose a series' titles, (assemble on this server: no longer a click, see 9.1); Retry assembles a failed title again.
- [x] 3.6 `tests/test-import-disc.c`: one title with no worker, several then chosen, none, one of several by the runtime, a multi-angle title, a VOB chosen, a Blu-ray folder and an image, a series' decision, this server's way end to end (the disc folder byte for byte as it was), a failed check that holds the import and passes with the check switched off, an encrypted disc, a real axis-worker end to end.

## 4. The worker

- [x] 4.1 `disc.assemble`: its description and result read strictly; claim and complete hooks; the remote kind registered.
- [x] 4.2 `axis-worker`: the volume proved, the folder opened beneath it, the parts by their stamps, the output in the work area, measured through its anchor, removed when not taken.
- [x] 4.3 `axis_storage_open_dir_beneath()`; the `disc-` names in the work area, accounted for by the conversions' tidy job.

## 5. The page

- [x] 5.1 The disc as one line of the files table, its files folded under it; a disc's VOB never offered as the file to import.
- [x] 5.2 The disc's card: its titles (length, parts, chapters, audio and subtitles, why one cannot be assembled), the choice (one title for a movie, ticks for a series), where each title is, its numbered checks, and after the import the sentence about conversion profiles and interlaced pictures.

## 6. Documents

- [x] 6.1 `openspec/project.md`: capabilities, the import's limits, the roadmap.
- [x] 6.2 `docs/05-imports-leftovers-and-cleanup-jobs.md` and `docs/23-troubleshoot-by-symptom.md`.

## 7. The review's fixes (2026-12-01; `axis-worker/reviews/disc-folders-review.md`)

- [x] 7.1 A worker's word is not taken: its result carries its digests of the file; the title waits in `checking` for `import.disc.check` on this server, which binds the file it reads in the work area (by the name it gave the job) to them and measures it itself (ffprobe always; the decode where `convert.checks_where` says); the move into the download takes only the file as it was checked.
- [x] 7.2 LPCM's first access unit pointer counts its three header bytes; the frame an audio stream begins before a jump (or before a title ends inside the VOBs) is taken out too.
- [x] 7.3 The picture size from the attributes' picture size bits.
- [x] 7.4 ffmpeg's DVD reader is given a private folder of the information files' bytes the daemon read (by SHA-256) and links to the parts' descriptors, never the disc folder; a link among a disc's files refuses the disc; the probe runner passes more descriptors.
- [x] 7.5 The DVD reader's model of a title's subtitles and chapters (`dvd_subtitles`, `dvd_chapters`), checked against ffmpeg 7.1.5's reader on made-up discs; its file judged by it, and on any disagreement the cells' way runs instead.
- [x] 7.6 Dismissing an import, assigning it elsewhere or deleting its download stops its titles (jobs cancelled, titles failed, outputs removed); the tidy job counts a title's output only while its import is open.
- [x] 7.7 Only workers that would take the title now are counted (connected, not paused, `disc.assemble` in their last claim: `worker.kinds`); a title unclaimed for half an hour with none connected is given up.
- [x] 7.8 Names of the import, title and row, never over a file; a file with such a name that is no placed title of the import is left alone.
- [x] 7.9 Beyond 16 DVD folders the import is blocked as "too many disc folders", and no VOB of any is a candidate.
- [x] 7.10 A title table whose last byte is 0 read as libdvdread reads it; a folder with only `VIDEO_TS.BUP` is a disc.
- [x] 7.11 A film's choice made again after a title was placed; the plan checked when the disc is read; this server's assembly checks there is room; a job claimed again gets an output name of its own; a failed move keeps the checked file; the page folds a disc's files by whole folder names.
- [x] 7.12 Tests: each of the above, each seen to fail without its fix; LPCM, 704 and 352x288 pictures, a jump in a title; the DVD reader through a stand-in that finds files as libdvdread does; the fuzz target drives plans; the worker fuzz seeds written again. Fuzz target run for 60 seconds (252,153 runs, no crash).

## 8. Next slice (not built)

- [ ] 8.1 Library folders: a `VIDEO_TS` folder in a library folder shown as one item on the title's page and in Identify.
- [ ] 8.2 Assembling it into one file that replaces the folder after the same checks, through the recorded disk steps, the folder to the recycle area.
- [ ] 8.3 The cells' way: the clock made continuous at a cell where it starts again (every SCR, PTS and DTS after it moved by the navigation packs' VOBU_E_PTM and VOBU_S_PTM, as libdvdnav joins cells), so that ffmpeg corrects nothing: no frame on the timestamp before it, no gap left by a title with two sound streams. Wants a real disc to prove it.

## 9. Owner's decision of 2026-12-01

- [x] 9.1 Owner's decision of 2026-12-01: with no capable worker, this server assembles by itself unless `convert.checks_where` is `worker_only` (blocked then); the half-hour give-up follows the same rule; the button, its action and `axis_import_disc_here()` removed; tests and guide pages changed. No migration.

## 10. The first real disc (2026-12-01; design, "Equal timestamps at a join")

- [x] 10.1 `axis_verify_equal_dts_line()` and `axis_verify_errors_classify()`: the null muxer's line about a timestamp equal to the one before, read whole and strictly; the decode's standard error counted, the rest's bytes and text kept, standard error that was cut counting nothing.
- [x] 10.2 The decode with `-v repeat+error`, every line on its own; `AxisVerifyRun.equal_dts` and `.other_bytes`; the rest is what the decode said.
- [x] 10.3 `axis_verify_judge_decode()`; check 3 with `AXIS_DISC_DECODE_EQUAL_DTS_MAX` (64), its sentence counting them; a conversion's check 5 allows none, word for word.
- [x] 10.4 The disc evidence's decode run with `equal_dts` and `other_bytes`, both or neither, only when there were such lines; the reader refuses a count that does not fit.
- [x] 10.5 Tests: the line and the count (`/verify/equal-dts`), check 3 on figures and the protocol (`/disc-assemble/judge-figures`, `/disc-assemble/proto`), a made-up disc whose clock starts again (`spec.restart`; `/disc-assemble/cells/clock-restart`, failing with check 3 judged strictly; `/import-disc/assemble/here-clock-restart`), a worker's decode judged here (`/import-disc/worker/decode-equal-timestamps`).
- [x] 10.6 `fuzz-verify-evidence` counts a decode's standard error, `fuzz-worker-request` holds a disc result's count to what it can be; 60 seconds each (2,828,391 and 2,740,645 runs, no crash).
- [x] 10.7 The design, the import and worker-protocol specs, `openspec/project.md`, `docs/05-imports-leftovers-and-cleanup-jobs.md` and `docs/23-troubleshoot-by-symptom.md`.

## 11. Equal timestamps: the review's fixes (2026-12-01; review `disc-equal-dts-review.md`)

- [x] 11.1 (M1) The count kept with the library file: migration 0100, `library_file.equal_dts`, written when the import links a film's or an episode's file that is a placed title (from the title's evidence), NULL for any other file it links there; kept by a scan that finds the file again or moved, cleared by one that finds other content at its path, by the import's index of other content and by a conversion's placement; the schema manifest written again.
- [x] 11.2 (M1) The estimator's reason `repeated_timestamps` ("Repeated timestamps from a DVD"), after pinned (`AxisEstimateIndex.equal_dts`, read by the one loader), so that a run's list, a standing run's pick-up, the gate "eligible" of a conversion or trial asked for by hand, a worker's claim and check 9, the savings estimates and the sample measurement all leave the file out with it; the import's page says why instead of suggesting a conversion. The conversion check is not loosened.
- [x] 11.3 (L1) `axis_disc_decode_equal_dts_bound()`: lines allowed only in a file the cells' way made of a title of two cells or more, 16 for each join and decoded stream, 64 in all; check 3's sentence names the bound, and says why none is allowed for the DVD reader's file or a title of one cell.
- [x] 11.4 (L2) The reader holds a worker's count to 105 to 160 bytes a line (`AXIS_VERIFY_EQUAL_DTS_LINE_MAX`, by a static assertion) and, with nothing else said, to text that begins as such a line (`axis_verify_said_equal_dts()`).
- [x] 11.5 (L3) Only a DVD title's measurement quotes what the decode said besides those lines (`AxisVerifyTools.said_others`, `axis_verify_run_said()`), trimmed, and all of it when the rest is blank; a conversion's check 5 quotes all of it, word for word as before.
- [x] 11.6 (L4) A worker whose result with a count an earlier daemon refuses says in its log that the daemon is to be updated first; the deployment guide's upgrade order says so. The other way round, check 3 on a decode that said such lines without counting them (a worker of an earlier release) says that the worker is to be updated.
- [x] 11.7 (L5) The symptom row for check 3 covers a line that ends in the same number twice and is not counted (a worker of an earlier release).
- [x] 11.8 (L6) Tests: `/verify/measure-said` (the measurement's `said` through the runner, for check 3 and for check 5), the test helpers through `axis_verify_run_said()`; `/disc-assemble/cells/clock-restart` and `/import-disc/assemble/here-clock-restart` fail when ffmpeg says nothing at the join; the bound on figures (`/disc-assemble/judge-figures`) and the reader's new refusals; `/conversion-runs/list/repeated-timestamps`, `/conversion-runs/standing/repeated-timestamps`, the import end to end (`/import-disc/worker/decode-equal-timestamps`, `/import-disc/assemble/here-clock-restart`: the count with the library file and a run that leaves it out), `/web/imports/disc/conversion-hint`; `/estimate/each-reason` and the generated profiles' property; `fuzz-verify-evidence` counts the lines again on its own, `fuzz-worker-request` holds the count to the longest line and the text, `fuzz-estimate` sets the count. 60 seconds each: 3,395,612 runs (`fuzz-estimate`), 2,973,414 (`fuzz-verify-evidence`), 3,742,208 (`fuzz-worker-request`), no crash.
- [x] 11.9 (I1) The runner records whether it read standard error to its end (`AxisProbeRunResult.errors_ended`); a decode whose end was not read counts nothing.
- [x] 11.10 The design ("Equal timestamps at a join": the rule, the bound, who counts, after the import; "Shrinking it"), the import, worker-protocol and space-estimate spec deltas, `openspec/project.md`, the guide's pages 05 and 23, and the deployment guide.
