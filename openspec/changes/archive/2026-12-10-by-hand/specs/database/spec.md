## ADDED Requirements

### Requirement: The database check reports a step made by hand left unfinished
`axisd --check-database` SHALL also report, as `step-unfinished`, each record of intent of a file renamed to match its link, and each removed duplicate marked as being put back, begun more than two hours before and never finished, naming the file and where it is. A file in the recycle folder of a duplicate being put back SHALL be accounted for by its row, not reported as a file that no record names.

#### Scenario: A rename and a put back left unfinished
- **WHEN** a record of intent of a rename is a day old, another a moment old, and a duplicate has been marked as being put back for a day, its file still in the recycle folder
- **THEN** the day-old rename and the put back are `step-unfinished` findings, the one a moment old is not, and the file in the recycle folder is not reported
