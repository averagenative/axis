## MODIFIED Requirements

### Requirement: A series from Sonarr is matched by its TheTVDB identifier and follows TheTVDB's aired order
A series migrated from Sonarr SHALL be matched by its TheTVDB identifier and by nothing else: to the stored TMDb title that holds that identifier, and then, while Axis has a TheTVDB key, in TheTVDB's aired order. With the key it SHALL follow TheTVDB's aired order from the moment it is added, whatever the default for new series is, and SHALL NOT be added under another numbering and switched. A series whose TheTVDB identifier TMDb does not know SHALL be skipped as not matched, also when TheTVDB knows it, and with the key a series for which TheTVDB's aired order lists nothing SHALL be skipped with that reason. While TheTVDB has no key in Axis, a series SHALL follow TMDb's numbering from the moment it is added, and SHALL be migrated only when the strict check of the `arr-migration` capability passes; the pages SHALL say so and where the key is set. A plan read under one numbering SHALL be "Not looked up yet" under the other until it is read again. A series whose type in Sonarr is not standard, daily or anime SHALL be skipped with that reason.

#### Scenario: By its identifier
- **WHEN** Sonarr holds a series named *Wobbly Lighthouse* with a TheTVDB identifier, and two stored series share that name
- **THEN** the series with that identifier is the one migrated, and with a TheTVDB key it follows TheTVDB's aired order

#### Scenario: No key
- **WHEN** TheTVDB has no key in Axis and an administrator opens a Sonarr connection
- **THEN** the page offers the reading, says that a series would come under TMDb's numbering only when its episodes agree, and says where the key is set

#### Scenario: Under TMDb's numbering
- **WHEN** TheTVDB has no key in Axis and a series passes the strict check
- **THEN** the series follows TMDb's numbering, its files are linked to the episodes Sonarr has them on, and it is held as any migrated series is

### Requirement: An anime series is migrated from Sonarr like any other
A series that Sonarr has as anime SHALL be migrated as any series is: matched by its TheTVDB identifier, following the numbering any migrated series follows (TheTVDB's aired order with a key, else TMDb's through the strict check), its episodes matched and monitored as any migrated series' are, its files linked to the episodes Sonarr names and shown as migrated from Sonarr, and held until a person starts searching. It SHALL be of the kind anime in Axis, and the preview's row SHALL say so. A file SHALL be linked where Sonarr has it whatever number its name states. Under TheTVDB's aired order, Sonarr's own absolute number for each episode of seasons 1 and up SHALL be compared with TheTVDB's, on the preview and by the run, and the run SHALL keep what it found on the series. The preview, the run's report, the series' history and the series' page SHALL say for how many episodes the numbers agree, differ or are missing on one side, and SHALL name the episodes that differ with both numbers, the first 50 of them. A difference SHALL change nothing that is migrated, and a comparison that cannot be made SHALL be said as not compared and SHALL NOT stop the migration. Under TMDb's numbering an episode has no absolute number, and nothing SHALL be compared. A series of a kind Axis does not know SHALL be skipped.

#### Scenario: Migrated with its files
- **WHEN** Sonarr holds *Hoshi no Kagami* as anime, with two seasons and a file for every episode that Axis sees at the mapped paths
- **THEN** the series is in Axis as anime, every file is linked to the episode Sonarr has it on and says "Migrated from Sonarr", and nothing is searched for

#### Scenario: A file named by its absolute number
- **WHEN** Sonarr has the file `[KumoSubs] Hoshi no Kagami - 14 [1080p].mkv` on S02E02
- **THEN** it is linked to S02E02

#### Scenario: The numbers differ
- **WHEN** Sonarr gives S03E02 the absolute number 29 and TheTVDB, as Axis holds it, gives it 30
- **THEN** the series is migrated as it would be otherwise, and the report says the absolute numbers differ, naming that episode and both numbers

#### Scenario: Anime under TMDb's numbering
- **WHEN** Axis has no TheTVDB key and an anime series passes the strict check
- **THEN** it is migrated as anime under TMDb's numbering, and its history says nothing of absolute numbers
