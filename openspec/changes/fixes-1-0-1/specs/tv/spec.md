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
The removal of a series SHALL have its own page (`GET /series/<id>/remove`, administrators only), reached from "Remove" under the series' name, from "Remove this series" in its settings card, and from "Remove" on its title's page. The page SHALL write nothing, SHALL show the review of the files, and SHALL have no choice of its own for the files: its form SHALL have the removal's tick ("Yes, remove this series"), a sentence saying what each button does, and two buttons, "Remove, and keep its files" first and "Remove, and delete its N files" second, drawn as dangerous; the second SHALL be there only when the files can be deleted now. A post SHALL carry exactly one of the two buttons; one that carries both, neither, a value other than `yes`, or a field of the earlier form (`files`, `files_confirm`) SHALL be refused with 400, and nothing SHALL be removed. With its files, the series SHALL be removed at once and its files deleted by a job as the import's requirement says; the administrator SHALL be taken to the list of series, whose notice SHALL say that the series was removed and that its N files are being deleted and wait in the recycle folder for the retention, read from the job, with a link to the job. Without its files, the notice SHALL say that its files were not touched and how to delete them. A post that is not complete SHALL change nothing (400); one whose review changed, or that something is in the way of, SHALL change nothing and show the page again (409). Every post SHALL be audited with the person, the count and the size. The page SHALL be in cards, in this order: "What is deleted: N files (size) in <folder>", naming the folder all the files are in and each file by its path below it; the confirmation, in a card titled "Remove this series"; and "What stays", with the files of the series that stay and why and the other files of the folders. Nothing that stays SHALL be shown between the list of what goes and the buttons.

#### Scenario: The cards in order
- **WHEN** an administrator opens the removal's page of a series whose files are in two season folders of its folder
- **THEN** the page shows "What is deleted: 3 files (size) in Harbour Lights (2024)" listing "Season 01/Harbour Lights (2024) - S01E01.mkv", then "Remove this series" with its buttons, then "What stays"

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

### Requirement: The files of one season can be deleted
An administrator SHALL be able to delete the files of one season and keep the series, from "Delete this season's files" ("Delete the files of the specials") among the season's controls, which a folded season SHALL show from its counts without reading its rows when it has a file. The page (`GET /series/<id>/season/<n>/delete`) SHALL write nothing, SHALL show the review, and SHALL have "Stop monitoring this season" ticked, saying that otherwise Axis sees its episodes as missing and downloads them again. The page SHALL be in cards, in this order: "What is deleted: N files (size) in <folder>", each file by its path below that folder; the confirmation, in a card titled "Delete these files"; and "What stays". The post SHALL need its tick and the page's digest, SHALL stop monitoring the season when that box is ticked, and SHALL be refused while a download for an episode of the season is on the way. After it the series' page SHALL open at the season, and SHALL say how far the deletion is, with a link to its job, until an hour after the job ends.

#### Scenario: The cards in order
- **WHEN** an administrator opens the deletion of season 1's files
- **THEN** the page shows "What is deleted: 3 files (size) in Harbour Lights (2024)/Season 01" listing each file by its name, then "Delete these files" with its ticks and its button, then "What stays"

#### Scenario: Deleted, the season no longer monitored
- **WHEN** an administrator confirms the deletion of season 1's files with the box ticked
- **THEN** season 1 is not monitored, the series' page opens at season 1 and says its files are being deleted, and once the job ran they are in the recycle folder and season 2's files are where they were

#### Scenario: A download on the way
- **WHEN** a download for an episode of season 1 is on the way
- **THEN** the page says so and offers no confirmation, and a post is refused with nothing done
