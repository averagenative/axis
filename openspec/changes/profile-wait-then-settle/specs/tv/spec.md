## ADDED Requirements

### Requirement: An episode waits for a better quality as its profile says
An episode with no file SHALL wait as its series' profile's waits say, counted from the later of when it became wanted (its row written, or its monitoring last switched on) and when it aired (its air date and `tv.air_delay`); with no air date, from when it became wanted. A release that fills several episodes SHALL wait for the latest start among the wanted episodes it fills that have no file. A search that accepts nothing and finds releases rejected only for the wait SHALL end "waiting": the episode is wanted, not one that needs attention, and a season's search that ends so SHALL fall back to its episodes. Each episode's next automatic search SHALL be no later than the moment the next step of its wait is over, and never sooner than its pacing makes it otherwise. While it waits, its reason (its row, and Wanted episodes) SHALL say what it waits for and from which day each lower quality is accepted.

#### Scenario: Waiting, then settled
- **WHEN** an episode whose profile takes 2160p at once, 1080p after 14 days and 720p after 45 became wanted ten days ago, and a search finds a 1080p and a 720p release of it
- **THEN** nothing is grabbed, the search ends "waiting", its next search is 14 days after it became wanted, and fifteen days in the 1080p is grabbed

#### Scenario: Aired later than wanted
- **WHEN** an episode became wanted a month before it aired
- **THEN** its wait counts from when it aired

#### Scenario: An air date that moves
- **WHEN** the metadata sync moves the air date of an episode that waits
- **THEN** that episode is searched again soon, and paced by its new start; the other episodes are not touched
