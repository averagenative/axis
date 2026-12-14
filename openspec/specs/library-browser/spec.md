# library-browser Specification

## Purpose
Looking at the library: the pages that show what is on each volume, walk its folders, list and filter its files, and explain each file's state, at a cost that does not grow with the size of the library.
## Requirements
### Requirement: Volumes and roots overview
The daemon SHALL provide a page listing every volume with its state, capacity, used and free space, and under it each root with its file count, total size and the time of its last completed scan.

#### Scenario: Overview
- **WHEN** a logged-in user opens the Library page
- **THEN** each volume and root is listed with its state, totals and last completed scan time

#### Scenario: Offline volume
- **WHEN** a volume is offline
- **THEN** it is listed as offline with its last known totals, and its actions are unavailable

### Requirement: Folder view
The daemon SHALL let a user walk a root's folders, showing for each folder its direct children with file counts and total sizes as of the last completed scan.

#### Scenario: Walking down
- **WHEN** a user opens a folder
- **THEN** its sub-folders and files are listed with sizes, and a breadcrumb leads back to the root

#### Scenario: Totals reflect completed scans only
- **WHEN** a scan of a root is interrupted
- **THEN** folder totals for that root are unchanged from the last completed scan

#### Scenario: Folders with nothing in them
- **WHEN** a folder holds no present file, directly or in any folder below it
- **THEN** it is not listed, and the totals of the folders above it do not count it

### Requirement: Filterable file list
The daemon SHALL provide a list of files across all roots that can be filtered by kind, container, video codec, resolution class, HDR format, audio codec, pinned state, probe state, size range and name, sorted by a supported column, and paged.

#### Scenario: Filter
- **WHEN** a user filters by video codec HEVC and resolution class 2160p
- **THEN** only files whose main video stream matches both are listed

#### Scenario: Unknown filter refused
- **WHEN** a request carries a filter name or value the daemon does not define
- **THEN** the response is 400

#### Scenario: Name text too short to search
- **WHEN** a request filters by a name of fewer than three characters
- **THEN** the response is 400

#### Scenario: Stable paging
- **WHEN** files are added to the index while a user pages through a list
- **THEN** no file already shown is repeated and none between the pages is skipped

#### Scenario: Nothing from a name in a link
- **WHEN** a page lists files and folders
- **THEN** every link and cursor in it is made of numbers and fixed text, and names appear only as text

### Requirement: File detail
The daemon SHALL provide a page for each file showing its location, size, times, link count, whether and why it is pinned, its scan state, and each probed stream with its properties, or the probe error.

#### Scenario: Streams
- **WHEN** a user opens a probed video file
- **THEN** the page lists its video, audio and subtitle streams with codec, dimensions or channels, language and HDR format

#### Scenario: Pinned reason
- **WHEN** a user opens a pinned file
- **THEN** the page states why it is pinned

#### Scenario: Probe failure
- **WHEN** a user opens a file whose probe failed
- **THEN** the page shows the recorded error

### Requirement: File names are shown safely and exactly
File and folder names SHALL be escaped in every page, and a name that is not valid UTF-8 SHALL be listed, openable, and shown in an exact escaped form on its detail page.

#### Scenario: Markup in a name
- **WHEN** a file name contains HTML markup
- **THEN** it is displayed as text

#### Scenario: Name that is not UTF-8
- **WHEN** a file name is not valid UTF-8
- **THEN** the file appears in lists with a marker, its detail page opens, and the page shows the exact bytes in escaped form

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

### Requirement: Live library state
The Library pages SHALL show scan progress and volume state changes without a reload.

#### Scenario: Scan progress
- **WHEN** a scan of a root is running while the overview is open
- **THEN** the root shows the scan's progress as it advances

#### Scenario: List changed notice
- **WHEN** a scan of a root completes while a list of its files is open
- **THEN** the page shows a notice offering to reload the list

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

### Requirement: Files a person removed are forgotten at once
On All files, with the scan state "Not found by the last scan (suspected)" or the scan state "Missing", an administrator SHALL get one plain form: a tick box on each such file, the button "I removed these: forget them now", and a button for every file of the list that says how many it takes (at most 500). A library folder's page SHALL link an administrator to that list for the folder and the folders below it. Anyone else SHALL see the list with no form, and their post SHALL be refused with 403. The post SHALL carry the CSRF token, SHALL name at most 500 files, and for the second button SHALL take what the list's filter holds when it is posted, at most 500, and SHALL be refused with 409, removing nothing, when a complete scan finished after the list was shown. For each file Axis SHALL look on its disk first, read only, through its volume's guard: a file that is not there, while the guard still holds after the look, SHALL be marked missing and its record removed as the scans conclude, with its links, under the lock of its root's conclusions; a file that is there after all SHALL be left as it is for the next scan, not marked present; a file whose disk is away or does not answer, or that cannot be looked at, SHALL be left as it is. Nothing on any disk SHALL be changed. The answer SHALL be a redirect back to the list whose notice says how many records were removed and what became of the others.

#### Scenario: The ticked files
- **WHEN** an administrator ticks a file they removed, a file that is still on its disk and a file whose record was removed since, and selects I removed these: forget them now
- **THEN** the first file's record is removed, the second stays suspected, and the notice says 1 record was removed, 1 file is on its disk after all and is left for the next scan, and 1 was not in the index any more

#### Scenario: The disk is away
- **WHEN** the disk of a ticked file cannot be found when the form is posted
- **THEN** the file's record stays, and the notice says it is on a disk that is away

#### Scenario: Every file of the list after a newer scan
- **WHEN** a complete scan finished after the list was shown and an administrator selects the button for every file of the list
- **THEN** the answer is 409, nothing is removed, and the page asks to load the list again

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator opens the list or posts the form
- **THEN** the list shows no tick box and no button, and the post is refused with 403

