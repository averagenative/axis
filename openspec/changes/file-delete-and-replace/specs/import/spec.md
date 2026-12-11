## ADDED Requirements

### Requirement: One library file is deleted from its page through the recycle folder, by a person
An administrator SHALL be able to delete one library file that is present from the file's own page. A review SHALL show, before anything is done, the file's path, its library folder, its disk, its size, the movie or the series and episodes it is a file of (or that it is a file of none), that it goes to the recycle folder of its own disk, and for how long it stays there, and it SHALL write nothing. Deleting SHALL be one post with the review's digest and a ticked box that carries the file's name; a post without the tick SHALL be answered 400. The file SHALL be deleted by the path a duplicate removed on the Duplicates page takes: the title locked by its module and the file's link read again under that lock (a file of no title: its index row locked), then retired into the recycle folder of its own disk by the import's own path for a replaced file (the write guard; a regular file with the recorded inode and size and one name only), never deleted directly; its index row and its link SHALL go with it, its record on the recycle row SHALL say what it was linked to, and the title's history SHALL record the person, the file and where it is in the recycle folder. The rule of the Duplicates page that a title keeps a file SHALL NOT apply. It SHALL be refused, with nothing changed and a reason that says which case applies, when the digest no longer matches; when storage is read-only, or the file's disk is offline, mounted read-only or not the disk Axis knows; when a conversion of the file is queued, being encoded, checked or placed; when an import of the title is open, or the import that placed the file is still open; when a grab of the movie or of an episode the file holds is open; when the file on its disk is not the one the library records; when the recycle folder cannot be used; when the file is pinned or lies in a downloads root; when it is linked to more than one title, or to a series and none of its episodes; when it is not present; and for someone who is not an administrator. Subtitle files beside it SHALL be left where they are. When `import.recycle_retention` is 0 the review SHALL say that the file is deleted for good. Nothing SHALL delete a library file by itself. A monitored title left with no file is wanted again and is searched for at its next scheduled search; "Delete and search for a replacement" does it at once, and a title that is not monitored is not searched for. The review SHALL say so. A file indexed as a symbolic link SHALL NOT be offered for deletion and a post for it SHALL be refused, because Axis does not delete through links. The check for an open import SHALL also refuse when an open import recorded this very file as its destination (the same inode on the same disk) without having linked it, for a file of no title too. When the file was moved but its record could not be written, the search SHALL NOT be started and the result page SHALL say so; a search that cannot be asked for after the deletion SHALL be shown as a problem (for a series, how many episodes were queued and how many were not). The review SHALL say when the file is kept by hand or was brought over from another program.

#### Scenario: A file the analysis could not read
- **WHEN** an administrator opens the page of the only file of Copper Heron (1995), which ffprobe could not read, reviews "Delete this file", ticks the box and confirms
- **THEN** the file is in `.axis-recycle` on its own disk with the same inode, its index row and its link to the movie are gone, the movie has no file, the movie's history names the person and where the file is, the recycled duplicates list shows it, and no search is queued

#### Scenario: The review writes nothing
- **WHEN** an administrator opens the review of a file
- **THEN** the file, its index row, its link and the title's history are as they were, and no recycle row is written

#### Scenario: Read-only storage
- **WHEN** read-only storage is on and an administrator posts the deletion of a file
- **THEN** the answer is 409, it says that read-only storage is on, and nothing is changed

#### Scenario: A conversion of it is queued
- **WHEN** a conversion of the file is queued and an administrator posts its deletion
- **THEN** the answer is 409, it says that a conversion of it is under way, and nothing is changed

#### Scenario: Another file has its name
- **WHEN** the file at the recorded path has another inode than the one the library records
- **THEN** the deletion is refused, the file at that path is left alone, and the page says to scan the library

#### Scenario: The recycle folder cannot be used
- **WHEN** a regular file named `.axis-recycle` is at the top of the file's disk and an administrator posts the deletion
- **THEN** the answer is 409, it says that nothing was deleted and why, the file is at its place, and no recycle row remains

#### Scenario: A file in a downloads root
- **WHEN** an administrator opens the page of a file in a downloads root
- **THEN** the page says why Axis does not delete it from there, and a post of its deletion is refused

#### Scenario: A viewer
- **WHEN** a viewer opens the review or posts a deletion
- **THEN** the answer is 403 and nothing is changed

### Requirement: Delete and search for a replacement
An administrator SHALL be able to delete a library file and ask, in the same request, for a search of what it was a file of: the movie, or each episode the file held that the series still has. The search SHALL be the one a person's Search now on the title's page asks, and SHALL be asked only after the file was deleted, outside the title's transaction. It SHALL be offered only while such a search can be asked: the file is linked to a title, the title's module is on, a movie is available by its settings, and no grab of the title or of those episodes is open. Otherwise the file's page SHALL say why in one sentence, the review asked with the search SHALL say why and offer the deletion without it, and a post that asks for the search SHALL delete nothing. The page after the deletion SHALL say what came of the search: queued, queued already, or searched a moment ago.

#### Scenario: A movie's file replaced
- **WHEN** an administrator deletes the file of Copper Heron (1995) with Delete and search for a replacement
- **THEN** the file is in the recycle folder, one search of the movie is queued, and the page says so

#### Scenario: An episode's file replaced
- **WHEN** an administrator deletes the file that holds S01E01 of a series with Delete and search for a replacement
- **THEN** its link to the episode is gone and one search of S01E01 is queued

#### Scenario: The module is off
- **WHEN** the Movies module is switched off and an administrator opens the page of a movie's file
- **THEN** the page does not offer Delete and search for a replacement and says that the module is switched off, and a post that asks for the search deletes nothing

#### Scenario: A file of no title
- **WHEN** an administrator opens the page of a file that is linked to no movie and no episode
- **THEN** the page says that there is nothing to search for, and the file can still be deleted without a search

### Requirement: A file deleted from its page can be put back
A file deleted from its own page SHALL be listed with the duplicates removed, and SHALL be put back as a removed duplicate is (see "A removed duplicate can be put back"): to its place, the same inode, linked again as it was linked when it was deleted, or unlinked when it was the file of no title.

#### Scenario: Put back
- **WHEN** an administrator puts back the file of Copper Heron (1995) that was deleted from its page
- **THEN** it is at its place with the same inode and linked to the movie again

#### Scenario: A file of no title put back
- **WHEN** an administrator puts back a deleted file that was linked to no title
- **THEN** it is at its place again and linked to nothing
