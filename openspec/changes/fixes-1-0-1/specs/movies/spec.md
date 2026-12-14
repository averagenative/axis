## MODIFIED Requirements

### Requirement: Removing a film deletes its files only when a person chooses it
Removing a managed film SHALL NOT delete, move or change a file unless the administrator pressed "Remove, and delete its N files" on the removal's page (`GET /films/<id>/remove`). The page SHALL have no choice of its own for the files: its form SHALL have the removal's tick ("Yes, remove this movie"), a sentence saying what each button does, and two buttons, "Remove, and keep its files" first and "Remove, and delete its N files" second, drawn as dangerous and there only when the files can be deleted now. A post that carries both buttons, neither, a value other than `yes`, or a field of the earlier form (`files`, `files_confirm`) SHALL be refused with 400, and nothing SHALL be removed. Removed without its files, when identification links its file on disk, the movie SHALL stay in the list as in library and not managed, and the administrator SHALL be taken to its page, which says so and that its files were not touched; its history SHALL be shown there. The page SHALL say beforehand that it stays. Removed with its files, the movie SHALL be removed at once and its files deleted by a job as the import's requirement says; the administrator SHALL be taken to the list of movies, whose notice SHALL say that the movie was removed and that its N files are being deleted and wait in the recycle folder for the retention, with a link to the job. The page SHALL be reached from "Remove" under the movie's state and from "Remove this movie" in its settings card, for administrators only. The page SHALL be in cards, in this order: "What is deleted: N files (size) in <folder>", each file by its path below that folder; the confirmation, in a card titled "Remove this movie"; and "What stays". Nothing that stays SHALL be shown between the list of what goes and the buttons.

#### Scenario: The cards in order
- **WHEN** an administrator opens the removal's page of a movie with a file and a subtitle in its folder
- **THEN** the page shows "What is deleted: 2 files (size) in Hearth (1995) {tmdb-6001}", then "Remove this movie" with its buttons, then "What stays"

#### Scenario: Removed with its file on disk
- **WHEN** an administrator removes a managed film whose identified file is on disk with "Remove, and keep its files"
- **THEN** the file is still there, the movie is listed as in library and not managed, and its page says Axis no longer manages it and that its files were not touched, with its history

#### Scenario: Removed before identification looked at it
- **WHEN** an administrator removes a managed film whose file an import linked and identification has not looked at yet, with "Remove, and keep its files"
- **THEN** no file is touched, the list is shown, and nothing says the movie stays listed

#### Scenario: Removed with its files
- **WHEN** an administrator removes a film with its file and the subtitle beside it, with "Remove, and delete its 2 files"
- **THEN** the movie is gone, the list of movies says "Hearth (1995) was removed. Its 2 files are being deleted" with a link to the job, and once the job ran both files are in the recycle folder and the movie's folder is gone if it was left empty

#### Scenario: A post that does not make sense
- **WHEN** an administrator posts the removal with both buttons, with neither, or with the fields of the earlier form
- **THEN** the answer is 400, and the movie and its files are as they were

#### Scenario: A viewer
- **WHEN** a user who is not an administrator opens the tab, or posts the form
- **THEN** the list shows no tick box and no button, and the post is refused with 403
