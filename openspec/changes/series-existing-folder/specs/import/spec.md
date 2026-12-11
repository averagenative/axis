## MODIFIED Requirements

### Requirement: Episodes are imported file by file
For a series download the daemon SHALL match each video file to the episode or episodes it holds and import each into a season folder of the series' folder under a name both media servers read. A file that matches no wanted episode SHALL be left where it is and listed. An import SHALL NOT retire a file of the library that also holds an episode outside what this import places (a double episode's file, for a release of one of them), whatever the profile, the ticks or "import anyway" say, nor before it has placed a file for every episode that file holds: until then that file SHALL stay where it is, linked as it was, and the import SHALL say that it stays, in the words the Duplicates page uses, and that the Duplicates page lists it.

The series' folder SHALL be the series' own folder on disk when it has one, and the folder Axis names only when it has none. The series' own folder SHALL be found from the series' present video files in library folders for TV, each in the folder directly in its library folder that holds it: a file directly in a library folder SHALL count for no folder, and a folder SHALL NOT be used when it is shared, that is when a present file under it is linked to another series or to a movie, or identification linked the folder or something under it to another title. Of the folders left, the one with the most of the series' files SHALL be used; on a tie, the one whose name is not the name Axis gives the series' folder (under any of its layouts) when exactly one of them is not; then the one whose newest file is newest; then the one in the library folder added first, and then the first name byte by byte. In that folder, a season's files SHALL go into the folder whose name reads as that season (such as `Season 2`, `Season 02`, `S02`, or `Specials` for season 0) and that holds present files of that season; with two or more, the one with the most of them; on a tie, `Season NN` when it is one of them, else the first name byte by byte; with none, Axis SHALL make `Season NN` there. Folder names SHALL be used as recorded, byte for byte, and never rebuilt; a folder whose name is not valid UTF-8 or cannot be written exactly SHALL NOT be used. The file SHALL keep the name Axis gives it.

The choice SHALL be made before the import opens its library folder, so that every rule of the import (the write guard, read-only storage and disks, the room and the free-space floor for a copy, a rename or a hard link before a copy, "Never copy", a rename that never replaces a name, one copy for each place) applies to the folder used. A series' own folder in another library folder for TV than the series' SHALL be used only when its disk can be written now, the download is not on the disk of the series' library folder while that folder is on another, the download is not inside that library folder, and, when the file would be copied, its disk has room for the download and the free-space floor; otherwise the import SHALL use the folder Axis names, in the series' library folder. A run that finds a file of its import that an earlier run placed and did not record SHALL finish in the library folder and folder that run used. The import SHALL say in one sentence, on its page and in the series' history, which folder it used and why, whenever it used a folder other than the one Axis names in the series' library folder, or the series has files on disk and their folder was not used. Nothing already in the library SHALL be moved, and a series whose files are in several folders SHALL NOT be merged.

#### Scenario: Season pack
- **WHEN** a season pack completes for a series with no files on disk
- **THEN** each episode file is imported to `Season NN` under the folder Axis names for the series with its `SxxEyy` in the name

#### Scenario: Double episode file
- **WHEN** a file holds two episodes
- **THEN** it is imported once, named for both, and both episodes are in the library

#### Scenario: Unmatched file
- **WHEN** a file in the download matches no wanted episode
- **THEN** it is not imported and the import lists it

#### Scenario: A file that also holds another episode
- **WHEN** the library's file of S01E01 also holds S01E02, and an import places a better file of S01E01 alone
- **THEN** the new file is placed, the double file stays where it is with its links to both episodes, nothing goes to the recycle folder, and the import says "it also holds S01E02" and that the Duplicates page lists it

#### Scenario: A double file replaced by one file for each episode
- **WHEN** the library's file holds S01E03 and S01E04, and an import places a file for each, the second only at a later try
- **THEN** the double file stays while S01E04 has no new file, and is retired into the recycle folder once both are placed

#### Scenario: No folder yet
- **WHEN** a series with no file on disk gets an episode
- **THEN** it goes into `Season NN` of the folder Axis names, and the import says nothing of the folder

#### Scenario: One folder of its own
- **WHEN** a series' only files are in `Harbour Lights/Season 01/`, and its import places S02E02
- **THEN** the file is placed in `Harbour Lights/Season 02/` under the name Axis gives it, no folder Axis names is made, and the import says "Imported into the series' own folder Harbour Lights, where its other episodes are."

#### Scenario: A season folder under another spelling
- **WHEN** the series' folder holds `S02` with two files of season 2 and `Season 2` with one, and an episode of season 2 is imported
- **THEN** it is placed in `S02`

#### Scenario: Several folders
- **WHEN** the series has two files in `Harbour Lights` and one in the folder Axis names
- **THEN** the episode goes into `Harbour Lights`, and the import says that the folder holds 2 of its 3 episode files on disk and that the others are in 1 other place

#### Scenario: A tie with the folder Axis names
- **WHEN** the series has one file in `Harbour Lights` and one, newer, in the folder Axis names
- **THEN** the episode goes into `Harbour Lights`

#### Scenario: A tie between two other folders
- **WHEN** the series has one file each in `Harbour Lights`, `Harbour Lights (old)` and the folder Axis names, and the newest of them is in `Harbour Lights (old)`
- **THEN** the episode goes into `Harbour Lights (old)`

#### Scenario: A shared folder
- **WHEN** the series' only files are in `Drama`, which also holds a file of another series, or a folder that identification linked to another title
- **THEN** `Drama` is not used, and the import says that the folder also holds files of another title

#### Scenario: Files directly in the library folder
- **WHEN** the series' only file lies directly in the library folder
- **THEN** the episode goes into the folder Axis names, and the import says that its other episode files are in no folder of their own

#### Scenario: A name that is not valid UTF-8
- **WHEN** the series' only folder has a name that is not valid UTF-8
- **THEN** the episode goes into the folder Axis names, and the import says that the folder's name, shown byte for byte, is not valid UTF-8

#### Scenario: A season pack into the series' own folder
- **WHEN** a pack of season 1 completes and the series' S01E01 is in `Harbour Lights/Season 1/`
- **THEN** every file of the pack is placed in `Harbour Lights/Season 1/` under the names Axis gives them

#### Scenario: Its own folder on another disk
- **WHEN** the series' library folder is on one disk, its own folder is in a library folder for TV on another disk that can be written and has room, and the download is on a third
- **THEN** the file is copied into the series' own folder, and the import names the library folder it used

#### Scenario: That disk cannot take it
- **WHEN** the disk of the series' own folder is mounted read-only, is offline, or has less free room than the download and the free-space floor
- **THEN** the file goes into the folder Axis names, in the series' library folder, and the import says "Imported into Axis's own folder for the series, ..., not into the series' folder Harbour Lights in ..." with the reason

#### Scenario: A copy where a hard link would do
- **WHEN** the download is on the disk of the series' library folder and the series' own folder is on another disk
- **THEN** the file is hard-linked or renamed into the folder Axis names, never copied, and the import says why

#### Scenario: A run that died
- **WHEN** a run placed a file in the series' own folder on another disk and died before recording it, and that disk is read-only when the next run comes
- **THEN** the import waits for the disk, places no second copy elsewhere, and finishes in the series' own folder once the disk can be written

#### Scenario: Nothing is moved
- **WHEN** a series' files are in two folders, and an episode is imported into one of them
- **THEN** no file of the other folder is moved, renamed or retired, except a file the import replaces
