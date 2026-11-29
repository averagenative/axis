## ADDED Requirements

### Requirement: A file played with byte ranges
The daemon SHALL send the bytes of a file it may play with HTTP byte ranges (RFC 9110 section 14). An answer SHALL carry `Accept-Ranges: bytes`, the media type of the file's container, its length, an entity tag and `Last-Modified`, and the security headers of every page with `Cache-Control: no-store`. One range (`bytes=a-b`, `bytes=a-`, `bytes=-n`) with at least one byte in the file SHALL be answered 206 with exactly those bytes and `Content-Range`; a last position beyond the end SHALL reach the end, and a suffix longer than the file SHALL be the whole file. One range with no byte in the file SHALL be answered 416 with `Content-Range: bytes */<size>`. Several ranges, a Range header that is not of bytes or not well formed, and a Range header whose `If-Range` is not the file's strong entity tag as it is now (a date never is) SHALL be answered with the whole file and 200, never with a multipart body. HEAD SHALL get the same head and no body. The body SHALL be read from the disk in pieces, never whole into memory, and neither reading the disk nor writing to the client SHALL block the daemon's main loop. When the client goes away, no more of the file SHALL be read for it. Nothing SHALL be converted, remuxed or written.

#### Scenario: The whole file
- **WHEN** an administrator asks for a file without a Range header
- **THEN** the answer is 200 with every byte of the file, its length, `Accept-Ranges: bytes` and the container's media type

#### Scenario: One range
- **WHEN** the request has `Range: bytes=10-19`
- **THEN** the answer is 206 with bytes 10 to 19 and `Content-Range: bytes 10-19/<size>`

#### Scenario: A suffix
- **WHEN** the request has `Range: bytes=-100`
- **THEN** the answer is 206 with the last 100 bytes

#### Scenario: Beyond the end
- **WHEN** the request's range starts at or after the end of the file
- **THEN** the answer is 416 with `Content-Range: bytes */<size>` and no body

#### Scenario: An empty file
- **WHEN** a file of no bytes is asked for, with or without a range
- **THEN** it is 200 with no body without a range, and 416 with a range

#### Scenario: Several ranges
- **WHEN** the request has `Range: bytes=0-9,20-29`
- **THEN** the answer is 200 with the whole file

#### Scenario: Not a range
- **WHEN** the Range header is malformed, such as a last position before the first, or a number too large for 64 bits as the first position
- **THEN** a malformed one is ignored (200, the whole file), and a first position beyond 64 bits is beyond the end (416)

#### Scenario: HEAD
- **WHEN** a file is asked for with HEAD, with or without a range
- **THEN** the head is that of the GET (200 or 206, the same length and range) and there is no body

#### Scenario: If-Range
- **WHEN** a range comes with `If-Range` naming the file's entity tag, and again with another entity tag and with the file's `Last-Modified`
- **THEN** the first is 206 with the range, the others 200 with the whole file

#### Scenario: Sent in pieces
- **WHEN** a file many pieces long is asked for
- **THEN** every byte arrives in order, and once it is sent nothing of the answer is held

### Requirement: Only what the database names, beneath its volume
What is played SHALL be named by a database identifier, never by a path from the request: an indexed video or audio file by its number, or a conversion's kept trial by the conversion's number. The path SHALL come from the database and SHALL be opened beneath the proven top of its volume: a library file through its library folder, which must be known and on the file's own volume, a trial through the volume's work area, which must be the daemon's own folder and not writable by others. No symbolic link SHALL be followed and nothing on another filesystem or mount SHALL be opened on the way; only a regular file SHALL be sent, and a trial's file only with the inode recorded when it was kept. A recorded path that is not in the stored form, or that would leave its folder, SHALL be refused before anything is opened. A file that is not there SHALL be answered 404 with a page that says so, once the volume is known to be the one proven; a volume that is away SHALL be answered 503 with `Retry-After`.

#### Scenario: Gone
- **WHEN** an indexed file is asked for after it was deleted from the disk
- **THEN** the answer is 404 and the page says that the file is not on the disk any more

#### Scenario: Not a media file
- **WHEN** an indexed text file, or a number that is no file, is asked for
- **THEN** the answer is 404

#### Scenario: A link in the file's place
- **WHEN** the file was replaced by a symbolic link to a file outside the volume
- **THEN** the answer is 403 and nothing of that file is sent

#### Scenario: A link on the way
- **WHEN** the library folder was replaced by a symbolic link to a folder outside the volume
- **THEN** the answer is 403 and nothing is sent

#### Scenario: Something that is not a regular file
- **WHEN** a FIFO is where the file was
- **THEN** the answer is 403, at once

#### Scenario: A recorded path that leaves its folder
- **WHEN** the file's record is changed to a path that, read in the stored form, goes up out of its folder
- **THEN** the answer is 403 and nothing is opened

#### Scenario: A folder of another volume
- **WHEN** the file's record is put in a library folder of another volume
- **THEN** the answer is 403

#### Scenario: A trial's file
- **WHEN** an administrator asks for a conversion's kept trial
- **THEN** its file in the work area is sent, with ranges, as a library file is

#### Scenario: Not the trial's own file
- **WHEN** another file, a symbolic link, or nothing is under the trial's name, the work area may be written by anyone, or the trial is not kept
- **THEN** the answer is 404 for another file, nothing or a trial not kept, and 403 for a link or such a work area

### Requirement: Who may play a file
Playing a file and making a link for it SHALL be an administrator's, with the session of the main web interface; making a link SHALL be a POST with the CSRF token, recorded in an audit line. These routes SHALL be answered on the main listener only: not on the portal's listener, and not on the worker API, where a worker's token grants nothing of them. They SHALL be switched with the module whose page shows them (the probe module for files, the conversions module for trials).

#### Scenario: Without a session
- **WHEN** a client without a session asks for a file, with GET or HEAD
- **THEN** it is sent to log in (an htmx request gets 401), and no byte of the file is sent

#### Scenario: Not an administrator
- **WHEN** a logged-in user who is not an administrator asks for a file, a range of it, or a trial
- **THEN** the answer is 403

#### Scenario: A worker's token
- **WHEN** a request for a file carries a worker's token and no session
- **THEN** it is answered as without a session

#### Scenario: The portal's listener
- **WHEN** the portal's listener is asked for a file's or a trial's player path, or a link's
- **THEN** it answers 404, as for any path it does not have

#### Scenario: Making a link needs the token
- **WHEN** a link is asked for without the CSRF token, or by a user who is not an administrator
- **THEN** the answer is 403 and no link is shown

### Requirement: A link for a media player
An administrator SHALL be able to make a link to a file or to a trial's file for a player outside the browser. The link SHALL carry the identifier, when it ends and a signature: a keyed hash of the kind, the identifier and the end under a key made at random when the daemon starts and kept in memory only, so that a restart ends every link. It SHALL work without a cookie, for GET and HEAD of that one file only, for 4 hours from when it was made; the page that shows it SHALL say when it ends and that anyone who has it can play the file until then. The signature SHALL be compared in constant time. A link with a wrong signature, for another identifier or kind, or ending further ahead than a link is made for, SHALL be answered 404; one that has ended, 410. A request from one of the request portal's addresses SHALL be answered 404. A link SHALL be made only for a video or audio file, or a kept trial, that is in the records. Under the links' prefix nothing else SHALL answer: only `/play/file/<one segment>` and `/play/trial/<one segment>` are public paths, and any other path there SHALL be answered as any unknown path is without a session.

#### Scenario: Making a link
- **WHEN** an administrator presses **Make a link for a media player**
- **THEN** a page shows the full address, says that it works for 4 hours and until when, and an audit line names the account

#### Scenario: Played without a cookie
- **WHEN** the link is opened without a session, with a range, or with HEAD
- **THEN** the file is sent as to an administrator, and no cookie is set

#### Scenario: Ended
- **WHEN** the link is opened after its 4 hours
- **THEN** the answer is 410 with a page that says to make a new one

#### Scenario: Another file
- **WHEN** the link's number is changed to another file's, or the link is used as a trial's
- **THEN** the answer is 404

#### Scenario: A changed signature
- **WHEN** one character of the signature is changed
- **THEN** the answer is 404

#### Scenario: Not made by this rule
- **WHEN** a link signed with the daemon's key ends further ahead than 4 hours
- **THEN** the answer is 404

#### Scenario: Nothing else under the prefix
- **WHEN** a path under the links' prefix that is not a link is asked for without a session
- **THEN** the answer is that of any unknown path without a session (the login), not a file

### Requirement: Answers at once are capped
At most a small number of files (8) SHALL be opened or sent at once, in all, links included; answers through links SHALL take at most that number less two places (at least one), so that an administrator's session always has places; a request beyond that SHALL be answered 503 with `Retry-After` and a page that says why. An answer through a link SHALL end when the link ends. A client that goes away SHALL give its place back. A client that takes nothing of its answer for two minutes while a piece waits for it SHALL be cut off and SHALL give its place back.

#### Scenario: Over the cap
- **WHEN** as many players as the cap allows each hold an answer, and one more file is asked for, directly or through a link
- **THEN** that request is answered 503 with `Retry-After: 5`, and the others go on

#### Scenario: A place given back
- **WHEN** one of those players goes away
- **THEN** its place is given back and the next request is served

#### Scenario: A client that stops reading
- **WHEN** a player stops reading while its answer has a piece waiting for it, for longer than the stall time
- **THEN** its connection is closed and its place given back

### Requirement: The Play cards
A file's page SHALL have, for an administrator and a video or audio file the last scan found, a card **Play** with a player (`video` with controls and `preload="metadata"`, or `audio` for a file with no picture) and a button **Make a link for a media player**. A conversion's page with a kept trial SHALL have a card **Play the original and the trial** with a player and a button for each of the original (while the last scan finds it) and the trial's file. The list of conversions SHALL link a kept trial to that card. From what the probe recorded (the container, the picture's codec and bit depth, the sound's codec), the cards SHALL say when most browsers probably cannot play a file, and point at the link, without asking which browser it is. The cards SHALL say that Axis sends the file as it is and that whether it plays depends on the browser. No script SHALL be added, and the content security policy SHALL allow media from the daemon itself only.

#### Scenario: The file page's player
- **WHEN** an administrator opens a video file's page
- **THEN** the card Play has a video player whose source is the file's player path, and the link button

#### Scenario: What a browser cannot play
- **WHEN** the file is HEVC in Matroska
- **THEN** the card says "Most browsers cannot play HEVC in Matroska. Use a link for a media player", and for H.264 in MP4 it says nothing of the kind

#### Scenario: An audio file
- **WHEN** the file has sound only
- **THEN** the player is an audio player

#### Scenario: Not for a viewer
- **WHEN** a user who is not an administrator opens the file's page
- **THEN** there is no player

#### Scenario: Compare the two
- **WHEN** an administrator opens the page of a conversion with a kept trial
- **THEN** it has a player for the original and one for the trial's file, and what most browsers can play of each

#### Scenario: From the list
- **WHEN** the list of conversions shows a kept trial
- **THEN** its row links to the card on the conversion's page, and a trial removed has no such link or card

#### Scenario: The policy
- **WHEN** any page is answered
- **THEN** its content security policy says `media-src 'self'`, and the pages carry no inline script or style
