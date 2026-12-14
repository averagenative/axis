## MODIFIED Requirements

### Requirement: A series on disk can be managed
An administrator SHALL be able to manage a series on disk from its page with a quality profile, a destination and a choice of what to monitor (future episodes by default, every episode, or nothing). Managing SHALL search for nothing. Its episodes on disk SHALL count as in the library, and only the missing episodes it monitors SHALL be wanted. Upgrades of the episodes on disk SHALL follow the quality profile. Removing the series without its files SHALL touch no file, and the series SHALL be listed again as a series on disk.

#### Scenario: Manage
- **WHEN** an administrator manages a series on disk monitoring future episodes
- **THEN** no search is made, its episodes on disk are in the library, and the page says Axis manages it now

#### Scenario: Remove
- **WHEN** an administrator removes a managed series whose files are on disk with "Remove, and keep its files"
- **THEN** no file is touched, the page says Axis no longer manages it and that its files were not touched, and it is listed as a series on disk

#### Scenario: Every identified series
- **WHEN** an administrator uses "Manage every identified series" on a TV root
- **THEN** each identified series is managed with its files, monitoring future episodes or nothing, and none is searched for

### Requirement: A series can be removed with its files
The removal of a series SHALL have its own page (`GET /series/<id>/remove`, administrators only), reached from "Remove" under the series' name, from "Remove this series" in its settings card, and from "Remove" on its title's page. The page SHALL write nothing, SHALL show the review of the files, and SHALL have no choice of its own for the files: its form SHALL have the removal's tick ("Yes, remove this series"), a sentence saying what each button does, and two buttons, "Remove, and keep its files" first and "Remove, and delete its N files" second, drawn as dangerous; the second SHALL be there only when the files can be deleted now. A post SHALL carry exactly one of the two buttons; one that carries both, neither, a value other than `yes`, or a field of the earlier form (`files`, `files_confirm`) SHALL be refused with 400, and nothing SHALL be removed. With its files, the series SHALL be removed at once and its files deleted by a job as the import's requirement says; the administrator SHALL be taken to the list of series, whose notice SHALL say that the series was removed and that its N files are being deleted and wait in the recycle folder for the retention, read from the job, with a link to the job. Without its files, the notice SHALL say that its files were not touched and how to delete them. A post that is not complete SHALL change nothing (400); one whose review changed, or that something is in the way of, SHALL change nothing and show the page again (409). Every post SHALL be audited with the person, the count and the size.

#### Scenario: The page
- **WHEN** an administrator opens the removal's page of a series with files
- **THEN** the page lists the files that would go, has no radio button and no tick for the files, and has "Remove, and keep its files" before "Remove, and delete its 3 files", the second drawn as dangerous

#### Scenario: A post that does not make sense
- **WHEN** an administrator posts the removal with both buttons, with neither, or with `files=yes&files_confirm=yes` from a page drawn by 1.0.0
- **THEN** the answer is 400, and the series and its files are as they were

#### Scenario: Removed with its files
- **WHEN** an administrator ticks "Yes, remove this series" and presses "Remove, and delete its 3 files"
- **THEN** the series is gone, its history says it was removed with its files and by whom, the list of series says "Harbour Lights (2024) was removed. Its 3 files are being deleted (they wait in the recycle folder for 2 days)" with a link to the job, and once the job ran its files are in the recycle folder and its emptied folders are gone

#### Scenario: Nothing can be deleted
- **WHEN** the import module is not running
- **THEN** the page says why its files cannot be deleted now, and has only "Remove, and keep its files"

#### Scenario: A viewer
- **WHEN** a user who is not an administrator asks for the removal's page, or posts it
- **THEN** the answer is 403, and no page of the series shows a link to it
