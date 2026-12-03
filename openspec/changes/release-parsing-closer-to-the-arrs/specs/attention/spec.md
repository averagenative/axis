## ADDED Requirements

### Requirement: A release Axis is not sure of has a notice for its title
A film or a series with a standing question about a release SHALL have a notice of its own under "Waiting for you", of the kind `movies.question` or `tv.question`, whose number is the title's standing questions, which names the title, says to answer, and links to the title's card "Needs your answer". When more than five titles of one kind have a question, they SHALL be one notice with their number, linking to the Wanted page's tab "Needs your answer". A further question on a title SHALL raise that title's number and SHALL NOT make a second notice for it. A film or an episode with a standing question SHALL NOT also be counted among the titles that need attention. The notice SHALL end when the title has no standing question.

#### Scenario: One series
- **WHEN** Tenkuu Rangers has two standing questions
- **THEN** one notice under "Waiting for you" says that Axis is not sure of 2 releases of Tenkuu Rangers, and its link opens the series' card "Needs your answer"

#### Scenario: Many series
- **WHEN** six series each have a standing question
- **THEN** one notice says 6 series, and its link opens TV's Wanted page on the tab "Needs your answer"

#### Scenario: Asked again after a dismissal
- **WHEN** an administrator dismissed the notice of Tenkuu Rangers and a search raises another question for it
- **THEN** the notice comes back with the higher number

#### Scenario: One cause, one notice
- **WHEN** the only release the last search of a wanted film found is a question
- **THEN** the film has the question's notice and is not counted among the films that need attention

#### Scenario: Answered
- **WHEN** an administrator answers the last question of a title
- **THEN** the title's notice is gone at the next reading

## MODIFIED Requirements

### Requirement: Releases that wait for a person have their own notice
A release that no search takes by itself and that a person may take with "Grab this one" (numbered beyond the series' data in part, in the place of a file kept by hand, or one that was downloaded before without a file for an episode) SHALL be counted where its search is stored, unless it was left first because it does not hold what was searched for (another episode, nothing that is wanted): a person who took it would not fill the episode. A release that no search takes only because of a doubt that a search asks a person about (a name that fits two titles, an indexer's identifier of another title, a number read two ways, two seasons and nothing between) SHALL NOT be counted here: it is a question, with a notice of its own, or nothing. The series that have an episode needing attention because its last search found such a release SHALL have a notice of their own under "Waiting for you", which says what to do, and such an episode SHALL NOT also count its series among the series that need attention. An episode's last search SHALL be the last finished search of that episode alone: a release found by a search of a season or of the whole series does not bring its series into this notice. The notice SHALL link to a list of exactly those episodes. The notice SHALL end when the episode is grabbed, imported or no longer wanted; when a person's grab of the release fails, the episode SHALL stay in the notice until it is searched again.

#### Scenario: A release for another episode
- **WHEN** a search for S01E03 finds only a release that holds S01E04 and an episode the series' data does not have
- **THEN** the release is not counted as one that waits for a person, and S01E03's series is not in that notice for it

#### Scenario: The list behind the notice
- **WHEN** one series has an episode that waits for "Grab this one" and another series' episode needs attention for another reason
- **THEN** the notice's link opens TV's Wanted page listing the first episode and not the second

#### Scenario: Only a person can take it
- **WHEN** the last search of an episode found one release, which holds the place of a file kept by hand, so that no search grabs it
- **THEN** a notice says 1 series has an episode that only a person can take, and the series is not counted in the notice about series that need attention

#### Scenario: Beside the others
- **WHEN** one series has such an episode and another series' releases were all rejected by its profile
- **THEN** there are two notices, one for each, and the count is 2

#### Scenario: Grabbed
- **WHEN** a person grabs the release
- **THEN** the notice about releases only a person can take is gone at the next count of the series

#### Scenario: An anime release that is asked about
- **WHEN** the last search of S06E12 of Tenkuu Rangers found only `[Tsuki] Tenkuu Rangers 137 [1080p]`, whose number is read only after the series' name
- **THEN** the series is not in the notice about episodes that only a person can take, and the release's question has its own notice
