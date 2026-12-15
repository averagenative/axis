## ADDED Requirements

### Requirement: A job's page says in words what its kind did
The page of one job SHALL show, after its state and progress, a card in words from the owner of its kind when that owner has one, and SHALL fold the job's input under "Job input (payload)", for administrators only, below it. For a deletion of a title's files (`import.title_files`), for administrators, the page SHALL say what was asked (who asked, which title or season, why: removed with the title, or a series on disk that Axis does not manage; how many files, how big, videos and subtitles, how many on no episode; while the job waits or runs, the files it is to move, at most 50; the files the review left) and, once it ended, what was done: the files moved, how big, into the recycle folder of which disk, and when Axis deletes them for good, with the date; each file left on disk with why, at most 50; the files gone already; whether it stopped, why, and how many files it did not look at; the empty folders removed; the folders kept, with what they still hold; and the files moved, at most 50. It SHALL link to the title's page and to Recycled duplicates. What was done SHALL be read from what the job's run wrote into its own payload when it ended; the job table SHALL keep no other column. A deletion run by an earlier version SHALL say that its title's history tells what went.

#### Scenario: Queued
- **WHEN** an administrator opens the job of a series removed with its 3 files before it ran
- **THEN** the page says "root asked to delete the files of Harbour Lights (2024), when the series was removed: 3 files", names the files, says nothing was done yet, links to the title's page and to Recycled duplicates, and has "Job input (payload)" folded below

#### Scenario: Done, one file left
- **WHEN** the job ran, and one of the files has another name on its disk
- **THEN** the page says "Moved 2 files" into the recycle folder of the disk and when they are deleted for good, "1 file stayed on disk" with why, the empty folder removed, and the folders that stay with what they still hold

#### Scenario: A viewer
- **WHEN** a user who is not an administrator opens the job
- **THEN** the page shows the job's state without the card in words and without its input
