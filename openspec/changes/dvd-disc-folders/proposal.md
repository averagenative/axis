# DVD disc folders

Asked for by the owner on 2026-11-30, after a movie's download arrived as a DVD disc folder.

## Why

A download can be a DVD disc folder: `VIDEO_TS.IFO`, `VIDEO_TS.BUP`, `VIDEO_TS.VOB`, `VTS_01_0.IFO`, `.BUP`, `.VOB`, and the title set's parts `VTS_01_1.VOB` to `VTS_01_3.VOB`. The import judged each VOB as a film of its own: the two 1 GiB parts were "candidates", the menu and the last part "too short", and the import was blocked with "The download holds 2 files that could each be the movie; choose the one that is". ffprobe's runtime of a lone VOB is nonsense (one part read 22 minutes, the next 26 hours 15 minutes), because a VOB's timestamps do not start at zero. Choosing one VOB would have imported a quarter of the film.

## What changes

- **A disc is one thing.** An import recognises a DVD disc folder (`VIDEO_TS.IFO` with its title sets, directly or in a `VIDEO_TS` folder, any case), a Blu-ray folder (`BDMV/index.bdmv`) and a disc image (`.iso`, `.img`). A disc's files are folded under it: none is a film of its own, and no VOB is probed. A Blu-ray folder and an image get an honest message and nothing more.
- **A DVD's titles, read from its information files.** A small bounded reader (`src/disc/`) reads `VIDEO_TS.IFO` and each `VTS_nn_0.IFO` (their `.BUP` backups when one cannot be read) without trusting a length or a pointer: each title's playing time, the sectors its cells play in order, its chapters, its audio and subtitle streams with their languages, and whether it can be assembled (not one with several angles, of several program chains, or with interleaved cells). Packs of the title VOBs whose PES scrambling bits are set mean an encrypted disc (CSS), which is refused: Axis does not decrypt, and ships nothing that does.
- **The import's judgement.** For a movie, the title that fits the film's runtime by the existing runtime rule is the film when exactly one does; when several fit (two cuts, a disc of episodes) or none, the import is blocked and its page lists the titles (length, parts, chapters, languages) to choose one, never a VOB. A VOB chosen as the film is refused. For a series, the import is blocked and the page lets a person choose the titles to assemble; once they are assembled, Assign by hand maps each file to its episode.
- **Assembly into one file.** A new job assembles a title into one Matroska file without re-encoding: on a worker that proved the download's disk (`disc.assemble`, a new kind of the worker API), or, with no such worker, on this server by itself when `convert.checks_where` is not `worker_only` (`import.disc`; the owner's decision of 2026-12-01 removed the button that asked for it). With ffmpeg's DVD reader (`dvdvideo`) where the ffmpeg has it, given only the information files Axis read and the parts it opened, its file taken only when it agrees with what that reader makes of the title; otherwise from the title's cells, fed in order. The output is made in the work area of the download's disk and measured; a worker's file is bound to its digests and measured again by this server, which judges six numbered checks (made to its end, its length the title's, a whole decode, its streams and languages, its chapters, a plausible size). Only a file that passed every check is moved, by the volume write layer, into the download beside the disc folder, where the import takes it as any video, as DVD. The disc folder is never changed, and it is removed with the download as any imported download's files are.
- **Library folders.** Not in this change: a disc folder already in a library folder is not shown as one item yet, and not assembled. That is the next slice (see the design).

## What does not change

- How an import of an ordinary download decides, names and places files.
- Conversion eligibility: an assembled DVD file is an ordinary library file. An interlaced one (many DVDs are) is not converted, as before, because conversions do not deinterlace.
- When a download is removed after its import.

## Impact

- Schema: `0097_disc_folders.sql` (provisional number; it wants 0098): `import.discs`, the table `import_disc_title`, `worker.kinds`, two new import actions.
- Code: `src/disc/` (new: the information files, a folder's titles, the assembly and its checks, languages); `src/import/axis-import-disc.c` and `.h` (new), `axis-import-decide.c`, `axis-import-run.c`, `axis-import-walk.c`, `axis-import.c`; `src/api/axis-worker-proto.c` and `axis-worker-api.c` (the kind `disc.assemble`, the kinds of a worker's last claim written down); `src/probe/axis-probe-run.c` (more descriptors passed to a tool); `clients/worker/` (its run); `src/storage/axis-storage-open.c` (a folder opened beneath a volume), `axis-volume-write.c` (the `disc-` work-area names, the daemon's own output there); `src/transcode/axis-conversion-tidy.c` (the work area's accounting); `src/web/axis-web-imports-pages.c`, `axis-web-imports.c`; `src/check/axis-database-check.c`; `src/axisd/main.c`.
- Tests: `tests/test-disc.c`, `tests/test-disc-assemble.c`, `tests/test-import-disc.c`, `tests/fuzz/fuzz-disc-ifo.c`, the generator `tests/axis-test-dvd.c` and the tool `tests/tools/axis-make-dvd.c`.
- Specs: import, worker-protocol, storage-volumes.
- Documents: `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/23-troubleshoot-by-symptom.md`, `openspec/project.md`.
