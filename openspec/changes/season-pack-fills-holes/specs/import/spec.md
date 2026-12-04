## ADDED Requirements

### Requirement: The import of a season pack a search took to fill a season places no second copy
For a series' download that a search took to fill a season that is partly on disk (see the tv requirement "A season search fills a season that is partly on disk"), the import SHALL replace no file, as for a one-click grab that recorded files as staying: no library file of the episodes its files hold SHALL be replaced, retired, recorded as replaced or judged against, whatever the profile, the setting Better releases or "import anyway" say. A video file of such a download SHALL be placed only when every episode it holds has no present video file. A file that holds an episode with a file SHALL be left in the download with its reason, a file that also holds an episode with no file included, since placing it would give that episode a second copy. When the import ends, each monitored episode the grab was taken for that got no file SHALL be named on the grab's record and in the series' history, which SHALL say that no search takes the same release again for it. The download SHALL be done with, and removed from its client as any imported download is, when every file it is to place is placed.

#### Scenario: The pack's copies of the files that stay
- **WHEN** the import of a pack of season 1 taken to fill S01E06 to S01E08 runs, and S01E01 to S01E05 have files
- **THEN** S01E06 to S01E08 are placed, each of the pack's files of S01E01 to S01E05 is left in the download with the reason that the download was taken by a search to fill a season and replaces nothing, the old files are where they were, nothing is in the recycle folder, and the download is removed from its client

#### Scenario: A double episode's file
- **WHEN** such a pack holds one file of S01E05 and S01E06, and S01E05 has a file
- **THEN** that file is left in the download with the reason that it also holds an episode with a file, S01E05 keeps one file, and the grab's record and the history say that S01E06 got no file and that no search takes this release again for it
