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
- [x] 3.5 The job on this server (`import.disc`), and the actions: choose a title, choose a series' titles, assemble on this server; Retry assembles a failed title again.
- [x] 3.6 `tests/test-import-disc.c`: one title with no worker, several then chosen, none, one of several by the runtime, a multi-angle title, a VOB chosen, a Blu-ray folder and an image, a series' decision, this server's way end to end (the disc folder byte for byte as it was), a failed check that holds the import and passes with the check switched off, an encrypted disc, a real axis-worker end to end.

## 4. The worker

- [x] 4.1 `disc.assemble`: its description and result read strictly; claim and complete hooks; the remote kind registered.
- [x] 4.2 `axis-worker`: the volume proved, the folder opened beneath it, the parts by their stamps, the output in the work area, measured through its anchor, removed when not taken.
- [x] 4.3 `axis_storage_open_dir_beneath()`; the `disc-` names in the work area, accounted for by the conversions' tidy job.

## 5. The page

- [x] 5.1 The disc as one line of the files table, its files folded under it; a disc's VOB never offered as the file to import.
- [x] 5.2 The disc's card: its titles (length, parts, chapters, audio and subtitles, why one cannot be assembled), the choice (one title for a movie, ticks for a series), where each title is, its numbered checks, "Assemble on this server" when no worker reads the disk and it is allowed, and after the import the sentence about conversion profiles and interlaced pictures.

## 6. Documents

- [x] 6.1 `openspec/project.md`: capabilities, the import's limits, the roadmap.
- [x] 6.2 `docs/05-imports-leftovers-and-cleanup-jobs.md` and `docs/23-troubleshoot-by-symptom.md`.

## 7. Next slice (not built)

- [ ] 7.1 Library folders: a `VIDEO_TS` folder in a library folder shown as one item on the title's page and in Identify.
- [ ] 7.2 Assembling it into one file that replaces the folder after the same checks, through the recorded disk steps, the folder to the recycle area.
