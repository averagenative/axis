## ADDED Requirements

### Requirement: A destination's events are chosen in groups
A destination's form on the Notices page, and the steps that add a Matrix destination, SHALL show the events in groups, each a fieldset whose legend is the group's name and how many of its events are chosen as drawn ("2 of 13 chosen"), in this order: Needs attention (`attention.*`), Downloads (`grab.*`, `download.*`, `client.*`), Imports (`import.*`), Library and files (`title.*`, `library.*`, `file.*`), Conversions (`conversion.*`, `worker.*`), Indexers (`indexer.*`), Disks (`disk.*`), Requests (`request.*`), YouTube (`youtube.*`), and Axis itself (`system.*`, `settings.*`, `job.*`). An event in none of them SHALL be shown in a last group, Other, and no event SHALL be left out; a group with no event SHALL NOT be shown. Each event SHALL keep its own box, label and field. Each group SHALL have, first, a box for the whole group, labelled with the group's name, ticked when every event of the group is chosen. On save, a group's box that was ticked since it was drawn SHALL choose every event of the group, and one that was cleared SHALL choose none of them, whatever their own boxes say; a group's box left as it was drawn SHALL leave the choice to the events' own boxes. This SHALL work without script. What is stored SHALL NOT change: the destination's events, a line each in the catalogue's order, and a form that posts only the events' own boxes SHALL store what it stored before the groups.

#### Scenario: The groups and their order
- **WHEN** an administrator opens the form of a destination that gets `attention.raised`, `attention.ended`, `grab.sent` and `download.failed`
- **THEN** the events are shown in ten groups from Needs attention to Axis itself, with no Other; Needs attention reads "2 of 2 chosen" with its box ticked, Downloads reads "2 of 13 chosen" with its box not ticked, and `grab.sent`, `download.failed` and `client.failing` are in Downloads, each with its own box and label

#### Scenario: An event of no group
- **WHEN** the events to show include `podcast.fetched`, whose prefix is in no group
- **THEN** it is shown in a last group, Other

#### Scenario: A whole group ticked
- **WHEN** an administrator ticks "Every event in Downloads" on the form of a destination that gets `attention.raised` and `import.finished`, and saves
- **THEN** the destination gets the 13 events of Downloads and still `attention.raised` and `import.finished`, and no other event

#### Scenario: A whole group cleared
- **WHEN** an administrator clears "Every event in Downloads" on the form of a destination that gets every event of Downloads, and saves
- **THEN** the destination gets none of the events of Downloads, and its other events are kept

#### Scenario: One event of a whole group
- **WHEN** an administrator leaves "Every event in Downloads" ticked as it was drawn, clears `grab.sent`, and saves
- **THEN** the destination gets every event of Downloads but `grab.sent`, and the form shows "12 of 13 chosen" with the group's box not ticked

#### Scenario: The group's box decides
- **WHEN** an administrator ticks "Every event in Downloads", which was drawn not ticked, and clears `download.failed` in the same form, and saves
- **THEN** the destination gets every event of Downloads, `download.failed` among them

#### Scenario: The events one by one, as before
- **WHEN** a form posts `events:shown` and the boxes of `import.finished`, `attention.raised` and `disk.offline`, and no field of a group
- **THEN** the destination's events are stored as `attention.raised`, `disk.offline` and `import.finished`, a line each, as before the groups
