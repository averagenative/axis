## ADDED Requirements

### Requirement: An indexer that is not working is asked again
The daemon SHALL ask a switched-on indexer that does not answer, or fails, again by itself, as a person's test asks it, and SHALL record what it finds as a test does: an indexer that answers SHALL be working again with no person. The first time SHALL be one minute after the contact that found it so, and each later time after a wait as long as the indexer had then been not working, at most 10 minutes. The daemon SHALL NOT ask again an indexer that refused its key, one that is switched off, one held because the site asked Axis to wait or because its allowance is used up while that lasts, or one that Axis holds because its pages changed or it answers with a browser challenge.

#### Scenario: Back after a restart
- **WHEN** an indexer is found not answering while its container restarts, and answers again a minute later
- **THEN** Axis asks it again within a few minutes, and its state is working without a person's test

#### Scenario: Still not answering
- **WHEN** an indexer that is not answering is asked again and still does not answer
- **THEN** the failed contact is recorded, and since when it has not been working is kept

#### Scenario: A refused key
- **WHEN** an indexer refused its key
- **THEN** Axis does not ask it again by itself

#### Scenario: Held by Axis for its pages
- **WHEN** a site's pages no longer look as its definition expects, and its hold's hour is over
- **THEN** the job does not ask it: a search, or a person's test or check, does
