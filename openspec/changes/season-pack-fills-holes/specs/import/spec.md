## ADDED Requirements

### Requirement: The import of a season pack a search took to fill a season places no second copy
For a series' download taken to fill a season that is partly on disk, by a search or by a person's one-click grab (Grab, or Grab it anyway) of a release its search judged a fill (see the tv requirement "A season search fills a season that is partly on disk"), which the grab records itself with the episodes it fills, the import SHALL replace no file, as for a one-click grab that recorded files as staying, whether or not the grab recorded any file as staying: no library file of the episodes its files hold SHALL be replaced, retired, recorded as replaced or judged against, whatever the profile, the setting Better releases or "import anyway" say. A video file of such a download SHALL be placed only when every episode it holds has no present video file, is one the grab fills, is still monitored and not held, and has no linked video file that a scan of the library did not see lately (suspected). Any other file SHALL be left in the download with its reason: a file that holds an episode with a file, a file that also holds an episode with no file included, since placing it would give that episode a second copy; a file of an episode the grab does not fill, or that is no longer monitored, or is held (see "The import places no file on an episode held after migration, except for a grab by hand"); and a file of an episode whose file a scan did not see lately, which the rules of the library and of wanted episodes then decide. When the import ends, each episode the grab fills that got no file, is still monitored and not held, and has no linked file SHALL be named on the grab's record and in the series' history, which SHALL say that no search takes the same release again for it. The download SHALL be done with, and removed from its client as any imported download is, when every file it is to place is placed.

#### Scenario: The pack's copies of the files that stay
- **WHEN** the import of a pack of season 1 taken to fill S01E06 to S01E08 runs, and S01E01 to S01E05 have files
- **THEN** S01E06 to S01E08 are placed, each of the pack's files of S01E01 to S01E05 is left in the download with the reason that the download was taken by a search to fill a season and replaces nothing, the old files are where they were, nothing is in the recycle folder, and the download is removed from its client

#### Scenario: A double episode's file
- **WHEN** such a pack holds one file of S01E05 and S01E06, and S01E05 has a file
- **THEN** that file is left in the download with the reason that it also holds an episode with a file, S01E05 keeps one file, and the grab's record and the history say that S01E06 got no file and that no search takes this release again for it

#### Scenario: An episode no longer wanted
- **WHEN** a pack is taken to fill S01E06 to S01E08, and before its import S01E07 is held after migration and S01E08 is no longer monitored
- **THEN** the import places S01E06 only, leaves the pack's files of S01E07 and S01E08 in the download with the reason, replaces nothing, and records neither as left without a file

#### Scenario: A file a scan did not see
- **WHEN** S01E06's file was marked suspected by a scan when the season was searched, so that a pack is taken to fill S01E07 and S01E08 alone, and a scan marks S01E03's file suspected before the import
- **THEN** the import places S01E07 and S01E08, leaves the pack's files of S01E03 and S01E06 in the download with the reason that a scan did not see their file lately, and records neither as left without a file; when a scan sees S01E06's file again it is in the library, and when S01E03's file is confirmed missing S01E03 is wanted and searched for by itself

#### Scenario: The fill marked on the grab
- **WHEN** Better releases is "As each quality profile says", and a fill's grab recorded no file as staying, because none was present when it was claimed
- **THEN** its import replaces none of the files the episodes have by then, and places the episodes it fills

### Requirement: The import places no file on an episode held after migration, except for a grab by hand
The import of a series' download SHALL place no file that holds an episode held after migration (Sonarr has a file for it that Axis does not see), monitored or not, claimed by the grab or not, unless a person grabbed the release by hand from a manual search (Grab this one, or Grab it by force) or assigns the file by hand. The file SHALL be left in the download with the reason that the episode is held after the migration from Sonarr, that Sonarr has a file for it that Axis does not see, and that only Grab this one places a file on it. The download's other files SHALL be placed by the ordinary rules.

#### Scenario: An ordinary pack grabbed before the hold
- **WHEN** a pack of season 1 was grabbed by a search, S01E03 is held after migration before its import, and S01E04 is neither monitored nor held and has no file
- **THEN** the import leaves the pack's file of S01E03 in the download with its reason, and places the others, S01E04's included

#### Scenario: Grab this one
- **WHEN** an administrator grabs a pack of season 1 with Grab this one from a manual search, and S01E03 is held after migration
- **THEN** the import places S01E03's file
