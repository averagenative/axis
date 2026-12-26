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
runs every minute for at most 30 seconds, after the searches that people
start, so a page that you use never waits for it.

1. **It groups the files into albums.** One folder with audio files is one
   album. Disc folders inside it, such as `CD1` and `Disc 2`, are part of
   that album. Songs in a folder that also holds album folders, such as
   songs straight in `Bo Sample/`, and songs at the top of the Music folder
   are **songs on their own**. Axis lists them and leaves them as they are:
   it doesn't recognize single songs, and it makes no notice for them.
2. **It reads each file once.** Axis reads each file's tags and length
   through the same read-only access that it uses for imports. It reads a
   file again only when its name, size or inode changes.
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
   track number, title and length.

Axis looks at folders whose files carry a release id first, because each
costs one question to MusicBrainz. It asks MusicBrainz at most one question
a second, in the lane that leaves room for people's own searches. What it
found is saved for each folder as it goes, so after a restart it goes on
with the folders that are left. When MusicBrainz doesn't answer, the folder
waits and Axis tries it again about ten minutes later. No folder is marked
as not recognized because MusicBrainz was away.

## What comes of each folder

Open **Music**, then **Music on disk**. The **How far Axis is** card says,
for example, "Axis has looked at 240 of 1,200 album folders: 220
recognized, 4 wait for you, 16 not recognized." The tabs list the folders
by what came of them.

- **Recognized**: one album fits, and every file is a track of one of its
  releases. A track without a file is no fault. Axis adds the album to
  Music with:
  - its switch off, so that Axis neither searches for it nor downloads
    anything for it until you turn the switch on;
  - **Found on disk** as how it came, the folder as its library folder and
    its own folder, and the default format profile from
    **Music settings**;
  - its files as its songs, counted against the release that they match. It
    is **In library** when every song has a file, and **Partly in library**
    otherwise.

  An album that Axis manages already keeps its switch and its profile, and
  gains the files as its songs. A second folder of an album that has its
  songs already is listed as **Recognized** with "A second copy", and its
  files stay as they are.
- **Waiting for you**: Axis isn't sure, and asks. This happens when two
  albums fit alike (two artists of the same name with an album of that
  title), when the tags name one album and the tracks fit another, or when
  one or two tracks fit by length and not by title, or the other way.
- **Not recognized**: nothing fits, the folder's files name two albums,
  the folder holds more than 200 audio files, or Axis couldn't read any of
  its files. Axis makes no notice for these.
- **Not looked at yet**: the folders that are left.
- **Songs on their own**: the folders of loose songs from step 1.

Each folder that waits for you makes one notice, "The folder ... in Music
waits for you", that links to its row on **Music on disk**. When more than
five folders wait, one notice counts them all and links to the
**Waiting for you** tab. A first look at a large collection makes one
notice, not thousands. See
[See what needs your attention](19-see-what-needs-your-attention.md).

## Answer a folder that waits

1. Open the notice, or open **Music on disk** and the **Waiting for you**
   tab. Each folder shows why Axis asks and the albums that may be it, each
   with its year, its artist and what MusicBrainz says to tell them apart.
2. Select one of these:
   - **It is** and the album's name, for the album that the folder is.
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
import asks before it files anything. This covers a folder named otherwise
that recognition is still looking at, one that waits for you with that
album among its answers, and one whose tags or names give the album's
title and artist. The album's page then asks **File these songs beside
them**, and names the folder.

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
- **Duplicates** doesn't list two copies of an album yet, and Axis has no
  **Delete this copy** for music. Both copies stay where they are.

## Verified

- Recognition is covered by `tests/test-music-identify.c` on 2026-12-26,
  with silent FLAC and MP3 files that `tests/tools/make-music-album.sh`
  makes with ffmpeg, read by the real ffprobe, against a stand-in of
  MusicBrainz: a release id looked up with one request; tags without ids;
  every file and folder the same, by name, size, modification time and
  contents, after recognition; the switch off and no search or grab
  queued; an album managed already; disc folders; two albums in one folder;
  songs on their own; a folder of 201 files; tags with a newline, a value
  of 5,000 bytes and bytes that aren't UTF-8; two albums that fit alike,
  answered; **It is none of these**; a person's search; release ids first,
  MusicBrainz away and a later run; and Missing songs.
- **Music on disk**, its notice for one folder and for six, an answer,
  **Missing songs**, its filter and its confirmation are covered by
  `tests/test-web-music.c`. Why the notice ends is covered by
  `tests/test-web-attention-reason.c`.
- A download of an album whose songs are in a folder of another name,
  which recognition found, waiting for your answer, is held with **File
  these songs beside them** (`tests/test-music-import.c`).
- Not run against a real collection, nor against the real MusicBrainz.
- Not tried in a browser.
