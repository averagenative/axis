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

### Requirement: MusicBrainz is asked at one request a second, with a contact
Every request to MusicBrainz SHALL be paced at one a second on average for the whole installation, through one queue in which a person's look-ups go before the background's, and SHALL carry a User-Agent of the form `Axis/<version> ( <contact> )`, where the contact is the setting `music.contact`, or the project's repository address when it is not set. A 503 SHALL slow the queue down, after `Retry-After` when the answer carries one. A search's words SHALL be cut to 200 bytes and every character of the search syntax escaped.

#### Scenario: A burst of look-ups
- **WHEN** ten look-ups are asked within one second
- **THEN** they are sent one a second, and a person's search waits for at most the next free second

#### Scenario: Without a contact
- **WHEN** `music.contact` is not set
- **THEN** the User-Agent names Axis, its version and the project's repository address, and Music settings recommends a contact of the installation's own and links to MusicBrainz's rules for its web service

#### Scenario: Asked to slow down
- **WHEN** MusicBrainz answers 503 with `Retry-After: 5`
- **THEN** no request is sent to MusicBrainz for 5 seconds, and the request is tried again after them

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
When the Music module is on, the header's search SHALL show artists and albums under a Music tab and in "All", each album with its type, year and artist, and each artist with its disambiguation and a link to its page in Music. It SHALL ask MusicBrainz at most once a search, for the artists, and only for a search that an administrator sent (the box's form, a tab or a kind chosen); the albums SHALL be those the store has, by title or by an artist's name. What is sent while the box is typed in, a search of a person who is not an administrator, and another kind's tab SHALL ask MusicBrainz nothing.

#### Scenario: Two artists of one name
- **WHEN** an administrator searches the header for "Bo Sample" and MusicBrainz knows two artists of that name
- **THEN** MusicBrainz is asked once, and the Music tab lists both, each with its disambiguation

#### Scenario: Typed, not sent
- **WHEN** an administrator types "Copperfen" in the header's box and htmx asks for the results after a pause
- **THEN** MusicBrainz is asked nothing, the stored album "Copperfen Nights" is shown, and the page says that Enter looks for artists on MusicBrainz

#### Scenario: A viewer's search
- **WHEN** a person who is not an administrator searches the header for "Bo Sample"
- **THEN** MusicBrainz is asked nothing, and the stored artists and albums are shown, with no link to Add music

### Requirement: The groups that hold a recording are read in bounded pages
For a single song, the MusicBrainz provider SHALL read a recording search's answer with each recording's releases and their release groups where the answer gives them, and SHALL read the releases that hold one recording with their release groups, media and artist credits, in pages of 100, at most 3 pages. It SHALL store, for each recording and each group, the group's id, title, types, first release date and credit, and whether this recording is on a release of the group that the music import takes as a candidate, that is, whose media are all audio and whose status is official or not given; it SHALL keep at most 50 groups for each recording, chosen by the rank of a song's album and not by the order read, and SHALL record whether the list is whole. When 3 pages do not reach the release count, it SHALL also keep the artist's groups that the store holds and whose stored releases hold the recording. It SHALL read them again when they are older than 7 days and a person opens the page that uses them. An entry of another shape SHALL be left out with its reason, as for every answer of MusicBrainz, and the list SHALL then be marked as not whole. An answer larger than the reader's limit SHALL fail as larger than the limit.

#### Scenario: A recording on two pages of releases
- **WHEN** a recording is on 150 releases of 12 groups
- **THEN** the provider makes two requests, stores the 12 groups with their credits, and marks the list as whole

#### Scenario: A recording on very many releases
- **WHEN** a recording is on 400 releases, most of them compilations, and its studio album is among the releases of the fourth page
- **THEN** the provider makes three requests, keeps at most 50 groups by rank, adds the studio album when the store holds it with the recording on its releases, and marks the list as not whole

#### Scenario: A bonus track on an edition with a DVD
- **WHEN** a recording is on an album's group only on its edition whose media are a CD and a DVD
- **THEN** the group is stored for the recording with the mark that the recording is on no release of it that the import takes

#### Scenario: Read again only when old
- **WHEN** a recording's groups were read 2 days ago and a person opens the page that uses them
- **THEN** MusicBrainz is asked nothing for them

#### Scenario: An answer too large
- **WHEN** a recording search's answer is larger than the reader's limit
- **THEN** the provider reads none of it and reports that it was larger than the limit
