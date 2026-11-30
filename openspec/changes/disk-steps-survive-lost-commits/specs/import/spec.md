## ADDED Requirements

### Requirement: A retired file's record is finished by the next run
The record that an upgrade's old file (or its subtitle) was moved into the recycle folder, and the record that a placed file was linked to its title, SHALL be made again after a deadlock or a lock not had in time, and when their answer was lost SHALL be read before they are made again or reported failed. When the record of a file moved into the recycle folder still cannot be made, the run SHALL stop instead of reporting the file as not moved, and SHALL NOT record the import. The next run SHALL finish that record from where the file is: in the recycle folder, its recycle row is kept and, when it is no longer at its place in the library, its old index row and its link to the title are dropped in the same transaction; the run SHALL NOT retire it again, and SHALL then record the upgrade. The file SHALL be looked for under every name the volume write layer could have given it there, built by the write layer's own rule (a long name cut to leave room for the number), and it SHALL be taken as not moved only when that place is proven absent: a recycle folder or a name that cannot be looked at now (an I/O error, access refused, no descriptor left) SHALL keep the row, and the import SHALL stop, saying why, look again a few times, then wait for a person.

#### Scenario: The record fails after the old file moved
- **WHEN** an upgrade has moved the old film (or its subtitle) into the recycle folder and its record cannot be made
- **THEN** the run stops, the import is not recorded, and the next run finishes the record, retires nothing twice, says nothing of a file that stayed, and records the upgrade with the film linked to its new file only

#### Scenario: The run dies after the old file moved
- **WHEN** the daemon stops between the move of the old film into the recycle folder and its record
- **THEN** the next run finishes the record and records the upgrade, as above

#### Scenario: A long name given a number
- **WHEN** the old film's name is 250 bytes long and its own name is taken in the recycle folder, so that it was moved there under a numbered name, and the run stopped before its record
- **THEN** the next run finds it under that name, finishes the record and records the upgrade, as above; so does the cleanup's recovery for a duplicate removed by hand

#### Scenario: The recycle folder cannot be read
- **WHEN** the next run cannot look at the place in the recycle folder where the old file was moved
- **THEN** the record is kept, nothing is retired or moved, and the import waits saying the place cannot be looked at now; once it can, the record is finished as above

#### Scenario: The record's answer lost
- **WHEN** the record of an old file moved into the recycle folder commits and its answer is lost, or is ended as a deadlock once
- **THEN** the upgrade is recorded in the same run, each old file in the recycle folder once and recorded there

#### Scenario: The link's answer lost
- **WHEN** the record that links the new file to its title commits and its answer is lost
- **THEN** the record is read, taken for made, and the import goes on in the same run

#### Scenario: The link lost in a run taken up again
- **WHEN** a run taken up again after an earlier run linked the new file, whose link was undone since, loses its own link before its COMMIT
- **THEN** the link is made again, and the import is recorded with the new file linked to its title
