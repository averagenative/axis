## ADDED Requirements

### Requirement: Files a person removed are forgotten at once
On All files, with the scan state "Not found by the last scan (suspected)", an administrator SHALL get one plain form: a tick box on each such file, the button "I removed these: forget them now", and a button for every file of the list that says how many it takes (at most 500). A library folder's page SHALL link an administrator to that list for the folder and the folders below it. Anyone else SHALL see the list with no form, and their post SHALL be refused with 403. The post SHALL carry the CSRF token, SHALL name at most 500 files, and for the second button SHALL take what the list's filter holds when it is posted, at most 500, and SHALL be refused with 409, removing nothing, when a complete scan finished after the list was shown. For each file Axis SHALL look on its disk first, read only, through its volume's guard: a file that is not there, while the guard still holds after the look, SHALL be marked missing and its record removed as the scans conclude, with its links, under the lock of its root's conclusions; a file that is there after all SHALL be left as it is for the next scan, not marked present; a file whose disk is away or does not answer, or that cannot be looked at, SHALL be left as it is. Nothing on any disk SHALL be changed. The answer SHALL be a redirect back to the list whose notice says how many records were removed and what became of the others.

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
