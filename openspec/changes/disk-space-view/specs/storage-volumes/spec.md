## ADDED Requirements

### Requirement: How full a volume is, drawn
The volume list and a volume's page SHALL draw, beside the space of each volume that is online or mounted read-only and whose size is known, the bar of how full it is that the dashboard draws, from the same code: its length the share of its size used at its last check, in the warning colour from 90 percent, with a text equivalent that says the share used for a screen reader. A volume that is offline or not recognised, or whose size is not known, SHALL keep its words and have no bar. The bar SHALL be part of the volume's live space fragment.

#### Scenario: Two volumes, one away
- **WHEN** the volume list is opened with one volume online and one offline
- **THEN** the online volume's space shows its figures and a bar labelled with its share used, and the offline volume shows its last known figures and no bar

#### Scenario: A volume's page
- **WHEN** the page of an online volume is opened
- **THEN** its state shows "X free of Y (Z available to Axis)" and the bar beside it; the page of an offline volume shows its last known figures and no bar

### Requirement: Saving space on a volume
A volume's page SHALL show administrators, while conversions are switched on, a card to save space on the volume: the volume's movie, TV and other library folders by name and a link to plan a conversion run with those folders chosen; the runs that are not over (being listed, ready, running, idle or paused) and reach one of those folders (a run of chosen folders that shares one; a standing run of every movie or TV folder that has reached one of them, by the folders it reached when it was planned; a run of every movie or TV folder that is not standing, when the volume had a folder of that kind when the run was planned), each linked; and, while Space savings is switched on, what its latest figures project for the volume by profile (the saving and its range, the number of files) with when they were made, without estimating anything anew. The card SHALL say so, and offer no plan, when the volume has no library folder or none that a run converts, or is not online or is mounted read-only; it SHALL say when the volume has no marker or read-only storage is on, or when it has more video folders than a run takes (64) and then plan with none ticked. A viewer SHALL NOT see the card.

#### Scenario: A volume with two library folders
- **WHEN** an administrator opens the page of an online volume with a movie and a TV library folder
- **THEN** the card names both folders and links to the plan of a run for this volume

#### Scenario: A run in hand
- **WHEN** a run of those two folders has been planned and is not over
- **THEN** the card links to it with its state and offers to plan another

#### Scenario: A run of every movie folder
- **WHEN** a run of every movie folder was planned before a second volume got its movie folder, and is then made standing with the first volume's folder only
- **THEN** the first volume's card lists it, the second's does not, and does once the run has reached the second's folder

#### Scenario: Read-only storage, no marker, a read-only mount
- **WHEN** read-only storage is on, or the volume has no marker, or the volume is mounted read-only
- **THEN** the card says so, and offers the plan in the first two cases and none in the last

#### Scenario: More folders than a run takes
- **WHEN** a volume has 65 video folders
- **THEN** the card says that a run takes at most 64, and the plan opens with none ticked

#### Scenario: A volume with no library folder
- **WHEN** an administrator opens the page of a volume without library folders
- **THEN** the card says there is nothing here to convert and offers no plan

#### Scenario: The figures of Space savings
- **WHEN** the latest Space savings figures give this volume 100 GiB now and 60 GiB after (50 to 70) over 12 files for a profile, and an older snapshot gives other figures
- **THEN** the card says about 40 GiB from 12 files (30 GiB to 50 GiB) for that profile, linked to its Savings page, and nothing of the older snapshot

#### Scenario: The volume goes away
- **WHEN** the volume is offline
- **THEN** the card says that Axis converts nothing on a disk that is not online, and offers no plan

### Requirement: What will add to a volume
A volume's page SHALL show what can still add files to the volume: while TV is switched on, the series set to a library folder on the volume that have monitored episodes not gone and with no file in the library, each with how many of those have aired and how many have not (those with no air date among them), its next air date, linked to the series' page, ordered with the series with an aired episode missing first, the one whose latest missing episode aired most recently first, then the others by their next air date, the soonest first and those with no date last, at most twenty, with the number of the others and the totals over all; and, while Movies is switched on, how many monitored movies set to a library folder on the volume have no file. A series or movie SHALL be counted on the volume of the library folder it is set to, whatever volume its files are on, because an import places a title's new files there. A held series, episode or movie (`search_hold` set: brought over from Radarr or Sonarr, and Axis does not search for it until a person starts searching) SHALL NOT be counted, as the TV and Movies modules' searches leave it out; the card SHALL say how many were left out. An episode has aired when its air date (after 1970-01-01) and the TV module's delay have passed. The card SHALL say that the count is not a size, because Axis does not know how big a file will be. With both modules switched off it SHALL say that Axis downloads no movie or episode to the volume (the YouTube module may still save videos there). The page SHALL read all of it in a bounded number of statements, each limited, each under a statement timeout and each card's reads under their own savepoint, and say so in a plain sentence in the card when its reads fail, with the cause in the log; one card failing SHALL NOT blank the others.

#### Scenario: Series on two volumes
- **WHEN** a series set to a folder on volume A has one aired episode with its file, one aired without, one to air in a month and one with no air date, a series set to volume B has a file on volume A and an aired episode without a file, and a series on A has only unmonitored episodes without files
- **THEN** A's page lists the first with 1 aired without a file, 2 still to air and the date a month away, linked to its page, and neither of the others; B's page lists the series set to B

#### Scenario: The cap and the order
- **WHEN** twenty-three series on the volume can still get files, twenty-two of them with an aired episode missing
- **THEN** twenty are listed, the series whose missing episode aired latest first and the series with only an episode to air not among them, followed by "And 3 more series.", and the totals count all twenty-three

#### Scenario: Movies
- **WHEN** three movies are set to the volume, one monitored without a file, one monitored with its file and one not monitored
- **THEN** the card says that one monitored movie set to this disk has no file yet, linked to Wanted

#### Scenario: Held titles
- **WHEN** a series is held, a series that is not has one held episode and one open, and a movie is held beside one that is open
- **THEN** only the open episode and the open movie are counted, and the card says that 1 series, 1 episode and 1 movie are held and not counted

#### Scenario: The air delay
- **WHEN** one episode has the air date of the last aired day and another the day after
- **THEN** the first counts as aired and the second as still to air

#### Scenario: A card that cannot be read
- **WHEN** the statements of one card fail
- **THEN** that card says "This could not be read just now", without the database's message, the failure is logged, and the other cards show

#### Scenario: The modules are off
- **WHEN** neither TV nor Movies is switched on
- **THEN** the card says that Movies and TV are switched off, so Axis downloads no movie or episode to this disk

### Requirement: The largest files of a volume
A volume's page SHALL list, read-only, the 25 largest files of the volume's library folders other than a downloads folder, the largest first, each with its size, the movie or series it belongs to (a series' file with its first episode and how many more it holds) linked to its page, or the title its folder was identified as, or that it is linked to none; its file name beside it, shown as every page shows a file name (invalid bytes, control characters and direction marks made visible), never a path as its label; and whether it is pinned, and why (more than one link, in a download folder, or both). It SHALL offer no action on them.

#### Scenario: The largest files
- **WHEN** a volume holds a movie's 9 GB file, an unlinked 5 GB file, a 3 GB double episode with a second link, thirty small files, a 50 GB file in a downloads folder, and another volume a 60 GB file
- **THEN** the page lists the movie's file linked to its title, then the unlinked file as linked to no movie or series, then the episode file linked to its series as "S01E01 and 1 more episode" and pinned for more than one link, then the largest twenty-two of the small files, and neither the download nor the other volume's file
