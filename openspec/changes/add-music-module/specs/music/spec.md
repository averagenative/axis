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
- **THEN** the album's songs are counted against that release, and an import matches only that release

### Requirement: An artist's albums are added from a list the person reviews
An artist's page SHALL list the artist's release groups from MusicBrainz grouped by type, with the studio albums and the EPs ticked and every other type listed and not ticked, and SHALL add only the albums the person leaves ticked. Adding an artist's albums SHALL NOT make Axis add later albums of the artist.

#### Scenario: The list
- **WHEN** a person opens Bo Sample's page, whose release groups are three albums, two singles and a live album
- **THEN** the three albums are ticked, the singles and the live album are listed and not ticked, and "Add these albums" adds the three

#### Scenario: No later albums by themselves
- **WHEN** MusicBrainz lists a new album of Bo Sample after a person added Bo Sample's albums, and Bo Sample is not followed
- **THEN** Axis does not add it

### Requirement: Each album has one switch for its missing songs, and nothing is monitored
Each album SHALL have one switch, shown as "Get the missing songs" when the album has songs and "Get this album" when it has none, and turned off by "Stop looking". While the switch is on and the album lacks songs, Axis SHALL search for the album on its schedule and take what it lacks. While it is off, Axis SHALL search nothing for it. An album added whole (by hand, from an artist's list, by a follow or by a request) SHALL start with the switch on; an album found on disk or in an import folder SHALL start with it off. No artist, album or release SHALL have a monitored flag.

#### Scenario: Added whole
- **WHEN** a person adds "Copperfen Nights"
- **THEN** its switch is on, and the next scheduled search looks for it

#### Scenario: Switched off
- **WHEN** a person presses "Stop looking" on a wanted album
- **THEN** no search is made for it, and its state is Not wanted, or Partly in library when it has songs

### Requirement: An album's state is worked out from the facts and explained
Each managed album SHALL show one state worked out from the facts, never stored: Not out yet, Wanted, Searching, Downloading, To import, Waiting for you, In library, Partly in library, Needs attention or Not wanted. An album that needs attention SHALL say why and link to what resolves it. An album whose first release date is in the future SHALL NOT be searched for. An album that has a file for every song of its release SHALL NOT be searched again by itself, whatever its format. An album with some songs and its switch off SHALL be Partly in library, a quiet state that makes no notice.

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
Removing an album SHALL keep its files where they are, and its confirmation SHALL say so with the folder. Removing an album and moving its files to the recycle folder SHALL be a second button of its own, of the danger kind and set apart, never a box to tick, and its confirmation SHALL say that the recycle folder deletes the files after two days. A removed album SHALL NOT be added again by a follow.

#### Scenario: Removing an album with files
- **WHEN** a person presses Remove on an album with 12 files
- **THEN** the confirmation says "Copperfen Nights is removed from Axis. Its 12 files stay in /music/Bo Sample/Copperfen Nights (2019).", and no file is moved

#### Scenario: Removing an album and its files
- **WHEN** a person presses the button that removes an album and moves its files
- **THEN** the confirmation says that the 12 files go to the recycle folder and are deleted after two days, and after it is confirmed they are there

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
- **THEN** each filed file carries the album's MusicBrainz release, release group and recording ids, its track and disc numbers with their totals, the album artist and the title, and every other byte of the download's file: its audio, its pictures, its ReplayGain and its other tags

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

### Requirement: Recognition is paced and keeps its place
Recognition SHALL be a job that asks MusicBrainz in its background lane, so that a person's searches go first, and that takes a bounded number of folders a run: the folders a person answered or searched for first, then those whose files carry a release id, then the others in the order of their paths. What it has done SHALL be stored for each folder, so that after a restart it goes on with the folders left. A run SHALL keep its time limit, and SHALL give way after the folder it is at when another job waits on the metadata queue. A folder whose file cannot be opened, or that MusicBrainz does not answer for, SHALL be recorded with why, shown on Music on disk, and tried again after a wait that grows each time, after the other folders, and SHALL NOT stop them; after 5 tries in a row a folder of files that cannot all be opened SHALL be matched with the others, and one MusicBrainz does not answer for while it answers others SHALL be not recognized with that reason. No folder SHALL be marked not recognized while MusicBrainz answers no folder. No page SHALL ask MusicBrainz for recognition. Music on disk SHALL show how many folders were looked at of how many, how many wait for a person and how many were not recognized.

#### Scenario: Release ids first
- **WHEN** a library folder holds 50 folders without ids and 5 whose files carry release ids
- **THEN** the 5 are looked at first

#### Scenario: Restart
- **WHEN** Axis stops after recognizing 3 of 6 folders, and starts again
- **THEN** the next run takes only the other 3

#### Scenario: MusicBrainz away
- **WHEN** MusicBrainz does not answer during a run
- **THEN** the folder is left as it was, to be looked at by a later run, and no folder is marked not recognized for it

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
Duplicates SHALL list each album of which the library holds two copies: the folder its songs are linked in and each folder recognized for sure as a second copy of its release group, with each copy's folder, format, number of songs and size. Axis SHALL NOT say which copy is better, SHALL NOT choose one, and SHALL NOT delete a copy by itself. "Delete this copy" SHALL go to a confirmation page that names the folder, the number and the names of its audio files, the files of the album's own copy that Axis did not match to a track, that they go into the recycle folder of their disk and for how long, and that the other copy stays; only after a person confirms SHALL the files be moved there, through the recycle folder as the other deletions of library files are. It SHALL be refused while an import or a grab of the album is open, and when the copy changed since the page was shown. "Keep both" SHALL take the album off the list until one of its copies changes.

#### Scenario: Two copies
- **WHEN** two folders are recognized as "Copperfen Nights"
- **THEN** Duplicates lists both, and no file of either is moved until a person confirms "Delete this copy" for one

#### Scenario: Delete this copy
- **WHEN** a person confirms "Delete this copy" for the second copy of "Copperfen Nights"
- **THEN** its 12 audio files are in the recycle folder of their disk, the album's own copy is as it was, and the album is no longer listed

#### Scenario: Keep both
- **WHEN** a person selects "Keep both" for "Copperfen Nights"
- **THEN** the album is no longer listed, no file is moved, and the album is listed again once a file of either copy changes

### Requirement: A Music import folder files the albums put into it
A Music library folder SHALL be able to be of the kind import, with the Music folder an album it adds is filed into, the format profile of such an album, whether it adds an album that Axis does not have (on by default) and "Clean up after filing" (off by default). A name put at its top SHALL be taken once it has settled as a Books import folder's is, and its songs SHALL be filed by an import of the shared pipeline, checked as a download is checked, into the album's folder by the naming choice; no other path SHALL file them. An album SHALL be filed only when recognition is sure of it; anything else SHALL wait on the import folder page with its reason and the answers that fit, with one notice for each name that waits. An album that has every song already SHALL NOT be filed, and its row SHALL say so; an album that has some SHALL get only the songs it lacks. Nothing SHALL be filed into a folder that holds the person's own files without their yes, as an album's import asks it. A song on its own, the songs of several album folders, an archive, a symbolic link, a name with a control character, folders deeper than the watch reads, a name that is no music and a file still being written SHALL each wait with its reason and file nothing. No tag SHALL be written into a song it files. "Clean up after filing" SHALL move only the small files that go with an album, and only when no audio file is left in the name's folder, into the recycle folder, and remove the folders left empty.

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
- **WHEN** an album is filed from the import folder
- **THEN** each song filed is the file put there, byte for byte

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
An import SHALL record the profile settings that decided a conversion (the album's profile, the format named, its Kept as, and "Convert M4A to MP3"), and SHALL compare them, read under a lock that a save of the profile waits for, in the transaction that marks the unit as placing; the settings as they stand then SHALL decide the album. When they differ, it SHALL remove the unit's outputs and decide the album again under the new settings, and the album's page SHALL say so. A change saved after that transaction, while the placing goes on or waits, SHALL NOT stop the placing, and the album's page SHALL state the settings it was converted under and the change. Nothing SHALL be filed under a rule that was switched off without the album's page saying so. The confirmation of a change of these settings SHALL say how many imports convert under the profile and have not begun placing.

#### Scenario: Kept as changed before placing
- **WHEN** a FLAC album converts under a profile that keeps FLAC as MP3 V0, and an administrator sets it back to As fetched before its placing begins
- **THEN** no MP3 is filed, the FLAC files are filed as they came, and the album's page says that the profile stopped keeping FLAC as MP3 V0 during the conversion

#### Scenario: Convert M4A to MP3 switched off before placing
- **WHEN** an AAC album converts, and an administrator switches "Convert M4A to MP3" off before its placing begins
- **THEN** no MP3 is filed, and the M4A files are filed as they came

#### Scenario: A change while the placing waits
- **WHEN** an album's placing has begun and waits for room on the library's disk, and an administrator then sets FLAC back to As fetched
- **THEN** the placing goes on when there is room, the 12 MP3 files are filed, and the album's page states the settings it was converted under and the time of the change

#### Scenario: A change after the first song is published
- **WHEN** an administrator changes the album's profile after 5 of its 12 MP3 files were published
- **THEN** the other 7 are published, and the album's page states the settings it was converted under and the time of the change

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
Axis SHALL NOT write or rename a file in a Music library folder that it did not make unless the setting "Fix tags" (`music.fix_tags`), which is off by default, is on, and a person confirmed a plan that names the file. Switching it on SHALL be a confirmation page that states what it permits. While it is off, an album's Tags card SHALL show where its files' tags differ from MusicBrainz, from a comparison that opens no file for writing, and no page SHALL offer a button that writes. A comparison SHALL open each file read only, with `O_NOATIME` where the system allows it. The recoveries of a write or of an album's renames, the retry of a file left at a rename's temporary name, and the release of Fix tags' originals SHALL run whatever the setting says, since they only finish or put back what Axis began, and the setting's pages SHALL say so; an album that a recovery finds in hand while the setting is off SHALL be put back.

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
- **THEN** a confirmation page says that Axis may then write tags and rename albums only through a plan that a person confirmed, and that each original is kept in the recycle folder of its disk for at least a day, and nothing is written by the switch itself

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
An album's release SHALL be certain only when a person chose it, when every file of the album that has a MusicBrainz release id names it and recognition took the release on that id, or when recognition recorded that it is the only release of the album's group that the files fit strictly and no file names another. A file SHALL fit a track strictly only when both lengths are known and differ by at most the grace with which recognition weighs a folder of no stated source (3 seconds), never by a grace stretched for agreeing titles or numbers, and when its title fits; Fix tags and recognition's record of the only fit SHALL decide this from the stored lengths by that test alone, never by recognition's verdict that a file fits. Where the release is not certain, Fix tags SHALL keep, in every file, the release's MusicBrainz ids and facts, its date and the totals of tracks and discs, and SHALL write each other field it owns only where its value is the same in every release that the files may be, and say so at the plan's head; the release the songs are matched to SHALL always be one of those releases, and when it is the only one, only the release group id and the original date SHALL be written. Whatever the release's certainty, Fix tags SHALL NOT add, change or remove the recording id, the release track id, the track's title, its artist or the artist ids in a file that does not fit its track strictly, unless a person unticks Keep for them on the album's own plan, and the plan SHALL say why, with both lengths. Recognition SHALL record how it chose each folder's release (`release_how`) and the releases that its files fit strictly; a folder recognized before that record exists SHALL be weighed again from stored data, without its link or its release changing. A fact of the release that a file has and the release lacks SHALL be removed only when the file's own release id names another release. When a person chooses a release, the album's songs SHALL be matched to that release's tracks again.

#### Scenario: An edition chosen by the best fit
- **WHEN** the 12 files of "Copperfen Nights" name its standard edition of 12 tracks, "Example Light" is 4 seconds longer than that edition's track and within 3 seconds of its limited edition's of 30 tracks, recognition asked about the folder and a person's answer matched it to the limited edition, and a plan of the album is made
- **THEN** the plan says that Axis is not sure which edition the files are, and keeps their release id, their track and disc totals, their date, their label and their album title, while it adds the release group id and writes each title and recording id that both editions share

#### Scenario: The edition named, with a file 4 seconds off
- **WHEN** recognition takes the same folder for the standard edition by its files' release id, since its rule takes a file whose title and number agree for a fit within 10 seconds
- **THEN** the release is certain and its facts are written, and "Example Light" keeps its recording id, release track id, title and artist, shown as "kept: its length is 4:14, its track's 4:10; it may be another version"

#### Scenario: A radio edit
- **WHEN** an album's third file, "Example Light (Radio Edit)", is 3:05 long and linked to a track of 4:10, whose title fits since "(Radio Edit)" names no other song
- **THEN** no plan writes track 3's recording id, release track id, title or artist into that file until a person unticks Keep for them on the album's plan, and a plan of many albums never writes them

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
- **THEN** recognition records `only_fit`, and the release is certain

#### Scenario: Two editions that fit alike
- **WHEN** two songs tagged 2009 and with a label, with no MusicBrainz ids, fit both a release of 1979 and its remaster of 2009, and recognition took the release of 1979
- **THEN** their date and label are kept, no release id is written, and the titles and recording ids of both releases are written

#### Scenario: A file with no release id keeps its label
- **WHEN** an album's release is certain because a person chose it, and one of its files has a label that the release lacks and no release id of its own
- **THEN** the label is kept in that file

#### Scenario: A folder recognized before the record
- **WHEN** Axis is upgraded to a version that records how a release was chosen, and a folder was recognized for sure before
- **THEN** recognition fills its record from what it stored, the folder's album and release stay, and until then a plan of it treats its release as not certain, with the matched release its only candidate, so that only the release group id and the original date are written

### Requirement: A plan shows every change before anything is written
For each file, a plan SHALL list each field Axis owns there with its value now and after, and whether the write adds, changes, changes in style only, removes, keeps or leaves it, and SHALL list every frame or comment that the write removes or replaces, with why. A field SHALL be left as is when its value is the same as Axis's: texts compared as decoded text, numbers as numbers, a number and its total apart, dates as written, and lists as their values; a file in which every field is left as is or kept SHALL NOT be written. Its head SHALL state the outcome in numbers. Making, comparing or showing a plan SHALL write no file. Each comparison of an album SHALL supersede its older plan, whose rows SHALL be deleted unless a run wrote from it, and kept for its undo when one did. When a Navidrome serves the folder, and the plan writes a MusicBrainz album id that the files did not have, or another one, the plan SHALL say that Navidrome gives the album a new id, that its star, rating and play counts move to it, and that an app that kept the old id sees a new album. A plan SHALL say how many of its files have an ID3v1 or APEv2 tag, and that it stays, and SHALL count apart the APEv2 tags that hold fields Axis owns.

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

#### Scenario: Opening a plan writes nothing
- **WHEN** an administrator opens a plan, keeps a field and compares the album again
- **THEN** no file of the album is opened for writing

#### Scenario: A plan compared again
- **WHEN** "Copperfen Nights" is compared again, and a run wrote from one of its older plans
- **THEN** its last plan is superseded, its rows are deleted unless a run wrote from it, and the rows of the plan that a run wrote from are kept for its undo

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

#### Scenario: More than 100 albums
- **WHEN** a plan covers 703 albums
- **THEN** its confirmation covers the first 100, and the next batch is offered with its own counts once they are written

### Requirement: A person may keep fields as they are
"Keep as it is" on a field SHALL add the field's group to the album's list of fields to keep, and Music settings SHALL hold a list for every album. A kept field's frames and comments SHALL stay as they are, byte for byte. The release's MusicBrainz ids and facts SHALL be one group. Fix tags SHALL NOT write or remove genre, comments, lyrics, ReplayGain, pictures, ratings, play counts, sort names or any other frame or comment that Axis does not own. "Skip this album" SHALL leave an album out of every run until a person takes it back.

#### Scenario: Keep the title
- **WHEN** a person presses Keep as it is on the title of "03 - Example Light.mp3", whose title differs from MusicBrainz, and the album is written
- **THEN** every file's title frames have the bytes they had, and the other fields are written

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
When a file of an album cannot be written, Fix tags SHALL write none of the album's files, saying why, unless a person chose "Write the files Axis can" on the album's plan, whose confirmation says that a player may show the album as two. An error of a file during an album's run SHALL put back the files of the album already written, byte for byte, last first. A run's hours, Stop and Fix tags switched off SHALL let the album in hand finish, and an album SHALL be begun only when its estimate fits what is left of the hours. An album SHALL be left part written only when one of its written files changed since Axis wrote it or its disk refuses, and its page SHALL then list which files are originals and which are Axis's, with one notice that names the album; its originals SHALL be held until a person chooses to undo the album or write the rest, and its page SHALL say so with the bytes held. Axis SHALL take the scan lock of the album's disk, shared, at the album's start, before any lease, without waiting for it, and hold it until the album's end; while a scan of the disk runs, the album SHALL NOT be begun, which SHALL NOT be an error.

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
- **THEN** the new file is removed, the original stays under its name, the album is put back, and the run stops with one notice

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
At a run's start, and again at each Go on, Axis SHALL note each disk's room, its free space less the free space to keep, and SHALL keep at most a share of it (`music.fix_tags_room_share`, 50% by default) in the run's originals on that disk and in the new files that its put-backs and undos keep. Before each album, Axis SHALL check that its new files fit in the share, that the disk keeps the rest of its room, and that no import waits for room on the disk. When only the share is full, the album SHALL wait, keeping its place, while other disks' albums go on, with no notice. A run or an undo SHALL NOT wait inside its job: when it has nothing it can begin, its job SHALL end and be queued again with a delay, so that the release of originals, which runs on the same queue, is never held up by it. When the disk's room or a waiting import is the cause, the run SHALL pause on that disk with one notice that names the run. An album that can never fit SHALL be left out, with why. Fix tags SHALL begin no album while replaced files are kept less than a day, checked at each album's start.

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
A run SHALL write album by album in a background job, only within its hours and under its rate, and SHALL keep its place when it is stopped, so that "Go on" takes it up at the next album. An error of a file SHALL put its album back, and the run SHALL go on; an error of a disk, a failed flush among them, SHALL leave that disk's albums for later; a written file that fails its proof or its read-back SHALL put its album back, stop the run and leave its disk out of runs until an administrator clears it. The run's page SHALL show its progress. Notices SHALL be one when a run ends, one for a run while it is paused, and one for each album left part written, each naming its one thing and linking to its page, and none for each album written or put back.

#### Scenario: An error of a disk
- **WHEN** a disk becomes read-only during a run
- **THEN** the album being written stops where its file is and is put back once the disk is writable, the other albums of that disk wait, and the albums of other disks are written

#### Scenario: A proof fails
- **WHEN** a written file fails its proof
- **THEN** its album is put back, the run stops, its page says why, one notice names the run, and no run writes on that disk until an administrator presses The disk is checked

#### Scenario: Stop and go on
- **WHEN** a person presses Stop during an album, and later Go on
- **THEN** the album is written whole, the run stops after it, and Go on takes the run up at the next album

#### Scenario: One notice
- **WHEN** a run of 703 albums ends with 3 albums put back
- **THEN** there is one notice, which names the run and links to its page, and none for each album

### Requirement: Undo puts the originals back
Within the recycle period, Undo SHALL put each original back byte for byte, holding leases on both files, after checking by SHA-256 that the file under the song's name is the one Axis wrote and that the recycled original is the one kept, by exchanging the two names in one step, and SHALL exchange them back when another program opened the song during the exchange. After a crash during an undo, Axis SHALL take both leases again and prove both files by their SHA-256 before it records the file, and SHALL put back under the song's name a file that changed since. Its look at whether a file changed since Axis wrote it SHALL take the inode and size as the change, and the times only as a hint, proven by SHA-256. An album's undo SHALL be all or nothing unless a person chooses to put back the files that can be. After the period, Undo SHALL make a plan from the values stored before the write, which a person reviews first, and on which a field changed since Axis wrote it is kept by default. A file changed since Axis wrote it SHALL NOT be undone byte for byte, and SHALL be listed. Undo SHALL be offered for an album and for a run, a run's undo of an album only when no later run wrote it, and its confirmation SHALL state the bytes it reads and how long it takes.

#### Scenario: Within the period
- **WHEN** a person undoes "Copperfen Nights" a day after its tags were written
- **THEN** each of its files is byte for byte the file it was before, under its name, and Axis's files are in the recycle folder

#### Scenario: A file changed since
- **WHEN** another tagger changed one file of the album after Axis wrote it, and the album is undone
- **THEN** the confirmation lists that file as one that cannot go back, and offers to undo the album by its values or to put back the files that can be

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
- **THEN** a plan shows each field going back to its old value and each removed item coming back, the changed title is kept unless unticked, and nothing is written until it is confirmed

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
Axis SHALL rename files and folders in a library only through a rename plan that a person confirmed, while Fix tags is on. The plan SHALL show each file's and folder's path now and after, and SHALL say when most of its folders follow another naming choice than the setting's; its confirmation SHALL name the counts of files and folders, and say that playlists by path lose the renamed songs. Renames SHALL stay within a disk, SHALL be made only on ext2, ext3, ext4, XFS, Btrfs and tmpfs, SHALL be made only by renames that never replace a name (one that differs only in case or in Unicode's form counts as taken), and SHALL be undone by Undo where the old paths are free. A folder SHALL be moved only when no folder below it, at any depth, holds an audio file that is not the album's or another unit of recognition's. A lyrics file named as a song SHALL be renamed with it, and no other file SHALL be renamed. A folder SHALL be removed only when the run emptied it and it holds nothing. Two albums whose folders have each other's names SHALL both be left as they are, and the plan SHALL say so of each.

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
Before the first rename of an album, Axis SHALL record every move of the album, in order, with each file's identity (its inode, size and modification time) and each folder that a move reads or makes as a row of its own. It SHALL take the scan lock at the album's start, without waiting for it, and hold it until the album's record or its put-back ends; while a scan runs, the album SHALL NOT be begun. An error during the album's renames SHALL undo every move made, in reverse order, each without replacing a name, a name that differs only in case or in Unicode's form counting as taken, and SHALL then remove each folder that the run made, when it is empty. When a move of that put-back fails, each file at a temporary name SHALL be moved to its old name or else to its new name, each such move journalled before it is made, and a file that can take neither SHALL stay at its temporary name, named with its path in one notice for the album, which SHALL say when the index loses its record. After a crash or a power cut, the next run SHALL decide each move from where its file is, read in its folder where the folder's own row says the folder now is, and go on in the direction recorded; a file whose inode is there with another size or modification time SHALL leave the album stuck.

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
Axis SHALL NOT rename an album while a write of its tags is not finished, nor before the media servers' notice of its folder after the tags has been sent and has been quiet, and SHALL NOT write an album's tags while a rename of it is not finished. After an album's tags are written, and again after it is renamed, Axis SHALL tell the media servers once for each folder that changed: for a rename, the new folder, and the nearest folder above the old one that still exists inside the library folder.

#### Scenario: The rename waits for the retag's rescan
- **WHEN** a person confirms a rename plan of "Copperfen Nights" while the notice of its folder after its tags waits to be sent to Navidrome
- **THEN** the album is renamed only after that notice was sent and quiet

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
For a grab by hand of an album that has every song, whose download the import would take whole, the import's page SHALL offer "Replace this album's files with these", set apart, whose confirmation states that the album's files go to the recycle folder for its period and that the download's songs are filed in their place. Axis SHALL replace an album's files only so: never automatically, never from a search, and never for an album that lacks songs.

#### Scenario: Replace
- **WHEN** a person grabbed a release of "Copperfen Nights", which has every song, by hand, and confirms Replace this album's files with these
- **THEN** the 12 new songs are filed and named by the naming choice, the 12 old files are in the recycle folder, and the album's songs are the new files

#### Scenario: Not offered
- **WHEN** the download by hand lacks a song of the album's release
- **THEN** the button is not offered, and the page says why

#### Scenario: Never automatic
- **WHEN** a search finds a release of "Copperfen Nights" in a format its profile prefers, and the album has every song
- **THEN** nothing is grabbed for it, and no file of the album is replaced

### Requirement: A person can want one song of an album
An administrator SHALL be able to want one song: from Add music's song search, which asks MusicBrainz's recording search once for each sent search; from the button "Get this song" on a track without a file of an album whose switch is off; and from the header's search through a link to Add music's song search, which SHALL ask MusicBrainz nothing more than the header's search does. Each SHALL open the page Get this song, which SHALL show the albums that hold the song's recording with one chosen, the box "If only the whole album can be found, download it and file this song" not ticked, and the button "Get this song". Its post SHALL add the album when Axis does not have it, from the stored row of the recording's group, with its switch off and `added_how` `song`, SHALL want the song for that album, and SHALL make the album's next search due at once with its floor set back. A song SHALL be wanted for one album at a time, and SHALL NOT be offered for any album while an album Axis manages has a present file of its recording. Nothing SHALL be searched at the moment a song is wanted. Wanting a song SHALL NOT be a notice.

#### Scenario: Wanted from the song search
- **WHEN** an administrator searches Add music's songs for "Harbour Clerk" by "Bo Sample", presses Get this song on the recording, and presses Get this song with the album Copperfen Nights chosen
- **THEN** Copperfen Nights is added with its switch off, Harbour Clerk is wanted for it, no indexer is asked at that moment, the album's next search is due at once, and no notice is made

#### Scenario: Wanted on an album Axis searches already
- **WHEN** Copperfen Nights was searched an hour ago, its next search is due in 5 days, and a person wants its song Harbour Clerk
- **THEN** the album's next search is due at once, and its floor is set back to the module's floor

#### Scenario: Wanted from an album's page
- **WHEN** an album whose switch is off has no file of its track Harbour Clerk, and an administrator presses Get this song on that track and then on the page
- **THEN** the song is wanted for that album, and its switch stays off

#### Scenario: A song the library has already
- **WHEN** Get this song is opened for a recording that Copperfen Nights has a file of
- **THEN** the page says "Copperfen Nights has this song already", links to the album, and offers no button for any album

#### Scenario: A song wanted for another album
- **WHEN** Harbour Clerk is wanted for Copperfen Nights and Get this song is opened for it again
- **THEN** the page says "You asked for this song for Copperfen Nights", links to it, and offers no button

#### Scenario: From the header's search
- **WHEN** an administrator sends "Harbour Clerk" in the header's search
- **THEN** the Music tab links to Add music's song search with those words, and MusicBrainz is asked for the artists only

#### Scenario: An answer too large
- **WHEN** MusicBrainz's answer to a song search is larger than the reader's limit
- **THEN** Add music lists nothing for it and says "MusicBrainz's answer was too large to read. Add the artist's name to narrow the search."

#### Scenario: A group replaced by its full read
- **WHEN** Copperfen Nights was added from the stored row of a recording's group, and the album's releases job reads the group with another title
- **THEN** the album takes the title of the full read, as any refresh does

### Requirement: A song's album is chosen by rank, and a person may choose another
Get this song SHALL offer only the release groups with a release that holds the song's recording and that the import takes as a candidate (audio only, and official or of no status), and when there is none SHALL offer no album and say why. Of those, it SHALL rank first an album Axis manages that holds the recording and has a present file of any song; then the groups credited first to the recording's first artist, by type: a studio album, an EP, a single, a soundtrack, then every other type; then the groups credited first to another artist; within a class, the earliest first release date, a group without a date last, then the group's id. An album Axis manages without a file SHALL be ranked in its class. The first SHALL be chosen, and a person SHALL be able to choose another of those listed. The post SHALL read the recording's groups from the store again and SHALL refuse an album that is not one of them nor an album Axis has that holds the recording.

#### Scenario: The studio album before an earlier single
- **WHEN** a recording is on the single Harbour Clerk, first released in March 2019, and on the studio album Copperfen Nights, first released in May 2019, and Axis has neither
- **THEN** Copperfen Nights is chosen, and the single is listed after it

#### Scenario: An album Axis has with files, first
- **WHEN** the recording is also on the compilation Ledger Songs 2015-2020, which Axis manages with files of other songs
- **THEN** Ledger Songs 2015-2020 is chosen

#### Scenario: An album Axis has without files ranks in its class
- **WHEN** a follow added the compilation Ledger Songs 2015-2020, which has no file, and the recording is also on Copperfen Nights
- **THEN** Copperfen Nights is chosen, and the compilation is listed among the last, marked as in Axis

#### Scenario: A bonus track on an edition with a DVD only
- **WHEN** a recording is a bonus track only on an edition of Copperfen Nights whose media are a CD and a DVD, and is also on the single Ledger Light
- **THEN** Copperfen Nights is not offered, and the single is chosen

#### Scenario: A song on no release Axis files
- **WHEN** a recording is only on a bootleg and on an edition whose media are a CD and a DVD
- **THEN** Get this song offers no album and no button, and says that MusicBrainz lists the song on no release that Axis files

#### Scenario: A guest appearance
- **WHEN** Bo Sample's recording is also on the album Tidewater, credited to Ann Example with Bo Sample as a guest, and on Bo Sample's single Harbour Clerk
- **THEN** the single is chosen, and Tidewater is listed last

#### Scenario: A song for a film, released as a single
- **WHEN** a recording is on the soundtrack Saltmere Pictures and on Bo Sample's single of the same song
- **THEN** the single is chosen, and the soundtrack is listed after it

#### Scenario: A person chooses another
- **WHEN** a person chooses the single Harbour Clerk on the page and presses Get this song
- **THEN** the song is wanted for the single's album, which is added with its switch off

#### Scenario: An album that does not hold the song
- **WHEN** a post of Get this song names an album that is not one of the recording's groups
- **THEN** nothing is wanted and nothing is added, and the page is shown again with why

### Requirement: Wanting a song leaves its album's switch alone, and a filed song is quiet
A wanted song SHALL be open while it is neither filed nor given up, and every rule that looks for, counts or shows wanted songs SHALL use that one test. Wanting a song, filing it and stopping wanting it SHALL NOT change its album's switch "Get the missing songs", and turning the switch off SHALL keep the album's wanted songs wanted and say so. Turning the switch on SHALL make the album's next search due at once, set its floor back and its count of fruitless searches to 0. An album whose switch is off and which has an open wanted song without a file SHALL be Wanted, with the song named and the words that its other songs are not looked for. An album whose every song of its counted release has a file and which has an open wanted song that release does not hold SHALL be Wanted until that song is filed or given up. Once no wanted song is open, the album SHALL be Partly in library, or Not wanted with no file, and SHALL make no notice. Axis SHALL NOT fetch, file or keep an album's other songs by itself. The Missing songs page SHALL leave out an album added for a song whose only files are of wanted songs, unless its filter "Also albums I asked for one song of" is ticked, which it SHALL NOT be by default. A follow SHALL NOT turn on the switch of an album that Axis manages already. Stop following and remove SHALL keep an album with an open wanted song, and its confirmation SHALL name it.

#### Scenario: Filed, and quiet
- **WHEN** Harbour Clerk is filed into Copperfen Nights, whose switch is off
- **THEN** the album is Partly in library with "1 of 12 songs", no notice is made, Wanted does not list it, and nothing is searched for its other 11 songs

#### Scenario: Wanted, with the song named
- **WHEN** Harbour Clerk is wanted for Copperfen Nights, whose switch is off, and has no file
- **THEN** the album is Wanted, and its page says "Axis looks for the song you asked for, Harbour Clerk. It does not look for the album's other 11 songs: Get the missing songs is off."

#### Scenario: Stop looking keeps a wanted song
- **WHEN** a person turns off the switch of an album that has the wanted song Harbour Clerk
- **THEN** Harbour Clerk is still wanted, and the page says "Axis still looks for the 1 song you asked for: Harbour Clerk."

#### Scenario: The switch turned on after searches for a song
- **WHEN** Copperfen Nights had 20 searches for its wanted song only, and a person turns its switch on
- **THEN** the album's count is 0, its next search is due at once, it is not Needs attention, and no notice is made

#### Scenario: A whole release and a bonus song
- **WHEN** Copperfen Nights has a file of each of the 12 songs of its counted release, and the wanted song Ledger Light of the deluxe edition has no file
- **THEN** the album is Wanted for Ledger Light, and the schedule does not skip it as whole

#### Scenario: Missing songs leaves it out
- **WHEN** Copperfen Nights was added for Harbour Clerk and has that one song
- **THEN** the Missing songs page does not list it by default, and lists it with "Also albums I asked for one song of" ticked

#### Scenario: A follow leaves the switch alone
- **WHEN** Copperfen Nights was added for Harbour Clerk before it came out, and Bo Sample is followed when it comes out
- **THEN** the follow does not add it again and does not turn its switch on

#### Scenario: Stop following and remove keeps it
- **WHEN** a person stops following Bo Sample and removes the albums without files, and Copperfen Nights has no file and the open wanted song Harbour Clerk
- **THEN** the confirmation says "Copperfen Nights stays: you asked for Harbour Clerk of it.", and Copperfen Nights and its wanted song stay

### Requirement: A wanted song's state is worked out and shown
Each wanted song SHALL have one state worked out from the facts, never stored: In library, Not in the library any more, Waiting for you, To import, Downloading, Not found, Waits for the album's download, Waiting for its album, Not on this album, Searching or Wanted. An album's page SHALL show each wanted song's state on its track's row with its buttons, SHALL say when a held grab holds back its other songs and its whole album until a person answers, and SHALL list a wanted song that the album's counted release does not hold after that release's tracks, without counting it among the release's songs. The Wanted page SHALL list the songs asked for, each with its album and state. A song once filed SHALL NOT be searched for again by itself, also when its file goes later; Get this song SHALL ask for it again.

#### Scenario: Downloading
- **WHEN** a single of Harbour Clerk is downloading for the wanted song
- **THEN** the track's row says Downloading with the release's name, and the album is Downloading

#### Scenario: A bonus song
- **WHEN** a wanted song is on the deluxe edition only, and the album counts its songs against the standard edition of 12 tracks
- **THEN** the album's page lists the song after the 12 tracks with its state, and the album's count is of the 12

#### Scenario: Filed, and its file gone
- **WHEN** the file of a filed song is deleted outside Axis, and a scan finds it gone
- **THEN** the song is Not in the library any more, the album is not Wanted for it, no search asks for it, and Get this song on its row makes it open again

#### Scenario: Held back by another song's hold
- **WHEN** a grab for Harbour Clerk waits for a person's answer, and the album has the open wanted song Ledger Light
- **THEN** Ledger Light is Waits for the album's download, it is not searched, nor is the whole album when a person turns Get the missing songs on, and the album's page says "Axis waits for your answer about Harbour Clerk before it looks for anything else of this album. The download waits until you answer."

#### Scenario: Not on this album
- **WHEN** the releases of the album a song was wanted for, read in full, hold no track of its recording
- **THEN** the song is Not on this album, and Get this song offers the albums that hold it

### Requirement: Stopping wanting a song states the outcome
"Stop wanting this song" SHALL open a confirmation that states the outcome: that Axis stops looking for the song and that nothing in the library changes; with a download for it in flight, that Axis files nothing of it and removes it from its client with its files when it finishes, without blocking the release; with its import filing files, that the song may be in the library when that ends; and for the last wanted song of an album added for it that has no file, that the album stays in Axis with no song. A grab for songs none of which is open any more SHALL file the songs of L it brings, and when it brings none SHALL end with nothing filed, its download removed from its client with its files, or left seeding at its client while torrents are kept seeding, and its release not blocked; the confirmation SHALL say which. A download that the import leaves because the album has every song it brings SHALL keep today's behaviour and stay with its client.

#### Scenario: Nothing in flight
- **WHEN** a person presses Stop wanting this song on Harbour Clerk, which has no grab
- **THEN** the confirmation says "Axis stops looking for Harbour Clerk. Nothing in the library changes.", and once it is confirmed the song is not searched for

#### Scenario: A download in flight
- **WHEN** a person stops wanting Harbour Clerk while a whole album of 280 MB downloads for it
- **THEN** the confirmation says that Axis files nothing of the download and removes it from its client when it finishes; when it finishes nothing is filed, the download is removed with its files, and its release is not on the blocklist

#### Scenario: A torrent kept seeding, no longer wanted
- **WHEN** torrents are kept seeding, a person stops wanting Harbour Clerk while a torrent of its single downloads, and it finishes
- **THEN** the confirmation said that the torrent stays seeding; nothing is filed, the grab is closed, the torrent stays at its client, and its release is not on the blocklist

#### Scenario: While its import files songs
- **WHEN** a person stops wanting Harbour Clerk while an import of a download for it places files
- **THEN** the confirmation says "A download for it is being filed now: the song may be in the library when that ends."

#### Scenario: The last song of an album with no file
- **WHEN** a person stops wanting Harbour Clerk, the only wanted song of Copperfen Nights, which was added for it and has no file
- **THEN** the confirmation says that Copperfen Nights stays in Axis with no song and that Remove on its page takes it out, and once it is confirmed the album is Not wanted and is not removed

### Requirement: A whole album is downloaded for one song only when the person allows it
A release of a whole album SHALL be a candidate for a wanted song only when the song's box "If only the whole album can be found, download it and file this song" is ticked, or the album's switch is on. The box SHALL be offered only for a song that the album's counted release holds; a song it does not hold SHALL be looked for by song only, and Get this song SHALL say why. A whole album for songs SHALL meet the album's own size rule over the counted release's length, and SHALL also be refused above the setting `music.whole_album_max_mb`, 300 MB by default, with that reason; a release for songs whose size is not known SHALL be refused. A single of an acceptable format SHALL rank before a whole album of the same format. Of a whole album downloaded for songs, only the songs the album lacks that are wanted, or missing with its switch on, SHALL be filed; the others SHALL stay with the download, which SHALL be removed after its import as any download is unless torrents are kept seeding, and the import's record SHALL name them.

#### Scenario: Not allowed by default
- **WHEN** Harbour Clerk is wanted with its box not ticked, its album's switch is off, and a search for its single finds only the album Copperfen Nights
- **THEN** the album is not grabbed, its verdict says that the song's box is not ticked, and the song stays wanted

#### Scenario: Allowed, and only the song filed
- **WHEN** the box is ticked, and an indexer has Copperfen Nights in MP3 V0 at 110 MB
- **THEN** it is grabbed, only Harbour Clerk is filed, and the import's record says "Left with the download: 11 songs of Copperfen Nights that you did not ask for."

#### Scenario: Above the limit
- **WHEN** the box is ticked, and the only release is the album in FLAC 24-bit at 1.4 GB
- **THEN** it is refused, and its verdict names the limit of 300 MB

#### Scenario: A size not known
- **WHEN** the box is ticked, and the only release is the album listed with no size
- **THEN** it is refused because its size is not known, and a person may grab it by force

#### Scenario: A bonus song is not asked as its whole album
- **WHEN** Ledger Light is wanted, it is only on the deluxe edition, and the album counts against the standard edition
- **THEN** Get this song offers no box of the whole album and says that Axis looks for the song as a single, and the album's own request is never made for it

#### Scenario: A single first
- **WHEN** the box is ticked, and an indexer has both the album and the single in MP3 320
- **THEN** the single is grabbed

#### Scenario: A torrent kept seeding
- **WHEN** torrents are kept seeding and a whole album is downloaded for one song
- **THEN** the song is filed as a hard link or a copy, the torrent stays at its client with the whole album, and no other song of it is filed

### Requirement: A release is downloaded at most once for a song
A grab for songs whose download brings none of the songs it was for, for a reason of the song's (no file of it, only a version, only another recording, or a format Axis cannot tag), SHALL put its release on the tried list of each song it did not bring and SHALL NOT put it on the album's blocklist; so SHALL a person's refusal of such a download. A release with a fault of its own (a file that does not decode, mixed formats, an archive, another artist) SHALL still be blocked for the album. A search SHALL NOT take for a song a release on its tried list, unless a person grabs it by force, and SHALL count for the song as a search that found nothing acceptable. A song's tried list SHALL hold at most 20 releases, the 20th giving the song up quietly. The album's page SHALL name the releases tried for each song, with "Forget the downloads tried", whose confirmation states the outcome. A release that the album's own request finds while the album lacks no song of its counted release SHALL be a grab for its open wanted songs.

#### Scenario: The standard edition for a bonus song
- **WHEN** Ledger Light is wanted for an album that has every song of its standard edition, and a download of the standard edition is made for it
- **THEN** nothing is filed, the download is removed or left seeding, the release is on Ledger Light's tried list and not on the album's blocklist, and no later search downloads it for Ledger Light, with the album's switch off or on

#### Scenario: Every release tried
- **WHEN** every release a search finds for Harbour Clerk is on its tried list
- **THEN** nothing is grabbed, and Harbour Clerk's count rises as for a search that found nothing

#### Scenario: Twenty releases tried
- **WHEN** a 20th release is put on Harbour Clerk's tried list
- **THEN** Harbour Clerk is Not found, and no notice is made

#### Scenario: Forget the downloads tried
- **WHEN** a person presses Forget the downloads tried on Harbour Clerk's row and confirms
- **THEN** its tried list is empty, the confirmation said that Axis may download those releases again for it, and one event records it

#### Scenario: A fault of the release still blocks it
- **WHEN** a single downloaded for Harbour Clerk has a file that does not decode
- **THEN** the release is refused and blocked as today

### Requirement: A single is matched to the song it holds
A release SHALL be a candidate for a song asked by song when its artist fits the recording's credit, its album title fits the title of one of the song's single or EP groups that were asked (or the song's core title, for a song with none), its marks of a kind agree with that group's types, and no other album fits it as well, the others being the artist's albums in the store and the song's other groups. A release whose title fits both the album and a single of the same title SHALL be the single only with a single's mark. A release taken as a single or an EP SHALL be refused above the lesser of 30 minutes at its format's top and `music.whole_album_max_mb`, below its format's lowest rate over the length of the songs it was matched for, and when its size is not known. Its marks of a kind and the year its name gives SHALL be judged against the song's group, not against the album. A grab by hand of a release that the matcher took for a song's group, a stored candidate among them, SHALL be a grab for that song.

#### Scenario: The single by its name
- **WHEN** Harbour Clerk is asked by song and an indexer has "Bo_Sample-Harbour_Clerk-SINGLE-WEB-2019-GRP"
- **THEN** that release is a candidate for Harbour Clerk

#### Scenario: An album of the song's title
- **WHEN** the title track Copperfen Nights is asked by song, and a release is named "Bo Sample - Copperfen Nights (2019) [MP3 V0]" with no mark of a kind
- **THEN** it is taken for the album, not for the single, and is a candidate for the song only with the song's box ticked

#### Scenario: The single of the title track
- **WHEN** the title track Copperfen Nights is asked by song, and a release is named "Bo Sample - Copperfen Nights (Single) (2019) [MP3 320]"
- **THEN** it is a candidate for the song as its single

#### Scenario: An album named as a single
- **WHEN** a release named as the single Harbour Clerk in MP3 320 is 120 MB
- **THEN** it is refused as larger than a single

#### Scenario: A maxi single
- **WHEN** a release named as the CD maxi single Harbour Clerk holds 4 tracks of 16 minutes in MP3 320, 38 MB
- **THEN** it is not refused for its size

#### Scenario: A single of unknown size
- **WHEN** a release named as the single Harbour Clerk is listed with no size
- **THEN** it is refused because its size is not known, and a person may grab it by force

#### Scenario: A single of the year before its album
- **WHEN** Copperfen Nights first came out in 2020, and a release is named "Bo Sample - Harbour Clerk (Single) (2019) [MP3 320]"
- **THEN** it is not refused for its year or its mark of a single, and is a candidate for Harbour Clerk

#### Scenario: Too small to be the song
- **WHEN** a release named as the single Harbour Clerk in MP3 320 is 200 KB, for a song of 4 minutes
- **THEN** it is refused as smaller than the song at its format's lowest rate

#### Scenario: Another album of the artist the store does not hold
- **WHEN** Bo Sample's groups were never read, Harbour Clerk's groups name the EP Ledger Lights, and a release is named "Bo Sample - Ledger Lights (2020) [MP3 320]"
- **THEN** it is not taken for the album Copperfen Nights

#### Scenario: Another artist's single
- **WHEN** Harbour Clerk by Bo Sample is asked by song, and a release is named "Ann Example - Harbour Clerk (Single) (2020) [MP3 320]"
- **THEN** it is refused as another artist

#### Scenario: A single grabbed by hand
- **WHEN** a person grabs by hand the release "Bo Sample - Harbour Clerk (Single) (2019) [MP3 320]" from Copperfen Nights' Search by hand, and Harbour Clerk is wanted
- **THEN** the grab is a grab for Harbour Clerk, and its import decides song by song

### Requirement: Songs are searched within their album's search, and counted only when every indexer asked answered
Songs SHALL be looked for within their album's search, which SHALL stay one job of the album with one open grab for each album, and SHALL make at most 4 requests of each indexer: the search's first request and at most 3 asks. The album's own request SHALL be made only when the album is out and its switch is on with songs of its counted release missing, or an open wanted song that the counted release holds has its box ticked; otherwise the first song's request SHALL be first. Songs SHALL be asked by song, each as at most 2 of its single and EP groups or once by its title when it has none, the least recently asked first, a song taken only when all its requests fit; then, for an album whose switch is on, that has at least one song and lacks at most 3, its missing songs, from its second search on. An album that is not out yet SHALL be asked by song only. The acquire layer SHALL record for each request how many indexers were asked and how many answered, leaving out indexers that have nothing for music and those passed over for good (an indexer that a Prowlarr's own covers, a definition no longer shipped, a plugin's deny, a hold for drift or a challenge), and counting as asked and not answered one that failed or was passed over for a while. A song's count of fruitless searches SHALL rise only for a search, other than Search by hand, in which each request made for it reached at least one indexer and every indexer asked answered, and SHALL be taken back when the search found a release acceptable for it, in the search's own transaction. A search SHALL NOT count for a song when it asked no indexer. A search that did not make the album's own request SHALL NOT count for the album. Every search made because of songs, whichever request it made first, SHALL count against `music.song_searches_per_day`, 50 by default, counted from the stored searches; once the day's count is reached, an automatic search of an album due only for songs SHALL NOT be made, an album due by its switch SHALL be searched with its own request alone, and a search a person asks for SHALL still be made and counted. Of each run's searches, 2 SHALL go to albums due only for songs whenever any is due and the cap is not reached, and the rest to albums due by their switch, a share that its list cannot fill going to the other. After a song is filed while its album has another open song without a file, the album's next search SHALL be due at once. A search SHALL NOT ask MusicBrainz.

#### Scenario: Songs only, with the switch off
- **WHEN** an album whose switch is off has 5 open wanted songs without files, none with its box ticked, each with one single group
- **THEN** its search makes 4 requests of each indexer, one for each of 4 songs, makes no request for the album, and its next search asks for the fifth first

#### Scenario: The album and songs
- **WHEN** an album whose switch is on lacks 2 of its 12 songs, and its first search found nothing acceptable
- **THEN** its second search asks for the album and then for each of the 2 songs by song

#### Scenario: An indexer that did not answer
- **WHEN** a search for Harbour Clerk is answered by one of two indexers, the other resting for its allowance
- **THEN** Harbour Clerk's count does not rise

#### Scenario: No indexer asked
- **WHEN** every indexer fails for a search that asks for Harbour Clerk
- **THEN** Harbour Clerk's count does not rise

#### Scenario: An indexer left out for good
- **WHEN** one of two indexers is passed over because Axis no longer ships its definition, and the other answers every request for Harbour Clerk with nothing
- **THEN** Harbour Clerk's count rises by one

#### Scenario: Nothing found counts
- **WHEN** every indexer answers every request for Harbour Clerk with nothing
- **THEN** Harbour Clerk's count rises by one, in the search's transaction

#### Scenario: A search for songs does not count for the album
- **WHEN** a search of Copperfen Nights asked only for its wanted song, and found nothing
- **THEN** the album's own count of fruitless searches does not move

#### Scenario: An album not out yet
- **WHEN** Copperfen Nights comes out next month, its single Harbour Clerk is out, and Harbour Clerk is wanted for the album
- **THEN** the album's search asks for the single only, and the song is filed into the album's folder when it is found

#### Scenario: The daily cap
- **WHEN** 50 searches made because of songs were made today, among them searches whose first request was the album's own, made for a ticked box
- **THEN** no album due only for songs is searched automatically until midnight UTC, and albums due by their switch are searched with their own request alone

#### Scenario: The cap across a restart
- **WHEN** Axis restarts after 50 searches made because of songs today
- **THEN** the cap is still reached, since it is counted from the stored searches

#### Scenario: Look again when the cap is spent
- **WHEN** the day's searches for songs are spent and a person presses Look again on Harbour Clerk
- **THEN** its album is searched, and the search counts toward the day's searches for songs

#### Scenario: A run's share
- **WHEN** 30 albums are due, 20 of them only for wanted songs, and a run searches 5
- **THEN** 2 of the 5 are albums due only for songs and 3 are albums due by their switch; with only 1 album due by its switch, the run searches it and 4 albums due only for songs

#### Scenario: Nothing wanted
- **WHEN** an album's switch is off and it has no open wanted song
- **THEN** it is not searched

#### Scenario: One song after another
- **WHEN** two wanted songs of one album are on two singles, and the first is filed
- **THEN** the album's next search is due at once, and asks for the second

### Requirement: A downloaded song is matched to the wanted track
A grab for songs SHALL be decided song by song, against the releases of the album's group that hold its songs, the counted release first, whatever release a person chose and however many releases the group has, without counting the tracks it does not bring against it and, for a single or an EP, without the album's own evidence. Its files SHALL be refused as an album's are: a file that does not decode, a codec that contradicts its extension, a lossless claim over a lossy stream, an archive, an image with a cue sheet, mixed formats, a format the profile does not accept unless the grab set the profile aside, and tags of another artist. A length not known, of the file or of the track and its recording, SHALL prove nothing. A file SHALL be the song when its recording id is the song's and its length is known and within the grace of the track's, whatever version its title names; or when it has no recording id, its title fits the track's, its length is known and within the grace, and its title names no version that the track's title does not; or, for a file of a whole album only, when the album's rules of a stale id or a near title, anchored by the file's number and its known length, make it the track. Version words SHALL decide only when the recording id is absent or differs, and a word that the track's title has too SHALL be no difference. Each song of L that has such a file SHALL be filed, with no hold for a part, and files that are no track of the album SHALL NOT be filed and SHALL NOT refuse the download. The download SHALL be held with one question and one notice that names the album and the song, when a song it was for has no such file but has a file whose title fits and one of whose lengths is not known; a file with the song's recording id and a length outside the grace; a file with no id whose title fits and whose length is outside the grace; a file of a single whose title fits and whose recording id is another, with no refused version word; a title that names a clean, explicit, edited, single, re-recorded, mono or remastered version; or a file whose known length fits and whose title is close to the track's without fitting, which SHALL NOT be filed without a person's word. Each answer to such a hold SHALL open a confirmation that states what it does now and what it does for good, and the album's page SHALL offer the way to undo what lasts. A song SHALL be asked about a version once: after a person refused a version of it, a download that brings only a version of it SHALL be refused without a question until a person presses "Ask about versions again" on the song's row. It SHALL be refused for the song, with no notice and its release on the song's tried list, when it brings no file of a song it was for, or only files of another recording: a title that names a live, acoustic, remixed, instrumental, demo, extended or other such version without the song's recording id. Tags that name one of the song's groups SHALL NOT hold the download, and tags that name a third group SHALL. Tracks of the album that nobody asked for SHALL NOT be filed by themselves; on a hold made for another reason they SHALL be offered with boxes, not ticked, and a ticked one SHALL become a wanted song and be filed with the rest.

#### Scenario: By its recording id and length
- **WHEN** a single's file carries the recording id of the wanted Harbour Clerk and is 1 second longer than the album's track
- **THEN** it is filed as the album's track Harbour Clerk

#### Scenario: A matching id whatever its words
- **WHEN** a single's file is titled "Harbour Clerk (Radio Edit)", carries the recording id of the wanted Harbour Clerk, and is within the grace of the album's track
- **THEN** it is filed as the album's track Harbour Clerk

#### Scenario: By its title and length
- **WHEN** a single's file has no ids, its title is "Harbour Clerk" and it is 2 seconds longer than the album's track
- **THEN** it is filed as the album's track Harbour Clerk

#### Scenario: No length to compare
- **WHEN** a single's file has no ids and its title is "Harbour Clerk", and MusicBrainz gives no length for the album's track or its recording
- **THEN** the download is held with one question, "This download has Harbour Clerk, and Axis cannot compare its length with the album's song.", and nothing is filed until a person answers

#### Scenario: Another recording id on a single
- **WHEN** a single's file titled "Harbour Clerk", within the grace of the album's track, carries another recording id than the song's
- **THEN** the download is held with one question that says so, and nothing is filed until a person answers

#### Scenario: A word the track's title has too
- **WHEN** the wanted song is "Harbour Clerk (Live)", and a single's file with no ids is titled "Harbour Clerk (Live)" within the grace
- **THEN** it is filed as the album's track

#### Scenario: A recording id with a length off
- **WHEN** a single's file carries the recording id of Harbour Clerk and is 40 seconds shorter than the album's track
- **THEN** the download is held with one question, "This download's file has the recording id of Harbour Clerk, and is 40 seconds shorter than the album's song.", and one notice that links to it

#### Scenario: A clean single
- **WHEN** a single brings only "Harbour Clerk (Clean)", within 2 seconds of the album's explicit track
- **THEN** the download is held with one question, "This download has Harbour Clerk (Clean), a version of the song you asked for.", and nothing is filed until a person answers

#### Scenario: A re-recording
- **WHEN** a single brings only "Harbour Clerk (2023 Version)", within the grace of the album's track of 2019
- **THEN** the download is held with one question that names it as a version, and nothing is filed until a person answers

#### Scenario: Asked once
- **WHEN** a person refused a radio edit of Harbour Clerk, and a later download brings only "Harbour Clerk (Clean)"
- **THEN** that download is refused without a question or a notice, its release goes on the song's tried list, and the song's row says "You refused a version of this song: Axis files only the song itself." with Ask about versions again

#### Scenario: Ask about versions again
- **WHEN** a person presses Ask about versions again on Harbour Clerk's row and confirms
- **THEN** a later download that brings only a version of Harbour Clerk is held with a question again

#### Scenario: Tags that name the single
- **WHEN** the file's tags name the single Harbour Clerk as its album, with the single's release id
- **THEN** the download is not held for tags that say another album, and the song is filed

#### Scenario: Tags of a third group
- **WHEN** a single's file for Harbour Clerk has tags that name the compilation Ledger Songs 2015-2020, which is neither the album nor one of the song's groups
- **THEN** the download is held for tags that say another album

#### Scenario: A version of another length
- **WHEN** a single brings "Harbour Clerk" of 3:30 where the album's track is 4:05, and nothing else of the song
- **THEN** the download is held with one question, "This download has Harbour Clerk at 3:30, where the album's song is 4:05: perhaps a radio edit or the single's version.", and one notice that links to it

#### Scenario: File this version
- **WHEN** a person presses File this version on that hold
- **THEN** its confirmation says that Axis stops looking for the song and never replaces the file by another version; once confirmed, the file is filed as the album's track, and the track's row says "3:30, 35 seconds shorter than the album's"

#### Scenario: File only the exact songs
- **WHEN** a download held for "Harbour Clerk (Radio Edit)" also brings Ledger Light exactly, and a person presses File only the exact songs
- **THEN** its confirmation says that every later version of Harbour Clerk is refused without asking and that Ask about versions again undoes it; once confirmed, Ledger Light is filed, the radio edit is not, and Harbour Clerk stays wanted

#### Scenario: Refuse on a version hold
- **WHEN** a person presses Refuse this download on a hold for "Harbour Clerk (Radio Edit)"
- **THEN** its confirmation states the outcome; once confirmed, the download is removed from its client, its release is on Harbour Clerk's tried list and not on the album's blocklist, and later versions of Harbour Clerk are refused without asking

#### Scenario: A title that does not fit
- **WHEN** a download for Harbour Clerk brings one file, "Harbor Clerk", whose length is within the grace of the album's track
- **THEN** the download is held with one question, "This download's song "Harbor Clerk" fits Harbour Clerk by its length, not by its title.", and one notice that links to it

#### Scenario: A live version
- **WHEN** a download for Harbour Clerk brings only "Harbour Clerk (Live)" with no recording id
- **THEN** it is refused as another recording, its release goes on Harbour Clerk's tried list and is not blocked for the album, no notice is made, and the song stays wanted

#### Scenario: A B-side
- **WHEN** a single for Harbour Clerk brings Harbour Clerk and a B-side that is no track of the album
- **THEN** Harbour Clerk is filed, the B-side stays with the download, and the import's record names it

#### Scenario: Another song of the album on the single
- **WHEN** a single for Harbour Clerk also brings another track of Copperfen Nights that nobody asked for, and the album's switch is off
- **THEN** only Harbour Clerk is filed, and the import's record names the other song

#### Scenario: Ticked on a hold
- **WHEN** a download for Harbour Clerk is held for another reason and brings another track of the album, and a person ticks that track on the hold and presses its answer
- **THEN** that track becomes a wanted song and is filed with Harbour Clerk

### Requirement: A song is filed into its album's folder by the album's names
A song SHALL be filed into its album's folder by the import's rules, nothing among a person's songs without their yes. It SHALL be named and numbered as the track of the release that the decision chose of the album's group: the album's counted release when it holds the recording, else the closest of the group's releases that hold it, a tie going by the reference rule. It SHALL be tagged with the counted release's album title, release id, date and release facts; a song the counted release does not hold SHALL keep its own disc and track number with no totals and SHALL carry no release-track id. A song SHALL NOT be written over a name that is taken, also by one that differs only in case or in Unicode's form, and SHALL NOT be a second present copy of a recording of the album. A grab for songs SHALL NOT set the album's counted release; an album's grab and a grab by hand SHALL keep the import's rule, and SHALL file every song the counted release lacks. A song from a release of another group SHALL be taken only in a format Axis's tag writer writes, or in M4A while the import converts M4A to MP3; when that conversion fails, the download SHALL be held, and the song SHALL NOT be filed as M4A. Navidrome SHALL be told once for each import.

#### Scenario: Into the album's folder
- **WHEN** a download for the wanted song Harbour Clerk finishes, and the songs of Copperfen Nights are in "/music/Bo Sample/Copperfen Nights (2019)"
- **THEN** it is filed as "/music/Bo Sample/Copperfen Nights (2019)/05 - Harbour Clerk.mp3", tagged as track 5 of the album's release, and no folder is made for the single

#### Scenario: Beside a person's copy
- **WHEN** recognition read "/music/Rock/Bo Sample/Copperfen Nights", which holds 11 of the album's songs and is not linked, and a download for Harbour Clerk finishes
- **THEN** the import is held with the question of the person's folder, and once a person answers that the songs go beside theirs the song is filed into that folder

#### Scenario: The person's folder has the song
- **WHEN** that folder holds Harbour Clerk already
- **THEN** the hold says so and offers Stop wanting this song, and nothing is filed

#### Scenario: A name that is taken
- **WHEN** the album's folder holds "05 - harbour clerk.MP3", which no row of Axis's names
- **THEN** the song is not written over it, it is tried again later, and the import's page names the file that is there

#### Scenario: The counted release stays on the standard edition
- **WHEN** Copperfen Nights was added for Harbour Clerk with no file, and the only release found is the deluxe edition, downloaded whole with its box ticked
- **THEN** Harbour Clerk is filed, the album counts "1 of 12 songs" against the standard edition, and a later download of the standard edition for Get the missing songs is filed with no hold

#### Scenario: A grab by hand on an album found on disk
- **WHEN** Copperfen Nights was recognized on disk with 9 of its 12 songs, its switch off and no wanted song, and a person grabs a release of the whole album by hand
- **THEN** its import files the 3 songs the album lacks

#### Scenario: Numbered by the counted release
- **WHEN** a single's Harbour Clerk is filed into an album whose counted release has it as track 5
- **THEN** it is named "05 - Harbour Clerk.mp3" and tagged as track 5 of that release, not as track 1 of the single

#### Scenario: Numbered by another release of the group
- **WHEN** a wanted song is track 13 of the deluxe edition only, of an album counted against the standard edition
- **THEN** it is filed as "13 - Ledger Light.mp3" in the album's folder, numbered by the deluxe edition, and tagged with the standard edition's album title and release id, as track 13 with no total and no release-track id

#### Scenario: A format the writer does not tag
- **WHEN** a single of Harbour Clerk is in Ogg Vorbis, which the profile accepts
- **THEN** it is refused, and its verdict says that its own tags would name another album and that Axis cannot write that format's

#### Scenario: An M4A whose conversion fails
- **WHEN** a single of Harbour Clerk in M4A is downloaded while Convert M4A to MP3 is on, and its conversion fails
- **THEN** the import is held with a question that says so, offering Retry the import and Refuse this download, and nothing is filed as M4A

#### Scenario: Navidrome told once
- **WHEN** an import files two songs of one album
- **THEN** Navidrome is asked to scan the album's folder once

#### Scenario: A title with a path in it
- **WHEN** MusicBrainz names the wanted song's track "../Up/Down"
- **THEN** the song is filed as "05 - Up Down.mp3" inside the album's folder, and no name leaves it

#### Scenario: A title with markup
- **WHEN** MusicBrainz names a wanted song "<b>Harbour</b>"
- **THEN** Get this song, the album's page and Wanted show that text as written, and no markup is made of it

### Requirement: A missing song may come in another format than the album's other songs
A missing or wanted song SHALL be taken in any format its album's profile accepts, ranked by the profile, also when the album's other songs are in another format, and SHALL NOT replace a present file. The album's page SHALL mark the formats when they differ.

#### Scenario: Another format, marked
- **WHEN** an album of 11 songs in FLAC gets its missing song in MP3 320, which its profile accepts
- **THEN** the song is filed, and the album's page says "11 songs in FLAC, 1 in MP3 320"

#### Scenario: Never a replacement
- **WHEN** a download brings a FLAC of a song the album has in MP3
- **THEN** that file is not filed, and the MP3 stays

### Requirement: A wanted song that is not found is given up quietly, and a person can look again
After 20 counted searches for a wanted song, or once 20 releases are on its tried list, the song SHALL be Not found: the schedule SHALL NOT search for it, it SHALL NOT be a notice, and it SHALL be listed on Wanted and on its album's page with "Look again". Look again SHALL set its count to 0, forget its tried list when the list gave it up and say so in a confirmation, and queue its album's search as a person's search, which the daily cap SHALL NOT refuse and which SHALL count, or, when the album was searched less than a minute before, make its next search due at once and say so. When a source of a new kind is first switched on, each Not found song SHALL be open again with 3 searches left. The missing songs of an album whose switch is on SHALL NOT be given up, and SHALL keep the album's rule of Needs attention. A refused or failed grab for songs SHALL be followed by another search of its album, as a grab for an album whose switch is on is.

#### Scenario: Given up
- **WHEN** Harbour Clerk has been asked for in 20 searches that reached an indexer for each request and that every indexer asked answered, without anything acceptable
- **THEN** it is Not found, no notice is made, no scheduled search asks for it, and Wanted lists it with Look again

#### Scenario: Look again
- **WHEN** a person presses Look again on Harbour Clerk
- **THEN** the album's search is queued at once, and the song is Wanted with its count at 0

#### Scenario: Look again just after a search
- **WHEN** a person presses Look again on Harbour Clerk 30 seconds after its album's search finished
- **THEN** no search is queued, the album's next search is due at once, and the page says "The album was searched a moment ago; Axis looks for Harbour Clerk at its next run."

#### Scenario: A refused grab for a song
- **WHEN** a grab for Harbour Clerk is refused at import, and the album's switch is off
- **THEN** the album is searched again as after any refused grab

#### Scenario: A new kind of source
- **WHEN** slskd is first switched on as a source while Harbour Clerk is Not found
- **THEN** Harbour Clerk is open again, and is given up again after 3 more counted searches without anything acceptable
