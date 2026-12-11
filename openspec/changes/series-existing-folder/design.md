# Design: a series' new episodes go into its own folder on disk

## Where the destination is decided

Before this change the series' import placed every episode in
`<the series' library folder>/<the name Axis gives the series>/Season NN/`:

- The owner's `resolve()` (`src/modules/tv/axis-tv-import.c`) sets
  `AxisImportTarget.root_id` to the series' library folder (`series.root_id`).
- The core (`axis_import_run()`, `src/import/axis-import-run.c`) opens that one
  library folder for the whole run (`run.root`), takes the write guard of its
  disk (`take_guards()`), and chooses how files get there (`choose_mode()`: a
  rename or a hard link on the same disk, else a verified copy with the room
  check and the free-space floor).
- `name_unit()` builds the folder, the season folder and the file name with
  `axis_import_names_for()`; `place_unit()` makes the two folders
  (`folder()`, the write layer's `axis_volume_write_mkdir_synced()`) and
  places the file by a rename that never replaces a name; `link_unit()`
  records the folder, the library folder and the disk on the import.

Adopting a folder needs no change to any of these guards: the choice is made
before the core opens the library folder, so every guard of the run applies
to the library folder and disk that were chosen, exactly as before.

## Source of "the series' folders"

The files linked to the series that are present: `series_file` joined to
`library_file` (`state = 'present'`, `kind = 'video'`) in a library folder
for TV. Not identification's linked folders (`library_identity`): those are
what a series on disk that Axis does not manage shows, they are units of
identification rather than the files the series has, and a managed series'
imported files are recorded in `series_file`, not there. Identification's
links are used only to see that a folder is shared with a title that Axis does
not manage.

## The rule (in the owner)

The owner reads every present video file of the series (at most 20000), and
groups them by library folder and top-level folder (the first name of the
file's stored path). A file with no folder of its own (directly in the
library folder) makes no group.

A group is not a candidate when the top-level folder is shared: a present file
under it is linked to another series or to a movie, or identification linked
a unit under it (or the folder itself) to another title.

Among the candidates: the one with the most files; on a tie, the one whose
name is not in Axis's own form when exactly one of the tied is not (Axis's own
form: the name Axis gives the series' folder under any of the three layouts);
then the one whose newest file (modification time) is newest; then the
lowest library folder id; then the first name byte-wise.

No candidate: Axis's own name, as before; the import says why when the series
had files (directly in the library folder, or in a shared folder).

The chosen folder's name is the recorded stored form, decoded byte for byte
(`axis_library_name_decode()`); a name that is not canonical or not valid
UTF-8 is not adopted, and the import says so.

Season folder: the folders directly in the chosen folder that hold present
files of that season and whose name Axis reads as that season
(`axis_identify_season_folder()`: `Season 2`, `Season 02`, `S02`, `Series 2`,
`Specials` for season 0). One: it. Several: the one with the most files of the
season; on a tie Axis's `Season NN` when it is one of them, else the first
name byte-wise. None: Axis's `Season NN`, made in the chosen folder.

The file name stays the name Axis gives it.

## The checks (in the core)

The owner hands the core the library folder and the stored name
(`AxisImportTarget.folder_root_id`, `folder`, `folder_seasons`, counts, and
`folder_refused` when it found files but no usable folder). The core
(`adopt_folder()`), after the read-only storage check and before it opens the
library folder:

1. Same library folder as the series': adopted (same disk, same guards).
2. Another library folder: adopted only when
   - Axis knows it, and its disk can be written now (a write guard is taken
     and released: not offline, not mounted read-only, known);
   - it would not turn a rename or a hard link into a copy (the download is on
     the series' library folder's disk and the folder is on another);
   - the download is not inside it (or holding it);
   - when the file would be copied there, the disk has room for the
     download's recorded size and the free-space floor.
   Otherwise: Axis's own folder in the series' library folder, and one
   sentence why.
3. A run that finds a file of the import in flight (an earlier run of it
   began placing it and did not record it yet: `import_file.step` set,
   `library_file_id` not) keeps the library folder that run used
   (`import.root_id`) and the folder of the file's recorded place
   (`import_file.dest_dir`), so that the run that finishes it looks for it
   where it is:
   - in flight in the very folder chosen now: that folder, without the disk
     checks of step 2, so that a disk that is read-only or offline makes the
     import wait for it (the run's own guards) rather than place a second
     copy elsewhere;
   - in flight in another folder (the folder Axis names, or a folder the
     choice no longer gives): that folder, with Axis's `Season NN` for the
     files not placed yet, and a sentence that says an earlier run began
     placing the files there. A file placed already keeps the place recorded
     for it whatever the names, since recovery and `run_units()` use the
     recorded `dest_dir`.

What the import placed is said in one sentence (`Run.place_note`), put
before the import's other notes in its reason text and in the history text
`finish_units()` hands the owner's `note()`. Nothing is said when the files
go to the folder Axis names because the series had no file on disk, or when
the folder used is the one Axis names in the series' library folder.

## Sentences

- "Imported into the series' own folder Harbour Lights, where its other
  episodes are."
- "Imported into the series' own folder Harbour Lights, which holds 2 of its
  3 episode files on disk; the others are in 1 other place."
- With another library folder: "... own folder Harbour Lights in R (not in S,
  the series' library folder), ..."
- Fallbacks: "Imported into Axis's own folder for the series, F: REASON." (no
  usable folder: shared, loose files, a name that is not valid UTF-8) and
  "Imported into Axis's own folder for the series, F, in S, not into the
  series' folder Harbour Lights in R: REASON." (the other disk cannot take it:
  read-only, offline, unknown, full, a copy instead of a rename or a hard
  link, the download inside it).
- In flight: "Imported into the folder X, in R, where an earlier run of this
  import began placing its files." and "Imported into Axis's own folder for
  the series, F, in S, where an earlier run of this import began placing its
  files."

## What is not done

Nothing already in the library is moved; the series already split stay
split. A one-time merge is a separate, reviewed step.
