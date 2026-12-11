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

The choice is made once the run holds the series (`set_owner()`: one running
import for each module and owner), in `choose_place()`, so that no other run
of an import of the series places or records files between the choice and
the placing. Before that point the run checks the series' library folder only
(the read-only storage check, the root checks, the `import.decide` plugins,
which are told the series' library folder as before). No lock is added: the
write guard of the chosen disk and the read guard of the download are taken
after the choice, in the order `take_guards()` always used, and a fallback
from another disk releases both before it takes the series' library
folder's.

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

The owner reads the present video files of the series in the order of their
library file ids, at most 20000 (one more is read to know there are more: the
import then says "at least"), and groups them by library folder and top-level
folder (the first name of the file's stored path, split on every slash). A
file with no folder of its own (directly in the library folder) makes no
group.

A group is not a candidate when the top-level folder is shared (a present file
under it is linked to another series or to a movie, or identification linked
a unit under it, or the folder itself, to another title), or when its name
carries an identifier of another title: a TVDB, TMDb or IMDb identifier
(`axis_identify_name_ids()`) of a scheme the series has, with another value.

Among the candidates: the one with the most files; on a tie, the one whose
name is not in Axis's own form when exactly one of the tied is not (Axis's own
form: the name Axis gives the series' folder under any of the three layouts);
then the one whose newest file (modification time) is newest; then the
lowest library folder id; then the first name byte-wise.

The candidates are put in that order, and the first whose name can be used is
chosen. A name can be used when its recorded stored form decodes byte for
byte (`axis_library_name_decode()`), is valid UTF-8, holds no slash, is at
most 255 bytes and is not `.` or `..`; `axis_import_folder_name_problem()`
gives each refusal its own words.

No candidate chosen: Axis's own name, as before; the import says why when the
series had files, from the first candidate (its name) or, with none, the
group with the most files (shared, another title's identifier), or the loose
files. When that group is the folder Axis names in the series' library
folder, shared with another title, the files go there as before, and the
sentence says that it also holds files of another title.

Season folder: the folders directly in the chosen folder that hold present
files of that season and whose name Axis reads as that season
(`axis_identify_season_folder()`: `Season 2`, `Season 02`, `S02`, `Series 2`,
`Specials` for season 0). One: it. Several: the one with the most files of the
season; on a tie Axis's `Season NN` when it is one of them, else the first
name byte-wise. None: Axis's `Season NN`, made in the chosen folder.

The file name stays the name Axis gives it.

## The checks (in the core)

The owner hands the core the library folder and the stored name
(`AxisImportTarget.folder_root_id`, `folder`, `folder_seasons`, counts,
`folder_capped`, and `folder_refused`, `folder_shared_root_id` and
`folder_shared` when it found files but no usable folder). The core
(`choose_place()`), once the run holds the series:

1. An earlier run of the import placed or recorded a file (an
   `import_file` row with `dest_dir` and a step, a temporary name included,
   or a library file): the import is anchored. Its library folder
   (`import.root_id`) and the top-level folder of that row are used, the
   owner is asked for that folder's season folders and counts only (the
   folder pinned on entry to `own_folder()`), and the season folder a row of
   the import already has for a season is kept (`Run.season_dirs`). None of
   the checks of step 3 apply: a disk that is read-only or offline makes the
   import wait for it (the run's own guards) rather than place a second copy
   elsewhere. A library folder Axis does not know any more, or a recorded
   name that cannot be used, blocks the import (`no_root`, `bad_name`). The
   look at the earlier runs comes before every other question of the
   function, so that an import with files placed is always anchored; a failed
   lookup of the series' library folder (other than "there is none") or of
   the download's size fails the run, to be retried, and never decides the
   folder. The `no_root` sentence says what is true: removing a library folder
   clears the import's `root_id` and adding it again gives a new one, so the
   import is dismissed, and the files its earlier run placed are still on the
   disk.
2. Not anchored: the owner's choice. Same library folder as the series':
   adopted after `folder_refusal()` (step 4).
3. Another library folder: adopted only when (`elsewhere_refusal()`)
   - Axis knows it, it is a library folder for TV, and its disk can be
     written now (a write guard is taken and released: not offline, not
     mounted read-only, known);
   - it would not turn a rename or a hard link into a copy (the download is on
     the series' library folder's disk and the folder is on another);
   - the download is not inside it (or holding it);
   - when the file would be copied there, the disk has room for the download
     and the free-space floor (`download_need()`: the client's size, else
     the download's video and subtitle files measured under a read guard;
     neither: not adopted, said);
   and step 4.
4. The folder is still a folder (`folder_refusal()`: `fstatat()` with
   `AT_SYMLINK_NOFOLLOW` under a read guard): gone (the next scan marks its
   files missing) or a symbolic link now, it is not used, and is never made
   again.

   Otherwise: Axis's own folder in the series' library folder, and one
   sentence why.

`root_settled()` writes the import's library folder (`import.root_id`) only
when it is not anchored, and its UPDATE adds the guard `NOT EXISTS (an
import_file row with dest_dir and a step or a library file)` (one shared
definition with the look at the earlier runs), so that the files an earlier
run placed and did not record are always looked for in their own library
folder whatever the code does. `set_owner()` sets it for a series to the
series' library folder only when it is NULL and nothing is placed, in the same
UPDATE that makes the import running, so that `import.started` carries a
library on the first run as before; when the folder chosen is in another
library folder, that event shows the series' library folder (the one at the
start), as `import.decide` does.

When `choose_mode()` finds no room for the copy into an adopted folder on
another disk (the size known was too small), and nothing of the import is
placed yet (`elsewhere_full()`), the run releases its guards, takes the
series' library folder instead, says why, and chooses the mode again; with
something placed, it waits for room as before.

What the import placed is said in one sentence (`Run.place_note`), put
before the import's other notes in its reason text and in the history text
`finish_units()` hands the owner's `note()`, only when at least one file was
imported. Nothing is said when the files go to the folder Axis names because
the series had no file on disk, or when the folder used is the one Axis names
in the series' library folder and the series has no files elsewhere.

## Sentences

- "Imported into the series' own folder Harbour Lights, where its other
  episodes are."
- "Imported into the series' own folder Harbour Lights, which holds 2 of its
  3 episode files on disk; the others are in 1 other place."
- Past the cap: "..., which holds at least N of its more than M episode files
  on disk."
- With another library folder: "... own folder Harbour Lights in R (not in S,
  the series' library folder), ..."
- Fallbacks: "Imported into Axis's own folder for the series, F: REASON." (no
  usable folder: shared, another title's identifier, loose files, a name that
  cannot be used, a folder gone or a symbolic link) and "Imported into Axis's
  own folder for the series, F, in S, not into the series' folder Harbour
  Lights in R: REASON." (the other disk cannot take it: read-only, offline,
  unknown, not for TV, full, the size unknown, a copy instead of a rename or a
  hard link, the download inside it, the folder gone or a link).
- The folder Axis names, shared: "Imported into Axis's own folder for the
  series, F, where its other episode files are; that folder also holds files
  of another title, which may be linked to the wrong title: look at them."
- Anchored: "Imported into the series' folder X[ in R (not in S, the series'
  library folder)], where an earlier run of this import began placing its
  files." and, when the series has files elsewhere, "Imported into Axis's own
  folder for the series, F, in S, where an earlier run of this import began
  placing its files."

## What is not done

Nothing already in the library is moved; the series already split stay
split. A one-time merge is a separate, reviewed step.
