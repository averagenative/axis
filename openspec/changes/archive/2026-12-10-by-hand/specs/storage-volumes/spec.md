## ADDED Requirements

### Requirement: A library file is renamed in its folder, and a recycled file put back, never over a name
The volume write layer SHALL be able to give a library file a new name in its own folder, and to put a file of the volume's recycle folder back at a place in a folder of the volume, through a write guard: one rename of the regular file with the inode the caller checked that never replaces a name (where the filesystem has no rename that refuses to replace, a link that is checked and then the removal of the old name), so that the file has one of its names at every moment. A name that is taken SHALL be refused, both files keeping their names; another inode, a symbolic link, a name that is not one component or is one of Axis's own (a temporary name, the recycle folder, the work area), another filesystem, read-only storage and a volume that does not prove itself SHALL be refused, changing nothing. A file put back SHALL be the regular file at its recorded place in the recycle folder with its recorded inode and size, reached without a link. The file's data, mode, owner and times SHALL be unchanged, and both folders SHALL be flushed to the disk after.

#### Scenario: The new name is taken
- **WHEN** a library file is renamed to a name another file has in its folder
- **THEN** it is refused, and both files keep their names and their content

#### Scenario: A recycled file put back where a file is again
- **WHEN** a recycled file is put back to a place another file has taken
- **THEN** it is refused, and both files are as they were
