## ADDED Requirements

### Requirement: A film waits for room, and no smaller release is taken in its place
Before a film's search claims a release it SHALL check that there is room for it, as a send does. When the first release the search would send does not fit, the search SHALL send nothing, SHALL NOT try a release ranked below it, and SHALL end "waiting for room", with a sentence that names the release, its size, the place without room, its free space, what is on its way there and what the release needs. The film SHALL be wanted and SHALL NOT count among the films that need attention; its page and Wanted movies SHALL say "Waiting for room" and link to the disk's or the client's page. Its automatic searches SHALL be paced as for a search that found nothing acceptable. Within a minute of its place having room for it again, or of its place no longer being judged, the film SHALL be due for search, the films that waited longest first while the room lasts. A grab of the film, or a later search of it that ends otherwise, SHALL end its wait. When the send refuses for room after the search's own check, the grab SHALL be closed as not sent, the release SHALL NOT go on the blocklist, and the search SHALL end "waiting for room". When the space could not be checked, the grab SHALL go ahead as before and the search's sentence SHALL say so.

#### Scenario: Waits
- **WHEN** a search of Hearth (1995) finds two acceptable releases, a 2160p of 80 GiB ranked first and a 1080p of 15 GiB, and the disk Attic, where its downloads land and its library folder is, has 90 GiB free
- **THEN** nothing is grabbed, the search ends "waiting for room", and its sentence names the 2160p release, 80 GiB, Attic, 90 GiB free and 100 GiB needed

#### Scenario: Wanted, not one that needs attention
- **WHEN** Hearth (1995) waits for room
- **THEN** Wanted movies lists it as "Waiting for room", and it is not counted in the notice about films that need attention

#### Scenario: Room again
- **WHEN** Attic's next check finds 200 GiB free
- **THEN** within a minute Hearth (1995) is due for search, and the next search grabs the 2160p release

#### Scenario: Room for one of two
- **WHEN** Hearth (1995) has waited since Monday for 80 GiB and another film since Tuesday for 70 GiB, both on Attic, and Attic has 110 GiB free
- **THEN** Hearth (1995) is due for search and the other film still waits

#### Scenario: Not checked
- **WHEN** the client reports no free space and no path mapping of it leads to a disk
- **THEN** the best release is grabbed, and the search's sentence says that the free space for it could not be checked

#### Scenario: The room went in between
- **WHEN** a search's check finds room and another send takes it before this one is recorded
- **THEN** the grab is closed as not sent, the release is not on the blocklist, and the search ends "waiting for room"

#### Scenario: A grab ends the wait
- **WHEN** an administrator grabs a release of Hearth (1995) by hand while it waits for room
- **THEN** it no longer waits, and no notice counts it

### Requirement: A person's grab of a film's release that does not fit needs a tick
A film's manual search page SHALL mark each release that does not fit, with the place and its figures, worked out from the stored figures without asking a client. Grab and Grab it anyway SHALL NOT be offered for such a release, and a post to them SHALL send nothing and say why, with a link to Grab this one. The confirmation of Grab this one and of Grab it by force SHALL say in one sentence where the room is short, and SHALL send the release only with a tick "Send it although there is not enough room", which the history SHALL record with the figures and the person's name. When the space could not be checked, the page and the confirmation SHALL say so in one line and SHALL ask for no tick.

#### Scenario: Marked
- **WHEN** an administrator opens Hearth (1995)'s manual search while Attic has 90 GiB free
- **THEN** the 2160p release of 80 GiB is marked "Does not fit: needs 100 GiB on Attic, 90 GiB free", the 1080p release is not, and no client was asked anything

#### Scenario: One click
- **WHEN** a post to Grab names the 2160p release
- **THEN** nothing is sent, and the answer says why and links to Grab this one

#### Scenario: Without the tick
- **WHEN** an administrator confirms Grab this one on the 2160p release without the tick
- **THEN** nothing is sent, and the confirmation asks for the tick

#### Scenario: With the tick
- **WHEN** the administrator confirms it with the tick
- **THEN** it is sent, and the history says it was sent without room on Attic, with the figures and the administrator's name

#### Scenario: Not checked
- **WHEN** the space cannot be checked
- **THEN** the page and the confirmation say so in one line, and Grab is offered
