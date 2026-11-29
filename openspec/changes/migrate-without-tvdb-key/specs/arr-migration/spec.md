## ADDED Requirements

### Requirement: Without a TheTVDB key a series comes under TMDb's numbering only when every episode agrees
While Axis has no TheTVDB key, a Sonarr SHALL be read, TheTVDB SHALL be asked nothing, and for each matched series whose two lists were read the details provider's own episodes SHALL be read, each season only when the store's are not fresh. A series SHALL then be migrated under the details provider's own numbering (TMDb's) only when the strict check passes: every place Sonarr monitors or has a file for, the specials included, is listed once, can be read, and has an episode of TMDb's at the same season and number that the two give the same air date; an episode without a file that neither side dates agrees, an episode with a file that neither dates and an episode dated on one side only do not; an episode Sonarr neither monitors nor has a file for is not checked; each episode of a file on several episodes is checked; and TMDb has no episode that has aired, at a place Sonarr does not list, in a season the series would monitor (a season Sonarr monitors, or one it does not list while it monitors later seasons; never the specials). Any other series SHALL be skipped as "TMDb's numbering does not agree with Sonarr's" with the first episode at fault, both dates and how many more do not agree. A series whose TMDb episodes were not read where they matter SHALL be "Not looked up yet". The run SHALL make the check again for each series in its transaction, and SHALL NOT bring one that does not pass then, saying which episode. A later run SHALL link a file of such a series only while the series follows that numbering and the check passes against its own episodes. The numbering a Sonarr's series come under SHALL be part of what a confirmation is of. With a TheTVDB key a series SHALL follow TheTVDB's aired order, as the `tv` capability states.

#### Scenario: Read without the key
- **WHEN** Axis has no TheTVDB key and an administrator reads a Sonarr
- **THEN** the reading completes, TheTVDB receives no request, and the preview says that series would come under TMDb's numbering through the strict check, with the way to set the key

#### Scenario: Every episode agrees
- **WHEN** TMDb has every episode Sonarr monitors or has a file for at the same season and number with the same air date
- **THEN** the series is migrated under TMDb's numbering, each file linked to the episodes Sonarr has it on, a double episode's to both, and nothing is searched for

#### Scenario: A day apart
- **WHEN** Sonarr dates S01E02, which has a file, 2020-01-13 and TMDb dates it 2020-01-14
- **THEN** the series is skipped with "Sonarr dates S01E02 2020-01-13, and TMDb 2020-01-14", and nothing of it is migrated

#### Scenario: A special with a file
- **WHEN** Sonarr has a file for S00E01, which it does not monitor, and TMDb dates that special otherwise
- **THEN** the series is skipped, naming S00E01

#### Scenario: A double episode TMDb splits
- **WHEN** Sonarr has one file on S01E01 and S01E02, both dated the same day, and TMDb dates S01E02 a week later
- **THEN** the series is skipped, naming S01E02, and the file is linked to nothing

#### Scenario: No air date
- **WHEN** Sonarr has a file for an episode that neither Sonarr nor TMDb dates
- **THEN** the series is skipped, saying neither gives it an air date

#### Scenario: An announced episode
- **WHEN** Sonarr monitors an episode without a file that neither Sonarr nor TMDb dates yet, and every other episode agrees
- **THEN** the series is migrated

#### Scenario: An aired episode Sonarr does not list
- **WHEN** TMDb has an aired fifth episode of a season Sonarr monitors, and Sonarr lists four
- **THEN** the series is skipped, naming that episode and its date

#### Scenario: Not read
- **WHEN** TMDb does not answer for a season of the series that Sonarr monitors
- **THEN** the series is "Not looked up yet", and reading again reads it

#### Scenario: Changed before the run
- **WHEN** TMDb's date of an episode of a series in the preview changes in the store before the run takes that series
- **THEN** the series is not migrated, the run says which episode no longer agrees, and the other series are migrated

#### Scenario: A key set after the page was made
- **WHEN** an administrator sets a TheTVDB key and then confirms a run on a page made without it
- **THEN** nothing is migrated and the preview is shown again

### Requirement: The held titles of a forgotten connection start in one step
While a movie or a series is held as brought, or as downloading, and no connection names it any more, the Migrate page SHALL say how many there are and SHALL lead to one confirmation that starts them all. The confirmation SHALL say how many titles are held, how many are missing something monitored, the schedulers' pace, and what stays held because the app had a file Axis does not see; it SHALL warn that Axis cannot ask Radarr or Sonarr what they are downloading or still monitor, and SHALL need the administrator's statement that they are stopped or no longer monitor these titles. Its post SHALL carry the digest of the counts, and a page made before they changed SHALL be refused. Starting SHALL end those holds in one transaction, with a line in each title's history, SHALL search nothing at once, and SHALL NOT end the hold of a movie or an episode held because the app had a file Axis does not see. A title that has its file SHALL NOT be searched for because it was started.

#### Scenario: Forgotten while held
- **WHEN** an administrator forgets a Radarr connection while three of its movies are held, one of them monitored without a file
- **THEN** the Migrate page says three movies migrated through a connection that was forgotten are still held, and links to the step that starts them

#### Scenario: Without the statement
- **WHEN** the administrator confirms without ticking that Radarr and Sonarr are stopped or no longer monitor these titles
- **THEN** nothing is started and the page asks for the tick

#### Scenario: Started
- **WHEN** the administrator confirms with the tick
- **THEN** the three holds end, a movie whose file Axis does not see stays held, nothing is searched at once, and the scheduler then searches for the movie without a file and for no movie that has its file

### Requirement: The Migrate page is found from the setup guide and the empty lists
While the Migrate module is on, the setup guide's step about what is already on disk SHALL say that a library Radarr or Sonarr manages is migrated, with a link to the Migrate page; and the Movies list and the TV list, empty and not filtered, SHALL say to an administrator that Axis can migrate from Radarr or Sonarr, with the same link. A person who is not an administrator SHALL NOT be shown it, nor anyone while the module is off.

#### Scenario: An empty TV list
- **WHEN** an administrator opens the TV list and Axis manages no series
- **THEN** the page says Axis can migrate a Sonarr's series, and links to the Migrate page

#### Scenario: A viewer
- **WHEN** a user who is not an administrator opens the empty Movies list
- **THEN** the page says nothing of migrating

#### Scenario: Migrate switched off
- **WHEN** the Migrate module is switched off
- **THEN** neither the setup guide nor the empty lists mention it
