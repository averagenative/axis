# Put music into an import folder

This page shows you how to give Music an import folder: a folder that you
copy album folders into, and that Axis files them from. Axis waits until
each folder stops changing, checks its songs as it checks a download,
recognizes the album, and moves the songs into the album's Music folder at
the names that the naming setting gives them. Anything that Axis isn't sure
of stays where it is, and the **Import folder** page under **Music** lists
it with its question. The example import folder is `music-import` on the
disk at `/srv/media`, the example Music folder is `Music` on the same disk,
and the example album is "Copperfen Nights" by Bo Sample. Allow about 10
minutes.

Books has an import folder of its own; see
[Put books into an import folder](33-put-books-into-an-import-folder.md).
Movies and TV have no import folder yet.

## Before you begin

You need:

- An administrator account. Only administrators can add a library folder
  and see the **Import folder** page.
- The Music module switched on. See
  [Find and download music](39-find-and-download-music.md).
- A **Music** library folder of the kind **A folder Axis keeps itself**.
  Axis files the albums from the import folder there. See
  [Add disks and library folders](02-add-disks-and-library-folders.md).
- MusicBrainz answering. Axis recognizes each album there.
- **Read-only storage** switched off in **Settings**, so that Axis can
  move files on your disks. See
  [Imports, leftovers and cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md).

## Make the import folder

1. Make the folder on the disk, inside the disk and not at its top:

   ```sh
   sudo mkdir /srv/media/music-import
   sudo chown 1000:1000 /srv/media/music-import
   ```

   Use the user that Axis runs as. Axis renames files out of the folder, so
   it needs to write to the folder and to each folder below it.
2. Open **Library**. On **Disks and library folders**, select **Library
   folders on these disks**.
3. In the **Add a library folder** card, choose the **Disk** that holds the
   folder, and in **Directory**, enter `music-import`.
4. For **What it holds**, choose **Music**.
5. Under **Kind of folder (Books and Music only)**, choose **An import
   folder: Axis takes the books or the music put here and files them**.
6. In **Name**, enter a name you'll recognize, for example `Music import`.
7. Select **Add the library folder**.

To make a Music folder that you added before into an import folder, open
its page from **Library folders**, choose the kind in its **Kind of folder**
card, and select **Save the kind of folder**.

Axis refuses an import folder, and says why, when:

- The folder is the top of the disk.
- The folder is one of Axis's own folders (`.axis-work`, `.axis-recycle`,
  or any other whose name begins with `.axis-`), or inside one.
- The folder is inside another library folder, or holds one.
- The folder holds files that Axis keeps in its library, or an album has it
  as its folder.

Don't make the folder that holds your collection an import folder. Axis
moves every album out of an import folder into a Music folder, so an import
folder is a place that music passes through, never a place where it stays.
That is why Axis refuses a Music folder that holds files or albums: add an
empty folder beside your collection instead, and keep the collection in a
Music folder of the kind **A folder Axis keeps itself**.

A Music folder that an import folder files into stays a folder that Axis
keeps: Axis refuses to change its kind until you choose another folder for
the import folder. Axis also refuses to change the kind of an import folder
while it files an album from it. Select **Leave it there** for that album
on the **Import folder** page first.

Axis never scans an import folder as a library folder, and no album has it
as its folder.

## Choose what the folder does

1. Open **Media**, then **Import folder** under **Music**.
2. In the card of the import folder, set its choices:
   - **Music folder for new albums**: a Music folder that Axis keeps. It
     is **None yet** until you choose one. An album that is already in
     Axis is always filed into its own Music folder, the one its page
     shows.
   - **Format profile for new albums**: the profile of an album that the
     import folder adds to Axis. It also decides which formats the import
     takes for that album.
   - **Add albums that are not in Axis yet**: on by default. Axis adds an
     album that it recognizes and doesn't have, into the Music folder
     chosen above, with **Get this album** off, so that Axis doesn't look
     for the songs that the album lacks. When it's off, the folder of that
     album waits for **Add the album and file it**.
   - **Clean up after filing**: off by default. See
     [Clean up after filing](#clean-up-after-filing).
   - **Tag what this folder brings in**: off by default. See
     [Tag what this folder brings in](#tag-what-this-folder-brings-in).
3. Select **Save the choices**.

## Put albums into the folder

Put each album in a folder of its own at the top of the import folder:

```text
/srv/media/music-import/
  Bo Sample - Copperfen Nights (2019)/
    01 - Copperfen Nights.flac
    02 - Lantern Weather.flac
    ...
    cover.jpg
```

These shapes are one album too:

- An artist's folder that holds one album's folder, such as
  `Bo Sample/Copperfen Nights (2019)/`.
- An album's folder with disc folders in it, such as `CD1` and `CD2`, or
  `Disc 1` and `Disc 2`.

Axis looks at the import folder every minute, with the job **Filing the
music put into the import folders**. It takes a folder once nothing in it
has changed for two minutes, and two looks in a row saw it the same. A
folder that holds a file with a name that a program writes to first (one
that ends in `.part`, `.partial`, `.crdownload`, `.download`, `.tmp`,
`.temp` or `~`), or a song that a program still has open for writing,
waits until the file is done. While a song is open for writing, Axis reads
none of the folder's files and tries again after a minute, then after longer
each time, up to 15 minutes. The same wait holds an album's folder while
another import of that album is open, such as a download that is being
filed. The card says how long until Axis looks again. Once the file is
done, or the other import has ended, the next wait starts at a minute
again.

Some programs write each file under a name that begins with a dot first,
such as `.01 - Copperfen Nights.flac.Xa8f2`, and rename it when it is done:
rsync without `--inplace`, and Syncthing, do. Axis doesn't list a name that
begins with a dot, so a folder that such a program fills looks finished
with the files already there. When the program pauses for more than two
minutes, Axis can take the album in part. To avoid this, copy one album at
a time, or copy the album to another folder on the same disk first and then
move it into the import folder with one rename, such as `mv`. Songs that
come into a folder while Axis files it aren't lost: once the import ends,
Axis takes the folder again for them, and its card says so.

## What Axis does with each folder

1. **Checks the folder.** A folder that isn't one album's folder waits for
   you, and its card says why. See [What waits for you](#what-waits-for-you).
2. **Reads each audio file** with ffprobe, without following a link and
   without changing a file.
3. **Recognizes the album** by the rules of Music on disk: release ids in
   the tags first, then the artist and album in the tags, then the folder's
   name, against MusicBrainz. See
   [What comes of each folder](43-recognize-the-music-you-already-have.md#what-comes-of-each-folder).
   Only an album that Axis is sure of is filed by itself. When MusicBrainz
   doesn't answer, the folder waits quietly and Axis tries again later.
4. **Files the songs through an import, as for a download.** The same
   checks run: each file must decode, a lossless claim must hold, and the
   files must match a release of the album. The songs get the names that
   the naming setting gives them, in the album's folder. The import is
   listed on the **Imports** page, and the album's history says what was
   filed.

   The import holds each song to its track's length more strictly than
   recognition does: within 3 seconds, as for a download. When Axis
   recognizes an album whose song is, for example, 5 seconds longer than
   MusicBrainz lists it, the import files nothing and the card shows its
   question, which names the song. Select **File these songs** if they are
   the album's songs, or **Leave it there**.
5. **Asks before your folders.** When the album's folder, or a folder of
   its artist, holds songs that Axis didn't file, the import files nothing
   and the card asks you first, naming the folder and the songs. See
   [When a download comes for an album that you have songs of](43-recognize-the-music-you-already-have.md#when-a-download-comes-for-an-album-that-you-have-songs-of).
6. **Files only what the album lacks.** An album with some songs already
   gets the others, with no question: you brought what you have. A song
   that the album has stays in the import folder, and the card says how
   many audio files stayed. Axis never replaces a file.

On the same disk, a song moves by one rename. To another disk, Axis copies
the song, checks the copy, and then deletes the song in the import folder.

An album that has every song already isn't filed. Its card says so, and its
folder stays where it is. A folder that brings only songs that the album
has already isn't filed either, and its card offers **Leave it there** and
no **Look again**, because looking again changes nothing. When what is in
the folder changes, Axis looks at it again by itself.

## What waits for you

A folder or a file that Axis doesn't file waits on the **Import folder**
page, with its reason and the answers that fit it. Each one makes one
notice on **Needs attention**, which names it and links to its card. More
than five make one notice that counts them, which stays one notice until
three or fewer wait.

| The card says | What to do |
| --- | --- |
| Axis isn't sure which album this is | Select the album it is, such as **It is Copperfen Nights by Bo Sample**. When more than one album fits, no answer is drawn as the main one: read each before you select it. |
| This is an album that isn't in Axis | Select **Add the album and file it**, or turn on **Add albums that are not in Axis yet**. |
| Your library already has songs of this album that Axis didn't file | Read the question, then select **File these songs beside them** or **File the album in its own folder**. Each answer says what it does. |
| Choose a Music folder for new albums | Choose it in the import folder's card, then select **Save the choices**. Axis looks again by itself. |
| Axis already has every song of the album | Delete the folder yourself when you don't want it, or select **Leave it there**. |
| These files bring none of the songs that the album lacks | Delete the folder yourself when you don't want it, or select **Leave it there**. |
| Axis doesn't recognize this folder | Tag the files with MusicBrainz Picard, or name the folder `Artist - Album (Year)`, then select **Look again**. |
| This file isn't an audio file, or this folder holds no audio file | Take it out of the import folder. |
| This folder holds the songs of more than one album folder | Put each album's folder at the top of the import folder on its own. |
| This loose song isn't in an album folder | Put it into a folder of its album, named `Artist - Album`. |
| This is an archive, or this folder holds one | Unpack it in the import folder yourself, and take the archive out. Axis never unpacks an archive. |
| This is a symbolic link, or this folder holds one | Put the files themselves into the import folder. Axis never follows a link. |
| This folder has folders more than 4 levels deep | Put each album's folder at the top of the import folder. |
| The name holds a control character | Rename it. The page shows the character as an escape. |
| This folder holds more than 200 audio files | Put each album's folder at the top on its own. |
| This folder holds more than 10,000 files and folders | Put each album's folder at the top of the import folder on its own, or copy the albums in a few at a time. Axis takes nothing from a folder this big. |
| The import ended without filing these files | Read the reason, then select **Look again**. This happens, for example, when someone dismisses the import on the **Imports** page. When Axis dismissed it, because the folder changed while a question waited, the reason says "Dismissed by Axis". |
| Axis couldn't read any of the audio files in this folder | Check the files. They may be damaged, or not what their names say. |
| Some tracks fit the album only in part | Check the files that the card names. Select **File these songs** if they are the album's songs, or **Leave it there**. Your answer is for the files that the question was about: when they change before Axis files them, Axis asks again about the files as they are. |

Select **Leave it there** to stop a card from asking: Axis files nothing of
it and asks nothing until it changes. When a folder that waits changes,
Axis looks at it again by itself, from the start: which album it is, too,
even if you answered that before. **Look again** starts from the start the
same way. When you take a folder out of the import folder, its card goes
too, once Axis has looked at the whole import folder again.

## Tag what this folder brings in

When **Tag what this folder brings in** is off, which is the default, each
song is filed as you put it there, byte for byte. Its tags stay as they
are, even when **Write tags at import** is on.

When you turn it on, Axis writes the album's facts from MusicBrainz into
the tags of each file that it files from this folder, as it does for a
download: the titles, the artists, the numbers, the dates and MusicBrainz's
ids. Axis writes the tags into a new file that keeps every other byte of
yours, checks it, and files that file. It writes MP3 and FLAC files only;
an Ogg Vorbis, Opus or M4A song is filed as it is. A song whose tags fail
the check is filed as it is, and the album's page says why. See
[How Axis writes an album's tags](39-find-and-download-music.md#how-axis-writes-an-albums-tags).

The switch is the folder's own: **Write tags at import** doesn't turn it on
or off. A change applies to the albums that Axis files after it.

## Clean up after filing

**Clean up after filing** is off by default. With it off, Axis moves only
the songs that it files, and leaves the rest of the folder as it is: the
cover, the log, the cue sheet, and the folders, empty or not.

With it on, once an album is filed and no audio file is left in its folder,
Axis moves the small files that go with an album to the recycle folder of
the disk, `.axis-recycle` at its top, and removes the folders left empty.
The small files are images, `.nfo`, `.log`, `.cue`, `.m3u`, `.m3u8`,
`.sfv`, `.md5`, `.ffp`, `.accurip`, `.url`, `.nzb` and `.torrent` files,
`.txt` files of 64 KiB at most, `Thumbs.db`, `.DS_Store`, `desktop.ini` and
a Mac's `._` files, each 20 MiB at most. Any other file, such as a PDF
booklet, stays, and so does its folder. The cue sheet and the rip log go to
the recycle folder with the cover; Axis doesn't move them into the album's
folder. They stay in the recycle folder for the time set in
**Keep files replaced by an upgrade for**, two days by default. They aren't
listed on the **Duplicates** page under **Recycled duplicates**, so Axis
doesn't put them back for you: take a file back from the recycle folder
yourself before its time is over. When an audio file is left in the
folder, such as a song that the album has already, Axis cleans up nothing
of that folder, so that no song of yours goes, and the card says so. Axis
never removes the import folder itself.

## Two copies of an album

When the library holds two copies of one album, the **Duplicates** page
lists them, with **Delete this copy** and **Keep both**. Axis never chooses
between them. See
[Two copies of an album](05-imports-leftovers-and-cleanup-jobs.md#two-copies-of-an-album).

## Known limits

- Axis writes tags into the songs that it files from an import folder
  only when the folder's **Tag what this folder brings in** is on. It
  doesn't write tags into a song that it filed before.
- The settle time is two minutes, and you can't change it.
- A folder that Axis doesn't recognize has **Look again**, not a search
  for its album. Tag its files or rename its folder first.
- A song on its own isn't filed: Axis files albums from an import folder.
- Axis takes a file under its final name once it stops changing. A
  program on another machine that writes to the folder over a network file
  system, and pauses for more than two minutes, can leave a song cut short;
  the import's checks then refuse it.
- A card of a filed album stays on the page for a day after its folder is
  gone, and then goes.
- Axis reads at most 10,000 files and folders of an import folder in one
  look. It goes on where it stopped at the next look, so a big import
  folder takes several minutes to be looked at whole. One folder that alone
  holds more than 10,000 files and folders waits, with a card that says
  so.
- The page shows the first 200 names of each import folder, those that wait
  for you first, and says how many there are when there are more.
- A name that begins with a dot isn't listed, and a program that writes to
  such a name first can have an album taken in part. See
  [Put albums into the folder](#put-albums-into-the-folder).
- **Look again** doesn't help a folder that brings only songs that the
  album has; its card doesn't offer it.

## Troubleshooting

| What you see | What to do |
| --- | --- |
| Nothing is listed for a folder that you put there | Wait a minute for the next look. A name that begins with a dot isn't listed. Check that the folder is inside the import folder, not beside it. |
| A folder stays **Settling** | Something in it still changes, a file name ends in `.part` or a similar ending, or a program has a song open for writing. Its card says which file. |
| A folder waits with "more than 10,000 files and folders" | It holds more than an album. Put each album's folder at the top of the import folder. |
| The page says **Music has no import folder yet** | Add one, or change a Music folder's kind on its page. |
| An album waits with "Choose a Music folder for new albums" | Choose **Music folder for new albums**, then select **Save the choices**. |

## Verified

- The import folder is covered by `tests/test-music-import-folder.c` on
  2026-12-26, with silent FLAC files that `tests/tools/make-music-album.sh`
  makes with ffmpeg, read by the real ffprobe, against a stand-in of
  MusicBrainz: an album filed through its import, at the naming setting's
  names; an album complete already, not filed; two albums that fit alike,
  answered, then an album not in Axis added and filed; an album's folder
  with a song of the person's in it, asked about and filed beside it; the
  cleanup, and a folder with a song left that isn't cleaned up; no Music
  folder chosen; **Leave it there**; and each hostile case: no music, two
  albums' folders, a song on its own, folders too deep, an archive, a file
  still being written, a symbolic link and a name with a control
  character. Also: a song 6 seconds off its track, recognized for sure and
  held by the import with its question until **File these songs**; an
  answer given after the files changed, asked again; a change seen while the
  question waits, and an import dismissed elsewhere; songs that came while
  the album was filed, taken again; a folder that brings no song the album
  lacks; an answer forgotten when the folder changes or on **Look again**;
  a folder of more than the look's bound, and the names after it, also
  when the folder holds only names that Axis passes by; a folder held
  while another import of its album is open, with the wait on its card;
  an import dismissed by Axis, in the import folder's words; and a Mac's
  `.DS_Store` and `._` files cleaned up.
- The **Import folder** page, its notices, and two copies of an album on
  **Duplicates** are covered by `tests/test-web-music.c` on 2026-12-26.
- **Tag what this folder brings in** is covered on 2026-12-27: off by
  default, with each song filed byte for byte even with **Write tags at
  import** on (`/music/import-folder/tags-untouched`); on, with each FLAC
  song written with the album's tags and its audio kept, even with **Write
  tags at import** off (`/music/import-folder/tags-written`); and the
  switch on the page, stored and cleared (`/web/music/import-folder`).
- Not verified on a running installation.
