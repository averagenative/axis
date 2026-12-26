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
A finished download for an album SHALL be walked to three levels and at most 500 files, without following links and without unpacking an archive. Its audio files SHALL be confirmed by the probe. A file that does not decode, whose codec contradicts its extension, or that claims to be lossless over a lossy stream SHALL be refused. The files SHALL be assigned to the tracks of each candidate release of the album's group, and the best candidate SHALL be the one of lowest distance, with the weights and limits of `design.md` section 6. The import SHALL take the download when it brings every song the album lacks, leaves no audio file over, fits each track by title and within the grace of length, and has an album's distance below 0.20 and a worst track's below 0.40. It SHALL refuse a download of another artist or of files far off, a download with mixed formats, an archive or an image with a cue sheet, and a format the profile does not accept as the files are. The release that matched SHALL be recorded on the album.

#### Scenario: A complete album
- **WHEN** a download of the 12 FLAC files of "Copperfen Nights" finishes, and each fits its track by title and within 3 seconds
- **THEN** the 12 files are filed, the matched release is recorded, and the album is In library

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
Axis SHALL write the tags of every file it files from a download, from MusicBrainz and the matched release, through the helper `axis-music-tag` on a copy in the volume's work area, and SHALL place the result only after the probe finds the same codec, channels, sample rate and duration, and the audio is found unchanged. It SHALL keep every tag it does not own, and SHALL NOT change a tag of a file already in a library unless an administrator switched Fix tags on and a person approved the plan. When the helper cannot run, a download's files SHALL be filed as they came with their tags pending, and one notice for administrators SHALL name the helper and link to Helper programs. A file whose tags are pending SHALL be tagged by the daily tag check once the helper runs.

#### Scenario: A downloaded album is tagged
- **WHEN** a download of "Copperfen Nights" is taken
- **THEN** each filed file carries the album's MusicBrainz release, release group and recording ids, its track and disc numbers, the album artist and the front cover, and keeps its ReplayGain tags

#### Scenario: A result whose audio changed
- **WHEN** the helper's result for a FLAC file has an MD5 of its audio other than the original's
- **THEN** the result is discarded, the file is filed as it came with its tags pending, and the album's page says why

#### Scenario: The helper cannot run
- **WHEN** the helper cannot start, and a download is taken
- **THEN** its files are filed as they came with their tags pending, and one notice for administrators links to Helper programs

#### Scenario: Files already in a library
- **WHEN** an album with files already in a library gains a song from a download
- **THEN** only the new song's file is tagged, and the album's other files are not written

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
Recognition SHALL take, in this order: the release id the files' tags name (one look-up of that release); else the release group id they name; else their album artist and album, through a search of release groups that keeps only a group credited to an artist of the same name whose title is the album's; else the names of the folder and its artist's folder ("Artist/Artist -2019- Album", "Album (2019)"). It SHALL then match the files that are there to the group's releases as an import does, with their track numbers and totals ("3 of 12"); a track without a file SHALL be no fault. Of a group's releases it SHALL take the one every file fits, then the one the files' totals fit, then the nearest, then the album's reference release, the earliest, and the one of the fewest tracks. The album SHALL be recognized for sure only when every file is a track of that release by title and length, the album's distance is below 0.20, no track's distance is 0.40 or more, and something beyond the tracks names the album: an id of it in the tags, album and artist tags that agree across the files and name its title and its artist, or the folders' names. Of two albums that are each sure, the one the files' totals, then their track numbers, then their ids fit SHALL be taken. A release id whose release the files do not fit SHALL NOT be trusted: the album's other releases and the albums the tags find SHALL be weighed, and a person asked. Artist names SHALL be compared whole. Text read from a file or a folder SHALL be bounded and made valid before it is stored or shown.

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
- **THEN** the folder waits for a person with the album, and nothing is added on that id's word

#### Scenario: Odd tags
- **WHEN** a file's tags hold a title of 5,000 bytes, a newline and bytes that are not UTF-8
- **THEN** the folder is read, the long value is left out, what is stored and shown is valid text without control characters, and nothing fails

### Requirement: An album recognition is unsure of waits for a person
A folder SHALL wait for a person, with one question on Music on disk, when two groups fit alike, when its tags name one album and its tracks fit another, when its release id names a release its files do not fit, when its files fit an album that nothing beyond the tracks names, or when one or two of its tracks fit by length and not by title (or the other way). The answers SHALL be each candidate ("It is Copperfen Nights") and "It is none of these"; an answer SHALL be acted on by the recognition job, never by the page. "It is ..." SHALL link only the files that are tracks of that album, and SHALL name the others, which stay unlinked. A folder that fits nothing SHALL be listed as not recognized with "Search for its album", which queues a search that a person asked for. Recognition SHALL never link a folder that a person said is none of its candidates, nor change a link a person made; a scan that misses a folder SHALL NOT delete a person's answer.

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
- **WHEN** a person answers "It is none of these"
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
(Not built in stage 4's first pull request: it is task 6.6, with "Delete this copy". Until then a second copy SHALL be listed on Music on disk only, and nothing SHALL delete it.) Duplicates SHALL list two folders recognized as one release group, with both paths, their formats and sizes. "Delete this copy" SHALL go to a confirmation page that names the folder and the number of its files and says that they go into the recycle folder of their disk, for how long; only after a person confirms SHALL the files be moved there, through the recycle folder as the other deletions of library files are.

#### Scenario: Two copies
- **WHEN** two folders are recognized as "Copperfen Nights"
- **THEN** Duplicates lists both, and no file of either is moved until a person confirms "Delete this copy" for one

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
