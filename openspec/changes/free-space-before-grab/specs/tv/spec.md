## ADDED Requirements

### Requirement: An episode waits for room, and a pack is not split to fit
Before a series' search claims a release it SHALL check that there is room for it, as a send does. When the first release the search would send does not fit, the search SHALL send nothing, SHALL NOT try a release ranked below it, and SHALL end "waiting for room", with a sentence that names the release, its size, the place without room, its free space, what is on its way there and what the release needs. A search of a season or of the whole series whose pack does not fit SHALL NOT fall back to its episodes in the same search; the episodes' own searches SHALL go on as their pacing says, each with its own best release. The episodes the search was for SHALL be wanted and their series SHALL NOT count among the series that need attention; the series' page, the episodes' rows and Wanted SHALL say "Waiting for room" and link to the disk's or the client's page. A series SHALL wait once, for the last release that did not fit, and its waiting episodes SHALL be paced as for a search that found nothing acceptable. Within a minute of its place having room for it again, or of its place no longer being judged, those episodes SHALL be due for search, the titles that waited longest first while the room lasts. A grab of the series, or a later search of it that ends otherwise, SHALL end its wait. When the send refuses for room after the search's own check, the grab SHALL be closed as not sent and the release SHALL NOT go on the blocklist. When the space could not be checked, the grab SHALL go ahead as before and the search's sentence SHALL say so.

#### Scenario: A pack that does not fit
- **WHEN** a search of the whole of Lantern Bay (2019) finds Lantern.Bay.S01-S04.2160p.WEB-DL of 412 GiB, and the disk Attic, where its downloads land and its library folder is, has 300 GiB free
- **THEN** nothing is grabbed, the search ends "waiting for room", its sentence names the pack, 412 GiB, Attic, 300 GiB free and 432 GiB needed, and it does not search the episodes one by one

#### Scenario: Episodes searched later
- **WHEN** a later search of S01E03 of Lantern Bay (2019) finds an episode of 9 GiB at the same quality
- **THEN** it is grabbed

#### Scenario: Two searches, one wait
- **WHEN** a season's search and then an episode's search of Lantern Bay (2019) both end "waiting for room"
- **THEN** the series waits once, for the episode's release, and room for it makes the season's and the episode's searches due

#### Scenario: Room again
- **WHEN** Attic's next check finds 500 GiB free
- **THEN** within a minute the episodes the pack was for are due for search

#### Scenario: Not checked
- **WHEN** the client reports no free space and no path mapping of it leads to a disk
- **THEN** the pack is grabbed, and the search's sentence says that the free space for it could not be checked

### Requirement: A person's grab of a series' release that does not fit needs a tick
A series' manual search page SHALL mark each release that does not fit, with the place and its figures, worked out from the stored figures without asking a client. Grab and Grab it anyway SHALL NOT be offered for such a release, and a post to them SHALL send nothing and say why, with a link to Grab this one. The confirmation of Grab this one and of Grab it by force SHALL say in one sentence where the room is short, and SHALL send the release only with a tick "Send it although there is not enough room", which the history SHALL record with the figures and the person's name. When the space could not be checked, the page and the confirmation SHALL say so in one line and SHALL ask for no tick.

#### Scenario: Marked
- **WHEN** an administrator opens the manual search of Lantern Bay (2019) while Attic has 300 GiB free
- **THEN** the pack of 412 GiB is marked "Does not fit: needs 432 GiB on Attic, 300 GiB free", and no client was asked anything

#### Scenario: By force
- **WHEN** an administrator confirms Grab it by force on a release that does not fit, without the tick
- **THEN** nothing is sent, and the confirmation asks for the tick

#### Scenario: With the tick
- **WHEN** the administrator confirms Grab this one on the pack with the tick
- **THEN** it is sent, and the history says it was sent without room on Attic, with the figures and the administrator's name
