## ADDED Requirements

### Requirement: One click takes a release for the episodes that have no file, and replaces nothing
A one-click grab (Grab it anyway, or Grab) of a release that holds at least one episode with no present video file SHALL be sent although the release also holds episodes whose files no release may replace by itself (kept by hand, brought over, or any file while Better releases is "Never"). It SHALL replace no file at all, protected or not: the grab SHALL record each protected file as staying, and its reason and the series' history SHALL say what it is taken for, that every episode it holds that has a file keeps it, and that such an episode will then have two files if one file of the release holds it with an episode that has none. When the episodes the release holds have more files than the grab reads (200), such a one-click grab SHALL be refused with a sentence that points to the manual search, and SHALL send nothing. A one-click grab of a release that holds no episode without a file SHALL be refused while it would replace such a file, with the sentence that says to use a manual search, and SHALL send nothing. No search, scheduled or started by a person, SHALL take such a release by itself. The releases page SHALL say beside the button, before it is pressed, what the click does; for a release no click can take it SHALL offer no button, and SHALL instead say why and link to the manual search, where Grab this one shows what it replaces. A film has one file and is unchanged: its one-click grab over such a file SHALL be refused, and its page SHALL offer no button for it.

#### Scenario: A missing episode in a double episode
- **WHEN** S01E03 has no file, S01E04's file was brought over from Sonarr, Better releases is "Never", and an administrator selects Grab it anyway on the release S01E03E04
- **THEN** it is sent, the grab records that S01E04's file stays, and the series' history says "It is taken for S01E03, and nothing is replaced: S01E04 keeps its file, and will then have two files if one file of the release holds both."

#### Scenario: Nothing new
- **WHEN** S01E03 and S01E04 both have files brought over and a post asks for the one-click grab of S01E03E04
- **THEN** nothing is sent, no grab is recorded, and the answer says that no single click replaces the file and to use Manual search

#### Scenario: No search takes it
- **WHEN** a scheduled search or Search now for S01E03 finds only S01E03E04, and S01E04's file is brought over
- **THEN** the release is rejected and nothing is grabbed

#### Scenario: The page says it first
- **WHEN** an administrator opens the releases of S01E03 in the first scenario
- **THEN** Grab it anyway is offered on the release's row and in the box "What you can do", each with the sentence that S01E03 is filled and S01E04 keeps its file and will then have two files

#### Scenario: No button that cannot work
- **WHEN** an administrator opens the releases of S01E03 in the scenario "Nothing new"
- **THEN** no Grab it anyway is offered for the release; the row says "Only by a manual search", why, and links to the manual search

#### Scenario: A season pack
- **WHEN** S01E01 and S01E02 have files brought over, S01E03 and S01E04 have none, and an administrator selects Grab it anyway on a pack of season 1
- **THEN** it is sent for S01E03 and S01E04, and the grab records that both files stay

#### Scenario: An ordinary file in the pack
- **WHEN** Better releases is "As each quality profile says", S01E01's file was brought over, S01E02 has an ordinary WEB-DL 720p file, S01E03 and S01E04 have none, and an administrator selects Grab it anyway on a pack of season 1
- **THEN** the history says "It is taken for S01E03 and S01E04, and nothing is replaced: S01E01 and S01E02 keep their files.", and S01E02's file is not replaced

#### Scenario: More files than one click reads
- **WHEN** Better releases is "Never", S01E03 has no file, S01E04 has 201 files, and a post asks for the one-click grab of S01E03E04
- **THEN** nothing is sent, no grab is recorded, and the answer says that what it holds has more than 200 files in the library and to use Manual search

## MODIFIED Requirements

### Requirement: An episode's file kept by hand is not upgraded by itself
An episode file that came from a forced grab, from an assignment by hand or from the links page SHALL be marked as made by a person, with who and how, wherever the file is shown, and SHALL be kept by hand: no automatic search and no search by hand SHALL grab a replacement for it, a pack that would replace it SHALL be rejected for an automatic grab with that reason, and the episode's row SHALL say it is kept and by whom. An administrator SHALL be able to clear and to set "kept by hand" on a file's link. A grab from a manual search (Grab this one, or Grab it by force) SHALL replace it only with a tick that names that file, whether or not the release is better, and no one-click grab SHALL replace it; a one-click grab of a release that also holds an episode without a file SHALL be taken for that episode and SHALL leave the kept file in place (see "One click takes a release for the episodes that have no file, and replaces nothing"). The import of a grab that did not tick the kept file SHALL be blocked for it, and SHALL replace it only when a person chooses "import anyway"; the import of a one-click grab that recorded files as staying SHALL instead replace no file, the kept file staying beside the new one, and "import anyway" SHALL NOT replace any.

#### Scenario: Below the cutoff
- **WHEN** an episode's file from a forced grab is below the profile's cutoff and the scheduled search runs
- **THEN** nothing is grabbed for that episode

#### Scenario: Let go
- **WHEN** an administrator clears "kept by hand" on that file
- **THEN** the episode is wanted for an upgrade by the ordinary rules

#### Scenario: Kept beside a missing episode's file
- **WHEN** S01E04's file is kept by hand, S01E03 has none, and the double episode S01E03E04 taken with Grab it anyway is imported
- **THEN** the new file is linked to S01E03 and S01E04, and S01E04's kept file stays where it is, linked and kept
