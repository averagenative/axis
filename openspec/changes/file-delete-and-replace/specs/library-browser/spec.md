## MODIFIED Requirements

### Requirement: Library actions
An administrator SHALL be able to request a scan of a root and a re-probe of a file or of the files under a folder; other users SHALL NOT. These actions SHALL only create jobs. A re-probe of a file that is marked missing SHALL NOT be offered, and a request for one SHALL be refused with 409 and no job.

#### Scenario: Scan now
- **WHEN** an administrator requests a scan of a root twice in quick succession
- **THEN** one scan job is queued

#### Scenario: Re-probe folder is capped
- **WHEN** an administrator requests a re-probe of a folder holding more files than the cap
- **THEN** probes are queued up to the cap and the page says the request was capped

#### Scenario: Non-administrator refused
- **WHEN** a non-administrator sends an action request
- **THEN** the response is 403 and no job is created

#### Scenario: Offline volume refused
- **WHEN** an administrator sends an action request for a root, folder or file on a volume that is not online
- **THEN** the response is 409 and no job is created

#### Scenario: A missing file is not read again
- **WHEN** an administrator opens the page of a file that is marked missing
- **THEN** the page does not offer "Read this file again", and a request to read it again is answered 409 with no job

## ADDED Requirements

### Requirement: Delete or replace a file from its page
For an administrator, while the imports module is on, the page of a file SHALL offer what can be done with the file in its state, and SHALL show none of it to anyone else. For a file that is present: "Delete this file" and "Delete and search for a replacement", each through a review first (see the import capability), or one sentence saying why it cannot be deleted now (pinned, a disk that cannot be written, read-only storage, a downloads root, linked to more than one title), and one sentence saying why no search can be asked when that is so. For a file that is marked missing: "Search for a replacement", a person's Search now of what the file was a file of under the same conditions, and "Remove this record now". For a file that one complete scan missed: one sentence saying that the next complete scan decides. "Remove this record now" SHALL show a confirmation that writes nothing, and SHALL then remove the file's record at once by the statement the scans use for the record of a file missing for 30 days, under the lock its root's conclusions are made with; its link and what was read of it SHALL go with it, and nothing on any disk SHALL be looked at or touched. It SHALL be refused, with nothing changed, for a file that is present or only suspected, while a scan of its disk is running, and for someone who is not an administrator. The statement that removes the records of every missing file of a root SHALL refuse to run sooner than the scan's retention, so that "Remove this record now" can only ever remove the one file it names; an out-of-range disk id SHALL be a refusal, not an error. Every action SHALL be a post with the session's CSRF token, and SHALL be recorded with the user.

#### Scenario: A viewer
- **WHEN** a viewer opens the page of a file that is present, or of one that is missing
- **THEN** the page offers no deletion, search or removal, and every post of them is answered 403

#### Scenario: A missing file searched for
- **WHEN** an administrator selects Search for a replacement on the page of the missing file of a monitored movie
- **THEN** one search of the movie is queued, and selecting it again queues no second search

#### Scenario: A missing file's record removed
- **WHEN** an administrator confirms Remove this record now for a missing file
- **THEN** its record, its link and its analysis are gone, nothing on the disk is touched, and the file's page answers 404

#### Scenario: A present file's record is kept
- **WHEN** an administrator posts Remove this record now, or Search for a replacement, for a file that is present
- **THEN** the answer is 409 and nothing is changed

#### Scenario: Only suspected
- **WHEN** one complete scan missed a file and an administrator opens its page
- **THEN** the page says that the next complete scan decides, and a post of either action is refused
