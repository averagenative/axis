# Recognize the music you already have

This page shows you how Axis recognizes the albums that are already in your
Music folders, how to answer the folders that it isn't sure of, and how to
have it get the few songs that an album lacks. The example Music folder is
`Music` on the disk at `/srv/media`, and the example album is "Copperfen
Nights" by Bo Sample, in the folder
`Bo Sample/Bo Sample -2019- Copperfen Nights/`. Allow about 15 minutes, plus
the time that recognition takes on a large collection: hours, or a day or
more for many thousands of albums.

Recognizing an album changes nothing on your disks. Axis never writes a
tag, renames, moves or deletes a file or a folder that it recognizes, and
it writes no file beside them. It records what it found in its own
database only.

Movies, TV and Books differ: Axis recognizes movies and series by the names
of their folders and files, and books from inside their files, on the
**Identify** page (see
[Recognize movies and series on disk](06-identify-movies-and-series-on-disk.md)
and [Recognize the books you already have](34-recognize-the-books-you-already-have.md)).
Music has a page of its own, **Music on disk**, because an album is a
folder of many files, and Axis asks MusicBrainz about it a little at a
time.

## Before you begin

You need:

- An administrator account. Only administrators see **Music on disk** and
  answer its questions.
- The Music module switched on, under **System**, then **General**, then
  **Modules**. See [Find and download music](39-find-and-download-music.md).
- A **Music** library folder of the kind **A folder Axis keeps itself**,
  scanned completely at least once. See
  [Add disks and library folders](02-add-disks-and-library-folders.md).
  Axis recognizes nothing in a folder of another kind, or in an import
  folder.
- MusicBrainz reachable from Axis. Axis asks it about each album.

## What Axis does by itself

After each complete scan of a Music folder, a job named **Recognizing the
music already in the Music folders** looks at the folder's audio files. It
runs every minute for at most 30 seconds. When another job waits to ask
MusicBrainz, such as the releases of an album that you just added, the run
stops after the folder that it's at and lets that job go first, so a page
that you use never waits for it.

1. **It groups the files into albums.** One folder with audio files is one
   album, at any depth: `Bo Sample/Copperfen Nights/`,
   `Rock/Bo Sample/Copperfen Nights/` and `B/Bo Sample/Copperfen Nights/`
   are all albums. These folders inside an album's folder are part of that
   album:
   - Disc folders, such as `CD1` and `Disc 2`.
   - A folder of bonus songs, such as `Bonus` or `Extras`.

   Any other folder inside an album's folder, such as `Live Takes`, is an
   album folder of its own, and the album around it stays an album.
   Songs in a folder whose own folders hold more songs than it does, such as
   three songs straight in `Bo Sample/` beside its albums, and songs at the
   top of the Music folder are **songs on their own**. Axis lists them and
   leaves them as they are: it doesn't recognize single songs, and it makes
   no notice for them.
2. **It reads each file once.** Axis reads each file's tags and length
   through the same read-only access that it uses for imports. It reads a
   file again only when its name, size, inode or modification time changes,
   for example after you rewrite its tags. When Axis can't open a file, for
   example because of its permissions, it records why, and the folder waits
   and is tried again later. After 5 tries, Axis matches the folder with the
   files that it could read.
3. **It matches the album, in a fixed order.** Axis takes the first of
   these that the files give:
   1. The MusicBrainz release id in the tags. Axis looks that release up,
      once.
   2. The MusicBrainz release group id in the tags.
   3. The album artist and album tags. Axis searches MusicBrainz for
      albums of that title, and keeps only one credited to an artist of the
      same name.
   4. The folders' names, such as `Bo Sample/Bo Sample -2019- Copperfen
      Nights`, `Bo Sample/Copperfen Nights (2019)` or
      `Bo Sample - Copperfen Nights`.

   It then matches the files to the album's releases as an import does: by
   track number and "track 3 of 12", title, length and ids. Only the files
   that are there count: a folder with two songs of a 12-song album fits
   that album as well as a folder with all twelve.

   Of an album's releases, Axis takes the one that every file fits. For
   example, a folder of 13 songs is the deluxe edition of 15 songs, not the
   standard edition of 12. When several releases fit alike, it takes the
   album's main release, then the earliest, then the one with the fewest
   tracks.

Axis looks at folders whose files carry a release id first, because each
costs one question to MusicBrainz. It asks MusicBrainz at most one question
a second, in the lane that leaves room for people's own searches. What it
found is saved for each folder as it goes, so after a restart it goes on
with the folders that are left.

When MusicBrainz doesn't answer for a folder, the folder waits, and
**Music on disk** shows why. Axis tries it again after 10 minutes, then
after twice as long each time, at most a day, and after the other folders.
A folder never stops the others. When MusicBrainz answers for other folders
but not for this one 5 times in a row, the folder is listed as not
recognized with that reason, and you can search for its album. When
MusicBrainz answers for no folder at all, it's away: no folder is marked as
not recognized, and each one only waits.

## What comes of each folder

Open **Music**, then **Music on disk**. The **How far Axis is** card says,
for example, "Axis has looked at 240 of 1,200 album folders: 220
recognized, 4 wait for you, 16 not recognized." The tabs list the folders
by what came of them.

- **Recognized**: one album fits, every file is a track of one of its
  releases by title and length, and something beyond the tracks names that
  album: a MusicBrainz id in the tags, album and artist tags that agree on
  every file and name it, or the folders' names. A track without a file is
  no fault: one or two songs that you kept of an album are that album.
  Axis adds the album to Music with:
  - its switch off, so that Axis neither searches for it nor downloads
    anything for it until you turn the switch on;
  - **Found on disk** as how it came, the folder as its library folder, the
    folder that its files are in as its own folder, such as
    `Rock/Bo Sample/Copperfen Nights`, and the default format profile from
    **Music settings**;
  - the folder that the album's folder is in as the artist's folder, when
    it's named after the artist, such as `Rock/Bo Sample`. A folder of a
    genre or a letter, such as `Rock` or `B`, is never taken as an artist's
    folder;
  - its files as its songs, counted against the release that they match. It
    is **In library** when every song has a file, and **Partly in library**
    otherwise.

  An album that Axis manages already keeps its switch and its profile, and
  gains the files as its songs. A second folder of an album that has its
  songs already is listed as **Recognized** with "A second copy", and its
  files stay as they are.
- **Waiting for you**: Axis isn't sure, and asks. This happens when:
  - Two albums fit alike, such as two artists of the same name with an
    album of that title, or an album and the single of its title track
    when a folder holds only that song. A tag such as "track 1 of 12"
    settles it for the album, and "track 1 of 1" for the single.
  - The tags name one album and the tracks fit another.
  - The release id in the tags names a release that the files don't fit.
    Axis then weighs the album's other releases and the albums that the
    tags name, and asks rather than trusting the id.
  - The files fit an album, but their tags don't all name it and the
    folders' names don't either.
  - One or two files fit a track only in part, or are no track of it.
- **Not recognized**: nothing fits, the folder's files name two albums,
  the folder holds more than 200 audio files, Axis couldn't read any of
  its files, or MusicBrainz didn't answer for it 5 times in a row. Axis
  makes no notice for these.
- **Not looked at yet**: the folders that are left. A folder that waits to
  be tried again says why.
- **Songs on their own**: the folders of loose songs from step 1.

When a scan no longer finds a folder that you answered, for example while a
disk is away, Axis keeps your answer for 30 days and leaves the folder out
of the lists. When the folder is back, so is your answer.

Each folder that waits for you makes one notice, "The folder ... in Music
waits for you", that links to its row on **Music on disk**. When more than
five folders wait, one notice counts them all and links to the
**Waiting for you** tab, and it stays one notice until three or fewer wait,
so that answering a few doesn't turn it back into many. A first look at a
large collection makes one notice, not thousands. See
[See what needs your attention](19-see-what-needs-your-attention.md).

## Answer a folder that waits

1. Open the notice, or open **Music on disk** and the **Waiting for you**
   tab. Each folder shows why Axis asks and the albums that may be it, each
   with its year, its artist and what MusicBrainz says to tell them apart.
2. Select one of these:
   - **It is** and the album's name, for the album that the folder is.
     Axis links the files that are tracks of that album as its songs. A
     file that is no track of it is left as it is and isn't linked, and the
     folder's row names it.
   - **It is none of these**, when no album listed is it. The folder is
     then listed as not recognized, and Axis leaves it so, even when its
     files change.
   - **Search for its album**, with the artist and the album's title, when
     the right album isn't listed.

Axis acts on your answer in the job's next run, within about a minute, and
the folder's row then says what came of it. The page itself asks
MusicBrainz nothing.

## Search for a folder that wasn't recognized

1. Open **Music on disk**, then the **Not recognized** tab.
2. On the folder's card, write the **Artist** and the **Album**, and select
   **Search for its album**.

The job searches MusicBrainz for that album ahead of the other folders,
and matches the folder's files to it. If the files fit, the album is added
with its switch off, as above. If they don't fit well, the folder waits for
you with what the search found, so that you can say which it is. Axis
doesn't offer a search for a folder of more than 200 files: split it into
one folder for each album first.

## Get the missing songs of albums that lack a few

An album recognized with some of its songs is **Partly in library**, with
its switch off. To have Axis get what such albums lack:

1. Open **Music**, then **Missing songs**. The page lists the albums that
   lack at most 3 songs, the fewest first. Use the filter for at most 1, 2,
   3 or 5 songs, or **Any number**.
2. Tick the albums that you want whole, and select **Get the missing
   songs**.
3. Read the confirmation, for example "Axis looks for the 7 missing songs
   of these 3 albums. Nothing that is there now changes.", and select
   **Get the missing songs** again.

Each album's switch is then on. Axis searches for it on its schedule, takes
only the songs that it lacks into the album's folder, and replaces no file.
To get the songs of one album only, open the album and select
**Get the missing songs** there.

## When you add an album that you have

An album that Axis recognized is in Music already. **Add music** shows it
as in Music, and adding it again is refused with a link to the album, so
Axis doesn't download it again.

When Axis downloads an album and a folder on disk may hold that album, the
import asks before it files anything. This covers:

- The album's own folder, when it holds songs that Axis didn't file.
- A folder named otherwise that waits for you with that album among its
  answers, or whose tags name the album's MusicBrainz id.
- A folder whose tags or names give both the album's title and its artist.
  Names are compared whole: a folder of the artist "Sample" isn't one of
  "Bo Sample".

A folder that you answered **It is none of these** for never holds an
import. The album's page then asks **File these songs beside them**, and
says exactly what that does, for example: "File these songs beside them
puts 10 songs of the download into that folder, and skips the 2 it has
already (The Saltmere Road and Low Fen Light)." Axis files into that
folder, wherever it is, such as `Rock/Bo Sample/Copperfen Nights`. It
files no second copy of a song that the folder has, and it replaces no
file. When the folder has every song of the download, the question says
so, and filing them beside it files nothing.

When recognition linked your songs to the album already, a later download
of the album is filed into the album's folder, where your songs are,
without asking, and it skips the songs that the album has.

## Limits

- Recognition takes time on a large collection: about an hour for 2,000
  albums whose files carry release ids, and several hours or days for many
  thousands without ids, at one question a second.
- Songs on their own, such as a folder of singles or mixes, aren't
  recognized. Axis lists them and leaves them as they are.
- A folder that holds two albums, or more than 200 audio files, isn't
  recognized. Put each album in a folder of its own.
- MP3 files keep their recording ids in a frame that Axis doesn't read, so
  an MP3 is matched by its release id, its tags, its name and its length.
- Axis groups files by their folders before it reads them. Two folders
  whose names aren't disc names, such as `One` and `Two`, are two album
  folders even when their tags say "Disc 1" and "Disc 2". Each is
  recognized as the album, and the album gets the songs of both.
- An album's release is the one that the first of its folders fits. A
  second folder of the same album doesn't change it.
- **Duplicates** doesn't list two copies of an album yet, and Axis has no
  **Delete this copy** for music. Both copies stay where they are.

## Verified

- Recognition is covered by `tests/test-music-identify.c` on 2026-12-26,
  with silent FLAC and MP3 files that `tests/tools/make-music-album.sh`
  makes with ffmpeg, read by the real ffprobe, against a stand-in of
  MusicBrainz: a release id looked up with one request; tags without ids;
  every file and folder the same, by name, size, modification time and
  contents, after the job, after each answer on **Music on disk** and
  after a run cut short and taken up again; the switch off and no search
  or grab queued; an album managed already; disc folders, a Bonus folder,
  album tags that end in "(Disc 1)" and "[CD2]", and a folder of another
  name inside an album; two albums in one folder; songs on their own; a
  folder of 201 files; tags with a newline, a value of 5,000 bytes and
  bytes that aren't UTF-8; one and two songs of an album, with a release id
  and with tags only, in MP3 and FLAC; an album and the single of its title
  track, with and without "track 1 of 12"; 13 files of the deluxe edition
  and 12 of the standard one; an album under a genre's folder; two albums
  that fit alike, answered; an answer that links only the files that fit;
  **It is none of these**; a person's search; release ids first;
  MusicBrainz away for every folder, and for one folder only; a file that
  can't be opened; a release id that the files don't fit; a file rewritten
  in place; a folder that a scan missed, and its answers kept; the run's
  time limit and another job on the metadata queue; a restart; a
  compilation of Various Artists; and Missing songs.
- **Music on disk**, its notice for one folder and for six, an answer, a
  folder that waits and says why, a folder that a scan missed,
  **Missing songs**, its filter and its confirmation are covered by
  `tests/test-web-music.c`. Why the notice ends is covered by
  `tests/test-web-attention-reason.c`.
- The imports beside a person's folder are covered by
  `tests/test-music-import.c`: a folder named otherwise that waits for your
  answer; the album's folder with two of your songs, where the question
  names the folder and the two songs and the download's other ten are filed
  beside them; a folder with every song; two songs under a genre's folder,
  recognized, then a download filed into that folder; the same two songs
  waiting for your answer, then filed beside; and folders that hold no
  import (an artist "Sample", a title alone, **It is none of these**).
- Not run against a real collection, nor against the real MusicBrainz.
- Not tried in a browser.
