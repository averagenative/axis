## MODIFIED Requirements

### Requirement: A series on disk can be managed
An administrator SHALL be able to manage a series on disk from its page with a quality profile, a destination and a choice of what to monitor (future episodes by default, every episode, or nothing). Managing SHALL search for nothing. Its episodes on disk SHALL count as in the library, and only the missing episodes it monitors SHALL be wanted. Upgrades of the episodes on disk SHALL follow the quality profile. Removing the series without its files SHALL touch no file, and the series SHALL be listed again as a series on disk.

#### Scenario: Manage
- **WHEN** an administrator manages a series on disk monitoring future episodes
- **THEN** no search is made, its episodes on disk are in the library, and the page says Axis manages it now

#### Scenario: Remove
- **WHEN** an administrator removes a managed series whose files are on disk, keeping "Remove the series only"
- **THEN** no file is touched, the page says Axis no longer manages it, and it is listed as a series on disk

#### Scenario: Every identified series
- **WHEN** an administrator uses "Manage every identified series" on a TV root
- **THEN** each identified series is managed with its files, monitoring future episodes or nothing, and none is searched for

## ADDED Requirements

### Requirement: A series can be removed with its files
The removal of a series SHALL have its own page (`GET /series/<id>/remove`, administrators only), reached from "Remove" under the series' name, from "Remove this series" in its settings card, and from "Remove" on its title's page. The page SHALL write nothing and SHALL offer "Remove the series only", selected, and "Also delete its N files (size) in <folder>", with the review of the files and a tick of its own; deleting SHALL need that choice, its tick and the removal's tick. With its files, the series SHALL be removed at once and its files deleted by a job as the import's requirement says; the administrator SHALL be taken to the job's page. A post that is not complete SHALL change nothing (400); one whose review changed, or that something is in the way of, SHALL change nothing and show the page again (409). Every post SHALL be audited with the person, the count and the size.

#### Scenario: The default
- **WHEN** an administrator opens the removal's page of a series with files
- **THEN** "Remove the series only" is selected, the files' choice is not, and the page lists the files that would go

#### Scenario: The files without their tick
- **WHEN** an administrator posts the removal with the files chosen but without "Yes, delete these N files too"
- **THEN** the answer is 400, and the series and its files are as they were

#### Scenario: Removed with its files
- **WHEN** an administrator posts both ticks and the page's digest
- **THEN** the series is gone, its history says it was removed with its files and by whom, the job's page is next, and once the job ran its files are in the recycle folder and its emptied folders are gone

#### Scenario: A viewer
- **WHEN** a user who is not an administrator asks for the removal's page, or posts it
- **THEN** the answer is 403, and no page of the series shows a link to it

### Requirement: The files of one season can be deleted
An administrator SHALL be able to delete the files of one season and keep the series, from "Delete this season's files" ("Delete the files of the specials") among the season's controls, which a folded season SHALL show from its counts without reading its rows when it has a file. The page (`GET /series/<id>/season/<n>/delete`) SHALL write nothing, SHALL show the review, and SHALL have "Stop monitoring this season" ticked, saying that otherwise Axis sees its episodes as missing and downloads them again. The post SHALL need its tick and the page's digest, SHALL stop monitoring the season when that box is ticked, and SHALL be refused while a download for an episode of the season is on the way. After it the series' page SHALL open at the season, and SHALL say how far the deletion is, with a link to its job, until an hour after the job ends.

#### Scenario: Deleted, the season no longer monitored
- **WHEN** an administrator confirms the deletion of season 1's files with the box ticked
- **THEN** season 1 is not monitored, the series' page opens at season 1 and says its files are being deleted, and once the job ran they are in the recycle folder and season 2's files are where they were

#### Scenario: A download on the way
- **WHEN** a download for an episode of season 1 is on the way
- **THEN** the page says so and offers no confirmation, and a post is refused with nothing done
