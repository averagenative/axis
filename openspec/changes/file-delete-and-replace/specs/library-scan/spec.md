## MODIFIED Requirements

### Requirement: Missing files need confirmation
The scanner SHALL mark a file missing only after it was absent in two completed scans at least an hour apart, and SHALL delete its record only 30 days later. An administrator MAY remove the record of a file that is marked missing earlier, from the file's page (see the library-browser capability), by the same statement for that one file; nothing else SHALL remove the record of a missing file before its 30 days.

#### Scenario: First absence
- **WHEN** a recorded file is absent in one completed scan
- **THEN** it is marked as suspected missing and its record is otherwise intact

#### Scenario: Second absence
- **WHEN** it is still absent in a later completed scan at least an hour after the first
- **THEN** it is marked missing

#### Scenario: File reappears
- **WHEN** a suspected-missing or missing file is seen again
- **THEN** it returns to normal with its previous record

#### Scenario: Cancelled scan confirms nothing
- **WHEN** a scan is cancelled or interrupted by shutdown
- **THEN** no file's missing status changes because of it

#### Scenario: Removed early by a person
- **WHEN** an administrator removes the record of a file that was marked missing an hour ago
- **THEN** its record is gone at once, and no other file's record changes
