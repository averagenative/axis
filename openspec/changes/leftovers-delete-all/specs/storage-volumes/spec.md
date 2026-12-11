## ADDED Requirements

### Requirement: An empty folder is removed by the volume write layer
The volume write layer SHALL be able to remove one empty folder by its name and inode, through a write guard, for the deletion of a client's empty leftover folders: only a folder with the inode the caller looked at, on the volume's own filesystem, never a symbolic link or anything else at the name, and only by one removal of that folder's name that the system refuses for a folder holding any entry, so that nothing in a folder that is not empty is ever removed. It SHALL say when the folder is not empty, gone, not a folder, another folder, or another filesystem, and it SHALL prove the volume again first and refuse while storage is read-only or the volume is mounted read-only.

#### Scenario: Not empty
- **WHEN** the folder holds a file, or only an empty folder
- **THEN** it is left whole and the outcome says it is not empty

#### Scenario: Another folder at the name
- **WHEN** the folder at the name is not the inode the caller looked at, or the name is a symbolic link or a file
- **THEN** it is left as it is

#### Scenario: Read-only
- **WHEN** storage is made read-only after the write guard was taken
- **THEN** the removal is refused and the folder stays
