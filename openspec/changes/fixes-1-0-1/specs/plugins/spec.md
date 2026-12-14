## MODIFIED Requirements

### Requirement: The Webhook notifier groups repeated events by title
Each Webhook notifier destination SHALL have **Group repeated events**, **Off** or **By title**, with **By title** by default for a new destination and set by the upgrade on every destination in use, and a quiet time (5 minutes by default, 1 to 120) and a longest wait (30 minutes by default, 1 to 1440). With **By title**, the first event of a kind for a title that no person asked for, of a grab, a download, an import or `file.linked`, SHALL be sent at once, and the next ones of that kind for that title SHALL be held back and counted as taken. What is held SHALL be sent as one summary when no event of that kind came for the title for the quiet time, or at the longest wait after the first one held, also when no further event comes. A summary of one event SHALL be that event as it would have been sent. What is held SHALL be kept in the plugin's store and SHALL be sent after a restart. A destination SHALL hold the events of at most 100 titles and kinds at a time. What a person asked for, `attention.raised`, `attention.ended`, `import.needs-review`, `import.partial` and a test SHALL never be held. With **Off**, every event SHALL be sent at once, and what was held SHALL be sent at the next look. A summary SHALL say how many events of the kind came and for how many different episodes: an episode SHALL count once however many events name it, a run such as `S05E03-E04` SHALL count as its episodes and a season pack as the episodes of its season, and when the count cannot be told the summary SHALL leave it out rather than give a number that could be wrong; a window saved before the count existed SHALL still load, with the count unknown. The list of episodes SHALL name at most 10, then say truly how many more ("and N more"), or "and more than N more" when there were more than the summary keeps. A JSON destination SHALL get a summary as one event named `summary`, whose fields say which event it stands for, the title, how many, when the first and the last came, the kinds of failure, the episodes, `episode_count` (the count of different episodes, left out when it is not known), the season, the episodes still missing, the title's page and the line; a single event SHALL keep its fields. The Notices page SHALL show the three settings on a destination's form, refuse a value out of bounds in plain words with nothing saved, and say how each destination groups.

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

#### Scenario: Many failures of few episodes
- **WHEN** 75 automatic downloads of 10 episodes of one series fail, for a destination that groups by title
- **THEN** the summary says "74 more downloads failed for 10 episodes", and a JSON destination gets `episode_count` 10
