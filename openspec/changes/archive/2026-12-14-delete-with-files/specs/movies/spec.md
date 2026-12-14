## RENAMED Requirements

- FROM: `### Requirement: Removing a film never deletes its files`
- TO: `### Requirement: Removing a film deletes its files only when a person chooses it`

## MODIFIED Requirements

### Requirement: Removing a film deletes its files only when a person chooses it
Removing a managed film SHALL NOT delete, move or change a file unless the administrator chose "Also delete its N files" and ticked "Yes, delete these N files too" on the removal's page (`GET /films/<id>/remove`), which SHALL have "Remove the movie only" selected. Removed without its files, when identification links its file on disk, the movie SHALL stay in the list as in library and not managed, and the administrator SHALL be taken to its page, which says so; its history SHALL be shown there. The page SHALL say beforehand that it stays. Removed with its files, the movie SHALL be removed at once and its files deleted by a job as the import's requirement says, the administrator taken to the job's page. The page SHALL be reached from "Remove" under the movie's state and from "Remove this movie" in its settings card, for administrators only.

#### Scenario: Removed with its file on disk
- **WHEN** an administrator removes a managed film whose identified file is on disk, keeping "Remove the movie only"
- **THEN** the file is still there, the movie is listed as in library and not managed, and its page says Axis no longer manages it, with its history

#### Scenario: Removed before identification looked at it
- **WHEN** an administrator removes a managed film whose file an import linked and identification has not looked at yet, keeping "Remove the movie only"
- **THEN** no file is touched, the list is shown, and nothing says the movie stays listed

#### Scenario: Removed with its files
- **WHEN** an administrator removes a film with its file and the subtitle beside it, with both ticks
- **THEN** the movie is gone, the job's page is next, and once the job ran both files are in the recycle folder and the movie's folder is gone if it was left empty

#### Scenario: The files without their tick
- **WHEN** an administrator posts the removal with the files chosen but without their tick
- **THEN** the answer is 400, and the movie and its files are as they were
