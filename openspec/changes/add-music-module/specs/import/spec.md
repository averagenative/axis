# import Specification (delta)

## ADDED Requirements

### Requirement: An album's import files among a person's own songs only with their yes
Before an album's import files anything, it SHALL read every folder of the album's Music folder that may hold the person's own songs of the album: the folders recognition linked to the album, the album's recorded folder, the folder the import would file the album into (in any letters), and a folder recognition has not linked whose files name the album (one that waits with the album among its answers, one whose files' tags name the album's release group, or one whose tags or names give both the album's title and its artist, compared as whole names). A folder a person said is none of the albums Axis asked about SHALL hold no import.

The import SHALL file nothing into a folder that holds the person's own files without the person's yes on a page that names every folder involved, the songs that will be filed and the songs that will be skipped. The only yes that counts SHALL be the hold's answer for that import, or "Get the missing songs" confirmed for that album on a page that named its folders, while those are still its folders.

The hold SHALL offer, where each applies, "File these songs beside them" (into the one folder of the person's that is the album's beyond doubt) and "File the album in its own folder" (into the album's own folder, which Axis makes, when that is no folder of the person's), and say what each does, there. A song the person has in any of the folders read SHALL be skipped, wherever it is. A file whose song Axis cannot tell SHALL NOT be taken for absent: the hold SHALL say so in plain words and list it, and Axis SHALL file none of the songs it could be. A folder that holds audio files Axis has not read SHALL hold the import, with no answer that files.

Just before filing, the import SHALL read the folders again: when the folder the person agreed to is not there as it was, holds none of the songs counted, cannot be read, is outside the Music folder or is a link, or a folder of the person's holds an audio file that was not counted, it SHALL file nothing, make no folder in its place, and hold again saying why. A file that the import placed SHALL count as the album's, never as the person's, also after a crash and a scan. No answer SHALL replace a file.

#### Scenario: A folder named otherwise
- **WHEN** a person's folder "Bo Sample/Old Rips/Copperfen" waits with "Copperfen Nights" among its answers, and a download of "Copperfen Nights" is imported
- **THEN** nothing is filed, and the import waits, naming that folder and both answers

#### Scenario: Beside the person's two songs
- **WHEN** the person's folder "Rock/Bo Sample/Copperfen Nights" holds two songs of the album, and a download of the whole album comes
- **THEN** the question names that folder, the 2 songs it skips and the 10 it files, nothing is filed until the person answers File these songs beside them, and after it the 10 are in that folder and the person's two are as they were

#### Scenario: Recognized with songs missing
- **WHEN** an album recognized on disk with 9 of its 12 songs, in "Rock/Bo Sample/Copperfen Nights", gets a download of the whole album
- **THEN** the import waits, naming that folder and the 3 songs it files, and once the person answers, only those 3 are filed, into that folder

#### Scenario: A stray song
- **WHEN** the person has songs 1 to 6 of the album in "Bo Sample/Copperfen Nights" and song 9 in "Bo Sample/A Night Drive", and a download of the whole album comes
- **THEN** the question names both folders, skips the 7 songs and files 5, File these songs beside them puts them into "Bo Sample/Copperfen Nights", and no second copy of song 9 is made anywhere

#### Scenario: A file Axis cannot tell
- **WHEN** the album's folder holds "Untitled.flac", which Axis cannot read and whose name gives no number
- **THEN** the hold names it, says that Axis cannot tell which song it is, and files nothing

#### Scenario: Not read yet
- **WHEN** the album's folder holds the person's songs and the Music folder was not scanned since
- **THEN** the import files nothing and holds, saying that the folder holds songs Axis has not read, and after a scan and a retry it asks with them

#### Scenario: Renamed after the question
- **WHEN** the person renames their folder after the import asked and then answers File these songs beside them
- **THEN** nothing is filed, no folder is made at the old name, and the import holds again, saying why

#### Scenario: No real likeness
- **WHEN** a folder of the artist "Sample" holds an album of the title "Copperfen Nights", or a person said a folder is none of these
- **THEN** a download of "Copperfen Nights" by Bo Sample is filed without waiting for it
