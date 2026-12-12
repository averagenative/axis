## MODIFIED Requirements

### Requirement: Imported files are named so both media servers recognise them
An imported film's file SHALL carry its title, year and provider identifier with its quality and release group, and SHALL be placed in a folder named with its title, year and provider identifier, unless the film has a folder of its own on disk that can be used (see "A film's file goes into its own folder on disk"); then the file SHALL keep the name Axis gives it in that folder. Unsafe characters SHALL be replaced by one documented rule, and every name SHALL be within the filesystem's length limit.

#### Scenario: Name
- **WHEN** a film with no folder on disk is imported with renaming on
- **THEN** its folder is `Title (Year) {tmdb-N}` and its file begins with the same text

#### Scenario: Name in the film's own folder
- **WHEN** a film whose file is in `Hearth 1995 Remastered` is upgraded
- **THEN** the new file is in `Hearth 1995 Remastered`, and its name begins with `Hearth (1995) {tmdb-6001}`

#### Scenario: Very long title
- **WHEN** the full name would exceed the limit
- **THEN** the name is shortened without cutting a character in two and the import succeeds

## ADDED Requirements

### Requirement: A film's file goes into its own folder on disk
A film's import SHALL place its file in the film's own folder on disk when it has one that can be used, and in the folder Axis names only otherwise. The film's own folder SHALL be the folder that holds the film's present video file; with present files in several folders, the one with the most of them, then by the order a series' folders have (the one whose name is not the name Axis gives the film's folder, under any of its layouts, when exactly one of them is not; the one whose newest file is newest; the library folder with the lowest id; the name byte by byte). When the film has no present file, its own folder SHALL be the folder that held its last file: the newest of the recycle records of its video files (a file an import replaced, or one a person deleted) and of its files a scan found missing; with none, the folder identification linked to the film. At most 1,000 of the film's present files SHALL be read, the same ones at every run.

That folder SHALL be used only when it is directly in a library folder for movies (a file directly in a library folder gives no folder), no present file under it is another movie's or a series', identification linked neither it nor anything under it to another title, its name carries no TMDb or IMDb identifier with another value than the film's, and its name is valid UTF-8 and can be written exactly. Folder names SHALL be used as recorded, byte for byte, and never rebuilt. The file SHALL keep the name Axis gives it.

The choice SHALL be made once the run holds the film, and before the import opens its library folder, so that every rule of the import (the write guard, read-only storage and disks, the room and the free-space floor for a copy, a rename or a hard link before a copy, "Never copy", a rename that never replaces a name, one copy for each place) applies to the folder used. A film's own folder in another library folder for movies than the film's SHALL be used only on the terms a series' own folder in another library folder has: its disk can be written now, the download is not on the disk of the film's library folder while that folder is on another, the download is not inside that library folder, and, for a copy, its disk has room for the download and the free-space floor. A folder that is gone SHALL NOT be made again, and one that is a symbolic link now SHALL NOT be used. Otherwise the import SHALL use the folder Axis names, in the film's library folder, and say why.

Once a run of an import has placed or recorded the file, every later run of that import SHALL use the same library folder and folder, whatever the film's files say now; when that library folder cannot be used now, the import SHALL wait, and it SHALL NOT place the file anywhere else.

The import SHALL say in one sentence, on its page and in the movie's history, which folder it used and why, whenever it used a folder other than the one Axis names in the film's library folder, or the film has a folder on disk that was not used. Nothing SHALL be said when the film has no folder yet, or when its folder is the one Axis names. This SHALL decide only where a file goes: an import SHALL replace a file only when it would without it. Nothing already in the library SHALL be moved, and a film whose files are in several folders SHALL NOT be merged.

#### Scenario: The folder of the film's file
- **WHEN** a film's file is in `Hearth 1995 Remastered` with a picture and an `.nfo` file, and an upgrade of it is imported
- **THEN** the new file and its subtitle are placed in `Hearth 1995 Remastered` under the names Axis gives them, the old file goes to the recycle folder, the picture and the `.nfo` file stay, no folder Axis names is made, and the import and the movie's history say "Imported into the movie's own folder Hearth 1995 Remastered, the folder of its file on disk."

#### Scenario: The folder Axis names already
- **WHEN** the film's file is in `Hearth (1995) {tmdb-6001}` and an upgrade is imported
- **THEN** the new file goes there, and the import says nothing of the folder

#### Scenario: Deleted, then searched again
- **WHEN** a person deleted the film's only file from `Hearth 1995 Remastered` with Delete and search for a replacement, and the replacement is imported
- **THEN** the file goes into `Hearth 1995 Remastered`, and the import says "Imported into the movie's own folder Hearth 1995 Remastered, where its last file was before it went into the recycle folder."

#### Scenario: A lost file
- **WHEN** a scan found the film's only file missing from `Hearth 1995 Remastered`, and a new file of the film is imported
- **THEN** the file goes into `Hearth 1995 Remastered`, and the import says that its last file was there before a scan found it missing

#### Scenario: A folder identification linked
- **WHEN** the film has had no file, and identification linked the folder `Hearth 1995 Remastered` to it
- **THEN** the file goes into that folder, and the import says that identification linked it to the movie

#### Scenario: A file directly in the library folder
- **WHEN** the film's file lies directly in the library folder
- **THEN** the new file goes into the folder Axis names, and the import says that its file lies directly in the library folder, in no folder of its own

#### Scenario: A folder inside another folder
- **WHEN** the film's file is in `Collection/Hearth 1995`
- **THEN** the new file goes into the folder Axis names, and the import says that the folder is not directly in the library folder

#### Scenario: A shared folder
- **WHEN** the folder of the film's file also holds a file of another movie, or identification linked it to another title
- **THEN** the new file goes into the folder Axis names, nothing in the shared folder moves, and the import says that the folder also holds files of another title

#### Scenario: Another title's identifier
- **WHEN** the film's file is in `Hearth (1995) {tmdb-6002}` and the film is TMDb 6001
- **THEN** the new file goes into the folder Axis names, and the import says that the folder's name carries the identifier of another title, TMDB 6002

#### Scenario: A name that is not UTF-8
- **WHEN** the name of the folder of the film's file is not valid UTF-8
- **THEN** the new file goes into the folder Axis names, and the import says that the folder's name, shown byte for byte, is not valid UTF-8

#### Scenario: The folder is gone
- **WHEN** the folder the film's last file was in is not on the disk any more
- **THEN** the file goes into the folder Axis names, that folder is not made again, and the import says so

#### Scenario: Another library folder on the same disk
- **WHEN** the film's file is in `Hearth 1995 Remastered` in another library folder for movies on the disk of the film's own
- **THEN** the new file is hard-linked into that folder, the import's library folder is that one, and the import says which library folder

#### Scenario: Another disk that cannot take it
- **WHEN** the film's folder is in a library folder for movies on another disk that is read-only, offline or too full for a copy, or the download is on the disk of the film's library folder
- **THEN** the file goes into the folder Axis names, in the film's library folder, and the import says "Imported into Axis's own folder for the movie, ..., not into the movie's folder Hearth 1995 Remastered in ..." with the reason

#### Scenario: A library folder that is not for movies
- **WHEN** the film's file is in a library folder for TV
- **THEN** the new file goes into the folder Axis names, and the import says that that library folder is not one for movies

#### Scenario: A run that died
- **WHEN** a run placed the file in `Hearth 1995 Remastered` and died, and that folder holds another film's file by the next run
- **THEN** the next run finishes in `Hearth 1995 Remastered`, one copy, and the import says "Imported into the movie's folder Hearth 1995 Remastered, where an earlier run of this import began placing its files."
