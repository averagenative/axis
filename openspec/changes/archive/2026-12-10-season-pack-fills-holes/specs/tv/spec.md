## ADDED Requirements

### Requirement: A season search fills a season that is partly on disk
A search of a season, or of the whole series, SHALL take a whole-season pack to fill the episodes of a season that is partly on disk, when an episode the pack holds has a present video file, at least two of the pack's monitored aired episodes have no file, are wanted, and have no linked video file that a scan of the library did not see lately (suspected), and they are at least the percentage of the pack's monitored aired episodes that the setting `tv.pack_fill_threshold` names (default 25, from 0 to 100; 0 turns fills off). It SHALL take the pack although the pack also holds episodes whose files no search may replace (kept by hand, brought over from Sonarr, at the profile's cutoff, or any file while Better releases is "Never"). An anime series' range of absolute numbers that is exactly whole seasons SHALL be such a pack. Such a grab SHALL replace no file: it SHALL record that it is a fill and which episodes it fills, those with no file that are monitored, aired and not held, and SHALL record every present video file of the pack's episodes as staying, whatever Better releases says, a file below its profile's cutoff included, and the import SHALL then obey the import requirement "The import of a season pack a search took to fill a season places no second copy". An episode that is not monitored SHALL get no file from a fill, and an episode whose linked video file is suspected SHALL count neither as an episode with no file nor as one with a file, and SHALL get no file from a fill. The release's match, the grab's reason and the series' history SHALL say how many episodes it fills and which, by season and episode, and how many files are kept and whose. A search SHALL still refuse the pack when an episode it holds is in flight, when an episode it holds with no file is held after migration, monitored or not (as it refuses any release that holds such an episode: see "A migrated series is not searched for until a person starts it"), or when a monitored episode it holds with no file has not aired; for an episode not aired the reason SHALL name it and say that a season pack fills a season that is partly on disk only when no episode of it with no file is held or has not aired yet. A pack that an earlier fill left an episode it fills without a file for SHALL NOT be taken again by a search while that episode is monitored and has no file, unless every episode it would fill now is not one the record names; the reason SHALL name that episode and say what Grab it anyway does with the pack. A search SHALL store with each release it judges a fill that it is one, and the episodes it fills, whether or not the profile accepts it; whether a stored release is a fill SHALL be read from that mark only, never from its words. A person's one-click grab (Grab, or Grab it anyway when the profile rejected it, for a wait or any other of its rules) of a release so marked SHALL be a fill as well, whatever Better releases says: it SHALL fill the episodes of its claim that are monitored, aired, not held and without a file when it is made, SHALL record every file as staying, SHALL replace none, and its reason and the series' history SHALL say so in a fill's words; when no such episode is left it SHALL be refused and SHALL send nothing. Grab this one and Grab it by force SHALL NOT be fills: they replace what their confirmation names, and SHALL NOT say a fill's words. The releases page SHALL say beside the one-click button of a release so marked what it fills and keeps, from the season as it is then; when that is not what the search found it to fill, it SHALL say that the season changed since the list was made; when nothing is left to fill it SHALL offer no button and say why. A release stored before the mark SHALL be read as no fill, except one whose words say it was taken to fill a season, which SHALL be read as a fill whose episodes were not recorded. A search of one episode SHALL NOT take a pack as a fill. The scheduler, a person's Search now of the whole series, Search for every wanted episode, and the plan after a change of the series' quality profile SHALL plan one search of such a season, by the same rule over its due episodes and only while no episode of it is in flight, no episode of it with no file is held, and each monitored episode of it with no file has aired, before searching its episodes one by one; when that search takes no pack, the season's wanted episodes SHALL be queued one by one at once, and the season's search SHALL wait as any search that found nothing. `tv.pack_threshold` SHALL keep its meaning.

#### Scenario: Missing episodes filled from a pack
- **WHEN** Better releases is "Never", five of season 1's eight episodes have files, and the indexer has a pack of season 1
- **THEN** the scheduler queues one search of season 1; that search grabs the pack, the grab records the five files as staying, and the history says "it is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is replaced: 5 files are kept, those of S01E01, S01E02, S01E03, S01E04 and S01E05"; the import places S01E06 to S01E08, each of the five keeps its very file where it was, the pack's copies of the five are left in the download, and the download is removed from its client

#### Scenario: One missing episode
- **WHEN** three of season 1's four episodes have files and the fourth is wanted
- **THEN** the scheduler queues a search of the fourth by itself, and a search of season 1 refuses the pack for the files it would replace

#### Scenario: A small share missing
- **WHEN** eight of season 1's ten episodes have files and `tv.pack_fill_threshold` is 25
- **THEN** the scheduler queues a search of each of the two by itself, and a search of season 1 refuses the pack; with `tv.pack_fill_threshold` at 20, the scheduler queues one search of season 1, which takes the pack to fill the two and keeps the eight files

#### Scenario: Fills turned off
- **WHEN** `tv.pack_fill_threshold` is 0 and five of season 1's eight episodes have files
- **THEN** the scheduler queues a search of each of the three by itself, a search of season 1 refuses the pack, and which profile would take it says that the series' own profile takes none

#### Scenario: What is kept stays
- **WHEN** Better releases is "As each quality profile says", every file of season 1 is below its profile's cutoff, S01E01's file is kept by hand, S01E02's was brought over and is kept, and S01E03's was brought over and let go
- **THEN** a search of season 1 takes the pack to fill the three missing episodes, and each of the five files stays, with its link and its mark; the episodes below the cutoff are still wanted for an upgrade by a search of each by itself

#### Scenario: A held episode
- **WHEN** S01E07 is held after migration, and S01E06 and S01E08 have no file
- **THEN** the scheduler queues searches of S01E06 and S01E08 by themselves, and a search of season 1 refuses the pack, saying that S01E07 has no file and is held after the migration from Sonarr, that no search takes a release that would give it a second copy, that Grab it anyway leaves its file in the download, and that only Grab this one places it

#### Scenario: A held episode that is not monitored
- **WHEN** S01E07 is held after migration and not monitored, and S01E06 and S01E08 have no file
- **THEN** the scheduler queues searches of S01E06 and S01E08 by themselves, and a search of season 1 refuses the pack for S01E07 in the same words

#### Scenario: An episode not monitored
- **WHEN** S01E08 is not monitored and has no file, and S01E06 and S01E07 have no file
- **THEN** a search of season 1 takes the pack to fill S01E06 and S01E07, its words name those two alone, and its import leaves the pack's file of S01E08 in the download with the reason that the download was not taken to fill it

#### Scenario: An episode not aired
- **WHEN** S01E08 has not aired yet, and S01E06 and S01E07 have no file
- **THEN** the scheduler queues searches of S01E06 and S01E07 by themselves, and a search of season 1 refuses the pack for S01E08

#### Scenario: An episode in flight
- **WHEN** a release of S01E06 alone is in flight, and S01E07 and S01E08 have no file
- **THEN** the scheduler queues searches of S01E07 and S01E08 by themselves, and a search of season 1 refuses the pack as holding an episode in flight

#### Scenario: A file of the pack holds an episode with a file and one without
- **WHEN** a pack taken to fill S01E06 to S01E08 holds one file of S01E05 and S01E06, and S01E05 has a file
- **THEN** its import leaves that file in the download with its reason, places S01E07 and S01E08, and records that S01E06 got no file; a search of season 1 then refuses the same pack as downloaded before, saying that S01E06 got no file from it and that Grab it anyway takes it again for the episodes with no file and replaces nothing, and the scheduler queues a search of S01E06 by itself

#### Scenario: The same pack fills another episode now
- **WHEN** in that scenario S01E01's file is confirmed missing afterwards
- **THEN** a search of season 1 takes the same pack again to fill S01E01 and S01E06, and its import places S01E01

#### Scenario: Files a scan did not see
- **WHEN** Better releases is "Never", S01E01 to S01E05 have files, S01E06's and S01E07's files are suspected, and S01E08 has none
- **THEN** the scheduler queues searches of S01E06, S01E07 and S01E08 by themselves and no search of season 1, and a search of season 1 refuses the pack for the files it would replace; when S01E07's file is confirmed missing, the scheduler queues one search of season 1, which takes the pack to fill S01E07 and S01E08 alone; its import places those two and leaves the pack's S01E06 in the download, and afterwards the scheduler queues a search of S01E06 by itself and no search of season 1

#### Scenario: Grab it anyway while the profile waits
- **WHEN** the series' profile takes BluRay 2160p at once and BluRay 1080p after 14 days, S01E01 to S01E05 have WEB-DL files, the episodes became wanted a day ago, and a search of season 1 finds a BluRay 1080p pack
- **THEN** the search ends waiting and stores the pack as rejected and as a fill of S01E06 to S01E08; the releases page says beside Grab it anyway that it is taken to fill those three and that every file of S01E01 to S01E05 stays, in either Better releases mode; Grab it anyway records the fill and the five files as staying, its reason says "Chosen by root although the profile rejected it. It is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is replaced: 5 files are kept", and the import replaces none of the five

#### Scenario: The season changed since the list was made
- **WHEN** a search of season 1 took the pack to fill S01E03 and S01E04, its grab failed, and S01E03 has a file since
- **THEN** the releases page says beside Grab that the season changed since this list was made, and that Grab takes the pack to fill S01E04 alone; when S01E04 has a file too, the page offers no Grab for it and says why

#### Scenario: The words alone
- **WHEN** a stored release's match says that it is taken to fill a season, and it carries no mark of a fill
- **THEN** Grab on it is an ordinary one-click grab, and its reason says nothing of a fill

#### Scenario: Grab on a fill
- **WHEN** Better releases is "As each quality profile says", S01E01 to S01E05 have ordinary files, S01E03's at its profile's cutoff, the others below it, a search of season 1 lists the pack as taken to fill S01E06 to S01E08, and root selects Grab on it
- **THEN** the grab records the fill and the five files as staying, its reason says "It is taken to fill 3 episodes with no file (S01E06, S01E07 and S01E08), and nothing is replaced: 5 files are kept", the import places S01E06 to S01E08 and replaces none of the five; Grab on the same release afterwards sends nothing and says that what it was found to fill has files now

#### Scenario: An anime range of a whole season
- **WHEN** an anime series' season 1 is absolute 1 to 8, S01E01 to S01E05 have files, S01E08 is not monitored, and a search of season 1 finds the range 01-08
- **THEN** it takes the range to fill S01E06 and S01E07, said by season and episode, and when its download has no file of 07, the grab's record and the history name S01E07 alone, in a fill's words

#### Scenario: No pack found
- **WHEN** the scheduler's search of season 1 finds no pack
- **THEN** searches of S01E06, S01E07 and S01E08 are queued at once, their next search waits the floor and the floor is doubled, the scheduler queues nothing more until they are due, and then it queues one search of season 1 again

#### Scenario: A person's search
- **WHEN** root asks to search the whole series, then Search now on season 1
- **THEN** the first queues one search of season 1, and the second takes the pack to fill the three, as a scheduled search does

#### Scenario: A new quality profile
- **WHEN** root changes the series' quality profile
- **THEN** one search of season 1 is queued with the new profile, not one for each missing episode

## MODIFIED Requirements

### Requirement: Episodes are searched for when they air and until found
A monitored episode SHALL be searched for after it airs, and on a paced schedule while it is still wanted. A season with several wanted episodes SHALL be sought as a whole season first, and so SHALL a season that is partly on disk when enough of it is missing for a season pack to fill it (see "A season search fills a season that is partly on disk").

#### Scenario: Airs
- **WHEN** a monitored episode's air time plus the delay has passed
- **THEN** it is searched for

#### Scenario: Season pack
- **WHEN** a finished season is wholly wanted and an acceptable pack exists
- **THEN** the pack is grabbed rather than each episode

#### Scenario: A pack and the profile's largest release
- **WHEN** a finished season of four episodes is wholly wanted, its quality profile's largest release is 24 GiB, no runtime is known, and a pack of the season is 30 GiB
- **THEN** the pack is acceptable by its size and is grabbed, and no episode of the season is searched for by itself

#### Scenario: A pack above the largest release for each episode
- **WHEN** the same season's only pack is 100 GiB
- **THEN** it is rejected as above the profile's limit of 24 GiB an episode, 96 GiB for its four episodes, and each wanted episode of the season is searched for by itself

#### Scenario: A season partly on disk
- **WHEN** five of a finished season's eight episodes have files that no search may replace, the other three are wanted, and a pack of the season exists
- **THEN** the season is sought whole, and the pack is grabbed to fill the three, every file of the five staying

### Requirement: Episode files are linked to the episodes Sonarr names, and not upgraded automatically
An episode file SHALL be linked only when every episode Sonarr names for it matches: the series' episode at the same season and number in the numbering the series follows and, where Sonarr gives the episode's TheTVDB identifier and Axis holds one, the same identifier. A place Sonarr lists twice SHALL match nothing. A linked file SHALL be on every episode Sonarr names for it and SHALL be shown as migrated from Sonarr and brought over, with the administrator who confirmed the run and the date. A file that only identification linked to the series by its name, on other episodes than Sonarr names, SHALL be moved to the episodes Sonarr names and marked as migrated, when every episode matches and the file has the size Sonarr recorded; a file a person or an import linked SHALL stay where it is and be counted. A migrated file SHALL stay on the episodes Sonarr had it on whatever its name states: identification and placing files by their names SHALL NOT move it. It SHALL be brought over, not kept, and not upgraded automatically: no search SHALL take a release that holds an episode with such a file, a season pack included, except a season pack that a search of the season or of the series takes to fill the episodes that have no file, which SHALL leave the file in place (see "A season search fills a season that is partly on disk"), and an import SHALL NOT replace it unless an administrator grabbed the release by hand and confirmed that it replaces the file, until an administrator lets it go, while the setting Better releases is "As each quality profile says", for the one episode on the series' page ("Let Axis upgrade it again") or for every such file of a connection on that connection's page ("Let Axis upgrade these files"). While the setting is "Never", neither switch SHALL be offered, and the file SHALL offer "Keep it by hand". A conversion SHALL treat the file as any file. Letting Axis manage such a file again on the links page, where its name gives its episodes, SHALL place it on those episodes, SHALL end its protection and SHALL leave its mark as migrated, so that a later run does not keep it again. A later run SHALL link no file of a migrated series that no longer follows TheTVDB's numbering in Axis, and the preview SHALL say how many files that leaves out.

#### Scenario: A double episode
- **WHEN** Sonarr names one file for episodes 1 and 2 of a season, and the file is in the index at its mapped path
- **THEN** the file is linked to both episodes

#### Scenario: Shown
- **WHEN** an administrator opens the files of a migrated series
- **THEN** each file linked by the run says "Brought over from Sonarr", with who ran it and when

#### Scenario: Linked by its name first
- **WHEN** identification linked, by its name, a file of a series to episode 4 of season 1, and Sonarr has that file on episode 2
- **THEN** the run moves the link to episode 2, marks it as migrated, and counts it in the list of what was migrated

#### Scenario: Not upgraded by itself
- **WHEN** a brought-over episode file, the file of a double episode included, is below its profile's cutoff and the series is no longer held
- **THEN** its episodes are not wanted, and no search takes a release that would replace the file

### Requirement: An episode's file kept by hand is not upgraded by itself
An episode file that came from a forced grab, from an assignment by hand or from the links page SHALL be marked as made by a person, with who and how, wherever the file is shown, and SHALL be kept by hand: no automatic search and no search by hand SHALL grab a replacement for it, a pack that would replace it SHALL be rejected for an automatic grab with that reason, and a season pack that a search of the season or of the series takes to fill the episodes that have no file SHALL leave it in place (see "A season search fills a season that is partly on disk"), and the episode's row SHALL say it is kept and by whom. An administrator SHALL be able to clear and to set "kept by hand" on a file's link. A grab from a manual search (Grab this one, or Grab it by force) SHALL replace it only with a tick that names that file, whether or not the release is better, and no one-click grab SHALL replace it; a one-click grab of a release that also holds an episode without a file SHALL be taken for that episode and SHALL leave the kept file in place (see "One click takes a release for the episodes that have no file, and replaces nothing"). The import of a grab that did not tick the kept file SHALL be blocked for it, and SHALL replace it only when a person chooses "import anyway"; the import of a one-click grab that recorded files as staying SHALL instead replace no file, the kept file staying beside the new one, and "import anyway" SHALL NOT replace any.

#### Scenario: Below the cutoff
- **WHEN** an episode's file from a forced grab is below the profile's cutoff and the scheduled search runs
- **THEN** nothing is grabbed for that episode

#### Scenario: Let go
- **WHEN** an administrator clears "kept by hand" on that file
- **THEN** the episode is wanted for an upgrade by the ordinary rules

#### Scenario: Kept beside a missing episode's file
- **WHEN** S01E04's file is kept by hand, S01E03 has none, and the double episode S01E03E04 taken with Grab it anyway is imported
- **THEN** the new file is linked to S01E03 and S01E04, and S01E04's kept file stays where it is, linked and kept

### Requirement: One click takes a release for the episodes that have no file, and replaces nothing
A one-click grab (Grab it anyway, or Grab) of a release that holds at least one episode with no present video file SHALL be sent although the release also holds episodes whose files no release may replace by itself (kept by hand, brought over, or any file while Better releases is "Never"). It SHALL replace no file at all, protected or not: the grab SHALL record each protected file as staying, and its reason and the series' history SHALL say what it is taken for, that every episode it holds that has a file keeps it, and that such an episode will then have two files if one file of the release holds it with an episode that has none. When the episodes the release holds have more files than the grab reads (200), such a one-click grab SHALL be refused with a sentence that points to the manual search, and SHALL send nothing. A one-click grab of a release that holds no episode without a file SHALL be refused while it would replace such a file, with the sentence that says to use a manual search, and SHALL send nothing. No search, scheduled or started by a person, SHALL take such a release by itself, except a season pack that a search of the season or of the series takes to fill a season that is partly on disk (see "A season search fills a season that is partly on disk"), which SHALL also replace no file; a person's one-click grab of such a pack is a fill as well, as that requirement says. The releases page SHALL say beside the button, before it is pressed, what the click does; for a release no click can take it SHALL offer no button, and SHALL instead say why and link to the manual search, where Grab this one shows what it replaces. A film has one file and is unchanged: its one-click grab over such a file SHALL be refused, and its page SHALL offer no button for it.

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

### Requirement: A migrated series is not searched for until a person starts it
A series migrated from Sonarr SHALL be held: no scheduled search, no search for an upgrade, no search for an episode that airs later, no search after a change of its quality profile and no follow-up after a failed grab SHALL run for it until an administrator starts searching for the connection's series or for that series, or the run's tick starts it. An episode at a place where Sonarr has a file and Axis has none SHALL be held apart, and SHALL stay held when its series is started, until a file on it is brought over or was linked by a person or an import (a later run that links the file included), an administrator uses "Search for S01E01" on that episode, or an administrator starts the series with the tick, not pre-ticked, that includes these episodes. A search an administrator starts SHALL run while the series is held: "Search for S01E01" for one episode or "Search for this season" for one season SHALL search only that and leave the series held, "Search for every wanted episode" for the whole series SHALL end the series' hold, and a manual search SHALL list releases and end no hold. While a file that identification linked after the run is not brought over, the connection's page SHALL say so and that a later run brings it over. A held episode that is wanted SHALL say that Axis does not search for it until searching is started. While an episode is held apart and has no file, no search SHALL take a release that holds it, monitored or not, a season pack included, whether or not the pack would fill its season; the reason SHALL name the episode, and say that Grab it anyway leaves its file in the download and that only Grab this one, from a manual search, places it. The import of any grab but one by hand (Grab this one, or Grab it by force) SHALL leave the file of such an episode in the download with its reason, and SHALL place the release's other files by the ordinary rules, so that a download grabbed before the episode was held, or taken with one click, gives it no second copy; an assignment by hand SHALL still place it. An episode that is neither held nor monitored and has no file SHALL get its file from an ordinary pack that holds it, as before.

#### Scenario: A new episode of a held series
- **WHEN** an episode of a held series airs and the scheduler runs
- **THEN** it is not searched for, and the series' page says Axis does not search for it until searching is started

#### Scenario: One episode, by a person
- **WHEN** an administrator uses "Search for S01E01" for one episode of a held series
- **THEN** that episode is searched, the series stays held, and the scheduler searches nothing else of it

#### Scenario: Linked by identification after the run
- **WHEN** identification links a file to an episode held apart after the run
- **THEN** the episode stays held, the connection's page says the file is not marked as brought over yet, and a later run marks the file and ends the hold

#### Scenario: Started
- **WHEN** an administrator starts searching for the migrated series
- **THEN** their wanted episodes are searched at the scheduler's ordinary pace, except the episodes whose files Axis does not see

#### Scenario: A season pack that holds a held episode
- **WHEN** S01E03 is held apart, has no file, and is monitored or not, the series is started, and a search of season 1 finds only a pack of the season
- **THEN** the search refuses the pack, naming S01E03; when a pack of season 1 was grabbed before S01E03 was held, its import leaves S01E03's file in the download with its reason and places the others; Grab this one on the pack from a manual search places S01E03's file