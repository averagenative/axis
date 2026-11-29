## RENAMED Requirements

- FROM: `### Requirement: Episode files are linked to the episodes Sonarr names, and kept`
- TO: `### Requirement: Episode files are linked to the episodes Sonarr names, and not upgraded automatically`

## MODIFIED Requirements

### Requirement: Episode files are linked to the episodes Sonarr names, and not upgraded automatically
An episode file SHALL be linked only when every episode Sonarr names for it matches: the series' episode at the same season and number in the numbering the series follows and, where Sonarr gives the episode's TheTVDB identifier and Axis holds one, the same identifier. A place Sonarr lists twice SHALL match nothing. A linked file SHALL be on every episode Sonarr names for it and SHALL be shown as migrated from Sonarr and brought over, with the administrator who confirmed the run and the date. A file that only identification linked to the series by its name, on other episodes than Sonarr names, SHALL be moved to the episodes Sonarr names and marked as migrated, when every episode matches and the file has the size Sonarr recorded; a file a person or an import linked SHALL stay where it is and be counted. A migrated file SHALL stay on the episodes Sonarr had it on whatever its name states: identification and placing files by their names SHALL NOT move it. It SHALL be brought over, not kept, and not upgraded automatically: no search SHALL take a release that holds an episode with such a file, a season pack included, and an import SHALL NOT replace it unless an administrator grabbed the release by hand and confirmed that it replaces the file, until an administrator lets it go, while the setting Better releases is "As each quality profile says", for the one episode on the series' page ("Let Axis upgrade it again") or for every such file of a connection on that connection's page ("Let Axis upgrade these files"). While the setting is "Never", neither switch SHALL be offered, and the file SHALL offer "Keep it by hand". A conversion SHALL treat the file as any file. Letting Axis manage such a file again on the links page, where its name gives its episodes, SHALL place it on those episodes, SHALL end its protection and SHALL leave its mark as migrated, so that a later run does not keep it again. A later run SHALL link no file of a migrated series that no longer follows TheTVDB's numbering in Axis, and the preview SHALL say how many files that leaves out.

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

### Requirement: A migrated series is not searched for until a person starts it
A series migrated from Sonarr SHALL be held: no scheduled search, no search for an upgrade, no search for an episode that airs later, no search after a change of its quality profile and no follow-up after a failed grab SHALL run for it until an administrator starts searching for the connection's series or for that series, or the run's tick starts it. An episode at a place where Sonarr has a file and Axis has none SHALL be held apart, and SHALL stay held when its series is started, until a file on it is brought over or was linked by a person or an import (a later run that links the file included), an administrator uses "Search for S01E01" on that episode, or an administrator starts the series with the tick, not pre-ticked, that includes these episodes. A search an administrator starts SHALL run while the series is held: "Search for S01E01" for one episode or "Search for this season" for one season SHALL search only that and leave the series held, "Search for every wanted episode" for the whole series SHALL end the series' hold, and a manual search SHALL list releases and end no hold. While a file that identification linked after the run is not brought over, the connection's page SHALL say so and that a later run brings it over. A held episode that is wanted SHALL say that Axis does not search for it until searching is started.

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

## ADDED Requirements

### Requirement: A series' episodes with files are not searched for a better release while Better releases is never
While the setting Better releases is "Never" (the default), no scheduled search, "Search now", search after a request's approval or a change of the series' profile, one-click grab or import of a grab Axis made SHALL take another release for an episode that has a file, whatever the profile says, a proper or a repack included; the quality decision SHALL give the reason "upgrades_never". A pack that holds an episode with a file SHALL be rejected for that reason, and only "Grab this one" SHALL take it. An episode without a file SHALL be searched as before. No episode SHALL be "Upgrade wanted" while the setting is "Never", including in the scheduler's due list.

#### Scenario: A pack over an episode with a file
- **WHEN** the setting is "Never" and a season pack holds one episode that has a file
- **THEN** the pack is rejected as "upgrades_never" for an automatic grab, and a person's "Grab this one" takes it

#### Scenario: Not wanted
- **WHEN** the setting is "Never" and an episode's file is below the cutoff
- **THEN** the episode is not "Upgrade wanted" and is not in the scheduler's due list
