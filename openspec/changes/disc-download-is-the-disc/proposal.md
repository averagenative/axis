# A download that is the disc folder itself imports by itself

## Why

A movie's download can be a DVD whose top folder is the disc folder: `VIDEO_TS.IFO`, `VTS_01_0.IFO` and the VOB files are in the download's own folder, with no folder around them. `dvd-disc-folders` assembles and checks such a title, then refuses to place it. It puts an assembled file beside the disc folder, in the download, and never inside the disc folder, and here there is no folder in the download that holds the disc folder. The import ends blocked with `disc_place`: "The download is the disc folder itself: ... Put the disc folder in a folder of its own and retry the import. The checked file waits in the work area; retry the import to move it." A person must then change the download by hand. Such downloads are common, so this must work by itself.

## What changes

- When the download is the disc folder itself, the checked file is not written into the download. It stays in the work area of the download's disk (`.axis-work` at the volume's top), where it was made and checked, and is given the name `disc-<row>-<attempt>.mkv` there (its output's name, `.tmp` replaced by `.mkv`), never over a file.
- The title is then placed, its place recorded as `.axis-work/disc-<row>-<attempt>.mkv`. The import adds that file to what the walk found, as one of the download's videos, and takes it from there like any other: the same write guard, read-only storage, the mode chosen for the import (move, hardlink, verified copy, never a copy when `import.hardlink_policy` is `hardlink_only`), the rename that never replaces a name, and room for a copy above `import.free_space_floor`.
- A run that stopped finds the checked file again under either name and assembles nothing again. An import an earlier release blocked with `disc_place` for this reason, whose checked file waits in the work area, takes that file when a person selects **Retry this import**: its title is still assembled, so it is judged again from what was measured and placed in the work area.
- The import's page and the film's history say in one sentence where the file came from, for example: "The file came from the work area of Disk one: Axis assembled DVD title 1 there from the disc folder that is the download itself, because it writes nothing inside a disc folder." The disc's card says, for that title, "In the work area of the download's disk as disc-12-1.mkv: the download is the disc folder itself, and Axis writes nothing inside a disc folder, so the import takes the file from there."
- The tidy job counts `disc-<row>-<attempt>.mkv` as the import's while the import is open and the title is assembled or placed. After the import, a name left there (a hardlink leaves the work area's name as a second name of the library's file; a verified copy that keeps the source leaves the source) is a leftover of Axis's, removed after the grace time. The library's file stays.
- After the import, the download's folder is deleted with its disc folder, as any imported download's folder is, when the import took every title chosen from that disc folder. Before, after a move, the disc's own VOB files were taken for "a video the import looked at and did not take" and kept the folder (seen on a real server, with the download that is the disc folder itself); with a hardlink, a download that is the disc folder itself held no file of the import to tell it was the folder imported from. The folder step (`axis-import-folder.c`) now counts a file of a DVD disc folder (a DVD's file name, straight in the folder the titles were chosen from) as the title's source when every title chosen from that folder is placed and its file was taken, and says in words of a disc why a disc it took nothing from keeps the folder (a second disc folder, a title not placed or not taken, a Blu-ray folder, a disc image). A folder an earlier release left this way is not looked at again; the Leftovers page lists it.
- The reason of a disc's file says "Part of the download, which is a DVD disc folder" when the download is the disc folder itself (it said "Part of the DVD disc folder the download").
- `axis_volume_write_work_name_valid()` accepts `disc-<1-19 digits>-<1-3 digits>.mkv`. No other name, and no name without the `disc-` prefix, is added.

## Why this design

The task named two designs: import the checked file straight from the work area, or put it beside the download's top folder where Axis may write there.

The second is refused. The folder that holds the download is the download client's folder for Axis, which holds other downloads. A file put there is not part of the download: the walk of the download does not find it, so the import would need a second place to look anyway; it is not removed with the download; and the Leftovers page would list it as a file no import accounts for. Writing into a client's folder outside the download is also a new kind of write that no rule covers today.

The first needs no new place to write and no migration. The work area is already the volume's own place for Axis's files, already written through the write guard, already accounted for by the tidy job, and the checked file is already there. What the import keys on paths below the download (placing, recovery after a crash, alignment of a run taken up again, the removal of a move's source) learns one more kind of path: `.axis-work/disc-<row>-<attempt>.mkv`, relative to the volume's top. No path the walk finds can be one, because the walk passes every hidden name by. The rename to `.mkv` gives the file the extension by which the import knows it as a video and names the film's file.

`dvd-disc-folders` listed "Importing from the work area directly" under "Considered and not done", because placement, recovery and alignment are keyed on paths below the download. This change does it for this one case only, a download that is the disc folder itself, by teaching those places the work-area path. A disc in a folder of its own is placed beside it in the download exactly as before, with the same sentences.

## What does not change

- Axis never writes inside the disc folder. Nothing of the download is deleted or moved by this change: the download's files are left as they are, and removed with the download as before.
- A disc in a folder of its own: placed beside it as "DVD title NN from import I (assembled by Axis, R).mkv", never over a file, with every sentence as it was.
- The checks, the assembly, the worker protocol and its names (`disc-<row>-<attempt>.tmp`), the database, the settings. No migration.

## Impact

- Code: `src/import/axis-import-folder.c` (`disc_folders()`, `disc_part_taken()`, `still_imported_from()`, `moved_identity()`, `disc_kept_why()`), `src/import/axis-import-decide.c` (`disc_member_reason()`), `src/import/axis-import-disc.c` (`place_in_work()`, `axis_import_disc_work_path()`, `axis_import_disc_work_file()`, `axis_import_disc_open_work()`, the sentences), `src/import/axis-import-disc.h`, `src/import/axis-import-private.h`, `src/import/axis-import-run.c` (`add_work_titles()` in `read_source()` and in a run taken up after the film was published, `open_source_of()`, `with_work_note()` in `finish()` and `finish_units()`), `src/import/axis-import-walk.c` (`axis_import_open_found_why()`), `src/import/axis-import-cleanup.c` (`axis_import_moved_sources()`), `src/storage/axis-volume-write.c` and `.h` (the work area's names), `src/transcode/axis-conversion-tidy.c` (`accounted()`), `src/web/axis-web-imports-pages.c` (the disc's card).
- Tests: `tests/test-import-disc.c`, `tests/test-web-imports.c`.
- Specs: import, storage-volumes.
- Documents: `docs/05-imports-leftovers-and-cleanup-jobs.md`, `docs/23-troubleshoot-by-symptom.md`, `openspec/project.md`.
