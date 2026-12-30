# metadata Specification (delta)

## ADDED Requirements

### Requirement: MusicBrainz provider
Axis SHALL have a MusicBrainz provider for the kind `album`, which asks MusicBrainz's web service (`/ws/2/`) directly, with no key and no server of the project between them, for: a search of artists, of release groups and of recordings; an artist; an artist's release groups, page by page until the count the answer gives is reached; a release group's releases with their media, tracks, recordings and artist credits; and a release. The provider SHALL store what it read in the metadata store (`meta_title` of the kind `album` and the `meta_music_*` tables), and pages SHALL read from the store.

#### Scenario: An artist's release groups
- **WHEN** a person opens the page of an artist whose release groups take three pages of answers
- **THEN** the provider asks for the three pages, stores every release group with its types, and the page lists them

#### Scenario: A release group's releases
- **WHEN** a person adds an album
- **THEN** its releases are stored with their media, tracks, lengths, recordings and credits, and the album's page reads them from the store

#### Scenario: A merged id
- **WHEN** MusicBrainz answers a lookup of a stored release group's id with the release group it was merged into
- **THEN** the stored album takes the new id and keeps the old one as another of its ids, and its files and history stay

### Requirement: MusicBrainz is asked under one request a second, with a contact
Every request to MusicBrainz SHALL be paced at one every 1.25 seconds for the whole installation, with no burst, through one queue in which a person's look-ups go before the background's; a request sent again after a wait SHALL count in that pace, and no setting SHALL make it faster. The requests SHALL share one connection that is kept open between them, except where Axis's connections are bound to a network interface; one that the server closed SHALL be opened again without a failure, and one with no request for 90 seconds SHALL be closed. Opening it SHALL have a limit of its own, apart from the answer's. One request SHALL be out at a time, and the next SHALL be paced from when the last one was sent, a request sent again on a new connection included. Every request SHALL carry a User-Agent of the form `Axis/<version> ( <contact> )`, where the contact is the setting `music.contact`, or the project's repository address when it is not set. A 503 SHALL slow the queue down, after `Retry-After` when the answer carries one. A 503 with `Retry-After`, or a 429, SHALL be a request to slow down and never a failure: it SHALL NOT count toward the back-off that failures start, and SHALL NOT be charged to what the request was for. A 503 that asks for a wait of at most 2 seconds, by the limit of the whole service or of its search servers or with no limit named, SHALL be taken as MusicBrainz being busy with everyone's requests: the request SHALL be sent again at the pace, with no growing pause, for as long as its caller's time allows, and a person's at most 6 times in all, none sent more than 7.5 seconds after it was first sent, with the time to open the connection not counted. Any other wait SHALL be taken as asked of this address, and the request SHALL be sent once more. What a person reads when MusicBrainz is busy SHALL say so. A search's words SHALL be cut to 200 bytes and every character of the search syntax escaped.

#### Scenario: A burst of look-ups
- **WHEN** ten look-ups are asked within one second
- **THEN** they are sent one every 1.25 seconds, and a person's search waits for at most the next free turn

#### Scenario: Two requests while the connection is opened
- **WHEN** a person searches while the background's request waits 8 seconds for the connection to MusicBrainz
- **THEN** the search waits for that request, is sent on the same connection at least 1.25 seconds after it, and no second connection is opened

#### Scenario: Without a contact
- **WHEN** `music.contact` is not set
- **THEN** the User-Agent names Axis, its version and the project's repository address, and Music settings recommends a contact of the installation's own and links to MusicBrainz's rules for its web service

#### Scenario: Asked to slow down
- **WHEN** MusicBrainz answers 503 with `Retry-After: 5`
- **THEN** no request is sent to MusicBrainz for 5 seconds, and the request is tried again after them, at least 1.25 seconds after the request before it

#### Scenario: Asked to slow down again
- **WHEN** MusicBrainz answers a look-up of recognition 429 with `Retry-After: 1`, or 503 naming a limit that is not the whole service's, and again when it is sent once more after that second
- **THEN** recognition waits 2 seconds more, then 4, 8 and at most 16 each further time, and asks again for the same folder; the folder gets no problem, no try and no wait, the back-off after failures does not count it, and a folder the run's time leaves no room for is the next run's first

#### Scenario: Busy
- **WHEN** MusicBrainz answers a person's search five times 503 with `Retry-After: 1` and `X-RateLimit-Zone: global`, and then answers it
- **THEN** the search is sent six times, at least 1.25 seconds apart, and the page shows what it found

#### Scenario: Busy each time
- **WHEN** MusicBrainz answers a person's search so every time
- **THEN** it is sent at most 6 times, and Add music and the header's search say that MusicBrainz is busy, show what Axis has stored, and begin the look-up again after a growing pause, for about a minute

#### Scenario: Syntax in the words
- **WHEN** a person searches for `Bo Sample AND "Copperfen` followed by 300 more letters
- **THEN** the query sent holds the words escaped and is at most 200 bytes, and it finds what the words find

### Requirement: MusicBrainz's answers are read strictly and within bounds
The provider SHALL read an answer of at most 4 MB (4,000,000 bytes) with the bounded JSON reader, SHALL keep a string of at most 1,000 bytes of valid UTF-8 without control or bidirectional characters, SHALL keep an id only when it is a UUID, and SHALL leave out an entry of another shape while it keeps the others. Three answers in a row that cannot be read SHALL make one notice "Worth a look" that links to Music settings, which shows the last answer that could not be read and why.

#### Scenario: An answer of another shape
- **WHEN** an answer lists a release whose `id` is not a UUID and two releases that are well formed
- **THEN** the two are stored, the third is left out, and the album's page shows the two

#### Scenario: Too large
- **WHEN** an answer is larger than 4 MB
- **THEN** it is not read, and the look-up fails with that reason

#### Scenario: Three answers that cannot be read
- **WHEN** three answers in a row cannot be read
- **THEN** one notice links to Music settings, whose MusicBrainz card shows the last one's reason

### Requirement: An album's reference release is chosen by fixed rules
An album's reference release SHALL be, among its official releases whose every medium is audio: the earliest dated, then the one with the fewest tracks, then a release on Digital Media before one on CD, then one of the country of the installation's region. A group with no official release SHALL take all its releases as candidates, and its page SHALL say so. At import, any release of the group SHALL be a candidate unless a person chose one.

#### Scenario: A standard and a deluxe edition
- **WHEN** an album has a release of 12 tracks and a deluxe release of 15 tracks, both official and of the same date
- **THEN** the reference release is the one of 12 tracks

#### Scenario: A release on video
- **WHEN** a release of an album has a DVD among its media
- **THEN** it is not the reference release

### Requirement: Covers come from the Cover Art Archive, through two redirects at most
An album's cover SHALL be the front image of its reference release from the Cover Art Archive at 500 pixels for pages and 1200 pixels for tags, or the release group's front when the release has none. The provider SHALL follow at most two redirects, each over HTTPS to `archive.org` or one of its subdomains only, to a public address, with nothing of the installation sent. An image SHALL be taken only when it is a JPEG or a PNG of at most 4 MiB whose header gives its size, and SHALL be served from Axis's own copy.

#### Scenario: A cover behind two redirects
- **WHEN** the Cover Art Archive answers a front with a redirect to a host under `archive.org`, which redirects once more under `archive.org`
- **THEN** the image is fetched, stored and served by Axis

#### Scenario: A redirect to another host
- **WHEN** a redirect leads to a host that is not `archive.org` or one of its subdomains
- **THEN** it is not followed, and the album has no cover

#### Scenario: A third redirect
- **WHEN** a cover needs a third redirect
- **THEN** it is not followed, and the album has no cover

#### Scenario: Not an image
- **WHEN** what a cover's address gives is not a JPEG or a PNG
- **THEN** it is not stored

### Requirement: Music details are attributed
A page that shows details from MusicBrainz SHALL say that they come from MusicBrainz and link to the entity's page there, and a cover SHALL say that it comes from the Cover Art Archive.

#### Scenario: An album's page
- **WHEN** a person opens an album's page
- **THEN** it says that the details come from MusicBrainz with a link to the release group, and that the cover comes from the Cover Art Archive

### Requirement: Albums are found in the header's search
When the Music module is on, the header's search SHALL show artists and albums under a Music tab and in "All", each album with its type, year and artist, and each artist with its disambiguation and a link to its page in Music. It SHALL show what the store has at once, and ask MusicBrainz behind the page for the artists alone, once a search unless MusicBrainz is busy, and only for a search that an administrator sent (the box's form, a tab or a kind chosen); the albums SHALL be those the store has, by title or by an artist's name. What is sent while the box is typed in, a search of a person who is not an administrator, and another kind's tab SHALL ask MusicBrainz nothing.

#### Scenario: Two artists of one name
- **WHEN** an administrator searches the header for "Bo Sample" and MusicBrainz knows two artists of that name
- **THEN** MusicBrainz is asked once, and the Music tab lists both, each with its disambiguation

#### Scenario: Typed, not sent
- **WHEN** an administrator types "Copperfen" in the header's box and htmx asks for the results after a pause
- **THEN** MusicBrainz is asked nothing, the stored album "Copperfen Nights" is shown, and the page says that Enter looks for artists on MusicBrainz

#### Scenario: A viewer's search
- **WHEN** a person who is not an administrator searches the header for "Bo Sample"
- **THEN** MusicBrainz is asked nothing, and the stored artists and albums are shown, with no link to Add music
