# import Specification (delta)

## ADDED Requirements

### Requirement: An album's import asks before it files beside a copy that recognition found
The import of an album SHALL hold for a person, with the question that the library already has a folder for the album with songs Axis did not file, when the album's folder by the naming choice holds such songs, and also when a folder of the album's Music folder that recognition has not linked to the album holds audio files that name the album: a folder that waits with the album among its answers, one whose files' tags name the album's release group, or one whose tags or names give both the album's title and its artist, compared as whole names, whatever the folder is named. A folder a person said is none of the albums Axis asked about SHALL hold no import. The question SHALL name the folder the songs go into and the songs it skips; "File these songs beside them" SHALL file the download's songs into that folder, wherever it is in the Music folder, and SHALL NOT file a song that folder has a file of, nor replace any file. An album recognized on disk SHALL file the songs it lacks into its own folder on disk.

#### Scenario: A folder named otherwise
- **WHEN** a person's folder "Bo Sample/Old Rips/Copperfen" waits with "Copperfen Nights" among its answers, and a download of "Copperfen Nights" is imported
- **THEN** nothing is filed, and the import waits, naming that folder

#### Scenario: Beside the person's two songs
- **WHEN** the person's folder "Rock/Bo Sample/Copperfen Nights" holds two songs of the album that recognition has not linked, and a download of the whole album is filed beside them
- **THEN** the question says that 10 songs go into that folder and the 2 it has are skipped, naming them, and after it the 10 are in that folder and the person's two are as they were

#### Scenario: No real likeness
- **WHEN** a folder of the artist "Sample" holds an album of the title "Copperfen Nights", or a person said a folder is none of these
- **THEN** a download of "Copperfen Nights" by Bo Sample is filed without waiting for it

#### Scenario: Recognized with songs missing
- **WHEN** an album recognized on disk with 9 of its 12 songs, in "Rock/Bo Sample/Copperfen Nights", gets a download of the whole album
- **THEN** only its 3 missing songs are filed, into that folder
