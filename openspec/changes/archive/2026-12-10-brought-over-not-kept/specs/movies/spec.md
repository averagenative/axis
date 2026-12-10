## RENAMED Requirements

- FROM: `### Requirement: A movie's file that was migrated is marked and kept`
- TO: `### Requirement: A movie's file that was migrated is marked and not upgraded automatically`

## MODIFIED Requirements

### Requirement: A migrated movie is not searched for until a person starts it
A movie migrated from Radarr SHALL be held: no scheduled search, no search for an upgrade, no search after a change of its quality profile and no follow-up after a failed grab SHALL run for it until an administrator starts searching for the connection's movies or for that movie ("Let Axis search for it"), or the run's tick starts it. A held movie that would read as wanted SHALL be marked "Held" in the movies list and on its page, and its page SHALL say that Axis does not search for it until searching is started; a held movie whose migrated file is brought over SHALL NOT say so, since starting changes nothing for it. "Search for this movie" and Manual search by an administrator SHALL end the movie's hold. A movie that Radarr has a file for which Axis does not see SHALL stay held when the others are started, until a later run finds its file or an administrator starts that movie.

#### Scenario: Held through the scheduler
- **WHEN** a monitored movie without a file was migrated and the scheduler runs three times
- **THEN** it was not searched for, and its page says Axis does not search for it until searching is started

#### Scenario: One movie, by a person
- **WHEN** an administrator presses "Search for this movie" on a held movie that has no file
- **THEN** it is searched, and it is held no longer

#### Scenario: A file Axis does not see
- **WHEN** Radarr has a file for a movie, Axis does not see it, and searching is started for the migrated movies
- **THEN** that movie stays held and its page says why

### Requirement: A movie's file that was migrated is marked and not upgraded automatically
A file linked by migrating SHALL be shown as migrated, with the app, the administrator who confirmed the run and the date. It SHALL be brought over, not kept: it SHALL carry the mark that keeps a file from another release, but SHALL NOT be called kept, and it SHALL NOT be left out of a conversion. It SHALL NOT be upgraded automatically, whatever the movie's quality profile says and whether or not the movie is held: no automatic search and no "Search for this movie" SHALL look for an upgrade of it, a one-click grab SHALL be refused, and an import SHALL NOT replace it unless an administrator grabbed the release by Manual search and confirmed there that it replaces the file. Its pages SHALL say "Brought over: not upgraded automatically" while the setting Better releases is "As each quality profile says", and only "Brought over from Radarr" where the origin helps while it is "Never", and SHALL NOT name a person as keeping it. While the setting is "As each quality profile says", an administrator SHALL be able to let it go: one file with "Let Axis upgrade it again" on the movie's page, or every file the connection brought over with "Let Axis upgrade these files" on the connection's page; while it is "Never", neither switch SHALL be offered, and the file SHALL offer "Keep it by hand", which makes it kept by hand. That release SHALL be confirmed on a page that writes nothing, SHALL let go of no file a person kept or linked by hand, and SHALL search nothing at once: the scheduler finds the upgrades at its ordinary pace, within the search budget it has. The switch for a connection SHALL be gone with the connection when it is forgotten. Letting Axis manage such a file again on the links page SHALL end its protection and SHALL leave its mark as migrated, so that a later run does not keep it again.

#### Scenario: Shown
- **WHEN** an administrator opens the files of a movie whose file was migrated
- **THEN** the file says "Brought over from Radarr", with the administrator's name and the date, and that Axis does not upgrade it automatically

#### Scenario: Not upgraded by itself
- **WHEN** a brought-over file is below its profile's cutoff and the movie is no longer held
- **THEN** the movie wants no upgrade and no automatic search runs for one

#### Scenario: Let go
- **WHEN** the setting is "As each quality profile says", an administrator confirms "Let Axis upgrade these files" for the connection, and a movie that is not held has a brought-over file below its profile's cutoff
- **THEN** the file is no longer protected, the movie wants an upgrade and is searched for one at the ordinary pace, and a file a person kept or linked by hand is as it was

#### Scenario: Converted as any file
- **WHEN** a conversion run is planned over a library holding a brought-over file
- **THEN** the file is listed like any other file, and the converted file is brought over still

#### Scenario: Better releases is never
- **WHEN** the setting is "Never"
- **THEN** the file shows "Brought over from Radarr" without "not upgraded automatically", no "Let Axis upgrade" switch is offered, and "Keep it by hand" is offered on the file

## ADDED Requirements

### Requirement: A movie with a file is not searched for a better release while Better releases is never
While the setting Better releases is "Never" (the default), no scheduled search, "Search now", search after a request's approval or a change of the movie's profile, one-click grab (Grab, Grab it anyway) or import of a grab Axis made SHALL take another release for a movie that has a file, whatever its profile says, a proper or a repack included; the quality decision SHALL give the reason "upgrades_never". A movie without a file SHALL be searched as before. No movie SHALL be shown as "Upgrade wanted" while the setting is "Never". A person's own action SHALL stay possible: a manual search SHALL list the releases as rejected for that reason, and "Grab this one" SHALL take one with the profile set aside, its confirmation listing the file it replaces. The import of such a grab SHALL replace the file, with the tick that names the file only where the file is kept by hand or brought over.

#### Scenario: A file on disk
- **WHEN** the setting is "Never" and a movie below its profile's cutoff has a file, and the scheduler runs
- **THEN** nothing is grabbed for it

#### Scenario: A manual search
- **WHEN** a person opens the manual search of that movie
- **THEN** the releases are listed as rejected with the reason, and "Grab this one" is offered and takes the release

#### Scenario: A movie without a file
- **WHEN** the setting is "Never" and a movie has no file
- **THEN** it is searched for as before
