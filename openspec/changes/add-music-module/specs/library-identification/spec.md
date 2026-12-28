# library-identification Specification (delta)

## ADDED Requirements

### Requirement: Music folders are recognized by the Music module
Identify SHALL keep to the library folders of movies, series and books. The audio files of a Music library folder SHALL be recognized by the Music module's recognition, which keeps the promises of identification: it reads through a read guard and changes nothing on disk, it links only what is sure, it asks a person when it is unsure, and it never changes what a person decided. Identify's page SHALL say that the music already in a library folder is recognized on Music on disk.

#### Scenario: A Music folder
- **WHEN** a library folder holds Music
- **THEN** Identify lists none of its files, and Music on disk lists its album folders

#### Scenario: Nothing written
- **WHEN** a Music folder is recognized and a person answers its questions
- **THEN** every file and name on disk is as it was
