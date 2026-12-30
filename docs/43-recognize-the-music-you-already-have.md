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
   top of the Music folder are **loose songs**. Axis lists them and leaves
   them alone: it doesn't recognize single songs, and it makes no notice for
   them.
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

   When the search by tags finds no album, Axis searches for the folder's
   names. When that finds none either, Axis makes up to three more
   searches, and stops at the first one that finds an album that the files
   fit:
   1. The same title without its edition, such as `(Deluxe Version)` or
      `CD`. For an album tagged `s/t` or `self-titled`, Axis searches for
      the artist's name.
   1. The folder's names without their edition, for example when the tags
      name a song's artist.
   1. The words of the title and the artist in any order, for example when
      the punctuation differs.

   Axis compares at most three albums from each search with your files.

   When a folder would still end up not recognized, Axis looks among the
   albums of its artist for a similar title, such as `All Harbour Light` for
   `All Harbour Lights`. Axis always asks you about an album that it finds
   this way, and never recognizes the folder by itself, even when every
   file matches. The question says what Axis couldn't confirm, for example
   that the lengths differ.

   Axis does this only when it knows the artist from the albums that it
   already recognized in the same artist's folder, and when the name of that
   folder and the artist in the files' tags agree. In a folder such as
   `Jazz` or `Soundtracks`, Axis doesn't look.

   A word such as `EP`, `single`, `split` or `live` isn't an edition,
   because MusicBrainz lists those releases as albums of their own. When
   Axis finds an album only by leaving out such a word, it asks you.

   Axis compares an album that it finds this way with the files like any
   other, so a similar title alone never makes a folder recognized. The
   folder's card says which words found the album.

   It then matches the files to the album's releases as an import does: by
   track number and "track 3 of 12", title, length and ids. Only the files
   that are there count: a folder with two songs of a 12-song album fits
   that album as well as a folder with all twelve.

   Axis compares the files with the album's official releases of sound
   alone. When an album has none, for example because MusicBrainz lists
   only bootlegs or releases with a DVD, Axis compares the files with the
   releases that the album has, but only when no other album fits them. For
   a folder in the import folder, Axis then asks you, and files nothing
   until you choose the release on the album's page.

   Of an album's releases, Axis takes the one that every file fits. For
   example, a folder of 13 songs is the deluxe edition of 15 songs, not the
   standard edition of 12. When several releases fit alike, it takes the
   one that the tags' "of 12" names, then one with as many tracks as the
   folder has files, then the one that the tags name, then the album's
   main release, then the earliest, then the one with the fewest tracks.

   A file's length fits its track within 3 seconds. When the file's title
   and its track number (and disc, when the file says one) are the track's,
   it fits within 10 seconds, because a length that someone typed into
   MusicBrainz in whole seconds, or a short pause after the last song, is no
   reason to doubt it. So 12 files "of 12" whose last song is 4 seconds
   longer than on the CD of 12 tracks are that CD, and not a limited edition
   of 30 tracks that has the song at their length.

   Sometimes MusicBrainz has one length simply wrong. When every file of a
   folder of 4 or more is a track of the release by its title, disc and
   number, Axis still recognizes the album when at most one file in ten
   (and at least one) is farther off by its length alone. It links that file
   as its track, and the folder's card names it, for example "Disc 2, track
   7, The Seventh Lock, is 1:45 longer than MusicBrainz lists it." When
   another release of the album fits every file with nothing off, Axis may
   take it instead, as the next paragraph says.

   Sometimes the tags name another edition of the album than the one that
   the files are. For example, one track is 16 seconds longer than on the
   edition that the release id in the tags names, or one file is no track of
   that edition, and every file fits another edition of the same album
   exactly. The album isn't in doubt, so Axis recognizes the folder as the
   edition that fits, without asking, and the card says so: "The files' tags
   name another edition, which they do not fit: track 12, Glass Ferry, is 16
   seconds longer than on that edition." A complete album stays complete:
   when the edition that the tags name has a track for each file and no
   more, Axis takes another edition only if it has as many tracks, so 12
   songs with one length off are the CD of 12, not 12 songs of a limited
   edition of 30. Axis changes nothing in the files: their tags keep the
   other edition's id. An import of a download doesn't
   do this: it goes by the release id in the tags and asks you, or refuses
   the download.

   A file's recording id is strong evidence when it's the track's. When it
   isn't, but the file's title, its disc and number, and its length (within
   10 seconds) are the track's, Axis matches the file as if it had no
   recording id. MusicBrainz merges recordings and points tracks at the
   recording it keeps, so an id in older tags can go stale. Without that
   rule, one such file kept a whole album folder from being recognized. An
   import of a download weighs recording ids the same way.

   A title tag that differs slightly from MusicBrainz's title also fits,
   when the file's track number (and disc) and its length within 3 seconds
   are the track's. Slightly means a space more or less, such as
   "Saltmere 214" for "Saltmere214", or at most one mistyped letter in every
   five, such as "Saltglass" for "Saltgrass". Numbers and words that make
   another song must be the same on both sides, so "Part 1" never fits
   "Part 2", "Intro" never fits "Outro", and "Example Light (Live)" never
   fits "Example Light". Axis also reads the multiplication sign that
   MusicBrainz writes in some titles as the letter x, takes MusicBrainz's
   "[untitled]", "[unknown]" and "[no title]" as one title, and matches a
   title made only of signs, such as ten slashes, when it is exactly the
   same. The folder's card names each file whose title differs slightly,
   for example "Track 8's title tag differs slightly ("Example Tyde")." An
   import of a download is stricter: it asks you before it files a download
   with such a title.

Axis looks at folders whose files carry a release id first, because each
costs one question to MusicBrainz. It asks MusicBrainz at most one question
every 1.25 seconds, in the lane that leaves room for people's own searches,
and starts no question in the last 5 seconds of a run. What it found is
saved for each folder as it goes, so after a restart it goes on with the
folders that are left.

At times MusicBrainz is busy with everyone's requests and turns some of them
away, whoever asks. Axis asks again by itself, at the same pace, until the
run's time is up. When MusicBrainz asks Axis itself to slow down, Axis waits
a little longer each time, from 2 seconds up to 16, and asks again about the
same folder. Neither counts against the folder: it gets no problem and no
wait. When the run's time is up first, the next run starts with that folder.

To see how busy MusicBrainz is, read the line of the job that recognizes
your music, on the **Jobs** page or in the log. It ends, for example,
"MusicBrainz's requests: 14 answered, 21 turned away as busy". When the
run's time was up before MusicBrainz answered, it adds "MusicBrainz is busy,
so Axis asks again by itself: the next run starts with the folder it was
at".

The line also counts the requests that failed. "Failed because no connection
to MusicBrainz could be opened" means that MusicBrainz refused the
connection, or that none was open within 30 seconds. The folder stays as it
was, and the next run tries again.

When MusicBrainz doesn't answer for a folder, the folder waits, and
**Music on disk** shows why. Axis tries it again after 10 minutes, then
after twice as long each time, at most a day, and after the other folders.
A folder never stops the others, and the folder that has waited longest is
tried first. When MusicBrainz answers for other folders but not for this
one 5 times in a row, the folder is listed as not recognized with that
reason, and you can search for its album. When MusicBrainz answers for no
folder at all, it's away: after two folders in a row, Axis stops asking for
a while, from 5 seconds up to 10 minutes. No folder is charged for that
time, and no folder is marked as not recognized.

When the job has no folder left to read or match, it records how it chose the
release of each album that it recognized: by the release id in the tags, as
the only release that the files fit, or as the best of several. Axis keeps
this for
[Fix tags](39-find-and-download-music.md#fix-the-tags-of-files-in-your-library).
For an album whose releases Axis never fetched, such as one that it recognized by
its release id, this costs one more question to MusicBrainz, or a few for an
album with many releases. So after an update, the job may ask MusicBrainz for
some time although every folder is recognized. Its line on the **Jobs** page
then says, for example, "how the release was chosen was recorded for 25
folders". The album, release, and songs that a folder was recognized as don't
change. The album's cover can change, as it can when you open the album's page.
If MusicBrainz is busy, the next run of the job goes on.

When an update of Axis changes how it matches albums, Axis may check again
the folders that wait for you or that it didn't recognize. It never undoes
your answers or searches, and it doesn't read the files again. It asks
MusicBrainz again: one question for a folder whose files carry a release
id, and up to five searches for one whose files don't.

When an update of Axis reads more files as audio, for example MP3 files
with very large tags, Axis reads again each file that it couldn't read as
audio before. A folder that holds such a file is checked again, even one
that Axis recognized: it keeps the album that it was recognized as. A
folder that you answered or searched for keeps your answer, and its files
aren't read again.

## What comes of each folder

Open **Music**, then **Music on disk**. The **Progress** card says, for
example, "Axis has checked 240 of 1200 album folders: 220 recognized, 4
wait for you, 16 not recognized." The tabs list the folders by what came of
them. Each folder's card starts with how many audio files it has, for
example "12 audio files in the library folder Music."

- **Recognized**: one album fits, every file is a track of one of its
  releases by title and length, and something beyond the tracks names that
  album: a MusicBrainz id in the tags, album and artist tags that agree on
  every file and name it, or the folders' names. A track without a file is
  no fault: one or two songs that you kept of an album are that album.
  The card says "Recognized as" and the album, and how many of the
  folder's files match its tracks. Axis adds the album to Music with:
  - **Get this album** off, so that Axis neither searches for it nor
    downloads anything for it until you turn that on;
  - **Found on disk** as how it came, the folder as its library folder, and
    the default format profile from **Music settings**;
  - the album's own folder, such as `Rock/Bo Sample/Copperfen Nights`, only
    when there is no doubt which folder that is (see
    [The album's own folder](#the-albums-own-folder));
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
  files stay as they are. A folder whose files fit another edition of the
  album than the one their tags name is listed as **Recognized** too, as
  the edition that they fit, and its card names the edition that the tags
  name.
- **Waiting for you**: Axis isn't sure, and asks. This happens when:
  - Two albums fit alike, such as two artists of the same name with an
    album of that title, or an album and the single of its title track
    when a folder holds only that song. A tag such as "track 1 of 12"
    settles it for the album, and "track 1 of 1" for the single.
  - The tags name one album and the tracks fit another: their release
    group id names another album, or their release id is a release of
    another album.
  - The release id in the tags names a release that the files don't fit,
    and no other edition of that album fits every file. Axis then weighs
    the album's other releases and the albums that the tags name, and asks
    rather than trusting the id. When another edition of the same album
    fits every file, Axis doesn't ask: it takes that edition.
  - The files fit an album, but their tags don't all name it and the
    folders' names don't either.
  - One or two files fit a track only in part, or are no track of it, or
    more lengths are off than Axis takes. The question names each file or
    track and what is wrong, for example "track 2, Lantern Weather, is 25
    seconds longer than on the 2019 CD release (12 tracks)." When a title
    is what differs, the question quotes the file's title tag and the
    track's title, because a file's name can look like the track's title
    while its tag says something else: for example "08 - Example
    Tidings.flac is titled "Example Tidings", and track 8 is "Example
    Tide"." A file without a title tag "has no title tag".
- **Not recognized**: nothing fits, the folder's files name two albums,
  the folder holds more than 200 audio files, Axis couldn't read any of
  its files, or MusicBrainz didn't answer for it 5 times in a row. The card
  says which. Axis makes no notice for these.
- **Not checked yet**: the folders that are left. A folder that waits to
  be tried again says why.
- **Loose songs**: the folders of loose songs from step 1.

### The album's own folder

An import of the album asks you before it files a song into a folder of
yours, so the album's own folder only says where to look first. Axis
records a folder as the album's own folder only when there is no doubt:

- `Bo Sample/Copperfen Nights` with songs 1 to 6, and one song of it in
  `Bo Sample/A Night Drive`: `Bo Sample/Copperfen Nights`, the folder named
  for the album.
- `Bo Sample/Rips 2019` with songs 1 to 8, and one song of it elsewhere:
  `Bo Sample/Rips 2019`, the folder that holds most of its songs.
- One song of the album in `Bo Sample/A Night Drive`, and no other: none.
- Two folders named for the album, such as `Bo Sample/Copperfen Nights` and
  `Bo Sample/Bo Sample - Copperfen Nights`: none.
- `Copperfen Nights` at the top of the Music folder: none.
- A folder that holds a song of another album too, such as a
  `Greatest Hits` folder or a playlist's folder: none.
- A folder named for another album of the artist, such as
  `Bo Sample/Tidewater Almanac`: none, when Axis knows that album.

A folder that holds most of the album's songs counts only when it holds two
songs of it at least, more than half of the songs of it that you have, and
more than half of its own files. A song of the album in any other folder is
linked to the album as a song that you have, and the folder stays as it is.

### A folder that is no longer there

When a scan no longer finds a folder that you answered, for example while a
disk is away, Axis keeps your answer for 30 days and leaves the folder out
of the lists. When the folder is back, so is your answer.

### Notices

Each folder that waits for you makes one notice, "The folder ... in Music
waits for you. Axis is not sure which album it is.", that links to its card
on **Music on disk**. When more than
five folders wait, one notice counts them all and links to the
**Waiting for you** tab, and it stays one notice until three or fewer wait,
so that answering a few doesn't turn it back into many. A first look at a
large collection makes one notice, not thousands. See
[See what needs your attention](19-see-what-needs-your-attention.md).

## Answer a folder that waits

1. Open the notice, or open **Music on disk** and the **Waiting for you**
   tab. Each folder says why Axis asks. When Axis asks about one album, the
   sentence names it. When it asks about several, the card lists them, each
   with its year, its artist and what MusicBrainz says to tell them apart.
2. Select one of these:
   - **Yes, it is this album**, or **It is** and the album's name when
     there are several. Axis links the files that are tracks of that album
     as its songs. A file that isn't a track of it is left alone and isn't
     linked, and the folder's card names it.
   - **No, it is another album**, or **None of these** when there are
     several. The folder is then listed as not recognized, and Axis leaves
     it so, even when its files change. To name the album, search for it.
   - **Search for the album**, to find it yourself. See
     [Search for a folder's album](#search-for-a-folders-album).

You stay in the list: only that folder's card changes, and says what you
answered. In a browser without scripting, the page loads again at the same
folder, and boxes that you ticked on other folders are unticked.

Axis applies your answer on its next pass, usually within a minute, and the
folder's card then says what came of it.

### Answer many folders at once

When Axis proposes one album for a folder, the folder's card has a box with
that album. To say yes to several folders together:

1. On the **Waiting for you** tab, tick the folders whose proposed album is
   right. Above and below the list are three buttons that help:
   - **Tick all on this page**.
   - **Tick all** and a number, when the list has several pages. This ticks
     every folder with a proposed album, on every page. A box that you then
     untick on the page is left out.
   - **Untick all**.

   Otherwise, ticks count for the page of the list that you are on. Confirm
   them before you open another page.
2. Select **Confirm the ticked albums**. Nothing is saved yet. The next page
   lists each folder with its album and how many of its files are songs of
   that album, for example "10 of 12". It has two parts:
   - The folders where every file fits. These are ticked.
   - The folders to look at first, each with the reason. These aren't
     ticked, because some files don't fit the album, their tags name another
     album or edition, or Axis hasn't compared the files with the album yet.
     Tick a folder if the album is right all the same. To tick all of them,
     select **Tick all** and their number above that part. **Untick all**
     clears that part again. Neither button saves anything.
3. Select **Confirm**, above or below the folders.

A folder that you leave unticked isn't removed: it stays in the list as a
question, and its files stay on disk. Its songs that aren't in Music yet
don't show there until you confirm the album.

You return to the same page of the list. A line says how many folders Axis
confirmed. It names each folder that it left out, with the reason and a link
to it, for example because the folder was answered in another window, or
because Axis now proposes another album for it. Such a folder is never
answered for you.

A confirmation is the same answer as **Yes, it is this album** on each card:
files that don't fit are left alone, nothing on disk changes, and an album
that is new to Music is added with **Get this album** off. Axis confirms at
most 500 folders at once. When more are ticked, the page takes the first 500
and says how many stay in the list for the next time.

A folder with several albums to choose from has no box: answer it on its
card. There is no way to say no to many folders at once.

## Search for a folder's album

When MusicBrainz has no album by the words of a folder, the folder's card
names the titles that Axis searched for, for example "MusicBrainz has no
album named Harbour Lights CD by Iron Wren or Harbour Lights by Iron Wren,
and a search for the words in any order found none." When Axis also looked
among the artist's albums, the sentence says so. If you know the album by
another title or artist, search for it. You can do so for a folder that
waits for you, too:

1. Open **Music on disk**, then the **Not recognized** or the **Waiting for
   you** tab.
2. On the folder's card, select **Search for the album**. The search opens in
   the card.
3. Check the **Artist** and the **Album**, and select **Search**. Axis asks
   MusicBrainz, and shows the albums that it has stored already until the
   answer comes. While MusicBrainz is busy, Axis asks again by itself for
   about a minute, and then offers **Try again**.
4. Select **Use this album** next to the right one, or **Close** to leave
   the folder as it is.

**Use this album** is the same answer as **It is** and the album's name:
Axis links the files that fit on its next pass. If no file fits, the folder
is listed as not recognized.

In a browser without scripting, **Search for the album** opens a page of its
own. Axis then searches on its next pass, ahead of the other folders, and
matches the folder's files to what it finds. If the files fit, the album is
added with its switch off. If they don't fit well, the folder waits for you
with what the search found, so that you can say which it is.

Axis doesn't offer a search for a folder of more than 200 files: split it
into one folder for each album first.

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

The confirmation also says, for each album, where its songs go and which it
skips:

- When the album's own folder holds songs of yours: "Axis files the 2 it
  lacks (Marrowfield and Last Ferry) into your folder Bo Sample/Copperfen
  Nights, beside your songs there, and skips the 10 it has (...)". Your
  confirmation is your yes to that, for those folders, and the album's
  imports then file beside your songs without asking.
- When the album's own folder is one that Axis made: "into its folder ...".
- When the album has no folder of its own and your folders hold songs of
  it: Axis asks you before it files them.

Each album's switch is then on. Axis searches for it on its schedule, takes
only the songs that it lacks, and replaces no file. When the album's folders
are no longer the ones that the confirmation named by the time a download
comes, for example because a new folder of yours holds a song of it, the
import asks you first. When the folders changed between the page and your
confirmation, nothing changes and the confirmation is shown again with the
folders as they are.

To get the songs of one album only, open the album and select
**Get the missing songs** there.

## When you add an album that you have

An album that Axis recognized is in Music already. **Add music** shows it
as in Music, and adding it again is refused with a link to the album, so
Axis doesn't download it again.

### When a download comes for an album that you have songs of

Axis never files a song among your own songs without your yes. Before an
import files anything, it reads every folder of yours that may hold songs
of the album:

- The folders that recognition linked to the album.
- The album's own folder, and the folder that Axis would file the album
  into, in any letters.
- A folder named otherwise that waits for you with that album among its
  answers, or whose tags name the album's MusicBrainz id.
- A folder whose tags or names give both the album's title and its artist.
  Names are compared whole: a folder of the artist "Sample" isn't one of
  "Bo Sample". A folder that you answered **None of these** or **No, it is
  another album** for is never one.

When one of these holds songs of yours, the import waits for you, files
nothing, and makes one notice that links to the album. The album's page
names every folder, what each one holds, the songs of the download that
Axis skips because you have them, and the songs that it files. For example:
"Your library already has songs of this album that Axis did not file, in 2
folders: Bo Sample/A Night Drive (1 of its songs) and Bo Sample/Copperfen
Nights (6 of its songs). Axis has not touched them. Of this download, Axis
skips the 7 songs you have already (...) and files the 5 songs the album
lacks (...)."

A song that you have in any of those folders is skipped, wherever it is.
Axis tells your files apart by their MusicBrainz ids, their tags, their
lengths and their names, such as `03 - The Saltmere Road.flac`,
`Track 03.flac` or `track03.flac`. When it can't tell which song a file is,
because it can't read the file and its name gives no number, the question
says so and names the file, and Axis files none of the songs that the file
could be. Once the Music folder's next scan has read it, select
**Retry the import**.

The page then offers one or both of these, as they apply:

- **File these songs beside them** puts the songs that the question names
  into your folder that it names, at the names that the naming setting
  gives them. Axis offers it only for the album's own folder, or for the
  one folder of yours that is named for the album or holds most of its
  songs, and never for a folder at the top of the Music folder or one that
  holds songs of other albums.
- **File the album in its own folder** puts them into the album's own
  folder, which Axis makes when it isn't there, such as
  `Bo Sample/Copperfen Nights (2019)`, and leaves your folders as they are.
  Axis offers it when that folder isn't one of yours.

Each button opens a confirmation that says what it does, there. Neither
files a song that your folders have, and neither replaces a file: a name
that is taken stays as it is, and that song isn't filed. Your answer holds
for that download only. When the download brings only songs that your
folders have, or may have, the page offers no filing, and you can say which
album the folders are on **Music on disk**, or refuse the download.

Just before it files, Axis reads your folders again. When the folder that
you agreed to was renamed, moved or removed since, is another folder now,
or holds songs that Axis hasn't read, Axis files nothing, makes no folder
in its place, and the album's page says why. When your folders hold songs
that the question didn't count, Axis asks again.

A song that an import placed counts as the album's own, never as yours,
also when Axis stopped part-way and a scan saw the song before the import
was recorded. This holds for a song that Axis wrote with its tags too.
With **Write tags at import** on, Axis writes the tags into a new copy of
each MP3 or FLAC song as it files it, never into a file of yours, and
recognition reads that copy as the album it was imported as.

## Limits

- Recognition takes time on a large collection: about two hours for 2,000
  albums whose files carry release ids, once their files are read, and
  several hours or days for many thousands without ids, at one question
  every 1.25 seconds.
- Loose songs, such as a folder of singles or mixes, aren't recognized.
  Axis lists them and leaves them alone.
- A folder that holds two albums, or more than 200 audio files, isn't
  recognized. Put each album in a folder of its own.
- MP3 files keep their recording ids in a frame that Axis doesn't read, so
  an MP3 is matched by its release id, its tags, its name and its length.
  An MP3 that Axis tagged at import also has its recording id in a frame
  that Axis reads.
- A song that Axis linked although its length is far from what MusicBrainz
  lists is counted as a song that you have. Axis records the difference,
  but no other page shows it yet.
- Axis groups files by their folders before it reads them. Two folders
  whose names aren't disc names, such as `One` and `Two`, are two album
  folders even when their tags say "Disc 1" and "Disc 2". Each is
  recognized as the album, and the album gets the songs of both.
- An album's release is the one that the first of its folders fits. A
  second folder of the same album doesn't change it.
- **Duplicates** lists two copies of an album, and both stay until you
  delete one: see
  [Two copies of an album](05-imports-leftovers-and-cleanup-jobs.md#two-copies-of-an-album).
  **Delete this copy** removes the copy's audio files only, not its cover
  or its folder.
- Axis knows that a folder is named for another album only when that album
  is in its catalogue, for example after you added it or followed its
  artist. A folder named for an album that Axis doesn't know, which holds
  most of this album's songs and nothing else, can become this album's
  folder. The import still asks before it files a song there, and names it.
- **File the album in its own folder** also skips the songs that your
  folders have, so the album's own folder may never hold every song. A
  later download asks again.
- A question names at most 30 songs in each list, and at most 8 folders.
  When songs of the album are in more than 8 folders of yours, the import
  files nothing among them, and says so.
- Axis files none of the songs that a file it can't tell could be, even
  when you answer. Move the file, or let the next scan read it, and retry
  the import.

## Verified

- The record of how an album's release was chosen is covered by
  `tests/test-music-identify.c` on 2026-12-28, against the stand-in of
  MusicBrainz: files that name their release, and one that names another; one
  release that fits, by the year, by "of 12" and by the disc total; four that
  fit alike; an edition whose song is 4 seconds longer; a radio edit; a title
  one letter off; a file that is no audio; a list of releases that isn't
  whole; more than 50 releases that fit; other releases without lengths,
  tracks, or a date; a promotion, a bootleg, and a release with video; a folder
  that changes meanwhile; MusicBrainz busy; an album recognized before the update, with its folder, songs and
  history unchanged; MusicBrainz away; and an album that MusicBrainz no
  longer has. How long it takes for a real collection isn't verified.
- The look among the artist's albums is covered by
  `tests/test-music-identify.c` and `tests/test-music-import-folder.c` on
  2026-12-28, against the stand-in of MusicBrainz, and always ends in a
  question or in nothing: titles that differ by a letter, a word, a space, a
  numeral or a subtitle; an artist's name written with a space more; what
  the question says of lengths, tracks and files; two similar albums; a new
  recording beside the recognized album; an artist that Axis doesn't know,
  and tags or a folder that name another (not looked for); a folder that
  nothing is found for; an old list of the artist's albums; a run that ends
  before the look; and a folder in the import folder. Folders that are
  recognized or asked about without the look end the same with it. The real
  MusicBrainz was asked one such search by hand; the whole look isn't
  verified against it.
- The searches that follow one that found nothing are covered by
  `tests/test-music-identify.c` on 2026-12-28, against the stand-in of
  MusicBrainz: a title with an edition; tags that name a song's artist; an
  untagged folder with a bitrate in its name; a title without its spaces;
  a title that a tag cut off, with and without the whole title in the
  folder's name; `s/t`; an `EP` whose songs an album of the same title has
  (asked); an artist written with full stops; an artist's name written shorter (asked); an album
  of the same artist with other tracks (not recognized); a folder that
  MusicBrainz has nothing for, with four searches; three wrong albums that
  one search finds before the next finds the right one; a run that ends between
  two searches; an album whose only release is a bootleg, alone and beside
  an official album; and the folders checked again after the update. How
  the real MusicBrainz answers these searches isn't verified.
- Recognition is covered by `tests/test-music-identify.c` on 2026-12-26,
  with silent FLAC and MP3 files that `tests/tools/make-music-album.sh`
  makes with ffmpeg, read by the real ffprobe, against a stand-in of
  MusicBrainz: a release id looked up with one request; tags without ids;
  every file and folder the same, by name, size, modification time and
  contents, after the job, after each answer on **Music on disk** and
  after a run cut short and taken up again; the switch off and no search
  or grab queued; an album managed already; disc folders, a Bonus folder,
  album tags that end in "(Disc 1)" and "[CD2]", and a folder of another
  name inside an album; two albums in one folder; loose songs; a
  folder of 201 files; tags with a newline, a value of 5,000 bytes and
  bytes that aren't UTF-8; one and two songs of an album, with a release id
  and with tags only, in MP3 and FLAC; an album and the single of its title
  track, with and without "track 1 of 12"; 13 files of the deluxe edition
  and 12 of the standard one; an album under a genre's folder; two albums
  that fit alike, answered; an answer that links only the files that fit;
  **None of these**; a person's search; release ids first;
  MusicBrainz away for every folder, and for one folder only; a file that
  can't be opened; a release id that the files don't fit; a file rewritten
  in place; a folder that a scan missed, and its answers kept; the run's
  time limit and another job on the metadata queue; a restart; a
  compilation of Various Artists; and Missing songs. On 2026-12-26 also the
  lengths: a last song 4 seconds longer than the CD of 12 has it, with and
  without its release id; 14 files of 16 each about 3 seconds longer than
  lengths in whole seconds; another edition whose last song really is 25
  seconds longer (asked then, taken since 2026-12-27); a reissue of 27 files with one length and with two lengths
  far off (recognized), with three (asked), and with one whose title
  differs too (asked); 3 files with one 25 seconds off; files without track
  numbers; the folders checked again after the update; and a file that
  couldn't be read as audio, read again. Also on 2026-12-26: a folder of
  two discs in which one file's recording id isn't the one that MusicBrainz
  gives its track (recognized, every file linked), the folders checked again
  after that update, the reason of a folder of one file and of two files
  that don't fit, and a download with one such file (filed, by
  `tests/test-music-import.c`). On 2026-12-27 another edition of the same
  album: one track 16 seconds off the edition that the tags name, and a
  file that is no track of it, each recognized as the edition that fits,
  with the sentence; 12 songs with one length off the CD of 12 that only a
  limited edition of 30 fits better (the CD kept, also when checked again);
  part of an album; two editions that fit alike, the earlier taken; the
  album named by the release id alone; a file that is no track of any
  edition (asked); tags that name another album by their release group id
  or their release id (asked); a second copy that fits another edition
  (still a second copy, on Duplicates, and recognized again as the album's
  songs once the other copy is gone); and the folders checked again after
  that update.
- **Music on disk**, its notice for one folder and for six, an answer, a
  folder that waits and says why, a folder that a scan missed,
  **Missing songs**, its filter and its confirmation are covered by
  `tests/test-web-music.c`. Why the notice ends is covered by
  `tests/test-web-attention-reason.c`.
- The album's own folder is covered by `tests/test-music-identify.c` for
  each layout of the table in
  [The album's own folder](#the-albums-own-folder), and the history's kinds
  by the same file.
- The imports beside a person's folders are covered by
  `tests/test-music-import.c`: a folder named otherwise that waits for your
  answer; the album's folder with two of your songs, where the question
  names the folder and the two songs and nothing is filed until you answer;
  a folder with every song; a folder that the index hasn't read; two songs
  under a genre's folder, recognized, then the question, then the download
  filed into that folder; the same two songs waiting for your answer; a
  stray song in a folder that is no album's, beside the album's own folder
  and alone; a folder named for another album; a `Greatest Hits` folder;
  two folders of yours; `Track 03.flac` names; a file that Axis can't
  tell; a folder renamed, replaced and turned into a link between the
  question and your answer; a stop part-way and a scan before the import
  is taken up again; a folder at the top of the Music folder; **Get the
  missing songs** for the album's folder, and a new folder after it; and
  folders that hold no import (an artist "Sample", a title alone,
  **None of these**).
- The answers on the album's page, their confirmations and notices are
  covered by `tests/test-web-music.c`.
- Not run against a real collection, nor against the real MusicBrainz.
- Not tried in a browser.
