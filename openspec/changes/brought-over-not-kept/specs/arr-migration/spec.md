## MODIFIED Requirements

### Requirement: Files are linked by path and never touched
A file the app lists SHALL be linked to its movie or its episodes only when Axis's index holds a file at the mapped path with the size the app recorded. Axis SHALL NOT move, rename or delete any file or folder, and SHALL NOT open one. A file that is not in the index at its path, has another size, whose path cannot be mapped, or for which the app gives no path or size SHALL be reported with its reason and SHALL NOT be linked by its name, its size or any other guess. A file that an import or a person linked to the same title SHALL stay as it is. A file that only identification linked to the same title SHALL be marked as migrated and brought over (not upgraded automatically), as a file the run links is. A file linked to another title SHALL stay there and be reported with that title, and a file a person unlinked by hand SHALL stay unlinked and be reported.

#### Scenario: Found at its path
- **WHEN** the mapped path of a movie's file is in the index with the size Radarr recorded
- **THEN** the file is linked to the movie

#### Scenario: Not seen
- **WHEN** Radarr lists a file and the index holds nothing at the mapped path, though a file of the same name is in another folder
- **THEN** the file is reported as not seen at that path, and no file is linked

#### Scenario: Nothing touched
- **WHEN** a run links files
- **THEN** every file has the same path, name, size, inode and content as before

#### Scenario: Linked by identification first
- **WHEN** identification linked a movie's file to that movie before the run
- **THEN** the run marks the file as migrated from Radarr and brought over

#### Scenario: Linked elsewhere
- **WHEN** the file at the mapped path is linked to another movie in Axis
- **THEN** that link stands and the file is reported with the other movie's name

### Requirement: A second run migrates only what is new
Running again SHALL migrate the titles that are new in the app. For a title the connection migrated before, it SHALL link a file of the app's that has become visible in Axis's index, linked to nothing and not unlinked by hand, and SHALL mark as migrated and brought over a file of it that only identification linked; a hold kept because the app had a file Axis did not see SHALL end once its files are found. It SHALL NOT make a second movie, series or link for anything in Axis. A title Axis manages already SHALL keep its monitoring, profile, library folder and other links as they are in Axis. A title the connection migrated and a person removed in Axis since SHALL be skipped as "Removed in Axis after it was migrated". A title the app no longer has SHALL change nothing in Axis.

#### Scenario: Twice
- **WHEN** a run is made twice with nothing changed in Radarr
- **THEN** the second run migrates nothing and Axis holds what it held after the first, with no second history line

#### Scenario: A disk that came back
- **WHEN** a movie's file was not seen by the first run and is in the index at its path at the second
- **THEN** the second run links it

#### Scenario: Changed in Axis since
- **WHEN** a migrated movie's quality profile was changed in Axis and Radarr still names the old one
- **THEN** a second run leaves the movie's profile as it is in Axis

#### Scenario: Removed in Axis
- **WHEN** a person removed a migrated movie in Axis and Radarr still has it
- **THEN** a second run skips it as "Removed in Axis after it was migrated"
