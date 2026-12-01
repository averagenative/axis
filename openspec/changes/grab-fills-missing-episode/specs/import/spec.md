## ADDED Requirements

### Requirement: A file a one-click grab recorded as staying stays beside the new file
For a video file of a series' download whose every episode the grab claimed, a library file that the grab recorded as staying (a one-click grab of a release that filled an episode without a file: see the tv requirement "One click takes a release for the episodes that have no file, and replaces nothing") SHALL NOT be replaced, retired, recorded as replaced or judged against, whatever the profile, the setting Better releases or "import anyway" say, and SHALL NOT block the import. Such a video file SHALL be placed when it holds an episode that has no present video file, linked to every episode it holds, with the recorded file staying where it is, linked as it was. A video file all of whose episodes have files SHALL be left in the download with its reason, since placing it would only make a second copy. The file's record and the import SHALL say which episodes keep their files beside the new one, that each has two files now, and that the Duplicates page lists them; the import's text SHALL name at most ten such episodes and count the rest. The Duplicates page SHALL NOT offer the new file for removal while it is the only file of another episode it holds. A library file that was not recorded as staying SHALL be judged as before, a file kept by hand or brought over blocking the import.

#### Scenario: The double episode
- **WHEN** the import of S01E03E04, grabbed with Grab it anyway while S01E04's file was brought over and recorded as staying, runs
- **THEN** the new file is linked to S01E03 and S01E04, S01E04's old file is the very file where it was, linked and brought over, nothing is in the recycle folder, the import ends imported and says "S01E04 keeps its file beside the new one ... so it has two files now. The Duplicates page lists both"

#### Scenario: Import anyway cannot reach it
- **WHEN** such an import is blocked for another reason and a person chooses "import anyway"
- **THEN** the recorded file is still neither replaced nor retired

#### Scenario: A file of episodes that keep theirs
- **WHEN** a season pack grabbed this way holds a file of S01E01 alone, and S01E01's file was recorded as staying
- **THEN** that file is left in the download with the reason that S01E01 keeps its file, and the pack's other files are imported

#### Scenario: The Duplicates page
- **WHEN** after the double episode's import an administrator reviews S01E04 on the Duplicates page
- **THEN** both files are listed, the new file is held as the only file of S01E03 and is not offered, and a post that removes it is refused
