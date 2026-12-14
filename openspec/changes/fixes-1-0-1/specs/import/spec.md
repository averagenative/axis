## MODIFIED Requirements

### Requirement: A title's files are deleted through the recycle folder, by a person's choice, in a job
Axis SHALL delete the files of a movie, a series or one season of a series only when an administrator chose it on a page that showed, before anything was done, the files that go, the files of the title that stay with why, the other files of their folders, which stay, the folders, the disks and where the files go and for how long. What goes SHALL be the video files that Axis links to the title (to the series or an episode of the season, or to the movie), for a whole series also the video files that identification ties to its title and places on no episode of it (the series' "Files on disk on no episode"), for a series on disk that Axis does not manage the video files that identification ties to its title, and the subtitle files beside each whose names begin with its name and that belong to no other video of the folder; nothing else. A file SHALL stay, named with its reason, when it holds an episode outside the season or is linked to another title, when it has another name on its disk or is pinned by a download, when it is a symbolic link, when it lies in a downloads folder, when the last scan did not find it, and a subtitle when its video stays. The request SHALL be refused, with nothing done and the reason said, while read-only storage is on, while a disk of its files is offline, not the disk recorded or mounted read-only, while an import of the title is open, while a deletion of the title's files is queued or running, while a conversion of one of its files is under way, when more than 5,000 files would go or their list would not fit in a job's payload, and when what would be deleted differs from what the page showed. The files SHALL be moved by one job, one file at a time, each checked again just before (the same file on its disk, still the title's and no other's, a file that identification alone tied to the title still tied to it, no import of the title opened, no conversion) and moved into the recycle folder of its own disk as a removed duplicate is, kept for `import.recycle_retention` and cleaned by the same job; the library's index SHALL drop each file as it moves. A folder SHALL be removed only after every file was looked at, only if it is empty then, by one removal of an empty folder, never following a link and never a library folder. When a disk cannot be written, or an import of the title opens, the job SHALL stop, remove no folder, and say how many files it did not look at; those SHALL stay where they were. The title's history SHALL say who asked, what went, how big, where, until when, what stayed and why.

#### Scenario: A season's files
- **WHEN** an administrator deletes the files of season 1 of a series whose season 1 folder holds two episode files, a subtitle of the first and an `.nfo`
- **THEN** the two files and the subtitle are in the recycle folder of their disk, the same files, out of the library's index; the `.nfo` and the season folder stay; season 2 is untouched; and the history says who, how many, how big, and what stayed

#### Scenario: A file that holds an episode of another season
- **WHEN** a season's files are deleted and one file holds S01E04 and S02E01
- **THEN** that file stays, and the page and the history say it also holds S02E01

#### Scenario: A hard link
- **WHEN** a file of the title has a second name on its disk
- **THEN** it stays, and the page says that deleting this name would free no space

#### Scenario: A disk away
- **WHEN** a disk that holds one of the title's files is offline
- **THEN** nothing is deleted, the title is not removed, and the page says the disk is offline

#### Scenario: A disk lost midway
- **WHEN** the disk is unplugged after the job moved one of three files
- **THEN** the job stops, the moved file is in the recycle folder and out of the index, the other two are where they were and in the index, no folder is removed, and the history says two files were not looked at; a second run takes them and removes the season folder once it is empty

#### Scenario: A page out of date
- **WHEN** a file of the season was added after the page was shown, and the administrator confirms
- **THEN** nothing is done, and the page is shown again as it is now, saying it changed

#### Scenario: A file that identification ties to another title meanwhile
- **WHEN** a series is removed with its files, one of them a file on no episode that identification tied to it, and identification ties that file to another title before the job reaches it
- **THEN** that file stays, and the history says Identify no longer ties it to this title

### Requirement: Every blocked import that a person checked can be imported anyway at once
The Imports page SHALL offer an administrator, when at least one listed blocked import is one whose own page offers "Import anyway", one form that wraps the card's table of blocked imports: each such row SHALL have a box in a first "Include" column, ticked, named for a screen reader with the import's title; a row that "Import anyway" cannot override SHALL have no box; the form SHALL have a required tick ("I checked: these are the right files") and the button "Import the selected anyway", and SHALL carry no other list of imports. It SHALL offer no form otherwise, and a person who is not an administrator SHALL see the table alone. Its post SHALL require the session's CSRF token, an administrator and the tick, SHALL refuse with 400 a post with no import ticked ("Tick at least one import.") or a box whose name is not an import's id, and SHALL change nothing then. It SHALL apply to each ticked import the single "import anyway" of that import's page, with its rules and its record of who overrode what, when the import is still blocked when the post is made and the single action would be offered for it; it SHALL leave every other import as it is, among them one that "import anyway" cannot override, one not ticked (left out, or blocked after the page was drawn), and one that the single action refuses. The post SHALL be answered with a redirect to the Imports page, which SHALL say how many imports were queued and how many were left, and why, in brief.

#### Scenario: Eighteen imports stopped by the runtime check
- **WHEN** 18 imports are blocked only by the runtime check, and an administrator leaves every box ticked, ticks "I checked: these are the right files" and selects **Import the selected anyway**
- **THEN** each is queued again with the runtime check overridden in that administrator's name and recorded as on its own page, and the Imports page says that 18 imports were queued

#### Scenario: One left out
- **WHEN** an administrator unticks one of four imports that can be overridden, and posts
- **THEN** the other three are queued, the unticked one stays blocked, and the page counts it among those that were not ticked

#### Scenario: One that cannot be overridden
- **WHEN** one of the blocked imports waits on a disk that is away, and the others can be overridden
- **THEN** that row has no box, the post leaves that import blocked, and the page says that one was left because "Import anyway" cannot override it

#### Scenario: The list changed after the page was drawn
- **WHEN** another import is blocked, and one of those ticked is retried by another person, between the page and the post
- **THEN** the new one is left blocked and counted as not ticked, the retried one is left as it is and counted as no longer blocked, the rest are queued, and the page counts each

#### Scenario: Without the tick, or with no box ticked
- **WHEN** the form is posted without its tick, or with no import ticked
- **THEN** the post is refused with 400 and no import changes

#### Scenario: Nothing to override
- **WHEN** no listed import can be imported anyway, or the person is not an administrator
- **THEN** the card has no such form and no boxes
