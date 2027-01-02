# Find and download music

This page shows you how to switch the Music module on, choose how Axis
names albums, give MusicBrainz a contact, find an artist or an album, from
**Add music** or from the search box at the top of every page, and add
albums to the list of music that Axis looks after. It also shows you
how to read an album's page, how Axis searches your indexers for an album
and downloads it, why it chose a release, how Axis files an album into
your Music folder and writes its tags, what to do when a download waits
for you, how to choose
the edition whose songs count, stop looking for an album, and remove one.
The example artist is Bo Sample and the example album is "Copperfen
Nights". Allow about 10 minutes.

Axis searches your indexers for the albums that you want, sends the best
release to a download client, and imports the finished download: it
checks every audio file, matches the files to a release of the album, and
files the songs that the album lacks in its Music folder, with tags from
MusicBrainz.

## Before you begin

You need:

- An administrator account. Only administrators can switch the module on,
  and add, change or remove an album. Everyone who can sign in can see the
  albums, the artists and their states.
- Axis able to reach `musicbrainz.org` and `coverartarchive.org`.
  MusicBrainz gives the details of artists and albums, and the Cover Art
  Archive gives their covers, which it keeps at the Internet Archive
  (`archive.org`). Neither needs an account or a key.
- To download albums: an indexer that offers music and a download client,
  set up as in
  [Connect indexers and download clients](03-connect-indexers-and-download-clients.md),
  or slskd, set up as in [Get music from Soulseek](45-get-music-from-soulseek.md),
  and a library folder for Music. An album can wait without a library
  folder, but Axis searches only for an album that has one.

## Switch the Music module on

1. Open **System**, then **General**, then **Modules**.
2. Switch **Music** on.

**Media** now has a **Music** section with the pages **All**, **Artists**,
**Wanted** and **History**, and **Add music**, **Format profiles** and
**Music settings** for administrators. The search box at the top of every
page gets a **Music** choice in **Search in**, and its results a **Music**
tab.

While the module is off, Axis asks MusicBrainz nothing, and the albums that
you added stay with their history until you switch it on again.

## Choose how albums are named

Choose the naming before Axis files any album, because a later change
applies only to what Axis files from then on.

1. Open **Media**, then **Music**, then **Music settings**.
2. In **How albums are named**, choose one of the four names. Each shows an
   example:

   | Name | Example |
   | --- | --- |
   | Artist/Album (Year)/NN - Title | `Bo Sample/Copperfen Nights (2019)/03 - Example Light.flac` |
   | Artist/Artist -Year- Album/NN - Title | `Bo Sample/Bo Sample -2019- Copperfen Nights/03 - Example Light.flac` |
   | Artist/Year - Album/NN - Title | `Bo Sample/2019 - Copperfen Nights/03 - Example Light.flac` |
   | Artist/Album/NN - Title | `Bo Sample/Copperfen Nights/03 - Example Light.flac` |

3. Select **Save the naming**.

Until you choose, Axis uses the first, and **All** reminds administrators
to choose. Axis never renames or moves a file that is already in a library
when you change the naming.

## Give MusicBrainz a contact

MusicBrainz asks every application that uses it to name a contact, so that
it can reach the person who runs it when something goes wrong. Its rules
are on its page
[Rate limiting](https://musicbrainz.org/doc/MusicBrainz_API/Rate_Limiting),
which **Music settings** links to.

1. Open **Music settings**.
2. In the **MusicBrainz** card, type an email address of yours, such as
   `music@example.org`, or the address of a web page of yours, such as
   `https://music.example.org`, in **Contact for MusicBrainz**.
3. Select **Save the contact**.

Without a contact, Axis names the Axis project's address, and the card
recommends that you set your own. Axis sends the contact to MusicBrainz and
to its Cover Art Archive, and to no one else: when the Cover Art Archive
sends Axis on to the Internet Archive for a cover, Axis names itself there
without the contact.

MusicBrainz's rules allow one request a second. Axis asks MusicBrainz at
most once every 1.25 seconds for the whole installation, which keeps it
clearly under that rule. A look-up that a person waits for goes before the
work that Axis does in the background. A person's look-up waits at most
four seconds for its turn while other requests are sent, and longer while
Axis opens its connection to MusicBrainz. When MusicBrainz asks Axis to slow down, Axis waits as long as
MusicBrainz says before it asks again.

At times MusicBrainz is busy with everyone's requests and turns some of them
away, whoever asks. Axis then asks again by itself at the same pace: up to
six times, within about eight seconds, for a look-up that a person waits
for.

## Find and add an album

1. Open **Media**, then **Music**, then **Add music**.
2. In **Artist or album**, type the artist's name, the album's title, or
   both with a dash between them, such as `Bo Sample - Copperfen Nights`.
3. Select **Find**.

   The page lists the **Artists** of that name, each with the words that
   MusicBrainz uses to tell artists of one name apart, such as "folk singer
   from Example Bay". Below them, **Albums** shows each album with its type,
   its year and its artist.

   The page opens at once with the artists and albums that match and that
   Axis has stored already. An artist with albums in Axis has a mark that
   says how many. Meanwhile, Axis asks MusicBrainz for the artists and for
   the albums. Neither waits for the other, and each list fills in by itself
   when its answer comes. You can add a stored album without waiting.

   When MusicBrainz is busy, the list says "MusicBrainz is busy. Axis is
   asking again." You don't have to select **Find** again: Axis asks again
   by itself, with a longer pause each time, for about a minute while the
   page is open. After that, the list says that Axis has stopped, and has a
   **Try again** button.

   In a browser that doesn't run scripts, the page waits up to four seconds
   for MusicBrainz and shows the answer in the page. When the answer takes
   longer, reload the page to see it.

4. Choose a **Format profile** and a **Library folder** for the album. Both
   apply to the album that you add from this page. When there is only one
   library folder for Music, it is chosen for you.
5. Select **Add** on the album's card.

The album's page opens at once and says "Added to Music." An album is the
album itself, whatever its edition: Axis stores every edition that
MusicBrainz lists, and you can choose one on the album's page.

Axis gets the album's releases from MusicBrainz after the page opens, in
the background, at most one request every 1.25 seconds. Until they come,
**Releases** says "Getting its releases from MusicBrainz", and the page
fills in by itself when they come. You can also reload the page.

An album that Axis manages already shows its state on its card instead of
**Add**, and its card opens its page. Adding it again is refused, with a
link to its page.

## Find music from the search box

The search box at the top of every page finds artists and albums too, while
the Music module is on.

1. Type `Bo Sample` in the search box, and press Enter. To look for music
   only, choose **Music** in **Search in** first, or open the **Music** tab
   of the results.

   The **Music** section, or the **Music** tab, lists the **Artists** of
   that name, each with the words that tell artists of one name apart, and
   the **Albums** that Axis has stored whose title or artist matches, each
   with its type, its year and its artist.

   Albums that you have songs of come first, under **In your library**.

2. Select an artist's name to open its page in Music, where you can add its
   albums, or an album to open its page. An album that Axis manages opens its
   page in Music, with a link back to the results. Any other album opens its
   title page.

Axis asks MusicBrainz at most once every 1.25 seconds for the whole
installation, so the search box asks it little:

- When an administrator presses Enter, or chooses a tab or a kind, the
  results open at once with the artists and albums that Axis has stored.
  Axis asks MusicBrainz for the artists of that name meanwhile, and they
  appear by themselves. For a minute after that, the same words, in **All**,
  in **Music**, or on **Add music**, show the same answer without another
  request. To look for an album by its title on
  MusicBrainz, select **Find "Bo Sample" on Add music** below the results.
- While you type, the results that appear after each pause ask MusicBrainz
  nothing: they show the artists and albums that Axis has stored, and an
  administrator sees "Press Enter to look for artists on MusicBrainz too."
- Someone who isn't an administrator sees what Axis has stored, and Axis
  asks MusicBrainz nothing for them.
- The **Music** results appear in **All** and in the **Music** tab only.
  Axis doesn't look for music while another tab is open.

To see only the albums you have songs of, and their artists, select **In your
library only** under the tabs. Axis then asks MusicBrainz nothing, whoever
searches. See [Search your library
only](04-find-and-download-a-movie.md#search-your-library-only).

When MusicBrainz is busy, the results say so, and Axis asks again by itself,
as on **Add music**. When MusicBrainz doesn't answer, the results say
"MusicBrainz did not answer: ..." with a **Try again** button, and still show
the artists that Axis has stored.

## Add an artist's albums

1. On **Add music**, select the artist's name.

   The artist's page lists the artist's albums from MusicBrainz, grouped by
   type: **Albums**, **EPs**, **Singles**, **Live**, **Compilations**,
   **Soundtracks**, **Remixes**, **Demos** and **Other**. Each type has a
   list with the title, the year and the state of each album, and its heading
   says how many albums it holds. The studio albums and the EPs are ticked to
   start with. The other types aren't, and a line under the heading says so.

2. Tick the albums that you want, and untick the ones you don't. To change a
   whole type at once, select **Tick all** or **Untick all** under its
   heading. Your ticks in the other types stay as they are.
3. Choose a **Format profile** and a **Library folder**.
4. Select **Add these albums**.

Axis adds only the albums that you left ticked, all at once, and gets their
releases afterwards in the background, as for one album: twelve albums take
about twelve seconds. It doesn't add a later album of the artist by itself:
to add one, open the artist's page again. An album that Axis manages
already shows its state, such as **In your library** or **Wanted**, with a
link to its page, and has no box to tick.
Only the artist's own albums can be added from its page.

The first time that an administrator opens an artist's page, Axis asks
MusicBrainz for the artist's albums. When someone who isn't an
administrator opens it, Axis shows what it has stored and asks MusicBrainz
nothing. The same holds for an album's page: only an administrator's visit
asks MusicBrainz, or queues the work that does.

When MusicBrainz takes longer than four seconds, the page says "Still asking
MusicBrainz for the artist's albums", and draws itself again with the list
when it comes.

When MusicBrainz didn't answer, the page says so and has a **Try again**
button. Axis doesn't ask again on each visit: it waits five minutes before
an administrator's visit asks again. **Try again** asks now.

**Artists** lists the artists that have albums in Axis, as MusicBrainz
credits the albums now. An artist whose last album you remove leaves the
list. When MusicBrainz credits an album to another artist, the list follows
it when Axis refreshes the album's details.

## Sort your albums

Open **Media**, then **Music**, then **All**. Select a link after **Sort** to
order the list by **Title**, **Artist**, **Recently added**, **Release date**,
**Oldest release** or **Size**. Select a
letter above the list to jump to it. For what each order means, see
[Sort a list and jump to a letter](04-find-and-download-a-movie.md#sort-a-list-and-jump-to-a-letter).

To see only the albums of one artist or decade, use the filters above the
list. See
[Filter a list](04-find-and-download-a-movie.md#filter-a-list).

The list starts in order of album title, as the other lists do. Axis
remembers **Artist** once you select it.

## Read an album's page

An album's page shows its cover, its title and its artist, and its state
with why. Its cards are:

- **About this album**: when it first came out, its type, the release that
  its songs are counted against, its switch, its format profile, its
  library folder, and who added it and how. Administrators also see its
  actions: **Album settings**, **Search now** and **Search by hand** when
  it has a library folder, **Stop looking** or **Get this album**, and
  **Remove**.
- **Search**: when the next scheduled search may come, and what the last
  search found, each release with its verdict. See
  [Read why Axis chose a release](#read-why-axis-chose-a-release).
- **Blocklist**, for administrators: the releases that no search takes for
  this album.
- **Songs**: the songs of the release that they are counted against, disc
  by disc, with their lengths, and for each whether it is in the library.
  An administrator gets a player for each song that has a file, and
  **Play in another player**: see [Play music in Axis](40-play-music-in-axis.md).
- **Releases**: every edition that MusicBrainz lists, with its date, its
  country, its media and its number of tracks.
- **Album settings**, for administrators: its format profile and its
  library folder.
- **History**: what Axis and people did with the album.

The page ends with "Details from MusicBrainz", which links to the album's
page at MusicBrainz, and "the cover from the Cover Art Archive" when it has
a cover.

An album's state is one of these in this version:

| State | What it means |
| --- | --- |
| **Wanted** | Axis is to get the album's songs, and searches the indexers for it a few albums at a time. Without a library folder, it waits until it has one. |
| **Searching** | A search of the album is queued or running. |
| **Waiting to download** | A folder on Soulseek was chosen for it, and it waits for its turn. The page says what it waits for, such as slskd being busy. See [Get music from Soulseek](45-get-music-from-soulseek.md). |
| **Downloading** | A release of it is at a download client. The page names the release. |
| **To import** | The release finished downloading, and Axis is checking and filing its files. Axis searches for nothing else of the album meanwhile. |
| **Waiting for you** | The download's import asks you a question, on the album's page: see [When a download waits for you](#when-a-download-waits-for-you). |
| **In library** | Every song of the release that its songs are counted against is in the Music folder. Axis doesn't search for it. |
| **Partly in library** | Some of its songs are in the Music folder, and its switch is off: Axis doesn't look for the others. With the switch on, the album is **Wanted**, and its page says how many songs it lacks. |
| **Not out yet** | The album comes out later. The page says when: Axis looks for it from then. |
| **Not wanted** | Its switch is off: Axis doesn't look for it. |
| **Needs attention** | MusicBrainz no longer lists the release that you chose for it, or lists it under another album now: choose another, or use the reference release. Or Axis searched for it 20 times without finding a release that its format profile accepts: see [Search for an album and download it](#search-for-an-album-and-download-it). |

An administrator who opens a **Waiting for you** album sees a **Waiting
for you** card with the question and its answers.

## Search for an album and download it

Axis searches for wanted albums by itself. Every 15 minutes, the scheduler
takes at most five albums, those never searched first and then those
searched least recently. It leaves out an album that is switched off, not
out yet, has no library folder, has a download in flight, or has every
song in the library. Adding an
album searches nothing at once: the next run of the scheduler takes it.

Each search of one album that grabs nothing doubles the wait before the
next, from 6 hours up to 7 days. After 20 searches in a row without a
release that its format profile accepts, the album reads **Needs
attention** and is searched once a week. **Needs attention** then has one
notice that names the album, says why, and links to its page. Its weekly
searches don't tell you again, and a grab of the album ends the notice. A
grab, or a change of its format profile, starts the count over.

A search asks MusicBrainz nothing: Axis searches with the artist and the
title that it stored when you added the album. It asks only the indexers
that offer music, and only in their music categories, such as Audio, MP3
and Lossless, never in music videos or audiobooks:

- An indexer whose capabilities offer a music search with an artist and an
  album is asked for both. A compilation of Various Artists is asked for by
  its title alone.
- Any other indexer that lists music categories is asked for the words
  "artist album", such as `Bo Sample Copperfen Nights`.
- An indexer that lists no music category is not asked.

Among the built-in sites, The Pirate Bay is asked in its Music and FLAC
categories, and YTS and EZTV have no music. A site definition is asked for
an album when it has a music search.

When no indexer has a release of a format that the profile prefers, Axis can
ask Soulseek too, through an slskd that you run. It's off until you switch it
on: see [Get music from Soulseek](45-get-music-from-soulseek.md).

On an album's page, the **About this album** card has two buttons for an
administrator, once the album has a library folder:

- **Search now** queues a search of the album ahead of the scheduler's, and
  grabs the best release the format profile accepts, as the scheduler
  would.
- **Search by hand** lists every release the indexers answer, grouped by
  what the format profile and the fixed rules make of each. It grabs
  nothing by itself. From its list, **Grab this one** sends a release with
  the format profile set aside, and **Grab it by force** sends a release
  that a rule about its name rules out, such as one whose name marks a
  single, once you confirm that it's the album. **Block this release** puts
  a release on the album's blocklist.

The **Blocklist** card on the album's page lists the releases that no
search takes again: one that failed to download, one you blocked, or one
whose download stalled. Select **Take it off the blocklist** to let a
search take it again.

When the download finishes, the album reads **To import**, and Axis
imports it: see [How Axis files an album](#how-axis-files-an-album). When
the download client loses the download before it's imported, or someone
removes it there, Axis closes the grab and searches for the album again.

These settings are in the **Music settings** card under **System**, then
**General**, then **Settings**:

| Setting | Default | What it does |
| --- | --- | --- |
| **Album searches per 15-minute run** | 5 | How many albums one run of the scheduler searches for. |
| **Shortest time between two searches of an album** | 6 hours | Where the doubling starts. |
| **Longest time between two searches of an album** | 7 days | Where the doubling stops. |
| **Give up on a stalled album download after** | 6 hours | A download that hasn't grown for this long is put on the album's blocklist, removed from its download client with its data, and the next best release is sought. |
| **Prefer album releases from** | Usenet, then torrent | Between two releases the format profile ranks equal, the one from the kind of source that comes first is taken. It never makes Axis take a lower format. |
| **Usenet retention for album searches, in days** | 0 | How long your Usenet provider keeps articles. An older Usenet release is refused. 0 means not known. |
| **Share of MusicBrainz's requests for followed artists** | 50 | The share, in percent, of the requests that MusicBrainz allows Axis in an hour that the daily read of followed artists may use. See [Follow an artist](42-follow-an-artist.md#when-axis-looks-for-new-albums). |

## Read why Axis chose a release

The **Search** card on an album's page lists what the album's last search
found. A line above the table says when it ran, who asked for it, and what
came of it: for a grab, the release that was sent and why it was ranked
above the next one, such as "its format: FLAC comes before MP3 320 in the
format profile". Each row is one release with its **Format**, its
**Size**, the indexer it came **From** with the number of seeders of a
torrent, and its **Verdict**: **Accepted, ranked first.**, **Accepted.**,
or each reason it was refused.

### How Axis knows that a release is the album

Axis reads a music release's name with a reader of its own. It finds the
artist, the album's title, a year, the format that the name states, such
as FLAC, 24-bit or MP3 V0, and the words that mark a kind of release: a
single, an EP, a live recording, a soundtrack, remixes, demos, a bootleg, a
compilation of Various Artists, a discography, or a remaster, a reissue or
a deluxe edition.

A release is the album when all of these hold:

- It names the album's artist. Case, punctuation and accents don't count.
- Its title is the album's title, or the title of one of the album's
  releases at MusicBrainz, such as a deluxe edition's.
- The marks of a kind agree with the album's type. A release marked as a
  single isn't an album, and one marked as live isn't a studio album. A
  remaster, a reissue or a deluxe edition is the same album. The whole
  title counts: `Bo Sample - Copperfen Nights Live (2021) [FLAC]` names the
  album "Copperfen Nights Live", not "Copperfen Nights".
- No other album of the artist that Axis has stored fits as well.

A year in the name refuses nothing, unless it comes before the album first
came out: a remaster of 2024 of an album of 2019 is the album.

Sometimes an artist has two albums of the same title, such as a debut and
a later album named after the band. Every release of that title then fits
both, and Axis can't tell which album the files are. No search takes such
a release by itself. **Search by hand** lists it with **Grab it by force**,
and its row says that it fits the other album as well. If you know that the
release is the album you want, grab it by force: the confirmation page says
what is set aside, and the grab is made when you confirm.

### What is never taken

These rules hold whatever the format profile says:

| Verdict | Why |
| --- | --- |
| "it is not this album (it is another album of Bo Sample: Tidewater Almanac)" | The name gives another album of the same artist that Axis has stored. You can grab it by force from **Search by hand**. |
| "it is not this album (it is another album: Copperfen Nights Live, not Copperfen Nights)" | The name's whole title is another title. You can grab it by force. |
| "it is not this album (it is by ..., not Bo Sample)" | The title fits, but the name gives another artist. You can grab it by force. |
| "it could be more than one album (it fits Copperfen Nights (2023) as well, another album of that title by Bo Sample) ..." | Another album fits the name as well. You can grab it by force. |
| "it is another kind of release: its name marks a single, and Copperfen Nights is an album" | The name marks another kind than the album's type. You can grab it by force. |
| "its name gives the year 2015, before the album first came out, in 2019" | A release of an album can't be older than the album. You can grab it by force. |
| "its indexer files it as an audiobook", "its indexer files it as a music video" or "its indexer does not file it under music" | The indexer gave it another category. A release filed under Audiobook or Music videos counts as that even when it's filed under Audio as well. You can grab it by force. |
| "its name says it is a discography, many albums, not this album" | The release holds many albums. |
| "it is an image of each disc with a cue sheet, which Axis does not split into songs" | Axis takes one file for each song. |
| "the name ends in a program's extension (.exe and the like)" | It isn't music. |
| "its name cannot be read as an album's ..." | The name is longer than 512 bytes, or holds a character that Axis can't read, so Axis can't tell what it is. |

No one can grab a release by force that one of the last four rules refuses.

### What the format profile decides

A format profile refuses a release when:

- Its name states a format that the profile doesn't take, such as MP3 V2
  under **Lossless**.
- Its name states no format, and its indexer's category doesn't tell one
  that the profile takes.
- Its size doesn't fit the album: Axis divides the size by the album's
  length, and refuses a release with fewer kilobits a second than its
  format has at the least, or with more than three times what the format
  can have, such as several albums or a video.
- It's a Usenet release older than your provider's retention.
- Its name has a word the profile refuses.

A format that the profile accepts but doesn't prefer, such as FLAC under
**MP3 first** or MP3 V0 under **Lossless**, waits: its verdict says
"accepted from" the day that the wait ends. The wait counts from the
album's first search that an indexer answered. A search that was skipped,
such as one of an album that isn't out yet, or one that met only the
indexers' errors, doesn't start it. A change of the album's format profile
starts the wait over, from the next search. Axis searches the album again
when the wait ends.

The profile ranks the releases it accepts:

1. By the place of their format in the profile. Under **MP3 first**, MP3
   V0 comes before MP3 320, and both before FLAC. Under **Lossless**, FLAC
   comes before FLAC 24-bit, and both before MP3 320.
2. A release whose name gives every disc of an album of several discs.
3. The order of the kinds of source set in **Prefer album releases from**.
4. The most seeders, for a torrent, or the youngest post, for Usenet.
5. The newest.

A torrent whose indexer says that no one seeds it comes after every other
release. For example, a search that finds
`Bo Sample - Copperfen Nights (2019) [MP3 320]` on Usenet and
`Bo.Sample.Copperfen.Nights.2019.FLAC-GRP` on a torrent indexer, under
**Lossless**, grabs the FLAC torrent: its format comes first, so the
preference for Usenet doesn't lift the MP3 above it.

Axis never replaces an album that it has with a better release by itself. You
can do it: see [Replace an album's files with a
download's](#replace-an-albums-files-with-a-downloads). Once a release is
grabbed, the album's search stops until that download is gone. Under **MP3
first**, a FLAC release taken after the wait stays, even when an MP3 V0
release turns up later.

## How Axis files an album

Axis imports a finished download of an album as a whole, through the same
import queue and settings as movies and books (see [Imports, leftovers and
cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md)):

1. It looks at the download's files, up to four folders deep and 200
   files. It reads every audio file from inside, in the same sandboxed
   helper that reads videos, for its codec, its length and its tags.
2. It checks the files. A download is refused when:
   - a file doesn't decode;
   - a file's name says one format and its stream is another, such as an
     MP3 named `.flac`;
   - its files are of more than one format, or of a format that the
     album's format profile doesn't take, judged as at the search: FLAC
     by its bit depth, and MP3 and the other lossy formats by their bit
     rate;
   - its audio is inside an archive, which Axis doesn't unpack, or it holds
     no audio at all;
   - it is one long file with a cue sheet, which Axis doesn't split;
   - its tags name another artist;
   - its files match no release of the album, or are far off the nearest
     one.
3. It matches the files to the releases of the album that MusicBrainz
   lists, by their tags (the track and disc numbers, the titles, the
   MusicBrainz ids) or by their names when they have no tags, and by their
   lengths. A CD or vinyl rip is given a few seconds more for the gaps
   between tracks. When you chose a release for the album, the files are
   matched to that release alone.
4. It files the songs that the album lacks, and leaves any song that the
   album has already with the download. It never replaces a file: when a
   file is already at a song's name, or at the same name in other capital
   letters or another Unicode form, that song isn't filed and the import
   says so. The album's history says which release matched and how close.
5. It removes the download from its download client, unless it is a torrent
   that you leave seeding. What is left of a Usenet download, or of a torrent
   whose files Axis moved, such as the cover, the cue sheet and the rip log, is
   deleted with the download's folder, and not kept in the recycle folder.
   Axis deletes that folder only when it can account for every file in it: the
   songs it filed, and small pictures, notes, logs, lists and checksums. Any
   other file keeps the whole folder, such as a song that wasn't filed, a PDF,
   a video or an archive. The folder also stays when Axis can't tell that it is
   this download's alone. A download from Soulseek, and a torrent
   that was hardlinked or copied and that its client then removes, go whole,
   with any song that wasn't filed. See
   [What is left of an album's download](05-imports-leftovers-and-cleanup-jobs.md#what-is-left-of-an-albums-download).

A refused download files nothing: Axis puts its release on the album's
blocklist with the reason, removes the download from its download client
with its files, and searches for the album again. No notice is made for
it. A download that brings part of what the album lacks, or fits it only
in part, waits for you instead.

Axis never refuses a download that has filed songs already, for example
when an import that was stopped is tried again: what was filed stays, the
import ends **Partly imported**, the download stays with its download
client, and its release isn't put on the blocklist. A download of an album
that has every song already files nothing: its import is closed, the
download stays with its download client, and its release isn't put on the
blocklist. If you grabbed that download yourself and prefer its files, see
[Replace an album's files with a download's](#replace-an-albums-files-with-a-downloads).

When you grabbed a release yourself, with **Grab this one** or **Grab it
by force**, what you set aside at the grab stays set aside at the import:
the format profile isn't asked, and a download that fits the album only
far off waits for you instead of being refused. A file that doesn't decode,
a name that claims another format, mixed formats, an archive, a cue sheet
image and another artist's files are still refused.

Albums are filed as the naming choice says, for example
`Bo Sample/Copperfen Nights (2019)/01 - Copperfen Nights.flac`. A release
of more than one disc has a folder for each disc, such as `Disc 1` and
`Disc 2`. The names are made from MusicBrainz's details only, never from the
download's file names or tags, and characters that a file system refuses
are replaced. When the Music folder already has a folder for the artist,
in any case, such as `bo sample`, the album goes into it, and nothing that
is there is moved or renamed. No name starts with a dot, and a name that
Windows keeps for a device, such as `CON`, gets `_` after it.

When the album's own folder is in your library already with songs that
Axis didn't file, such as your own copy of the album, Axis files nothing
into it and the download waits for you: see [When a download waits for
you](#when-a-download-waits-for-you). Axis looks in the folder itself
before it files anything, so this holds even for a Music folder that
hasn't been scanned yet. An empty folder, or one with no audio file in it,
is filed into.

The album's folder gets `cover.jpg`, the cover that its page shows, when
the folder has no cover of its own: a `cover`, `folder`, `front` or
`albumart` picture in JPEG or PNG, in any capital letters.

After the import, the download is removed from its download client as
after the import of a movie: a Usenet download always, and a torrent as
the import settings say.

## How Axis writes an album's tags

When **Write tags at import** is on, which is the default, each MP3 or
FLAC song that an import files gets its tags from MusicBrainz and the
release that its files matched:

- the song's title and artist, the album's title and album artist, and
  the track and disc numbers with their totals;
- as the date, the year that the album first came out, and as the original
  date, the full date of that first release where MusicBrainz has it. For a
  reissue, Axis doesn't write the reissue's own date: MusicBrainz's id of the
  release says which edition it is;
- MusicBrainz's ids of the release, the release group, the recording, the
  track, and every artist of the song's credit and of the album's, and the
  release's type, status, medium, barcode, catalogue number and label;
- for an album of various artists, the compilation flag.

Songs that you put into an import folder are filed as they are, byte for
byte, even with **Write tags at import** on, unless the folder's own
switch **Tag what this folder brings in** is on. See
[Tag what this folder brings in](44-put-music-into-an-import-folder.md#tag-what-this-folder-brings-in).

A song of several artists, such as "Bo Sample feat. Ada Example", gets the
id of each artist, in the credit's order. A release of several types, such
as a live album, gets each type in lower case, the main type first. Axis
writes both as MusicBrainz Picard does, so that players and Navidrome read
them the same way.

Axis writes these tags itself. It doesn't run another program for them.
It writes a new file beside the album's folder that holds Axis's tags, and
then every other byte of the download's file as it was: the audio, the
pictures, and every tag that Axis doesn't write, such as the genre, the
composer, comments, lyrics, ratings, ReplayGain and the encoder's tags, in
the same order. An earlier value of a tag that Axis writes is replaced,
in each spelling that taggers use for it. For example, a FLAC file's
`MUSICBRAINZ_ALBUMID` and `MUSICBRAINZ ALBUM ID` are both replaced by
Axis's one `MUSICBRAINZ_ALBUMID`.

When MusicBrainz has no value for an id or a fact of the release, such as
the label, the medium or the catalogue number, what Axis does depends on
the file's own release id:

- If the file was tagged for the same release, its value stays, because
  it's about the release that Axis matched.
- If the file was tagged for another release, or has no release id, Axis
  removes the old value, so that the file can't mix two releases. This
  includes the release's country, script, ASIN and disc id, which Axis
  doesn't write.

A file's own title, artist, number or date stays when MusicBrainz has
none, whatever release the file was tagged for.

- An MP3 file keeps the version of its ID3 tag: a version 2.3 tag stays
  2.3, and a version 2.4 tag stays 2.4. An MP3 file without a tag gets a
  version 2.3 tag, which most players read. An ID3 version 1 tag or an
  APEv2 tag at the end of the file, such as the one that MP3Gain writes,
  stays as it came, so a player that reads those tags first shows the
  download's values.
- A FLAC file keeps its other blocks, such as its pictures, its seek table
  and its cue sheet, in their order, and the name of the program that
  made it.

Axis doesn't put a cover into the files. It writes the album's cover as
`cover.jpg` in the album's folder, and the pictures that a file has stay
in it.

Before Axis writes anything, it finds where the download's audio begins a
second way, with code that is separate from the code that reads the tags,
and the two must agree. After the write, Axis reads the new file back and
checks it against the download's file, which it reads again from the
disk: its audio must be the download's byte for byte, every tag that Axis
doesn't write must be there with the same bytes in the same order, each
tag that Axis wrote must read back as written, and the file must be the
size that Axis expected. Then the file is flushed to the disk and read
back once more, and its checksum must be the checksum of the bytes that
were checked. Only then does the file take the song's name, and only then
can a moved download's file be deleted. A song whose new file fails any
check is filed as it came from the download, with its own tags, and the
album's page says **Filed without tags**, with how many songs and why.
When every song of an import is filed without tags because its file
failed a check, **Needs attention** has a notice for the album that links
to its page.

### When a song is filed without tags

Axis files a song as it came, with its own tags, in each of these cases.
The album's page says **Filed without tags** and gives the reason. Only an
Ogg Vorbis, Opus or M4A file raises no notice, because there is nothing to
fix.

| File | What Axis found |
|---|---|
| Any | A file that isn't MP3 or FLAC, such as Ogg Vorbis, Opus or M4A. Axis writes tags into MP3 and FLAC files only. |
| Any | A file whose bytes aren't those of the kind that its name and the probe say. |
| Any | Tags that take more than 16 MiB, such as very large pictures, or more than 4,096 tags, frames or blocks, now or once Axis's tags are added. |
| Any | Tags that are cut short: the tag or a block says it's longer than the file. |
| Any | Audio that doesn't begin, by the second reading, where the tags end. |
| Any | A new file that fails a check: its audio isn't the download's, a tag that Axis doesn't write isn't kept as it was, a tag that Axis wrote doesn't read back, or its size isn't the size that Axis expected. |
| Any | A download's file that changed while Axis wrote the song. |
| Any | A new file that, read back from the disk, isn't the file that Axis checked: its checksum differs. |
| Any | Not enough room on the disk for a copy of every song of the album (the whole album is filed the old way). |
| MP3 | An ID3 version 2.2 tag, or a version that Axis doesn't know. |
| MP3 | A tag that is unsynchronised, has an extended header or a footer, is marked experimental, or has a flag that Axis doesn't know. |
| MP3 | A tag whose size isn't written as ID3 writes it. |
| MP3 | A frame that is compressed, encrypted or unsynchronised, or that has another flag that Axis doesn't write or know. |
| MP3 | A frame whose name isn't four capital letters or digits. |
| MP3 | In an ID3 version 2.4 tag, a frame whose size is written the way that version 2.3 writes it, as old versions of iTunes did. |
| MP3 | An ASPI or SEEK frame, whose positions in the file would be wrong once the tag changes size. |
| MP3 | A frame that runs past the end of its tag, or a tag that ends inside a frame's header. |
| MP3 | A byte other than zero after the tag's padding begins. |
| MP3 | An empty TXXX frame, a TXXX frame whose name Axis can't read, or a UFID frame whose owner's name doesn't end. |
| MP3 | A second ID3 tag right after the first, or an ID3 version 2 tag at the end of the file. |
| MP3 | No audio after the tag, or bytes between the tag and the first audio frame that aren't zeros, such as junk that another program left. |
| FLAC | An ID3 tag before the FLAC data. |
| FLAC | Metadata that doesn't follow the FLAC format: a first block that isn't STREAMINFO, a second STREAMINFO or comment block, a block of an invalid type, or a block or a comment that runs past its end. |
| FLAC | A padding block that holds anything but zeros, such as audio that a wrong length covers. |
| FLAC | No audio after the metadata, or bytes there that aren't FLAC audio. |
| FLAC | Comments that would grow past the largest block that FLAC allows. |

Axis writes only the songs that the import is filing. It never writes a
file that is in your library already, your own songs in an album's folder
included, and it never writes the download's files: a download that is
seeded stays as it is.

Writing tags costs a full copy of each song, and two more reads of it for
the checks. When a download is moved, the song is written into the
library as a new file and the download's file is deleted after the
import, as after a move to another disk.

When the download is on the same disk as the Music folder, Axis writes a
new file for each song where it would otherwise move or hard link the
file, so the disk holds two copies for a while. Before the first song,
Axis checks that the disk has room for those copies and for **Free space
to keep when copying** (**Settings**, **Imports**). If it doesn't, Axis
files the album by a move or a hard link, as it does without tags, and the
album's page says that there was no room.

If you stop the import, or Axis stops, while a song is written or
checked, the write stops within a moment and Axis removes the unfinished
file. The song isn't filed, and the next run writes it again.

To file songs as they come, without Axis's tags:

1. Open **Media**, then **Music**, then **Music settings**.
2. In the **Tags** card, clear **Write tags at import**.
3. Select **Save the tags setting**.

The choice applies to the next import. Songs filed before keep the tags
that they have, and Axis doesn't write tags into files that are in your
library already.

## Fix the tags of files in your library

Fix tags is for the MP3 and FLAC files that are already in your Music
folders. Axis compares their tags with what MusicBrainz says, and shows you
what it would change. Once an administrator switches Fix tags on and confirms
a plan, Axis writes the changes into the files.

### Compare the tags

Comparing only reads your files. Axis doesn't write, move or rename any, and
you can compare while Fix tags is off. Only an administrator can compare
tags or see what a comparison found.

To compare one album, open its page and select **Compare tags** in the
**Tags** card. The comparison starts at once. When it's done, select **Open
the plan** in the card. The plan lists each file with every value that Axis
would change, add or remove: what it is now, what it would be after, and
why. It also says which files Axis would leave as they are, and why.

To compare more than one album:

1. Choose the albums:
   - For every album, open **Media**, then **Music**, then **Tag plans**, and
     select **Compare every album's tags**.
   - For one library folder, select its button on the same page. The buttons
     are there when more than one Music folder has songs.
   - For one artist, open the artist's page and select **Compare these
     albums' tags**.
2. Read the page that opens. It says how many albums and files Axis reads.
3. To start, select **Compare every album's tags**, or **Compare these
   albums' tags** for a folder or an artist. To go back, select **Leave
   them**.

A large collection takes hours, because a comparison gives way to other work.
Axis rests after each file. Before each album it waits, for up to a minute,
while an import, a conversion, a scan or the recognition of music runs. You
can leave the page: **Tag plans** lists each comparison and how far it is.
While you keep a comparison's page open, Axis updates how far it is every few
seconds, and the numbers of what it found every minute.

To stop a comparison, open it from **Tag plans** and select **Stop
comparing**. The albums compared until then stay compared. To compare the
rest later, select **Go on comparing** on the same page. Axis never goes on
with a stopped comparison by itself.

In a comparison, **Date** is the year that the album first came out, not the
date of the edition that you have. A file that says that year already, alone
or in a full date such as 2002-10-08, keeps its date as it is. A file with
another year, such as the year of a reissue, would get the first year. If
Axis doesn't know when the album first came out, it leaves the date alone. The
full date of the first release goes in **Original date**.

Axis compares an album in one comparison at a time. If you ask for albums and
a running comparison has at least one of them, Axis starts nothing. It
shows you which comparison that is and how far it is. To start yours, select
**Open the comparison**, select **Stop comparing** there, and ask again. You
can also wait until the other comparison ends.

You can compare tags while the setting **Read-only storage** is on, since that
only reads your files. The pages then say that nothing can be written while
the setting is on, and link to it. The files on a disk that is mounted
read-only, such as with `:ro` in the examples of the setup guide, are left out
of a comparison: you see no changes for them until the disk is mounted for
writing.

These are the outcomes that need something from you:

| What the page says | What to do |
|---|---|
| A file of the album changed since the last scan | Scan the album's library folder, and then compare the album again |
| Axis isn't sure which edition the files are | Choose the release on the album's page, and compare the album again. Until then, Axis would leave the facts of the release as they are |
| The songs are matched to another release than the one chosen for the album | Select **Match the songs again** on the album's page, and compare the album again |
| The songs are matched to more than one release | Choose a release that has all of the album's songs, and compare the album again. Until its songs are on one release, Axis leaves the album out |
| Axis isn't sure that the folder holds the album | Answer the question in **Music on disk** |
| An album could not be read | Look at the error, which names the file. Axis tries the album five times, over about two and a half hours, and goes on with the others meanwhile. In a comparison that was cancelled or stopped, Axis tries it again only after you select **Go on comparing** |

### Decide about one album

Make these choices on the album's plan. Only an administrator can make them.
Each one is saved with your name and the time, and none of them writes a file.

- **To keep a field as it is in the whole album**, select **Keep as it is** in
  a row of that field. Axis compares the album again. Some fields go together:
  for example, the MusicBrainz ids and the label are both part of **The
  release**. To take the choice back, select **Stop keeping** in the **Fields
  that you keep** card.
- **To leave the album out of every run**, select **Skip this album**. The plan
  and the album's **Tags** card then say who skipped it and when. To take the
  choice back, select **Stop skipping this album** in either place.
- **To decide about a song that may be another version**, look at the rows
  that Axis keeps because the song's length isn't its track's. Each row shows
  the value that MusicBrainz has. To use that value, select **Write it too**.
  To take the choice back, select **Keep as it is** in the same row. The choice
  counts only in a comparison of this album alone, and only while the song has
  the same length and is matched to the same track. A row that Axis keeps for
  another reason too shows that reason and has no such button. Neither does a
  song whose length Axis doesn't know.

If a running comparison has the album, Axis saves your choice and starts
nothing. When the plan is older than your choices, it says so. That includes
the fields that you keep in every album. In that case, select **Compare
again**.

The plan also tells you what a write would mean:

- A file with an ID3v2.4 tag stays ID3v2.4, and Axis keeps your own entries as
  they are.
- Old ID3v1 and APEv2 tags stay as they are.
- If the album has a file that Axis can't write, a run writes none of the
  album's files. Otherwise a player might show the album as two. To have the
  other files written all the same, select **Write the files Axis can**.
- If Navidrome serves the folder and the album's MusicBrainz id is new,
  Navidrome gives the album a new id. The star, rating and play counts move to
  the new id. An app that kept the old id sees a new album.

### See what a run would write

A comparison of more than one album has the **What a run would write** card
once it is no longer running.

1. In **Tag plans**, open the comparison.
2. For each field, check how many files would change. To look at examples,
   select **Show 10 changes**.
3. Tick the fields that you want. Axis ticks a field for you only when it adds
   values that a file lacks, or changes MusicBrainz ids. A field without a
   tick stays as it is.
4. Select **Count with these ticks**. The card then shows the files, the
   albums, the size and the time for the fields that you ticked, and the room
   on each disk.
5. To write the tags, select **Write these tags**. A page opens that says
   what happens, and nothing is written until you confirm there. The button is
   there once Fix tags is on and you looked at a first album. See
   [Write the tags](#write-the-tags).

Axis doesn't save the ticks. They are part of the page's address. The numbers
are for the first 100 albums, because you confirm at most 100 albums at a
time.

The page also lists the albums that a run would not write, and why. For
example, you skip the album, or it has a file that Axis can't write.

### Write the tags

Axis writes a tag only after an administrator confirms it on a page that lists
the files of an album, or the albums of a comparison. Before you switch Fix
tags on, check each disk that holds your music, as
[Switch Fix tags on or off](#switch-fix-tags-on-or-off) says.

Write one album first:

1. In **Music settings**, switch Fix tags on. **Read-only storage** must be
   off, and **Keep replaced files** must be at least a day.
2. Open an album that you can replace, and compare its tags. Compare it by
   itself: the plan of a comparison of many albums has no button for one album.
3. Open the plan, and read what Axis would change.
4. Select **Write these tags**. On the page that opens, you can choose the
   hours in which Axis writes, and whether each file keeps its date.
5. To start, select **Write these tags** there. To go back, select **Leave the
   files as they are**.
6. When the plan's page says that Fix tags wrote the album, play a few of its
   songs, and look at the album in your player.
7. If its songs, titles and cover show as you expect, select **They look
   right**. Axis asks this once, and you can't take the answer back.

After that you can write other albums, and up to 100 albums of a comparison
each time that you confirm.

Before you confirm a run of a comparison, its page also counts the files of
the comparison that Axis can't write, by reason, such as an ID3v2.2 tag or
another hard link. The run leaves each album with such a file as it is, whole.
To see the files, select the number beside a reason. For any run, the page
says how many of the files that it writes have an ID3v2.4 tag, or an old
ID3v1 or APEv2 tag, and what that means.

The new file gets the mode, the owner, the group, the access list and the
`user` extended attributes of the original. If Axis can't give it one of
these, it puts the album back. The date of the file's last change is the time
of the write, unless you tick **Keep each file's date** when you confirm. An
undo brings the original file itself back, with its date.

For each song, Axis makes a new file with the new tags, checks that its audio
is the original's byte for byte, and exchanges the two. The original goes to
the recycle folder of its disk. If a file fails a check, Axis puts the
album's originals back and goes on with the next album. If the server stops in
the middle, Axis finishes the album or puts it back after it starts again.

A file that another program holds or changes during the write can stay with the
new tags while the others get their originals back. The album's page then says
that it is written in part. If that happens to the first album, Axis writes no
other album until you undo that one and each of its files is the original
again. For the first album, choose one that no other program uses at that time.

#### Put the original files back

As long as Axis keeps the originals, you can undo what Fix tags wrote. Each
song is then the file that it was before, byte for byte. You can do this while
Fix tags is off, but not while **Read-only storage** is on.

1. Open the page of what you want to undo:
   - For one album, open its plan, and select **Undo this album**.
   - For all the albums of a run, open the page of the run, and select **Undo
     this run**.
2. Read what goes back, how long it takes, and which files stay as they are and
   why. Nothing changes until you confirm.
3. To start, select **Undo this album** or **Undo this run** there. To leave
   everything as it is, select **Keep the new tags**.

The undo works in the background, at the pace and in the hours of the run. The
page of the run says how far it is. Axis keeps the originals until the undo
ends. The files with the new tags go to the recycle folder, and Axis removes
them after the time that **Keep replaced files** says, and at least a day.

Axis reads every file of an album before the first of them changes places. An
album stays whole, with its new tags, when one of its files can't go back, for
example because another program changed the song after Axis wrote it, or because
its original is gone. To put back the others anyway, select **Put back the files
that can be** on the same page. A player may then show the album as two.

A disk that fails, or a program that writes into a song just after Axis read it,
can still stop an album in the middle. That album then has the old tags in some
files and the new tags in others. The page of the run says so, and Axis keeps
the originals that are left. You can undo the album again.

If the power is cut during an undo and the disk loses part of an original, Axis
keeps the file with the new tags as the song, and says so.

If a later run wrote the same album, undo that run first. The album's page then
offers the undo of the earlier run.

To stop, select **Stop the undo** on the page of the run. Axis finishes the
album in hand. The albums that it didn't come to keep their new tags, and you
can undo them later, as long as their originals are there.

If another program keeps a song open for writing, the undo waits for it. After
you select **Stop the undo**, it tries three times more, and then ends and leaves
that song's files where they are.

While an undo goes on, Axis starts no run and removes none of its albums. You
can't select **They look right** for an album whose undo you confirmed. When an
undo leaves no album that Fix tags wrote, the rule of the first album holds
again: you write one album, and look at it, before you write others. After
the originals are removed, you can still
[undo by the values](#write-the-old-values-back).

#### Write the old values back

After Axis has removed the originals of an album, it can't bring the old files
back. It can still undo **by the values**: it writes the old value of each field
that the run wrote into the files as they are now. The two undos differ:

- **Byte for byte:** Each song is the very file that it was, with everything in
  it. Axis offers this undo as long as it keeps an original of the album.
- **By the values:** The fields that the run wrote have their old values again.
  Everything else in a file stays as it is now: its pictures, its old ID3v1 and
  APEv2 tags, and values that the run didn't write. The order of the values in
  the tag and the empty room after them can differ from the old file's. If the
  song had no ID3v2 tag before the run, it keeps the tag that the run made,
  without the values of the run.

To undo by the values:

1. Open the page of what you want to undo:
   - For one album, open its plan, and select **Undo this album by the
     values**.
   - For all the albums of a run whose originals are gone, open the page of the
     run, select **Undo this run**, and find the **Undo by the values** card.
2. Select **Compare the old values**. Axis reads the files and compares them
   with the old values. It writes nothing. You can do this while Fix tags is
   off.
3. Look at the plan. It shows each value as it is now and after the undo.
   A value that you or another program changed after the run is **Kept**, and
   the plan shows its old value. To undo it too, select **Undo it too** on the
   album's page. Your choice counts for one write: if the value changes once
   more, before or after the undo, Axis keeps it again.
4. Select **Write the old values back**. For this step, Fix tags must be on and
   **Read-only storage** must be off.
5. Read what Axis writes, how long it takes, and how much room the originals
   need on each disk. To start, select **Write the old values back**.

This is a run of Fix tags like any other. Axis checks the audio of each new file,
keeps the files that it replaces for a time, and lets you undo the undo byte for
byte while it keeps them. The rule of the first album and the limit of 100 albums
for a run hold too.

Axis leaves a file as it is, and says why, in these cases:

- The song is another file than the one that the run wrote, for example because
  you replaced the album's files, or copied another recording over the song.
  Axis compares the length first, and then the whole audio. A file that you only
  renamed or gave other tags is still the same file. At the end of a file, Axis
  recognizes ID3v1, APEv2, and Lyrics3v2 tags, one of each. If another program
  adds anything else there, Axis takes the file for another one and leaves it.
- The song is in another album of Axis now.
- Its tag has another ID3v2 version than the one that the run wrote. Axis doesn't
  convert old values from one version to the other.
- The run didn't write it, or you already put its original back.

You can undo a run in parts. If you wrote back only some fields, kept a value, or
left a file out, open the page of the run again and undo the rest later. Axis
compares the files anew each time.

If a later run wrote the same album, undo that run first. After you undo it by
the values, you can undo the run before it: on the album's page, select **Undo
the earlier run by the values**. If you undid the last run only in part, that
button leads to the rest of it first. Values that you changed and keep don't
count as a rest: the button then leads to the run before. After you undo that
run too, the button leads back to the run with the values that you kept, and you
can still undo them.

You can also undo the run before it while a part of the later run is left. Axis
then keeps each value that the later run wrote and that you didn't undo, and the
plan says that a later run wrote it. This is also so if that value happens to be
the older one already. To get the older value back, undo the rest
of the later run first, and then the run before it.

If you skip the album in Fix tags, Axis doesn't write to it, and you can't undo
it by the values until you stop skipping it.

A run from before this version of Axis recorded less, which matters in two cases:

- **Old values:** The run didn't record the exact old form of a value that it left
  the same inside a field that it changed. Axis takes that value from the file if
  the field is still as the run wrote it and the value has the text that the run
  recorded. Otherwise, Axis keeps the field as it is now, and the plan says that
  the run didn't record all of the old value. Axis never guesses a value.
- **Audio:** The run didn't record which audio it wrote. Axis can then compare
  only the length, and takes another recording for the same song if the lengths
  differ by two seconds or less. If you replaced a song by hand after such a run,
  check its line in the plan before you confirm.

#### How long Axis keeps the originals

Axis keeps each original for as long as **Keep replaced files** says, and at
least a day, counted from the end of the write of its album. The album's page
says until when. Then Axis reads every song of the album. If each song is the
file that Axis wrote, or has the audio of its original with other tags that a
player can read past, the next hourly cleanup removes the album's originals,
all of them together. Right before that, the cleanup checks that the song is
still the file that Axis read. This goes on when Fix tags is switched off, and
stops while the Music module is off.

Axis keeps an original longer in these cases:

- The album is the first one, until you select **They look right**. If you
  remove the album from Axis, that answer isn't needed any more, and the rule for
  removed albums applies.
- The album is written in part, until a later run writes it whole.
- A song isn't at its place on the disk, is on another disk, or no longer has
  the audio of its original where a player finds it. The original can then be
  the only good copy.
- Axis can't open the song or its folder, for example because the folder is a
  symbolic link now, or its rights changed. The other albums of the disk aren't
  affected.
- Something changed an original in the recycle folder. Axis leaves both files
  where they are, and changes neither.
- The disk is offline or read-only, or another program holds the song.
- An undo that you confirmed still has to come to the album.

One such song keeps the originals of the whole album, without an end. The
album's page and the page of the run say which file it is and why, and a notice
says so for a week. Axis looks at the album again each day. When every song is
as it should be, the originals go. If you know better, you can
[let them go yourself](#let-originals-go-that-axis-keeps).

After a restart of the server, Axis can find that the power was cut before the
disk had stored a song that it wrote. It then puts that song's original back,
keeps the others of the album, and says so in the album's history.

If you remove an album from Axis, the same check decides about its originals,
once **Keep replaced files** has passed since the removal, and at least a day. If
a song is missing or damaged, or you moved the songs to the recycle folder with
the album, Axis keeps the originals without an end. The page **Originals that
Axis keeps** lists them from the removal on, with the name that the album had
and where each file is. You can let them go there at any time. They are in the
`.axis-recycle` folder at the top of the disk.

#### Let originals go that Axis keeps

Axis never gives up an original that can be the only good copy, so the ones
that it keeps without an end take up room until you decide. Let them go if you
played the songs and they are fine, or if you don't want the album any more:

1. Open **Media**, then **Music**, then **Tag plans**.
2. In the **Originals that Axis keeps** card, select **See these originals**.
   The card is there only while Axis keeps such originals. The page says for
   each album why Axis keeps them, where each file is, and whether Axis deletes
   them by itself later.
3. Select **Let these originals go** for one album, or **Let all of these
   originals go** at the end of the page.
4. Read how many originals go, of which albums, and when. Then select **Let
   these originals go**.

Like every replaced file, the originals then stay in the recycle folder for as
long as **Keep replaced files** says, and at least a day. The next hourly
cleanup after that deletes them for good, whatever the songs are by then. Until
then, you can copy them from the `.axis-recycle` folder. After that, you can't
get them back.

An undo byte for byte needs the originals. After you let them go, you can still
undo the album that way until the date on its page, and Axis then holds them
again. After they are deleted, you can only
[write the old values back](#write-the-old-values-back).

You can also delete such originals from the `.axis-recycle` folder yourself.
Axis notices within a day, and no longer counts them.

Axis can't undo what it wrote to an album that you removed. Undo it first if you
want the old tags back.

#### Room for the originals

The originals of a run can take up a share of each disk's free room, 50 percent
by default. When they reach it, the run waits until enough of them are removed,
and goes on by itself. A large collection on a small disk can take many days.
No other run can start in that time. The page that you confirm says how many of
the albums fit now, how many wait, and how many never fit. If none can be
written, there is no button.

An import comes first. When an import waits for room on a disk, or something
else took the room that Fix tags leaves free, the run pauses on that disk, and
a notice says so. Axis looks again every 10 minutes. If the other files are to
stay there, stop the run, and then select **Go on**: Axis then measures the room
anew.

If you switch Fix tags off, the run ends too, as with **Stop writing**.

#### Follow or stop a run

To see how far a run is, select **Open the run** on the page of the plan, or
select it under **The last runs of Fix tags** on **Tag plans**. The page of the
run says which album Axis is writing, what the run waits for and until when,
how much it keeps on each disk, and which albums it didn't write whole and why.

One notice says when a run ends. Another one names the albums that a run left
written in part. A third one names the albums with a song that wasn't as Fix tags
left it when the time of its original was over.

To stop a run, select **Stop writing** on the page of the run or of the plan.
Axis finishes the album in hand, or puts it back. You can take the run up again
later: see [Go on with a run that ended early](#go-on-with-a-run-that-ended-early).
If the disk of the album in hand is gone, or another program keeps one of its
songs open, Axis tries three times more, 10 minutes apart. Then it leaves the
album written in part, and the run ends.

#### Go on with a run that ended early

A run can end before it wrote all of its albums: you stopped it, you switched
Fix tags off, or there wasn't room. To write the rest:

1. Open the run's page, and select **Go on**.
2. Read the page that opens. It says how many albums and files are left, how
   much room they need on each disk, what the run has already written, and which
   albums it leaves out and why.
3. Select **Go on** there.

Axis writes no album twice. It compares each album again just before it writes
it, and leaves out one whose files or plan changed since. Compare such an album
again to write it. An album whose library folder you removed stays out too.

It stays the same run, with the hours and the pace that you confirmed, so
**Undo this run** puts back everything that it wrote, before and after.

If you undo the run, it can't go on. To write its albums after all, compare them
again, and confirm that comparison. If you undo only single albums of the run,
it can go on: it leaves those albums out, and the page names them, also the
ones that were undone only in part. An undo that put back nothing, for example
because another program kept a song open, doesn't end the run.

A run that was stopped before this version of Axis has no **Go on**: confirm its
albums again on the page of their plan.

#### When you remove a library folder or a disk

While Fix tags writes an album, a song's file has another file beside it for a
moment, and only Axis's own record says which is which. So you can't remove the
library folder or the disk from Axis until the album is finished. The page that
removes it lists the files. If Axis can't reach them, or another program keeps
one of them open, stop the run or the undo. Axis tries three times, 10 minutes
apart, and then leaves the files where they are. After that, you can remove the library folder. Axis deletes no file.

When Fix tags holds originals of songs there, the page lists the recycle folders
that they're in. You can go on, but Axis then can't put the old tags back. The
originals stay on the disk, and the run's page says where. If you remove only the
library folder, those that Axis was already about to delete are deleted when
their time is over. After you remove a disk, Axis deletes nothing on it. While
the disk is in Axis, you can [let the originals go](#let-originals-go-that-axis-keeps). If you
want the old tags again, undo the run first.

The removal applies to what the page lists. If Fix tags wrote another album in
the meantime, Axis removes nothing and names the new originals. Open the page
again to see all of them.

When only one library folder of a run is gone, **Undo this run** still puts back
the albums in the others. It names each album that stays, and why. If an album
has songs in the removed folder and in another one, the album can't go back
whole. **Undo this album** can still put back the files that Axis can reach.

If you removed an album from Axis while Fix tags held its originals, only Axis's
record of the disk says where they are. So Axis doesn't remove that disk while
it's connected and holds such originals. There are two ways to remove it:

- If you don't need the originals, [let them
  go](#let-originals-go-that-axis-keeps). The page lists them, with where each
  file is, as soon as the album is removed. After that, remove the disk.
- If you want to keep them, disconnect the disk. Then open the page that removes
  the disk, and remove it as gone for good. The page says in which folders the
  files stay. Axis deletes none of them.

#### Albums that Axis doesn't write

Axis doesn't write an album in these cases, and the plan says which one it is:

| What the page says | What to do |
|---|---|
| Nothing in one of its files says by itself that the file is the track | The file has neither the recording's MusicBrainz id nor the exact title of one track. This version has no button to confirm such a song |
| An earlier version of Axis compared it | Compare the album again |
| It changed since its plan | Compare the album again |
| Its files are on more than one disk | Nothing: Axis leaves the album as it is |
| There is not room on its disk | Free some room, or raise the share in **Music settings** |
| The originals that Fix tags keeps took up its share of the room | Too many of them wait for your answer, are of albums that are written in part, or are kept because a song isn't as it should be. Decide about those albums, [let the originals go](#let-originals-go-that-axis-keeps), or raise the share in **Music settings**. Then compare the album again |

### Choose what Fix tags keeps in every album

You can already make these choices. A comparison respects the fields that you
keep:

1. Open **Media**, then **Music**, then **Music settings**.
2. In the **What Fix tags keeps** card, tick each group of fields that Axis
   is to leave as it is in every album, such as **Title** or **Date**.
3. In the same card, type the share of a disk's free room, from 10 to 90
   percent, that Fix tags may use for the originals that it keeps. The
   default is 50 percent.
4. Select **Save what Fix tags keeps**.

An album that you compared before you changed these fields is not part of what
a run would write. Its plan says so. To bring it up to date, compare the album
again.

### Switch Fix tags on or off

Fix tags is off until an administrator switches it on. Before you switch it on,
check each disk that holds your music with `tests/fix-tags-on-disk.sh`, as
`tests/fix-tags-on-disk.md` in the source describes. Axis's own tests don't run
on your disks, and only this check shows that a disk does what a safe write
needs. If the check fails for a disk, leave Fix tags off.

To switch it on, select **Switch Fix tags on** in the **Fix tags** card. A page
says what the switch permits: Axis may write tags, only through a plan that a
person reviewed and confirmed. The switch itself writes nothing, and it
doesn't let Axis rename a file or a folder. Select **Switch Fix tags on** there, or **Leave it off**. To switch it off again,
select **Switch Fix tags off** in the card.

The **Settings** page for the whole of Axis doesn't show the switch, so that
nobody switches it on without reading that page.

### What Fix tags can't do

Axis leaves these files as they are, and says so in the plan:

- Ogg Vorbis, Opus and M4A files.
- MP3 files with an ID3v2.2 tag, which older versions of iTunes wrote, with
  an unsynchronised tag, or with an extended header. The plan names a few
  rarer forms too.
- A file with another hard link, such as a song that a torrent client still
  shares. A write would leave the other name with the old tags.
- A file on a disk that isn't ext2, ext3, ext4, XFS, Btrfs or tmpfs. That
  includes mergerfs, network disks, ZFS, NTFS and exFAT.
- A file of another owner, when Axis may not change owners or watch such a
  file for other programs. In a container it usually may not, so run Axis as
  the user that owns the music.

These limits hold for the files that Axis writes:

- Axis converts no tag to another version. An ID3v2.4 tag stays ID3v2.4, and
  an MP3 file without an ID3v2 tag gets ID3v2.3.
- Old ID3v1 and APEv2 tags stay as they are. Some players show their values
  for what the new tag doesn't have.
- When Axis isn't sure which edition an album is, it keeps the facts of the
  release until you choose one. When a song's length is more than 3 seconds
  from its track's, it keeps the song's title, artist and ids.
- A program that opens a song for writing while Axis writes it waits, for up
  to 45 seconds on most systems. Some programs give up before that. If a
  program changes only a song's mode or attributes, or empties the song, in
  the instant that Axis exchanges the files, the change can stay with the
  original in the recycle folder.
- A disk that says it stored data before it did, such as some USB disks, can
  lose the last steps of a write in a power cut. Axis checks the songs after
  the restart and puts a damaged one's original back, if the disk still has
  it. In a rare case the song can be lost, so keep a backup of music that you
  can't get again.
- After the originals are removed, Axis can't bring the old tags back.
- Fix tags doesn't rename files or folders to fit the new tags. To do that, see
  [Rename albums to the naming choice](#rename-albums-to-the-naming-choice).

## See the names that your albums would have

When you change the naming choice, or bring in music that was named
otherwise, Axis can show what each folder and file would be called. A plan
renames nothing until you confirm it. To have it done, see
[Rename albums to the naming choice](#rename-albums-to-the-naming-choice).

To make a plan:

- For one album, open its page and select **Show the new names** in the
  **Names of files and folders** card.
- For one artist, do the same on the artist's page.
- For every album, or for one library folder, open **Media** > **Music** >
  **Album names**, and select **Show every album's new names** or the
  button of the folder.

Only an administrator can make or open a plan. Axis reads the folders in the
background. Select **Look again** to see how far it is.

The plan lists every folder and file of an album with its name now and its new
name, below the library folder. Files that aren't songs, such as covers, cue
sheets, logs and booklets, are listed too: they keep their names and go where
their folder goes. A lyrics file with a song's name gets the song's new name.
A plan of many albums has several pages.

Axis leaves an album as it is, and says why, for example when:

- another file or folder already has a new name, or one that differs only in
  capital letters or in the way an accent is stored
- a song isn't matched to a track, or Axis isn't sure which album the folder is
- a song has another hard link, such as one that a torrent client still shares
- its songs are in several folders
- its disk isn't ext2, ext3, ext4, XFS, Btrfs or tmpfs, or the new folder is on
  another disk
- two albums would get the same folder

When an album's folder also holds songs of something else, the plan keeps the
folder where it is and gives only the album's files their names.

## Rename albums to the naming choice

Axis can give the files and folders of your albums the names that a plan
shows. It does that only for a plan that an administrator confirmed, and only
while **Rename albums** is on. Nothing else in Axis starts it.

### What stops working after a rename

- A playlist that names songs by their paths no longer finds them. That
  includes `.m3u` files, and the playlists of a player that keeps paths.
- A cue sheet, a log or a playlist in the album's folder still names the songs
  by their old names. Axis moves the file with its folder, and doesn't change
  what is in it. The plan marks cue sheets and playlists.
- A program that has the folder open, or that was told the old path, has to be
  told the new one. A torrent client is such a program. Axis leaves an album
  alone when one of its songs has another hard link.

In Axis itself, each song stays the same song: its page, its links and what
Axis knows about it stay. If you connected Plex, Jellyfin or Navidrome, Axis
tells it once which folder changed. There is one exception: if the album's old
artist folder was removed because it was empty, only the library folder is left
above it, and Axis doesn't ask for a scan of a whole library. The media server
then shows the old album until its own next scan.

### Switch Rename albums on

1. Check each disk that holds your music with `tests/fix-tags-on-disk.sh`, as
   `tests/fix-tags-on-disk.md` in the source describes. It moves the folder of
   a made-up album on your disk and back.
2. Open **Media** > **Music** > **Settings**, and in the **Rename albums** card
   select **Switch Rename albums on**.
3. Read the page that opens, and select **Switch Rename albums on** there.

The switch itself renames nothing. While storage is read-only, Axis renames
nothing either.

### Rename the albums of a plan

1. Make a plan, as in
   [See the names that your albums would have](#see-the-names-that-your-albums-would-have).
2. Read each folder and file on the page, and the albums that are left as they
   are.
3. At the end of the page, select **Rename these files**. This covers the
   albums on that page, not those on the next pages.

If anything in the plan changed after the page opened, Axis confirms nothing
and shows the plan again.

The run's page shows how far it is. For each album, just before its first
rename, Axis reads the folder again. If anything isn't as the plan says, such
as a new file or a name that is taken, the album keeps its names, and the run
goes on with the next one. **Stop the run** ends it after the album in hand.
You can confirm the albums that it didn't come to again from the plan.

Axis never replaces a file or a folder, copies nothing, and moves nothing to
another disk. If a rename fails in the middle of an album, Axis gives that
album's files their old names again. If the machine stops in the middle, Axis
finds each file after the restart and finishes the album or puts it back, even
if **Rename albums** is off by then.

A folder that Axis took everything out of, such as an artist's old folder, is
removed if nothing is left in it. A folder that holds anything stays.

### If an album is renamed only in part

In a rare case Axis can neither finish an album nor put it back, for example
when another program took both names of a song, or a song or the album's folder
disappeared. **Needs attention** then names the album, its folder and the first
of its files, and links to the run. The run's page lists every file of the
album that isn't at its old name, with its old name and the name that it has.

A file that has neither name has a temporary one that starts with
`.axis-partial-`. It is your song, so don't delete it. What to do:

- **A name is taken.** Make one of the file's two names free. Axis gives the
  file that name within about an hour.
- **The album's folder isn't there.** Put the folder back at the path that the
  page shows. If you no longer have the folder, make one at that path and move
  the same files into it, with the names that they have. Axis finds it within
  about an hour, and gives each file its old name. Until then, imports and Fix
  tags don't wait for the album.
- **You only have copies of the songs,** for example from a backup, or you
  changed a song since. Axis can't prove that those are the album's files, so it
  renames nothing in that folder. Give each file its old name yourself, from the
  list on the run's page, and scan the library folder. The notice stays until
  the album is renamed again or you remove the album from Axis.
- **Axis can't read the folder,** for example because the disk has a bad spot
  there. If the run still goes on, stop it. Axis tries three times, 10 minutes
  apart. After that nothing waits for the album any more, Axis still tries every
  hour, and you can remove the album, its library folder or its disk from Axis.
  The page that removes it lists what stays where, and no file is deleted unless
  you choose that for an album.
- **A song isn't there.** If the page says that the song was last at a
  temporary name, put it back at that name, and Axis renames it within about an
  hour. Otherwise, put it back at its old name and scan the library folder.

A run of Fix tags that comes to such an album tries again twice, 10 minutes
apart, and then leaves the album out and says why.

Axis's own record is what says which file is which. So you can't remove the
library folder, its disk or the album from Axis while Axis can still put the
files right. If the album's folder is gone or can't be read, or if you say that
the disk is gone for good, the page that removes it lists the files first. If you switch the
Music module off, a page lists them too, and Axis goes on when you switch it on
again.

### Tags first, then names

To do both, write the tags with
[Fix tags](#fix-the-tags-of-files-in-your-library) first, and then make the
plan of names. A plan of names that you made before the tags were written is of
no use after that, because Axis replaced the files.

Axis never does both to an album at once, since a player that sees new tags and
new names together takes a song for a new one, and can lose its play counts and
ratings:

- An album that a run of Fix tags is still to write waits with its rename.
- After either step, the other one waits until Plex, Jellyfin or Navidrome was
  told of the folder and nothing more was sent for a while. That is the time in
  **Wait before telling the media servers about a folder**, 30 seconds by
  default.

The run's page says what an album waits for.

### Undo a rename

Open the run from **Album names**, and select **Undo this run**. To undo one
album of several, select **Undo this album** in its row. A page says what goes
back. Confirm it there.

An undo gives each file its old name and moves the folder back, whether or not
**Rename albums** is on. The page lists each file with both its names. Files
that you put into the folder since go with it. A song that you moved or renamed
yourself stays where it is, and the page lists it. If the folder that the album
was in is gone, Axis makes it again. You can undo the albums of a run in any
order. If you renamed an album twice, undo the later run first.

An undo waits until your media servers were told of the rename. If a server
doesn't answer, Axis gives up on it after about 31 minutes, so the undo of a
rename that just ended can wait that long. The run's page says so.

## When a download waits for you

A download waits for you when:

- it brings some of the songs that the album lacks and not the others;
- some of its tracks fit the album by length and not by title, or the
  other way;
- its tracks fit the album, and its tags name another album at
  MusicBrainz;
- the album's folder in your library has songs that Axis didn't file;
- you grabbed it yourself, and it fits the album only far off;
- it can't be filed as it is, for example because it has more files than
  Axis matches by itself.

The album reads **Waiting for you**, and **Needs attention** has one
notice that names the album and links to its question. Other albums'
downloads and searches go on meanwhile; the album's own searches wait for
your answer.

To answer, open the album's page. The **Waiting for you** card says what
the download brings:

- **File these songs** opens a page that says what filing does. Select
  **File these songs** there: Axis files the songs that the album lacks,
  replaces no file, and doesn't put the release on the blocklist. It keeps
  searching for the songs that the album still lacks. When the album's
  folder has songs that Axis didn't file, the button is **File these songs
  beside them**: the download's songs are filed at Axis's names beside
  yours, and a name that is taken stays as it is. Your answer is to the
  question that the page showed: when the import asks something else by
  the time you confirm, nothing is filed, and the page shows the new
  question.
- **Retry the import** is there instead when the download can't be filed
  as it is. Put right what the card says, then select it.
- **Refuse this download** opens the confirmation page of the import,
  which says that the release goes on the album's blocklist and that the
  download's files are deleted. Confirm it, and Axis searches for the album
  again. It isn't offered when songs of the download are in the library
  already.
- **Open the import** shows the import's files and their reasons.

A download of more than 200 audio files waits for you this way, because
Axis doesn't match that many files by itself. The card says how many audio
files the download holds. If the download holds more than this album, such
as several albums of the artist, take the files that aren't this album's
out of the download's folder, so that 200 audio files or fewer are left,
then select **Retry the import**. Otherwise, select **Refuse this
download**. The same happens when you chose a release of more than 200
tracks.

When the grab of a download that waits for you is closed, for example
because the download was removed at its download client, nothing waits
for the import any more: Axis closes it and says why on the **Imports**
page, and the album's next download is imported.

## Replace an album's files with a download's

Axis never replaces a song's file by itself. When you find a release that you
prefer to the files that you have, you can replace all of the album's files
with it:

1. On the album's page, select **Search by hand**, and grab the release with
   **Grab this one**.
2. Wait until the download is finished. Because the album has every song
   already, Axis files nothing, and closes the import.
3. Open the import's page. The card **Use these files for the album** is
   there for administrators. Select **Replace this album's files with these**.
4. Read the page. It says which file goes and which one takes its place, with
   the format and the size of each, the name that each new file gets, how
   long the recycle folder keeps the old files, and what happens to the tags.
5. Select **Replace the album's files**.

Axis then does it in the background. It first makes every new file ready in
the album's folder, and replaces none if one of them fails. Then it replaces
the songs one after the other. The songs stay the same songs in Axis. Other
files in the album's folder, such as the cover and lyrics, stay.

The old files go to the recycle folder of their disk (`.axis-recycle` at its
top) for the time in **Keep files replaced by an upgrade for**, two days by
default. To get them back in that time, copy them from there by hand: the
import's page lists where each one is. Axis has no button that puts them
back.

If Axis or a disk stops in the middle, each song has one whole file, the old
one or the new one, and Axis finishes the rest when it can. If it fails three
times, the import waits for you: select **Retry the import**, or dismiss it to
leave the album as it is.

If the download goes away after such a stop, Axis replaces nothing more. The
new files that it made ready might be the only copies, so they stay in the
album's folder, under names that begin with `.axis-partial-`. The
import's page says so. To go on, put the download's files back and select
**Retry the import**. If you dismiss the import instead, these files stay there
until you move or delete them.

### Replaced files, Rename albums, and Fix tags

While the files of an album are being replaced, Rename albums and Fix tags
wait for it. When the import waits for you, they leave the album out and say
so. The same is true when you undo one of their runs.

After the files are replaced:

- You can undo an earlier run of Rename albums if the new files have the names
  that the old ones had. If they have other names, such as `.flac` instead of
  `.mp3`, Axis doesn't undo the run for this album, because none of the files
  that the run renamed is there any more. The page of the undo says so.
- Undoing an earlier run of Fix tags doesn't change the new files. The
  originals that Fix tags kept of the replaced songs are deleted when the
  recycle folder's time for them is over.

### When Axis doesn't offer it

The card isn't there for a download that Axis grabbed by itself, or for an
album that lacks a song: such an album gets only the songs that it lacks. The
card is there without its button, and says why, when:

- the download doesn't have exactly one file for each song of the album, or a
  file doesn't surely fit its song by title and length;
- a file of the album has another name on its disk (a hard link), such as one
  that a torrent still seeds;
- a new file would get the name of another file. Rename the album's files
  first: see [Rename albums to the naming
  choice](#rename-albums-to-the-naming-choice);
- **Keep files replaced by an upgrade for** is `0`, because nobody could get
  the old files back;
- **Read-only storage** is on;
- Fix tags or Rename albums is working on the album, or another download or
  import of it is open;
- the download isn't there any more.

When something changes after you confirm, such as a file of the album, Axis
replaces nothing, says so on the import's page, and offers it again.

## Choose the release whose songs count

An album often has several releases: the first pressing, a deluxe edition
with more songs, a version on another medium. Axis counts the album's songs
against one of them, the reference release: the earliest official release
with the fewest tracks. **Releases** marks it **Reference**.

To count against another:

1. On the album's page, find the release in **Releases**.
2. Select **Choose** on its row.

**Releases** marks it **Chosen**, and **Songs** lists its songs. Axis
matches a download's files to the chosen release alone.

Axis also matches the songs that you already have to the tracks of the chosen
release. It goes by what it last read of the files, so it opens no file and
changes none. For each song, Axis uses the first of these that says a track:

1. The MusicBrainz recording that the file's tags name. When the title in the
   tags is another song's, the page names the file with both titles.
2. The song's title and length together. A live take, a remix, a version with
   strings, or a second part is another song, even when it's as long.
3. The recording that Axis matched the song to earlier, when the tags have no
   title, or Axis doesn't know the file's length. An earlier match never puts
   a song on a track against the title, disc, number, or length that the file
   has.

A note such as "2011 Remaster" or "Explicit", or a featured guest in brackets,
such as "(feat. Ann Example)", makes no difference when only one track can be
the song. A guest without brackets does, unless the track names the same guest
in its title or its artists.

When several tracks can be the song, such as "Quiet Engine" and
"Quiet Engine (Explicit)", the file goes to the track that has exactly its
title. Signs count here: "Study in C#" isn't "Study in C". If several tracks have exactly its title, for example on two discs, the
disc and track number in the file's tags decide. If those don't name one track
either, the song is on none.

A title often lacks the note that its track has. When a file is titled
"Quiet Engine", but its track number is that of "Quiet Engine (Explicit)", the
song is on no track, and the page names both tracks. The same goes for a file
whose earlier match is such a track, unless the file's track number is that of
"Quiet Engine". A note such as "2011 Remaster" in the file's title makes no
difference here. To put the song on
the track that you want, correct the title or the track number in the file's
tags. When the tags have no title, Axis goes by the file's name, but never
against the track number.

Any other song is on no track of the release. The same goes for songs that
nothing tells apart, such as two interludes with one title and no track number.
After you choose, the page says how many songs are matched. It names
up to 10 of those that aren't. When an earlier match says one track and the
title in the file says another song, the page gives both titles, so that you
can see which one is wrong. If it's the title, correct it in the file's tags,
scan the library folder, and select **Match the songs again**.

The page also names up to 10 songs that only an earlier match puts on a track,
because their tags have no title. Check those. The **Songs** card keeps naming
the songs of both kinds. It also names the songs whose files are missing,
which Axis leaves out until the files are back.

If the album would have fewer of its songs on the release than it has now,
Axis first shows how many and which ones, and changes nothing until you
confirm. If none of the songs is on the release, Axis doesn't choose it and
says why. You can always choose the release that counted before again.

**Caution:** Choosing an edition with extra songs, such as a deluxe edition,
turns **Get this album** off. Axis doesn't ask first when all of your songs
are on that edition. It does the same whenever the album lacks more songs than
before, so that it doesn't look for songs because of the change, and the page
says so afterwards. To get the extra songs, select **Get this album** again.
When you have none of the album's songs yet, the switch stays as it is.

When the **Songs** card says that another file is on a song's track, you
might have a second copy. The card names both files with their folders:

1. If it's a second copy, move or delete the file that you don't want. If it
   isn't, correct the title in the file's tags.
2. Scan the library folder.
3. In the **Songs** card, select **Match the songs again**.

To compare the songs with the chosen release once more, select **Match the
songs again** in the **Songs** card. Use it in these cases:

- You chose the release in an earlier version of Axis, which didn't match
  the songs. Axis doesn't do that by itself after an update.
- You corrected a file's tags, and Axis scanned the folder since.
- A song is on a wrong track, and the file's own title and length say which
  one it is.

Axis doesn't match an album of more than 200 songs, or a release of more than
200 tracks. It doesn't choose such a release when none of the songs is on it,
and says why.

To go back to the reference release, select **Use the reference release**.
Axis then matches the songs to the release that they're counted against, and
asks first in the same way. If none of the songs is on that release, Axis
keeps the chosen release and says why.

When MusicBrainz no longer lists the release that you chose, it's marked
**No longer listed**, and the album needs attention. When MusicBrainz moves
that release to another album, the album needs attention too, and its songs
are counted against the reference release until you choose. Choose another,
or use the reference release. A release of another album can't be chosen.

## Stop looking for an album

Each album has one switch. An album that you add starts with it on.

- To stop looking for it, select **Stop looking** on its page. Its state
  becomes **Not wanted**, and it leaves **Wanted**.
- To look for it again, select **Get this album**.

Both are recorded in its **History** with your name.

## Change or remove an album

To change its format profile or its library folder, select **Album
settings** on its page, change them, and select **Save**.

To remove it and keep its files:

1. On its page, select **Remove**.
2. Read what removing does. The page says how many audio files the album
   has and the folder they're in. If Fix tags keeps originals of the album, the
   page also says how many, and what becomes of them. Select **Remove**.

Axis stops looking after the album. Its files in the Music folder stay
where they are. Only originals that Fix tags keeps can be deleted later; see
[How long Axis keeps the originals](#how-long-axis-keeps-the-originals). Its details stay known, and
**History** keeps its name. You can add it again later. No follow of an
artist adds it again; see
[What no follow adds](42-follow-an-artist.md#what-no-follow-adds).

To remove it and move its files to the recycle folder:

1. On its page, select **Remove**.
2. Select **Remove and recycle its files**. This button is there only
   when the album has files in a library.
3. Read the page. It says how many audio files of the album go, from
   which folder, and how long the recycle folder of their disk keeps them
   (the setting **Keep files replaced by an upgrade for**, two days by
   default). It names the other files in that folder and in the folders
   below it, such as a cover or a song that Axis didn't link to the
   album: they stay. Select **Remove and recycle its files**.

Axis moves only the files that it linked to the album's songs into the
recycle folder (`.axis-recycle` at the top of their disk), one at a time,
and then removes the album, as **Remove** does. The folder stays, even when
it's left empty. Until the time is up, an administrator can put a file back
from **Duplicates**, then **Recycled duplicates**, as a file of no album.
The album's **History** says how many files went. No notice is made: you
did it. If **Keep files replaced by an upgrade for** is `0`, the recycle
folder keeps nothing, and both buttons read **Remove and delete its files
for good**.

- Before the first file moves, Axis switches **Get this album** off. If
  the removal ends part-way, Axis doesn't download again the songs that
  went. If nothing was moved, Axis switches it on again, unless files of
  the album went to the recycle folder meanwhile, by another request. If
  Axis can't switch it on again, the page says so. If Axis stops before it
  moves a file, the switch stays off, and the album's **History** says that
  the removal switched it off, and what to do.
- Axis works on one such request for an album at a time. A second one waits
  for the first.
- If what the page says changed after it was drawn, for example because a
  song was filed into the album's folder, a file of the album or of a
  second copy of it was moved or changed and then scanned, or the recycle
  folder's time was changed, nothing is moved, and the page shows what removing does now.
  Read it again, and confirm if you still want it.
- If a file isn't where Axis recorded it, for example because you renamed
  the album's folder, nothing is moved and the album stays. Scan the
  library, so that Axis looks at the disk again, then open the page again.
- If a file can't be moved, for example because another program changed it
  meanwhile, Axis stops there. The page is titled **Partly recycled** and
  says how many files went and why it stopped. The files that went are in
  the recycle folder, and the album stays in Music with the rest of its
  songs and with **Get this album** off. Its **History** says what
  happened. The same page says so when the database fails after files went:
  to remove the album then, select **Remove** on its page.
- Axis can add the album to Music again by itself in one way: it
  recognizes a folder as the album. That can happen when songs of the
  album stay in its folder, when a second copy of it is in another folder,
  or when you put a file back. The page says which of these there are. An
  album added this way has **Get this album** off, so nothing is
  downloaded. No follow of an artist adds it again.
- While a download or an import of the album is open, or when a file has
  another name on its disk (a hard link, as a download that still seeds
  has), the page says why and has no button. **Remove**, which keeps the
  files, still works.

When a download of the album was sent, or has finished and waits **To
import**, the confirmation page names it. The download stays at its
download client, and Axis no longer follows it or imports anything of it.
If you add the album again later, Axis searches for it and downloads it
again. To remove the download too, remove it at the download client.

## Format profiles

**Format profiles** lists what an album may be fetched as. Axis comes with
three:

- **MP3 first**: MP3 V0 and MP3 320 preferred, in that order, and FLAC,
  FLAC 24-bit or MP3 V2 accepted after a wait of 1 day. New albums take
  it. MP3 plays on every player, so nothing needs converting, and a
  lossless release is taken only when no such MP3 is found within the
  wait.
- **Lossless**: FLAC, FLAC 24-bit, ALAC and ALAC 24-bit preferred, and
  MP3 320 or MP3 V0 accepted after a wait of 7 days.
- **MP3 for players**: MP3 320, MP3 V0 and MP3 V2, all preferred.

Each format of a profile has a place. A preferred format is taken as soon
as a search finds it. A format that the profile accepts but doesn't prefer
is taken only after the album has been searched for the profile's wait
without a preferred one. 16-bit comes before 24-bit, which is larger for
little gain. Axis never replaces a file that it has with a better release
by itself, so the wait is the one chance that a better format gets.

Each profile also says what its files are **Kept as**. In this version
every built-in profile keeps what is fetched. Converting at import, such as
a lossless release kept as MP3 V0, comes in a later version.

### Change a profile's wait and words

You can change two things of each profile: the wait, and the words that it
never accepts in a release's name. Which formats a profile takes, and in
what order, stay as they are.

1. Open **Media**, then **Music**, then **Format profiles**.
2. In the profile's card, set **Wait before one not preferred (days)**, from
   0 to 365. A profile whose formats are all preferred has no wait to set.
3. In **Words never accepted**, type one word or phrase on each line, such
   as `karaoke`. A release whose name holds one as a word of its own, in any
   case and whatever separates its words, is never taken. A profile can
   have up to 50, of up to 50 characters each.
4. Select **Save the profile**.

The next search of each album decides by the new rules. A release already
chosen stays chosen.

To give new albums another profile, open **Music settings**, choose it in
**New albums**, and select **Save the profile**.

## The checklist on the dashboard

While the Music module is on and no library folder for Music exists, the
dashboard card **Still needed before Axis can download** has the item **A
library folder for Music**, which links to **Storage**. To add one, open
**Media management**, then **Storage**, open a disk, and add a library
folder whose **What it holds** is **Music**
([Add disks and library folders](02-add-disks-and-library-folders.md)).

## When Axis can't read MusicBrainz's answers

Axis reads each of MusicBrainz's answers strictly. An entry of another
shape, such as an album without an id, is left out, and Axis uses the rest
of the answer. When an answer as a whole has another shape, Axis keeps
what it stored before and shows that.

One such answer among good ones is no notice. After three answers in a row
that Axis can't read, **Needs attention** lists "MusicBrainz's answers
cannot be read" with the reason, and links to **Music settings**, whose
**MusicBrainz** card says it too. The next answer that Axis can read ends
it.

## What Axis doesn't do for music yet

- Play a song for someone who isn't an administrator, or convert a song
  that a browser can't play. See [Play music in Axis](40-play-music-in-axis.md).
- Bring an album's old tags back once the originals that Fix tags kept are
  removed.
- Write tags into Ogg Vorbis, Opus or M4A files.
- Split one long file with a cue sheet into tracks, or unpack an archive.
- Ask which album a download is when it is another album's.
- Take an album's MusicBrainz id from an indexer's answer: a release is
  matched by its name alone.
- Recognize songs on their own, or list two copies of an album on
  **Duplicates**. Axis recognizes the albums already on disk: see
  [Recognize the music you already have](43-recognize-the-music-you-already-have.md).
- Tell a plugin or a notice that a release of an album was grabbed. Only
  an album that needs attention is told, through **Needs attention**.
- Find an album by its title on MusicBrainz from the search box at the
  top of the page: the search box asks MusicBrainz for artists, and shows
  the albums that Axis has stored. Use **Add music** for the rest.
- Follow an artist, so that Axis adds its new albums.
- Change which formats a format profile takes, or make a new profile.
- Convert a lossless release to MP3 or Opus at import.
- Show a cover for a release that has none at the Cover Art Archive.
- Take a request for an album, in Axis's own pages or in the request
  portal.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| **Music** is missing from **Media** | The Music module is off. | Switch it on under **System**, then **General**, then **Modules**. |
| The search box shows no album that you know exists | The search box shows only the albums that Axis has stored, and asks MusicBrainz for artists alone. | Select **Find "..." on Add music** below the results, or open the artist's page. |
| "Press Enter to look for artists on MusicBrainz too." | The results were the ones that appear as you type, which ask MusicBrainz nothing. | Press Enter. |
| "Asking MusicBrainz for artists." or "Asking MusicBrainz for albums." on **Add music** or in the results of the search box | Axis is waiting for MusicBrainz's answer. | Wait: the list fills in by itself. What Axis has stored already is shown meanwhile. |
| "MusicBrainz is busy. Axis is asking again." | MusicBrainz is busy with everyone's requests and turned this one away. Nothing is wrong with your installation. | Wait with the page open: Axis asks again by itself for about a minute. |
| "MusicBrainz is still busy. Axis asked again for about a minute, and has stopped." | MusicBrainz turned the request away each time. | Select **Try again**. |
| "Axis no longer has MusicBrainz's answer to this search." | Axis restarted, or the page was in the background for a long time. | Select **Try again**. |
| "Still asking MusicBrainz" on an artist's page | MusicBrainz is slow or busy, and Axis is still waiting for its answer or asking again. | Wait: the page fills in by itself. It can take over a minute when the connection to MusicBrainz is slow. |
| "MusicBrainz is turning requests away as busy at the moment. Try again in a minute." on an artist's page | MusicBrainz is busy with everyone's requests, and turned this one away each of the six times that Axis asked. Nothing is wrong with your installation. | Select **Try again** in a minute. |
| "Axis could not open a connection to MusicBrainz." | MusicBrainz's server refused the connection, or didn't open it within 30 seconds. | Check the server's internet connection, or try again in a minute. |
| "MusicBrainz did not answer: ..." | MusicBrainz didn't answer within its turn, asked Axis to slow down, or answered with an error. The reason says which. | Select **Try again** in a minute. Axis asks again by itself on an administrator's visit after five minutes. |
| "Getting its releases from MusicBrainz" on an album's page | Axis is getting the album's releases in the background. | Wait: the page fills in by itself. With many albums added at once, each takes about 1.25 seconds. |
| "MusicBrainz did not answer when Axis asked for its releases: ..." | MusicBrainz didn't answer the three times that Axis asked. | Select **Try again**. |
| "No provider of music details is set up, so nothing can be found." | The module was switched off while the page was open. | Switch it on, and open **Add music** again. |
| "Axis manages that album already." | The album is in Music. | Follow **Open the album**. |
| "MusicBrainz's list was not read to its end" on an artist's page | MusicBrainz didn't answer for a later page of the list, or the artist has more albums than Axis keeps of one list. | Open the page again later. |
| "Its songs are listed once MusicBrainz lists a release of it." | Axis has no release of the album yet. | When **Releases** says that its releases have not been asked of MusicBrainz yet, open the album's page as an administrator. When MusicBrainz lists none, Axis asks again when it refreshes the album's details. |
| A cover is missing | The album has no cover at the Cover Art Archive, or Axis couldn't fetch it yet. | Open the page again later. |
| "Busy" | Axis is answering many pages at once, or is stopping. | Try again in a few seconds. |
| "Not saved: the wait is a whole number of days from 0 to 365." | The wait typed on **Format profiles** is not a number of days, or is more than 365. | Type a whole number from 0 to 365, and select **Save the profile** again. |
| "Not saved: there are more than 50 words." | A profile can refuse up to 50 words. | Remove some lines, and save again. |
| No **Search now** on an album's page | The album has no library folder. | Choose one in **Album settings**. |
| "No release was found." with "no indexer answered" | No indexer offers music, or none answered. | Check on **Indexers** that an indexer lists music categories, and that it answers a test. |
| An album stays **Wanted** with releases listed as refused | Each release has a reason in **Verdict**. | Read [What is never taken](#what-is-never-taken). Grab one by hand or by force from **Search by hand** when you know it's the album. |
| **To import** for a long time | The import waits for its turn, for a disk that is offline, or to try a file again. | Open **Activity**, **Imports**: the import says what it waits for. |
| **Waiting for you** | The download brings part of the album, or fits it only in part. | Answer on the album's page: see [When a download waits for you](#when-a-download-waits-for-you). |
| A download was refused and the album is searched again | The download had a file that doesn't decode, a name that claims another format, mixed formats, an archive, a cue sheet image, or another artist's files. | Read the reason in the album's **Blocklist** card or its **History**. |
| A song wasn't filed, and the import waits | A file is already at the song's name in the album's folder, in the same or other capital letters. Axis tries again a few times, and never replaces it. | If that file isn't the song, move it away before the import tries again. |
| "Your library already has a folder for this album with songs Axis did not file" | The album's folder holds songs that Axis didn't file. | Select **File these songs beside them** on the album's page, or **Refuse this download**. |
| **Partly imported** | An import that was tried again filed some songs earlier, and would file nothing more now. | Read the reason on the import's page, put it right, and retry the import. |
| "Filed without tags: ... Axis writes tags into MP3 and FLAC files only" | The songs are Ogg Vorbis, Opus or M4A files, or of another format. | Nothing is lost: the files keep their own tags. Tag the songs with a tagger of your own, such as MusicBrainz Picard, if you need Axis's tags. |
| "Filed without tags: ... the written file's audio is not the download's, byte for byte", or another reason that starts "the written file" | The new file that Axis wrote failed its check, so the download's file was filed as it came. | Nothing is lost. Report it, with the reason: it is a fault of Axis's. |
| "Filed without tags: ... its ID3v2 tag is unsynchronised", or another reason about the file's tag or metadata | The file has a tag or metadata that Axis doesn't write, and the reason names it. | Nothing is lost: the file keeps its own tags. Tag the songs with a tagger of your own if you need Axis's tags. |
| "Filed without tags: ... there was no room on ... for the copies that writing the tags makes" | The disk lacks room for a written copy of each song plus **Free space to keep when copying**. | Free some space on the disk, or lower the setting. The songs keep their own tags. |

## Verified

- Switching the module on and off, the naming choices, the contact, adding
  an album from a search and from an artist's list, adding it twice,
  choosing a release, the switch, an album that isn't out yet, removing an
  album, the pages as an administrator and as someone who isn't one, the
  checklist item, and the notice of answers that can't be read are covered
  by the test suite on 2026-12-24 (`tests/test-web-music.c`), against a
  stand-in MusicBrainz that answers with made-up artists and albums.
- Matching the songs in the library to a chosen release is covered on
  2026-12-28 by `tests/test-music-identify.c`, with silent files read by the
  real ffprobe, `tests/test-music-fix.c`, and `tests/test-web-music.c`. Not
  covered: an album of more than 200 songs.
- Getting the releases in the background, the part of the page that fills
  in, **Try again** and the five-minute wait, a chosen release that moves
  to another album, the **Artists** list after a removal and a new credit,
  an artist's page adding only its own albums, and the refused posts are
  covered by the same tests on 2026-12-25.
- The search box's **Music** results are covered by the same tests on
  2026-12-25: two artists of one name, the one request to MusicBrainz for
  an administrator's search that was sent, none while typing or for
  someone who isn't an administrator, the stored albums, MusicBrainz not
  answering, and the module off.
- A search and an artist's list that take longer than the page waits, a
  second person who searches the same meanwhile, MusicBrainz busy for a
  while and to the end, MusicBrainz asking Axis to wait, and no connection
  are covered by the same tests on 2026-12-28
  (`/web/music/search-still-asking` and those after it), against the
  stand-in. Not run against the real MusicBrainz.
- The stored matches at once, a list that asks again while MusicBrainz is
  busy, its end after about a minute, **Try again**, one list that doesn't
  hold the other, the search box's **Music** tab in the same way, and **Tick
  all** and **Untick all** are covered by the same tests on 2026-12-29, and
  were looked at in Chrome with made-up data, against the stand-in. Not run
  against the real MusicBrainz.
- Changing a format profile's wait and words, and the refusals, are covered
  by the same tests on 2026-12-25 (`/web/music/profiles-change`). How a
  profile decides on one release (its formats' order, the wait, a release
  that names no format, the words it refuses and the size checks) is
  covered by `tests/test-music-unit.c`, and how Axis reads a music
  release's name by `tests/test-release.c` and a fuzz target.
- The search is covered by `tests/test-music.c` on 2026-12-25, against
  stand-in Newznab and Torznab indexers and download clients: FLAC before
  MP3, a lower format after the wait, another album of the artist, two
  albums of one title, a single, a remaster, a year before the album, the
  scheduler's five albums a run, the twentieth search, Usenet before
  torrents, and a better format from a torrent. **Search now**, **Search by
  hand**, the **Search** and **Blocklist** cards, and the refused posts are
  covered by `tests/test-web-music.c` (`/web/music/album-search`). How each
  kind of indexer is asked for an album is covered by the indexer tests. A
  stalled download is covered by the tests of the books and the movies,
  which share that code, and not for an album.
- The review of the search on 2026-12-25 added tests in
  `tests/test-music.c`: a wait that a skipped search, an indexers' error or
  a change of profile doesn't start, an audiobook filed under Audio as
  well, the refusals by force, a failed download and the next best, a
  blocked release passed over, and a grab by hand while one is in flight.
  The notice of an album that needs attention and the removal of an album
  with a download are covered by `tests/test-web-music.c`
  (`/web/music/unfound-notice`, `/web/music/remove-with-download`).
- Not run against a real indexer or download client.
- How Axis reads MusicBrainz's answers, its pace, and the covers are covered
  by `tests/test-meta-musicbrainz.c` against the same kind of stand-in.
- Run against the real MusicBrainz and the Cover Art Archive by scripts,
  not by Axis itself: of three scripted sessions, on 2026-12-24 and
  2026-12-25, the first two stopped early because MusicBrainz was busy and
  answered 503, and the third got an answer to each call that Axis makes.
  Axis's reader read every answer whole, with made-up values in place of
  the real ones. What Axis takes as given about MusicBrainz, and what each
  session confirmed, is listed in
  `src/meta/axis-meta-musicbrainz-assumed.h`.
- The import of an album is covered by `tests/test-music-import.c` on
  2026-12-25, with silent FLAC and MP3 files that
  `tests/tools/make-music-album.sh` makes with ffmpeg and read by the real
  ffprobe: a complete album, another edition, a file that doesn't decode,
  an MP3 named `.flac`, a cue sheet image, an archive, every song already
  there, a chosen release, part of an album held and filed, the rest of it
  filed later without replacing a file, a held download refused, a name
  that is taken, an artist's folder that exists, a download removed at its
  client, and the scheduler leaving out an album with every song. The
  album's question, its confirmation page, its notice and the refused posts
  are covered by `tests/test-web-music.c` (`/music/notices/held`).
- The review of the import on 2026-12-25 added tests in
  `tests/test-music-import.c`: an import tried again with its name still
  taken and then free, one tried again that would refuse the rest, a grab
  set aside by hand, the bit rate that a profile takes, the album's folder
  with songs that Axis didn't file and with none, a name taken in other
  capital letters or another Unicode form, `cover.jpg` written, kept in any
  capital letters and beside a `folder.png`, a cover's temporary name left
  by a stopped run, a release of two discs, an import whose grab was
  closed, and a refusal and a removal that change no file of the library;
  and on the same day the album's folder with songs that no scan has seen
  yet, a link in it that isn't followed, and an import from a download on
  one disk into a Music folder on another: verified copies, a name that is
  taken, and a copy that fails part-way.
  **Retry the import**, **File these songs beside them**, a question that
  changed since its page was shown, and a download that filed songs are
  covered by `tests/test-web-music.c` (`/music/notices/held`).
- Axis's own writer of the tags is covered by `tests/test-music-tag.c` on
  2026-12-26, with MP3 and FLAC files that the tests make byte by byte and
  check with a reader of their own (`tests/axis-test-tags.c`), not with
  the writer's check: an MP3 file with an ID3 version 2.3 tag of 19
  frames, LAME's frame and an ID3 version 1 tag, a version 2.4 tag, text
  beyond ASCII, a file without a tag, an APEv2 tag, a typical store file
  of 15 frames, genres such as "80s" and "2 Tone", pictures of unusual
  types, a FLAC file with two pictures, a seek table, an application
  block, a cue sheet and repeated comments, and a file written twice. The
  same tests make the writer spoil its file in seven ways and check that
  the check, or the checksum read back from the disk, refuses each, check
  every refusal in the table above and hostile values, and stop a write at
  each step. The third review's files, checked on 2026-12-26, are covered
  by the same tests: a credit of several artists and a live album in
  ID3 version 2.3, 2.4 and FLAC, a file of the same release and one of
  another with a label, a medium and a catalogue number, an original year
  and a release country, a padding block over the audio, junk before the
  first frame, ASPI and SEEK frames, and a version 2.4 tag with 2.3's
  sizes. A fuzz target (`tests/fuzz/fuzz-music-tag.c`) checks every file
  that the writer makes with the tests' own reader, on files of more than
  64 KiB. The import's part is covered by
  `tests/test-music-import.c` (`/music/tags/...`): MP3 and FLAC albums
  filed with their tags by a move, a hard link and a copy to another
  disk, the audio changed, a run stopped while a song was written,
  checked and read back, an Opus album, runs that stop after a song was
  written and are taken up again, a person's songs in the album's folder,
  no room for the copies, the setting off, a written file whose byte
  changes between its check and its reading back, a song of two artists,
  and a download kept beside a copy whose checksum was never compared. A
  written file changed after its check is covered by
  `tests/test-volume-write.c`. The album's
  line, the notice and the setting's card are covered by
  `tests/test-web-music.c` (`/web/music/tags`).
- Replacing an album's files with a download's is covered on 2026-12-31 by
  `tests/test-music-import.c` (the tests whose names begin with
  `/music/replace/`, some of which `tests/test-music-replace.c` runs) and
  `tests/test-web-music.c`
  (`/web/music/replace-files`, `/web/music/replace-files-keeps-song-rows`),
  with silent files: MP3 by FLAC and FLAC by FLAC of the same names, with and
  without Axis's tags, a stop at each step, a disk that goes away in the
  middle, a failure before and after the first song, what changes after you
  confirm, and each reason above. Not tested: an album of more than one
  disc, old files on another disk, and a real collection.
- Removing an album with its files is covered by `tests/test-web-music.c`
  on 2026-12-27 (`/web/music/remove-keeps-files`,
  `/web/music/remove-and-files`, and the tests whose names begin with
  `/web/music/remove-and-files-`): Remove keeping every file, the page of
  the second button with the recycle folder's time as set, the files that
  stay, those in folders below, a second copy, a file with another name on
  its disk, files or a time that changed after the page was drawn, the
  album's songs moved and the others left, a second press, an open import
  or download, a renamed folder or song, a file that can't be moved, and a
  database that fails after files went. Not covered: a second copy or a
  leftover song that recognition then adds as the album again. A held
  download that doesn't stop another album's import, a changed naming
  choice, and a refused download that makes no notice are covered by
  `tests/test-music-import.c` (`/music/hold/other-work-goes-on`,
  `/music/setup/naming-changed`) and `tests/test-web-music.c`
  (`/music/notices/refused-none`).
- The switch of Fix tags, the page that says what it permits, and what
  Fix tags keeps are covered by `tests/test-web-music.c`
  (`/web/music/fix-tags-switch`, `/web/music/fix-tags-kept-too-short`) and
  `tests/test-music.c` (`/music/fix/off-by-default`).
- The plan of new names is covered by `tests/test-music-move.c` on 2026-12-30
  (the tests whose names begin with `/music/rename/`) and its pages by
  `tests/test-web-music.c` (`/web/music/album-names`), with made-up albums.
  It was not tried on a real collection.
- The part of Fix tags that compares an album's files with the tags that Axis
  would write is covered by `tests/test-music-fix.c`, on files that the tests
  make. So is the job that compares many albums: its pace, its waits for
  other work, a stop and a restart in the middle, a cancel, a disk that
  fails or is away, a database that is away, an album in which Axis ends or
  that is removed meanwhile, and that nothing starts it by itself. The
  pages that start, stop, go on with and show a comparison are covered by
  `tests/test-web-music.c` (`/web/music/tags-card`, `/web/music/tag-plans-*`
  and `/web/music/tag-plan-*`), mostly on rows that the tests make. Not tested: a disk that is mounted
  read-only, a real crash of Axis (the tests leave a job's thread where it
  is, and take its job back), and a real collection.
- What becomes of the originals that Fix tags keeps, and a run that waits for
  room, are covered by `tests/test-music-fix-release.c`. The page of a run and
  the notices are covered by `tests/test-web-music.c`
  (`/web/music/tag-run-progress`, `/web/music/tag-run-notices`,
  `/web/music/tag-run-kept`, `/web/music/tag-kept-let-go`,
  `/web/music/tag-remove-says`).
- A run that goes on is covered by `tests/test-music-fix-go-on.c` and
  `/web/music/tags-go-on*`. The removal of a library folder or a disk that Fix
  tags works in is covered by `/music/fix/root/*` and `/web/music/tags-root`. Not tested: a period
  that really passes (the tests set the time), and two disks in one run.
- What a run does with old tags, with ID3v2.4 and ID3v2.2 tags, with a file
  without a tag, with another hard link, and with a file's mode, group, access
  list, attributes and date is covered by `tests/test-music-fix-write.c` and
  `tests/test-music-fix-undo.c` on 2026-12-30, on files that the tests make.
  The counts on the page that you confirm are covered by
  `tests/test-web-music.c` (`/web/music/tag-plan-confirm-counts`). Not tested:
  a file of another owner, and songs that a real tagger wrote.
- Undoing an album or a run is covered by `tests/test-music-fix-undo.c`, on files
  that the tests make: each song byte for byte the file that it was, Axis ended
  at each step, a song that another program changed or holds, an original that
  is gone or changed, and a stop. The pages are covered by the same tests
  (`/music/fix/undo-press-to-file`) and by `tests/test-web-music.c`
  (`/web/music/tag-undo`). Not tested: a real power cut, and a real collection.
- Not run against a real download of music, or against files that
  other taggers wrote. The import with M4A or Ogg Vorbis files isn't
  covered by a test of the import; an Opus album is. The music wording of the confirmation page of **Refuse this
  download** isn't covered by a test of the page.
- Not tried in a browser.
