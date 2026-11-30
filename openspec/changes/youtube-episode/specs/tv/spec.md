## ADDED Requirements

### Requirement: A YouTube video picked for an episode is a grab of the series
A YouTube video an administrator picks for an episode SHALL be a grab of the series made by hand and bound to that episode, as a grab by force is: claimed with the series' row and the episode locked, refused while the episode is in flight or an import of the series is open, and imported for that episode whatever the fetched file's name says, the quality profile set aside and every other check of the import standing. While it is in flight no search SHALL grab a release of the episode, and the episode SHALL NOT be given another video. Its file SHALL be linked as the file of a grab by force is (by the person who picked it, kept by hand), and the episode's row SHALL say that its file came from a YouTube video a person picked for it.

#### Scenario: A pick in flight is not grabbed from the indexers
- **WHEN** a video picked for S01E02 waits to be fetched, and an indexer has a release of S01E02
- **THEN** an automatic search of S01E02 is skipped because a grab of it is in flight, a person's search grabs nothing, and nothing is sent to a download client

#### Scenario: The same episode again
- **WHEN** another video is looked up for an episode whose video waits to be fetched
- **THEN** it is refused, naming the download in flight
