# Design

## Where the choice is made

The core's part is the one `series-existing-folder` built: `choose_place()` in `src/import/axis-import-run.c` runs for every owner that has `own_folder()`, once the run holds the title (`set_owner()`) and before it opens its library folder (`take_guards()`). `elsewhere_refusal()`, `folder_refusal()`, `root_settled()` and `elsewhere_full()` are shared; they take the title's media type (movies for a film, TV for a series) and say "the movie's" or "the series'". A film's import uses the folder in `name_film()`, which sets the name's folder to the recorded name before the plugins are asked (`import.name`), and `finish()` says the sentence on the import's page (`reason_text`) and in the movie's history.

`set_owner()` records the film's library folder on the import at every run while nothing is placed, as before; `root_settled()` then records the one chosen, and a run with a file placed or recorded keeps it. A film's import without `own_folder()` (an owner that names its folders itself) skips all of it.

## The film's folder (owner)

`own_folder()` in `src/modules/movies/axis-movies-import.c`:

1. Present files. The film's present video files (`movie_file`, `library_file` state `present`, kind `video`), at most 1,000 by id, in any library folder, grouped by library folder and by the folder that holds the file. A group is a candidate when its library folder is one for movies, the folder is directly in it (one name, no `/`), no present file under it is another movie's or a series', identification linked nothing under it to another title, and its name carries no TMDb or IMDb identifier of another value than the film's. Candidates are ordered as a series' folders are; the first whose name can be written exactly is used. With no candidate, the reason of the group with the most files is given ("its file lies directly in the library folder" when the files are all loose).
2. No present file. The newest of: the recycle records of the film's files (`import_recycle` with `owner_module = 'movies'` and the movie's id, written when a person deletes a file from its page or as a duplicate; or with `import_id` of an import of the movie, written when an import replaced its file), and the film's linked files a scan found missing (`library_file` state `suspected` or `missing`). The recycle record says nothing of a file's kind, and an upgrade retires the old file's subtitles with it, so the newest record whose name is a video by the scanner's rule (`axis_file_kind_from_name()`) is taken, from the newest 200. A record's library folder is the deepest one on its volume whose path holds the record's path. With none of those, the newest folder identification linked to the film (`library_identity`, unit `folder`, state `linked`). That folder gets the checks of step 1.

`AxisImportTarget.folder_from` says which of these it was, for the sentences.

## Sentences

- Present: "Imported into the movie's own folder F, the folder of its file on disk." With files elsewhere: "..., which holds N of its M files on disk; the other is in 1 other place."
- Recycled: "..., where its last file was before it went into the recycle folder."
- Missing: "..., where its last file was before a scan found it missing."
- Identified: "..., which identification linked to the movie."
- Another library folder: " in R (not in S, the movie's library folder)" after the folder's name.
- Not used: "Imported into Axis's own folder for the movie, A: REASON." and, for another disk, "Imported into Axis's own folder for the movie, A, in S, not into the movie's folder F in R: REASON."
- Rerun: "Imported into the movie's folder F, where an earlier run of this import began placing its files."

## Where films and series differ, on purpose

- A series' folder is the top folder of the path, at any depth below it; a film's is the folder that holds its file, and only when that folder is directly in the library folder, as the owner's rule says. A film in `Collection/Hearth 1995/` gets the folder Axis names, and the import says why.
- A film with no present file has a last folder (recycle record, missing file, identification); a series always chooses from present files.
- A film's files in a library folder that is not for movies are read, so that the import can say why that folder is not used; a series' are read only in TV library folders.
- A film reads at most 1,000 present files (a film has one or a few), a series 20,000.
- A film has no season folders.

## Limits

- A film whose last file's recycle record has no owner (a record written again after the cleanup took the first one) and no import, and no folder linked by identification, gets the folder Axis names.
- Identification links folders and files; only a folder unit gives a folder.
