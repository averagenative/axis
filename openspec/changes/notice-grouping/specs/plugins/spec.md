## ADDED Requirements

### Requirement: A notice of a title's grab, download or import names its one thing
The events of grabs, of downloads other than `download.progress`, of imports and `file.linked` SHALL carry the episodes they are about in words such as `S05E03` and their count, the season when the episodes are of one, the path of the page in Axis where a person acts on the event, and whether a person asked for it. The page SHALL be the releases of the episode or of the season for a grab or a download of a series, the series at the season for an import of a series, the movie for a movie, and the import itself for an import that needs a person or waits. An event SHALL count as asked for by a person when it is of a release a person chose, of a manual search, of **Search now** of a movie or of one episode, of the search that adding a movie starts within 15 minutes of a person adding it (a movie placed for a request of the request portal included), or of an import a person asked for, overrode or assigned; **Search now** of a season or of a series SHALL NOT count, and neither SHALL the search that adding a series starts, whoever added it and however soon after. `download.failed` and `download.gone` SHALL say whether Axis puts the release on the blocklist and whether it looks for another, by the follow-up's own rules, and for a series how many aired, monitored episodes have no file; `download.failed` SHALL carry the kind of its reason. The Webhook notifier's line of such an event SHALL name the title, its year, the episodes, and for a grab or a download the release; SHALL say why in the plain words that the download layer recorded; SHALL say what Axis does about a failed download only when the event says so; and SHALL end with the absolute link when the address of Axis for links is set.

#### Scenario: An automatic download of one episode fails
- **WHEN** a download of S05E03 that Axis grabbed fails because the posting is incomplete
- **THEN** the line is "Download failed: The Lantern Keepers (2031) S05E03, The.Lantern.Keepers.S05E03.1080p.WEB-DL-GRP. The posting is incomplete on the Usenet servers: too many of its parts are missing, so it cannot be completed. Axis puts the release on the blocklist and looks for another one." and the link to the releases of that episode

#### Scenario: A release a person chose fails
- **WHEN** a download of a release that a person chose by hand fails
- **THEN** the line says that Axis puts the release on the blocklist and, as it was chosen by hand, does not look for another

#### Scenario: Search now of a season
- **WHEN** a release of **Search now** of a season fails
- **THEN** its event does not count as asked for by a person

#### Scenario: A person adds a movie or a series
- **WHEN** a release of the search that Axis starts when a person adds a movie fails within 15 minutes of the adding, and so does a release of the search that Axis starts when a person adds a series
- **THEN** the event of the movie counts as asked for by a person, and the event of the series does not

#### Scenario: An import of a season finishes
- **WHEN** an import of a series' season 5 finishes
- **THEN** its event links to the series at season 5, and an import of it that needs a person links to the import

### Requirement: The Webhook notifier groups repeated events by title
Each Webhook notifier destination SHALL have **Group repeated events**, **Off** or **By title**, with **By title** by default for a new destination and set by the upgrade on every destination in use, and a quiet time (5 minutes by default, 1 to 120) and a longest wait (30 minutes by default, 1 to 1440). With **By title**, the first event of a kind for a title that no person asked for, of a grab, a download, an import or `file.linked`, SHALL be sent at once, and the next ones of that kind for that title SHALL be held back and counted as taken. What is held SHALL be sent as one summary when no event of that kind came for the title for the quiet time, or at the longest wait after the first one held, also when no further event comes. A summary of one event SHALL be that event as it would have been sent. What is held SHALL be kept in the plugin's store and SHALL be sent after a restart. A destination SHALL hold the events of at most 100 titles and kinds at a time. What a person asked for, `attention.raised`, `attention.ended`, `import.needs-review`, `import.partial` and a test SHALL never be held. With **Off**, every event SHALL be sent at once, and what was held SHALL be sent at the next look. A JSON destination SHALL get a summary as one event named `summary`, whose fields say which event it stands for, the title, how many, when the first and the last came, the kinds of failure, the episodes, the season, the episodes still missing, the title's page and the line; a single event SHALL keep its fields. The Notices page SHALL show the three settings on a destination's form, refuse a value out of bounds in plain words with nothing saved, and say how each destination groups.

#### Scenario: Fifteen failures of one series
- **WHEN** fifteen automatic downloads of one series fail within a few minutes, for a destination that groups by title
- **THEN** the first is sent at once, the others are held, and once the series has been quiet for the quiet time one summary says how many more failed, for which reasons, what Axis does, which episodes, and how many still have no file, with a link to the series at the season

#### Scenario: A person adds series with many episodes
- **WHEN** a person adds five series with hundreds of episodes, and the downloads of Axis's searches for them fail one after the other, for a destination that groups by title
- **THEN** the first failure of each series is sent at once and the others of that series are held and sent as summaries

#### Scenario: A title that is never quiet
- **WHEN** failures of one series keep coming every four minutes with a quiet time of five
- **THEN** the summary is sent at the longest wait after the first one held

#### Scenario: One held event
- **WHEN** a window holds one event when it is due
- **THEN** that event is sent as its own line

#### Scenario: A person's grab
- **WHEN** several releases that a person chose fail for one title
- **THEN** each is sent at once, on its own

#### Scenario: A restart
- **WHEN** Axis stops while events are held, and starts again after the quiet time
- **THEN** the summary is sent soon after the start

#### Scenario: Off
- **WHEN** a destination is set to **Off**
- **THEN** every event is sent to it at once, and what it held is sent at the next look

#### Scenario: Needs attention
- **WHEN** a notice of one title appears, ends and appears again, and an import of it needs a person
- **THEN** each is sent at once

### Requirement: A plugin can do work at intervals
A plugin's description SHALL be able to name a `tick` function, appended to the interface without raising its version. Axis SHALL call it about every 30 seconds while the plugin is active, and once soon after it starts, with the time of the call, one at a time for each plugin and within its event deadline, and SHALL NOT call it while plugins are paused or Axis stops. A plugin built before it SHALL have none and SHALL not be called. A tick that returns `FALSE` SHALL be written in the log, and the next SHALL come as ever.

#### Scenario: A plugin built before
- **WHEN** a plugin built against the header before `tick` is loaded
- **THEN** it is loaded as before and no tick is called for it

#### Scenario: Held events with no further event
- **WHEN** the Webhook notifier holds events and no further event comes
- **THEN** its tick sends them when they are due
