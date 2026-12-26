# import Specification (delta)

## ADDED Requirements

### Requirement: An album's import asks before it files beside a copy that recognition found
The import of an album SHALL hold for a person, with the question that the library already has a folder for the album with songs Axis did not file, when the album's folder by the naming choice holds such songs, and also when a folder of the album's Music folder that recognition has not linked to the album holds audio files that name the album: a folder that waits with the album among its answers, one whose files' tags name the album's release group, or one whose tags or names give the album's artist and title, whatever the folder is named. An album recognized on disk SHALL file the songs it lacks into its own folder on disk.

#### Scenario: A folder named otherwise
- **WHEN** a person's folder "Bo Sample/Bo Sample -2019- Copperfen Nights" is not yet recognized, and a download of "Copperfen Nights" is imported
- **THEN** nothing is filed, and the import waits, naming that folder

#### Scenario: Recognized with songs missing
- **WHEN** an album recognized on disk with 9 of its 12 songs gets a download of the whole album
- **THEN** only its 3 missing songs are filed, into the album's folder on disk
