# music Specification (delta)

## ADDED Requirements

### Requirement: The Music module is off until an administrator switches it on
The Music module SHALL be registered after the Books module and SHALL be off by default. While it is off, its pages SHALL answer 404, Music SHALL NOT be among the media types, no album SHALL be searched, grabbed, imported or recognized, and MusicBrainz SHALL NOT be asked. Switching it off SHALL remove nothing.

#### Scenario: A fresh installation
- **WHEN** Axis starts for the first time
- **THEN** the Modules page lists Music as off, Media's second row does not name Music, and no request is made to MusicBrainz

#### Scenario: Switched off with albums
- **WHEN** an administrator switches the module off while it manages albums with files
- **THEN** the artists, albums, their files and their history stay, and nothing of them is searched until it is switched on again

### Requirement: Music is set up with a naming choice
When an administrator first switches Music on, the Music settings page SHALL ask how albums are named, offering the built-in choices "Artist/Album (Year)/NN - Title", "Artist/Artist -Year- Album/NN - Title", "Artist/Year - Album/NN - Title" and "Artist/Album/NN - Title", each with an example written out, with the first selected until a person picks another. The choice SHALL apply to what Axis files from then on. Changing it SHALL NOT rename a file that is already in a library.

#### Scenario: The choices
- **WHEN** an administrator switches Music on and opens Music settings
- **THEN** the page lists the four naming choices with an example of each, and "Artist/Album (Year)/NN - Title" is selected

#### Scenario: The choice changed
- **WHEN** an administrator changes the naming choice while albums are in a library
- **THEN** no file is renamed or moved, and the next album Axis files is named by the new choice

### Requirement: An album is a release group, and its releases are evidence
A managed album SHALL be one MusicBrainz release group, managed at most once. Its releases, with their media and tracks, SHALL be stored as evidence for matching, and SHALL NOT be followed or monitored. Each album SHALL have a reference release, which its page and its count of songs use until a release is matched or chosen. A person SHALL be able to choose a release; then only that release matches at import.

#### Scenario: Added from a search
- **WHEN** a person searches Music for "Copperfen Nights" by Bo Sample and adds the album
- **THEN** the release group "Copperfen Nights" is managed, its releases are stored, its page lists the reference release's 12 tracks, and its state is Wanted

#### Scenario: Twice
- **WHEN** an album that is already managed is added again
- **THEN** it is refused, and the form links to the album's page

#### Scenario: A chosen release
- **WHEN** a person chooses the deluxe release of 15 tracks on an album's page
- **THEN** the album's songs are counted against that release, its songs in the library are matched to that release's tracks, and an import matches only that release

### Requirement: An artist's albums are added from a list the person reviews
An artist's page SHALL list the artist's release groups from MusicBrainz grouped by type, with the studio albums and the EPs ticked and every other type listed and not ticked, and SHALL add only the albums the person leaves ticked. Each type SHALL show how many albums it holds and which start ticked, and SHALL have a way to tick and to untick all of it that works without script and leaves every other choice on the page as it was. An album that Axis manages SHALL show its state and SHALL NOT be offered to be ticked. Adding an artist's albums SHALL NOT make Axis add later albums of the artist.

#### Scenario: The list
- **WHEN** a person opens Bo Sample's page, whose release groups are three albums, two singles and a live album
- **THEN** the three albums are ticked, the singles and the live album are listed and not ticked, and "Add these albums" adds the three

#### Scenario: No later albums by themselves
- **WHEN** MusicBrainz lists a new album of Bo Sample after a person added Bo Sample's albums, and Bo Sample is not followed
- **THEN** Axis does not add it

### Requirement: A page says that MusicBrainz is still being asked
A page that shows a search SHALL answer at once with the matching artists and albums that Axis has stored, and SHALL ask MusicBrainz for the artists and for the albums apart, so that neither waits for the other. While MusicBrainz is busy the page SHALL say so, and Axis SHALL ask again by itself with a growing pause, for about a minute and only while a page is open for it, within the limits of a person's look-up; then the page SHALL say that Axis has stopped and offer Try again. Read without script, the page SHALL be held for at most about 4 seconds and show the outcome itself. A page that waits for an artist's list from MusicBrainz SHALL be held for at most about 4 seconds. When that look-up is not done by then, the page SHALL say that Axis is still asking MusicBrainz and that the page can be reloaded, and SHALL show the outcome by itself when it comes. A refresh, a reload and another person who asks the same meanwhile SHALL join the look-up under way and SHALL NOT cause a request of their own. A failure SHALL be shown only when the look-up itself failed, and SHALL say whether MusicBrainz was busy, no connection could be opened, or MusicBrainz answered otherwise, and what to do.

#### Scenario: A slow answer
- **WHEN** a person searches Add music for "Copperfen Nights" and MusicBrainz takes 9 seconds to answer
- **THEN** the page answers at once with the albums and artists of those words that Axis has stored and says that it is asking MusicBrainz, shows the results by itself when they come, and MusicBrainz was asked once for the artists and once for the albums

#### Scenario: Two people
- **WHEN** a second administrator searches for the same words while the first search is still under way
- **THEN** both pages show the results of the one search

#### Scenario: Busy to the end
- **WHEN** MusicBrainz turns the search away as busy each time that Axis may ask
- **THEN** the page says "MusicBrainz is busy. Axis is asking again.", after about a minute says that Axis has stopped, with the button Try again, and does not say that no album matches

#### Scenario: Busy for the artists alone
- **WHEN** MusicBrainz is busy for the search of artists and answers the search of albums
- **THEN** the albums are shown, and the artists' part says that Axis is asking again

#### Scenario: Tick a whole type
- **WHEN** a person unticks one album by hand on Bo Sample's page and then presses "Tick all" of the singles
- **THEN** every single is ticked, the album stays unticked, and nothing is added until "Add these albums"

### Requirement: Each album has one switch for its missing songs, and nothing is monitored
Each album SHALL have one switch, shown as "Get the missing songs" when the album has songs and "Get this album" when it has none, and turned off by "Stop looking". While the switch is on and the album lacks songs, Axis SHALL search for the album on its schedule and take what it lacks. While it is off, Axis SHALL search nothing for it. An album added whole (by hand, from an artist's list, by a follow or by a request) SHALL start with the switch on; an album found on disk or in an import folder SHALL start with it off. No artist, album or release SHALL have a monitored flag.

#### Scenario: Added whole
- **WHEN** a person adds "Copperfen Nights"
- **THEN** its switch is on, and the next scheduled search looks for it

#### Scenario: Switched off
- **WHEN** a person presses "Stop looking" on a wanted album
- **THEN** no search is made for it, and its state is Not wanted, or Partly in library when it has songs

### Requirement: An album's state is worked out from the facts and explained
Each managed album SHALL show one state worked out from the facts, never stored: Not out yet, Wanted, Searching, Waiting to download, Downloading, To import, Waiting for you, In library, Partly in library, Needs attention or Not wanted. An album that needs attention SHALL say why and link to what resolves it. An album whose first release date is in the future SHALL NOT be searched for. An album that has a file for every song of its release SHALL NOT be searched again by itself, whatever its format. An album with some songs and its switch off SHALL be Partly in library, a quiet state that makes no notice.

#### Scenario: Not out yet
- **WHEN** an album is added whose first release date is next month
- **THEN** its state is Not out yet with the date, and no indexer is asked for it

#### Scenario: Partly in library is quiet
- **WHEN** an album has 9 of its 12 songs and its switch is off
- **THEN** its state is Partly in library, its page says "9 of 12 songs" and offers "Get the missing songs", and no notice is made

#### Scenario: In library
- **WHEN** an album of MP3 files has a file for every song of its release, and its profile prefers FLAC
- **THEN** its state is In library, and no scheduled search looks for it

### Requirement: Removing an album states the outcome
Removing an album SHALL keep its files where they are, and its confirmation SHALL say so with the folder. Removing an album and moving its files to the recycle folder SHALL be a second button of its own, of the danger kind and set apart, never a box to tick, and its confirmation SHALL say how many files of which album go, that the recycle folder of their disk deletes them after the time it keeps them (two days by default), which files of their folder and of the folders below it stay, and when recognition may add the album again (songs that stay, a second copy, a file put back). Only the files Axis linked to the album's songs SHALL be moved, and nothing SHALL be moved when anything the confirmation states has changed since it was shown. "Get this album" SHALL be switched off, and that recorded, before the first file moves, so that a removal that ends part-way, however it ends, never leads to a download of the songs that went; it SHALL be switched on again when nothing moved. When a file is not where Axis recorded it, nothing SHALL be moved, the album SHALL stay, and the answer SHALL say to scan the library first. When the removal ends after files moved, the person SHALL be told how many went, how many stay and why, their records SHALL survive a failed transaction, and the album SHALL stay in Music. A removed album SHALL NOT be added again by a follow. What the confirmation states SHALL include the place, inode, size and modification time that the library records of each file that goes and of each file of a second copy. One such action at a time SHALL work on an album, "Get this album" SHALL be on again only when the database says that no file of the album went, and when it cannot be put back the reply SHALL say so.

#### Scenario: Removing an album with files
- **WHEN** a person presses Remove on an album with 12 files
- **THEN** the confirmation says that Copperfen Nights is removed and that its 12 files stay where they are, in Bo Sample/Copperfen Nights (2019), and no file is moved

#### Scenario: Removing an album and its files
- **WHEN** a person presses the button that removes an album and moves its files
- **THEN** the confirmation says that the 12 files go to the recycle folder and are deleted after two days, names the files of the folder that Axis did not link to the album, which stay, and after it is confirmed the 12 files are in the recycle folder and the others are where they were

#### Scenario: A removal with files that ends part-way
- **WHEN** 8 of the 12 files went to the recycle folder and the ninth cannot be moved, or the database fails
- **THEN** the answer says that 8 went, that 4 stay and why, the album stays in Music with "Get this album" off, and no scheduled search looks for it

#### Scenario: The album's folder was renamed since the last scan
- **WHEN** a person confirms the removal with files and none of the 12 files is where Axis recorded it
- **THEN** nothing is moved, the album stays in Music, and the answer says that the files were not found there and to scan the library first

### Requirement: A format profile decides which release is acceptable and which is best
An album SHALL be judged by its format profile: its formats in order, each accepted or not and preferred or not, what each accepted format is kept as, the wait before a format that is not preferred is taken, whether a release that names no format is accepted, and words never accepted. A release SHALL be refused, with the rule named, when its name states a format the profile does not accept, when its size over the album's length gives fewer kilobits a second than its format allows or more than three times the top of its format, when its name says it is a discography or an image with a cue sheet, or when it is on the album's blocklist. A format that is accepted and not preferred SHALL be taken only after the album was searched for the profile's wait without a release of a preferred format. No profile SHALL upgrade a file. The built-in profiles SHALL be "MP3 first", "Lossless" and "MP3 for players", and an album added with no profile named SHALL take "MP3 first" unless the setting of new albums names another.

#### Scenario: FLAC before MP3
- **WHEN** a search for an album of the profile "Lossless" finds a FLAC release and an MP3 320 release of the album
- **THEN** the FLAC release is grabbed

#### Scenario: A lower format after the wait
- **WHEN** an album of the profile "Lossless" has been searched for 7 days and only an MP3 V0 release was found
- **THEN** the MP3 V0 release is grabbed, and before those 7 days it was listed as waiting for a preferred format

#### Scenario: MP3 first
- **WHEN** a search for an album of the profile "MP3 first" finds an MP3 V0, an MP3 320 and a FLAC release of the album
- **THEN** the MP3 V0 release is grabbed, and the FLAC release is listed as waiting for a preferred format

#### Scenario: FLAC when it is all there is
- **WHEN** an album of the profile "MP3 first" has been searched for 1 day and only a FLAC release was found
- **THEN** the FLAC release is grabbed, and an MP3 V0 release found after it is not taken

#### Scenario: A size that does not fit the format
- **WHEN** a release named as FLAC for an album of 45 minutes is 40 MB
- **THEN** it is refused, and its verdict names the size check

#### Scenario: A discography
- **WHEN** a release's name says it is a discography of the artist
- **THEN** it is refused, and its verdict says so

### Requirement: A release is matched to the album it names
A release SHALL match an album only when its artist fits the album's credit, its album title fits the album's title or the title of one of its releases once an edition's note is cleaned off, its marks of a kind agree with the group's types, and no other album of the artist in the store fits as well. A year before the group's first release SHALL be a reason to refuse; a later year SHALL NOT be. Each refusal SHALL name its rule. A manual search SHALL list every release with its verdict, and a person SHALL be able to grab one by force.

#### Scenario: Another album of the same artist
- **WHEN** an album "Copperfen Nights" is searched and a release is named "Bo Sample - Copperfen Nights Live (2021) [FLAC]"
- **THEN** it is refused as another album, and its verdict names the rule

#### Scenario: A single in an album's search
- **WHEN** an album is searched and a release of its artist and title carries the mark SINGLE
- **THEN** it is refused as another kind of release

#### Scenario: A remaster
- **WHEN** a release of the album carries the year 2024 and the mark "Remastered", and the album was first released in 2019
- **THEN** it is a match

### Requirement: Searches for albums are paced
Wanted albums SHALL be searched on a schedule of at most 5 albums every 15 minutes, least recently searched first, with the time between searches of one album growing from 6 hours to 7 days while nothing acceptable is found. A new album SHALL be searched within the next run, never at the moment it is added. An album searched 20 times without an acceptable release SHALL need attention, say so, and be searched weekly from then on; the Needs attention page SHALL have one notice of it that names it and links to its page, which its weekly searches SHALL NOT raise again. A grab SHALL NOT be a notice. The wait of a profile SHALL count from the album's first search that an indexer answered, and a change of the album's profile SHALL start it over. A search SHALL NOT ask MusicBrainz.

#### Scenario: Pacing
- **WHEN** a person adds 30 albums at once
- **THEN** at most 5 are searched in each run of 15 minutes, and none at the moment it is added

#### Scenario: Twenty searches
- **WHEN** an album has been searched 20 times without an acceptable release
- **THEN** its state is Needs attention with the reason, it is searched once a week, and Needs attention has one notice of it that links to its page

#### Scenario: A skipped search starts no wait
- **WHEN** a search of an album of the profile "MP3 first" is skipped because the album is not out yet, or ends in the indexers' errors alone
- **THEN** the album's wait for a preferred format has not started

### Requirement: The order of sources breaks ties
`music.protocol` SHALL be an ordered list of the kinds of source for music, Usenet then torrent by default, to which later stages add Soulseek and YouTube. It SHALL decide only between releases that the profile ranks equal and SHALL NOT make Axis take a lower format.

#### Scenario: Usenet before torrents
- **WHEN** a search finds a FLAC release on a Usenet indexer and a FLAC release on a torrent indexer
- **THEN** the Usenet release is grabbed

#### Scenario: A better format from a later source
- **WHEN** a search finds an MP3 320 release on Usenet and a FLAC release on a torrent indexer, for an album of the profile "Lossless"
- **THEN** the FLAC release is grabbed

### Requirement: A download of an album is checked and matched to a release
A finished download for an album SHALL be walked to three levels and at most 500 files, without following links and without unpacking an archive. Its audio files SHALL be confirmed by the probe. A file that does not decode, whose codec contradicts its extension, or that claims to be lossless over a lossy stream SHALL be refused. The files SHALL be assigned to the tracks of each candidate release of the album's group, and the best candidate SHALL be the one of lowest distance, with the weights and limits of `design.md` section 6. A file's recording id that is not its track's SHALL be left out of that pair's distance when the file's title is the track's, its number is the track's (on its disc, when it states one) and its length is within 10 seconds of the track's or not known; otherwise it SHALL weigh as `design.md` section 6 gives, and the same recording id SHALL always count. The import SHALL take the download when it brings every song the album lacks, leaves no audio file over, fits each track by title and within the grace of length, and has an album's distance below 0.20 and a worst track's below 0.40. It SHALL refuse a download of another artist or of files far off, a download with mixed formats, an archive or an image with a cue sheet, and a format the profile does not accept as the files are. The release that matched SHALL be recorded on the album.

#### Scenario: A complete album
- **WHEN** a download of the 12 FLAC files of "Copperfen Nights" finishes, and each fits its track by title and within 3 seconds
- **THEN** the 12 files are filed, the matched release is recorded, and the album is In library

#### Scenario: A stale recording id
- **WHEN** a download of the 12 FLAC files of "Copperfen Nights" fits each track by title, number and within 3 seconds, and one file carries a recording id that MusicBrainz no longer gives its track
- **THEN** the 12 files are filed, and nothing waits for a person

#### Scenario: Another edition
- **WHEN** a download holds the 15 files of the deluxe release of an album whose reference release has 12 tracks, and no release was chosen
- **THEN** the download is matched to the deluxe release, its 15 files are filed, and the album is In library with the deluxe release recorded

#### Scenario: A file that does not decode
- **WHEN** one file of a download does not decode
- **THEN** the download is refused with that reason, the release goes on the album's blocklist, and the next search may go on

#### Scenario: A lossless claim over a lossy stream
- **WHEN** a download's files are named `.flac` and the probe reads an MP3 stream in them
- **THEN** the download is refused with that reason

#### Scenario: An image with a cue sheet
- **WHEN** a download holds one long FLAC file and a cue sheet
- **THEN** it is refused with the message that Axis does not split an image

#### Scenario: An archive
- **WHEN** a download's audio is inside a RAR archive
- **THEN** the archive is not unpacked, and the download is refused with that reason

### Requirement: A download files only what an album lacks
An import SHALL file only the songs the album lacks. A file of a song that the album has already SHALL stay with the download and SHALL NOT become a second copy. A grab by hand for an album that has every song SHALL be refused with the reason, until the stage that replaces an album's files.

#### Scenario: An album with some songs
- **WHEN** an album has 9 of its 12 songs, its switch is on, and a download of the whole album fits
- **THEN** only the 3 missing songs are filed, and the other 9 files stay with the download

#### Scenario: Every song already
- **WHEN** a person grabs a release by hand for an album that is In library
- **THEN** the grab is refused with "Copperfen Nights has every song already"

### Requirement: A download that fits only in part is held with one question, and never blocks
When the best candidate passes every other rule but the download brings only some of what the album lacks, one or two tracks fit by length and not by title or the other way within twice the grace, the files fit another album of the artist better, or the tags name another album while the lengths fit, the import SHALL be held with one question on the album's page and one notice "Waiting for you" that names the album and links to the question. The answers SHALL be "File these songs", "It is another album" (for another album only) and "Refuse this download", each with a confirmation that states the outcome. A hold SHALL NOT stop other downloads, imports or searches.

#### Scenario: Part of an album
- **WHEN** a download brings 9 of the 12 songs of an album that has none
- **THEN** nothing is filed, the album's state is Waiting for you, its page asks with the three answers, and one notice links to it

#### Scenario: File these songs
- **WHEN** a person answers a hold of 9 of 12 songs with "File these songs", and the album's switch is on
- **THEN** the confirmation says that 9 songs are filed and that Axis keeps looking for the other 3, the 9 are filed, and the album is Wanted with 3 songs missing

#### Scenario: Refuse this download
- **WHEN** a person answers a hold with "Refuse this download"
- **THEN** the confirmation says that the release goes on the blocklist and whether the download's files at the client are removed, and the next search may go on

#### Scenario: Other work goes on
- **WHEN** one album's download is held and another album's download finishes
- **THEN** the other album is imported without waiting for the answer

### Requirement: Albums are named and placed by the naming choice
An album's files SHALL be named by the naming choice, with the artist as the album's credit, the year of the group's first release, a folder for each disc (`Disc 1`, `Disc 2`) for an album of several media, the track's position in two digits, the track's title and the file's own extension in lower case. Every part SHALL be made a safe name for FAT32 and exFAT: the characters `< > : " / \ | ? *`, control characters and bidirectional controls replaced or removed, leading spaces and trailing dots and spaces trimmed, an empty part written "Untitled", and each part at most 180 bytes cut at a character's boundary. A new album of an artist that has a folder in the library folder SHALL go into that folder. A name that is taken SHALL NOT be written over. A file SHALL be placed through the volume write layer only.

#### Scenario: One disc
- **WHEN** "Copperfen Nights" by Bo Sample, first released in 2019, is filed with the first naming choice
- **THEN** its third track is `Bo Sample/Copperfen Nights (2019)/03 - Example Light.flac` in the Music library folder

#### Scenario: Two discs
- **WHEN** an album of two media is filed
- **THEN** its tracks are in `Disc 1` and `Disc 2` inside the album's folder

#### Scenario: Characters a file system refuses
- **WHEN** a track's title from MusicBrainz is `What? / Why: "Now"` followed by a bidirectional control
- **THEN** the file's name holds none of `? / : "`, nor the control, and the track is filed

#### Scenario: A name that is taken
- **WHEN** a file of the name a song would get is in the album's folder already
- **THEN** it is not written over, that song's import is refused with "A file of that name is there already", and the album's page shows both paths

#### Scenario: An artist's folder that exists
- **WHEN** Axis files a new album of an artist whose folder in the library folder is named otherwise than the naming choice writes
- **THEN** the album goes into that folder

### Requirement: Axis tags what it downloads, and nothing else unless asked
While the setting "Write tags at import" is on, which it is by default, Axis SHALL write the tags of every MP3 and FLAC song it files from a download, from MusicBrainz and the matched release, itself and without another program, into the song's temporary file in the album's folder: its own tags, then every other byte of the download's file as it was, the audio, the pictures and every tag it does not own in their order. An MP3 file's ID3v2 tag SHALL keep its version (2.3 or 2.4), and a file without one SHALL get version 2.3. Axis SHALL give the written file the song's name only after reading it back and proving that its audio is the download's byte for byte, that every tag it does not own has the same bytes in the same order, that each value it wrote reads back as written, and that the file is of the size it predicted, and only after the file, flushed and read back once more from the disk, has the SHA-256 of the bytes it proved; a checksum SHALL be recorded, and a moved download's file deleted, only once so compared. Axis SHALL write every artist id of a credit and the release's types as MusicBrainz Picard writes several values, and SHALL remove a release's fact that MusicBrainz lacks only from a file whose own release id is absent or another release's. Otherwise, and for a song of another format, it SHALL file the download's file as it came, say why in one line on the album's page, and raise one notice only when every song the import filed was filed without tags for a reason other than its format. It SHALL NOT change a file already in a library unless an administrator switched Fix tags on and a person approved the plan. With the setting off, songs SHALL be filed as they came, without a line or a notice.

#### Scenario: An album is tagged
- **WHEN** a download of "Copperfen Nights" in MP3 or FLAC is taken
- **THEN** each filed file carries the album's MusicBrainz release, release group and recording ids, the year of the album's first release as its date, its track and disc numbers with their totals, the album artist and the title, and every other byte of the download's file: its audio, its pictures, its ReplayGain and its other tags

#### Scenario: An Ogg, Opus or M4A album
- **WHEN** a download of "Copperfen Nights" in Ogg Vorbis, Opus or M4A is taken
- **THEN** each song is filed as it came, the album's page says "Filed without tags:" with why, and no notice is raised for it

#### Scenario: The audio changed
- **WHEN** the file Axis wrote for a song has one byte of audio other than the download's
- **THEN** the written file is removed, the download's file is filed as it came, the album's page says "Filed without tags:" with the song and why, and when every song of the import was filed so, the album has one notice that links to its page

#### Scenario: The file read back is not the file proven
- **WHEN** one byte of the file Axis wrote for a song changes after its proof and before it is read back from the disk, which changes neither its inode, its size nor its times
- **THEN** the written file is removed, the download's file is filed as it came, saying that its checksum differs, and no checksum of the written file is recorded

#### Scenario: A credit of several artists
- **WHEN** a song of "Copperfen Nights" is credited to "Bo Sample feat. Ada Example", and the album is a live album
- **THEN** the filed MP3 file holds both artists' ids in one TXXX "MusicBrainz Artist Id" frame, joined by "/" in ID3v2.3 or separated by NUL in ID3v2.4, a FLAC file holds one MUSICBRAINZ_ARTISTID comment for each, and the release type is "album" then "live"

#### Scenario: A file of the same release
- **WHEN** a song's download was tagged for the release that Axis matched, with a label, a medium and a catalogue number that MusicBrainz does not have
- **THEN** the filed file keeps them; a download tagged for another release, or for none, has them removed

#### Scenario: A file Axis does not write
- **WHEN** a song is an MP3 file with an ID3v2.2 or unsynchronised tag, a compressed or encrypted frame, an ASPI or SEEK frame, junk before its first frame, or a tag that takes more than 16 MiB, or a FLAC file with an ID3v2 tag before it or a padding block that is not all zeros
- **THEN** it is filed as it came, with the reason on the album's page, and nothing is written for it

#### Scenario: Filed without tags, by links
- **WHEN** files are taken by hard links, and a song's written file fails its proof
- **THEN** the song is filed as it came by a hard link to the download's file, saying why, and the download keeps its files

#### Scenario: Filed without tags, by copies
- **WHEN** the Music folder is on another disk than the download, and a song's written file fails its proof
- **THEN** the song is filed as it came by a verified copy of the download's file, saying why, and the download's file is deleted after the import as after any move across disks

#### Scenario: No room for the tagged copies
- **WHEN** the download is on the disk of the Music folder, and the disk lacks room for a written copy of each song and the free space to keep when copying
- **THEN** the album is filed by a move or a hard link as it came, the disk is not filled, and each song's row says that there was no room

#### Scenario: Axis stops while a song is written
- **WHEN** Axis stops while a song is written, proven or read back
- **THEN** no file is left under a temporary name, the song is not filed as it came, and the next run writes it and files it

#### Scenario: Files already in a library
- **WHEN** an album with files already in a library gains a song from a download
- **THEN** only the new song's file is written, and the album's other files are not opened for writing

#### Scenario: The setting off
- **WHEN** "Write tags at import" is off and a download is taken
- **THEN** each song is filed as it came, and the album's page has no line about tags

### Requirement: An album's tracks can be played on its page
An album's page SHALL give each track that has a file its own audio player, which loads nothing until Play is pressed, through the file handler that serves byte ranges. A track whose format most browsers cannot play SHALL say so in words and offer its play link for another player. "Play in another player" SHALL make a list of the album's play links, in order, by a POST, with links that expire. When a track ends, the next track's player SHALL be loaded in its place, and where the browser allows, SHALL start. The player SHALL be for administrators until a switch for listening exists.

#### Scenario: Play an album
- **WHEN** an administrator presses Play on the first track of an album of MP3 files
- **THEN** the track plays from the file handler, and when it ends the second track's player takes its place

#### Scenario: A format most browsers cannot play
- **WHEN** an album's files are APE
- **THEN** each track's row says that most browsers cannot play APE, and offers its play link

#### Scenario: Play in another player
- **WHEN** an administrator presses "Play in another player" on an album of 12 tracks
- **THEN** Axis answers a list of 12 play links in the album's order, each of which expires as a file's play link does

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator opens an album's page
- **THEN** no player and no play link is on the page

### Requirement: Music's notices name their one thing
Every notice of the Music module SHALL name its one album, folder, source or helper and SHALL link to the page where it is acted on. A refused download, an album Partly in library and an album added by a follow SHALL NOT be notices.

#### Scenario: A held download
- **WHEN** a download for "Copperfen Nights" is held
- **THEN** one notice names "Copperfen Nights" and links to the question on the album's page

#### Scenario: A refused download
- **WHEN** a download for an album is refused
- **THEN** no notice is made, and the album's history and page say why

#### Scenario: Albums on disk that wait
- **WHEN** recognition leaves 2 album folders waiting for a person, and later 40
- **THEN** there are first 2 notices "Waiting for you", each naming its folder and linking to its row on Music on disk, and then one notice that counts the 40 and links to the folders that wait

### Requirement: The music already in a Music folder is recognized without changing it
Axis SHALL find out which albums the audio files of each Music library folder of the mode Keep are, by reading them through a read guard of their disk, and SHALL NOT write, rename, move or delete any file or folder of the library, nor write a tag, a sidecar or any other file there. An album recognized on disk SHALL be added with its switch off and the way it came "Found on disk", its library folder, its folder on disk where its files are at any depth, the default format profile, its artist, and the songs of its files counted against the release they match; the artist's folder SHALL be recorded only when the folder the album is in is named after the artist, never a folder of a genre or a letter; recognition SHALL NOT queue a search or a grab. An album that Axis manages already SHALL keep its switch and its profile, and SHALL gain the files as its songs. Each file SHALL be read once for each name, size, inode and modification time.

#### Scenario: Nothing written
- **WHEN** a folder of 12 MP3 files is recognized as "Copperfen Nights"
- **THEN** every file and folder of the library has the same names, sizes, modification times and contents as before, and no file was added

#### Scenario: Switch off
- **WHEN** an album is recognized on disk with 9 of its 12 songs
- **THEN** it is in Music, Partly in library with its switch off, and no search or grab of it is queued

#### Scenario: An album Axis manages already
- **WHEN** a folder is recognized as an album that a person added with its switch on
- **THEN** its files count as the album's songs, and its switch and profile stay as they were

#### Scenario: Read once
- **WHEN** recognition runs again over a folder whose files have the same names, sizes, inodes and modification times
- **THEN** no file of it is read again

#### Scenario: Rewritten in place
- **WHEN** a file's tags are rewritten and its size stays the same
- **THEN** its new modification time makes recognition read it again

#### Scenario: Below a genre's folder
- **WHEN** an album is recognized in "Rock/Bo Sample/Copperfen Nights"
- **THEN** that is the album's folder, "Rock/Bo Sample" is its artist's, and "Rock" is no artist's folder

### Requirement: Recognition records an album's folder only beyond doubt
Recognition SHALL record a folder as the album's folder only when it is beyond doubt: the one folder recognized as the album that is named for it, or else the one that holds most of the album's songs (two at least, more than half of the person's songs of it, and more than half of its own files). It SHALL NOT record a folder that holds a song of another album, a folder at the top of the Music folder, a folder named for another album of the artist that the catalogue has, or either of two folders named for the album. A song of the album in another folder SHALL be linked to the album as a song the person has, and SHALL NOT make that folder the album's.

#### Scenario: A stray song beside the album's folder
- **WHEN** songs 1 to 6 are in "Bo Sample/Copperfen Nights" and song 9 in "Bo Sample/A Night Drive"
- **THEN** the album has 7 songs and its folder is "Bo Sample/Copperfen Nights"

#### Scenario: A stray song alone
- **WHEN** song 9 alone is in "Bo Sample/A Night Drive"
- **THEN** the album has 1 song and no folder

#### Scenario: Songs of several albums
- **WHEN** the album's songs share a folder with a song of another album, such as a "Greatest Hits"
- **THEN** that folder is not the album's folder

### Requirement: Recognition groups the files of a folder into one album
One folder with audio files SHALL be one album, with the disc folders inside it ("CD1", "Disc 2") and its folder of bonus songs ("Bonus") joined to it; an album tag that ends in a disc ("(Disc 1)", "[CD2]") SHALL be read as the album and that disc. A folder of another name inside an album folder SHALL be an album folder of its own, and SHALL NOT make the album songs on their own. The audio files of an artist's folder that has album folders inside it, and those at the top of the library folder, SHALL be songs on their own, and SHALL end as not recognized without a notice. A folder SHALL end as not recognized, without a notice and without asking MusicBrainz, when it holds more than 200 audio files, when its files name two albums or two releases (each named by a quarter of its files or more), or when Axis could read none of its files.

#### Scenario: Disc folders
- **WHEN** a folder "Bo Sample/Copperfen Nights" holds "CD1" and "CD2" with the tracks of each disc
- **THEN** the two folders are one album, recognized once

#### Scenario: A Bonus folder and another
- **WHEN** an album's folder of 12 songs holds "Bonus" with 3 songs and "Live Takes" with 2 songs of another album
- **THEN** the album is one of 15 songs, recognized as its deluxe edition, and "Live Takes" is a folder of its own

#### Scenario: Two albums in one folder
- **WHEN** half of a folder's files are tagged as one album and half as another
- **THEN** the folder is not recognized, with that reason, and no notice is made

#### Scenario: Songs on their own
- **WHEN** an artist's folder holds album folders and 30 songs beside them
- **THEN** the 30 songs are listed as songs on their own, not recognized, and no notice is made

#### Scenario: Thousands of files
- **WHEN** a folder holds 3,000 audio files
- **THEN** it is not recognized, with the reason that it holds too many for Axis to match by itself, and none of its files is read

### Requirement: Recognition weighs the evidence in a fixed order
Recognition SHALL take, in this order: the release id the files' tags name (one look-up of that release); else the release group id they name; else their album artist and album, through a search of release groups that keeps only a group credited to an artist of the same name whose title is the album's; else the names of the folder and its artist's folder ("Artist/Artist -2019- Album", "Album (2019)"). It SHALL then match the files that are there to the group's releases as an import does, with their track numbers and totals ("3 of 12"); a track without a file SHALL be no fault. Of a group's releases it SHALL take the one with the fewest files that are no track of it, then the fewest that fit it only in part, then the one the files' totals fit, then the one every file fits, then the one the tags name, then the nearest, then the album's reference release, the earliest, and the one of the fewest tracks. The album SHALL be recognized for sure only when every file is a track of that release by title and length, the album's distance is below 0.20, no track's distance is 0.40 or more, and something beyond the tracks names the album: an id of it in the tags, album and artist tags that agree across the files and name its title and its artist, or the folders' names. A file whose title and whose disc and number are its track's SHALL fit by length when it is within 10 seconds of the track's, whatever the medium; without the number, the grace SHALL be the medium's. A file whose title tag is not its track's title but close to it SHALL fit by title when its disc and number are the track's and both lengths are known and within the medium's grace (never the 10 seconds above): close means the same once spaces are removed, or an edit distance of at most a fifth of the longer title's letters, with the same numbers, roman numerals, numbers in words and words of another recording or part ("live", "remix", "reprise", "intro", "outro") in both, so that "Part 1" is not "Part 2" and a live version is not its song. Titles SHALL be compared with the multiplication sign read as the letter x, MusicBrainz's titles of a track whose title is not known ("[untitled]", "[unknown]", "[no title]") and a bare "untitled" as one title, and a title of signs alone as the same only as the same text. A file that fits by title, number and length, its length within 10 seconds or not known, SHALL be weighed as if it had no recording id when its recording id is not the track's. In a folder of at least 4 files, each of them a track of the release by its title and by its disc and number, files whose length alone is farther off SHALL NOT stop recognition when they are at most one file in ten, and at least one: each SHALL be linked as its track, with the difference recorded on its link and named in the folder's row. Of two albums that are each sure, the one the files' totals, then their track numbers, then their ids fit SHALL be taken. A release id whose release the files do not fit SHALL NOT be trusted: the album's other releases and the albums the tags find SHALL be weighed. When the files fit it only with lengths farther off than 10 seconds, the album's other releases SHALL be weighed too. When another release of that same album fits every file by the rules above, with no file left over, and no release group id in the tags names another album, the folder SHALL be recognized for sure as that release, without a question, and its row and the album's history SHALL say that the files' tags name another edition and what the files do not fit of it (the owner's decision of 2026-12-27); but when the release the tags name fits every file with its few outliers and has a track for each file and no more, another edition SHALL be taken only when it too has a track for each file and no more, so that a complete album is never recognized as a part of a larger edition; anything else that fits SHALL be asked about. Artist names SHALL be compared whole. Text read from a file or a folder SHALL be bounded and made valid before it is stored or shown.

#### Scenario: Release id
- **WHEN** a folder's files carry the release id of the standard edition of "Copperfen Nights"
- **THEN** that release is looked up once, the folder is recognized as the album, and its songs are counted against that release

#### Scenario: Tags without ids
- **WHEN** a folder's files are tagged "Bo Sample" and "Copperfen Nights" without MusicBrainz ids
- **THEN** a search of release groups finds the album, its files are matched to its releases, and it is recognized

#### Scenario: One or two songs
- **WHEN** a person kept 2 songs of a 12-song album in "Bo Sample/Bo Sample -2019- Copperfen Nights", with its release id or with its album and artist tags only
- **THEN** the folder is recognized as the album, Partly in library, with its 2 songs

#### Scenario: The edition every file fits
- **WHEN** a folder holds 13 songs of an album whose standard edition has 12 tracks and whose deluxe edition has 15
- **THEN** the album is recognized with the deluxe edition as the release its songs are counted against

#### Scenario: An album or its single
- **WHEN** a folder holds only the title track of an album that MusicBrainz also has as a single
- **THEN** the folder waits for a person, unless its tag says "track 1 of 12" (the album) or "track 1 of 1" (the single)

#### Scenario: A release id the files do not fit
- **WHEN** a folder's files are songs 13 to 15 of the deluxe edition, tagged with the release id of the standard edition of 12
- **THEN** the folder is recognized as the album, its songs counted against the deluxe edition, and its row says that the files' tags name another edition, which they do not fit

#### Scenario: Another edition of the same album
- **WHEN** 12 files tagged with the release id of a CD of 12 tracks fit it except that the last one is 16 seconds longer, and a reissue of 12 tracks of the same album has that song at the file's length
- **THEN** the folder is recognized as the reissue with its 12 songs and no question is asked, and its row says "The files' tags name another edition, which they do not fit: track 12, Glass Ferry, is 16 seconds longer than on that edition."

#### Scenario: A complete album is not part of a larger edition
- **WHEN** the same 12 files fit no other edition of 12 tracks, and a limited edition of 30 tracks has the song at the file's length
- **THEN** the folder is recognized as the CD of 12 that its tags name, in library, and its row names the one length that is off

#### Scenario: No edition fits
- **WHEN** 13 files tagged with the release id of that CD hold a file that is no track of any release of the album
- **THEN** the folder waits for a person as before, and nothing is added

#### Scenario: Tags that name another album
- **WHEN** the files' release group id is another album's, or their release id is a release of another album, and their tracks fit an edition of "Copperfen Nights", which their album tag names
- **THEN** the folder waits for a person, and nothing is added

#### Scenario: Lengths entered by hand
- **WHEN** 14 files numbered "of 16" and tagged with a release id are each about 3 seconds longer than that release's lengths, which are whole seconds
- **THEN** the folder is recognized as that release, Partly in library with its 14 songs

#### Scenario: A last song a little longer
- **WHEN** 12 files numbered "of 12" fit the CD of 12 tracks except that the last one is 4 seconds longer, and a limited edition of 30 tracks has that song at the file's length
- **THEN** the folder is recognized as the CD of 12 tracks, with or without its release id, and no question is asked

#### Scenario: One length MusicBrainz has wrong
- **WHEN** 27 files of a reissue of two discs, tagged with its release id, are its tracks by title, disc and number, and one of them is 1:45 longer than MusicBrainz lists its track
- **THEN** the folder is recognized with its 27 songs, and its row says which track's length differs and by how much

#### Scenario: A recording id that MusicBrainz no longer gives its track
- **WHEN** 9 files of an album of two discs, tagged with its release id, are its tracks by title, disc, number and length, and one of them carries a recording id that is not the one MusicBrainz now gives that track
- **THEN** the folder is recognized as that release with its 9 songs, the file linked as its track

#### Scenario: A title tag typed a little otherwise
- **WHEN** 12 files tagged with their release are its tracks by number and length, and track 8's title tag is "Example Tyde" where MusicBrainz has "Example Tide"
- **THEN** the folder is recognized as that release with its 12 songs, and its row says "Track 8's title tag differs slightly ("Example Tyde")."

#### Scenario: The multiplication sign
- **WHEN** 3 files tagged with their release are its tracks by number and length, and their title tags write "tallow x amber" where MusicBrainz writes the multiplication sign (U+00D7) for the x
- **THEN** the folder is recognized as that release with its 3 songs

#### Scenario: A title that is another song
- **WHEN** a file numbered and timed as track 8 is titled "Example Tidings", "Part 2" for "Part 1", or "Example Light (Live)" for "Example Light"
- **THEN** its title does not fit, and the question quotes the file's title tag and the track's title: "08 - Example Tidings.flac is titled "Example Tidings", and track 8 is "Example Tide"."

#### Scenario: Too many lengths off
- **WHEN** 3 of those 27 files are far off their tracks' lengths, or one of a folder of 3 files is 25 seconds off
- **THEN** the folder waits for a person, and the question names each track and its difference

#### Scenario: Odd tags
- **WHEN** a file's tags hold a title of 5,000 bytes, a newline and bytes that are not UTF-8
- **THEN** the folder is read, the long value is left out, what is stored and shown is valid text without control characters, and nothing fails

### Requirement: Recognition tries other spellings before it finds no album
When the first search of a folder's words keeps no album, recognition SHALL search for the folders' names as they are, when they name another title than the tags, and SHALL take what that keeps as the folder's candidates. When that keeps none either, it SHALL make at most three other searches, in this order, and leave out each whose words an earlier one had: the same title without its edition ("(Deluxe Version)", "CD"), with the artist's name for "s/t" or "self-titled"; the folders' names in place of the tags', without their edition; and the words of either title by either artist, in any order. It SHALL stop at the first of those three that brings an album that the files fit cleanly, and SHALL weigh at most three albums of each search, so that what one finds never keeps the next from being made. An album found so SHALL be compared with the files as any other, and SHALL be recognized for sure only by the same rules; one that only the search in any order found, and that neither the tags nor the folders' names name, SHALL be asked about at most. A word that says a kind of release ("EP", "single", "split", "compilation", "live", "remixes") SHALL NOT be treated as an edition: an album found by leaving it out SHALL be asked about at most, unless an id in the tags names it. The folder's reason SHALL say which words found the album, or, when none did, which titles were searched for. A person's search SHALL have no second tries.

When all of this leaves the folder not recognized, and the folder's artist is known, recognition SHALL compare the folder's titles with the titles of that artist's albums, and SHALL weigh at most three more whose titles are the likest. An album found so SHALL be asked about, in the collection as in the import folder, and SHALL NOT be recognized, filed or counted as a second copy without a person's answer. The question SHALL name each of them that the files fit or nearly fit, and SHALL say what the comparison left open: a length that is not known or is off, another number of tracks in the tags, tracks without a file, files not read. A folder that is recognized or asked about without this look SHALL end the same with it.

The artist SHALL be known only by its MusicBrainz id: from the albums recognized for sure in the same parent folder, compilations of Various Artists and folders that are gone aside, when at least three in four of them are credited to one artist and to no other as often; and only when the parent folder's name, and the artist in the tags of every file that has one, are that artist, but for case, spaces, signs and "The", or name it in a joint credit. The titles SHALL be read from the artist's list when Axis has all of it and read it in the last 90 days, and otherwise also from one search among that artist's albums.

An album that has no official release of audio only SHALL be compared by the releases that it has, the official ones first, only when no other album found for the folder fits its files; in the import folder it SHALL be asked about, and never filed without a person's answer.

#### Scenario: An edition after the title
- **WHEN** a folder's files are tagged "Harbour Lights (Northland Limited Edition)" by Iron Wren, MusicBrainz has only "Harbour Lights" by Iron Wren, and every file fits it
- **THEN** the folder is recognized as Harbour Lights, and its row says that Axis searched for Harbour Lights by Iron Wren

#### Scenario: Tags that name a song's artist
- **WHEN** files tagged "Twin Rooms" by Lantern Joe are in "The Quiet Lanterns/The Quiet Lanterns -2003- Twin Rooms", and fit Twin Rooms by The Quiet Lanterns
- **THEN** the folder is recognized as that album

#### Scenario: An untagged folder with the rip's words in its name
- **WHEN** untagged files are in "Iron Wren/(1986)(320kbps) Iron Wren - Turbine"
- **THEN** its album is read as "Turbine" of 1986 and is found by the first search

#### Scenario: A title that an old tag cut off
- **WHEN** the files' album tag is "The Long Voyage with Captain Z", and the folder is named "1999 - The Long Voyage with Captain Zimmer"
- **THEN** the folder is recognized as The Long Voyage with Captain Zimmer; and when no folder's name gives the whole title, the album is asked about

#### Scenario: Self-titled
- **WHEN** the files' album tag is "s/t" and their artist Iron Wren
- **THEN** Axis searches for the album Iron Wren by Iron Wren

#### Scenario: Another spelling of the artist
- **WHEN** the files are tagged "Hall & Smith", MusicBrainz credits "Daniel Hall & John Smith", and every file fits the album
- **THEN** the folder waits for a person with that album, and is not recognized for sure

#### Scenario: Another album of the same artist
- **WHEN** a second try finds an album of the same artist whose tracks the files are not
- **THEN** the folder is not recognized, and nothing is linked

#### Scenario: Nothing to find
- **WHEN** MusicBrainz has nothing by any of a folder's words
- **THEN** it is asked at most six searches for the folder, the last only when the folder's artist is known and Axis has no recent list of all the artist's albums, and the folder is not recognized, with one sentence that names the titles searched for

#### Scenario: A title one word off, by a known artist
- **WHEN** a folder in "Iron Wren" is tagged "All Harbour Lights", two albums beside it are recognized as Iron Wren's, MusicBrainz has "All Harbour Light" by Iron Wren, and the files are all its tracks with their titles
- **THEN** the folder waits for a person with All Harbour Light, and the question names both titles

#### Scenario: An artist's name written differently
- **WHEN** a folder in "7 Wrens" is tagged "Tide Tables" by 7 Wrens, and an album beside it is recognized as one of the artist 7Wrens
- **THEN** Axis looks among the albums of 7Wrens, and the folder waits for a person with their Tide Tables

#### Scenario: A new recording is no second copy
- **WHEN** Harbour Lights is recognized, and the folder "Harbour Lights Reimagined" beside it has the same songs, each 8 seconds longer
- **THEN** the folder waits for a person with Harbour Lights, the question says that the lengths differ, and nothing of it is on Duplicates

#### Scenario: Files that leave something open
- **WHEN** an album found among the artist's albums has a track that the folder has not, or no lengths, or three tracks where the tags say "of 12"
- **THEN** the question says so

#### Scenario: Several albums of the artist with a similar title
- **WHEN** the files fit one album found among the artist's albums, and fit or nearly fit another, which may have only a bootleg
- **THEN** the folder waits for a person with both

#### Scenario: An album that another search found
- **WHEN** a search by another spelling finds an album that has only a bootleg and that the files fit, and the artist has another album with a similar title and an official release that they fit too
- **THEN** the folder is recognized as the first, as it is when the artist is not known

#### Scenario: The artist is not known
- **WHEN** nothing beside the folder is recognized, or what is recognized there is by many artists, or the parent folder is named "Jazz", or a file's tags name another artist
- **THEN** Axis does not look among an artist's albums, and asks MusicBrainz nothing more

#### Scenario: Nothing similar among the artist's albums
- **WHEN** Axis has the known artist's list, and no title in it is similar to the folder's
- **THEN** MusicBrainz is asked nothing more, and the folder is not recognized, with a sentence that says that Axis found no album of the artist with a similar title

#### Scenario: Among the artist's albums, in the import folder
- **WHEN** a folder in the import folder fits an album found only among the known artist's albums
- **THEN** a person is asked, and nothing is filed

#### Scenario: The run ends between two tries
- **WHEN** a run's time is up after the first search and before the second
- **THEN** no further search is sent, the folder stays pending, and a later run makes the searches from the first; when it was the run's first folder and MusicBrainz answered it, it goes behind the others

#### Scenario: Folders not recognized before
- **WHEN** Axis starts with this version for the first time
- **THEN** each album folder for which no album was found is checked again once, and one that a person answered or searched for is left as it is

#### Scenario: An album with only a bootleg
- **WHEN** the one release of the album that the files' tags name is a bootleg whose tracks the files are
- **THEN** the folder is compared with that release, and is recognized

#### Scenario: A bootleg beside an official album
- **WHEN** MusicBrainz has an official album and a bootleg album of the same title and artist, and the files fit both
- **THEN** the folder is recognized as the official album, without a question

#### Scenario: An album with only a bootleg in the import folder
- **WHEN** the files of a folder in the import folder fit an album that has no official release of audio only
- **THEN** a person is asked, with a sentence that says so, and nothing is filed; after a yes, the import waits until the person chooses the release

#### Scenario: Another kind of release
- **WHEN** a folder of two songs is tagged "Harbour Lights EP", and MusicBrainz has only the album "Harbour Lights", which has both songs
- **THEN** the folder waits for a person with that album, in the library and in the import folder, and is not recognized for sure

#### Scenario: The folder names the album and another spelling of the tags finds others
- **WHEN** the files are tagged "Iron Wren CD" and are in "Iron Wren/1994 - Iron Wren Returns", and MusicBrainz has three albums "Iron Wren" with other tracks and "Iron Wren Returns", which the files fit
- **THEN** the folder is recognized as Iron Wren Returns, after two searches

#### Scenario: An artist written as an abbreviation
- **WHEN** the search in any order is made for an artist "Q.U.I.L."
- **THEN** the abbreviation is sent as one phrase, and never as single letters

#### Scenario: Folder names read as they are
- **WHEN** an untagged folder of Iron Wren is named "1986 - Iron Wren-Tide", "2010 - Iron Wren - Pale Motor" or "Turbine (Single)"
- **THEN** its title is read as "Iron Wren-Tide", "Iron Wren - Pale Motor" or "Turbine (Single)"

### Requirement: An album recognition is unsure of waits for a person
A folder SHALL wait for a person, with one question on Music on disk, when two groups fit alike, when its tags name one album and its tracks fit another, when its release id names a release its files do not fit and no other edition of that album fits them every one, when its files fit an album that nothing beyond the tracks names, or when one or two of its tracks fit by length and not by title (or the other way), or more of its lengths are off than recognition takes. The answers SHALL be each candidate ("It is Copperfen Nights") and "None of these", or, when one album is asked about, "Yes, it is this album" and "No, it is another album"; an answer SHALL be acted on by the recognition job, never by the page. "It is ..." SHALL link only the files that are tracks of that album, and SHALL name the others, which stay unlinked. A folder that fits nothing SHALL be listed as not recognized with "Search for the album", which queues a search that a person asked for. Recognition SHALL never link a folder that a person said is none of its candidates, nor change a link a person made; a scan that misses a folder SHALL NOT delete a person's answer.

#### Scenario: Two groups
- **WHEN** a folder's tags name "Copperfen Nights" by Bo Sample, and two artists named Bo Sample each have an album of that title whose tracks fit
- **THEN** the folder waits with both albums as answers, and nothing is added until a person answers

#### Scenario: An answer
- **WHEN** a person answers a folder that waits with "It is Copperfen Nights"
- **THEN** the recognition job adds the album with its switch off and the folder's files as its songs, and the folder no longer waits

#### Scenario: An answer that fits in part
- **WHEN** a person answers "It is Copperfen Nights" for a folder of 11 of its songs and one other song
- **THEN** the 11 are the album's songs, the other is named in the folder's row and stays unlinked, and the album has 11 songs

#### Scenario: None of these
- **WHEN** a person answers "None of these", or "No, it is another album"
- **THEN** the folder is listed as not recognized, and later runs leave it so

#### Scenario: A folder a scan missed
- **WHEN** a folder a person answered is not found by a scan, and is found by a later one
- **THEN** the folder is left out of the lists meanwhile, and has the person's answer again

### Requirement: A person answers many folders at once, and one without leaving the list
On Music on disk an administrator SHALL be able to tick folders for which one album is proposed, all of the page or all of the list at once, and to confirm them together, with and without scripting. A confirmation page SHALL first show each folder with its album and how many of its files are songs of it, and SHALL say that nothing on disk changes and that a new album is added with its switch off. Folders of which Axis is not sure (some files do not fit the album, their tags name another album or edition, or they were not compared) SHALL be listed apart with the reason and SHALL NOT be ticked by default. Each confirmed folder SHALL be answered by the same rules as "Yes, it is this album" on its card. A folder that no longer waits with the album that the person saw SHALL be left out and named, never answered. One confirmation SHALL take a bounded number of folders, and SHALL say how many are left. "No" SHALL NOT be offered for many folders at once. An answer, or a search, for one folder SHALL keep the person in the list at that folder.

#### Scenario: Confirm many
- **WHEN** a person ticks every folder of the page, two of which hold files that do not fit, and selects "Confirm the ticked albums"
- **THEN** the page lists the two apart, unticked, each with its reason, and "Confirm" answers only the folders still ticked

#### Scenario: A folder changed meanwhile
- **WHEN** a ticked folder was answered in another window, or Axis proposes another album for it, before the person confirms
- **THEN** that folder is not answered, the others are, and the list names it with the reason and a link

#### Scenario: One answer in place
- **WHEN** a person answers one folder on page 2 of the list
- **THEN** only that folder's card changes and says the answer; without scripting, page 2 opens at that card

#### Scenario: A search in the card
- **WHEN** a person searches for a folder's album in its card while MusicBrainz is busy
- **THEN** the card says so and Axis asks again by itself, and "Use this album" on a result answers the folder with that album

### Requirement: Recognition is paced and keeps its place
Recognition SHALL be a job that asks MusicBrainz in its background lane, so that a person's searches go first, and that takes a bounded number of folders a run: the folders a person answered or searched for first, then those whose files carry a release id, then the others in the order of their paths. What it has done SHALL be stored for each folder, so that after a restart it goes on with the folders left. A run SHALL keep its time limit, SHALL start no look-up and send no request in its last 5 seconds, SHALL never cut a request that is under way, and SHALL give way after the folder it is at when another job waits on the metadata queue. A folder whose file cannot be opened, or that MusicBrainz does not answer for, SHALL be recorded with why, shown on Music on disk, and tried again after a wait that grows each time, after every folder never tried, the one whose wait ended first before the others, and SHALL NOT stop them; MusicBrainz being busy with everyone's requests, which is asked again at the pace until the run's last 5 seconds, MusicBrainz asking Axis to slow down, and a look-up refused before any request was sent (MusicBrainz held back after its failures, a wait it asked for), SHALL NOT count as a try, SHALL NOT leave a problem or a wait on the folder, and SHALL leave it first for the next run; after 5 tries in a row a folder of files that cannot all be opened SHALL be matched with the others, and one MusicBrainz does not answer for while it answers others SHALL be not recognized with that reason. No folder SHALL be marked not recognized while MusicBrainz answers no folder. No page SHALL ask MusicBrainz for recognition. Music on disk SHALL show how many folders were looked at of how many, how many wait for a person and how many were not recognized.

#### Scenario: Release ids first
- **WHEN** a library folder holds 50 folders without ids and 5 whose files carry release ids
- **THEN** the 5 are looked at first

#### Scenario: Restart
- **WHEN** Axis stops after recognizing 3 of 6 folders, and starts again
- **THEN** the next run takes only the other 3

#### Scenario: MusicBrainz away
- **WHEN** MusicBrainz does not answer two folders in a row during a run
- **THEN** the two wait, counted, the run stops, no folder is asked about while MusicBrainz is held back past the run's time, none is charged for that, no folder is marked not recognized for it, and one answer after the hold ends it

#### Scenario: No connection to MusicBrainz
- **WHEN** no connection to MusicBrainz is open within the limit for opening one, or MusicBrainz refuses it or drops it as it opens
- **THEN** the run ends, the folder is left as it was, with no try, problem or wait, and the job says that no connection to MusicBrainz could be opened

#### Scenario: Busy during recognition
- **WHEN** MusicBrainz, busy with everyone's requests, turns away five of eight requests of a run, some of them two or three times in a row
- **THEN** each is sent again 1.25 seconds later, every folder the run's time allows is recognized, none is marked, and the job says how many requests were answered and how many turned away as busy

#### Scenario: Asked to slow down during recognition
- **WHEN** MusicBrainz answers a folder's look-up 503 with `Retry-After` for a limit of this address's, and again after the wait
- **THEN** the run waits a little longer, asks again for the same folder and goes on with the others, and nothing is stored against the folder

#### Scenario: Turned away to the run's end
- **WHEN** MusicBrainz answers 503 to every look-up until the run's time is up
- **THEN** the folder is left as it was, with no try, problem or wait, the next run starts with it, and the job says that MusicBrainz is busy when it was

#### Scenario: The run's end during a request
- **WHEN** a look-up is answered after the run's time is up
- **THEN** its answer is used, nothing is stored as a failure, and no other look-up starts

#### Scenario: Folders that failed
- **WHEN** two folders failed before, the one whose wait ended an hour ago named before the one whose wait ended two hours ago, and a third was never tried
- **THEN** the third is looked at first, then the one whose wait ended two hours ago

#### Scenario: One folder that fails
- **WHEN** MusicBrainz answers for every folder but one
- **THEN** that folder waits longer each time, says why on Music on disk, does not hold up the others, and after 5 tries is not recognized with that reason

#### Scenario: A file that cannot be opened
- **WHEN** one file of a folder cannot be opened
- **THEN** the other folders are recognized, the folder waits with the file's name and why, and after 5 tries it is matched with its other files

### Requirement: Missing songs lists the albums that lack a few songs
Missing songs SHALL list the albums that have some of their songs and lack at most 3, by default, with a filter of 1, 2, 3, 5 or any number, each row with its state and its switch. "Get the missing songs" for the albums an administrator ticked SHALL go to a confirmation that says how many songs of how many albums Axis looks for and that nothing that is there now changes, and, for each album, where its songs go and which it skips, naming the person's folders; it SHALL then turn their switches on, and SHALL change no file. When an album's folders are not the ones the confirmation named any more, the confirmation SHALL be shown again and nothing SHALL change. Confirmed for an album whose folder holds the person's songs, it SHALL stand for the person's yes to filing the songs the album lacks beside them while those are its folders.

#### Scenario: The list
- **WHEN** one album lacks 2 of its 12 songs and another lacks 6
- **THEN** Missing songs lists the first by default, and both with the filter "any"

#### Scenario: Get the missing songs
- **WHEN** an administrator ticks 3 albums that lack 7 songs between them and presses "Get the missing songs"
- **THEN** the confirmation says "Axis looks for the 7 missing songs of these 3 albums. Nothing that is there now changes.", and after it the three albums' switches are on

#### Scenario: Beside the person's songs
- **WHEN** an album's folder "Bo Sample/Copperfen Nights" holds 10 of its songs, which recognition linked, and an administrator confirms Get the missing songs for it
- **THEN** the confirmation says that the 2 songs it lacks go into that folder, beside the person's songs, and the album's next download files them there without asking

### Requirement: Two copies of one album are listed under Duplicates
Duplicates SHALL list each album of which the library holds two copies: the folder its songs are linked in and each folder recognized for sure as a second copy of its release group, with each copy's folder, format, number of songs and size. Axis SHALL NOT say which copy is better, SHALL NOT choose one, and SHALL NOT delete a copy by itself. "Delete this copy" SHALL go to a confirmation page that names the folder, the number and the names of its audio files, the files of the album's own copy that Axis did not match to a track, that they go into the recycle folder of their disk and for how long, and that the other copy stays; only after a person confirms SHALL the files be moved there, through the recycle folder as the other deletions of library files are. It SHALL be refused, with nothing moved, while an import or a grab of the album is open, when anything the page states changed since it was shown, the time the recycle folder keeps a file and the place, inode, size and modification time that the library records of each file of each copy included, when a file that goes is no longer in the copy's folder or not where Axis recorded it, and when a song of a copy that stays is not confirmed on its disk: a regular file at its recorded place, readable, not empty, with the recorded inode, size and modification time. Whatever keeps Axis from confirming it, a disk that is not mounted included, SHALL refuse the deletion, and the reply SHALL name the copy and say to check the disk and scan the library. When only that copy holds a song of the album, the page SHALL say so. Unless each of its songs is in a copy that stays recognized for sure after the deletion, the page SHALL say that "Get this album" is switched off, and Axis SHALL switch it off, recorded in the album's history in the same step, before the first file moves, so that nothing downloads the songs again; a second copy is recognized again once the own copy went, so it is not sure then. One such action at a time SHALL work on an album. The switch SHALL be on again when nothing of the album moved, as the database says then; when it cannot be put back, the reply SHALL say so. When the deletion ends part-way, or the database fails after files moved, Axis SHALL record what moved and SHALL say how many files went and how many stay. "Keep both" SHALL take the album off the list until one of its copies changes.

#### Scenario: Two copies
- **WHEN** two folders are recognized as "Copperfen Nights"
- **THEN** Duplicates lists both, and no file of either is moved until a person confirms "Delete this copy" for one

#### Scenario: Delete this copy
- **WHEN** a person confirms "Delete this copy" for the second copy of "Copperfen Nights"
- **THEN** its 12 audio files are in the recycle folder of their disk, the album's own copy is as it was, and the album is no longer listed

#### Scenario: A song only the deleted copy holds
- **WHEN** "Get this album" is on for "Copperfen Nights", and a person confirms "Delete this copy" for its own copy, which alone holds "Last Ferry"
- **THEN** "Get this album" is off before the first file moves, and no search downloads "Last Ferry" again

#### Scenario: The recycle folder's time changed
- **WHEN** the page said that the files are kept for 5 days, and the time is set to 0 before the person confirms
- **THEN** nothing is moved, and the page is shown again, saying that the files are deleted for good

#### Scenario: The database fails after files moved
- **WHEN** the database connection is lost once 2 of the copy's 4 files have moved
- **THEN** both files' records are made again, the album's history says what went, and the reply says that 2 of the 4 files went and the other 2 stay

#### Scenario: The copy that stays is not there
- **WHEN** the folder of the other copy was renamed since the last scan
- **THEN** nothing is moved, and the reply names the files it did not find and says to scan the library first

#### Scenario: The disk of the copy that stays is not mounted
- **WHEN** a person confirms "Delete this copy" for the copy on Disk one while Disk two, which holds the other copy, is not mounted, or while the other copy's files are empty
- **THEN** nothing is moved, and the reply says that Axis could not confirm the copy that stays, and to check the disk and scan the library

#### Scenario: A song moved out of the folder after the page was shown
- **WHEN** the page is open, a person moves "Last Ferry" out of the copy's folder to keep it, a scan runs, and the person confirms
- **THEN** nothing is moved, and the page is shown again as it is now

#### Scenario: The other copy may not be recognized again
- **WHEN** a person confirms "Delete this copy" for the album's own copy, whose every song the second copy holds, and recognition then asks about the second copy
- **THEN** the page had said that Axis is not sure yet, "Get this album" is off, and no search downloads the album

#### Scenario: Two presses
- **WHEN** "Delete this copy" is confirmed twice at the same time
- **THEN** one of them moves the files, the other waits for it and moves nothing, and "Get this album" is off

#### Scenario: Keep both
- **WHEN** a person selects "Keep both" for "Copperfen Nights"
- **THEN** the album is no longer listed, no file is moved, and the album is listed again once a file of either copy changes

### Requirement: A Music import folder files the albums put into it
A Music library folder SHALL be able to be of the kind import, with the Music folder an album it adds is filed into, the format profile of such an album, whether it adds an album that Axis does not have (on by default) and "Clean up after filing" (off by default). A name put at its top SHALL be taken once it has settled as a Books import folder's is, and its songs SHALL be filed by an import of the shared pipeline, checked as a download is checked, into the album's folder by the naming choice; no other path SHALL file them. An album SHALL be filed only when recognition is sure of it; anything else SHALL wait on the import folder page with its reason and the answers that fit, with one notice for each name that waits. An album that has every song already SHALL NOT be filed, and its row SHALL say so; an album that has some SHALL get only the songs it lacks. Nothing SHALL be filed into a folder that holds the person's own files without their yes, as an album's import asks it. A song on its own, the songs of several album folders, an archive, a symbolic link, a name with a control character, folders deeper than the watch reads, a name that is no music and a file still being written SHALL each wait with its reason and file nothing. No tag SHALL be written into a song it files unless its switch "Tag what this folder brings in" (off by default) is on; then each song it files SHALL be written as a download's song is at its import. "Clean up after filing" SHALL move only the small files that go with an album, and only when no audio file is left in the name's folder, into the recycle folder, and remove the folders left empty.

#### Scenario: An album filed
- **WHEN** a person puts the folder "Bo Sample - Copperfen Nights (2019)" with its 12 songs into the import folder, and the album is in Axis with no songs
- **THEN** once it has settled, an import of the kind folder files the 12 songs into the album's folder at the naming choice's names, and the import folder holds none of them

#### Scenario: The album is complete already
- **WHEN** the album has its 12 songs and a person puts another copy of them into the import folder
- **THEN** nothing is filed, and the row says that Axis has every song of it

#### Scenario: Waits for an answer
- **WHEN** the songs fit two albums alike
- **THEN** nothing is filed, the row asks which album it is with a button for each, one notice links to it, and after the answer the songs are filed

#### Scenario: Missing songs only
- **WHEN** the album has 6 of its 12 songs and the folder put there holds all 12
- **THEN** the 6 it lacks are filed with no question, and the other 6 stay in the import folder

#### Scenario: Tags untouched
- **WHEN** an album is filed from the import folder, whose switch "Tag what this folder brings in" is off
- **THEN** each song filed is the file put there, byte for byte

#### Scenario: Tags written
- **WHEN** an album is filed from the import folder, whose switch "Tag what this folder brings in" is on
- **THEN** each FLAC song filed has the album's facts from MusicBrainz in its tags, and its audio is the bytes put there

#### Scenario: A hostile name
- **WHEN** a person puts an archive, a symbolic link, or a folder with a control character in its name into the import folder
- **THEN** it waits with its reason, nothing is unpacked, followed or filed, and the name is shown escaped

### Requirement: An artist is followed by a person's choice
An administrator SHALL be able to follow an artist from the artist's page, by choosing one of two modes, the album types to take (the studio albums and the EPs unless changed), and the format profile and Music folder of what the follow adds. An artist SHALL NOT be followed until a person chooses it, and a follow SHALL NOT be a monitored flag: it adds albums, each with its own switch on, and it has no other effect on the albums it added. Pressing Follow, and opening or posting any page of a follow, SHALL NOT make a request to MusicBrainz; the work that needs MusicBrainz SHALL be done by a background job.

#### Scenario: All albums, from the list the person reviews
- **WHEN** a person follows Bo Sample with "All albums, from a list I review", leaves the studio albums and the EPs ticked, and confirms
- **THEN** the albums left ticked are added as an artist's list adds them, the follow is kept with its date and the chosen types, and no album that was left unticked is added then, by a later read, or by any follow made later, whatever its date

#### Scenario: Only new albums
- **WHEN** a person follows Bo Sample with "Only new albums"
- **THEN** no album is added at once, and the follow's date is today

#### Scenario: A page viewed asks nothing
- **WHEN** a person opens the page of a follow, or follows an artist whose list is stored
- **THEN** no request is made to MusicBrainz

### Requirement: A follow adds the albums that come after it, of the types chosen
The job `music.refresh_follows` SHALL read the release groups of each followed artist from MusicBrainz again, and SHALL add each that is of a chosen type, that Axis does not manage, whose first release date is after the date of the follow, with the follow's format profile and folder and with its switch on. A release group whose first release date is not known to be after that date (no date, or a month or a year that includes it) SHALL NOT be added, and SHALL be weighed again at the next read. An album that is listed before its date SHALL be added as Not out yet. The default types SHALL be the studio albums and the EPs.

#### Scenario: A new album of a chosen type
- **WHEN** MusicBrainz lists a studio album of a followed artist whose first release is after the follow's date
- **THEN** the next read adds it with its switch on, with the follow's profile and folder, and History says that the follow added it

#### Scenario: An album of another type
- **WHEN** MusicBrainz lists a live album and a single of the artist after the follow's date, and the follow takes the studio albums and the EPs
- **THEN** neither is added

#### Scenario: An older album
- **WHEN** MusicBrainz lists an album of the artist whose first release is before the follow's date
- **THEN** the follow does not add it

### Requirement: An album a person said no to is never added by a follow
Removing an album from Axis, however it was added, and leaving an album unticked on the list a person reviews for a follow of all albums, SHALL record a refusal of that album for each artist credited on it, by each MusicBrainz id of the album that Axis knows. No follow SHALL add a refused album: not after Stop following, not a follow made again, and not a follow of another artist credited on it. A release group with the same title (as compared), type and year as an album refused for the artist, or as an album Axis manages of the artist, SHALL be taken as that album, so that one album under two ids is not added twice. A person SHALL still be able to add a refused album, by ticking it on the reviewed list or adding it from the artist's page.

#### Scenario: Removed, then listed again
- **WHEN** a person removes an album that a follow added, and the next read lists it again
- **THEN** the follow does not add it

#### Scenario: Followed again
- **WHEN** a person removes an album of an artist, stops following the artist, and follows it again, and the album's first release is after the new follow's day
- **THEN** the new follow does not add it, and its reviewed list shows it unticked with why

#### Scenario: One album under two ids
- **WHEN** MusicBrainz lists one album of a followed artist as two release groups with the same title, type and year
- **THEN** the follow adds it once, and once the person removes it neither group is added

### Requirement: The refresh of follows keeps to its share of MusicBrainz's requests
The job SHALL read each follow about once a day, spread across the day, the follow read least recently first, and SHALL ask MusicBrainz for at most the share of its requests in an hour that the setting `music.provider_share` says (half by default), counting what it asked in the last hour, so that a person's searches and the recognition go on. A restart SHALL NOT let it ask more: what it asked is kept in the database, and a follow that was not read waits for its turn. A read that the share cut short SHALL store nothing of that read and SHALL NOT count as a failure.

#### Scenario: The share is used up
- **WHEN** the follows left to read need more requests than the share of the hour allows
- **THEN** the job reads as many as the share allows, asks nothing beyond it, and reads the others at a later run

#### Scenario: A restart
- **WHEN** Axis restarts after the job used the share of the hour
- **THEN** the job does not ask MusicBrainz again before the hour has passed

### Requirement: A follow that cannot be read three times in a row is one notice
A read that fails for its artist (MusicBrainz answering 404 or another 4xx for it, an error or no answer to that artist's request, an answer that cannot be read) SHALL count against that follow, which goes to the back of the line, and the run SHALL go on to the next follow. A follow whose read failed three times in a row SHALL be one notice, naming the artist and linking to the artist's page; dismissed, it SHALL stay dismissed while the same failures go on. A failure that is MusicBrainz's for everything (MusicBrainz asking to be left alone, paused, off, or failing the reads of several follows in a row) SHALL stop the run and SHALL NOT count against a follow, and an album that a follow adds SHALL be in History and SHALL NOT be a notice.

#### Scenario: Three failures
- **WHEN** the reads of one followed artist fail three times in a row for that artist
- **THEN** one notice names the artist and links to its page, and a read that works ends it

#### Scenario: One artist's read fails
- **WHEN** MusicBrainz refuses the read of one followed artist, and answers the next
- **THEN** the failure counts against that follow alone, and the next follow is read

#### Scenario: A notice dismissed
- **WHEN** a person dismisses the notice of a follow, and its next read fails again
- **THEN** the notice stays dismissed

### Requirement: Stop following says what happens, and touches no file
The artist's page SHALL offer Stop following and, apart, Stop following and remove its albums without files, each leading to a confirmation that says what it does. Stop following SHALL keep every album the follow added. The second SHALL also remove the albums the follow added that have no file, and its confirmation SHALL list them by name and say how many there are. It SHALL remove only albums its confirmation listed, and of them only those that still have no file and no download under way, as a person removes an album; its answer SHALL say which listed albums were not removed, and why. Neither SHALL touch a file.

#### Scenario: Stop following
- **WHEN** a person confirms Stop following on an artist whose follow added four albums
- **THEN** the follow ends, the four albums stay, and no file is touched

#### Scenario: Stop following and remove
- **WHEN** a person confirms Stop following and remove its albums without files, and the follow added four albums, one of which has files
- **THEN** the confirmation listed the three albums without files, the follow ends, those three are removed, the album with files stays, and no file is touched

#### Scenario: The list changed
- **WHEN** after the confirmation was opened one album it listed gets a download and the follow adds another album, and the person confirms
- **THEN** the listed albums without files are removed, the one with a download and the one not listed stay, and the answer names the one with a download and says why it stayed

### Requirement: A profile keeps a lossless format as fetched or as MP3 V0
A format profile SHALL say, for each format it accepts, whether that format is kept as fetched or as MP3 V0, and SHALL offer MP3 V0 only for FLAC, FLAC 24-bit, ALAC and ALAC 24-bit. Every built-in profile SHALL keep every format as fetched, with the rule "Convert M4A to MP3" off, until a person changes it. An import SHALL convert a download's songs only to MP3 V0, only when the album's profile keeps their format as MP3 V0 or its rule "Convert M4A to MP3" applies, only while tags at import are on, and SHALL file them as they came, with the reason, when the profile names another target or tags at import are off. The format that the album's decision named for the album SHALL decide for every song of it, and a song that cannot be converted SHALL make the whole album be filed as it came: among them, a song whose tags Axis's own reader of its format refuses, for any reason, and a song whose length is outside the grace of its MusicBrainz track's, even when recognition linked it to that track. The reason SHALL name the song. No lossless copy SHALL be kept beside a converted album.

#### Scenario: FLAC kept as MP3 V0
- **WHEN** a download of the 12 FLAC files of "Copperfen Nights", 2 of whose lengths leave from 1 to 46 samples in the last frame of 1152, is taken for an album whose profile keeps FLAC as MP3 V0
- **THEN** 12 MP3 V0 files are filed, each recorded as converted from FLAC, the 2 decode to at most 46 samples more than their FLAC files and the other 10 to exactly as many, and no FLAC file is filed

#### Scenario: FLAC kept as fetched
- **WHEN** the same download is taken for an album whose profile keeps FLAC as fetched
- **THEN** the 12 FLAC files are filed as they came, and nothing is converted

#### Scenario: FLAC of 16 and 24 bits in one download
- **WHEN** a download of 10 FLAC files at 16 bits and 2 at 24 bits is taken for an album whose profile keeps FLAC 24-bit as MP3 V0 and FLAC as fetched
- **THEN** the album is named "FLAC 24-bit", and all 12 songs are converted to MP3 V0

#### Scenario: FLAC of 16 and 24 bits, the larger kept as fetched
- **WHEN** the same download is taken for an album whose profile keeps FLAC as MP3 V0 and FLAC 24-bit as fetched
- **THEN** all 12 FLAC files are filed as they came, and none is converted

#### Scenario: The built-in profiles after the upgrade
- **WHEN** Axis is upgraded to the release that converts at import
- **THEN** every built-in profile keeps every format as fetched, the rule "Convert M4A to MP3" is off in each, and the next import of every album files what it filed before

#### Scenario: A target that is not offered
- **WHEN** a profile's row keeps FLAC as "Opus 128", and a FLAC download for one of its albums is taken
- **THEN** the album is filed as it came, and its page says "Axis converts to MP3 V0 only"

#### Scenario: Tags at import off
- **WHEN** tags at import are off, and a FLAC download is taken for an album whose profile keeps FLAC as MP3 V0
- **THEN** nothing is converted, the album is filed as it came, and its page says "Axis converts only while it writes tags at import"

#### Scenario: A FLAC with an ID3v2 tag before its stream
- **WHEN** one FLAC file of a download for an album whose profile keeps FLAC as MP3 V0 starts with an ID3v2 tag before `fLaC`
- **THEN** nothing is converted, and the album is filed as it came with a reason that names the song

#### Scenario: A FLAC that Axis's reader refuses for another reason
- **WHEN** one FLAC file of such a download decodes cleanly, and its PADDING block holds a byte that is not zero, so that Axis's FLAC reader refuses it
- **THEN** nothing is converted, and the album is filed as it came with the reader's reason and the song's number

#### Scenario: A song longer than its track
- **WHEN** recognition linked a FLAC song of 4:57 to a track that MusicBrainz lists at 3:12, and the profile keeps FLAC as MP3 V0
- **THEN** no song of the album is converted, and the album is filed as FLAC with its tags written, with a reason that names the track

### Requirement: Convert M4A to MP3 is a rule of the profile, off unless a person turns it on
A format profile SHALL have the rule "Convert M4A to MP3", off in every built-in profile. With it on, an import SHALL convert to MP3 V0 every song of a download that is AAC-LC or ALAC in an M4A. Switching it on SHALL ask for a confirmation that states that converting AAC to MP3 converts one lossy format into another, that the losses of the two encoders add up and cannot be undone, and that the M4A is not kept. The rule SHALL NOT change what the search accepts. An M4A original SHALL NOT be kept. An M4A whose AAC is not AAC-LC SHALL be filed as it came, with the reason, and so SHALL every other song of its album.

#### Scenario: AAC in M4A
- **WHEN** the rule is on and a download of 9 AAC-LC songs in M4A is taken
- **THEN** 9 MP3 V0 files are filed, the album's page says "MP3 V0, converted from AAC" for each, and the M4A files go with the download

#### Scenario: Switching it on
- **WHEN** an administrator switches "Convert M4A to MP3" on for a profile
- **THEN** a confirmation states the cost of converting AAC to MP3 and that the M4A is not kept, and nothing changes until it is confirmed

#### Scenario: HE-AAC
- **WHEN** the rule is on and a download's songs are HE-AAC in M4A
- **THEN** the album is filed as it came, and its page says that Axis does not convert HE-AAC

#### Scenario: One HE-AAC song among AAC-LC songs
- **WHEN** the rule is on and a download holds 8 AAC-LC songs and 1 HE-AAC song in M4A
- **THEN** none of the 9 is converted, the 9 M4A files are filed as they came, and the album's page names the HE-AAC song as the reason

#### Scenario: The search is unchanged
- **WHEN** the rule is on in a profile that does not accept AAC, and a search finds a release whose name states AAC
- **THEN** the release is refused as before, with the rule named

### Requirement: A change of the profile during a conversion is honoured and said
An import SHALL record the profile settings that decided a conversion (the album's profile, the format named, its Kept as, and "Convert M4A to MP3"), and SHALL compare them, read under a lock that a save of the profile waits for, in the transaction that marks the unit as placing; the settings as they stand then SHALL decide the album. When they differ, it SHALL remove the unit's outputs and decide the album again under the new settings, and the album's page SHALL say so. A change saved after that transaction, while the placing goes on or waits, SHALL NOT stop the placing. The confirmation of a change of these settings SHALL say how many imports convert under the profile and have not begun placing.

#### Scenario: Kept as changed before placing
- **WHEN** a FLAC album converts under a profile that keeps FLAC as MP3 V0, and an administrator sets it back to As fetched before its placing begins
- **THEN** no MP3 is filed, the FLAC files are filed as they came, and the album's page says that the profile stopped keeping FLAC as MP3 V0 during the conversion

#### Scenario: Convert M4A to MP3 switched off before placing
- **WHEN** an AAC album converts, and an administrator switches "Convert M4A to MP3" off before its placing begins
- **THEN** no MP3 is filed, and the M4A files are filed as they came

#### Scenario: A change while the placing waits
- **WHEN** an album's placing has begun and waits for room on the library's disk, and an administrator then sets FLAC back to As fetched
- **THEN** the placing goes on when there is room, and the 12 MP3 files are filed

#### Scenario: A change after the first song is published
- **WHEN** an administrator changes the album's profile after 5 of its 12 MP3 files were published
- **THEN** the other 7 are published as MP3 files

#### Scenario: The confirmation's count
- **WHEN** two imports convert under a profile and have not begun placing, a third is placing its songs, and an administrator changes the profile's Kept as for FLAC
- **THEN** the confirmation says "2 imports are converting under this profile", and that an import already placing its songs finishes under the old settings

### Requirement: An album is converted whole before it is filed, or filed as it came
An import that converts SHALL convert every song it files for one album as one unit, on this server's own worker or on a conversion worker, SHALL file the converted songs only after every song of the unit passed every check of its result, and SHALL file the album's songs as they came, with a plain reason on the album's page, when any song fails, when no worker can convert, when the unit waited 30 minutes with no able worker connected, when an attempt passed its deadline, or when its wait for room ran out. No import SHALL file some songs of an album converted and others as they came. A file that failed a check SHALL NOT be filed in place of its source.

#### Scenario: The last song fails
- **WHEN** 11 of the 12 songs of a download pass their checks and the 12th does not decode to its length
- **THEN** none of the 12 MP3 files is filed, the 12 FLAC files are filed as they came, and the album's page says "Filed as FLAC: converting to MP3 V0 failed: song 12 did not decode to its length"

#### Scenario: A worker lost between songs
- **WHEN** the worker converting a unit of 12 songs is lost after it wrote 5 outputs
- **THEN** the 5 outputs are removed, the next attempt converts the 12 again under new names, and the album is filed only once all 12 pass

#### Scenario: Three attempts
- **WHEN** the third attempt at a unit fails
- **THEN** the album is filed as it came, with the last attempt's reason on its page

#### Scenario: Only the songs the album lacks
- **WHEN** an album has 9 of its 12 songs and a FLAC download of the whole album fits
- **THEN** only the 3 missing songs are converted and filed

#### Scenario: The download of a converted album
- **WHEN** a FLAC album from a Usenet client is converted and imported with the default settings
- **THEN** its 12 MP3 files are in the library, and the download's folder with its FLAC files is removed

#### Scenario: An album filed in part as it came
- **WHEN** 11 of an album's 12 FLAC files were filed as they came, its profile is then changed to keep FLAC as MP3 V0, and a person retries the import
- **THEN** the twelfth is filed as FLAC, and nothing is converted

### Requirement: Only downloads being imported are converted
Converting at import SHALL apply only to the songs an import files from a grab's download. It SHALL NOT convert or change a file already in a library, a file of the import folder, an album that recognition added, or a person's replacing of an album's files, whatever its profile says.

#### Scenario: A profile changed over a library
- **WHEN** an album In library has 12 FLAC files and its profile is changed to keep FLAC as MP3 V0
- **THEN** none of its files is converted, moved or written

#### Scenario: The import folder
- **WHEN** a person puts a FLAC album into the import folder of a profile that keeps FLAC as MP3 V0
- **THEN** its files are filed as they came

### Requirement: A converted song keeps its promised tags, its front cover and its gaps
A converted song SHALL be an MP3 with an ID3v2.3 tag and no ID3v1 tag, and SHALL hold a LAME frame with the encoder's delay and padding. The encode SHALL carry the source's tags less a fixed drop list, and SHALL write no field that Axis owns; at placing, Axis's own tag writer SHALL write Axis's fields into it and prove them, as for every MP3 that Axis files from a download, and a song whose proof fails SHALL be filed as the checked MP3 without Axis's fields, with the reason. It SHALL be filed only when its genre, composer, copyright and language, read by Axis's own readers from the MP3 and from the source, are each the source's value, or absent when the source lacks them or has them empty. A FLAC's field SHALL be compared as its non-empty values joined with ";" in order; an M4A's genre, composer and copyright, and its language from the freeform atom LANGUAGE, SHALL be accepted as the first value or as all the values joined with ";" in order, the two forms that ffmpeg 7.1.6 and 9.0.3 write. An MP3 frame whose value is empty SHALL count as absent. The MP3's carried values SHALL be decoded by a reader that allows the one terminator ffmpeg writes after a value and refuses a second or a NUL inside a value; and it decodes to the source's number of samples of music, or to at most 46 more where ffmpeg's MP3 muxer writes a short padding. It SHALL carry at most one picture: a FLAC's first picture of the type front cover, or its only picture when that is of the type "Other", and an M4A's only picture, each only when Axis's reader and ffprobe count the same pictures; the picture SHALL be of the type front cover and have the SHA-256 of the source's. A picture of another type SHALL never be carried. When no picture is carried, the album's page SHALL say why. Comments, lyrics (under LYRICS, UNSYNCEDLYRICS or an M4A's lyrics atom), the compilation flag, the sort names, BPM, ISRC, the performer and ReplayGain SHALL NOT be carried, and the guide SHALL say so.

#### Scenario: Tags carried from FLAC
- **WHEN** a FLAC song with the comments TITLE, ARTIST, ALBUM, GENRE "80s" and GENRE "Synthpop", COMPOSER, MUSICBRAINZ_ALBUMID of another release, BARCODE, COMMENT and REPLAYGAIN_TRACK_GAIN, and a PNG front cover, is converted and placed
- **THEN** the MP3 has Axis's title, artist, album and MusicBrainz ids written by Axis's writer, TCON "80s;Synthpop", the composer, no TXXX of the other release's id or barcode, no comment, no ReplayGain, and an APIC picture of the type front cover with the PNG's SHA-256

#### Scenario: Tags compared with a fixed expectation
- **WHEN** the test's FLAC and M4A songs of fixed made-up tags and pictures are converted and placed
- **THEN** each final MP3's frames are those of the expected list written by hand, frame for frame

#### Scenario: A numbered genre carried byte for byte
- **WHEN** a FLAC song's GENRE is "(17)" and another's is "2 Tone"
- **THEN** Axis's reader reads TCON "(17)" and "2 Tone" from their MP3 files, and the check of the tags passes

#### Scenario: Lyrics under UNSYNCEDLYRICS
- **WHEN** a FLAC song has UNSYNCEDLYRICS of 1377 bytes
- **THEN** its MP3 has no TXXX "UNSYNCEDLYRICS" and no lyrics frame

#### Scenario: The language of an M4A
- **WHEN** an M4A song has the freeform atom `----:com.apple.iTunes:LANGUAGE` with "jpn"
- **THEN** its MP3 has TLAN "jpn", and the check of the tags passes

#### Scenario: An M4A genre of two values
- **WHEN** an M4A song's `(c)gen` holds "80s" and "Synthpop", and the worker's ffmpeg writes TCON "80s" (7.1.6) or TCON "80s;Synthpop" (9.0.3)
- **THEN** the check of the tags passes in either case, and fails for a TCON of "Synthpop"

#### Scenario: An empty M4A genre
- **WHEN** an M4A song's `(c)gen` is empty, and its MP3 has a TCON that holds only its terminator
- **THEN** the genre counts as absent on both sides, and the check of the tags passes

#### Scenario: A genre lost
- **WHEN** a converted song's MP3 has no TCON, or a TCON other than its FLAC's GENRE
- **THEN** the check of the tags fails, and the album is filed as it came

#### Scenario: A back cover only
- **WHEN** a FLAC song's only picture is of the type back cover
- **THEN** the MP3 has no picture, and the album's page says that no cover was embedded because the download's FLAC has only a back cover

#### Scenario: A back cover, then a front cover
- **WHEN** a FLAC song holds a back cover and then a front cover
- **THEN** the MP3 has one picture, the front cover's, of the type front cover

#### Scenario: A picture that ffprobe cannot see
- **WHEN** a FLAC song's only picture has the type front cover and the MIME type `image/pjpeg`, so that ffprobe shows no picture
- **THEN** the MP3 has no picture, and the album's page says why

#### Scenario: Two pictures in an M4A
- **WHEN** an M4A song's `covr` holds two pictures
- **THEN** the MP3 has no picture, and the album's page says why

#### Scenario: The writer's proof fails
- **WHEN** Axis's writer cannot prove one converted song's tags
- **THEN** that song is filed as its checked MP3 without Axis's fields, the album's page says "Filed without tags:" with the song and the reason, and no song of the album is filed as it came

#### Scenario: Gapless from AAC
- **WHEN** an AAC song's edit list and its `iTunSMPB` both say 1024 samples of priming and 145530 samples of music, with the `iTunSMPB` before the cover in one file and after it in another
- **THEN** each MP3 decodes to 145530 samples with ffmpeg 7.1.6 and with 9.0.3, its first packet skips the encoder's delay, and its last packet discards the padding

#### Scenario: Two records that disagree
- **WHEN** an AAC song's edit list and its `iTunSMPB` give different samples of music
- **THEN** the album is filed as it came, and its page says that the song's two records of where its music starts and ends disagree

#### Scenario: No record
- **WHEN** an AAC song in M4A has neither an edit list nor `iTunSMPB`
- **THEN** the album is filed as it came, and its page says that converting it would add silence between songs

### Requirement: Converting at import has one notice, for a cause outside an album
When no worker can convert downloads to MP3, Axis SHALL make one notice for administrators that names the cause and links to the Workers page, and SHALL end it when a worker can. An album filed as it came after a conversion failed SHALL NOT be a notice; its page and history SHALL say why.

#### Scenario: No worker for three albums
- **WHEN** this server's own worker is off, no worker of a person claims the kind, and three albums are filed as they came for that reason
- **THEN** there is one notice, "No worker can convert downloads to MP3", linking to the Workers page, and none for each album

#### Scenario: A worker again
- **WHEN** this server's own worker is switched on again and registers
- **THEN** the notice ends

### Requirement: Fix tags is off until an administrator switches it on
Axis SHALL NOT write the tags of a file in a Music library folder that it did not make unless the setting "Fix tags" (`music.fix_tags`), which is off by default, is on, and a person confirmed a plan that names the file. Fix tags SHALL NOT permit a rename, which has a setting of its own. Switching it on SHALL be a confirmation page that states what it permits, and nothing else SHALL switch it on: not Axis's Settings page, and not the environment. Where the setting cannot be read, Fix tags SHALL be off. While it is off, an album's Tags card SHALL show where its files' tags differ from MusicBrainz, from a comparison that opens no file for writing, and no page SHALL offer a button that writes. A comparison SHALL open each file read only, with `O_NOATIME` where the system allows it. The recoveries of a write or of an album's renames, the retry of a file left at a rename's temporary name, and the release of Fix tags' originals SHALL run whatever the setting says, since they only finish or put back what Axis began, and the setting's pages SHALL say so; an album that a recovery finds in hand while the setting is off SHALL be put back.

#### Scenario: Off by default
- **WHEN** an administrator opens the Tags card of "Copperfen Nights", whose files' tags differ from MusicBrainz, on an installation where Fix tags was never switched on
- **THEN** the card shows the differences of its last comparison, says that Fix tags is off with a link to Music settings, and offers no button that writes

#### Scenario: Comparing writes nothing
- **WHEN** an administrator compares the tags of every album of a Music folder whose files Axis owns
- **THEN** no file of the folder is opened for writing, and each file's bytes, size, inode, modification time, change time and access time are as they were

#### Scenario: Comparing a file of another owner
- **WHEN** a song belongs to another user, so that the system refuses `O_NOATIME`, and its album is compared
- **THEN** the file is read without it, its bytes, size, inode, modification time and change time are as they were, and only its access time may have changed

#### Scenario: Switching it on
- **WHEN** an administrator switches Fix tags on
- **THEN** a confirmation page says that Axis may then write tags only through a plan that a person confirmed, that Fix tags renames nothing, and that each original is kept in the recycle folder of its disk for at least a day, and nothing is written by the switch itself

#### Scenario: No way past the confirmation
- **WHEN** an administrator opens Axis's Settings page, or a value for `music.fix_tags` is posted to it
- **THEN** the page does not show Fix tags, and Fix tags stays as it was

#### Scenario: Repairs while it is off
- **WHEN** Fix tags is switched off while a file of a rename is at its temporary name, and Axis restarts in the middle of a write
- **THEN** Axis still moves the file to one of its names at its next try, finishes or puts back the write as its crash table says, puts the album back, and begins no other write

### Requirement: Fix tags writes only the songs of albums Axis is sure of
Fix tags SHALL write a file only when it is an MP3 or FLAC song of an album whose songs are all tracks of one release, matched to a track of it, whose album came by Axis's import or whose folder recognition is sure of, by its evidence or by a person's answer; the file has one link and its owner's write bit; Axis can give a new file its owner, group and mode, and can hold a read lease on the file, by owning it or by `CAP_LEASE` in the host's user namespace; the file has no IMA or EVM attribute; its disk is online and writable, and its filesystem is ext2, ext3, ext4, XFS, Btrfs or tmpfs; and no import of its album is running. An import of an album that a run is writing or renaming SHALL wait until the run is done with the album. It SHALL leave as they are, saying why: the songs of a folder that waits for a person's answer or was not recognized, songs on their own and mixes, the songs of a folder that names two albums, a file not matched to a track, an Ogg, Opus or M4A file, a file with another hard link, a file on any other filesystem, and a file that the tag writer cannot account for byte for byte. A second name that is the recorded recycle name of a Fix tags write in progress SHALL NOT count as another hard link. A file on which Axis cannot take a lease SHALL be left as it is with that reason and counted before the run, from a lease that the comparison takes and gives back at once on each file that Axis does not own. The states and kinds of recognition's folders SHALL keep their meaning, and a state that this design does not name SHALL be outside the scope.

#### Scenario: A folder that waits for an answer
- **WHEN** the folder "Bo Sample/Saltmere Demos" waits for a person's answer, and a plan of Bo Sample's albums is made
- **THEN** its files are not in the plan, and the plan counts them as a folder that recognition is not sure of

#### Scenario: Songs on their own
- **WHEN** a Music folder has songs at its top and a folder "Mixes" of songs on their own
- **THEN** no plan includes them

#### Scenario: A file with another hard link
- **WHEN** a song of "Copperfen Nights" has a second hard link in a download client's folder
- **THEN** it is left as it is, with "It has another hard link", and its album is left out of runs

#### Scenario: Axis's own recycle name
- **WHEN** Axis stopped after giving a song's original its recycle name, so that the song has two names, and a plan of the album is made
- **THEN** the song is not counted as one with another hard link, and its write is first taken up by the recovery

#### Scenario: A read-only file
- **WHEN** a song of "Copperfen Nights" lacks its owner's write bit
- **THEN** it is left as it is, with "It is read-only"

#### Scenario: A file of another owner
- **WHEN** a song belongs to another user than Axis's, and Axis has neither `CAP_CHOWN` nor `CAP_LEASE`
- **THEN** it is left as it is, with "Axis could not give a new file its owner"

#### Scenario: A lease refused in a container
- **WHEN** Axis runs in a rootless container with `cap_add: LEASE`, and a song of an album belongs to another user
- **THEN** the comparison's lease on it is refused, and the file is left as it is with "Axis cannot hold a lease on it", counted under that reason before the run

#### Scenario: A state recognition adds
- **WHEN** recognition gains a state of its folders that Fix tags' design does not name
- **THEN** no folder in that state is in a plan, and the test of the scope's states fails until the design names it

#### Scenario: A disk of another filesystem
- **WHEN** an album's folder is on a mergerfs pool, or on an NFS or SMB share
- **THEN** its files are left as they are, with "Axis cannot keep other programs from writing into it during a write on this disk"

#### Scenario: An integrity record
- **WHEN** a song has a `security.ima` attribute
- **THEN** it is left as it is, with "It has an integrity record (IMA or EVM) that a new file cannot keep"

#### Scenario: An import of the album is running
- **WHEN** an import of a song of "Copperfen Nights" is running when the album's turn in a run comes
- **THEN** the album is not begun, and is tried again after the import ends

#### Scenario: An import waits for a run
- **WHEN** a Fix tags run is writing "Copperfen Nights", and an import of a song of it begins
- **THEN** the import waits, with the reason that Fix tags is writing the album, and goes on once the album is written or put back

#### Scenario: An Ogg file
- **WHEN** an album recognized for sure holds Ogg Vorbis, Opus or M4A files
- **THEN** they are left as they are, with their format as the reason

### Requirement: Fix tags writes a release's facts only where the release is certain
An album's release SHALL be certain only when a person chose it, when every file of the album that has a MusicBrainz release id names it, more than one file (or the album's only file) does, every file was read and recognition took the release on that id, or when recognition recorded that it is the only release of the album's group that the files fit strictly and no file names another. A recorded only fit SHALL NOT be certain when only the year, or a length off by no more than 10 seconds, tells it from another release, when its folder has fewer than three songs, or when it is not the only fit among the album's releases as they are stored when the plan is made. A release id that Fix tags or an import of Axis's wrote SHALL NOT count as named by the files, nor SHALL an only fit be certain for files whose tags an import of Axis's wrote, and recognition's record SHALL count only while the folder is recognized for sure and has a matched release. A file SHALL fit a track strictly only when both lengths are known and differ by at most the grace with which recognition weighs a folder of no stated source (3 seconds), never by a grace stretched for agreeing titles or numbers, and when its title fits; Fix tags and recognition's record of the only fit SHALL decide this from the stored lengths by that test alone, never by recognition's verdict that a file fits. Where the release is not certain, Fix tags SHALL keep, in every file, the release's MusicBrainz ids and facts, its date and the totals of tracks and discs, and SHALL write each other field it owns only where its value is the same in every release that the files may be, and say so at the plan's head; the release the songs are matched to SHALL always be one of those releases, and when it is the only one, or when a file names a release that Axis does not have or an id that cannot be read, only the release group id and the original date SHALL be written. Whatever the release's certainty, Fix tags SHALL NOT add, change or remove the recording id, the release track id, the track's title, its artist or the artist ids in a file whose length is not known, whose track's length is not known, or whose length differs from its track's by more than those 3 seconds, unless a person unticks Keep for them on the album's own plan, and the plan SHALL say why, with both lengths. A title that differs from the track's SHALL NOT keep them by itself, since a wrong title is what Fix tags corrects; but a file whose title or recording id is that of another track of the same release, and not that of its own track, SHALL be left as it is, with that as the reason. The length of a file SHALL be that of the file as the last scan indexed it, and an album with a file that is not the one indexed SHALL be left until a scan has seen it. Recognition SHALL record how it chose each folder's release (`release_how`), what tells an only fit from the album's other releases, the releases that nothing contradicts, and whether those are all that the files may be; where they are not, Fix tags SHALL take the releases as not known. Only a contradiction SHALL leave a release out: one that MusicBrainz lists without a date, a length or its tracks SHALL count as one that the files may be; a folder that has no such record yet SHALL be weighed again from stored data, without its link or its release changing, and MusicBrainz SHALL be asked for this only for the releases of an album that were never fetched, when recognition has no folder to read or match. A busy MusicBrainz SHALL NOT count as one that does not answer for this, and only MusicBrainz's answer that it no longer has the album SHALL settle a record without its releases. Recognition SHALL NOT record a release as the only fit when it does not have the whole list of the album's releases, or a file of the folder was not read. A fact of the release that a file has and the release lacks SHALL be removed only when the file's own release id names another release. When a person chooses a release, the album's songs whose files are present SHALL be matched to that release's tracks again, from what Axis last read of the files; a song that is no track of it SHALL keep the track it had, unless another song takes that one, and the album's page SHALL name it. What a song's own file names, its recording id, or else its title and its length together, SHALL go before its earlier match. Leaving a remaster's note or a featuring credit out of a title SHALL only find the tracks that a song may be: where that is one track, the song SHALL be put on it when the titles are otherwise the same and the lengths fit; where it is several, the exact title SHALL decide, and of several with the exact title the file's own disc and number, and otherwise the song SHALL be on no track. The signs that tell titles apart, as "#" and "?", SHALL count in the exact title. A song SHALL NOT be put on the track that its title names when the file's own disc and number, or without a number its earlier match, name another track whose title is all of the file's and more; nor, when its title is only the file's name, when they name any other track; it SHALL be on no track then, and be named with both tracks. A length SHALL NOT decide between two tracks. A credit in no brackets SHALL be left out only where both titles credit the same or each name in it is inside the name of one of the track's artists, and one with a "/" never. An earlier match SHALL NOT go against the file's own title, disc, number or length: it SHALL decide between tracks of the exact title only for a file without a number, and alone SHALL put a song on a track only when the title in its tags is the track's and its length is not known, or they have no title. Songs that nothing tells apart SHALL be on no track; a song whose title says another song than its earlier match SHALL be on no track and be named with both titles; and a song that its file's recording id puts on a track against the title in its tags SHALL be named with both titles. A file SHALL be recorded as a copy of an album's song that is on no track only when both name one recording, or neither names any and their exact titles, their artists and their lengths, within a second, are the same; a second copy's record SHALL follow its song to another recording only when the copy's own file is that track's by the same rule, and a second copy's file that is another track of the chosen release by that rule SHALL NOT stay recorded as a copy of the album's song, also when the choice does not move that song; and a file of a folder recognized after the choice that is a track of the chosen release which the album lacks SHALL NOT be recorded as a copy of another track. A choice by which none of the album's songs would be on the release SHALL be refused with the reason, except of the release that counts without a choice; one by which it would have songs for fewer tracks than before SHALL say so and be made only on a person's yes; and one by which an album with songs would lack more than before SHALL turn Get this album off and say so. When a person drops the choice, the songs SHALL be matched to the release they are counted against then. Nothing but a person's choice SHALL match an album's songs to its chosen release, and a choice SHALL NOT change what recognition recorded of a folder, open a file or ask MusicBrainz anything.

#### Scenario: A release chosen for an album in the library
- **WHEN** the 12 songs of "Copperfen Nights" are matched to its standard edition, and a person chooses its deluxe edition, which has the same 12 songs and 3 more
- **THEN** the 12 songs are matched to the deluxe edition's tracks, the folder stays recognized as it was, and a comparison takes the deluxe edition as certain

#### Scenario: A song that is no track of the chosen release
- **WHEN** a person chooses the standard edition of 12 tracks for an album that also has the deluxe edition's "Almanac"
- **THEN** "Almanac" keeps its track of the deluxe edition, also when the standard edition has a track of about its length that no file of the album is, and the album's page names its file as one on no track of the chosen release

#### Scenario: Another version of a song of the chosen release
- **WHEN** a person chooses the standard edition for an album that has "Harbour Clerk (Live)" and not "Harbour Clerk", with the number and the length of the standard edition's "Harbour Clerk"
- **THEN** the live take is on no track of the standard edition, and the album's page and its history name its file, also when it is titled "Harbour Clerk feat. Ada Sample (Live)"

#### Scenario: A remastered edition
- **WHEN** a person chooses a release whose 12 tracks are titled as the album's songs with "(2011 Remaster)" and are 4 seconds longer, under the same numbers
- **THEN** the 12 songs are matched to its tracks

#### Scenario: A song that its earlier match had as another
- **WHEN** a file titled "Paper Moths" is matched to "Paper Boats", and a person chooses a release that has both, "Paper Moths" as long as the file
- **THEN** the song goes on "Paper Moths"; and on a release with "Paper Boats" alone it is on no track, and the page and the history name it with both titles

#### Scenario: A song with and without a guest
- **WHEN** the chosen release has "Quiet Engine" as track 3 and "Quiet Engine (feat. Ann Example)" as track 4, and a file has the second title, the number 3 and a length that fits both
- **THEN** the song goes on track 4, also when it was on track 3 before; and the same with "(Explicit)", "(Album Version)", "(2011 Remaster)" or "(Bonus Track)" in place of the guest

#### Scenario: A title that lacks the note of its track
- **WHEN** the chosen release has "The Saltmere Road" as track 3 and "The Saltmere Road (Explicit)" as track 13, and a file titled "The Saltmere Road" says number 13
- **THEN** choosing the release puts the song on no track, never on track 3, and the history names its file with both tracks; and a file of that title and number in a folder recognized after the choice is the album's song on track 13 when the album lacks it, and no copy of track 3
- **AND** a file of that title with no number and no earlier match goes on track 3

#### Scenario: A second copy that is another version of a song that stays
- **WHEN** the album's file is "The Saltmere Road" and its second copy's is "The Saltmere Road (feat. Ann Example)", and a person chooses an edition that has both, the plain one with the recording that the album's song has already
- **THEN** the album's song stays, Duplicates says that the guest's version is lost with the copy, and recognition makes it the album's song on its track

#### Scenario: A title that several tracks may be
- **WHEN** the chosen release has "Quiet Engine" and "Quiet Engine (Explicit)", and a file is titled "Quiet Engine (Digital Remaster)"
- **THEN** the song is on no track of it, whatever its number, its length and its earlier match say, and is named

#### Scenario: Two discs with the same titles
- **WHEN** discs 1 and 2 of the chosen release both have "Quiet Engine" as track 3, about as long, and a file of that title says disc 2, number 3, while its earlier match is the recording on disc 1
- **THEN** the song goes on disc 2; and a file that says number 3 and no disc is on neither

#### Scenario: A second copy that is another version
- **WHEN** the album's file is "The Saltmere Road (feat. Ann Example)" and its second copy's is "The Saltmere Road", both matched to one track, and a person chooses an edition that has both songs
- **THEN** the album's file goes on the guest's track, the copy's file becomes the album's song on the other, and Duplicates never offers it as one of which nothing is lost

#### Scenario: Another version in a folder recognized after the choice
- **WHEN** the album has "The Saltmere Road" on the chosen edition, and a folder recognized later has "The Saltmere Road (feat. Ann Example)", which is a track of that edition that the album lacks
- **THEN** that file is the album's song on that track, and no copy

#### Scenario: A guest without brackets
- **WHEN** a file is titled "Quiet Engine feat. Ann Example Rework", and the chosen release has "Quiet Engine" by "Bo Sample feat. Ann Example"
- **THEN** the song is on no track, while a file titled "Quiet Engine feat. Ann Example" goes on that track

#### Scenario: Another song of the title of a song on no track
- **WHEN** the album's "Low Fen Light" is on no track, and a folder recognized later has another "Low Fen Light", 2 seconds longer, which the chosen release has as a track
- **THEN** that file is the album's song on that track and no copy, and Duplicates never offers to delete it without saying that it is lost

#### Scenario: Songs that nothing tells apart
- **WHEN** two files titled "Interlude" without a number are 61 and 63 seconds long, and the chosen release has tracks of that title of 60, 62 and 64 seconds
- **THEN** both files are on no track of it, and are named

#### Scenario: A choice that would leave fewer songs
- **WHEN** a person chooses a release that has 5 of the album's 12 songs
- **THEN** a page says how many of how many would be on it, and names the others, and nothing changes until the person confirms; and a release that has none of them is refused with the reason

#### Scenario: A song by its recording
- **WHEN** the deluxe edition has a song's recording under another number, and the song's file has a wrong title
- **THEN** choosing the deluxe edition puts the song on that recording's track, when the file names the recording, and the page and the history name it with both titles

#### Scenario: A second copy after a choice
- **WHEN** a release was chosen for an album, and a folder with another copy of its songs is recognized after it
- **THEN** the folder is a second copy, and the album has no song more; also when the album's songs are on no track, and then the copy is recognized again once their files are gone

#### Scenario: A choice dropped
- **WHEN** a person selects **Use the reference release** for an album to be got, and some of its songs are no track of the release that counts then
- **THEN** those songs are named, Get this album is turned off and said to be, and nothing is searched for because of it; and when none of its songs is a track of that release, the choice stays and the page says why

#### Scenario: Chosen before Axis matched songs by the choice
- **WHEN** an album's release was chosen in an earlier version, its songs are matched to another release, and Axis is updated
- **THEN** its songs stay as they are until a person selects **Match the songs again** or chooses a release

#### Scenario: An edition chosen by the best fit
- **WHEN** the 12 files of "Copperfen Nights" name its standard edition of 12 tracks, "Example Light" is 4 seconds longer than that edition's track and within 3 seconds of its limited edition's of 30 tracks, recognition asked about the folder and a person's answer matched it to the limited edition, and a plan of the album is made
- **THEN** the plan says that Axis is not sure which edition the files are, and keeps their release id, their track and disc totals, their date, their label and their album title, while it adds the release group id and writes each title and recording id that both editions share

#### Scenario: The edition named, with a file 4 seconds off
- **WHEN** recognition takes the same folder for the standard edition by its files' release id, since its rule takes a file whose title and number agree for a fit within 10 seconds
- **THEN** the release is certain and its facts are written, and "Example Light" keeps its recording id, release track id, title and artist, shown as "kept: its length is 4:14, its track's 4:10; it may be another version"

#### Scenario: A radio edit
- **WHEN** an album's third file, "Example Light (Radio Edit)", is 3:05 long and linked to a track of 4:10, whose title fits since "(Radio Edit)" names no other song
- **THEN** no plan writes track 3's recording id, release track id, title or artist into that file until a person unticks Keep for them on the album's plan, and a plan of many albums never writes them

#### Scenario: A song matched to the wrong track
- **WHEN** a file titled "Quiet Engine" is matched to the track "Lantern Song" of a release that also has a track "Quiet Engine", and its length is within 3 seconds of both
- **THEN** the file is left as it is, with the reason that its tags are another track's, and it is not renamed "Lantern Song"

#### Scenario: Another recording in a song's place
- **WHEN** a person replaces a song's file with another recording, and the album is compared before a scan, and again after one
- **THEN** the first time the album is left, with the reason that a file changed since the last scan, and the second time the new file's own length decides whether it keeps its title, artist and recording id

#### Scenario: The release that an import chose
- **WHEN** Axis imported and tagged an album, and no person chose its release
- **THEN** the release ids in its files do not make the release certain

#### Scenario: A release that Axis does not have
- **WHEN** a file of the album names a release that is not among those Axis has, also where Axis has the whole list of the album's releases
- **THEN** only the release group id and the original date are written

#### Scenario: One outlier is never the only fit
- **WHEN** the files of a folder with no MusicBrainz ids fit one release's tracks by title, and one file is 3:05 long where its track is 4:10
- **THEN** recognition does not record that release as the only fit, nor among the releases its files fit, whatever its own rule takes for a fit

#### Scenario: The matched release the only candidate
- **WHEN** an album's release is not certain, and no release but the one its songs are matched to fits the files strictly or is named by them
- **THEN** only the release group id and the original date are written

#### Scenario: The person chooses the release
- **WHEN** a person chooses the standard edition on the album's page, and the album is compared again
- **THEN** its songs are matched to the standard edition's tracks, its release is certain, and the plan writes that release's facts, keeping "Example Light"'s own recording id, release track id, title and artist, since it is 4 seconds from its track

#### Scenario: The files name their release
- **WHEN** every file of an album names the release that recognition matched, recognition took the release on that id, and every file is within 3 seconds of its track
- **THEN** the release is certain, and every field Axis owns is written

#### Scenario: The only fit
- **WHEN** the files of an album have no MusicBrainz ids, and exactly one release of its group fits their titles, their lengths within 3 seconds, their totals and their year
- **THEN** recognition records `only_fit`, with what tells the other releases apart, and the release is certain when that is more than the year or a length off by no more than 10 seconds, and the folder has three songs or more

#### Scenario: Another release lacks its lengths
- **WHEN** the files of a folder fit one release strictly, and another release of the album has the same titles and no lengths, no tracks, or no date on MusicBrainz, and nothing contradicts it
- **THEN** recognition records `best_fit` with both releases, and the release is not certain

#### Scenario: MusicBrainz is busy while the record is made
- **WHEN** MusicBrainz turns away every request for an album's releases as busy until the run ends
- **THEN** nothing is recorded, the job's line says that MusicBrainz is busy, and the next run asks again

#### Scenario: The list of releases is not whole
- **WHEN** the files of a folder fit one release strictly, and Axis could not read every release that MusicBrainz lists for the album
- **THEN** recognition records `best_fit`, and the release is not certain

#### Scenario: Two editions that fit alike
- **WHEN** two songs tagged with a label and no year, with no MusicBrainz ids, fit both a release of 1979 and its remaster of 2009, and recognition took the release of 1979
- **THEN** their label is kept, no release's date and no release id is written, and the titles and recording ids of both releases are written

#### Scenario: A file with no release id keeps its label
- **WHEN** an album's release is certain because a person chose it, and one of its files has a label that the release lacks and no release id of its own
- **THEN** the label is kept in that file

#### Scenario: A folder recognized before the record
- **WHEN** Axis is upgraded to a version that records how a release was chosen, and a folder was recognized for sure before
- **THEN** recognition fills its record from what it stored, the folder's album and release stay, and until then a plan of it treats its release as not certain, with the matched release its only candidate, so that only the release group id and the original date are written

### Requirement: A comparison of many albums starts on request and gives way
Axis SHALL compare the tags of albums only after a person asked for it: no schedule, start or update of Axis SHALL begin a comparison. A comparison SHALL cover one album, an artist's albums, those of a library folder, or every album with a song on disk, and SHALL compare one album at a time. An album SHALL be compared whole or stay to be compared: after a stop of Axis, a crash or a cancel, a comparison that is taken up again SHALL NOT compare a finished album again. After each file that it looked at, also one that it could not read, Axis SHALL rest at least as long as the look took, up to 5 seconds, and SHALL read no more than 40 MB a second. Before each album of a plan of several, it SHALL wait while an import, a conversion, a scan of a library folder or recognition runs, for at most 60 seconds. A comparison of one album SHALL go before an artist's, and that before a longer one, after the album in hand. An album that the system cannot read, or during which Axis itself ends, SHALL be tried five times in all, after waits that grow, SHALL then be left with an error that names what was wrong, and SHALL keep no other album waiting. No request SHALL start a comparison while a running one has at least one of its albums. A comparison SHALL end when no album of it is left to compare, also when the last one was removed from Axis. A comparison that was cancelled, or whose job failed for good, SHALL NOT go on by itself, and Axis SHALL be able to say which of the two it was and why. The job's line SHALL say in plain words how many of its albums are compared, and what it waits for.

Only an administrator SHALL be able to start, stop or go on with a comparison, or to see one, and only by a form with the session's token. A comparison of more than one album SHALL start only from a page that states how many albums and files are read, that no file is written, that it can take hours, what it waits for, and how to stop it. A request for albums of which a running comparison has at least one SHALL start none, SHALL name that comparison and say how far it is, and SHALL leave its albums in it. A comparison SHALL start and go on while read-only storage is on too, since it only reads, and the pages SHALL then say that nothing can be written. A press of **Stop comparing** SHALL stop the comparison also at the moment when its job queues the next one. The pages SHALL say that a comparison goes on, or that an album is tried again, only while that is so. A comparison that was cancelled or stopped SHALL offer to go on with the albums that are left. The pages SHALL give each reason in words, and SHALL show values out of files as text.

#### Scenario: Every album, asked about first
- **WHEN** an administrator selects **Compare every album's tags** in Tag plans
- **THEN** a page says how many albums and files are read, that nothing is written, that it takes hours and how to stop it, and nothing is compared until the administrator confirms there

#### Scenario: A second press
- **WHEN** a person asks for every album to be compared while such a comparison goes on
- **THEN** the page of the running one opens and says so, and no plan and no job is made

#### Scenario: An artist while every album is compared
- **WHEN** a person asks for an artist's albums while a comparison of every album goes on, with 2,300 of 2,400 albums done
- **THEN** the page says "Every album, 2,300 of 2,400 albums done", offers **Open the comparison** and no start, and the comparison of every album keeps its 2,400 albums

#### Scenario: Read-only storage
- **WHEN** an administrator opens the question, or posts its answer, while read-only storage is on
- **THEN** the page says that nothing can be written while the setting is on and leads to it, and the comparison starts

#### Scenario: Stopped, and gone on with
- **WHEN** a person selects **Stop comparing** at the 121st of 2,400 albums, and **Go on comparing** the next day
- **THEN** nothing is compared in between, the page says that it was cancelled, and the 120 albums are not compared again

#### Scenario: A viewer
- **WHEN** a person who is not an administrator opens a comparison's address, or posts to start, stop or go on with one
- **THEN** Axis refuses it, and no comparison starts, stops or goes on

#### Scenario: A hostile value
- **WHEN** a file's album tag is `<script>alert(1)</script>`
- **THEN** the album's plan shows those characters as text, and no script runs

#### Scenario: Nothing is compared by itself
- **WHEN** Axis is updated to a version that can compare tags, and runs with its schedules and no person's request
- **THEN** no comparison is made, and no file is read for one

#### Scenario: Axis stops during a comparison
- **WHEN** Axis is stopped at the 121st of 2,400 albums, and started again
- **THEN** the first 120 are as they were compared, nothing of the 121st was stored, and the comparison goes on with it

#### Scenario: One album does not read
- **WHEN** the disk gives a read error at "Copperfen Nights" at each try, during a comparison of every album
- **THEN** the other albums are compared, "Copperfen Nights" is tried again after 1, 5, 25 and 125 minutes, and is then left with the error and the name of its file, and the plan is ready

#### Scenario: The last album is removed while it waits
- **WHEN** "Copperfen Nights" is the only album of a comparison still to be compared, waits for its next try, and is removed from Axis
- **THEN** the comparison is ready with its other albums, and no job of it is queued any more

#### Scenario: An album ends Axis
- **WHEN** Axis crashes each time that it reads "Copperfen Nights", during a comparison of every album
- **THEN** each start goes on with the other albums, "Copperfen Nights" has five tries in all and is then left with an error, and the plan is ready

#### Scenario: A cancel at the last moment
- **WHEN** a person cancels a comparison's job at the moment that it queued its next one
- **THEN** the next one ends as cancelled and reads no file, and Retry goes on with the comparison

#### Scenario: An import during a comparison
- **WHEN** an import begins while every album is compared
- **THEN** the album in hand is finished, and the comparison waits for the import, at most 60 seconds before each album, and says so on the Jobs page

#### Scenario: A person's album during a long comparison
- **WHEN** a person asks for "Copperfen Nights" to be compared while every album is
- **THEN** it is compared next after the album in hand, and the long comparison then goes on where it was

### Requirement: A plan shows every change before anything is written
For each file, a plan SHALL list each field Axis owns there with its value now and after, and whether the write adds, changes, changes in style only, removes, keeps or leaves it, and SHALL list every frame or comment that the write removes or replaces, with why. A field SHALL be left as is when its value is the same as Axis's: texts compared as decoded text, numbers as numbers, a number and its total apart, dates as written, and lists as their values, and SHALL be shown as the same only when a write would leave the same bytes. The date SHALL be the year of the album's first release, never the edition's date: a file whose date says that year, alone or in a fuller date, SHALL be left as it is, and no date SHALL be planned where Axis does not know when the album first came out. An original date of the file that is more precise than Axis's and agrees with it SHALL NOT be shortened; it SHALL be changed only where it contradicts Axis's or says less. A value that Axis does not have whole SHALL NOT be planned, stored or shown, and an artist or album artist field that holds several values SHALL be kept as it is. A file in which every field is left as is or kept SHALL NOT be written. Its head SHALL state the outcome in numbers. Making, comparing or showing a plan SHALL write no file. A comparison SHALL store a plan only of the album as it is when the plan is stored, with what a person keeps at that time, and an older comparison that ends after a newer one SHALL store nothing. Each comparison of an album SHALL supersede its older plan, whose rows SHALL be deleted unless a run wrote from it, and kept for its undo when one did. When a Navidrome serves the folder, and the plan writes a MusicBrainz album id that the files did not have, or another one, the plan SHALL say that Navidrome gives the album a new id, that its star, rating and play counts move to it, and that an app that kept the old id sees a new album. A plan SHALL say how many of its files have an ID3v1 or APEv2 tag, and that it stays, and SHALL count apart the APEv2 tags that hold fields Axis owns.

#### Scenario: The preview
- **WHEN** an administrator opens the plan of "Copperfen Nights", whose release is certain and whose 12 files lack MusicBrainz ids and name another release's label
- **THEN** each file lists its ids as added and the label as removed with why, every frame removed is listed by its key, and the head says how many files and fields change

#### Scenario: The same value
- **WHEN** a file's track number is `TRCK "03"` and Axis's is 3 of no stated total, and every other field is the same
- **THEN** the field is left as is, and the file counts as "matches already" and is not written

#### Scenario: A total added
- **WHEN** a file's track number is `TRCK "3"` and Axis's is 3 of 12
- **THEN** the plan shows the total added, and the field changes

#### Scenario: Changed in style only
- **WHEN** a file's title differs from Axis's only by a right single quotation mark for an apostrophe
- **THEN** the plan shows it as changed in style only, and counts it apart from the other changes

#### Scenario: A more precise date
- **WHEN** a file's original date is 2019-03-01, and Axis has only the year 2019
- **THEN** the date is left as it is; and when Axis has 2018, or 2019-03-02, it is changed

#### Scenario: The date is the album's first year
- **WHEN** "Copperfen Nights" first came out on 2002-10-08, its files name an edition of 2003-04-06 and have the date 2002, and a plan of the album is made
- **THEN** the date is left as it is, the original date 2002-10-08 is added (in ID3v2.3, its year), and 2003-04-06 is planned in no field; and a file with the date 2003-04-06 gets 2002, while one with 2002-12-24 is left as it is

#### Scenario: The album's first release is not known
- **WHEN** Axis knows the date of the edition that the files name, and not when the album first came out
- **THEN** the plan changes, adds and removes no date

#### Scenario: Several artists in a file
- **WHEN** a file has two artist values, "Bo Sample" and "Cato Example", and Axis has the credit "Bo Sample feat. Cato Example"
- **THEN** the plan keeps both values, with why

#### Scenario: Two comparisons at once
- **WHEN** a person keeps the titles of an album while it is compared, compares it again, and the second comparison ends first
- **THEN** the second plan stays, with the titles kept, and the first stores nothing

#### Scenario: Opening a plan writes nothing
- **WHEN** an administrator opens a plan, keeps a field and compares the album again
- **THEN** no file of the album is opened for writing

#### Scenario: A plan compared again
- **WHEN** "Copperfen Nights" is compared again, and a run wrote from one of its older plans
- **THEN** its last plan is superseded, its rows are deleted unless a run wrote from it, and the rows of the plan that a run wrote from are kept for its undo

#### Scenario: A disk fails while an album is compared
- **WHEN** a disk gives a read error at the seventh file of "Copperfen Nights" while the album is compared, or the comparison is stopped there
- **THEN** nothing of the album is stored, no file is left with a reason for it, its older plan stays, and the album is still to be compared

#### Scenario: A file written while its album is compared
- **WHEN** another program writes a song's file between the two times that a comparison reads it
- **THEN** the song is left as it is, with the reason that it changed, and the album's other songs are compared

#### Scenario: Navidrome's ids
- **WHEN** a Navidrome is set up for the Music folder, and the plan of "Copperfen Nights" adds a MusicBrainz album id to its files
- **THEN** the plan says that Navidrome gives the album a new id, that its star, rating and play counts move to it, and that an app that kept the old id sees a new album

#### Scenario: Old tags said
- **WHEN** 2 files of the plan have an ID3v1 tag, 1 an APEv2 tag of ReplayGain values, and 1 an APEv2 tag with a title
- **THEN** the plan says so, that Axis leaves them as they are, and names apart the file whose APEv2 tag holds a title

### Requirement: One album first, and a plan of many albums shows each kind of change
Fix tags' first write on an installation SHALL be one album, from its own plan, and no plan of many albums SHALL offer a button that writes until an administrator has answered "They look right" on an album that Fix tags wrote. The originals of that first album SHALL be held until the answer, however long it takes. A plan of many albums SHALL show, for each group of fields, how many files it adds, changes (and of those, changes in style only) and removes, each with ten example changes and a tick; a group that replaces or removes a value a person may have typed SHALL be unticked by default, and an unticked group SHALL NOT be written. One confirmation SHALL cover at most 100 albums. Nothing SHALL be written that is not of a group and a kind that the confirmation showed ticked, with its count.

#### Scenario: The first write
- **WHEN** Fix tags was just switched on, and an administrator opens a plan of every album
- **THEN** the plan offers no button that writes, and says "Write one album first, from its own plan, and look at it in your player."

#### Scenario: They look right
- **WHEN** an administrator writes "Copperfen Nights" from its plan, presses They look right on its page, and opens a plan of every album
- **THEN** the plan offers its confirmation

#### Scenario: The first album's answer comes late
- **WHEN** nobody answers the first album's question for a week, with Keep replaced files at 2 days, and an administrator then presses Undo this album
- **THEN** its originals were kept all week, and the album is put back byte for byte

#### Scenario: The counts by group
- **WHEN** a plan of 100 albums would change the title in 214 files, 180 of them in style only, and the date in 320
- **THEN** its page shows Title with 214 changed and 180 in style only, ticked off by default, and Date with 320 changed, ticked off by default, each with Show 10 changes

#### Scenario: Ten examples
- **WHEN** an administrator presses Show 10 changes for Date
- **THEN** a page shows ten files of the plan's albums, each with its album, its date now and after

#### Scenario: Ids added are ticked
- **WHEN** a plan adds MusicBrainz ids to files that lack them, and changes no other value of the group
- **THEN** the group is ticked by default

#### Scenario: An unticked group
- **WHEN** an administrator leaves Date unticked and confirms
- **THEN** no file's date frames change, and every other ticked group is written

#### Scenario: The numbers follow the ticks
- **WHEN** an administrator takes the tick from Album and counts again
- **THEN** the files, albums, bytes and time are those of the ticked groups alone, and nothing is stored

#### Scenario: An album that a run leaves out
- **WHEN** a plan has an album with a file that Axis cannot write, and one whose kept fields changed since it was compared
- **THEN** neither is counted in what a run would write, and the plan gives the reason of each

#### Scenario: More than 100 albums
- **WHEN** a plan covers 703 albums
- **THEN** its confirmation covers the first 100, and the next batch is offered with its own counts once they are written

### Requirement: A person may keep fields as they are
"Keep as it is" on a field SHALL add the field's group to the album's list of fields to keep, and Music settings SHALL hold a list for every album. A kept field's frames and comments SHALL stay as they are, byte for byte. The release's MusicBrainz ids and facts SHALL be one group. Fix tags SHALL NOT write or remove genre, comments, lyrics, ReplayGain, pictures, ratings, play counts, sort names or any other frame or comment that Axis does not own. "Skip this album" SHALL leave an album out of every run until a person takes it back. Each of these choices SHALL be an administrator's, SHALL be stored with who made it and when, SHALL write no file, and SHALL be taken back on the album's plan. A value that is kept only because the song's length, which Axis knows, is not its track's MAY be written when a person says so for that value; that SHALL count only in a plan of the album alone, and only while the song has the length and the track that the person was shown. A plan that was compared before a choice, or before the list for every album changed, SHALL say so, and a run SHALL leave out an album whose fields to keep are not those that its plan was made with.

#### Scenario: Keep the title
- **WHEN** a person presses Keep as it is on the title of "03 - Example Light.mp3", whose title differs from MusicBrainz, and the album is written
- **THEN** every file's title frames have the bytes they had, and the other fields are written

#### Scenario: Kept, and taken back
- **WHEN** an administrator presses Keep as it is on Title, and later Stop keeping Title
- **THEN** each time the album's history says who chose it, the album is compared again, and no file is written

#### Scenario: Kept in every album after the comparison
- **WHEN** an administrator ticks Album in Music settings after a comparison of many albums that changes it
- **THEN** no album of that comparison is counted in what a run would write, the comparison gives the reason, and each album's plan says that it is from before, until the album is compared again

#### Scenario: Kept for two reasons
- **WHEN** a song whose length is not its track's lists several artists
- **THEN** its artist is shown as kept because of the several artists, without Write it too, and a choice that was made before can still be taken back

#### Scenario: Skip an album
- **WHEN** an administrator presses Skip this album on the plan of "Copperfen Nights"
- **THEN** the plan and the Tags card say who skips it and since when, a plan of many albums counts it as left out and none of its files, and Stop skipping this album takes that back

#### Scenario: A song of another length
- **WHEN** a person presses Write it too on the title of a song whose length is not its track's, and another recording then takes the file's place
- **THEN** the album's plan has the title as a change until then, and as kept after it

#### Scenario: Keep the release
- **WHEN** "The release" is kept for every album, and an album whose files name another release is written
- **THEN** no MusicBrainz id and no fact of a release is added, changed or removed in its files

#### Scenario: Fields Axis never owns
- **WHEN** a file with a genre, a comment, lyrics, ReplayGain values, a picture and a rating is written
- **THEN** each of them has, in the written file, the bytes it had, in the same order

#### Scenario: Skip this album
- **WHEN** a person presses Skip this album on "Copperfen Nights", and a plan of every album runs
- **THEN** no file of "Copperfen Nights" is written, and its card says that it is skipped

### Requirement: A plan is written only to the files it was made from
Before an album is written, and again before each of its files on the descriptor Axis holds a lease on, Axis SHALL check that each file is at the plan's path with the plan's inode, size and tag bytes (their SHA-256), that its song and that song's track are the plan's, and that the album's release, whether that is certain, the releases it may be and its fields to keep are those of the plan; the tag writer SHALL check the tag bytes' SHA-256 itself on the descriptor it reads. Otherwise Axis SHALL write none of the album's files, or put back those it wrote, and SHALL say that the album changed since its plan. A run SHALL write the values stored in the plan, never values fetched again. A confirmation posted for a plan that is no longer current SHALL write nothing.

#### Scenario: A file changed after its plan
- **WHEN** another tagger changes the title of one file of "Copperfen Nights" after its plan was made, and the album's run begins
- **THEN** no file of the album is written, and the run's page says "Copperfen Nights changed since its plan. Compare again."

#### Scenario: A match corrected
- **WHEN** a person corrects the track of one song of the album after its plan was made
- **THEN** no file of the album is written, and the album says it changed since its plan

#### Scenario: A file moved
- **WHEN** a file of the album is moved to another folder with the same inode after its plan was made
- **THEN** it is not written at its new path, and the album says it changed since its plan

#### Scenario: Changed between the check and the write
- **WHEN** a hook of a test changes a file's tag bytes after the run's check of the file and before the writer reads it
- **THEN** the writer refuses it with `region_changed`, and the album is put back

#### Scenario: A form of an old plan
- **WHEN** an administrator confirms a plan from a page opened before the album was compared again
- **THEN** nothing is written, and the current plan is shown

#### Scenario: Values stored at the plan
- **WHEN** MusicBrainz changes a track's title after the plan was made, and the plan runs
- **THEN** the file gets the title the plan showed

### Requirement: An album is the unit of a run
When a file of an album cannot be written, Fix tags SHALL write none of the album's files, saying why, unless a person chose "Write the files Axis can" on the album's plan, whose confirmation says that a player may show the album as two. An error of a file during an album's run SHALL put back the files of the album already written, byte for byte, last first. A run's hours, Stop and Fix tags switched off SHALL let the album in hand finish, and an album SHALL be begun only when its estimate fits what is left of the hours. An album whose checks are still being made when a person presses Stop, or switches Fix tags off, SHALL NOT be begun. An album SHALL be left part written only when one of its written files changed since Axis wrote it, when its disk refuses, or when a person stopped the run and its disk or folder does not come back, and its page SHALL then list which files are originals and which are Axis's, with one notice that names the album; its originals SHALL be held until a person chooses to undo the album or write the rest, and its page SHALL say so with the bytes held. Axis SHALL take the scan lock of the album's disk, shared, at the album's start, before any lease, without waiting for it, and hold it until the album's end; while a scan of the disk runs, the album SHALL NOT be begun, which SHALL NOT be an error.

#### Scenario: One file cannot be written
- **WHEN** one of the 12 files of "Copperfen Nights" has an ID3v2.2 tag, and a plan of every album runs
- **THEN** no file of the album is written, and the plan says why

#### Scenario: Write the files Axis can
- **WHEN** a person presses Write the files Axis can on that album's plan and confirms
- **THEN** its other 11 files are written, and the confirmation had said that a player may show the album as two

#### Scenario: An error puts the album back
- **WHEN** the eighth file of "Copperfen Nights" cannot be read during a run of 20 albums
- **THEN** its first 7 files are byte for byte the files they were, the album's line says "Put back" and why, and the run goes on with the next album

#### Scenario: The hours end in an album
- **WHEN** a run's window is 01:00 to 07:00, and at 07:00 five of the twelve files of the album in hand are left
- **THEN** the run writes those five files, then waits until 01:00

#### Scenario: An album too long for what is left
- **WHEN** an album's estimate is 20 minutes, and 10 minutes of the window are left
- **THEN** the run does not begin it, and waits until the window's start

#### Scenario: Stop
- **WHEN** a person presses Stop during the fifth file of an album
- **THEN** the run's page says that it stops after the album, the album is written whole, and no temporary file is left

#### Scenario: Stop during an album's checks
- **WHEN** a person presses Stop while Axis reads the files of the next album, of which nothing is written yet
- **THEN** no file of that album is written, the run ends as stopped, and the album can be confirmed again

#### Scenario: Stop while the album's folder is gone
- **WHEN** Axis ended in the middle of an album, its folder was renamed, and a person presses Stop
- **THEN** Axis tries three times more, 10 minutes apart, then leaves the album part written with the names of each file that had begun, its originals held, and the run ends

#### Scenario: An album that cannot be put back
- **WHEN** another program writes into a file that Axis wrote, and a later file of the album fails
- **THEN** the changed file stays as it is, the other written files are put back, the album's line lists each file's state, and there is one notice that names the album

#### Scenario: An album left part written for a week
- **WHEN** an album is left part written, Keep replaced files is 2 days, and nobody acts on it for a week
- **THEN** its originals are still in the recycle folder, and its line says that they are kept until a person chooses, with their bytes

#### Scenario: A scan at the album's start
- **WHEN** a scan of the disk runs when an album's turn comes
- **THEN** the album is not begun and is not put back, no lease is taken, and the run goes on with an album of another disk or waits without holding its job

### Requirement: The files a run leaves as they are are counted before it starts
A plan SHALL show, before its run, the files it leaves as they are, by reason, each reason with its count and the list of its files; the albums it leaves out, by reason; the changes by group of fields; and, for each disk, the bytes it writes, the room it needs, the share of the room it may keep and how long it takes at its pace. Each reason of the tag writer SHALL have a code, and so SHALL each failure of a proof and of a read-back.

#### Scenario: Counted by reason
- **WHEN** a plan of every album includes 40 files with ID3v2.2 tags and 3 with unsynchronised tags
- **THEN** its page shows "It has an ID3v2.2 tag" with 40 and "Its tag is unsynchronised" with 3, each a link to its files, before anything is written

### Requirement: No other program's write is lost
Fix tags SHALL hold a read lease on a song's original from before its plan is checked until a last look just before it gives its leases back, after the exchange, and on the new file from before its attributes are set until then; it SHALL look at the original's lease between the pieces of the new file's write, and SHALL do nothing that can wait (the scan lock, room, the rate, the hours) while it holds a lease. A lease that is refused at an album's start SHALL make the album wait and be tried again, at most three times, without its job waiting. A lease that breaks before the names are exchanged SHALL give the file up, with the original under the song's name. After the exchange, when the original's lease broke, or its change time or its names changed, Axis SHALL exchange the names back before it gives the original's lease up, so that the other program's write is in the file under the song's name; it SHALL then ask the new file's lease again, and remove the new file's name only while that lease is held, and when that lease broke too SHALL leave both files under their names, stuck, with both paths listed. When only the new file's lease broke, the program SHALL write into the new file under the song's name. When both leases broke, Axis SHALL leave both names as they are, give both leases back so that each program writes where it opened, and list the file as stuck.

#### Scenario: A writer before the exchange
- **WHEN** another program opens "03 - Example Light.mp3" for writing while Axis writes its new file
- **THEN** the program's open waits until Axis's next look at the lease, the new file is removed, the program's write is in the original under the song's name, and the album is put back with "Another program wrote into 03 - Example Light.mp3 during the run"

#### Scenario: A writer just after the exchange
- **WHEN** another program opens the song for writing after Axis's last look before the exchange, so that its open waits on the original's lease while the names are exchanged
- **THEN** Axis exchanges the names back, the program's write is in the original under the song's name, the original's recycle name is removed, Axis's file is removed while its lease is held, and the file is given up

#### Scenario: A second writer after the look
- **WHEN** one program's open breaks the original's lease after the exchange, and a second program opens the song for writing after Axis's look and before the exchange back, so that it opens Axis's new file
- **THEN** Axis exchanges the names back, finds the new file's lease broken, leaves the new file at its temporary name with the second program's bytes, and lists the file as stuck with both paths

#### Scenario: A writer after the last look
- **WHEN** a program's open of the song looked the name up before the exchange and reaches the original's lease only after step 7's look
- **THEN** Axis's last look before it gives the leases back finds the original's lease broken, and exchanges the names back, so that the program's write is in the file under the song's name

#### Scenario: An attribute changed after the exchange
- **WHEN** a hook of a test changes the original's mode, or gives it a third name, after the exchange
- **THEN** Axis exchanges the names back, the original with its change is under the song's name, and the file is given up

#### Scenario: Both leases broken
- **WHEN** one program opens the original by its temporary name, and another opens the song, which is the new file, both after the exchange
- **THEN** both names are left as they are, each program's bytes are in the file it opened, and the file is listed as stuck with both paths

#### Scenario: A writer of the new file
- **WHEN** another program opens the song for writing after the exchange, so that it opens Axis's new file
- **THEN** Axis gives the leases up, the program's write is in the new file under the song's name, the original keeps its temporary name until the album's end, and then only its name in the recycle folder

#### Scenario: Kept open for writing
- **WHEN** a player keeps a song of the album open for writing when the album's run begins
- **THEN** the album waits and is tried again after 10 minutes, at most three times, while its run's job ends and is queued again, and then is left with "is kept open for writing by another program"

### Requirement: A file is replaced only by its proven copy, and its original is kept
For each file, Axis SHALL write the new file under a temporary name in the song's folder with mode 0600, prove it, flush it, read it back from the disk and compare its SHA-256 with the writer's; give it, through a descriptor that holds its lease, the original's mode and extended attributes and then, last, its owner and group, and check them; check the original unchanged, by its change time noted after each of Axis's own acts; give the original a second name in the recycle folder of its own disk, after which it SHALL have exactly two names; exchange the two names in one step; check both files again; record the new file only after checking that the song's name leads to it; and remove the original's temporary name only at the album's end, after a flush of the whole disk whose result is checked, and only while its recycle name leads to the same file. Every flush's result SHALL be checked, and a failed flush SHALL be an error of the disk. At every moment, the song's name SHALL name a whole file, and the original SHALL have a name until its period ends. The new file's modification time SHALL be the time of the write, unless the person chose for the run to keep each file's date.

#### Scenario: A file written
- **WHEN** a run writes "03 - Example Light.mp3"
- **THEN** under its name is a file with the plan's tags, the original's audio bytes, owner, group, mode and extended attributes, and the original is in the recycle folder with its SHA-256 recorded

#### Scenario: The read-back differs
- **WHEN** a byte of the new file changes on the disk after its proof and before it is read back
- **THEN** the new file is removed, the original stays under its name, the album is put back, and the run goes on with the next album

#### Scenario: Changed during the write
- **WHEN** a hook of a test changes the original's modification time through Axis's own descriptor, which does not break the lease, while Axis writes its new file
- **THEN** the new file is removed, the original is under its name, and the album is put back with "It changed during the write"

#### Scenario: A third party's hard link
- **WHEN** another program makes a hard link to the original after Axis looked at it and before Axis gives it its recycle name
- **THEN** the original then has three names, the file is given up, and the album is put back

#### Scenario: A failed flush
- **WHEN** the flush of the recycle folder fails after the original's link
- **THEN** nothing is exchanged, the album stops where its file is, and the disk's albums wait as for an error of the disk

#### Scenario: A song replaced before the record
- **WHEN** a tagger saves the song by renaming a new file over its name after the exchange and before Axis records the file
- **THEN** Axis does not record its file as the song, removes its own names by proof, keeps the original in the recycle folder, and gives the file up

#### Scenario: A disk that cannot exchange names
- **WHEN** a song's disk does not support exchanging two names
- **THEN** nothing is replaced, the original keeps its one name, and the disk's albums are left out of the run with why

### Requirement: A crash or a power cut leaves every song whole under a name
After a crash or a power cut at any step of a file's write, the next run SHALL decide what to do from what the song's name, the temporary name and the recycle name hold, never from the recorded step alone, and SHALL either finish the write, put the original back or leave the file stuck with each path listed. A recorded direction `back` SHALL always be followed back, whatever the files' sums, unless the new file changed. Each act SHALL be recorded with the kernel's boot id. Axis SHALL take its leases again, and once the names were exchanged SHALL NOT remove a name, record a file or release an original before both files are known unchanged: within the boot of the file's last act, by their change times or their SHA-256; after a reboot, by reading each whole against its SHA-256. After a reboot, a new file that fails its SHA-256 while the original is proven and the new file's change time is not later than the one recorded after the exchange SHALL be taken as damaged: the original SHALL be put back under the song's name, the new file kept in the recycle folder, and the original never released; a read error during a recovery SHALL leave the file stuck. A name SHALL be removed only when it holds Axis's copy that never had the song's name or that is proven unchanged, or when another name leads to the same file. The database being ahead of the disk, and a disk that kept a later act and lost an earlier one, SHALL be handled as any other state of the names.

#### Scenario: Axis stops at any step
- **WHEN** Axis stops at any step of a file's write
- **THEN** the song's name names the original or the proven new file, the original has a name, and the next run ends with the new file under the song's name, the original in the recycle folder and no temporary name left, or with the original under the song's name and no name of Axis's left

#### Scenario: The database ahead after a power cut
- **WHEN** the database records a file's names exchanged, and the disk after a power cut still has the original under the song's name, its recycle name, and the new file at its temporary name
- **THEN** the next run removes the recycle name by proof and the new file, and writes the file again from its first step

#### Scenario: The recycle name lost and the exchange kept
- **WHEN** after a power cut the song's name holds the new file and the temporary name the original, and the recycle name is gone
- **THEN** the temporary name is not removed, the original is given its recycle name again, and the file is then finished or put back by its SHA-256

#### Scenario: Both changed after a crash
- **WHEN** after a crash the new file under the song's name and the original at its temporary name both differ from their recorded SHA-256
- **THEN** no name is removed, the file is stuck with both paths listed, and the album's notice names it

#### Scenario: The new file damaged by a power cut
- **WHEN** after a power cut on a disk whose write cache ignores flushes, the song's name holds the new file, whose bytes are not its SHA-256 and whose change time is the one recorded after the exchange, and the original is whole at its recycle name
- **THEN** the original is put back under the song's name, the new file is kept in the recycle folder, the file is given up with "It was damaged when the power was cut", and the original is not released

#### Scenario: A recorded back after a change of attributes
- **WHEN** the direction `back` is recorded because a program changed the original's mode after the exchange, and Axis stops before the exchange back
- **THEN** the next run exchanges the names back, whatever the original's SHA-256, and the original with its new mode is under the song's name

#### Scenario: The give-up's recycle name left
- **WHEN** after a power cut on a disk that reorders its writes, the song's name holds the original, the recycle name holds it too, and there is nothing at the temporary name
- **THEN** the next run removes the recycle name by proof that the song's name leads to the original, and the file is given up or written again from its first step

#### Scenario: A read error during a recovery
- **WHEN** reading the new file during a recovery fails with an error of the disk
- **THEN** nothing is removed or recorded, and the file is stuck with its paths listed

### Requirement: Fix tags holds its originals for their period
Each original that Fix tags replaced SHALL be kept in the recycle folder, held from the recycle cleanup, until its period ends: the end of its album's write plus "Keep replaced files", and at least a day. The originals of the first album that Fix tags wrote SHALL also be held until its question is answered, and those of an album left part written until a person chooses what to do with it. Fix tags SHALL then release an original only after checking, through the song's `library_file` row, that the song's name leads to the new file and the recycle name to the original, by their change times, and after a reboot by reading both against their SHA-256; an original whose names are not as recorded SHALL be held, and its file recovered. Fix tags SHALL NOT release an original while an undo, a put-back or a recovery of its file is in progress, and an undo's confirmation SHALL hold again, in its own transaction, each original of its albums that is released and not yet removed.

#### Scenario: Released at its period's end
- **WHEN** an album was written two days ago with Keep replaced files at 2 days, and its names are as recorded
- **THEN** Fix tags releases each original, and the recycle cleanup removes it at its next run

#### Scenario: The setting changed during a run
- **WHEN** Keep replaced files is changed from 2 days to 1 hour after an album was written
- **THEN** its originals are kept at least a day from the album's end

#### Scenario: Held during an undo
- **WHEN** an undo of a run of 703 albums is confirmed a day and 23 hours after the first album was written, and works for six hours
- **THEN** no original of the run is removed while the undo works, and each original it did not put back is released after it ends

#### Scenario: Released just before the undo
- **WHEN** the release pass released an album's originals a minute before a person confirms its undo, and the recycle cleanup has not yet run
- **THEN** the undo's confirmation holds them again, and the album is undone byte for byte; when the cleanup removed one meanwhile, nothing is undone, and the confirmation is shown again with the counts as they are

#### Scenario: Names not as recorded at the release
- **WHEN** at an original's period end the song's name leads to another file than the one Axis wrote, after a tagger saved it by rename
- **THEN** the original is not released, and its file is recovered by its crash table

#### Scenario: Released after a reboot
- **WHEN** the machine rebooted during an album's period
- **THEN** at its period's end each original and each new file is read whole against its SHA-256 before the original is released

### Requirement: A run needs room, and waits for it
At a run's start, and again at each Go on, Axis SHALL note each disk's room, its free space less the free space to keep, and SHALL keep at most a share of it (`music.fix_tags_room_share`, 50% by default) in the run's originals on that disk and in the new files that its put-backs and undos keep. Before each album, Axis SHALL check that its new files fit in the share, that the disk keeps the rest of its room, and that no import waits for room on the disk. When only the share is full, the album SHALL wait, keeping its place, while other disks' albums go on, with no notice. While this version of Axis has no pass that removes originals, that wait would have no end: until then such an album SHALL NOT be written, saying why, and the run SHALL go on and end. The page that confirms a run SHALL say how many of its albums fit, by the same rule as the run, and SHALL offer no button, and a post SHALL start nothing, when none does. A run or an undo SHALL NOT wait inside its job: when it has nothing it can begin, its job SHALL end and be queued again with a delay, so that the release of originals, which runs on the same queue, is never held up by it. When the disk's room or a waiting import is the cause, the run SHALL pause on that disk with one notice that names the run. An album that can never fit SHALL be left out, with why. Fix tags SHALL begin no album while replaced files are kept less than a day, checked at each album's start.

#### Scenario: The share full
- **WHEN** the run's originals on a disk fill its share
- **THEN** the disk's next album waits until the run's own originals there are removed, the run goes on with albums of other disks, and there is no notice

#### Scenario: Waiting for room ends the job
- **WHEN** every disk of a run waits for its share, and the run's originals are due to be released in two days
- **THEN** the run's job ends, the run is `waiting`, its job is queued again for the earliest period's end, and the release pass runs meanwhile and releases the originals

#### Scenario: An import needs the room
- **WHEN** an import waits for room on the disk that a run is writing
- **THEN** the run begins no album on that disk, there is one notice "Fix tags paused" that names the run, and the run goes on there once the import has its room

#### Scenario: An album that never fits
- **WHEN** an album's new files need more than the run's share of the disk's room
- **THEN** the album is left out with "There is not room on" the disk "to write this album beside its originals", and the run goes on

#### Scenario: Replaced files kept less than a day
- **WHEN** Keep replaced files is set to 0 during a run
- **THEN** the run finishes the album in hand, begins no other, and has one notice that links to the setting

### Requirement: A run of many albums is a background job that can be stopped and taken up again
A run SHALL write album by album in a background job, only within its hours and under its rate, and SHALL keep its place when it is stopped, so that "Go on" takes it up at the next album. An error of a file SHALL put its album back, and the run SHALL go on; an error of a disk, a failed flush among them, SHALL leave that disk's albums for later; a written file that fails its proof or its read-back SHALL put its album back, and the run SHALL go on with the next album. The run's page SHALL show its progress. Notices SHALL be one when a run ends, one for a run while it is paused, and one for each album left part written, each naming its one thing and linking to its page, and none for each album written or put back.

#### Scenario: An error of a disk
- **WHEN** a disk becomes read-only during a run
- **THEN** the album being written stops where its file is and is put back once the disk is writable, the other albums of that disk wait, and the albums of other disks are written

#### Scenario: A proof fails
- **WHEN** a written file fails its proof
- **THEN** its album is put back, its line on the run's page says why and names the file, and the run goes on with the next album, also on that disk

#### Scenario: Stop and go on
- **WHEN** a person presses Stop during an album, and later Go on
- **THEN** the album is written whole, the run stops after it, and Go on takes the run up at the next album

#### Scenario: An album changed before Go on
- **WHEN** a run was stopped with two albums left, one of them is compared again, and a person selects Go on
- **THEN** the page says that one album goes on and one is left out, and only the first is written

#### Scenario: Go on with Fix tags off
- **WHEN** Fix tags was switched off after a run was stopped, and a person posts Go on
- **THEN** it is refused with why, and nothing is written

#### Scenario: Undo of a run that went on
- **WHEN** a run was stopped, went on and ended, and a person undoes it
- **THEN** one confirmation puts back every album that it wrote, before and after

#### Scenario: Go on after an undo of the whole run
- **WHEN** a run was stopped, a person undid the whole of it, and opens its page
- **THEN** there is no Go on, the page says that a new comparison and its confirmation is the way, and a post starts nothing

#### Scenario: Go on after an undo of one album
- **WHEN** a run was stopped, a person undid one of its albums, and selects Go on
- **THEN** the page names that album as one that keeps its old tags, and the run writes the others

#### Scenario: One notice
- **WHEN** a run of 703 albums ends with 3 albums put back
- **THEN** there is one notice, which names the run and links to its page, and none for each album

### Requirement: A library folder that Fix tags works in is not lost from under it
While Fix tags writes an album or puts it back, Axis SHALL refuse to remove its library folder or its disk, and SHALL say where each of its files and originals is. A person SHALL always have a way to remove them that removes no file: once the run or the undo was stopped and Axis could not finish after three tries, or once the person says that a disk which is not there is gone for good. While Fix tags holds originals of songs there, the page that removes the folder or the disk SHALL list where they are and say that an undo is no longer possible afterwards, and a removal from a page that did not say so, or that did not list every original that is there now, SHALL be refused. Axis SHALL NOT remove a disk that is there while the disk's record is the only one that says where an original without an end is, and SHALL then name the ways to remove it: to let those originals go on a page that lists each of them and where it is, or to disconnect the disk and remove it as gone for good. Whether a disk that a person calls gone is there SHALL be asked when no album can begin on it any more.

#### Scenario: An album in hand
- **WHEN** Axis ended while it wrote an album, and an administrator asks to remove its library folder
- **THEN** the folder is not removed, and the page lists each song, the temporary name beside it and its original

#### Scenario: Originals held
- **WHEN** an administrator removes a library folder with albums that Fix tags wrote, from the page that lists their originals
- **THEN** every song and every original stays where it is, and the run's page says where the originals are

#### Scenario: A song that another program keeps open
- **WHEN** Axis ended in the middle of a song, another program keeps that song open, and a person stops the run
- **THEN** after three tries the song is left with both of its names, the album's other songs have their originals back, and the library folder can be removed

#### Scenario: Originals added after the page was shown
- **WHEN** a run writes another album in the library folder between the page of its removal and the press
- **THEN** nothing is removed, and the answer names the originals that are there now

#### Scenario: Originals of an album that is no longer in Axis
- **WHEN** a person removes an album from Axis while Fix tags holds its originals, and asks to remove their disk, which is there and can only be read
- **THEN** the disk stays, the page of the originals that Axis keeps lists each of them with its place, and once the person lets them go there the disk can be removed

#### Scenario: A disk that is back
- **WHEN** a person says that a disk is gone for good, and it is there again with an album in hand
- **THEN** the disk and its record of the originals stay

#### Scenario: Undo of a run after one of its library folders was removed
- **WHEN** a run wrote an album in each of two library folders, one folder is removed, and a person undoes the run
- **THEN** the album in the other folder has its old tags again, and the page names the one that stays and why

### Requirement: Undo puts the originals back
Within the recycle period, Undo SHALL put each original back byte for byte, holding leases on both files, after checking by SHA-256 that the file under the song's name is the one Axis wrote and that the recycled original is the one kept, by exchanging the two names in one step, and SHALL exchange them back when another program opened the song during the exchange. After a crash during an undo, Axis SHALL take both leases again and prove both files by their SHA-256 before it records the file, and SHALL put back under the song's name a file that changed since. Its look at whether a file changed since Axis wrote it SHALL take the inode and size as the change, and the times only as a hint, proven by SHA-256. An album's undo SHALL be all or nothing unless a person chooses to put back the files that can be. Once Axis keeps no original of the album, and only then, Undo SHALL make a plan from the values stored before the write, which a person reviews and confirms as any plan of Fix tags, and on which a field changed since Axis wrote it is kept by default; its pages SHALL say that it is the undo by the values and what it does not bring back, and a value that was not stored SHALL be kept and said, never guessed. Such a plan SHALL leave, with the reason, a file whose audio is not the audio that the run wrote, by its SHA-256 where the run stored it and by its length otherwise, and a song that is in another album now. An undo by the values, and the run that it undid, SHALL NOT keep an earlier run, or the rest of the same run, from its own undo; a later run that stands SHALL. Where a later run was undone only in part, the undo of an earlier run SHALL leave, with the reason, each field of each file that the later run wrote and that is not undone there. A person's choice to undo a value that changed since SHALL count for one write of it. Axis SHALL treat the tags of a file as its own writing until no write of any run is left in the file. A file changed since Axis wrote it SHALL NOT be undone byte for byte, and SHALL be listed. Undo SHALL be offered for an album and for a run, a run's undo of an album only when no later run wrote it, and its confirmation SHALL state the bytes it reads and how long it takes.

#### Scenario: Within the period
- **WHEN** a person undoes "Copperfen Nights" a day after its tags were written
- **THEN** each of its files is byte for byte the file it was before, under its name, and Axis's files are in the recycle folder

#### Scenario: A file changed since
- **WHEN** another tagger changed one file of the album after Axis wrote it, and the album is undone
- **THEN** the confirmation lists that file as one that cannot go back, and offers to put back the files that can be; the undo by the values is offered once Axis keeps no original of the album

#### Scenario: Opened during the undo
- **WHEN** another program opens a song for writing while its undo exchanges the names
- **THEN** the names are exchanged back, the program writes into the file under the song's name, and the file's undo is refused with why

#### Scenario: Killed during an undo with a writer waiting
- **WHEN** Axis is killed just after an undo's exchange, while a program waits to write the song it had opened, Axis's file, so that its write goes into Axis's file at the recycle path
- **THEN** the next run takes both leases, finds Axis's file changed, exchanges the two names again so that the program's write is under the song's name, and refuses the file's undo with "Another program opened it during the undo"

#### Scenario: Only the times changed
- **WHEN** a program put a file's modification time back after Axis wrote it, and its bytes are Axis's
- **THEN** the undo proves it by SHA-256 and undoes it byte for byte

#### Scenario: After the period
- **WHEN** a person undoes the album after the recycle period, and changed one title with another tagger since Axis wrote it
- **THEN** a plan shows each field going back to its old value and each removed item coming back, the changed title is kept unless the person chooses its old value, and nothing is written until it is confirmed

#### Scenario: Two runs undone one after the other
- **GIVEN** an album that two runs of Fix tags wrote, with no original kept
- **WHEN** the person undoes the later run by the values
- **THEN** the undo of the earlier run is offered, and brings back its old values; when the undo of the later run is itself undone, the later run comes first again

#### Scenario: A later run undone in part
- **GIVEN** an album whose name was "Old Album", which a first run wrote as "Copperfen Nights", a person changed to "Harbour Demos", and a second run wrote as "Copperfen Nights" again
- **WHEN** the person undoes the second run for the track numbers alone, and then the first run
- **THEN** the plan of the first run's undo leaves the album's name and says that a later run wrote it, and "Harbour Demos" comes back by the undo of the rest of the second run

#### Scenario: The old value is there, and a later run wrote it
- **GIVEN** an album whose name was "Old Album", which a first run wrote as "Copperfen Nights" and a second run as "Old Album" again, and the second run is undone for the track numbers alone
- **WHEN** the person undoes the first run by the values, and then the rest of the second run
- **THEN** the plan of the first run's undo leaves the album's name and says that a later run wrote it; the rest of the second run's undo brings "Copperfen Nights" back; and the first run's write of it still stands, and can be undone

#### Scenario: A changed value that the person keeps
- **GIVEN** two runs that wrote an album, and a name that the person changed after the second run
- **WHEN** the second run is undone by the values, and the person keeps the changed name
- **THEN** the album's page offers the undo of the first run

#### Scenario: Another recording under the same name
- **GIVEN** a song that a run wrote with its audio's sum stored, and another recording of the same length copied over it since
- **WHEN** the run is undone by the values
- **THEN** the plan leaves the file and says that it is not the one that the run wrote

#### Scenario: A later run
- **WHEN** two runs wrote "Copperfen Nights", and a person opens the earlier run's undo
- **THEN** the album's undo there says to undo the later run first

#### Scenario: A whole run
- **WHEN** a person undoes a run of 703 albums within the period
- **THEN** each album of the run is undone as a background job, and the confirmation had named the files that would be left, the bytes it reads and how long it takes

#### Scenario: The album removed
- **WHEN** a person removes "Copperfen Nights" from Axis after Fix tags wrote it
- **THEN** the removal's confirmation says that its Undo goes with it, and it is refused while a run, a put-back or an undo of the album is in progress

### Requirement: Fix tags never converts a tag between versions of ID3v2
Fix tags SHALL leave ID3v1 and APEv2 tags as they are, and say so in each plan; SHALL NOT convert a tag from one version of ID3v2 to another; SHALL give a file without an ID3v2 tag ID3v2.3; and SHALL leave a file with an ID3v2.2 tag as it is. Each plan SHALL count its ID3v2.4 files.

#### Scenario: ID3v1 and APEv2
- **WHEN** an MP3 file with an ID3v1 and an APEv2 tag after its audio is written
- **THEN** both are, in the written file, the bytes they were

#### Scenario: No version converted
- **WHEN** an MP3 file with an ID3v2.4 tag is in a plan
- **THEN** the plan counts it as ID3v2.4, and no write gives it an ID3v2.3 tag

#### Scenario: No ID3v2 tag
- **WHEN** an MP3 file with no ID3v2 tag is written
- **THEN** its new tag is ID3v2.3

#### Scenario: ID3v2.2
- **WHEN** an album holds an MP3 file with an ID3v2.2 tag
- **THEN** the file is left as it is, and counted under its reason

### Requirement: A rename plan brings albums to the naming choice, at a person's word
Axis SHALL rename files and folders in a library only through a rename plan that a person confirmed, while the setting "Rename albums" (`music.rename_albums`), which is its own and off by default, is on and storage is not read-only. Nothing else SHALL start a rename, a write of tags among them. A plan MAY be made while the setting is off, since it only reads. A confirmation SHALL carry the digest of what its page showed, and SHALL confirm nothing when the plan is another by then. The plan SHALL show each file's and folder's path now and after, and SHALL say when most of its folders follow another naming choice than the setting's; its confirmation SHALL name the counts of files and folders, and say that playlists by path lose the renamed songs. Renames SHALL stay within a disk, SHALL be made only on ext2, ext3, ext4, XFS, Btrfs and tmpfs, SHALL be made only by renames that never replace a name (one that differs only in case or in Unicode's form counts as taken), and SHALL be undone by Undo where the old paths are free. A folder SHALL be moved only when no folder below it, at any depth, holds an audio file that is not the album's or another unit of recognition's. A lyrics file named as a song SHALL be renamed with it, and no other file SHALL be renamed. A folder SHALL be removed only when the run emptied it and it holds nothing. Two albums whose folders have each other's names SHALL both be left as they are, and the plan SHALL say so of each.

#### Scenario: The plan
- **WHEN** an administrator makes a rename plan of Bo Sample's albums with the naming choice Artist/Album (Year)/NN - Title
- **THEN** it shows "Bo Sample/Bo Sample -2019- Copperfen Nights/3 - Example Light.mp3" becoming "Bo Sample/Copperfen Nights (2019)/03 - Example Light.mp3", and nothing is renamed until it is confirmed

#### Scenario: Folders named otherwise
- **WHEN** most of the plan's folders are named like Artist/Artist -Year- Album, and the naming choice is another
- **THEN** the plan says so first, with how many folders it would rename

#### Scenario: A taken name
- **WHEN** the new name of a song is taken by another file, or by one that differs from it only in case
- **THEN** the album is left as it is, and the plan names both paths

#### Scenario: A change of case
- **WHEN** a folder "bo sample" is renamed to "Bo Sample" on a disk that folds case
- **THEN** the folder has the new name, and nothing else changed

#### Scenario: Two files numbered wrongly
- **WHEN** the files of tracks 3 and 4 have each other's names
- **THEN** both get their right names, and neither is renamed over the other

#### Scenario: A disk that cannot rename without replacing
- **WHEN** an album's disk does not support renaming without replacing a name
- **THEN** nothing of the album is renamed, and the disk's albums are left out with why

#### Scenario: A FUSE disk
- **WHEN** an album's folder is on a mergerfs pool or a fuse2fs mount
- **THEN** nothing of the album is renamed, with "Axis cannot rename on this disk without the risk of replacing a file"

#### Scenario: A folder with other songs
- **WHEN** an album's folder also holds songs that are not the album's
- **THEN** the folder is not moved, and the album's files are renamed within it

#### Scenario: Another album below the folder
- **WHEN** a folder below an album's folder, two levels down, holds a unit of recognition's of another album
- **THEN** the album's folder is not moved, and the album's files are renamed within it

#### Scenario: Files beside a song
- **WHEN** a song has a lyrics file of the same name, and its folder has a cue sheet that names the songs
- **THEN** the lyrics file is renamed with the song, the cue sheet is not changed, and the plan said that it names the old names

#### Scenario: An emptied folder
- **WHEN** a run moves the only album out of an artist's old folder, and another folder has a hidden file left in it
- **THEN** the emptied folder is removed, and the folder with the hidden file stays

#### Scenario: Another disk
- **WHEN** an album's new folder would be on another disk than its files
- **THEN** the album is left as it is, with "Its new folder is on another disk"

#### Scenario: Undo of a rename
- **WHEN** a person undoes a rename of "Copperfen Nights"
- **THEN** each file and the folder are back under their old paths, where those are free

### Requirement: An album's renames are journalled and put back in reverse
Before the first rename of an album, Axis SHALL record every move of the album, in order, with each file's identity (its inode, size and modification time) and each folder that a move reads or makes as a row of its own. It SHALL take the scan lock at the album's start, without waiting for it, and hold it until the album's record or its put-back ends; while a scan runs, the album SHALL NOT be begun. An error during the album's renames SHALL undo every move made, in reverse order, each without replacing a name, a name that differs only in case or in Unicode's form counting as taken, and SHALL then remove each folder that the run made, when it is empty. When a move of that put-back fails, each file at a temporary name SHALL be moved to its old name or else to its new name, each such move journalled before it is made, and a file that can take neither SHALL stay at its temporary name, named with its path in one notice for the album, which SHALL say when the index loses its record. After a crash or a power cut, the next run SHALL decide each move from where its file is, read in its folder where the folder's own row says the folder now is, and go on in the direction recorded; a file whose inode is at a name that Axis gave it, or was about to, SHALL count as that file whatever its size and time. An error that does not say that a name is absent SHALL make the album wait. A folder that is at neither of its paths SHALL be looked for again, and what was in it SHALL keep its record. A folder SHALL NOT be taken for the album's by its inode number alone, but by the album's own files in it. An album SHALL be recorded as renamed only when every file was found at its new name. While an album is renamed in part, one notice and the run's page SHALL name the album, its folder, and each file's old name and the name that it has; and its library folder, its disk and the album SHALL NOT be removed, nor Music switched off, without a page that says so.

#### Scenario: An error puts the album back
- **WHEN** the disk refuses the new name of the album's fifth file
- **THEN** every file and the folder of the album are back under their old names, and the album says why

#### Scenario: Swapped names put back
- **WHEN** the files of tracks 3 and 4 have each other's names, and the second pass fails at its first move
- **THEN** both files are back under their old names, by their inodes

#### Scenario: A put-back that meets a taken name
- **WHEN** a put-back's move fails because another program took the old name of a file meanwhile
- **THEN** the file is moved to its new name, or stays at its temporary name when that is taken too, and one notice names the album and each such file's path

#### Scenario: A crash during the renames
- **WHEN** Axis stops after the first pass of an album's renames
- **THEN** the next run finishes the second pass, or puts the album back if an error was recorded, and records the album once every file is at one of its names

#### Scenario: The album's folder is away and comes back
- **WHEN** two songs are at temporary names, a person moves the album's folder elsewhere, and later puts it back
- **THEN** the notice names the folder and the songs' temporary names while it is away, nothing else waits for the album, and every song has its old name again after the folder is back

#### Scenario: The album's folder is made again
- **WHEN** the album's folder is gone, and a person makes a folder at its path and moves the same files into it, unchanged
- **THEN** the next look takes that folder for the album's and gives every song its old name; and a folder with copies of the songs is not taken, and nothing in it is renamed

#### Scenario: The album's folder can never be read again
- **WHEN** the disk is online and refuses the album's folder at three looks one after another, after a person stopped the run or it was over
- **THEN** nothing waits for the album any more, and an administrator can remove the album, its library folder or its disk from a page that lists each file's old name and the name that it has; no file is removed or renamed by that

#### Scenario: A program writes into a song during the renames
- **WHEN** a player writes a rating into a song at its new name before the album's record
- **THEN** the song is not called lost, and the album is recorded with the song at its new name

#### Scenario: Two albums that left one folder
- **WHEN** a run moved two albums out of "Unsorted", which was then empty and removed, and a person undoes either of them, or the run
- **THEN** "Unsorted" is made again, and each album that is undone is back in it

#### Scenario: Its library folder is to be removed
- **WHEN** a song is at a temporary name and an administrator asks to remove the library folder
- **THEN** the folder is not removed, and the page lists the song's old name and the name that it has

#### Scenario: A move lost in a power cut
- **WHEN** the database records a move made that the disk did not keep after a power cut
- **THEN** the next run finds the file at its old name, makes that move again and goes on

#### Scenario: A crash after the folder's move
- **WHEN** Axis stops after the album's folder was moved and before the album's record
- **THEN** the next run reads each file in the folder at its new path, finds every file at its new name, and records the album

#### Scenario: A crash in the put-back's last phase
- **WHEN** Axis stops while it moves a file from its temporary name to its new name, after a put-back's move failed
- **THEN** the next run reads that move's row, finds the file at one of the two names, and goes on with the rest of the phase without moving any file again

#### Scenario: A lookalike name at the put-back
- **WHEN** a file's old name is in NFD, and during the renames another program makes a file whose name is the same in NFC
- **THEN** the put-back does not move the file back beside it, and the file goes to its new name or stays at its temporary name, named in the album's notice

#### Scenario: A folder made by the run
- **WHEN** a run made an artist's folder for an album and the album's renames are put back
- **THEN** the folder that the run made is removed once it is empty, and no folder that the run did not make is removed

#### Scenario: A scan at the album's start
- **WHEN** a scan of the disk runs when an album's turn in a rename run comes
- **THEN** the album is not begun, nothing is moved, and the album is tried again later

### Requirement: The database check accounts for the temporary names of Fix tags and of renames
The database check SHALL account for a temporary name of Fix tags by the file row of a write whose temporary name is not yet removed, or whose original Fix tags holds, and for one of a rename by the move of a journal not finished. It SHALL list apart any name of either range that no such row accounts for, as a file that may be a person's only copy, and SHALL remove none. When such a name of the renames' range holds a file whose inode the index records, the check SHALL name the path the index records and SHALL offer to move the file back there, without replacing a name, only while that path is free.

#### Scenario: A write in progress
- **WHEN** the database check runs while a Fix tags file is between its exchange and the removal of its temporary name at its album's end
- **THEN** the temporary name is not listed as a leftover

#### Scenario: A name no row accounts for
- **WHEN** a file is at a temporary name of the renames' range and no unfinished journal accounts for it
- **THEN** the check lists it apart, says that it may be the only copy of a person's song, and removes nothing

#### Scenario: A database restored from before a rename
- **WHEN** the database was restored from a backup taken before a rename, and a file of a rename is at its temporary name, with the inode that the index records for "Bo Sample/Copperfen Nights (2019)/03 - Example Light.mp3"
- **THEN** the check names that path, and offers to move the file back there while the path is free

### Requirement: A retag and a rename are never one step
Axis SHALL NOT rename an album while a write of its tags is not finished, nor before the media servers' notice of its folder after the tags has been sent and has been quiet, and SHALL NOT write an album's tags, nor undo a write of them, while a rename of it is not finished, nor before the media servers' notice of the new names has been sent and has been quiet. After an album's tags are written, and again after it is renamed, Axis SHALL tell the media servers once for each folder that changed: for a rename, the new folder, and the nearest folder above the old one that still exists inside the library folder.

#### Scenario: The rename waits for the retag's rescan
- **WHEN** a person confirms a rename plan of "Copperfen Nights" while the notice of its folder after its tags waits to be sent to Navidrome
- **THEN** the album is renamed only after that notice was sent and quiet

#### Scenario: Tags that a person said yes to go first
- **WHEN** a run of Fix tags has "Copperfen Nights" still to write, and the album's turn in a rename run comes
- **THEN** the album keeps its names until the tags are written, and then until a new plan is confirmed, since its files are others

#### Scenario: Tags after a rename
- **WHEN** Navidrome is still to be told of the new names of "Copperfen Nights", and its turn in a run of Fix tags comes
- **THEN** its tags are written only after that notice was sent and quiet

#### Scenario: Told once for each folder
- **WHEN** an album's 12 files are written and then the album is renamed within its artist's folder
- **THEN** Navidrome is told of the album's folder once after the tags, and of the new folder and the artist's folder once after the rename

### Requirement: A song's rows are kept through Fix tags, a rename and a replacement
A song's `music_file` SHALL keep its id through a write of its tags, a rename and a replacement of its file by hand, and its `library_file` SHALL keep its id through a write of its tags and a rename.

#### Scenario: Through a write of its tags
- **WHEN** "03 - Example Light.mp3" is written by Fix tags
- **THEN** its `music_file` and its `library_file` have the ids they had

#### Scenario: Through a rename
- **WHEN** the song is renamed by a rename plan
- **THEN** its `music_file` and its `library_file` have the ids they had

#### Scenario: Through a replacement
- **WHEN** the album's files are replaced from a grab by hand
- **THEN** the song's `music_file` has the id it had, and names the new file

### Requirement: A person may replace an album's files with a download by hand
For a grab by hand of an album that has every song, whose download the import would take whole, the import's page SHALL offer "Replace this album's files with these", set apart, whose confirmation states that the album's files go to the recycle folder for its period and that the download's songs are filed in their place. Axis SHALL replace an album's files only so: never automatically, never from a search, and never for an album that lacks songs. While an album is being replaced, Rename albums, Fix tags and their undos SHALL wait for it, or leave the album out with the reason when its import waits for a person. The undo of an earlier rename SHALL be refused for an album, with the reason, when none of the files that it renamed is known any more. No song's row SHALL lose its file.

#### Scenario: Replace
- **WHEN** a person grabbed a release of "Copperfen Nights", which has every song, by hand, and confirms Replace this album's files with these
- **THEN** the 12 new songs are filed and named by the naming choice, the 12 old files are in the recycle folder, and the album's songs are the new files

#### Scenario: Not offered
- **WHEN** the download by hand lacks a song of the album's release
- **THEN** the button is not offered, and the page says why

#### Scenario: Never automatic
- **WHEN** a search finds a release of "Copperfen Nights" in a format its profile prefers, and the album has every song
- **THEN** nothing is grabbed for it, and no file of the album is replaced

#### Scenario: An earlier rename is undone
- **WHEN** Rename albums renamed "Copperfen Nights", its MP3 files were then replaced by FLAC files, and a person opens the undo of that run
- **THEN** the page says that none of the files that the run renamed is there any more, nothing is renamed, and the 12 songs have their FLAC files

#### Scenario: The download is gone before the first song is replaced
- **WHEN** Axis stopped after the 12 new files were made ready, and the download is gone at the next start
- **THEN** no file of the album is replaced, the import's page says where the 12 new files are, and it can be dismissed, which leaves them there

### Requirement: Soulseek is a source that a person switches on
Music settings SHALL have two switches for Soulseek through slskd, both off by default: **Search Soulseek** and **Search Soulseek on the schedule**. With the first off, Soulseek SHALL NOT be asked. The searches of the causes `manual` and `list` SHALL ask Soulseek when the first is on, and SHALL count in a person's half of the budget. The searches of the cause `scheduled`, an added or followed album's first search among them, SHALL ask Soulseek only when both are on, and SHALL count in the schedule's half. With the second off, nothing SHALL search Soulseek by itself: only a person's press of Search now or Search by hand SHALL, at that moment. A `retry` search SHALL read the album's kept answer, SHALL never make a new Soulseek search in a person's half, and SHALL ask Soulseek only as a scheduled search may: with both switches on, in the schedule's half and within its caps. An `arrived` search SHALL never ask it. Search now over an album's search that is queued already SHALL make that search a person's. A person's search that could not be sent within 6 hours of the press SHALL be dropped. A grab of a Soulseek release that a search makes, and its listing, SHALL count in the half of the search whose answer held it, and a grab that a person makes by hand SHALL count in a person's half. The answer to a search by hand (`list`) SHALL bring that list up to date, SHALL ask neither Soulseek nor an indexer again, and SHALL grab nothing. The second switch SHALL be shown with the Soulseek network's rule about automated clients and scripts, quoted and linked, and with the words that slskd sends no wishlist search, so that scheduled searches reach the server as ordinary searches. The source SHALL need an slskd client chosen on its card. The first time Search Soulseek is switched on, and when another slskd client is chosen or the chosen one gets another address, base path or key, a page SHALL show the name of the account that slskd is logged in with and ask the person to confirm it; until they do, the switch SHALL stay off and nothing SHALL be sent to the network. Axis SHALL record who confirmed and when, and not the name. Switching either off SHALL make no new search, listing or fetch, SHALL drop queued ones, and SHALL let a fetch in flight be followed to its end and imported.

#### Scenario: A fresh installation
- **WHEN** an administrator adds an slskd client and opens Music settings
- **THEN** both switches are off, and no album's search asks Soulseek

#### Scenario: The account is confirmed first
- **WHEN** an administrator switches Search Soulseek on for the first time, with slskd logged in as "copperfen-sentinel"
- **THEN** a page names "copperfen-sentinel" and asks for a confirmation, the switch is still off and the stand-in slskd records no search, listing or batch, until the administrator presses Use this account

#### Scenario: The client becomes another slskd
- **WHEN** the account is confirmed, and an administrator then saves another address, base path or key for the slskd client
- **THEN** nothing is sent to the slskd at the new address until an administrator confirms the account again

#### Scenario: A retry with the schedule off
- **WHEN** a person's Search now asked Soulseek for an album in January, the album's Usenet download fails in March, Search Soulseek is on and Search Soulseek on the schedule is off
- **THEN** the search of the cause `retry` asks the indexers only, and the stand-in slskd records no new search

#### Scenario: Search now over a queued search
- **WHEN** the schedule's switch is off, an added album's first search is queued, and a person presses Search now on it
- **THEN** that search runs as the person's, and asks Soulseek when the indexers have no release of a preferred format

#### Scenario: A press that could not be sent
- **WHEN** a person presses Search now while slskd is not logged in, and the login is not back within 6 hours
- **THEN** the Soulseek search is dropped, and the album's Search card says so

#### Scenario: A person's search with the schedule off
- **WHEN** Search Soulseek is on, Search Soulseek on the schedule is off, and the scheduled search of a wanted album finds no release of a preferred format at the indexers
- **THEN** Soulseek is not asked; and when a person presses Search now on that album, it is, counted in a person's half

#### Scenario: An added album with the schedule off
- **WHEN** Search Soulseek is on, Search Soulseek on the schedule is off, and a person adds an album
- **THEN** its first search does not ask Soulseek

#### Scenario: A retry after a person's search
- **WHEN** Search Soulseek is on, the schedule's switch is off, a person's Search now asked Soulseek, and the grab of its first folder failed
- **THEN** the search of the cause `retry` takes the next folder of the kept answer, and the fetch counts in a person's half

#### Scenario: The answer to a search
- **WHEN** an album's search of the cause `arrived` runs after Soulseek's answer came
- **THEN** it reads the kept answer, and the stand-in slskd records no new search

#### Scenario: The answer to a search by hand
- **WHEN** a person's Search by hand asked Soulseek and the answer holds a folder of MP3 V0 that passes its checks
- **THEN** the list shows the folder, neither Soulseek nor an indexer is asked again, and nothing is grabbed until the person presses Grab

#### Scenario: Switched off during a fetch
- **WHEN** Search Soulseek is switched off while a fetch from a peer is in flight and another album's Soulseek search is queued
- **THEN** no new search or fetch is made, the queued search is dropped, and the fetch in flight is followed and imported

### Requirement: Soulseek is asked after the indexers, and its answer comes later
Soulseek SHALL be asked for an album only when the indexers found no release of a preferred format. Its search SHALL be a turn of a job of its own queue, and its answer SHALL queue the album's search again (cause `arrived`). While its answer is on its way, at most an hour, the album's search SHALL NOT grab a release of a format that is not preferred, and the album's search SHALL run again when the hour ends without an answer, and at once when the Soulseek search is lost or not made. The wait for the hour's end SHALL NOT delay a search that a person asks for meanwhile, or the search that an answer brings. An album of which MusicBrainz lists no candidate release SHALL NOT be asked of Soulseek. The answer SHALL be kept for the profile's wait plus a day, at most 8 days, and replaced by the album's next answer; while it is kept, the album's searches SHALL take its folders, and the searches of the causes `scheduled` and `retry` SHALL NOT ask Soulseek again. A person's search SHALL ask Soulseek anew, within the budget, when no folder of a preferred format of the kept answer can be taken now. A peer that was offline or could not be reached SHALL NOT count toward the listings of its answer. A queued Soulseek search or fetch whose album no longer needs it, by the same conditions under which Axis searches an album at all, SHALL be dropped before any request. The grab of a queued fetch SHALL stay open while the fetch waits, and a queued fetch SHALL be dropped, with nothing held against its folder or its peer, when the source stops or rests, when its peer banned Axis, rests or could not be reached, when a cap or the day's fetches are used, and after 6 hours in any case; the album's search SHALL then run again and SHALL NOT take a Soulseek folder while the same reason holds. A folder that its listing refused SHALL NOT be taken again from the same answer. In `music.protocol`, Soulseek SHALL come after Usenet and torrent.

#### Scenario: A preferred release at an indexer
- **WHEN** an album's search finds an acceptable MP3 V0 release on a Usenet indexer, for the profile "MP3 first"
- **THEN** Soulseek is not asked, and the release is grabbed

#### Scenario: Only FLAC at the indexers
- **WHEN** an album of the profile "MP3 first", whose wait is over, has only FLAC releases at the indexers, and Soulseek is asked
- **THEN** no FLAC release is grabbed until Soulseek's answer has come or an hour has passed; and when the answer holds a folder of MP3 V0 that passes its checks, that folder is grabbed

#### Scenario: A lost search with a profile without a wait
- **WHEN** an album's profile has no wait, Soulseek is asked, and slskd restarts during the search
- **THEN** the album's search runs again at once, and grabs the indexers' best release

#### Scenario: Search now during the hour
- **WHEN** a person presses Search now for an album ten minutes after its Soulseek search was queued and before its answer came
- **THEN** the search runs at once, and asks Soulseek for no second search

#### Scenario: Equal formats
- **WHEN** a Usenet indexer and Soulseek both have a release of MP3 V0 that the profile ranks equal
- **THEN** the Usenet release is grabbed

#### Scenario: A kept answer
- **WHEN** the schedule searches an album of the profile "MP3 first" again 30 hours after Soulseek's answer
- **THEN** the answer's folders are among its releases, and Soulseek is not asked again

#### Scenario: A kept answer with nothing left to take
- **WHEN** every folder of an album's kept answer is refused or of a peer that cannot be reached, and a person presses Search now
- **THEN** Soulseek is asked anew, and the new answer replaces the old

#### Scenario: A grab waits for its turn
- **WHEN** a Soulseek release is grabbed while two fetches from Soulseek run, and one of them ends an hour later
- **THEN** the album's grab is still open, no other source is searched for the album meanwhile, and the fetch is then sent for that grab

#### Scenario: The source stops while a fetch is queued
- **WHEN** the source stops while an album's fetch is queued, and a Usenet indexer has an acceptable release of the album
- **THEN** the fetch is dropped, nothing is held against its folder or its peer, and the Usenet release is grabbed

#### Scenario: A copy that waits to be recognized
- **WHEN** an album's fetch is queued and a copy of the album arrives in the import folder and waits to be recognized
- **THEN** the fetch is dropped before any request

#### Scenario: A queued search no longer needed
- **WHEN** an album's Soulseek search is queued and the album grabs an indexer's release before its turn
- **THEN** the search is dropped, counted nowhere, and the stand-in slskd records no search of it

### Requirement: Soulseek's requests keep a pace and a budget
Every request that reaches the Soulseek network, a search, a peer's folder listing and the batches of a fetch, SHALL be made by one job with a concurrency of 1, after it counts its use and checks every budget and cap in one transaction that holds the source's row. At most one search SHALL be open at slskd at a time, with at least 30 seconds between the starts of two requests to the network, two batches of one fetch among them, and at least 12 minutes between the starts of two of the schedule's searches. Searches in any 60 minutes, searches in a UTC day and fetches in a UTC day SHALL each have a budget, 10, 100 and 10 by default, that an administrator can lower and SHALL NOT raise above 20, 200 and 20. The schedule SHALL use at most half of each, rounded down. A search SHALL make at most 3 listings, and a UTC day at most 30, of which the schedule SHALL use at most half. The schedule SHALL ask Soulseek at most 3 times for one album, and SHALL take at most 3 Soulseek fetches of one album that failed by a peer's or the folder's fault; after either, only a person's search SHALL ask Soulseek for it. Each use SHALL be recorded before its request, so that a restart forgets none, and SHALL be kept when its album is removed, and a use stamped up to a day ahead of the clock SHALL count. A peer that was offline or could not be reached SHALL cost one of the day's listings and not a fetch, and no folder SHALL be fetched when the listings that may be used are used. Each disc folder that is listed SHALL cost one of the day's listings. After slskd was too busy for a request, every check SHALL be made again before it is asked again. In the 24 hours after a login lost for 5 to 60 minutes is back, or after a person ended a stop, at most half of a day's searches, fetches and listings, and half of the schedule's parts of them, SHALL be made, counted over those 24 hours and not by UTC day. When a person's search has to wait for longer than its 6 hours, the Search card SHALL say when it will be dropped. Five searches in a row with no response at all SHALL rest the source for 24 hours; one search SHALL then be made, and if it has no response either, the source SHALL stop. A query SHALL be written from MusicBrainz's words only, folded to letters, digits and spaces, without words of one character: one query for one search of an album, the first credited artist and the album's core title, or the title alone for a compilation of Various Artists. Each search SHALL send Axis's own limits of answers and files, and SHALL NOT let slskd leave out answers for having few files or a long queue, so that an answer is told from silence; Axis SHALL leave those out itself. Each search SHALL be cancelled 60 seconds after its start, SHALL be read once complete, and SHALL then be deleted at slskd.

#### Scenario: The hour's budget used
- **WHEN** ten searches of Soulseek were made in the last 60 minutes
- **THEN** the next album's search does not ask Soulseek, and its Search card says when Soulseek can be asked again

#### Scenario: A higher budget
- **WHEN** an administrator sets the searches of a day to 300
- **THEN** the setting is refused, saying that 200 is the most

#### Scenario: A restart
- **WHEN** Axis restarts after 49 of the schedule's searches and 10 of a person's today, with the defaults
- **THEN** one more of the schedule's searches is made today and no more, and a person's Search now still asks Soulseek

#### Scenario: An album removed
- **WHEN** ten searches were made in the last 60 minutes and the album of five of them is removed from Music
- **THEN** the ten still count, and a fetch of that album in flight is cancelled and removed from slskd with its folder

#### Scenario: Two albums at once
- **WHEN** two albums' searches both decide to ask Soulseek while the day's budget has one search left
- **THEN** the stand-in slskd records one search, and the other album's Search card says that the budget is used

#### Scenario: The schedule's pace
- **WHEN** the schedule queues Soulseek searches of five albums at once
- **THEN** the stand-in slskd records their searches at least 12 minutes apart

#### Scenario: One album's cap
- **WHEN** the schedule has asked Soulseek 3 times for an album that is still wanted
- **THEN** its next scheduled search does not ask Soulseek, and its Search card says to press Search now to ask again

#### Scenario: The listings' cap
- **WHEN** an answer holds five folders that each need a listing, and the first three listings refuse their folders
- **THEN** no fourth listing is asked for that search

#### Scenario: The schedule's fetches
- **WHEN** the schedule has made 5 fetches today with the defaults
- **THEN** its searches grab no Soulseek release until the next UTC day and may grab another source's, and a person's grab is still made

#### Scenario: The clock set back
- **WHEN** ten searches were made in the last hour and the clock is set back two hours
- **THEN** the ten still count, and no search is made until the clock, as now set, is an hour past the first of them

#### Scenario: Silence
- **WHEN** five Soulseek searches in a row have no response at all
- **THEN** no search, listing or fetch is made for 24 hours, the card says until when, and there is no notice

#### Scenario: Silence after the rest
- **WHEN** the first search after that rest has no response either
- **THEN** the source is stopped, with one notice, and no further search is made until a person switches it on again

#### Scenario: Few songs are not silence
- **WHEN** five searches in a row are each answered only by peers with one song of an album of ten
- **THEN** none has a release, and the source does not rest

#### Scenario: Offline peers
- **WHEN** the peers of three folders of one answer are offline when their batches are sent
- **THEN** the day's fetches used are none, its listings used are three, and the fourth folder of that answer is tried

#### Scenario: A search that never ends
- **WHEN** a search at slskd is still open 60 seconds after it started
- **THEN** Axis cancels it, reads what came, and deletes it at slskd

#### Scenario: The words of a query
- **WHEN** an album is "Copperfen Nights - Deluxe Edition" by Bo Sample
- **THEN** the one query sent is "bo sample copperfen nights", and no query holds a word that begins with "-"

### Requirement: Soulseek stops when slskd's login stays lost
Axis SHALL NOT try to tell a ban of the network from an outage. While slskd is not logged in to Soulseek, Axis SHALL make no request to the network. When slskd's login has been lost for more than 60 minutes, for whatever cause and whatever Axis did before, the source SHALL stop and SHALL stay stopped when the login comes back. When the login is back after 5 to 60 minutes, Axis SHALL wait 10 minutes before its first request and SHALL run at half the day's budget for 24 hours; a second loss of 5 minutes or longer within those 24 hours, or within the 24 hours after a person ended a stop, SHALL stop the source. A login that is back in less than 5 minutes SHALL cost nothing by itself. When the first read of slskd's state after each of 3 of Axis's requests to the network in a row, searches, listings or batches, finds the login lost, all within 6 hours, the source SHALL stop, however short each loss was. A loss SHALL last from the first read that finds slskd not logged in or gives no state to the first that finds it logged in, so that time without an answer and time without a login are one loss; its beginning and what was seen SHALL be stored. Time before Axis's first read, after Axis was not running or the source or its client was switched off, SHALL NOT count; a loss in which slskd was seen not logged in SHALL go on over such a time, and one in which it only did not answer SHALL begin anew. A third peer that bans Axis within 30 days, since the last stop for bans that a person ended, SHALL stop the source. Axis SHALL read slskd's state once a minute while the source is on and before each request to the network. When the login is lost while only some batches of a fetch are sent, those SHALL be cancelled and removed, and the fetch SHALL fail as slskd's.

A stop SHALL make no search, listing or batch, SHALL survive a restart of Axis, and SHALL NOT end by itself. It SHALL make one notice, which links to the stop's page. While the source is stopped, its card SHALL keep Save, the choice of the client, the budget and the switches, and a person SHALL be able to switch the source off, which ends the notice; switching it on after that SHALL lead to the stop's page. The source SHALL ask Soulseek again only when Try the connection passes with slskd logged in and a person then presses Switch Soulseek on again on that page, which SHALL clear the recorded loss and the run of silent searches. The page SHALL say what was seen and since when, that slskd did not answer, that it lost its login, or that the connection was lost after each of Axis's last three requests, that Axis cannot tell a ban from an outage, what slskd's state says of it (waiting for its VPN, trying again and when, or not trying), that slskd itself keeps trying to log in and how to disconnect it, and what Axis did in the 24 hours before. After a person ended a stop, Axis SHALL wait 10 minutes and SHALL run at half the day's budget for 24 hours. A 429 SHALL be asked again at most twice, 30 seconds apart, and SHALL NOT be counted or be a notice.

#### Scenario: A short loss
- **WHEN** slskd loses its login at 12:00 and is logged in again at 12:40, with the default budget
- **THEN** no request is made before 12:50, the source is not stopped, there is no notice, and from 12:40 to 12:40 the next day at most 50 searches are made, at most 25 of them the schedule's

#### Scenario: A long loss, hours after Axis's last search
- **WHEN** Axis's last request to the network was at 09:48, slskd loses its login at 12:00, and it is still lost at 13:02
- **THEN** the source is stopped, one notice links to the stop's page, and the page says since when the login was lost and that Axis cannot tell a ban from an outage

#### Scenario: Three days without a login
- **WHEN** slskd's login is lost from Tuesday noon to Friday noon, with 300 albums wanted and both switches on
- **THEN** the stand-in records no search, listing or batch from Tuesday noon on, and none after Friday noon either, until a person presses Switch Soulseek on again; and in the 24 hours after that press the schedule makes at most 25 searches in all

#### Scenario: Lost after each request
- **WHEN** slskd's login is found lost after three of Axis's requests in a row within 6 hours, and is back after two minutes each time
- **THEN** the source is stopped at the third, and the stop's page says that the connection was lost after each of Axis's last three requests

#### Scenario: Short losses beside Axis's requests
- **WHEN** slskd's login is lost for two minutes three times in 6 hours, and is there at the first read after each of Axis's requests
- **THEN** the source is not stopped, and the budget is whole

#### Scenario: Lost twice
- **WHEN** slskd's login is lost for ten minutes, is back, and is lost again 20 hours later
- **THEN** the source is stopped once the second loss has lasted 5 minutes

#### Scenario: Lost again two days later
- **WHEN** slskd's login is lost for ten minutes, is back, and is lost for ten minutes again 48 hours later
- **THEN** the source is not stopped, and the day's budget is half for 24 hours after each

#### Scenario: slskd's own restart
- **WHEN** slskd restarts, and Axis reads it not logged in once and logged in a minute later
- **THEN** it costs nothing: the source is not stopped, the budget is whole, and a second such restart the same evening changes nothing either

#### Scenario: slskd does not answer
- **WHEN** slskd has not answered any read for 61 minutes
- **THEN** the source is stopped, the client's own notice is the only one, and when slskd answers again the notice of Soulseek is made and its page says that slskd did not answer

#### Scenario: No answer, then no login
- **WHEN** slskd does not answer for 55 minutes and then answers for 55 minutes that it is not logged in
- **THEN** the source is stopped when the two together pass 60 minutes

#### Scenario: The server off overnight
- **WHEN** Axis and slskd are both off for 8 hours, and Axis starts 2 minutes before slskd
- **THEN** there is no loss, and the source is not stopped

#### Scenario: Lost soon after the press
- **WHEN** a person switched Soulseek on again after a stop, and 20 hours later slskd's login is lost for ten minutes
- **THEN** the source is stopped

#### Scenario: The press within the minute
- **WHEN** slskd's login is back after two hours and a person presses Switch Soulseek on again before Axis's next read
- **THEN** the source is on, and the next read stops nothing

#### Scenario: Partly sent
- **WHEN** slskd's login is lost after the first of three discs' batches was sent
- **THEN** that batch is cancelled and removed, the fetch fails as slskd's, and nothing is held against the peer

#### Scenario: A loss over a restart of Axis
- **WHEN** Axis reads slskd as not logged in, is stopped for two hours, and finds slskd logged in when it starts
- **THEN** the source is stopped

#### Scenario: slskd waits for its VPN
- **WHEN** slskd's state says that its watchdog waits for the VPN
- **THEN** the card and the stop's page say so, and the 60 minutes count as for any loss

#### Scenario: Three peers ban Axis
- **WHEN** a third peer bans Axis within 30 days, and an administrator then ends the stop on the stop's page
- **THEN** the source was stopped by the third ban, and is not stopped again by those three

#### Scenario: The stop needs a person
- **WHEN** the source is stopped, an administrator switches it off, switches it on, which opens the stop's page, and then Try the connection passes
- **THEN** nothing is sent until the administrator presses Switch Soulseek on again on the stop's page, which lists Axis's searches before the stop with their times

#### Scenario: Another slskd while stopped
- **WHEN** the source is stopped because its slskd is gone, and an administrator chooses another slskd client on the card and presses Save
- **THEN** the choice is saved, the account's page asks to confirm the account, and the source is still stopped until Switch Soulseek on again is pressed

#### Scenario: A restart keeps the stop
- **WHEN** Axis restarts while Soulseek is stopped
- **THEN** Soulseek is still stopped, and its notice stands

#### Scenario: Busy
- **WHEN** slskd answers 429 three times in a row to one search
- **THEN** that search waits 15 minutes, it is not counted, and there is no notice

#### Scenario: Busy at a batch
- **WHEN** slskd answers 429 three times in a row to a batch
- **THEN** the grab stays open, the fetch is sent after 15 minutes, and nothing is held; it is counted as a fetch only when an earlier disc was asked for

#### Scenario: Switched off while slskd is busy
- **WHEN** slskd answers 429 to a batch, and a person switches Soulseek off before it is asked again
- **THEN** the batch is not asked for again

### Requirement: A peer that bans Axis is left alone, and a peer at its limit is asked later
When a peer refuses a file of Axis's with a ban's words (words that begin with `Banned`, or `Blocked country`), Axis SHALL put the folder on the album's blocklist with no end and SHALL NOT use any answer of that peer's or ask it for any listing or file until a person allows it again on the Soulseek card, after a confirmation page that says when and with what words it banned the account. A limit's words (words that begin with `Too many ` or `User limit of `, `Overwhelmed with requests; try again later.`, `Pending shutdown.` or `Queued`) SHALL NOT be taken as a refusal: the peer SHALL rest 24 hours, or 7 days when the words end `this week`, and the folder SHALL be held no longer than the peer rests. Any other words, `File not shared.`, `File read error.`, `Remote file error`, `Disallowed extension`, `Cancelled`, `Complete` and words that Axis does not know among them, SHALL be the peer's failure. Only bans SHALL count toward stopping the source. A leading "Transfer rejected: " SHALL be removed before the words are compared.

#### Scenario: Banned
- **WHEN** a peer rejects Axis's file with "Transfer rejected: Banned"
- **THEN** the folder is on the album's blocklist with no end, the peer's folders in every later answer are listed as such and not grabbed, and the card lists the peer with Allow again

#### Scenario: A limit
- **WHEN** a peer rejects Axis's file with "Too many megabytes"
- **THEN** the peer rests 24 hours, has not banned Axis, and its folder may be grabbed again after that

#### Scenario: Three weekly limits
- **WHEN** three peers in one month reject Axis's files with "Too many files this week"
- **THEN** each rests 7 days, and the source is not stopped

#### Scenario: Words Axis does not know
- **WHEN** a peer rejects Axis's file with "Come back on Sunday"
- **THEN** it is the peer's failure: the peer rests 24 hours, the folder is on the album's blocklist for 7 days, and nothing counts toward stopping the source

#### Scenario: Allowed again
- **WHEN** an administrator presses Allow again for a peer that banned Axis and confirms
- **THEN** the peer's folders may be grabbed again, and History records who allowed it

### Requirement: A peer's folder is a release only when it passes the checks
The answers SHALL be grouped by peer and folder, with the disc folders of one parent joined, at most 6. A file's name SHALL be split by Axis's rules, and a folder with an audio file whose name has an empty, `.` or `..` segment, a separator inside a segment, a control or bidirectional character, text that is not UTF-8, or a segment over 200 bytes SHALL be refused whole. A folder SHALL be refused when two of its audio files have one full name, or two in one folder have names equal after case folding and Unicode normalization; when two of its discs read as one number, or audio files sit beside its disc folders. Audio files SHALL be told by the extension of their name, never by the peer's word for it, and only audio files SHALL be fetched. A folder SHALL be refused when it has no audio file or more than 200, a locked audio file, one of 0 bytes or over 2 GiB, two formats, a number of files or lengths that no candidate release of the album takes by the import's assignment and thresholds, or a size that fails the profile's checks or the lowest rate the profile takes. A profile's refused words SHALL be matched against the release's own folder name only, never the peer's user name. A peer's free slot, queue and speed SHALL only order releases that are otherwise equal, and SHALL be shown as what the peer says. Only the best folder of each peer SHALL be kept, and a peer whose answer lists more than 2,000 files SHALL be left out.

#### Scenario: A hostile name
- **WHEN** a peer's answer lists a folder in which one file is named `Music\Bo Sample\..\..\evil.mp3`
- **THEN** that folder is not a release, and nothing of it is fetched

#### Scenario: Names that land on one name
- **WHEN** a folder holds "01 Copperfen.mp3" and "01 copperfen.mp3"
- **THEN** it is not a release, and slskd is not asked for it

#### Scenario: Two discs of one number
- **WHEN** a peer's folder "Copperfen Nights" holds the disc folders "CD1" and "CD 1 (Bonus)"
- **THEN** it is not a release

#### Scenario: Mixed formats
- **WHEN** a folder holds FLAC files and MP3 files of one album
- **THEN** it is not a release

#### Scenario: A V0 album with a quiet song
- **WHEN** a folder of MP3 files of mean 247 kbit/s holds one song of 205 kbit/s and one of 312
- **THEN** it is a release of one format, MP3 V0

#### Scenario: A track short
- **WHEN** a folder holds 9 audio files, and its listing the same 9, for an album that has none of its songs and whose releases all have 10 tracks
- **THEN** it is not a release

#### Scenario: A locked file
- **WHEN** a folder that fits the album lists one of its audio files as locked
- **THEN** it is not a release

#### Scenario: Too large a file
- **WHEN** a folder holds an audio file of 2 GiB and one byte
- **THEN** it is not a release

#### Scenario: Seven discs
- **WHEN** a peer's answer lists seven disc folders of one parent
- **THEN** they are not a release

#### Scenario: Two disc folders
- **WHEN** a peer's answer lists "Copperfen Nights\CD1" and "Copperfen Nights\CD2" with the tracks of a release of two media
- **THEN** they are one release of two discs

#### Scenario: One folder for each peer
- **WHEN** one peer's answer holds two folders that both fit the album, of MP3 V0 and of FLAC
- **THEN** only the folder that ranks better for the profile is a release

#### Scenario: A user name with a refused word
- **WHEN** a peer named "Live Bootlegs" has a folder "Bo Sample - Copperfen Nights" that fits, and the profile refuses the word "live"
- **THEN** the folder is a release

#### Scenario: A free slot between equals
- **WHEN** two peers have folders of MP3 V0 that fit equally, and only one says it has a free slot
- **THEN** that one ranks first, and the page shows the slot under "the peer says"

### Requirement: A Soulseek folder's format comes from its files and their sizes
A folder's format SHALL come from the extension of its files' names and, for MP3, from its rate by size: 8 times its total size in bytes over the total length in seconds of the MusicBrainz tracks it was fitted to, over 1,000. A peer's stated bitrate SHALL be used only when every file states one and their mean lies from the rate by size less 40 to the rate by size, and SHALL never raise a class. A folder whose files are all stated variable SHALL NOT be MP3 320. An album SHALL be judged once, by one rate over all its MP3 files, and differing bitrates among them SHALL NOT refuse a folder or an import. The classes SHALL be those of one function shared by the search, the import and the recognition of files on disk: MP3 320 from 310 kbit/s, MP3 V0 from 220, and MP3 below. The import SHALL judge a Soulseek download by what its files are, as its probe reads them (for MP3, by the mean of their audio rates weighted by their lengths), and never by a peer's claim. It SHALL refuse files of a lesser format than the folder was grabbed for when the album's profile ranks that format lower or does not take it, whether the profile's wait is over or not, unless a person set the profile aside at the grab. That refusal SHALL NOT put the folder on the blocklist, count as a failure or hold anything against its peer. The folder SHALL be ranked by what its files are from then on, never better than it is offered, and the album's search SHALL go on, and SHALL take the folder when it is the best that the profile takes. A download from Usenet or a torrent SHALL NOT be checked so.

#### Scenario: V0 from a client that states no VBR flag
- **WHEN** a folder of 12 MP3 files totals 86,880,000 bytes for MusicBrainz tracks of 2,700 seconds, and its peer states 256 kbit/s, or nothing, or 128, for each
- **THEN** its format is MP3 V0, preferred by "MP3 first"

#### Scenario: 128 kbit/s claimed as 320
- **WHEN** a folder of 12 MP3 files totals 43,680,000 bytes for MusicBrainz tracks of 2,700 seconds, and its peer states 320 kbit/s
- **THEN** it is not a release for "MP3 first", and Search by hand gives the reason with both rates

#### Scenario: The import and the search agree
- **WHEN** a folder's rate by size is 221 kbit/s and the import's probe reads 221 kbit/s for its files
- **THEN** the search ranks it as MP3 V0 and the import files it as MP3 V0

#### Scenario: Below the format it was grabbed for
- **WHEN** a folder grabbed as MP3 V0 holds files that the import's probe reads at a mean of 190 kbit/s, for "MP3 first", which still waits for a preferred format
- **THEN** the import refuses it, the folder is not on the album's blocklist, and waits as a release of MP3 at 190 kbit/s does

#### Scenario: Below the format, and a better folder beside it
- **WHEN** the wait of "MP3 first" is over, a folder grabbed as MP3 V0 holds files of 160 kbit/s, and another person offers a folder of MP3 V0
- **THEN** the import does not file the first, and the search that follows takes the other

#### Scenario: Below the format, and no other folder
- **WHEN** a folder grabbed as FLAC 24-bit holds files of 16 bits, for a profile that prefers FLAC 24-bit and accepts FLAC, and no one else has the album
- **THEN** the folder is taken again as FLAC and filed once the profile's wait is over, with no press of a person's

#### Scenario: One song below the class
- **WHEN** a folder grabbed as MP3 V0 holds files of a mean of 247 kbit/s, one of them at 205
- **THEN** the import takes the album

### Requirement: A fetch from a peer has limits, and whose fault a failure is decides what follows
At most 2 fetches from Soulseek SHALL run at once, never two from one peer, checked in the job's turn. A fetch SHALL be cancelled when no byte of it has come for `music.soulseek_queue_minutes` (120 by default, from 15 to 720) while its unfinished transfers are all queued at the peer, when a transfer in progress has not grown for 10 minutes, or 12 hours after it was sent. Time in slskd's own queue SHALL NOT be the peer's fault. Axis SHALL record each cancel of its own before sending it, and a cancel it did not record SHALL be held against no peer. Axis SHALL NOT ask again for a file that slskd gave up on. A failure of the peer SHALL put the folder on the album's blocklist for `music.soulseek_retry_days` (7 by default, from 1 to 90), and with no end the second time, and SHALL rest the peer for 24 hours, or for the retry days after its third failure within 30 days. A failure of no one, or a cancel Axis did not make, SHALL hold nothing, but a folder failing so twice within 30 days SHALL go on the blocklist for the retry days. A failure of slskd or of Axis's own setup SHALL hold nothing against the folder, the peer or the album, and SHALL be counted as a fetch only when files were asked of the peer. A request that slskd refuses as such (400) SHALL count as a failure of slskd, and SHALL put its folder on the blocklist for the retry days and never without an end. After three fetches in a row that slskd failed, or one fault of the setup, no fetch SHALL be sent for an hour, and a folder that slskd failed twice within 24 hours SHALL be passed over until they are over. A peer that is offline or cannot be reached, at the listing or at the send, SHALL be passed over and not asked for an hour, with no fault. The next release SHALL then be taken, except after a failed grab by hand, which no search follows.

#### Scenario: A long queue at the peer
- **WHEN** a peer queues Axis's files and sends no byte for 120 minutes
- **THEN** the fetch is cancelled, the folder is on the album's blocklist for 7 days, the peer is not asked for 24 hours, and the album's next release is grabbed

#### Scenario: slskd's own queue
- **WHEN** a fetch's transfers stay queued locally at slskd for three hours, then move and succeed
- **THEN** the fetch is not cancelled, and nothing is held against the peer

#### Scenario: A stall
- **WHEN** a transfer in progress has not grown for 10 minutes
- **THEN** the fetch is cancelled as its peer's failure

#### Scenario: A person's cancel
- **WHEN** a person cancels one of Axis's transfers in slskd's page
- **THEN** the fetch fails, the peer does not rest, and the folder is not on the blocklist

#### Scenario: A peer that cannot be reached
- **WHEN** the stand-in slskd answers 500 to a folder's listing, or 500 to a batch that then has no transfer
- **THEN** the next release is taken, the peer is not asked for an hour, and nothing is on the blocklist

#### Scenario: A second failure of the peer
- **WHEN** a folder whose blocklist entry for its peer's failure has ended fails again for its peer's fault
- **THEN** it is on the album's blocklist with no end

#### Scenario: slskd's failure twice
- **WHEN** fetches of one folder fail twice within 24 hours because slskd restarted
- **THEN** the folder is passed over until the 24 hours are over, and is not on the album's blocklist

#### Scenario: slskd fails three times
- **WHEN** slskd fails three fetches in a row
- **THEN** no Soulseek folder is grabbed or fetched for an hour, one fetch is then made, and the album's 3 are as they were

#### Scenario: slskd refuses every request
- **WHEN** slskd answers 400 to each batch, and six people offer the album
- **THEN** three folders are asked for and then none for an hour, and the entry of each on the blocklist ends after the retry days

#### Scenario: A path mapping that leads nowhere
- **WHEN** a fetch's turn finds that slskd's folder is not where the client's path mapping says
- **THEN** the fetch waits, slskd is asked again after an hour, the client's row says what is wrong, and nothing is counted or held

#### Scenario: Another program's fetch
- **WHEN** slskd refuses a batch's file as already in progress from that peer
- **THEN** Axis cancels what it queued, takes the next release, and holds nothing against the peer or the folder

#### Scenario: A grab by hand fails
- **WHEN** a folder that a person grabbed from Search by hand fails for its peer's fault
- **THEN** nothing else is grabbed, and History says that the next release is chosen by hand too

#### Scenario: Never two from one peer
- **WHEN** two albums grab folders of one peer at once
- **THEN** the second fetch waits until the first ends

#### Scenario: The blocklist's end
- **WHEN** 7 days have passed since a folder was blocklisted for its peer's failure
- **THEN** the folder may be grabbed again

### Requirement: Nothing from Soulseek is believed until the import has checked it
A complete Soulseek download SHALL be imported by the run of an album of stage 1c: its files probed in the sandbox, their codecs checked against their extensions, matched to a release by their tags and lengths, and held or refused as any download's, with the one check of a format below the one it was grabbed for. Any other refusal SHALL blocklist the folder as any refused release is, with no end. The finished download of an album that was removed SHALL be removed with its files only when no import had to do with it: when an import of it placed a file, ran, ended or has an album, or a person acted on it, every file SHALL stay, and the Downloads page SHALL say so when no album has it.

#### Scenario: Another file of the same size
- **WHEN** a peer sends, for a file named as a song, a file of the listed size that is not audio
- **THEN** the import refuses it as any download's, and the folder is blocklisted

#### Scenario: A link in Axis's folder
- **WHEN** a link to a file outside Axis's folder is in a download's folder
- **THEN** the import does not follow it, and the file it names is not imported

### Requirement: What Axis keeps of Soulseek's answers is bounded
An answer of a search SHALL be read whole within the download connection's bound, by the bounded JSON reader, and an answer over it SHALL spend that search only and SHALL NOT count toward the client's Failing state. Of a readable answer, only the folders that became releases SHALL be stored, at most 10 for one search and 128 KiB of their text, each text only after it passed the rules of names; refused folders SHALL be kept as counts by reason.

#### Scenario: Many folders
- **WHEN** an answer holds 40 folders that pass the checks
- **THEN** the 10 that rank best are stored, and the Search card counts the rest

#### Scenario: An answer too large
- **WHEN** the stand-in slskd's answer of a search is over 8 MiB
- **THEN** the search is counted, nothing of it is stored, the Search card says that the answer was too large to read, and the client is not Failing

### Requirement: Axis changes nothing of slskd's
Axis SHALL NOT change slskd's options, shares, rooms, messages or users, SHALL NOT read its events, conversations or rooms, and SHALL NOT connect slskd to the Soulseek server or disconnect it. Of slskd's state, Axis SHALL keep only its version, whether it is connected and logged in or trying to be, what its connection watchdog says, and its share counts. It SHALL show the account's name only on the page that asks a person to confirm it, and SHALL NOT store or log it, and SHALL NOT store, log or show the VPN's address. The only change to slskd's list that Axis's requests cause beyond its own transfers SHALL be slskd's own rule that a new request of a file marks earlier records of it removed, and the guide SHALL say so. The Soulseek card SHALL show slskd's share counts, read-only. The guide page SHALL say that the network expects its users to share, that some peers limit or refuse those who share nothing, and that sharing is the person's own choice in slskd.

#### Scenario: A whole stage's calls
- **WHEN** every test of the stage has run against the stand-in slskd
- **THEN** the stand-in recorded no request outside the calls of `design.md` section 15

#### Scenario: What the state holds
- **WHEN** the stand-in slskd's state holds the account name "copperfen-sentinel" and the VPN address 192.0.2.77
- **THEN** neither appears in any row of the database, log line, job or page after the stage's tests, but for the account's name on the page that asks to confirm it

#### Scenario: The share counts
- **WHEN** slskd's state says that it shares 0 folders and 0 files
- **THEN** the Soulseek card says so, with the words that some peers limit or refuse users who share nothing, and has no control that changes them

#### Scenario: The guide's words on sharing
- **WHEN** the guide page "Get music from Soulseek" is checked by the documents check
- **THEN** it says that the network expects its users to share and that sharing is chosen in slskd's own configuration

### Requirement: Soulseek has one notice
Soulseek SHALL have one notice, for administrators, while the source is stopped: it SHALL name Soulseek, say why it stopped, as it was seen, and since when, and link to the stop's page, where a person switches the source on again. It SHALL end when they do, or when the source is switched off. While slskd does not answer, it SHALL NOT be made, since the client's own notice says so. A fetch that failed, a peer that rests or banned Axis, a budget or a cap used, a search that found nothing, five silent searches and the day's rest, a login lost for 60 minutes or less, a queued fetch that was dropped and slskd's restart SHALL NOT be notices; History and the card SHALL say them.

#### Scenario: Ten failed fetches
- **WHEN** ten fetches from Soulseek fail in a day for their peers' reasons
- **THEN** there is no notice, and History names each with whose fault it was

#### Scenario: Stopped with nothing waiting
- **WHEN** slskd answers, its login has been lost for more than 60 minutes, no Soulseek search is queued and no fetch is in flight
- **THEN** there is one notice, linking to the stop's page

#### Scenario: Logged in again after a stop
- **WHEN** slskd logs in to Soulseek again while the source is stopped
- **THEN** the notice stands, and the stop's page says since when slskd is logged in

### Requirement: A Soulseek release may be part of a folder
The description of a Soulseek release SHALL list the files to fetch, each with the track it was fitted to, so that a release may be part of one peer's folder. Stage 8 SHALL grab whole folders only; the kind SHALL fetch exactly the files that a description lists.

#### Scenario: Two files of a folder
- **WHEN** the kind is given a description of two files of a folder of twelve
- **THEN** slskd is asked for those two files only, in one batch

### Requirement: Phone apps reach Axis on a listener of their own, off by default
Axis SHALL answer the Subsonic API on a listener of its own, set by `server.subsonic_listen_port` and `server.subsonic_listen_host`, which is off while the port is 0, as it is by default. The listener SHALL answer `/rest/<name>` and `/rest/<name>.view`, where the name is 1 to 64 letters and digits, SHALL answer GET and HEAD of `/` with 200, an empty body and no header that names Axis, reading no credential, and SHALL answer any other path with 404 and no body. The daemon SHALL refuse to start, saying why, when the port is the main, the portal or the automation API's port. The listener SHALL read no cookie and no `Authorization` header and SHALL send no header of cross-origin access. On the main listener, every path under `/rest/` SHALL answer, without reading a credential, one and the same envelope of error 0, whether the listener is on or off, that says that phone apps do not connect at this address and that the address for them is on the account page, and that names no port and no setting.

#### Scenario: Off by default
- **WHEN** Axis starts with no `server.subsonic_listen_port`
- **THEN** nothing listens for phone apps, and `/rest/ping.view` on the main listener answers an envelope of error 0 that says phone apps do not connect there

#### Scenario: A port already taken
- **WHEN** `server.subsonic_listen_port` is the automation API's port
- **THEN** the daemon does not start, and its log names both settings

#### Scenario: Pointing the way
- **WHEN** the listener is on port 7803 and an app sends `/rest/ping.view?f=json` to the main listener
- **THEN** the answer is a JSON envelope of error 0 that sends the person to their account page and holds neither `7803` nor `server.subsonic_listen_port`

#### Scenario: The address as it was typed
- **WHEN** an app on the home network asks for `/` of the listener with no credential, before it signs in
- **THEN** the answer is 200 with no body, and nothing in it names Axis

#### Scenario: Not a method
- **WHEN** a request to the listener asks `/rest/../account` or `/index.html`
- **THEN** it is answered 404 with no body

### Requirement: The listener answers the home network and a VPN only
The app key SHALL be what protects the listener; the rule about addresses SHALL be a second layer that refuses when in doubt. The listener SHALL answer a request only when its client address is loopback, of RFC 1918 or an IPv6 unique local address, or of a network that an administrator lists in `server.subsonic_allow_networks`, and SHALL refuse any other, shared address space (100.64.0.0/10) and link-local addresses among them, with HTTP 403, before any credential is read and without counting toward the throttle. The list SHALL hold at most 16 networks, none wider than a /48 for IPv6 or a /16 for IPv4 except 100.64.0.0/10 itself, and no link-local network. The client address SHALL be the connection's, or the one that a proxy listed in `server.trusted_proxies` passes in `X-Forwarded-For`. The listener SHALL refuse in the same way a request with a forwarding header (`X-Forwarded-For`, `Forwarded`, `X-Real-IP`, `CF-Connecting-IP` or `True-Client-IP`) from a peer that is not listed. From a listed proxy it SHALL read all lines of `X-Forwarded-For` as one list, and all lines of `Forwarded` as another, and SHALL refuse a request without `X-Forwarded-For`; with any of these headers that cannot be read whole as addresses, or with more than 32 in a list; with `X-Real-IP`, `CF-Connecting-IP` or `True-Client-IP` given twice, or naming an address that `X-Forwarded-For` does not; with a `Forwarded` whose last address is not the last of `X-Forwarded-For`; and with any address, in any of them, that the listener does not answer. It SHALL refuse the request portal's addresses (`server.portal_peers`) before anything else.

#### Scenario: A public address
- **WHEN** a request reaches the listener from 203.0.113.9 with a valid app key
- **THEN** it is answered 403 with an envelope that says Axis answers phone apps on the home network only, and the key's last use is not changed

#### Scenario: A forged forward
- **WHEN** a peer that is not a trusted proxy, at 203.0.113.9, sends `X-Forwarded-For: 192.168.1.20`
- **THEN** the request is refused with 403

#### Scenario: A reverse proxy that is not listed
- **WHEN** a reverse proxy at 192.168.1.5, which `server.trusted_proxies` does not list, passes a request with `X-Forwarded-For: 203.0.113.9` and a valid app key
- **THEN** it is answered 403 with an envelope that says to list the proxy, and the key is not looked at

#### Scenario: A proxy that does not say who asks
- **WHEN** a trusted proxy passes a request without `X-Forwarded-For`
- **THEN** it is answered 403, and not taken as the proxy's own

#### Scenario: A tunnel that the reverse proxy trusts
- **WHEN** a tunnel's public address is kept by the household's proxy, which trusts the tunnel, so that a request arrives with `X-Forwarded-For: 203.0.113.9, 10.8.0.2`
- **THEN** it is answered 403, although the last address is of the home network

#### Scenario: A tunnel that the reverse proxy does not trust
- **WHEN** the household's proxy, as Traefik does by default, removes what the tunnel at 10.8.0.2 sent and passes only `X-Forwarded-For: 10.8.0.2`
- **THEN** Axis cannot tell the request from one of the home network and reads its credential, and without an active app key it is answered error 40 or 44

#### Scenario: The header given twice
- **WHEN** a trusted proxy passes a request with one line `X-Forwarded-For: 203.0.113.9` and a second line `X-Forwarded-For: 192.168.1.20`
- **THEN** it is answered 403

#### Scenario: The other header names a stranger
- **WHEN** a trusted proxy passes a request with `X-Forwarded-For: 192.168.1.20` and `Forwarded: for=203.0.113.9`, or a `Forwarded` whose `for` is `unknown`
- **THEN** it is answered 403

#### Scenario: Headers that disagree
- **WHEN** a trusted proxy passes a request with `X-Forwarded-For: 192.168.1.20` and `X-Real-IP: 10.8.0.2`
- **THEN** it is answered 403

#### Scenario: An address of Tailscale's
- **WHEN** a request reaches the listener from an address of 100.64.0.0/10
- **THEN** it is answered 403, and once an administrator has added 100.64.0.0/10 it is answered as one of the home network

#### Scenario: A link-local address
- **WHEN** a request reaches the listener from an address of fe80::/10, with `server.portal_peers` set or not
- **THEN** it is answered 403

#### Scenario: The portal's address
- **WHEN** a request reaches the listener from an address of `server.portal_peers`
- **THEN** it is answered 403, whatever key it carries

#### Scenario: A home network of public IPv6 addresses
- **WHEN** an administrator lists `2001:db8:5::/64` in `server.subsonic_allow_networks` and a phone at `2001:db8:5::20` sends a valid key
- **THEN** the request is answered

#### Scenario: Through a trusted proxy
- **WHEN** a trusted proxy at 192.168.1.5 passes a request whose `X-Forwarded-For` ends with 10.8.0.2, an address of a VPN
- **THEN** the request is answered, and 10.8.0.2 is recorded as the key's last address

### Requirement: The settings page says when only the app key protects
The card Phone apps on Music settings SHALL always say that in some container setups Axis cannot see where a request comes from, and that then only the app key protects. When at least 10 requests came since the daemon started and the last 10 all came from the container's default gateway, from one of the daemon's own addresses other than loopback, or from a trusted proxy's own address given as the client, the card SHALL say so in a standing line until a request comes from another address; the listener SHALL refuse nothing for it. The card SHALL list the client addresses of the last 10 requests and the networks added, SHALL say with any of 100.64.0.0/10 among them that an internet provider may give such addresses to its other customers, and SHALL tell a person how to check from a phone on mobile data that the address does not answer. `music.app_address` SHALL be an `http` or `https` address of at most 500 bytes with a host and without a user name, a query or a fragment.

#### Scenario: A runtime that hides the client
- **WHEN** 10 requests in a row reach the listener from the container's default gateway
- **THEN** each is answered by its key, and the card says that Axis cannot see who asks and that only the app key protects

#### Scenario: Real addresses
- **WHEN** one of the last 10 requests came from 192.168.1.20
- **THEN** the standing line is not shown, and the sentence about container setups still is

#### Scenario: An address with a password in it
- **WHEN** an administrator sets `music.app_address` to `https://ann:x@music.home.example.org/`
- **THEN** it is refused, and the setting stays as it was

### Requirement: An app key is made for one account and one app, shown once, and stored as a hash
A person who may listen to music SHALL be able to make an app key on the account page, in the card Phone apps, with a name of 1 to 32 characters of lower-case letters, digits and `-` that starts with a letter and is unique among the account's active keys. Axis SHALL make the key from 16 random bytes as `axisapp_` followed by 26 characters of lower-case base32, SHALL show it once with the address and the user name an app needs, and SHALL store only its SHA-256. The page SHALL say never to type the Axis password into an app, and why. A key's last use SHALL be written at most once a minute. An account SHALL have at most 10 active keys. The card SHALL list each active key's name, when it was made, and when, from which address and by which app it was last used, and revoked keys for 90 days with why.

#### Scenario: Made and shown once
- **WHEN** a user with "May listen to music" makes the key `phone`
- **THEN** the page shows a key of the form `axisapp_` and 26 base32 characters once, with the address and the user name; a reload shows the key's name and no key; and the database holds its SHA-256 and not the key

#### Scenario: The eleventh key
- **WHEN** an account with 10 active keys asks for another
- **THEN** no key is made, and the page says that 10 is the most and that a key must be revoked first

#### Scenario: A taken name
- **WHEN** a person makes a key named `phone` while an active key of theirs has that name
- **THEN** no key is made, and the page names the key that has it

### Requirement: Administrators and the users allowed to listen may have app keys
App keys SHALL be made and used only by an administrator, or by a user whose switch "May listen to music" is on. The switch SHALL be off by default, SHALL be set on the Users page by an administrator, and SHALL be the one switch for listening that the portal's music section also reads. A requester SHALL never have an app key. Each request SHALL read from the database that the key's account is enabled and still may listen. Every account that may listen SHALL see the same Music library.

#### Scenario: A user without the switch
- **WHEN** a user whose "May listen to music" is off opens the account page
- **THEN** there is no card Phone apps, and a post to `/account/app-keys` is refused

#### Scenario: A requester
- **WHEN** an administrator opens the Users page for a requester
- **THEN** there is no switch "May listen to music" for that account

### Requirement: App keys are revoked alone and with the account's right to listen
A person SHALL be able to revoke each of their keys, and all of them at once, and an administrator all of a person's keys, each through a confirmation page that says that the app stops working at once and that the person's stars and plays stay. Axis SHALL revoke every key of an account when the account is disabled or deleted, when its role changes to user or requester, and when the switch is turned off; it SHALL revoke in memory first, then in the database, SHALL cut off what is being sent with the key, and SHALL record why. A key revoked SHALL NOT come back when the account is enabled again or the switch is turned on again. A change of the account's password SHALL NOT revoke its keys, and the page that confirms the change SHALL say so.

#### Scenario: One key revoked
- **WHEN** a person with the keys `phone` and `tablet` revokes `phone`
- **THEN** the next request with `phone` is refused with error 44, and `tablet` still works

#### Scenario: Revoked during a song
- **WHEN** a key is revoked while a song is being sent with it
- **THEN** the answer is cut off, and a song being sent with another key of the person goes on

#### Scenario: The switch off
- **WHEN** an administrator turns off "May listen to music" for a user with two keys
- **THEN** both keys are refused from the next request, and the card lists them as revoked because listening was switched off

#### Scenario: A new password
- **WHEN** a person changes their password
- **THEN** their app keys keep working, and the page says so and how to revoke a lost phone's key

### Requirement: An app signs in with an app key, never with the account's password
The listener SHALL take an app key as OpenSubsonic's `apiKey`, or as Subsonic's `p`, plain or as `enc:` followed by hexadecimal, with `u` the key's account's user name. It SHALL compare the key's SHA-256 with every active key's in time that does not depend on the match. It SHALL answer error 43 for `apiKey` with any of `u`, `p`, `t` or `s`, and for `p` with `t` or `s`; 44 for an `apiKey` that is no active key; 40 for `u` and `p` that are not an active key of that account; 41 for `u`, `t` and `s`; and 10 when no credential is given. The account's own password SHALL never be accepted: a value that is not an active key SHALL never be compared with a password and never be logged, and SHALL count against the address and not the account. The messages of 40 and 41 SHALL tell a person who typed their Axis password into the app to change it. A key whose account was disabled, or lost the right to listen, in the database from outside the daemon SHALL be answered as a key that is not active.

#### Scenario: As the API key
- **WHEN** an app sends `ping` with `apiKey` set to an active key, `v=1.16.1` and `c=SampleApp`
- **THEN** the answer is an envelope with `status` `ok`

#### Scenario: As the password
- **WHEN** an app sends `u=ann` and `p=enc:` followed by the hexadecimal of Ann's active key
- **THEN** the request is answered as Ann's

#### Scenario: The account's password
- **WHEN** an app sends `u=ann` and Ann's own password as `p`
- **THEN** the answer is error 40 with a message that says to use an app key and to change the Axis password if it was typed into the app, the throttle counts a failure for the app's address, and no log holds the password

#### Scenario: Token sign-in
- **WHEN** an app sends `u`, `t` and `s`
- **THEN** the answer is error 41 with a message that says to use an app key as the API key or as the password

#### Scenario: Two mechanisms
- **WHEN** an app sends `apiKey` and `u` together
- **THEN** the answer is error 43, whether or not the key is active

#### Scenario: A role changed outside the daemon
- **WHEN** Ann's account is made a requester in the database while the daemon runs, and her app sends her key
- **THEN** the answer is error 44 for `apiKey` and 40 for `p`

#### Scenario: A key of another account
- **WHEN** an app sends `u=bo` with Ann's active key as `p`
- **THEN** the answer is error 40

### Requirement: Wrong app keys are throttled by address, and no account is locked
The listener SHALL count each request answered 40 or 44 against its client address, an IPv6 address by its /64, allowing 10 and then answering each wrong key from that address with HTTP 429 and `Retry-After` for a delay that starts at 2 seconds and doubles to 15 minutes. A valid key SHALL never be held to its address's count. A day without a failure SHALL forget the address. No count SHALL lock an account or a key. An address that reaches the throttle SHALL make one notice for administrators, "Wrong app keys", with the last address and the count, linking to the card Phone apps on Music settings.

#### Scenario: Eleven wrong keys
- **WHEN** an address sends 11 requests with keys that are not active
- **THEN** the first 10 are answered 44 and the eleventh is answered 429 with `Retry-After`, and a notice names the address

#### Scenario: The owner of the name is not locked out
- **WHEN** a stranger's address reaches the throttle with `u=ann`, and Ann's phone at another address then sends her active key
- **THEN** Ann's request is answered

#### Scenario: Two phones behind one address
- **WHEN** an old phone repeats a revoked key until its address is refused with 429, and another phone at the same address sends a valid key
- **THEN** the other phone's request is answered

### Requirement: Each key has budgets, and streams have caps
The listener SHALL take from a key's budgets before each call: 3,000 calls a minute, 120 searches with words a minute, 3,000 covers a minute with at most 8 at once, and from slice 14d 600 writes of state a minute; a call beyond a budget SHALL be answered 429 with `Retry-After`. At most 6 streams and downloads SHALL be sent at once for a key, 12 for an account and 24 for the listener. One beyond a cap SHALL wait up to 5 seconds for a place, at most 6 waiting for a key and 24 for the listener, and SHALL then be answered 429 beyond a key's or an account's cap and 503 beyond the listener's, each with `Retry-After`. The listener's own pool SHALL bound the calls that read the database, answering 503 when it is full, and a key SHALL have at most 8 such calls at once (429 beyond). The envelopes made and not yet taken by their apps SHALL hold at most 64 MiB, a call beyond that being answered 503. An answer whose app takes nothing for 120 seconds, and a stream that lasts 6 hours, SHALL be ended. The administrators' preview SHALL keep its own cap of 8.

#### Scenario: A seventh stream
- **WHEN** an app holds six streams open with one key for longer than 5 seconds and asks for a seventh
- **THEN** the seventh is answered 429 with `Retry-After` after 5 seconds, and the six go on

#### Scenario: A place comes free
- **WHEN** an app that holds six streams asks for a seventh, and one of the six ends 2 seconds later
- **THEN** the seventh is sent, and the app sees no error

#### Scenario: A busy listener does not take the preview
- **WHEN** apps hold 24 streams and an administrator plays a file on its page
- **THEN** the administrator's file plays

#### Scenario: A slow reader
- **WHEN** an app asks for full lists and takes no byte of the answers
- **THEN** each is cut off after 120 seconds, and what the listener holds for such answers never passes 64 MiB

#### Scenario: Searches beyond the budget
- **WHEN** a key sends 121 `search3` requests with words within a minute
- **THEN** the 121st is answered 429, and a `getAlbum` of the same key is still answered

### Requirement: No secret is written where it can be read
Axis SHALL NOT write an app key, its hash, `p`, `t`, `s` or `apiKey` in a log, a page, a notice, an event or an error. The listener's lines in `api.log` SHALL hold the path and never the query, a header or a body, with the key's number as the caller and the account and the key's name as the user; the line of a wrong key SHALL name no user. Axis SHALL write an audit line when a key is made or revoked, with by whom and why, and when "May listen to music" changes. The guide page SHALL say that a reverse proxy's log holds whatever address it logs, and how to keep the query out of it.

#### Scenario: A stream logged
- **WHEN** an app streams a song with `apiKey` in its address
- **THEN** the line of `api.log` holds `/rest/stream.view`, `ann/phone` and the status, and no line of any log holds the key

#### Scenario: A key in an error
- **WHEN** an app sends `p=enc:` followed by hexadecimal that is not a key
- **THEN** the answer is error 40, and neither the answer nor any log holds the value sent

### Requirement: The envelope is Subsonic's, in XML or JSON, and never JSONP
Every envelope SHALL be `subsonic-response` with `status`, `version` `1.16.1`, `type` `axis`, `serverVersion` Axis's version and `openSubsonic` true, in XML by default and in JSON for `f=json`. `f=jsonp`, or any other value of `f`, SHALL be answered in JSON with error 0, and `callback` SHALL never be read. A failure SHALL have `error` with `code` and a message of Axis's own that holds no text of the request, a file or MusicBrainz. An envelope SHALL be sent with HTTP 200, a failure too; 403, 404, 405, 413, 414, 415, 416, 429 and 503 SHALL be used only for refusals of HTTP, of a budget or of the moment. Every envelope SHALL carry `X-Content-Type-Options: nosniff` and `Cache-Control: no-store`. `v` and `c` SHALL be required (error 10) by every method but `getOpenSubsonicExtensions`, and `v` SHALL never be refused for its number.

#### Scenario: JSONP
- **WHEN** an app sends `ping` with `f=jsonp&callback=x`
- **THEN** the answer is JSON of error 0, `Content-Type` is `application/json`, and the body does not start with `x(`

#### Scenario: An old version
- **WHEN** an app sends `v=1.2.0`
- **THEN** the call is answered as any other, and never with error 20 or 30

#### Scenario: No client name
- **WHEN** an app sends a request without `c`
- **THEN** the answer is error 10, naming `c`

### Requirement: getOpenSubsonicExtensions is public and says what Axis offers
`getOpenSubsonicExtensions` SHALL be answered without a credential, and also without `v` or `c`, and SHALL list `apiKeyAuthentication` and `formPost`, each with version 1, and no other extension while Axis does not offer it. A POST with a form body SHALL be read as a GET's query is.

#### Scenario: No credential
- **WHEN** an app asks `getOpenSubsonicExtensions` with no parameter at all
- **THEN** the answer lists `apiKeyAuthentication` and `formPost`, and neither `transcoding` nor `transcodeOffset`

#### Scenario: A form post
- **WHEN** an app posts `getAlbum` with `apiKey`, `v`, `c` and `id` in an `application/x-www-form-urlencoded` body
- **THEN** it is answered as the same GET would be, and the address of the request holds no key

### Requirement: Every parameter is read strictly and bounded
The listener SHALL read the query and a form body by one reader that SHALL refuse with error 0 a broken percent escape, bytes that are not UTF-8, and control characters; a target of more than 8 KiB (HTTP 414), a body of more than 64 KiB (413), a body of another type (415), more than 256 pairs besides the repeated parameters, a name of more than 32 characters or a value of more than 1,024 bytes; a parameter read once and given twice in the query, the body or both; and more than 500 of a repeated parameter (`id` of `star`, `unstar`, `scrobble` and `savePlayQueue`, `albumId` and `artistId`), the same for a GET and a POST. Names that Axis does not read SHALL be ignored. Every number SHALL be read within the bounds of the method, and a value out of them SHALL be error 0 naming the parameter.

#### Scenario: A parameter twice
- **WHEN** an app sends `getAlbum` with `id=al-1&id=al-2`
- **THEN** the answer is error 0 naming `id`

#### Scenario: Many ids at once
- **WHEN** an app posts `star` with 500 `id`
- **THEN** the request is read, and with 501 the answer is error 0 naming `id`

#### Scenario: A size out of bounds
- **WHEN** an app sends `getAlbumList2` with `type=newest&size=501`
- **THEN** the answer is error 0 naming `size`

#### Scenario: A broken escape
- **WHEN** an app sends `search3` with `query=%E2%28`
- **THEN** the answer is error 0, and no statement is run

#### Scenario: An unknown name
- **WHEN** an app sends `ping` with `_=1735200000000`
- **THEN** the answer is `ok`

### Requirement: Methods Axis does not offer answer so that apps carry on
A method that reads something Axis keeps none of (podcasts, internet radio, bookmarks, shares, genres, lyrics, similar and top songs, videos, chat, and playlists while they are not offered) SHALL answer its valid list, empty. A write that Axis does not offer SHALL answer error 0 with a sentence that names what is not offered. A method of administration (users, scans, the jukebox, internet radio and podcasts) SHALL answer error 50. A name that is no method SHALL answer error 0. `getPlayQueue` and `savePlayQueue` SHALL answer `ok` and keep nothing. `getUser` without `username` SHALL be error 10. Until slice 14d, `scrobble` SHALL answer `ok` and record nothing, and `star`, `unstar` and `setRating` SHALL answer error 0.

#### Scenario: Genres
- **WHEN** an app asks `getGenres`
- **THEN** the answer is `ok` with an empty `genres`

#### Scenario: A scan from an app
- **WHEN** an app of an administrator's key asks `startScan`
- **THEN** the answer is error 50, and nothing is scanned

#### Scenario: A play queue
- **WHEN** an app sends `savePlayQueue` with 12 songs, and then `getPlayQueue`
- **THEN** both answer `ok`, and the second holds no songs

#### Scenario: A podcast
- **WHEN** an app asks `getPodcasts`
- **THEN** the answer is `ok` with an empty `podcasts`

#### Scenario: Another user
- **WHEN** Ann's key asks `getUser` with `username=bo`
- **THEN** the answer is error 50; with `username=ann` it is Ann's, with `adminRole` false

### Requirement: Ids are Axis's own rows, and stay across a rename, a retag and a rescan
An artist's id SHALL be `ar-` and its `meta_music_artist` row's id, an album's `al-` and its `music_album` row's, a song's `so-` and its `music_file` row's, a cover's `co-`, the album's row's id, `-` and 8 hexadecimal digits of the cover's SHA-256, and a Music folder's the number of its library folder. A number SHALL be 1 to 18 digits without a leading zero. No id SHALL be built from a tag, a name or a path. A rename or a move of a song's file, a write of its tags, a rescan, and a change of an album's chosen release SHALL NOT change any id.

#### Scenario: A retag
- **WHEN** Fix tags writes a MusicBrainz album id into the files of "Copperfen Nights", and their folder is scanned
- **THEN** `getAlbum` with the album's old `al-` id answers the album, and every song keeps its `so-` id

#### Scenario: A rename
- **WHEN** a song's file is renamed in its Music folder and the folder is scanned
- **THEN** the song keeps its `so-` id

#### Scenario: Another release chosen
- **WHEN** a person chooses another release for an album
- **THEN** the album keeps its `al-` id and each song its `so-` id

### Requirement: An id never names a path, and an id that is not Axis's is not found
An id SHALL be read by its grammar before any statement, and given to a statement as a number. An id of no grammar, of another kind than the method asks for, or of a row that is not served SHALL be error 70. A song's file SHALL be found from its row and opened beneath its library folder with no link followed.

#### Scenario: A path as an id
- **WHEN** an app sends `stream` with `id=../../etc/passwd`
- **THEN** the answer is error 70, and no file is opened

#### Scenario: An id of another server
- **WHEN** an app sends `getAlbum` with a Navidrome id of 22 letters and digits
- **THEN** the answer is error 70

#### Scenario: An album's id for a song
- **WHEN** an app sends `getSong` with `id=al-3`
- **THEN** the answer is error 70

### Requirement: Apps see the albums the Music module holds with a file
The API SHALL serve an album of the Music module that has at least one song with a file in a Music library folder that Axis keeps, and those songs, and nothing else: no album without a file, no file of a Music folder that the module does not hold, and nothing of another module. Each such library folder SHALL be a music folder, by its name and never its path, and `musicFolderId` SHALL keep what is in it.

#### Scenario: A wanted album
- **WHEN** an album is Wanted with no file
- **THEN** no list, search or `getAlbum` answers it

#### Scenario: A file not recognized
- **WHEN** a Music folder holds an audio file that recognition did not add to an album
- **THEN** no answer names it, and an empty `search3` does not list it

#### Scenario: Two Music folders
- **WHEN** albums are in the Music folders "Main" and "Archive", and an app asks `getAlbumList2` with the id of "Archive"
- **THEN** only the albums with a song in "Archive" are listed, and `getMusicFolders` names both without a path

### Requirement: Artists, compilations and index letters follow MusicBrainz
`getArtists` and `getIndexes` SHALL list each artist credited on the release group of a served album, in any place of the credit, by index letters made from the artist's sort name, or its name when it has none, folded to ASCII and upper-cased: `A` to `Z`, then `#` for any other. `ignoredArticles` SHALL be empty, and each artist SHALL carry `sortName`. An album credited to Various Artists, or of the secondary type Compilation, SHALL be listed under Various Artists with `isCompilation` true, and each of its songs SHALL carry its own track artist. A track's own artist SHALL NOT be listed as an album artist.

#### Scenario: Two credited artists
- **WHEN** "Copperfen Nights" is credited to "Bo Sample & The Placeholders"
- **THEN** `getArtists` lists the album's artists Bo Sample under B and The Placeholders by its sort name under P, and each one's `getArtist` lists the album

#### Scenario: A compilation
- **WHEN** a served compilation is credited to Various Artists
- **THEN** it is listed under Various Artists with `isCompilation` true, and its songs name their own artists

#### Scenario: A first character that is no letter
- **WHEN** an artist's sort name starts with a digit
- **THEN** it is listed under `#`, after `Z`

### Requirement: Albums and songs are described from the catalogue, with a path that Axis makes
An album's fields SHALL come from its release group and its matched release, and a song's from its matched track, its recording and its file's row, never from the file's tags. A song's `path` SHALL be made by Axis from the album's credit, name and year, the disc and the song's number and title, by the safe-name rules, and SHALL NOT be the file's path. A song SHALL keep its position on its medium in `track` and the medium's position in `discNumber`; an album SHALL list only the songs it has, with `songCount` their count, and `discTitles` for each medium.

#### Scenario: Part of an album
- **WHEN** an album of 10 tracks has the files of tracks 1, 3 and 7
- **THEN** `getAlbum` has `songCount` 3 and lists the songs with `track` 1, 3 and 7

#### Scenario: Two discs
- **WHEN** an album has two media of 8 songs each, named "Day" and "Night"
- **THEN** its songs are in order with `discNumber` 1 and 2, and `discTitles` names both

#### Scenario: A path that is not the file's
- **WHEN** a song's file is `/music/library/bo sample/cn/03.flac`
- **THEN** its `path` is `Bo Sample/Copperfen Nights (2019)/03 - Lantern Road.flac`, and no answer holds `/music/library`

### Requirement: No answer is cut without saying so
An answer SHALL be at most 16 MiB. A list that would pass that, or its method's own bound (20,000 artists, 2,000 albums of an artist, 1,000 songs of an album or a folder), SHALL be answered with error 0 and a sentence, and SHALL never be sent shortened as though it were whole. Where the method has pages, the sentence SHALL say to ask for fewer at a time. A full sync of 30,000 songs in 2,400 albums, by pages of 500 or of 5,000, SHALL stay within a key's budgets.

#### Scenario: An answer too long
- **WHEN** an app asks `search3` for 5,000 songs whose answer would pass 16 MiB
- **THEN** the answer is error 0 that says to ask for fewer at a time, and the same songs asked 500 at a time are all sent

#### Scenario: One album too many
- **WHEN** an artist has 2,001 served albums and an app asks `getArtist`
- **THEN** the answer is error 0, no album is listed, and the log names the method

### Requirement: Album lists are of Subsonic's types, bounded
`getAlbumList2` and `getAlbumList` SHALL take `size` from 1 to 500, 10 by default, and `offset` from 0 to 1,000,000, and the types `random`, `newest` (by the time its first song was filed), `alphabeticalByName`, `alphabeticalByArtist`, `byYear` (with `fromYear` and `toYear`, reversed when `fromYear` is larger) and `byGenre` (empty); `recent`, `frequent`, `highest` and `starred` SHALL be empty until slice 14d and the account's own from it. Another type SHALL be error 0. Each list SHALL be one statement with its counts and credits joined, or two.

#### Scenario: Newest
- **WHEN** albums were filed on three days and an app asks `type=newest&size=2`
- **THEN** the two filed last are listed, the last first

#### Scenario: Years reversed
- **WHEN** an app asks `type=byYear&fromYear=2020&toYear=2010`
- **THEN** the albums first released from 2010 to 2020 are listed from 2020 down

#### Scenario: Past the end
- **WHEN** an app asks with an `offset` beyond the last album
- **THEN** the list is empty, and the status is `ok`

### Requirement: search3 lists everything for an empty query, and searches words within bounds
`search3` and `search2` SHALL take `query`, required, and the counts of artists, albums and songs from 0 to 5,000, 20 by default, and their offsets from 0 to 1,000,000. An empty query, or `""`, SHALL list every served artist, album and song in id order within the counts and offsets. Otherwise the query SHALL be cut to 200 bytes, lower-cased and split into at most 6 words, each of at least two characters; each word SHALL be matched as text anywhere in a name or a title, with no character taken as a pattern, and every word SHALL match. A query left with no word SHALL give empty results. Each kind SHALL be one statement with a time-out of 2 seconds, and a search that runs out SHALL be error 0.

#### Scenario: A full sync
- **WHEN** an app sends `search3` with `query=""`, `artistCount=0`, `albumCount=0`, `songCount=500` and `songOffset=500`
- **THEN** the songs 501 to 1,000 in id order are listed, and no artist or album

#### Scenario: Two words
- **WHEN** an app searches `copper nights`
- **THEN** "Copperfen Nights" is among the albums, and an album named "Copper Road" is not

#### Scenario: A pattern character
- **WHEN** an app searches `100%`
- **THEN** only names that hold the text `100%` match

#### Scenario: One letter
- **WHEN** an app searches `a`
- **THEN** the results are empty and the status is `ok`

### Requirement: stream and download send the original file, with byte ranges
`stream` and `download` SHALL send the song's file as it is, with `Accept-Ranges: bytes`, one range answered 206 with `Content-Range`, several ranges answered whole, a range with no byte in the file answered 416, an exact `Content-Length`, `ETag` and `If-Range`, HEAD, and the `Content-Type` of the file's format. `maxBitRate`, `format`, `estimateContentLength` and `timeOffset` SHALL be read within their bounds and SHALL NOT change what is sent, and no transcoded field SHALL be set. `download` SHALL add `Content-Disposition: attachment` with the name of the song's `path`. Neither SHALL count as a play. No request of the listener SHALL start a program, ffmpeg among them. A song whose disk is offline SHALL be answered 503 with `Retry-After`, never 70; a song whose file is gone from a disk that is there, or is not a regular file beneath its library folder, SHALL be 70; a failure that Axis did not expect SHALL be error 0; and a file changed since the last scan SHALL be sent as it is.

#### Scenario: A lower bitrate asked
- **WHEN** an app streams a FLAC song with `maxBitRate=128&format=mp3`
- **THEN** the FLAC file is sent whole with `Content-Type: audio/flac` and its exact length, and no program is started

#### Scenario: A seek
- **WHEN** an app streams a song with `Range: bytes=1048576-`
- **THEN** the answer is 206 from that byte to the end, with `Content-Range`

#### Scenario: An offline disk
- **WHEN** the disk that holds a song is offline and an app streams it
- **THEN** the answer is 503 with `Retry-After` and an envelope that says the disk is not available

#### Scenario: A link in place of the file
- **WHEN** a song's file was replaced on disk by a symbolic link and an app streams the song
- **THEN** the answer is error 70, and the link is not followed

#### Scenario: Not a play
- **WHEN** an app streams a song three times
- **THEN** its play count is unchanged

### Requirement: Covers are served from Axis's own copy
`getCoverArt` SHALL take a cover's, an album's or a song's id and a `size` from 1 to 4,096, and SHALL answer the album's cover as the artwork store holds it, whatever `size` asks, with its type, an `ETag`, `Cache-Control: private, max-age=604800` and `X-Content-Type-Options: nosniff`. An album without a cover SHALL be error 70. An artist SHALL carry no `coverArt`.

#### Scenario: A small size asked
- **WHEN** an app asks `getCoverArt` with an album's `co-` id and `size=64`
- **THEN** the cover of 500 pixels is sent, with its `ETag`

#### Scenario: No cover
- **WHEN** an app asks the cover of an album that has none
- **THEN** the answer is error 70, and no image

### Requirement: Text in answers is escaped for its form
Every text in an answer SHALL be cut to 1,000 bytes at a character's boundary. In XML, `&`, `<`, `>`, `"` and `'` SHALL be escaped, and each byte sequence that is not UTF-8 and each character that XML 1.0 does not allow SHALL be replaced with U+FFFD. In JSON, `"`, `\` and every control character SHALL be escaped, and what is not UTF-8 SHALL be replaced with U+FFFD. The answer SHALL parse in its form whatever the text.

#### Scenario: Markup in a title
- **WHEN** an album's title is `Bo <b>"Sample"</b> & Co`
- **THEN** the XML answer holds it escaped and parses, and the JSON answer holds it as a string

#### Scenario: A control character
- **WHEN** a credit holds U+0007
- **THEN** the XML answer holds U+FFFD in its place and parses

### Requirement: Stars, ratings and plays are each account's own
From slice 14d, `star`, `unstar`, `setRating`, `scrobble`, `getStarred2` and `getNowPlaying` SHALL read and write the key's account's state only, in the Music module's tables, keyed by the ids' rows, so that a rename, a retag, a rescan and a change of release keep it. A scrobble with `submission` true SHALL add one play to the song and its album; with `submission` false it SHALL make the song the account's "now playing" for 10 minutes. An account SHALL star at most 5,000 artists, 5,000 albums and 5,000 songs, and one more SHALL be error 0. Removing an album or a song's file SHALL remove its state.

#### Scenario: A star kept across a retag
- **WHEN** Ann stars "Copperfen Nights" in an app, and Fix tags then writes the album's tags
- **THEN** `getStarred2` of Ann's key still lists the album, and `getAlbum` has `starred` set

#### Scenario: Another account
- **WHEN** Ann stars a song and rates it 5
- **THEN** Bo's `getStarred2` does not list it, and Bo's `getSong` has no `starred` and no `userRating`

#### Scenario: A play
- **WHEN** Ann's app scrobbles a song with `submission=true`
- **THEN** the song's and its album's `playCount` for Ann grow by one, and the album leads Ann's `recent` list

#### Scenario: One star too many
- **WHEN** Ann has 5,000 starred songs and stars another
- **THEN** the answer is error 0, and `getStarred2` lists the 5,000

### Requirement: A song keeps its record when its file is replaced
Fix tags, replacing an album's files, a move between volumes, and a conversion in the library SHALL update a song's `music_file` row in place, with its new file and facts, and SHALL NOT delete it and add another, so that the song's id and its state stay.

#### Scenario: Files replaced
- **WHEN** a person replaces an album's files with those of another grab
- **THEN** each song keeps its `so-` id, and Ann's stars and plays of them stay

### Requirement: With Music switched off, apps are told
While the Music module is off, every method but `getOpenSubsonicExtensions` SHALL answer error 0 with "Music is switched off in Axis", and app keys and state SHALL stay.

#### Scenario: Switched off
- **WHEN** an administrator switches Music off and an app asks `getArtists`
- **THEN** the answer is error 0 saying Music is switched off, and the app's key works again once Music is switched on

### Requirement: Axis still tells Navidrome when apps use Axis
Telling a Navidrome that is set up on Media servers SHALL go on whether or not the Subsonic API is on, and nothing of Navidrome's stars, ratings or playlists SHALL be brought into Axis.

#### Scenario: Both in use
- **WHEN** the listener is on and a Navidrome is set up, and an album is filed
- **THEN** Navidrome is told of its folder as before
