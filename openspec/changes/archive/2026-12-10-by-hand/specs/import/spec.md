## MODIFIED Requirements

### Requirement: A download's files can be assigned by hand
An administrator SHALL be able to assign by hand the files of an import that is blocked or partly imported and holds a video file; the files of a series' import that ended imported with a video file it did not place, while the files it left are where they were by its records (no removal of its download was asked of the client and no deletion of its folder is due or done, or a rule left its folder); and the files of a completed download, or of a folder of a downloads root, that has no open import (the manual import page's tick "Assign by hand", for a movie or for a series, opens an import that reads the files and imports nothing until they are assigned). For each video file the person says that it is the movie (one file at most), or which episodes of the series it holds (episodes of one season, written as S01E03 or S01E03 S01E04, in the numbering the series follows now), or that it is left alone. A review SHALL show, before anything is done, what each chosen file becomes and is named, each library file it would replace with its quality and whether the new file is better, its runtime beside the expected one, and the files left alone; it SHALL be the import's own decision on the files its last run recorded, so that the run does what the review showed. Replacing a library file SHALL need a tick for that file, and a runtime outside the tolerance a tick for that file. Applying SHALL be refused when the import is no longer blocked, partly imported, or imported with files left where they were, when another grab claims a chosen episode, when two files are given the same episode, and when the review is out of date. An assigned file SHALL be imported without judging its name, whether it is wanted, or the quality profile; it SHALL still have to be a readable video, and the volume guards, verification and placing rules SHALL apply. A missing tick SHALL never be overridden: "import anyway" SHALL NOT let an assigned file replace a library file, and a tick SHALL hold only while that library file has the quality the review showed. When one assigned file cannot be taken as assigned, none of the assigned files SHALL be imported, nothing in the library SHALL be replaced, and the import SHALL be held to be assigned again. A file that was not chosen SHALL NOT be imported, moved or deleted by the assignment, and after an import whose files were assigned the download's folder SHALL NOT be deleted. A replaced file SHALL be retired to the recycle folder by the rules of any upgrade. When the chosen files are placed the import SHALL end imported, its grab SHALL be closed, and episodes it claimed that got no file SHALL be free again. An import that ended imported and is assigned SHALL open again as a partly imported one does: what it placed SHALL stay, and the files that were not chosen SHALL stay where they are. A download held because the series changed its numbering after the grab SHALL have its files read and recorded, and SHALL be imported once its files are assigned. The assignment SHALL be recorded with the person's name on the import and in the title's history, and each link it makes SHALL be marked as made by a person through an assignment, and kept by hand.


#### Scenario: A pack none of whose files matched
- **WHEN** a series' import is blocked because no file's name gives an episode, and an administrator assigns two of its four video files to S01E01 and S01E02 and applies
- **THEN** those two are imported and named as S01E01 and S01E02, the other two are left in the download with the reason that they were left alone, and the import ends imported

#### Scenario: A movie's file chosen
- **WHEN** a movie's import is blocked because its file's name reads as another movie, and an administrator assigns that file as the movie
- **THEN** it is imported as the movie

#### Scenario: A grab let go as not imported
- **WHEN** a grab by hand was closed because its import could take no file, and an administrator assigns a file of that import to an episode
- **THEN** the file is imported for that episode

#### Scenario: Grabbed under another numbering
- **WHEN** a download is held because the series changed its numbering after the grab, and an administrator assigns its file to S02E01
- **THEN** it is imported as S02E01 in the numbering the series follows now

#### Scenario: It would replace a file
- **WHEN** the chosen episode has a file and the administrator applies without ticking it
- **THEN** nothing is applied and the review says which tick is missing; with the tick, the new file is placed and the old one goes to the recycle folder

#### Scenario: An assignment without its tick
- **WHEN** an assignment is recorded for a file whose episode has a library file that was not ticked
- **THEN** the import is blocked, "import anyway" is refused, and nothing in the library is replaced

#### Scenario: Not a video
- **WHEN** a post assigns a file that is an archive
- **THEN** it is refused

#### Scenario: Out of date
- **WHEN** another file of the series is imported for a chosen episode after the review was shown
- **THEN** nothing is applied and the review is shown again

#### Scenario: A viewer
- **WHEN** someone who is not an administrator posts an assignment
- **THEN** it is refused

#### Scenario: The files a series' import left
- **WHEN** a series' import of a folder of a downloads root ended imported, having placed a file named S01E01E02 on both episodes and left a file whose name says no episode, and an administrator assigns that file to S01E03 and applies
- **THEN** the import opens again and ends imported, the file is on S01E03, linked as assigned by that person, and the file on S01E01 and S01E02 stays

#### Scenario: The files it left are gone
- **WHEN** a series' import ended imported with a file left, and its download was removed from its client with its files
- **THEN** its page offers no "Assign by hand", and the review says that the files it left are not where they were

### Requirement: A duplicate is removed only through the recycle folder, by a person
An administrator SHALL be able to review one group: the review SHALL list exactly which files would go to the recycle folder and which stay, each removable file with a tick of its own, set beforehand only for a file Axis recommends removing that was not kept or linked by hand, and it SHALL write nothing. Removing SHALL be one post with the review's digest. It SHALL be refused, with nothing removed, when the digest no longer matches, when every file of the group is ticked, when more than 20 files are ticked, when no file that stays is one the title can be left with, when a ticked file is pinned, on a disk that cannot be written or the only file of another episode, when a ticked file is no longer linked to the movie or the episode of the group, when an import of the title is open, when a grab of the movie or the episode is open, when a conversion of a ticked file is queued, being encoded, checked or placed, and for someone who is not an administrator. A file the title can be left with SHALL be on a disk that is online, on that disk at that moment as the library records it (a regular file with the recorded inode and size), not empty, and read by the analysis as it is now; a row of the index that says present SHALL NOT be enough. Every other episode that a ticked file holds SHALL keep such a file too, judged by the same test, or the removal SHALL be refused. The digest SHALL cover everything the review showed and the recommendation stood on, among it who linked a file by hand, what else a file holds, and each file's analysis and running time. A file that was not ticked SHALL NOT be removed. A ticked file SHALL be retired into the recycle folder of its own disk by the import's own path for a replaced file, never deleted directly, and its link SHALL go with its index row; it SHALL be deleted from the recycle folder after `import.recycle_retention` by the cleanup job. Subtitle files beside a removed file SHALL be left where they are, and the review SHALL say so. When that retention is 0 the review SHALL say that the file is deleted for good. When a ticked file cannot be moved after the checks passed, the other ticked files SHALL still be moved, and the page SHALL say how each went. The removal SHALL be recorded in the title's history with the person's name, where each file is in the recycle folder, and when it is deleted from there. What the page says afterwards SHALL be what happened: a file that was moved while its record could not be written SHALL be said to be in the recycle folder, never "not removed", and the cleanup job SHALL finish such a record, or forget it when the file never moved. A page SHALL list the duplicates removed, with where each is, what it was a file of, who removed it and when, and when it is deleted; for an administrator it SHALL offer to put back each file that is in the recycle folder and not due to be deleted within two minutes (see "A removed duplicate can be put back"). The removal SHALL record on the file's recycle row what the file was linked to: the module, the title, the episodes it held, and the quality and release name its link recorded.


#### Scenario: The recommended file removed
- **WHEN** an administrator reviews Copper Heron (1995), leaves the tick on the HDTV 720p file and confirms
- **THEN** that file is in the recycle folder of its disk, it is no longer linked to the movie, the WEB-DL 1080p file is untouched, and the movie's history names the person and both files

#### Scenario: Every file ticked
- **WHEN** a post ticks every file of the group
- **THEN** it is refused and no file is moved

#### Scenario: A pinned file
- **WHEN** a post ticks a file that is hard-linked elsewhere
- **THEN** it is refused and no file is moved

#### Scenario: Its disk cannot be written
- **WHEN** a post ticks a file while Read-only storage is on, or on a disk that is offline
- **THEN** it is refused and no file is moved

#### Scenario: An import is open
- **WHEN** an import of the movie is blocked and a post removes one of its duplicates
- **THEN** it is refused and no file is moved

#### Scenario: A conversion of it is under way
- **WHEN** a post ticks a file whose conversion is being placed (or is queued, encoded or checked)
- **THEN** it is refused, saying that a conversion of it is under way, and no file is moved; once the conversion has ended, the same removal goes through

#### Scenario: The page is out of date
- **WHEN** a file of the group changed after the review was shown
- **THEN** nothing is removed and the review is shown again

#### Scenario: A viewer posts
- **WHEN** someone who is not an administrator posts a removal
- **THEN** it is refused

#### Scenario: Nothing is kept in the recycle folder
- **WHEN** `import.recycle_retention` is 0
- **THEN** the review says that the removed file is deleted for good

#### Scenario: A shared file whose other episode has no real file
- **WHEN** S01E01 has a file A that also holds S01E02 and a file B, S01E02 has A and a file C, C is recorded as present but is gone from its disk (or could not be read, or was never analysed), and a post ticks A on S01E01
- **THEN** it is refused, no file is moved, and the refusal names S01E02 and C

#### Scenario: A ticked file linked elsewhere meanwhile
- **WHEN** a ticked file's link is moved to another episode while the removal is under way
- **THEN** that file is not moved to the recycle folder

#### Scenario: The file that would stay cannot be read
- **WHEN** a post ticks the complete file of a movie and the file that would stay could not be read by the analysis
- **THEN** it is refused and no file is moved

#### Scenario: The database is lost after a file moved
- **WHEN** a ticked file was moved into the recycle folder and its record cannot be written, though tried twice
- **THEN** the page says that the file is in the recycle folder and that the library still lists it, the history says the same, and the cleanup job later marks the recycle row kept and drops the file's index row

#### Scenario: A removed duplicate found again
- **WHEN** a duplicate of Copper Heron (1995) was removed
- **THEN** the movie's history names its place in the recycle folder and when it is deleted, and the list of recycled duplicates shows the file, Copper Heron (1995), who removed it and when

## ADDED Requirements

### Requirement: A series' download or folder can be imported by hand
An administrator SHALL be able to import by hand, for a managed series, a completed download that has no open import or a folder or file at the top of a downloads root, as a movie's: a page SHALL list them; a page SHALL show, before anything is done, what Axis reads from the one chosen (each file, its kind, size, runtime and picture), the series to choose, the tick "Assign by hand", and what will happen (each video file's episodes read from its own name, a file that holds two episodes linked to both, each file that holds a wanted episode imported, every other file left where it is with its reason); and the import SHALL be opened only by an administrator's post with the session's token. The import SHALL be the series' import of the file-by-file rules, its files read by their names, never another series'. A download's files SHALL be moved or hardlinked as any import's, and the files of a folder of a downloads root SHALL be hardlinked or copied and stay where they are. It SHALL be refused while another import of the series, or of the download, is open. The Imports page SHALL link to the page while the TV module is on.

#### Scenario: A double episode imported by hand
- **WHEN** an administrator imports by hand, for Harbour Lights, a folder of a downloads root that holds a file named Harbour.Lights.S01E01E02 and a file whose name says no episode
- **THEN** the first file is in the library linked to S01E01 and S01E02, the second is left in the folder with its reason, both stay in the folder, and the import ends imported and offers "Assign by hand"

#### Scenario: The page writes nothing
- **WHEN** an administrator opens the page of a folder for a series
- **THEN** no import is opened until the form is posted, and the page offers no choice of a movie's file

#### Scenario: A viewer
- **WHEN** someone who is not an administrator opens the page or posts it
- **THEN** it is refused

### Requirement: A file linked by hand can be renamed to match its link
An administrator SHALL be able to give a video file that a person linked by hand on a links page (to a movie, or to episodes) the name an import would give it now, in the folder it is in: the import's naming, from the title, the episodes it holds, the quality and release name its link records, the file's own name and what the analysis read of the file as it is now. Each subtitle in that folder whose name begins with the file's name, and that is not the subtitle of another video there whose name is longer, SHALL be renamed with it as an import names a film's subtitles. A review SHALL show, before anything is done, each name and the name it gets, and SHALL write nothing. Only the names SHALL change: the file SHALL stay in its folder, on its disk, under its inode, and keep its link. A name that is taken in the folder, on the disk or in the library index, SHALL never be replaced: the review SHALL say so and nothing SHALL be renamed. It SHALL be refused when the link was not made by hand on a links page, when import.rename is off, when the file is pinned, when an import of the title is open, while a conversion of the file is under way, when the file on its disk is not the one the library records, and when the review is out of date. Each rename SHALL be one rename in the folder that never replaces a name, through a write guard, reached without following a link. A record of intent for each name SHALL be committed before the first rename; the record after them (each renamed index row's new path, the intent rows gone, and the title's history with the person's name) SHALL be one transaction, made with the pool's record of a step outside the database, so that an answer lost after its COMMIT is read before it is made again. A record that is not made SHALL be finished by the hourly cleanup from where each inode is: at the new name, the index row SHALL take it; at the old name with nothing of it at the new one, the record of intent SHALL be forgotten; anything else SHALL be left for the next time. The media servers SHALL be asked to look at the title's folder again.

#### Scenario: A film and its subtitle renamed
- **WHEN** a file linked by hand to Hearth (1995) is named hearth.1995.1080p.web-dl.x264-grp.mkv beside hearth.1995.1080p.web-dl.x264-grp.en.srt, and an administrator renames it
- **THEN** the file is named as an import names Hearth (1995)'s file, the subtitle after it with .en.srt, the file is the same inode and is still linked, the library index has both new paths, and the movie's history says what was renamed

#### Scenario: A rename whose new name is taken
- **WHEN** a file of the new name is in the folder
- **THEN** the review says so and offers nothing, a post made from an earlier review renames nothing, and the file of that name is unchanged

#### Scenario: The record lost after the renames
- **WHEN** the files have their new names and the record is not made
- **THEN** the index keeps the old path and the records of intent stay; the next cleanup gives the index row the new path and forgets the records of intent

#### Scenario: The answer of the record lost
- **WHEN** the record's COMMIT is made and its answer lost
- **THEN** the transaction is read on another connection, found committed, and the rename is done

#### Scenario: An episode's file
- **WHEN** a file linked by hand to S01E03 of Harbour Lights is reviewed
- **THEN** its new name is the series' and S01E03's, as an import names it

### Requirement: A removed duplicate can be put back
An administrator SHALL be able to put back a duplicate removed on the Duplicates page while it is in the recycle folder and more than two minutes from being deleted. A review SHALL show, before anything is done, where it is, the place it goes back to, its size, when it would be deleted, and what it is linked to again, and SHALL write nothing. It SHALL go back to the place it had, on its own disk, by one rename that never replaces a name, through a write guard, reached without following a link; it SHALL be refused, with nothing moved, when its place is taken, when its folder is gone, when the file in the recycle folder is not the one recorded (its inode and size), when its time is up, when an import of the title is open, when its disk cannot be written, and when the review is out of date. It SHALL be indexed at its place and linked again to the movie, or to every episode it held that the series still has, with the standing its link had when it was removed (an ordinary import's file ordinary and not kept by hand, a file brought over brought over, a file linked or kept by hand so, with the hand facts it had and not those of the person who put it back; a row that stored no standing ordinary, and the review SHALL say so); a file whose title is no longer managed, whose episodes are gone, or whose row does not say what it was a file of, SHALL go back unlinked, and the review SHALL say so. The row SHALL be marked as being put back (its record of intent) before the rename, only while it is kept and not about to be deleted, so that the cleanup, which deletes only a kept row that is due, never deletes the file meanwhile; a rename that fails SHALL mark it kept again, its time as it was. The record after the rename (the index row, the link, the row marked put back, the title's history with the person's name) SHALL be one transaction made with the pool's record of a step outside the database. A record that is not made SHALL be finished by the hourly cleanup from where the file is: at its place, the record SHALL be made as the put back would have made it; in the recycle folder at its recorded place, the row SHALL be kept again; anything else SHALL be left for the next time. The list of recycled duplicates SHALL say which were put back, by whom and when.

#### Scenario: Put back
- **WHEN** an administrator puts back the HDTV 720p file removed from Hearth (1995)
- **THEN** it is at its place again, the same inode, in the index and linked to the movie with the standing it had (an ordinary import's file is not kept by hand; one linked by hand by another person keeps that person's facts), with the quality and release name it had, the movie has two files again, and the movie's history says who put it back

#### Scenario: Its place taken again
- **WHEN** a file is at the removed file's place again
- **THEN** the review says so and offers nothing, a post made from an earlier review moves nothing, and both files are as they were

#### Scenario: The record lost after the move
- **WHEN** the file is back at its place and the record is not made
- **THEN** the row is still being put back, the cleanup does not delete the file, and the next cleanup indexes it, links it and marks the row put back

#### Scenario: The answer of the record lost
- **WHEN** the record's COMMIT is made and its answer lost
- **THEN** the transaction is read on another connection, found committed, and the put back is done

#### Scenario: A viewer
- **WHEN** someone who is not an administrator opens the review or posts it
- **THEN** it is refused, and the list of recycled duplicates offers them nothing
