## MODIFIED Requirements

### Requirement: Accepted releases are ranked
Accepted releases SHALL be ranked with a torrent whose indexer reports 0 seeders after every other accepted release, whatever its quality, and then by quality preference, then preference score, then revision, then the remaining tie-breakers, and the ranking SHALL be explainable. A torrent whose seeders are not known SHALL NOT be ranked as one with 0 seeders. A torrent with 0 seeders SHALL still be accepted, and SHALL be taken when no release above it can be had. Among torrents with 0 seeders the order SHALL be the one the remaining keys give. Where the ranking is explained, a release ranked above a torrent with 0 seeders for that reason SHALL be said to be so because the other is a torrent with no seeders.

#### Scenario: Quality first
- **WHEN** one accepted release has a higher quality and another a higher preference score
- **THEN** the higher quality ranks first

#### Scenario: A torrent with no seeders of a higher quality
- **WHEN** a search for Example Movie (2010) finds `Example.Movie.2010.1080p.BluRay.x264-GRP`, a torrent with 0 seeders, and `Example.Movie.2010.1080p.WEB.H264-OTHER`, a torrent with 52 seeders, and the profile accepts both and ranks BluRay 1080p above WEB-DL 1080p
- **THEN** the WEB-DL ranks first and is grabbed, and the grab's reason says that the other is a torrent with no seeders, which ranks after every other acceptable release, whatever its quality

#### Scenario: One seeder is not none
- **WHEN** the BluRay has 1 seeder and the WEB-DL 52
- **THEN** the BluRay ranks first, by quality, as before

#### Scenario: Seeders not known
- **WHEN** a torrent whose seeders are not known and a torrent with 0 seeders of a higher quality are accepted
- **THEN** the one whose seeders are not known ranks first, and against a torrent of its quality with seeders it ranks as before

#### Scenario: Several torrents with no seeders
- **WHEN** a BluRay 1080p and a WEB-DL 1080p are accepted, each a torrent with 0 seeders
- **THEN** the BluRay ranks first, as before

#### Scenario: The only one accepted
- **WHEN** the only accepted release is a torrent with 0 seeders
- **THEN** it ranks first and is grabbed

#### Scenario: The next best after a failure
- **WHEN** the WEB-DL with 52 seeders was grabbed and fails, and the BluRay with 0 seeders is the one acceptable release left
- **THEN** the search for the next best grabs the BluRay

#### Scenario: Usenet of a lower quality
- **WHEN** a Usenet release of HDTV 1080p and a torrent of BluRay 1080p with 0 seeders are accepted, whichever kind of indexer is preferred
- **THEN** the Usenet release ranks first

#### Scenario: The smaller first
- **WHEN** a profile takes the smaller release first, and a smaller torrent with 0 seeders and a larger one with seeders of the same quality are accepted
- **THEN** the larger one with seeders ranks first

#### Scenario: A plugin's rank
- **WHEN** a plugin prefers a torrent with 0 seeders over a release of the same quality with seeders
- **THEN** the torrent with 0 seeders still ranks after it

#### Scenario: By hand
- **WHEN** a person grabs a torrent with 0 seeders from a manual search, where it is listed under the acceptable releases below one with seeders
- **THEN** it is grabbed
