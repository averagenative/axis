## MODIFIED Requirements

### Requirement: An administrator can replace a series' download in flight
When a grab of a series is in flight and an administrator chooses another release for the episodes it holds, the confirmation SHALL name the download and offer to replace it, as for a film. When another download of the series that no grab of the series follows is still at a download client, it SHALL offer no replace, SHALL name that download and link to the Downloads page, and a post that asks for the replace SHALL end nothing. A download of a season pack SHALL be one download followed by its one grab, whatever number of episodes it holds, and SHALL never be taken for such a download. While such a download is at a client, no grab of the series SHALL be claimed, and with no grab of the series in flight the confirmation SHALL say that a download of the series is still at a download client and that Axis grabs nothing while it is there.

#### Scenario: A second download of the series at a client
- **WHEN** one grab of a series is downloading and another download of the series, which no grab follows, is still at a download client
- **THEN** no replace is offered, the page names the other download and links to the Downloads page, and a post that asks for the replace ends nothing

#### Scenario: A season pack alone
- **WHEN** the only download of a series in flight is a season pack that holds several episodes, and an administrator chooses a release of one of them
- **THEN** the replace is offered as before: the pack is one download

#### Scenario: Only the stray is left
- **WHEN** no grab of a series is in flight and a download of it that no grab follows is at a download client
- **THEN** the confirmation of a release names that download and offers nothing, and a grab by hand is refused as in flight
