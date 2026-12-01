# Design: DVD disc folders

## What ffmpeg can do here

ffmpeg 7.0 added a DVD reader, the `dvdvideo` demuxer, built only with libdvdnav and libdvdread. On 2026-11-30:

- The image (`ghcr.io/averagenative/axis:0.1.0-rc3`, Debian 13's ffmpeg 7.1.5) has it (`--enable-libdvdnav --enable-libdvdread`; libdvdread without libdvdcss, so it reads no encrypted disc).
- The development machine's ffmpeg (Fedora's 8.1.3) does not.

So both ways are built, and the tests run the second everywhere. Run against the image with `podman run`, the DVD reader read the made-up discs' information files (three streams, the languages `eng` and `fre`, two chapters, 6.000 s), but no packet: libdvdnav follows the navigation packs (DSI), and ffmpeg's DVD muxer, which makes the test discs' VOBs, writes them empty. ffmpeg 7.1 then ends with status 0 and a file of headers only. A made-up disc without menu tables (no `PGCI_UT`) crashed the image's ffprobe (signal 11) inside libdvdnav. Both shaped the design: the DVD reader's result is taken only when it ran to its end and wrote at least a hundredth of the title's bytes (64 KiB at least); otherwise, crash included, the title is assembled again from its cells, and the evidence says so. No crash of the DVD reader pauses a worker: a malformed folder can cause it.

## Recognition

`axis_import_discs_find()` runs on the walk's entries before the probe:

- a DVD folder is a folder that holds `VIDEO_TS.IFO` (any case), whether it is named `VIDEO_TS` or not; its members are the names of a DVD's files (`VIDEO_TS.IFO/.BUP/.VOB`, `VTS_nn_0.IFO/.BUP/.VOB`, `VTS_nn_m.VOB`), so a stray file beside them is judged as before;
- a Blu-ray folder is the folder that holds `BDMV/index.bdmv`; everything below it is the disc's;
- a disc image is a file named `.iso` or `.img`.

A DVD folder is read through a descriptor of its folder opened beneath the source's guard (`axis_disc_read()`): at most 512 entries, links and anything but regular files not used, each information file at most 8 MiB, the backup when the file cannot be read.

## The information files

`src/disc/axis-disc-ifo.c` reads the layout libdvdread reads (`ifo_types.h`): the manager's title list (`TT_SRPT`: angles, chapters, the set and the title's number in it, whether it is one sequential chain), and each set's parts of titles (`VTS_PTT_SRPT`), program chains (`VTS_PGCIT`: playing time, audio and subpicture control, palette, program map, cell playback and cell position) and stream attributes. Every table is looked for inside the bytes given, every count bounded by the room its entries take there and by the format's limits (99 titles, 999 chains, 255 cells and programs, 8 audio and 32 subpicture streams), and a value that does not fit makes the part it belongs to unreadable, never a read outside the buffer. `tests/fuzz/fuzz-disc-ifo.c` reads arbitrary bytes through every function.

A title (`axis_disc_build()`): its first part of title names its chain; a part of another chain, or the manager's "not one sequential chain" flag, means several chains. Its playing time is the chain's (the sum of its cells' when the chain's is not a valid time). Its ranges are its cells' first and last sectors, in order. Its chapters start at the entry cell of each part's program. Its streams are those the chain plays (the control words' "present" bit), each with its id in the VOBs as ffmpeg's MPEG-PS reader numbers it (AC-3 `0x80+n`, DTS `0x88+n`, LPCM `0xA0+n`, MPEG audio `0x1C0+n`, subpictures `0x20+n`, the wide-screen number for a 16:9 picture) and its language as ISO 639-2, bibliographic, as ffmpeg writes it.

Refused, each with a sentence: several angles (or an angle block among its cells), several chains, interleaved cells (seamless branching), an audio stream of a kind Axis does not know, sectors that the folder's parts do not hold.

Scrambling: 64 packs at the start, the middle and the end of each set's first two title VOBs; a set is scrambled when at least four video or audio packets have PES scrambling bits set and they are at least 5 percent of those seen. A decrypted copy has every bit clear (libdvdcss clears them as it decrypts). The information files say nothing about CSS.

## The import's judgement

Pure, in `axis-import-decide.c`:

- A disc's files carry the reason `disc` and are never candidates.
- A file of the download whose path and inode are those of a placed title (`import_disc_title`) is that title's assembled file (`AxisImportFound.assembled`): it is a candidate, the other videos are left, and its quality is DVD, "the source from the DVD it was assembled from"; its name is Axis's and is not judged.
- Otherwise a download with a DVD folder is decided by its titles (`disc_pick()`): encrypted, refused; none readable, refused with why; a person's choice (a row with `chosen_by`); else the titles that fit: by the runtime rule when the runtime is known, else those not short beside the longest (20 minutes, or a quarter of the longest: the import's existing rule for "too short"). Exactly one fits: it is the film (refused when it cannot be assembled). Several or none: `disc_choose`.
- A download with only a Blu-ray folder or an image: `disc_unsupported`, with the sentence.
- A series: `disc_series`. A person chooses the titles; once all are placed, the files have no episode in their names, and Assign by hand maps them.

**Which quality.** DVD, not Disc: Disc is a disc image (menus, every title, the disc's structure), which the assembled file no longer is; it is one title's picture and sound copied, which is what DVD names. Since the quality is checked against the profile at the import, a profile that took a "DVDR" release as Disc and does not include DVD blocks the import with its usual, overridable reason.

## Assembly

`src/disc/axis-disc-assemble.c`, in `libaxis-core.a` (the daemon and the worker run the same code).

**The plan** (`AxisDiscPlan`): the title's number, playing time, cells' bytes, ranges, its set's parts with their stamps (size, inode, time to the nanosecond), streams, chapters, picture size, and a time limit (an hour and a minute for each 100 MiB, at most a day). It is kept with the title as JSON and sent to a worker as it is; its reader checks every value and that the ranges fall in the parts.

**The DVD reader's way**: the folder, opened beneath the volume without following a link, is the child's descriptor 3, and the input is `/proc/self/fd/3` (`-f dvdvideo -title N`); streams, chapters and languages come from the disc, the subtitles keep their palette.

**The cells' way**: a thread reads the title's sectors from the parts in the order the cells play and writes them to a socket that is ffmpeg's descriptor 3 (`-f mpeg -fflags +genpts`, `-analyzeduration` 120 s); each stream is mapped by its id, the languages are given (`-metadata:s:a:K language=L`), and the chapters come from a ffmetadata file written in the private scratch directory. At a jump (a title that starts inside the VOBs, or a cell that does not follow the one before), each AC-3, DTS or LPCM stream's first packet begins inside a frame; ffmpeg's reader does not use the packet's "first access unit pointer", and a decoder refuses the fragment. The feeder takes that piece out by the pointer and fills the room with a padding packet (or stuffing in the PES header under six bytes), so the pack stays 2048 bytes. What this way loses against the DVD reader: a cell whose clock starts again is joined by ffmpeg's timestamp correction, not by the disc's navigation; a stream that first appears after two minutes is not found (the assembly then fails, and check 1 says so); the subtitles carry no palette, so players use their own colours.

Both ways copy every stream (`-c copy`) but LPCM, which Matroska does not carry and which becomes FLAC, losslessly; `-avoid_negative_ts make_zero` makes the file start at zero.

**Where it runs.** The import hands a wanted title to a worker that proved the download's disk, is not revoked, and was heard from within a day (`worker_volume`): the daemon makes the work area first (a worker opens it and never makes it), then queues `disc.assemble` on the remote queue with `requires.volumes`. With no such worker, the import is blocked (`disc_no_worker`) and says which disk to mount on a worker; when `convert.checks_where` is not `worker_only`, the page offers "Assemble on this server", which queues `import.disc` on the conversions' queue. Nothing heavy runs on this server unless a person asks for it there.

**How a worker reaches a download.** A worker reaches a volume only through a mount it proves by its marker (the same as library disks). Downloads and library are on one volume in the examples, and then the worker that has the library has the downloads. A download on a disk the worker has not mounted is exactly `disc_no_worker`.

**The worker protocol.** `disc.assemble` is a new kind without a new protocol version: a worker lists the kinds it runs in its register, the daemon hands out only kinds a worker listed, and a daemon that does not know the kind never hands it out; neither side reads a message of it that it cannot. The description is `{"volume", "root", "folder", "output", "plan"}`, the result `{"output", "output_size", "evidence"}`, both read strictly (`axis_disc_work_check()`, a part's name only a title VOB's). The worker proves the volume and that it is mounted read-write, opens the folder beneath it (`axis_storage_open_dir_beneath()`), opens each part in it by name and takes it only with the stamp the daemon recorded, makes the output in the work area under the daemon's name, exclusively, and measures it through its read-only anchor.

**The measurements** (`axis_disc_measure()`): ffprobe's reading of the output (duration, streams with codec, language and picture size, chapters), then the conversions' full decode (check 5's `axis_verify_measure_decode()`).

**The checks** (`axis_disc_judge()`), pure, on the evidence alone, numbered, each with its sentence:

1. It was made to its end (and how: the DVD reader, the cells, or the cells after the DVD reader failed).
2. Its length is the title's within 2 seconds or 0.2 percent, whichever is larger.
3. It decodes whole (the conversions' check 5).
4. One MPEG-1 or MPEG-2 picture of the title's size; the title's audio streams, each of its coding and language; its subtitle streams, each a DVD subtitle with its language.
5. Its chapters are the title's.
6. Its size is 75 to 102 percent of the cells' bytes (40 percent with LPCM, which FLAC makes smaller).

A failed check fails the title (`import_disc_title.state = 'failed'`, its output removed, the reason "failed check N: ..."), and the import is blocked; Retry assembles it again. `axis_disc_test_skip_check()` switches a check off in tests, so that a test is seen to fail without it.

**Into the download.** A title that passed every check is moved from the work area into the folder that holds the disc folder (never into the disc folder; a download that is the disc folder itself is refused), as "DVD title NN (assembled by Axis).mkv": `axis_volume_write_adopt()` to `.axis-partial-<row>`, then `axis_volume_write_publish()`, never over a name. Its names and inode are recorded first (`placing_name`, `placing_temp`, `output_inode`), and a run taken up again looks for it at its final name, its temporary name, then the work area. The run that placed it looks again at once (a second round): the walk finds the file, and the import goes on with it as with any video of a download, by its mode (moved, or hardlinked when torrents seed or `import.take_files` is `hardlink`). A placed file that is gone when the import looks again is assembled again.

**The download after the import.** The assembled file is a derivative, and a person could want to look at it before the disc folder goes. The existing behaviour is kept, and the page says it: the download, with its disc folder, is removed as any imported download is (Settings, Imports).

**The work area.** The name form `disc-<row>-<attempt>.tmp` joins the work area's names (`axis_volume_write_work_name_valid()`, the worker's output names), and the conversions' tidy job counts a name of a queued or assembled title as accounted for, so that it is not removed as a leftover.

**The sandbox.** The sandbox for helper programs is not on this base. The tools run through the probe runner, and `AxisDiscTools.sandbox` is the one field where a profile goes (read access to the disc folder, write access to the scratch directory and the output descriptor).

## Shrinking it

An assembled file is a library file like any other, and conversion runs consider it. The convert plan refuses an interlaced picture and one not known to be progressive (`AXIS_CONVERT_REFUSE_INTERLACED`; eligibility "Interlaced" and "Not known to be progressive"), because conversions do not deinterlace; many DVDs are interlaced (576i, 480i), so many assembled files will be listed as not eligible. No deinterlacing is added here. After a successful assembly the import's page says that a conversion profile can make the file smaller unless its picture is interlaced, with a link to Conversions.

## Library folders: the next slice

Not built here. A disc folder in a library folder (found by a scan or brought over by migration) is still indexed file by file, and Identify sees its VOBs. The next slice: the scanner and Identify group a `VIDEO_TS` folder into one item (the title's page and Identify show "DVD disc folder" with its titles), and an administrator may assemble it into one file, which replaces the folder only after the same checks, through the recorded disk steps (`disk-steps-survive-lost-commits`), the folder going to the recycle area as any replaced file does.

## Considered and not done

- **Importing from the work area directly** rather than moving the checked file into the download. The import's placement, recovery and alignment are keyed on paths below the download, and are its most careful code; a file in the download goes through all of it unchanged.
- **Concatenating whole VOB parts** (the concat protocol). A set's parts can hold several titles; only the title's cells are its, so the feeder reads exactly those sectors.
- **A new protocol version for the kind.** Not needed (above), and it would make every worker wait for an update.
