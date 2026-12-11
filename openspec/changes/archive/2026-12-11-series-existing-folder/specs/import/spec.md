## MODIFIED Requirements

### Requirement: Episodes are imported file by file
For a series download the daemon SHALL match each video file to the episode or episodes it holds and import each into a season folder of the series' folder under a name both media servers read. A file that matches no wanted episode SHALL be left where it is and listed. An import SHALL NOT retire a file of the library that also holds an episode outside what this import places (a double episode's file, for a release of one of them), whatever the profile, the ticks or "import anyway" say, nor before it has placed a file for every episode that file holds: until then that file SHALL stay where it is, linked as it was, and the import SHALL say that it stays, in the words the Duplicates page uses, and that the Duplicates page lists it.

The series' folder SHALL be the series' own folder on disk when it has one, and the folder Axis names only when it has none. The series' own folder SHALL be found from the series' present video files in library folders for TV, each in the folder directly in its library folder that holds it: a file directly in a library folder SHALL count for no folder, and a folder SHALL NOT be used when it is shared, that is when a present file under it is linked to another series or to a movie, or identification linked the folder or something under it to another title, nor when its name carries an identifier of another title (a TVDB, TMDb or IMDb identifier of a scheme the series has, with another value). Of the folders left, the one with the most of the series' files SHALL be used; on a tie, the one whose name is not the name Axis gives the series' folder (under any of its layouts) when exactly one of them is not; then the one whose newest file is newest; then the one in the library folder with the lowest id (the one added first), and then the first name byte by byte. At most 20,000 of the series' files SHALL be read, the same ones at every run; with more, the import SHALL say "at least". In that folder, a season's files SHALL go into the folder whose name reads as that season (such as `Season 2`, `Season 02`, `S02`, or `Specials` for season 0) and that holds present files of that season; with two or more, the one with the most of them; on a tie, `Season NN` when it is one of them, else the first name byte by byte; with none, Axis SHALL make `Season NN` there. Folder names SHALL be used as recorded, byte for byte, and never rebuilt; a folder whose name cannot be written exactly (not valid UTF-8, or a recorded form that does not give its bytes back) SHALL NOT be used, and the next folder in that order SHALL be used instead. The file SHALL keep the name Axis gives it.

The choice SHALL be made once the run holds the series (no other run of an import of it goes on at the same time), and before the import opens its library folder, so that every rule of the import (the write guard, read-only storage and disks, the room and the free-space floor for a copy, a rename or a hard link before a copy, "Never copy", a rename that never replaces a name, one copy for each place) applies to the folder used. A series' own folder in another library folder for TV than the series' SHALL be used only when its disk can be written now, the download is not on the disk of the series' library folder while that folder is on another, the download is not inside that library folder, and, when the file would be copied, its disk has room for the download and the free-space floor; the download's size SHALL be the one its client gave, or, when it gave none, the size of its video and subtitle files as measured; when neither can be had, that folder SHALL NOT be used. A series' own folder SHALL be used only while it is still a folder on the disk: one that is gone (its files still recorded present until the next scan) SHALL NOT be made again, and one that is a symbolic link now SHALL NOT be used. Otherwise the import SHALL use the folder Axis names, in the series' library folder, and say why. When the copy into a series' own folder on another disk finds no room after all, and nothing of the import is on that disk yet, the import SHALL use the folder Axis names, saying why, instead of waiting for room.

Once a run of an import has placed or recorded a file (any step past nothing on disk, a temporary name included), every later run of that import SHALL use the same library folder and series' folder, and for each season the season folder used then, whatever the series' files say now; the import's library folder SHALL stay the one those files are in. When that library folder cannot be used now, the import SHALL wait, and it SHALL NOT place a file anywhere else.

The import SHALL say in one sentence, on its page and in the series' history, which folder it used and why, whenever it used a folder other than the one Axis names in the series' library folder, or the series has files on disk and their folder was not used. Each reason a folder is not used SHALL be said as it is. The sentence SHALL be said only when at least one file was imported, and a later run of an import that an earlier run began placing SHALL say where its files are. When the folder Axis names is the series' folder and is shared with another title, the files SHALL go there, as before, and the sentence SHALL say that it also holds files of another title. Nothing already in the library SHALL be moved, and a series whose files are in several folders SHALL NOT be merged.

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

#### Scenario: A tie between two library folders
- **WHEN** the series has one file in `Harbour Lights` in each of two library folders for TV, both as new
- **THEN** the episode goes into the one in the library folder with the lower id, even when the other is the series' library folder

#### Scenario: A tie of names
- **WHEN** the series has one file each in `Harbour Lights a` and `Harbour Lights B`, both as new
- **THEN** the episode goes into `Harbour Lights B`

#### Scenario: A shared folder
- **WHEN** the series' only files are in `Drama`, which also holds a file of another series or of a movie, or a folder that identification linked to another title
- **THEN** `Drama` is not used, and the import says that the folder also holds files of another title

#### Scenario: The folder Axis names is shared
- **WHEN** the series' files are in the folder Axis names, which also holds a file of another series
- **THEN** the episode goes there, as before, and the import says that the folder also holds files of another title, which may be linked to the wrong title

#### Scenario: Another title's identifier
- **WHEN** the series' only files are in `Harbour Lights {tvdb-350001}`, and the series' TVDB identifier is another
- **THEN** that folder is not used, and the import says that its name has the identifier of another title (TVDB 350001)

#### Scenario: Files directly in the library folder
- **WHEN** the series' only file lies directly in the library folder
- **THEN** the episode goes into the folder Axis names, and the import says that its other episode files are in no folder of their own

#### Scenario: A name that is not valid UTF-8
- **WHEN** the series' only folder has a name that is not valid UTF-8
- **THEN** the episode goes into the folder Axis names, and the import says that the folder's name, shown byte for byte, is not valid UTF-8

#### Scenario: The next folder
- **WHEN** the folder with most of the series' files has a name that is not valid UTF-8, and another folder holds one of its files
- **THEN** the episode goes into the other folder

#### Scenario: Specials
- **WHEN** the series' folder holds `Specials`, and a special is imported
- **THEN** it is placed in `Specials`, and no `Season 00` is made

#### Scenario: A folder gone or made a link
- **WHEN** the series' own folder is gone from the disk or is a symbolic link now, and the library has not been scanned since
- **THEN** the episode goes into the folder Axis names, the folder that is gone is not made again, nothing is placed through the link, and the import says which folder and why

#### Scenario: A season pack into the series' own folder
- **WHEN** a pack of season 1 completes and the series' S01E01 is in `Harbour Lights/Season 1/`
- **THEN** every file of the pack is placed in `Harbour Lights/Season 1/` under the names Axis gives them

#### Scenario: Its own folder on another disk
- **WHEN** the series' library folder is on one disk, its own folder is in a library folder for TV on another disk that can be written and has room, and the download is on a third
- **THEN** the file is copied into the series' own folder, and the import names the library folder it used

#### Scenario: That disk cannot take it
- **WHEN** the disk of the series' own folder is mounted read-only, is offline, or has less free room than the download and the free-space floor
- **THEN** the file goes into the folder Axis names, in the series' library folder, and the import says "Imported into Axis's own folder for the series, ..., not into the series' folder Harbour Lights in ..." with the reason

#### Scenario: A download of unknown size
- **WHEN** the client gave no size for the download, and the series' own folder is on another disk than the download
- **THEN** the download's video and subtitle files are measured, and the series' own folder is used only when that disk has room for them and the free-space floor; when they cannot be measured, the folder Axis names is used, saying why

#### Scenario: No room after all
- **WHEN** the copy into the series' own folder on another disk finds that disk without room, and nothing of the import is on it yet
- **THEN** the file goes into the folder Axis names, and the import says why, instead of waiting for room

#### Scenario: A copy where a hard link would do
- **WHEN** the download is on the disk of the series' library folder and the series' own folder is on another disk
- **THEN** the file is hard-linked or renamed into the folder Axis names, never copied, and the import says why

#### Scenario: A run that died
- **WHEN** a run placed a file in the series' own folder on another disk and died before recording it, and that disk is read-only when the next run comes
- **THEN** the import waits for the disk, its library folder stays the one the file is in, it places no second copy elsewhere, and it finishes in the series' own folder once the disk can be written

#### Scenario: The choice changed since
- **WHEN** a run placed a file, or began its copy under a temporary name, in the series' own folder and died, and the series' files now point to another folder or to none
- **THEN** the next run finishes in the folder of the first, with one copy of each file and no temporary name left, and says that an earlier run of the import began placing its files there

#### Scenario: A pack that began in the folder Axis names
- **WHEN** a pack's first run used the folder Axis names (the disk of the series' own folder read-only then) and recorded one file, and that disk can be written at the next run
- **THEN** the next run places the rest in the folder Axis names too

#### Scenario: A lookup that fails
- **WHEN** the lookup of the series' library folder, or the read of the download's size, fails with a database error on a run of an import that has a file placed in another library folder
- **THEN** the run fails and is retried, the import's library folder is not changed, nothing is placed, and the next run finishes the file where it is, with one copy

#### Scenario: The first run says the series' library folder
- **WHEN** the first run of a series import starts, before it has chosen a folder
- **THEN** the import's library folder is the series' (as `import.started` tells), and it becomes the one the files go to once they are placed

#### Scenario: The library folder of the files is gone
- **WHEN** an import has files placed in a library folder that Axis does not know any more
- **THEN** the import is blocked, saying that the library folder is no longer one of Axis's, that the files are still on the disk in the folder named, and that the import is to be dismissed; nothing is placed anywhere

#### Scenario: Chosen once the run holds the series
- **WHEN** files of the series are recorded in another folder while an import of it waits for another to finish
- **THEN** the folder is chosen from the series' files as they are once the run holds the series

#### Scenario: Partly imported
- **WHEN** an import into the series' own folder places none of its files
- **THEN** it says nothing of the folder; once it has placed one, it says which folder it used

#### Scenario: Nothing is moved
- **WHEN** a series' files are in two folders, and an episode is imported into one of them
- **THEN** no file of the other folder is moved, renamed or retired, except a file the import replaces, which goes into the recycle folder of its own disk, as before
