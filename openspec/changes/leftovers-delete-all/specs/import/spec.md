## RENAMED Requirements

- FROM: `### Requirement: Leftovers in the clients' folders are listed and deleted one at a time`
- TO: `### Requirement: Leftovers in the clients' folders are listed, and deleted one at a time or many after a review`

## MODIFIED Requirements

### Requirement: Leftovers in the clients' folders are listed, and deleted one at a time or many after a review
Administrators SHALL have a page, reached from the Downloads page and the dashboard while it is not empty, that lists for each download client with a folder of Axis's own (its category or label folder, through its path mapping) what is in that folder that no download Axis follows and no import still open accounts for: its name, size, when it changed, and whether Axis's rules would let it be deleted and why not. Every download Axis follows at that client that is not finally closed SHALL account for its entry by what the client says of it now (its place, in progress too, or its name), and a torrent left seeding by its place; while one has no place known (being sent, or not listed, or the client cannot be asked), no entry SHALL be offered for deletion, each saying it may belong to that download. A name the client gives a download it has not finished (a job being unpacked, an incomplete file) SHALL never be offered; a failed job's folder SHALL be the client's while it still lists that job, and a leftover a person may delete once it does not. When the client's list cannot be had, is not whole, or holds what Axis could not read, or a download is kept loose in the folder, nothing (no top-level entry) SHALL be offered, the page saying why; an entry whose name differs from a download's only by case or Unicode normalisation SHALL NOT be offered. The count the Downloads page and the dashboard show SHALL be of what a person can delete; the rest SHALL be listed apart. The list SHALL be bounded and SHALL delete nothing. Each entry SHALL have a deliberate, confirmed Delete posted with the session's CSRF field that asks every rule again and goes through the volume write layer's strict removal: only one name directly in the client's folder for Axis, the very entry listed, never following a symbolic link, never entering another filesystem, never while storage is read-only or the volume is offline or mounted read-only. An entry that vanished between the list and the Delete SHALL be said to be gone, not an error.

Each client's card SHALL also offer, when it has an entry that can be deleted, "Delete every leftover that can be deleted" with their number and size and, when it has an empty folder that can be deleted, "Delete the empty folders" with their number; an empty folder is a folder with no entry at all, and a folder that holds only empty folders SHALL NOT be one. Each SHALL lead to a review that writes nothing and shows the client, its folder for Axis, the disk, the number of entries and their size, and the first entries by name with how many more, says that deleting is for good and cannot be undone, and asks for one box to be ticked. The confirmation SHALL be posted with the session's CSRF field from the same origin by an administrator, and SHALL be bound to the review: to the very entries reviewed (each by its name and inode), to the client's folder for Axis as reviewed, to the client, the action and the person, once only, and within a time limit; a confirmation that is not so bound SHALL be refused and SHALL delete nothing. Only reviewed entries SHALL be deleted, each through the same deletion as one entry's Delete, with the client and every other client whose mappings reach the folder asked again and every rule checked again as Axis comes to it: an entry that a download or an import accounts for by then, that is in use at the client, that cannot be told apart from what the client has, that is not Axis's, or that changed since the review SHALL be left (an entry changed when another inode has its name, when its modification time is not the one the review saw, or when it, or for a folder the folder or anything inside it at any depth, has a change time at or after the moment the review began, so that a file written to or a name added or removed anywhere inside a reviewed folder leaves the whole folder, checked before the first name of it is removed; an equal time counts as changed), and an empty folder SHALL be removed alone by one removal that the system refuses for a folder holding anything, so that what is in it is never removed. When the whole folder is blocked (a client cannot be asked, its list is not whole or not readable, the folder is not the client's own, the client's folder for Axis is not the one reviewed, storage is read-only, the volume is offline or mounted read-only), Axis SHALL delete nothing more. The deletion SHALL hold no database transaction or lock across entries, SHALL be bounded in time, with what it did not reach said and left for a new review, and SHALL run only when a person confirms it. The page that follows SHALL say how many were deleted, how many were left and why, grouped by reason, which failed and with what error, and what is left; one line in the audit log SHALL record the action with its counts.

#### Scenario: Listed
- **WHEN** an administrator opens the page and the client's folder for Axis holds a folder of a download given up on and the folder of a download Axis still follows
- **THEN** the first is listed with its size and whether it may be deleted, and the second is not listed

#### Scenario: Deleted
- **WHEN** the administrator confirms the deletion of a listed folder
- **THEN** it is deleted with what is in it, through the strict removal

#### Scenario: In progress, seeding, unfinished
- **WHEN** the folder holds a download in progress the client names, a torrent left seeding, and an unpacking job's folder
- **THEN** the first two are not listed, and the third is listed and never offered for deletion

#### Scenario: A download whose place is not known
- **WHEN** a download Axis follows at the client is being sent
- **THEN** no entry is offered for deletion, each saying it may belong to that download

#### Scenario: The list fails
- **WHEN** the client cannot list what it has, or lists something Axis cannot read
- **THEN** nothing is offered for deletion, and the count is 0

#### Scenario: A failed job
- **WHEN** the folder holds a failed job's folder its client no longer lists, and a job being unpacked
- **THEN** the first may be deleted and is counted, the second is listed and neither offered nor counted

#### Scenario: Gone since the list
- **WHEN** the entry was deleted by something else after the list was made
- **THEN** the page says it was already gone

#### Scenario: Read-only
- **WHEN** storage is read-only
- **THEN** nothing is deleted and the page says why

#### Scenario: Not for others
- **WHEN** a user who is not an administrator opens the page, or a post lacks the CSRF field
- **THEN** it is refused

#### Scenario: The two buttons
- **WHEN** the client's folder for Axis holds three empty folders, a folder with a file, and a loose file, all of which may be deleted
- **THEN** the card offers "Delete the empty folders (3)" and "Delete every leftover that can be deleted (5, SIZE)"

#### Scenario: The review writes nothing
- **WHEN** an administrator opens the review of the empty folders, or of every leftover
- **THEN** the page lists what would be deleted, and no file, folder or count changes; a user who is not an administrator is refused it

#### Scenario: A folder that got a file after the review
- **WHEN** after the review of the empty folders one of them gets a file, another gets one just before Axis removes it, and a new empty folder appears
- **THEN** the other empty folders are deleted, the two folders stay with their files, the new empty folder stays, and the page says two were not empty

#### Scenario: A folder that changed deeper inside
- **WHEN** after the review of every leftover a file is added in a subfolder of a reviewed folder, a file inside another reviewed folder is written to in place with its modification time put back, and a reviewed loose file is replaced
- **THEN** each of those entries is left whole, with everything in it, and said to have changed since the review, and what did not change is deleted

#### Scenario: A block in the middle of a run
- **WHEN** the client can no longer be asked after some entries were deleted
- **THEN** what was deleted stays deleted and is reported as deleted, nothing more is deleted, and the page says how many were not reached

#### Scenario: A confirmation that cannot be taken
- **WHEN** a confirmation arrives for a client that has a run going, or while Axis is busy or stopping
- **THEN** it is refused with 409 or 503, nothing is deleted, and the review is kept so that it can be confirmed again

#### Scenario: An entry that became a download's
- **WHEN** after the review of every leftover one entry becomes the place of a download Axis follows, a reviewed folder gets a file, and a new entry appears
- **THEN** the others are deleted, the download's entry is left and said to be in use, the folder is left with its files and said to have changed, and the new entry stays

#### Scenario: The whole folder is blocked
- **WHEN** after the review the client cannot be asked what it has, storage is read-only, or another client keeps Axis's downloads in the same folder
- **THEN** nothing is deleted and the page says why

#### Scenario: A confirmation that is not the review's
- **WHEN** a confirmation names no review kept, a review already confirmed, a review of another client or of the other action, or another person's review
- **THEN** it is refused and nothing is deleted

#### Scenario: Out of time
- **WHEN** the time a run may take is up before every reviewed entry was reached
- **THEN** no further entry is begun, and the page says how many were not reached and to review again
