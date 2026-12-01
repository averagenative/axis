## ADDED Requirements

### Requirement: The import of a one-click grab that recorded files as staying replaces nothing
For a series' download whose grab recorded files as staying (a one-click grab of a release that filled an episode without a file: see the tv requirement "One click takes a release for the episodes that have no file, and replaces nothing"), no library file of the episodes any of its video files holds SHALL be replaced, retired, recorded as replaced or judged against, whether the grab recorded it or not, whether it is protected or not, whether it was linked before the grab or after it, and whether the grab claimed its episodes or not, whatever the profile, the setting Better releases or "import anyway" say; none SHALL block the import. A video file of such a download SHALL be placed only when it holds an episode that has no present video file, linked to every episode it holds, with the other files staying where they are, linked as they were. A video file all of whose episodes have files SHALL be left in the download with its reason, since placing it would only make a second copy. The file's record and the import SHALL say which episodes keep their files beside the new one, that each has two files now, and that the Duplicates page lists them; the import's text SHALL name at most ten such episodes and count the rest. The Duplicates page SHALL NOT offer the new file for removal while it is the only file of another episode it holds. The import of a grab that recorded no file as staying SHALL judge the files as before, a file kept by hand or brought over blocking the import.

#### Scenario: The double episode
- **WHEN** the import of S01E03E04, grabbed with Grab it anyway while S01E04's file was brought over and recorded as staying, runs
- **THEN** the new file is linked to S01E03 and S01E04, S01E04's old file is the very file where it was, linked and brought over, nothing is in the recycle folder, the import ends imported and says "S01E04 keeps its file beside the new one ... so it has two files now. The Duplicates page lists both"

#### Scenario: Import anyway cannot reach it
- **WHEN** such an import is blocked for another reason and a person chooses "import anyway"
- **THEN** the recorded file is still neither replaced nor retired

#### Scenario: An episode the grab did not claim
- **WHEN** the grab of S01E03E04 recorded S01E04's file as staying, the download's file is named S01E02E03E04, S01E02 has no file, and a person chooses "import anyway"
- **THEN** the new file is linked to S01E02, S01E03 and S01E04, and S01E04's file stays where it is, linked and kept

#### Scenario: A file linked after the grab
- **WHEN** a season pack was grabbed this way for S01E02 to S01E04, and S01E02 got a file no mark protects before the download completed
- **THEN** that file stays where it is, linked; the pack's file of S01E02 is left in the download; S01E03 and S01E04 are imported

#### Scenario: A file of episodes that have files
- **WHEN** a season pack grabbed this way holds a file of S01E01 alone, and S01E01 has a file
- **THEN** that file is left in the download with the reason that S01E01 has a file already, and the pack's other files are imported

#### Scenario: The Duplicates page
- **WHEN** after the double episode's import an administrator reviews S01E04 on the Duplicates page
- **THEN** both files are listed, the new file is held as the only file of S01E03 and is not offered, and a post that removes it is refused
