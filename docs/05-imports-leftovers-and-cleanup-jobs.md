# Imports, leftovers and your own cleanup jobs

This page shows you what an import does with a download's files, how to
clear what the import did not take, and how to run a cleanup job of your
own beside Axis. Allow about 15 minutes to read it and check your settings.

The short version: an import **moves** the files it takes out of the
download folder and into your library. So anything still in a download
folder afterwards was not imported.

A book's import runs through the same settings and the same page, with its
own checks and names: see [Find and download a
book](29-find-and-download-a-book.md#how-axis-checks-and-files-a-book). The
sections below on assigning files by hand, series, discs, duplicates and
replacing a file are about movies and episodes. A blocked book import
offers **Import anyway**, **Retry this import** and **Dismiss this import**,
and the **Duplicates** page lists books in a section of their own (see
[Clean up duplicates](#clean-up-duplicates)). An album's import runs
through the same settings and the same page too, with its own checks and
names: see [How Axis files an album](39-find-and-download-music.md#how-axis-files-an-album).
A held album download is answered on the album's page, and the
**Duplicates** page lists two copies of an album in a section of its own
(see [Two copies of an album](#two-copies-of-an-album)).

## Before you begin

You need a movie or an episode that Axis grabbed, so that a download
exists ([Find and download a movie](04-find-and-download-a-movie.md)), and
**Read-only storage** switched off in **Settings**.

## How an import moves files

Open **System**, then **General**, then **Settings**, and find the
**Imports** card. Four settings decide what an import does:

| Setting | Values | What it does |
| --- | --- | --- |
| **Files taken from a download** | **Move into the library** (default), **Always hardlink** | **Move into the library** renames or copies the files into the library. **Always hardlink** keeps the files where they are and links them. |
| **After a torrent is imported** | **Remove it from the download client** (default), **Leave it seeding** | **Remove it from the download client** stops the torrent as soon as every wanted file is in the library. **Leave it seeding** keeps it seeding, which a private tracker that needs a ratio requires. A seeding torrent is hardlinked into the library, which takes no extra space. |
| **Download and library on different disks** | **Copy and verify** (default), **Never copy: block the import** | With **Copy and verify**, a file on another disk is copied. The Download clients and Storage pages say so once for each download client that has library folders on other disks: for a Usenet client, or a torrent client that is removed after import, the copy costs only time and needs no action; for a torrent left seeding, it costs as much space again while the torrent seeds. With **Never copy: block the import**, such an import is blocked and never copied. |
| **Keep files replaced by an upgrade for** | a duration, `2d` by default | When an upgrade replaces a file, the old one waits in `.axis-recycle` at the top of its disk for this long. `0` removes it as soon as the upgrade is recorded. A file removed on the **Duplicates** page, or deleted with a movie, a series or a season, waits there the same way. It also sets how long the files that a Books import folder moves out wait there: second copies, covers and other small files left with a filed book, and files deleted on the **Import folder** page. The same holds for the files that a Music import folder cleans up after an album, for the songs of a copy of an album deleted on the **Duplicates** page, and for an album's files that you replace with a download's: see [Replace an album's files with a download's](39-find-and-download-music.md#replace-an-albums-files-with-a-downloads), which `0` refuses. The originals of songs whose tags Axis fixed wait at least a day, and some wait for your answer: see [How long Axis keeps the originals](39-find-and-download-music.md#how-long-axis-keeps-the-originals). |

With the defaults, each import goes like this:

1. A Usenet download is moved at once. Axis never moves a file over another
   name.
2. For a torrent, Axis first asks the client to let go of the torrent,
   without its files. Axis moves nothing until the client says it has. If
   the client cannot be reached or does not say so, Axis tries a few more
   times, and then asks you on the import's page. You can **Import anyway**.
   If you moved the torrent to another category or label at the client, for
   example to keep it seeding, the torrent is yours: Axis leaves it there,
   hardlinks its files into the library (or copies them from another disk),
   and never removes or deletes anything of it. The import's page says so,
   and the **Leftovers in the download folders** page never offers its
   folder.
3. When the download and the library are on the same disk, each file is
   renamed, in an instant. From another disk, Axis copies the file, reads it
   back and checksums it, and deletes the download's file once the import is
   recorded. Axis deletes it only if nothing changed it since Axis started
   to read it: if a client or another program writes to it, even while Axis
   is still checking the copy, Axis keeps it and the import's page says
   that it is not the file copied. The import's **How it got there** column
   says
   **Moved**, **Moved (copied, verified)**, **Hardlinked** or **Copied,
   verified**.
4. Axis deletes what the import did not take (an `.nfo`, a sample, `par2`
   files) together with the download's folder. It does this only inside the
   client's folder for Axis's category or label, and only by strict rules.
   The import's page says what it did in **Folder at the download client** (for a torrent, **Files left at the download client**).
   An album's cover, cue sheet and rip log go the same way, but an album's
   folder has stricter rules:
   [What is left of an album's download](#what-is-left-of-an-albums-download).

### What is left of an album's download

Axis deletes an album's download folder only when it can account for every
file in it. One file that it can't account for keeps the whole folder. This is
true for a Usenet download, for a torrent whose files Axis moved, and for a
torrent that was hardlinked or copied and that its client no longer had when
Axis asked it to remove the torrent.

Axis accounts for these files:

- The songs that the import filed, while the library still has each of them
  where the import put it, with the size that it had then.
- Small files of these kinds, each 20 MiB at most:
  - Pictures: `.jpg`, `.jpeg`, `.png`, `.gif`, `.webp`, `.bmp`, `.tif` and
    `.tiff`
  - Notes, logs, lists and checksums: `.nfo`, `.txt`, `.log`, `.cue`, `.m3u`,
    `.m3u8`, `.sfv`, `.md5`, `.accurip`, `.ffp`, `.lrc` and `.url`
  - Usenet's own files: `.par2` and `.nzb`
- What a desktop leaves: a Mac's `._` files, `.DS_Store` and `desktop.ini`, each
  64 KiB at most, and `Thumbs.db`, 1 MiB at most.

These small files are deleted with the folder. They don't go to the recycle
folder.

Axis leaves the folder where it is when one of these is true:

- It holds anything else, of any size: a song that the import did not file, a
  PDF, a video, an archive, a file with no extension or with one that isn't in
  the list, or a link. A download that fills in only the missing songs of an
  album keeps its folder for this reason: the songs that the album already had
  are still in it.
- It holds a file of the kinds in the list that is larger than the list allows.
- A song that the import filed is no longer in the library where the import
  put it, was written again there since, as **Fix tags** does, or has another
  size now.
- Axis copied a song, or wrote it with its tags, and the disk reported an error
  when Axis saved the library's folder. The copy may then not be safe on the
  disk, so the song doesn't count as filed.
- Its name isn't the download's name. A number that SABnzbd adds at the end,
  and differences in punctuation or capital letters, don't matter. If a sorting
  rule in SABnzbd names the folders, every album's folder stays. So does a
  folder whose name the client cut short, or whose accented letters it
  changed. For a torrent in qBittorrent, the folder must have the name that the
  indexer gave the release. For a torrent in Deluge, the torrent's own name is
  enough.
- Another download that Axis knows has, or may still have, its files in the
  folder.
- Axis imported only the one file that the client reported, and not the folder
  around it.
- It holds more than 100 folders.

When a file or a folder in it can't be read, or the library can't be looked
at, the folder waits, and Axis tries again every hour. If something
arrives in the folder while Axis deletes it, what arrived stays, and so does
the folder. If you move the folder, or a folder in it, somewhere else while
Axis deletes it, Axis stops, and what is still in the folder that you moved
stays.

The import's page says in **Folder at the download client** (for a torrent,
**Files left at the download client**) why a folder stays or waits, and names
the first file that keeps it. To delete a folder that stayed, see
[Clear the leftovers](#clear-the-leftovers).

These rules are not about two kinds of download, which go whole, with any song
in them that the import did not file:

- A download from Soulseek. Axis deletes its folder once the import is done.
- A torrent whose files were hardlinked or copied, with **After a torrent is
  imported** set to **Remove it from the download client**. The client deletes
  the torrent's files when Axis removes it. With **Leave it seeding**, nothing
  is deleted.

For a movie, an episode or a book that was hardlinked or copied, a file that
the import did not take doesn't keep the folder.

### One disk for downloads and library

For the best result, keep downloads and library on one disk, mounted once
([the one layout rule](../deploy/README.md#the-one-layout-rule)). Then
every import is a rename.

Open **Activity**, then **Imports**, to see all of this. The page has three
cards: **Blocked imports**, **Waiting imports** and **Recent imports**. **File naming** (an
administrator's link on that page) shows what names Axis gives the files.

![The Imports page with two blocked imports and their reasons, one waiting import, and three recent imports that were moved](images/05-imports.png)

## Fake releases

A fake release is a download that carries a program, and often a video that
tells you to install a "codec" first. Axis recognizes such a download by
itself, for movies, series and books, and you don't need to do anything about
it.

A program alone doesn't make a download a fake. Many genuine releases carry a
small harmless program beside the real files. The best known is the dummy
`RARBG_DO_NOT_MIRROR.exe`, a few hundred kilobytes, that RARBG put in its
torrents, and that is still widely seeded. A download is a fake release only
when it holds a program, a script or a shortcut, **and** at least one of
these is true:

1. No file in the download would be imported for the title that Axis grabbed
   it for. For example, a 1.1 GiB `Show.S04E10.1080p.WEB.h264-GRP.exe` beside
   a five-minute `readme/readme.mkv`, which the import refuses.
2. The program is large: more than 16 MiB. No marker or dummy file is that
   big, and the fakes carry a full-size payload.
3. The program's name carries the release's name, or the name of the title as
   the import reads it. For example `Show.S04E10.exe` for a release of that
   episode, or `Some Movie 2020.exe` for that movie. Axis compares names the
   way the import compares the names of video files.

When none of these is true, Axis imports the media as usual and never imports
the program. The import's page says that it left the program alone, for
example "RARBG_DO_NOT_MIRROR.exe: a program, not imported", and Axis handles
the download as it handles any finished download. It doesn't block the
release, and it doesn't delete the download's files because of the program.
A name that merely ends in a web address, such as `www.example.com`, is
treated the same way: a small file with that name beside a good video is left
alone.

When a download is a fake, Axis does what **Block and search again** does, by
itself:

1. It imports nothing from the download, whatever else the download holds.
   The import ends as **Fake release**, and its page names the program. The
   import doesn't wait for you, and **Needs attention** doesn't list it.
2. It puts the release on the title's blocklist by its name and, for a
   torrent, by its hash. The blocklist names the program. A release blocked
   as a fake is refused from every indexer, because a fake is often posted
   under one name to many indexers.
3. It asks the download client to remove the download with its files. If the
   client doesn't answer, Axis asks again later, as for a failed download.
4. It searches for the next best release after the removal, as after a failed
   download. If you chose the release by hand from a manual search, no search
   follows: choose the next release by hand, as after a failed download that
   you chose by hand.

The title's history shows **Blocklisted** with the program's name. The
download's line under **Finished lately** on the **Downloads** page says
"Fake release" too. The import's page says which of the three rules held.
A release that you chose by hand and that was a fake appears under **Needs
attention** and says that it was a fake release, not a failed download.

The import's page says that the release is on the blocklist. While the
client hasn't removed the download yet, so its files are still on the disk,
the page offers one choice, **Delete its files**, with the sentence "This
release is already on the blocklist; this only deletes its files." The
confirmation opens with "This release is already on the blocklist; you are
only confirming that its files are deleted." Once the files are gone, the
page says so and offers nothing to delete.

Axis counts a file as a program by its last extension, without regard to
case. So `Show.S01E01.mkv.exe` is a program, and `Show.S01E01.exe.mkv` is
not. A file in a folder of the download counts. These are the extensions:

| Kind | Extensions |
| --- | --- |
| Windows programs | `.exe`, `.com`, `.scr`, `.pif`, `.cpl` |
| Installers | `.msi`, `.msp`, `.msix`, `.msixbundle`, `.appx`, `.appxbundle` |
| Scripts | `.bat`, `.cmd`, `.vbs`, `.vbe`, `.js`, `.jse`, `.wsf`, `.wsh`, `.hta`, `.ps1`, `.psm1` |
| Shortcuts and changes to the system | `.lnk`, `.scf`, `.reg` |
| Programs for other systems | `.jar`, `.apk`, `.dmg`, `.pkg`, `.appimage` |

What real releases carry is never on the list: an `.nfo`, a text file,
subtitles, an `.sfv`, pictures, a `.url` link to a site, the book formats
(EPUB, Kobo EPUB, MOBI, AZW, AZW3, PDF, CBZ, CBR) and disc images.

Axis doesn't look for programs in these places:

- An archive that nobody unpacked. Axis doesn't unpack archives. SABnzbd
  unpacks a Usenet download before it's complete, so Axis checks what
  SABnzbd unpacked.
- The folders that the import leaves out, such as `Sample`, `Proof` and
  `Screens`, and hidden files. A program there is never imported.
- A download that isn't complete. Axis doesn't read a torrent's list of files
  from its client.

A folder that you import by hand, or a download that no search of Axis's
grabbed, has no release that Axis can block. When a large program, or one
named like the release or the title, is in it, its import is blocked instead,
and names the program. Delete the download, or dismiss the import. A small
program of another name beside files that Axis imports is left alone there,
as in any other download.

## Watch a download's file before you decide

When an import is blocked, you can often settle it by watching the file. For
example, an import says "the file runs 12 min; S11E14 runs 44 min". The file
is probably a preview or a part of the episode. You need to be an
administrator.

1. Open **Activity**, then **Imports**, and open the import.
2. In **Files in the download**, select **Play** next to a video file. The
   same link is on the **Assign by hand** page.
3. The page shows the file, what Axis read from it (how long it runs, its
   picture size and its codec) and a player. For a series' file, it also shows
   the episodes Axis reads from the file's name and how long those episodes
   should run, beside the file's runtime.

Axis sends the file as it is, straight from where the download is, and
changes nothing. It does not convert the file, so whether it plays depends on
your browser. When most browsers cannot play it, the page says why and tells
you to open the file in a media player, such as VLC or mpv, from where it is on
the disk.

**Play** is there while the import's files are where Axis recorded them: when
the import is blocked, waiting, partly imported or dismissed, and when it is
imported but left files where they were. It is not there for a file that is
not a video, or for one part of a disc (a `.vob` file, or a file in a
`VIDEO_TS` or `BDMV` folder), which does not play alone.

The page does not play a file when:

- The file is gone. The page says the file is not where the import found it.
- The file changed since the import read it, for example because the
  download client is still writing it. The page says so. Retry the import to
  read the file again.
- A symbolic link is in the way. Axis never follows a link out of a
  download's folder.

Playing counts toward the same limit as every other player in Axis (8 at
once). A player that you pause keeps its place until you close it.

## Import a blocked import anyway

A check can stop an import that you know is right. For example, the runtime
check stops a movie whose file runs much shorter or longer than the movie's
runtime.

The runtime check reads **Runtime difference that blocks an import**
(Settings, Imports; 25 percent by default, and always at least 10 minutes):

- A movie's file is blocked when it runs further than that from the movie's
  runtime, shorter or longer.
- An episode's file is blocked when it runs that much shorter than the
  episode.
- An episode's file that runs longer is blocked only when it runs more than 3
  times as long as the episode. A special, a finale or an extended episode
  often runs long. A longer file is imported, and the import's page notes it
  beside the file: "Longer than expected: the file runs 1 h 32 min and S02E10
  runs 44 min."

**Import anyway** overrides the name check, the runtime check, the quality
check, the audio language check
([An import that waits for its audio](#an-import-that-waits-for-its-audio))
and a file that could not be read. It never overrides a disk that is
away or read-only, a copy that does not verify, or a path outside a known
disk. You need to be an administrator.

To import one blocked import:

1. Open **Activity**, then **Imports**, and open the import.
2. In **Ways to resolve this import**, tick **I checked: it is this movie**
   (for a series, **I checked: these are its episodes**).
3. Select **Import anyway**.

Axis records what you overrode, with your name, on the import's page and in
the title's history, and queues the import again.

### Import the blocked imports that you checked

When many imports are blocked by checks that you can override, such as 18
movies that the runtime check stopped, you can import the ones you choose
with one button:

1. Open **Activity**, then **Imports**. In **Blocked imports**, a paragraph
   says how many of the imports in the list can be imported anyway. Each of
   them has a box in the **Include** column, and the box is ticked.
2. Check the imports in the list. Open one to see its files and its
   reasons.
3. Untick the box of each import that you want to leave out. Leave it
   ticked to import it. A row without a box cannot be imported anyway. To
   tick or untick every box on the page at once, use the box in the
   **Include** heading or the links **Select all** and **Select none**
   above the list.
4. Tick **I checked: these are the right files**.
5. Select **Import the selected anyway**. If you ticked none, Axis says
   "Tick at least one import." and does nothing.

Axis does for each ticked import what **Import anyway** does on the
import's own page: it checks again that the import is still blocked and
that "Import anyway" can override every reason, records what you
overrode with your name, and queues the import again. The page comes back
to **Blocked imports** and says how many imports were queued, how many were
left as they are, and why.

The boxes are there only when at least one blocked import can be imported
anyway. Axis leaves these imports as they are:

- An import that "Import anyway" cannot override: a disk that is away or
  read-only, a copy that does not verify, a path outside a known disk,
  several files that could each be the movie, or an import that is partly
  imported. It has no box. Open it to resolve it on its own page.
- An import that you unticked, and an import that was blocked after you
  opened the page, which has no box on the page you used. The page counts
  both as "not ticked". Open the page again to include one that was blocked
  since.
- An import that is no longer blocked when you select the button, for
  example because someone retried it in the meantime.

The page lists at most 100 blocked imports, so you can tick at most 100.
When more are blocked, select the button again after the page shows the
rest.

## An import that waits for its audio

With **Hold an import whose audio is in none of these languages** on
([Choose your region and languages](01-install-and-look-read-only.md#choose-your-region-and-languages)),
Axis reads the language of each audio stream of a movie's or an episode's
file when it imports it, as ffprobe gives it. The file is imported when:

- one stream is in a language you want,
- one stream is in the title's original language, as TMDb gives it, or
- no stream says its language. A stream marked `und` (undetermined) does not
  count as another language.

A stream whose title calls it a commentary does not count. Otherwise the
import waits for you. Nothing is placed in the library, and nothing is
deleted or replaced. For a series, only that episode's file waits; the other
episodes of the download are imported. The import is **Blocked**, and its
page says why in one sentence, for example:

- "Its audio is German only; you want English."
- "Its audio is German and French; you want English, or the movie's original
  language, Japanese."
- "Its audio is German only; you want English, and Axis does not know the
  movie's original language."

**Needs attention** has one notice for each title that waits so, such as
"The import of Example Movie (2019) waits for you: its audio is German only;
you want English.", with a link to the import. More than five are one notice
with their number.

To decide:

1. Select the notice's link, or open **Activity**, then **Imports**, and
   open the import.
2. Choose one of the ways in **Ways to resolve this import**:

   - To keep the file as it is, tick **I checked: it is this movie** and
     select **Import anyway**. Axis imports the file and records the
     override with your name.
   - To get another release, select **Block this release and delete its
     files**. A page says what happens before anything changes: the release
     goes on the blocklist, the download client removes the download with
     its files, and Axis searches again. Select the button on that page to
     confirm.

A quality profile can switch the check off for its titles, or name its own
languages. See
[Hold a file whose audio is not in your language](04-find-and-download-a-movie.md#hold-a-file-whose-audio-is-not-in-your-language).

## Assign a download's files by hand

Sometimes Axis cannot tell what a finished download holds, or reads it
wrongly: no file's name gives an episode, a movie's file is named as another
movie, or the series changed its numbering after the release was grabbed.
The import is then blocked, and nothing is guessed. You can say what the
files are yourself. You need to be an administrator.

When a file's name begins with the group of the release that Axis grabbed
and a hyphen, such as `grp-example.movie.2010.mkv` in the release
`Example.Movie.2010.1080p.WEB.H264-GRP`, Axis reads the name without that
group and does not take the file for another title.

1. Open **Activity**, then **Imports**, and open the blocked import (or one
   that ended partly imported). A series' import that ended imported but
   left video files where they were offers it too (see below).
2. Select **Assign by hand**.
3. Say what each video file is:
   - For a movie, choose the one file that is the movie.
   - For a series, write the episodes each file holds, for example `S01E03`,
     or `S01E03 S01E04` for a file that holds two. Use the numbering the
     series follows now. Leave a file's field empty to leave that file
     alone. The field starts with what Axis reads from the file's name, if
     anything.
4. Select **Review the assignment**. The next page writes nothing. It shows
   what each chosen file becomes, the name it gets in the library, its
   runtime beside the expected one, and every file in the library that it
   would replace, with that file's quality.
5. Tick each file that you want replaced. A file in the library is never
   replaced without its own tick. If a file runs much longer or shorter than
   expected, tick that you assign it all the same.
6. Select **Assign and import**.

Axis then imports the files you chose as what you said. It does not judge
their names, whether the episodes are wanted, or the quality profile. It
still checks that each file is a video it can read, and every rule about
disks and copying applies as for any import.

What to expect afterwards:

- A file you did not choose is left alone. It stays in the download: after
  an import that you assigned by hand, Axis does not delete the download's
  folder or anything left in it. Delete what is left yourself under
  **Leftovers in the download folders** when you no longer need it.
- A replaced file goes to the recycle folder, as with any upgrade. Axis
  deletes nothing at once.
- The file is marked as assigned by you and is **kept by hand**: Axis does
  not upgrade it by itself until you let it go on the title's page.
- If the library, the series or the import changed after the review was
  shown, nothing is applied and the review is shown again as it stands now.
- Only video files can be assigned. An archive, a sample that is not a
  video, or a password-protected file is never imported this way.
- An episode or a movie that another download is on its way for cannot be
  assigned until that download is done or removed.

To assign a download that has no open import, open **Import a movie by
hand** (or **Import a series by hand**), choose the download and the movie
(or the series), tick **Assign by hand**, and select **Import the file for
this movie** (or **Import the files for this series**). Axis reads the
files, imports nothing, and waits for you on the import's page.

### Assign the files that a series' import left

A series' import places each file whose name says which wanted episode it
holds, and leaves every other video file where it is, with its reason. The
import still ends as imported. While the files that it left are where they
were, its page offers **Assign by hand** for them. That is the case for:

- A folder that you imported by hand from a downloads folder. Its files are
  hardlinked or copied, so they stay where they are.
- A torrent left seeding, or left at its client for another reason.
- A download whose leftover folder a rule left where it is.

After a Usenet download or a torrent that Axis removes from its client is
imported, its client deletes what is left, so nothing is left to assign, and
the import's page offers nothing.

Assign the files as described above. The import opens again, places the
files that you assigned, and ends as imported again. What it placed before
stays. The files that you did not assign stay where they are, and Axis no
longer removes the download from its client or deletes its folder.

## Import a download that is a DVD disc folder

Some downloads are a copy of a DVD: a `VIDEO_TS` folder with files such
as `VIDEO_TS.IFO`, `VTS_01_0.IFO` and `VTS_01_1.VOB` to `VTS_01_3.VOB`.
No single VOB file is the movie. Axis reads the disc's information files,
finds the title that is the movie, and makes one Matroska file of it. It
copies the picture, the sound and the subtitles without converting them,
and keeps the disc's chapters and languages. Axis then imports that file.
Axis never changes the disc folder.

On the import's page, the **Files in the download** table shows the disc
as one line, for example "DVD disc folder: 1 title set, main title 1 h 05
min in 4 parts, English AC-3 5.1". The disc's own files are folded into
that line. The card **The disc in this download** lists the disc's titles.

### When Axis finds the title by itself

When exactly one title runs as long as the movie, Axis takes that title.
Axis makes the file on a worker that has the download's disk mounted, as
it does for conversions. The worker must be connected and not paused, and
of this release or later (an older worker does not make files from
discs). When the file is ready, this server checks it: that it is the
file the worker measured, and its length, streams, chapters and size.
When the checks pass, the import goes on by itself.

If no such worker has the download's disk mounted, Axis makes the file on
this server by itself, with nothing for you to select. The import's page
says that the title is being assembled on this server. Axis reads and
writes about a gigabyte a minute, then decodes the whole title to check
it. The same happens when no worker starts on the title within half an
hour and no such worker is connected any more.

If **Where converted files are checked** (Settings, Conversions) is **Only
on a worker**, this server does no heavy work. Then the import is blocked
and says which disk it is. Mount that disk on a worker, then select
**Retry this import**. For how a worker mounts a disk, see
[Run conversions on a worker](11-run-conversions-on-a-worker.md).

### Choose the title yourself

When two titles could each be the movie (two cuts of it, for example), or
when none runs as long as the movie, the import is blocked. To choose a
title:

1. Open the import's page.
1. Under **The disc in this download**, in **The title that is the film**,
   select the title. Each title shows its length, its parts, its chapters,
   and its audio and subtitle languages.
1. Select **Assemble this title and import it**.

### A series on a DVD

A series' DVD holds several episodes as titles. Axis does not guess which
title is which episode. To import the episodes:

1. On the import's page, under **The disc in this download**, tick the
   titles to assemble.
1. Select **Assemble these titles**. Axis makes one file for each title,
   one after the other.
1. When the files are ready, the import is blocked again. Select **Assign
   by hand** and say which episode each file is. For the steps, see
   [Assign a download's files by hand](#assign-a-downloads-files-by-hand).

### The checks

Before Axis uses a file it made from a disc, the file must pass six
checks. For a file a worker made, this server first makes sure the file
in the work area is the one the worker measured (by its digests, as for
a converted file), then reads it itself. The whole decode (check 3) runs
on this server when **Where converted files are checked** is **On this
server**, and is the worker's otherwise. The card shows each check with
its number:

1. The file was made to its end.
1. It runs as long as the title, within 2 seconds or 0.2 percent.
1. It decodes from start to end without an error. Where Axis joins two
   cells (pieces) of the title, ffmpeg can say that a decoded frame has the
   same timestamp as the one before it, or a timestamp one step earlier
   (one unit of the stream's clock), such as where a chapter starts. Such
   lines are allowed only in a file Axis made from a title of two cells or
   more: up to 16 for each join and each stream (the picture and each sound
   track), and up to 64 in all, the two kinds counted together. The check
   says how many there were and how many were allowed. A frame whose
   timestamp goes back by two steps or more, or any other error, fails the
   check.
1. It holds the title's picture, and its audio and subtitle streams with
   their languages.
1. It has the title's chapters.
1. Its size is plausible for the title.

If a check fails, Axis imports nothing and removes the file. The import
is blocked and says which check failed. To make the file again, select
**Retry this import**.

If check 3 fails where two pieces of the title are joined, a retry fails
the same way, because Axis makes the same file from the same disc. A
worker's decode is counted this way only when the worker and this server
are both of this release. Update this server first, then its workers.

A file that passed its checks is put in the download, beside the disc
folder, with a name such as `DVD title 01 from import 12 (assembled by
Axis, 34).mkv`. Axis never writes over a file there. If the file cannot be
put there, it waits in the disk's work area, and **Retry this import**
puts it there without making it again.

If you dismiss the import, assign it to another title, or delete its
download while a title is being made or checked, Axis stops that work and
removes the file it was making.

### When the download is the disc folder itself

Some downloads have the disc's files at their top, with no folder around
them: `VIDEO_TS.IFO` and the VOB files are in the download's own folder.
Axis never writes inside a disc folder, so it does not put the file in
the download. The file stays in the work area of the download's disk (the
`.axis-work` folder at the top of the disk), with a name such as
`disc-34-1.mkv`, and Axis imports it from there. You do not need to change
the download.

The import follows the same rules as for any other download. Axis writes
nothing while **Read-only storage** is on. On one disk, the file is moved
or hardlinked into the library, as **Files taken from a download** says.
Across disks, Axis makes a verified copy if there is room, or blocks the
import when **Download and library on different disks** says to block
instead of copying.

On the import's page, the card **The disc in this download** says that
the title's file is in the work area of the download's disk, and why. The
**Files in the download** table lists the file as
`.axis-work/disc-34-1.mkv`, a place on the disk, not in the download.
After the import, the page and the movie's history say where the file
came from, for example: "The file came from the work area of Disk one:
Axis assembled DVD title 1 there from the disc folder that is the
download itself, because it writes nothing inside a disc folder."

With a hardlink, the work area keeps a second name of the library's file,
which takes no more room. The tidy job of the conversions removes that
name after the time **Remove work-area leftovers after** sets (Settings,
Conversions; one day by default). The library's file stays.

Earlier releases of Axis blocked such an import and said "The download is
the disc folder itself". If the import's page says that, select **Retry
this import**. Axis takes the checked file from the work area and does not
make it again.

### What Axis does not do with discs

- Axis does not decrypt discs. An encrypted DVD (CSS) is refused.
- Axis does not make a file of a Blu-ray disc folder (`BDMV`) or of a
  disc image (`.iso`, `.img`). The import says so. Make the file with a
  tool of your own, put it in the download's folder, and select **Retry
  this import**.
- Axis does not make a file of a title with several angles, or of a title
  that branches. The title's line says why.
- Axis reads at most 16 disc folders in one download. A download with more
  is blocked with **Too many disc folders**. Split it, or move the discs
  that you do not want imported out of it, and retry.
- Axis does not read a disc folder in which one of the disc's files is a
  symbolic link. Put the file itself there and retry.
- The file is a DVD's MPEG-2 picture, and large. A conversion profile can
  make it smaller. Conversions do not deinterlace yet, so a file whose
  picture is interlaced, as many DVDs' are, is listed as not eligible
  (**Interlaced**).
- If check 3 counted frames with the same timestamp as the one before, or
  one step earlier, the file is not converted at all: a conversion's own
  decode check allows no such frame, so the encode would be wasted.
  Conversion runs leave the file out with **Repeated timestamps from a
  DVD**, and the import's page says so instead of suggesting a conversion.
  Axis keeps the count with the file in the library, also when the file is
  renamed or moved.

### The disc folder after the import

After the import, the download is removed with its disc folder, as any
imported download is, when the import took every title that was chosen
from that disc folder. This is also so when the download is the disc
folder itself. The import's page says what happened in **Folder at the
download client** (for a torrent, **Files left at the download client**).

A disc that the import took nothing from keeps the download's folder where
it is, because it can be another film, or the only copy of a title. The
import's page names the file that keeps the folder and says why, for
example "it holds Box/Disc 2/VTS_01_1.VOB (1 GiB), part of the DVD disc
folder Box/Disc 2, and the import took no title from that disc". These
keep the folder:

- A second DVD disc folder in the download, from which no title was taken.
- A DVD disc folder whose chosen title was not placed, or whose file the
  import did not take.
- A Blu-ray disc folder (`BDMV`) or a disc image (`.iso`, `.img`).

Delete such a folder yourself, or on the **Leftovers in the download
folders** page, when you no longer need it.

Earlier releases of Axis left the download's folder after the import of a
DVD whose title was moved into the library, and said that it holds a VOB
file, "a video the import looked at and did not take". Axis does not look
at such a folder again by itself. Delete it on the **Leftovers in the
download folders** page.

## Import a series by hand

For a series' download that Axis could not place, or a folder of episodes
that you put in a downloads folder yourself, import it by hand. You need to
be an administrator, and the TV module must be on.

1. Open **Activity**, then **Imports**, and select **Import a series by
   hand**. The page lists the completed downloads that wait, and what is at
   the top of each downloads folder.
2. Select the download or the folder. The next page lists what Axis reads
   from it: each file, its kind, its size, its runtime, and its picture.
   Nothing is imported yet.
3. Under **The series**, choose the series.
4. To say yourself what each file is, tick **Assign by hand**. Axis then
   reads the files, imports nothing, and waits for you on the import's page.
5. Select **Import the files for this series**.

Axis reads which episodes each video file holds from the file's own name,
for example `S01E03`, or `S01E03E04` for a file that holds two episodes. It
imports each file that holds a wanted episode of the series: one that you
monitor and that has no file. When **Better releases** lets the quality
profiles decide, an episode whose file is below the profile's cutoff is
wanted too. A file that holds two episodes is linked to both. Every other file
is left where it is, with its reason on the import's page. Assign those by
hand afterwards, as described in [Assign the files that a series' import
left](#assign-the-files-that-a-series-import-left).

A download's files are moved, or hardlinked, as for any import. The files of
a folder that you put in a downloads folder yourself are hardlinked or
copied, and stay where they are.

If the download is another title's, use **It is another movie** (or
**It is another series**) on the import's page first. The new import offers
**Assign by hand** in the same way.

## Delete a download you do not want

When an import is blocked, waiting or partly imported, the download might be
the wrong thing: a sample, a fake, or a release you do not want after all.
**Dismiss this import** closes the import and leaves the download on the disk
and at its client. Deleting closes the import and deletes the download in
both places. You need to be an administrator.

Deleting is two separate choices, because deleting files and blocking a
release are different things:

- **Block this release and delete its files** puts the release on the
  blocklist of the movie or series, asks the download client to remove the
  download with its files, and searches again for another release.
- **Delete its files only** deletes the files and does not block the
  release, so a later search can take it again.

Every import page that came from a search says which case it is, under the
state, in one sentence: "This release is on the blocklist of *title* since
*date*, by *person*." or "This release is not on the blocklist." When the
release is on the blocklist already, only **Delete its files** is offered,
with the sentence "This release is already on the blocklist; this only
deletes its files." A folder that a person chose for a manual import did not
come from a search, so the page says "No release to block: this import did
not come from a search", and offers no block.

1. Open **Activity**, then **Imports**, and open the import.
2. Read the sentence about the blocklist, then select one of the two
   choices. On a blocked or waiting import, they are under **Ways to resolve
   this import**. On a partly imported one, they are in the card **Delete the
   rest of this download**. The **Downloads** page has a link **Delete this
   download** on the row of a finished download whose import is blocked or
   partly imported. It opens the same page for **Delete its files only**.
3. Read the page **Delete this download?**. It writes nothing. The first line
   under the heading says what happens to the release, and is one of:
   - "This release will be put on the blocklist and its files deleted; Axis
     then searches again."
   - "Only the files are deleted; the release is not blocked."
   - "This release is already on the blocklist; you are only confirming that
     its files are deleted."

   A link on the page switches to the other choice. The page also shows:
   - **On the disk** and **At the download client**: the folder or file that
     goes.
   - **What**: a folder with the number of files in it, or one file. For a
     torrent that its client deletes, the page says that the client deletes
     the torrent's own files, and how many files the folder holds now. A
     file in that folder that is not the torrent's stays.
   - **Size**: the total size of those files.
   - **Who deletes it**: the torrent client, or Axis.
   - What stays: the files that this import already placed in the library,
     each with its place.
4. Select the button, which carries the name of your choice: **Block this
   release and delete its files**, **Delete its files only** or **Delete its
   files**.

Axis reads the blocklist again when you confirm. If someone blocked the
release, or took it off the blocklist, after the page was made, Axis deletes
nothing. It shows the page again with "The blocklist changed since this page
was made" and what is so now. Read it, then choose again.

Deleting cannot be undone. The files do not go to a recycle folder.

What happens next:

- The import is closed, with your name. Its state reads
  **Download deleted**. The grab, when one is open, is closed, and the movie
  or the episodes that were not imported are wanted again. After **Delete
  its files only**, Axis starts no search now, and the next scheduled search
  takes the title up. After **Block this release and delete its files**, the
  release is on the blocklist under your name, and Axis starts a search for
  another release at once. It starts no search for a title that is not
  monitored, or for a release that you chose by hand from a manual search.
  The movie's or series' history says whether a search was started.
- For a torrent that its client still has, Axis asks the client to remove
  the torrent with its files. Axis deletes nothing itself. Axis asks only
  when the client says the torrent is still at the place where it
  completed, and that place passes the rules below.
- For a Usenet download, the client removes the job and keeps its folder.
  Axis deletes the folder.
- When the client no longer has the download, for example because the
  torrent client dropped the torrent and left its folder, Axis deletes what
  the client left.
- The import's page says what was deleted under **At the download client**
  and under **Folder at the download client** (for a torrent, **Files left
  at the download client**).

Who deletes what:

| Download | The client still has it | The client no longer has it |
| --- | --- | --- |
| Usenet (SABnzbd) | The client removes the job. Axis deletes the job's folder. | Axis deletes the job's folder. |
| Torrent (Deluge, qBittorrent) | The client removes the torrent and deletes its files. | Axis deletes the torrent's folder or file, but only when the client keeps Axis's label or category in a folder of its own. |

What Axis never deletes this way:

- Anything in a library folder, a library folder itself, or a folder that
  holds a library folder.
- The client's download folder itself. Only the download's own folder or
  file inside it goes. A download that is one file, with no folder, loses
  only that file.
- Anything that Axis reaches through a symbolic link, or on another
  filesystem. A symbolic link inside the download's folder is removed as a
  link, and the file it points to stays.
- A folder or file that is not the one the client reported when the
  download completed. Axis records what was at that place then, and compares
  it now.
- Anything on a disk that is offline or mounted read-only, or while
  **Read-only storage** is on.
- A place that another download, or another open import, is in or around.
- A torrent that you moved in its client after it completed, for example
  into a library folder. A torrent client deletes a torrent's files wherever
  they are, so Axis does not ask it. The page says "the torrent is no longer
  where Axis recorded it". Remove the torrent in the client, or select
  **Dismiss this import**.

When nothing is at the download's place and the client no longer lists the
download, nothing is left to delete. The page says so, and you can still
confirm to close the import. Axis asks the client to delete nothing.

When one of these rules applies, the page says which, says where the files
are, and shows no button. Nothing changes. You can still dismiss the import
and delete the files yourself.

A file that the import already placed in the library by a hard link is not
affected. The download's name for the file goes. The library's name and the
content stay. The page says how many files that applies to.

If the client does not answer or the disk cannot be written in the moment
after you confirm, the import is closed and its page says what is still to
be done. The hourly job **Removing old replaced files and download leftovers
after imports** finishes it under the same rules. The job looks at the
download again first. If you moved the torrent in the meantime, the job
deletes nothing and the import's page says why.

![The Delete this download? page for a made-up Usenet download: its place on the disk and at the client, a folder with one file of 5.4 GiB, and who deletes it](images/05-delete-download.png)

## Clean up duplicates

Axis keeps one copy of each movie and each episode. A grab by force, an
assignment by hand, or a link made by hand can leave a second file linked
to the same movie or episode. The **Duplicates** page lists those, says
which file Axis would keep, and lets an administrator remove the others.

Books differ: the page's **Books** section lists the files of one book by
their ISBNs, or by their titles and first authors, in a Books folder that
Axis keeps, a Calibre library that it reads, and an import folder. Two
different subtitles are two books. Axis recommends nothing for a book,
needs no analysis of its files, and offers **Delete this file** for a file
of a Books folder that it keeps only while another file of the book stays
there, never for a file in a Calibre library. See
[Recognize the books you already have](34-recognize-the-books-you-already-have.md#see-two-files-of-one-book-on-duplicates).

Music differs too: see [Two copies of an album](#two-copies-of-an-album).

A file that holds two episodes is not a duplicate by itself. It is listed
only when one of its episodes has another file too.

1. Open **Media**, then **Duplicates**. Each card is one movie or one
   episode. The table shows each **File** with how it was linked and the
   disk it is on, its **Quality**, its **Size**, its **Running time**, and
   the **Recommendation**.
2. Read the line under the card's title. "Axis would keep ..." names the
   file to keep and the reason. Any other line means that nothing is
   recommended, and you decide. The line says why.
3. Select **Review the clean-up**. The review lists the files in a table,
   with a tick box under **Remove** for each file that can be removed. A
   file that cannot be removed shows **Stays** there, and its row says why.
   A file that Axis recommends removing is ticked for you. Change the ticks
   if you want another outcome.
4. Select **Move the ticked files to the recycle folder**.

Two files that are linked to one movie are not always copies of it. They
can be the two parts of one movie, or one of them can be cut short. Axis
recommends a file to keep, and ticks the others, only when all of the
following are true:

- The analysis has read every file of the group as the file is now. A file
  that was never analysed, that changed after it was analysed, that the
  analysis could not read, or that is empty, stops the recommendation. The
  page says "Axis could not read one of these files" and names the file.
- The running times are within 5% of each other. Otherwise the page says
  "These files run for different lengths, so they may not be copies of the
  same thing".
- No file name states a part of a set that another file name does not
  state, for example `CD1` and `CD2`, or `Part 1`.

When those are true, Axis chooses the file to keep the way it decides an
upgrade, in this order:

1. The quality that is earlier in the title's quality profile, when the
   profile lists both qualities.
2. Otherwise, the higher quality on the standard quality ladder. A quality
   that the profile does not list is not worse for that reason.
3. For the same quality, the later revision (a proper or a repack), then
   the higher score in the quality profile.
4. For the same quality, revision, and score, the larger file.
5. For the same size too, the file that is kept by hand or was linked by
   hand.

If the title's quality profile cannot be used, Axis cannot compare two
files of the same quality by revision and score. If their sizes differ, it
says "Axis cannot tell which file is better".

What to expect:

- A ticked file moves into `.axis-recycle` at the top of its own disk and
  stays there for the time set in **Keep files replaced by an upgrade
  for** (two days by default). Until then, you can put it back (see
  [Put a removed duplicate back](#put-a-removed-duplicate-back)).
- If that setting is `0`, the recycle folder keeps nothing. The review
  says that the file is deleted for good, and the button reads **Delete
  the ticked files for good**. You cannot undo this.
- A file that you do not tick stays where it is, linked as it is.
- At least one file always stays. A request that ticks every file is
  refused, and nothing is removed.
- The file that stays must be a real, readable file. Axis looks at the
  disk when you confirm. If every file that would stay is missing from its
  disk, empty, never analysed, or unreadable, the request is refused and
  nothing is removed. Scan the library, wait for the analysis, then open
  the review again.
- The same holds for a file that holds two episodes. Axis removes it from
  one episode only if the other episode keeps a real, readable file too.
- One request removes at most 20 files. Tick fewer, then come back for the
  rest.
- A file that is kept by hand, or that a person linked by hand, is never
  ticked for you. The review says who linked it. Tick it yourself only if
  you mean to remove it.
- Some files are not offered at all, and the review says why: a file with
  another name on its disk (a hard link), a file in a downloads folder, a
  file on a disk that is offline or read-only, any file while **Read-only
  storage** is on, and a file that is the only file of another episode on
  a disk that Axis can read.
- Subtitle files beside a removed file stay where they are.
- The title's history records who removed which file, where the file is in
  the recycle folder, and when it is deleted from there.

To find a removed file again, open **Duplicates**, then **Recycled
duplicates**. The list shows each removed file, the movie or episode it
was a file of, who removed it and when, where it is now, and when it is
deleted. It also lists the files deleted from their own page (see
[Delete or replace one file](#delete-or-replace-one-file)), the files
deleted with a movie, a series or a season (see
[Remove a series, or delete the files of a season](07-add-a-series.md#remove-a-series-or-delete-the-files-of-a-season)),
and a book's files that you replaced with **Force import** (see
[Replace a book's file with a second copy](33-put-books-into-an-import-folder.md#replace-a-books-file-with-a-second-copy)).
A file deleted with a removed movie or series, and a book's file, comes back
as a file of no title. Axis then looks for the book of a book's file, as it
does for any book file that it finds in a Books folder.

### Two copies of an album

The page's **Music** section lists each album of which the library holds
more than one copy: the album's own copy, the folder that its songs are
linked in, and each folder that recognition found to be a second copy of
it (see [Recognize the music you already have](43-recognize-the-music-you-already-have.md)).
Each copy shows its **Folder** and Music folder, its **Format**, its
**Songs** and its **Size**. Axis never says which copy is better, chooses
none, and removes nothing by itself.

1. Open **Media**, then **Duplicates**, and find the album in the
   **Music** section.
2. Choose what to do:
   - **Delete this copy** opens a page that writes nothing. It names the
     folder, how many audio files go and which, that they move into the
     recycle folder of their disk for the time set in **Keep files
     replaced by an upgrade for** (two days by default), and that the other
     copy stays. It names the songs that only this copy holds, up to 20 and
     then how many more: the album no longer has them afterwards. For the
     album's own copy, it also names the files that Axis didn't match to a
     track of the album, which go too. For a second copy, it names the
     audio files that aren't tracks of the album, which stay; once Axis
     sees that the folder changed, **Music on disk** may ask you about
     them. It also says whether **Get this album** is switched off. Select
     **Delete this copy** there to go on, or **Keep this copy**.
   - **Keep both** takes the album off the list while its copies stay as
     they are. The album comes back to the list when a copy changes.
   - **Open the album** opens the album's page.

What to expect:

- Only the copy's audio files go: every audio file of the album's own
  copy, and of a second copy only the files that are tracks of the album.
  Its folder, and any other file in it, such as a cover or a log, stay.
- Before you delete the album's own copy, read the songs that the page
  says only this copy holds. When the other copy lacks songs, the album
  lacks them afterwards, and they go to the recycle folder with the other
  files, or are deleted for good when the recycle folder keeps nothing.
- When only this copy holds a song of the album, Axis switches **Get this
  album** off before it moves the first file, so that it doesn't download
  that song again. To have the song again, put its file back from
  **Recycled duplicates**, or switch **Get this album** on, on the album's
  page.
- Axis also switches **Get this album** off when it isn't sure that a copy
  that stays holds each song. That is so whenever you delete the album's
  own copy, because Axis has to recognize the other copy again, and that
  can end in a question to you. The page says so. Once Axis has recognized
  the other copy, switch **Get this album** on, on the album's page, if you
  want Axis to look for the songs that the album lacks.
- When you delete a second copy, and the album's own copy holds each of its
  songs, the switch stays as it is.
- If nothing was moved, Axis switches **Get this album** on again. It
  leaves it off when files of the album went to the recycle folder
  meanwhile, by another request. If Axis can't switch it on again, the page
  says so. If Axis stops before it moves a file, the switch stays off. The
  album's history says that this deletion switched it off, and what to do.
- Axis refuses while an import or a download of the album is open. It
  refuses, and shows the page again as it is now, when what the deletion
  would do changed since the page was shown: a file of any of the copies
  was moved, replaced or changed and then scanned, or there is a change in
  which files are tracks of the album, in the songs that only this copy
  holds, in the copies that stay, or in how long the recycle folder keeps a
  file. It never deletes an album's only copy.
- If you moved a file out of the copy's folder to keep it, Axis doesn't
  delete it. Until Axis has looked at the folder again, it refuses to
  delete the copy, and names the file.
- Before the first file moves, Axis looks at the disk. Each file that goes
  must be where Axis recorded it. Each song of a copy that stays must be
  there, readable, not empty, and unchanged since the last scan. If not,
  nothing is moved, and the page says which copy Axis couldn't confirm. For
  example, you renamed the folder of the copy that stays, or its disk isn't
  mounted. Check that the disk is mounted, scan the library, then open the
  page again.
- Axis works on one such request for an album at a time. If you select the
  button twice, the second request waits for the first, and then moves
  nothing.
- When Axis stops part-way, for example because another program replaced a
  file meanwhile, the page says **Partly deleted**: how many audio files
  went to the recycle folder, how many stay, and why Axis stopped. The
  album's history names the songs that the album lost, if any.
- When the database fails after files went, Axis records again what it
  did, and the deletion ends as usual if every file had gone. If Axis
  can't, the page says **Partly deleted** and what is left to do: the
  cleanup job finishes the record of the files within the hour.
- When you delete the album's own copy, Axis recognizes the other copy
  again on **Music on disk** before the other folders it has to look at,
  and links to the album the songs that copy holds. If you switch **Get
  this album** on before that, the album's search waits, so that Axis
  doesn't look for those songs, and the album's page says so, with a link to that folder on
  **Music on disk**. If Axis stops after the files went and before it
  records this, the next recognition finds the other copy all the same.
  When you said earlier which album that folder is, your answer stays: the
  songs are linked with no new question.
- When you remove the album from Axis, its second copy doesn't bring it
  back. The folder stays on **Music on disk** as it was.
- A deleted song can be put back from **Recycled duplicates** while it is
  in the recycle folder. It comes back as a file of no album, and Axis
  recognizes its folder again.
- If **Keep files replaced by an upgrade for** is `0`, the recycle folder
  keeps nothing, and the button reads **Delete this copy for good**.
- The album's history says who deleted which copy, or kept both.

### Put a removed duplicate back

Until a removed file is deleted from the recycle folder, an administrator
can put it back. This works the same way for a file that you deleted from
its own page, and for a song of an album that you removed with **Remove
and recycle its files** (see
[Change or remove an album](39-find-and-download-music.md#change-or-remove-an-album)):
such a song comes back as a file of no album.

1. Open **Duplicates**, then **Recycled duplicates**.
2. Select **Put it back** under the file. The link is there while the file
   is in the recycle folder, and not in the last two minutes before it is
   deleted.
3. Read the page. It writes nothing. It shows where the file is now, the
   place it goes back to, its size, and what it is linked to again, and how.
4. Select **Put it back**.

Axis moves the file back to the place that it had, on its own disk, by one
rename. Nothing is copied, and no file is replaced: if a file is at that
place again, or the folder is gone, the page says so and nothing moves. The
file is linked again to the movie, or to every episode that it held, as it
was linked when it was removed. A file from an ordinary import comes back as
an ordinary link, not kept by hand. A file that Axis brought over from
Radarr or Sonarr comes back brought over. A file that a person linked or
kept by hand comes back that way, with the name and the time that it had,
not yours. A file removed before Axis recorded this comes back as an
ordinary link, and the page says so. The movie or the episode then has two
files again, and the **Duplicates** page lists them. Its subtitles stayed where they were, so
they are beside it again. The title's history says who put the file back.

A file goes back unlinked, and the page says why, when the movie or the
series is no longer managed, when its episodes are gone from the series'
data, or when a version of Axis before this one removed it. Link it on the
title's **Files and links** page afterwards. A song of Music always goes back
as a file of no album: Axis then recognizes its folder again, as it
recognizes any folder of a Music folder, and links the songs it finds to
their album.

If Axis loses the database after it moves the file back, the page says that
the file is at its place again and that the record is not made yet. The
hourly job **Removing old replaced files and download leftovers after
imports** finishes the record. You do not need to do anything.

If Axis loses the database while it removes a file, the page says what
happened to each file. A file can be "moved, but not recorded": it is in
the recycle folder, and the library still lists it for a short time. The
hourly job **Removing old replaced files and download leftovers after
imports** finishes the record. You do not need to do anything.

A viewer can open the page and read the recommendations. Only an
administrator sees **Review the clean-up**.

Disk usage has a separate report, **Likely duplicate files**, for files
with the same content and for folders of the same title in more than one
place, whether or not Axis links them. The **Duplicates** page links to
it.

![The Duplicates page with one made-up movie that has two files: Axis would keep the 1080p file and remove the 720p one](images/05-duplicates.png)

## Delete or replace one file

Each file in the library has its own page. To open it, select the file's
name under **Library**, or open `/library/file/` followed by the file's
number. Use this page when one file is bad: for example, the analysis
could not read it, or it plays with errors. Only an administrator sees the
actions in this section.

### Delete a file

1. On the file's page, find the card **Delete or replace this file**.
2. Select **Delete this file**. To fetch another copy right after, select
   **Delete and search for a replacement** instead.
3. Read the review. It writes nothing. It shows the file's path, its
   library folder, its disk, its size, and the movie or the episodes that
   it is a file of. It says that the file moves to the recycle folder of
   its disk and how long it stays there.
4. Select the box that names the file.
5. Select **Delete this file**, or **Delete and search**.

What to expect:

- The file moves into `.axis-recycle` at the top of its own disk, the same
  way as a file removed on the **Duplicates** page. It stays there for the
  time set in **Keep files replaced by an upgrade for** (two days by
  default). Until then, you can put it back from **Duplicates**, then
  **Recycled duplicates** (see
  [Put a removed duplicate back](#put-a-removed-duplicate-back)).
- If that setting is `0`, the recycle folder keeps nothing. The review says
  that the file is deleted for good, and the button reads **Delete for
  good**. You cannot undo this.
- The file's record and its link to the movie or the episodes go with it.
  The movie or the episodes then show no file.
- Subtitle files beside the file stay where they are.
- The title's history records who deleted the file and where it is in the
  recycle folder.
- With **Delete and search**, Axis searches for the movie, or for each
  episode that the file held, as soon as the file is gone. This is the
  same search as **Search now** on the title's page. A file of no movie or
  episode has nothing to search for.
- A movie's next file goes into the folder that the deleted file was in,
  with the subtitles and pictures that stayed there, while that folder is
  still on the disk. See
  [Where the movie's file goes](04-find-and-download-a-movie.md#where-the-movies-file-goes).
- Axis never deletes a file by itself. A monitored movie or episode with
  no file is wanted again, so Axis searches for it at its next scheduled
  search, and **Delete and search** does it now. A title that is not
  monitored is not searched for.
- Axis does not delete a file that is indexed as a symbolic link, and the
  page offers no deletion for it.
- If the file was moved but Axis could not write its record, Axis does not
  start the search. The hourly clean-up job finishes the record, and the
  page says so.
- If the search cannot be asked for after the deletion, the page shows that
  as a problem, not as a success. For a series it says how many episodes
  were queued and how many were not.

Axis refuses the request, and changes nothing, in these cases. The page
says which one applies:

- **Read-only storage** is on, or the file's disk is offline or mounted
  read-only.
- A conversion of the file is queued or running, including its check and
  its placing.
- An import of the same title is open, or the import that placed the file
  is still open.
- A download of the same title is on the way.
- The file on the disk is not the one that the library records: its inode
  or its size changed, or it has a second name (a hard link).
- The recycle folder cannot be used, for example because a file named
  `.axis-recycle` is in its place.
- The file lies in a downloads folder. Use
  [Clear the leftovers](#clear-the-leftovers) or the download's page
  instead.
- The file is linked to more than one title.
- Something changed after you opened the review. Open it again.

**Delete and search for a replacement** is offered only when Axis can
search for the title now. When it cannot, the card says why in one
sentence. For example, the title's module is switched off under
**Modules**, the file is not linked to a movie or an episode, the movie is
not available yet by its settings, or a download of it is on the way.

### Replace a missing file

When two complete scans, at least an hour apart, do not find a file, the
library marks it missing. Axis removes the record of a missing file by
itself 30 days later. A missing file's page does not offer **Read this file
again**, because there is nothing on the disk to read. Instead, the card
**Replace this missing file** offers two actions:

- **Search for a replacement** searches for the movie, or for each episode
  that the file held, now. It is the same search as **Search now** on the
  title's page, and it is offered under the same conditions.
- **Remove this record now** opens a confirmation. When you confirm, Axis
  removes the record at once, the same way as the scans do after 30 days.
  The file's link and what the analysis read of it go with the record.
  Nothing on any disk is touched. If the file turns up again, the next scan
  adds it as a new file. Axis refuses while a scan of the disk is running.

You do not have to search by hand for a monitored title. A movie or an
episode whose only file is missing, or was not found by the last complete
scan, has no file in Axis's count. The movie or the episode is wanted
again, and the module's scheduled search, every 15 minutes, searches for
it when it is due. This happens before the record is removed.

A file that only the last complete scan missed is not marked missing yet.
Its page says that the next complete scan decides.

### Forget files you removed yourself

When you remove files from a disk yourself, the next complete scan only
suspects them, and the scan after it, an hour or more later, marks them
missing. You do not have to wait for that. An administrator can forget
them now:

1. Open **Library**, then **Files**, and select **All files**. Set **Scan
   state** to **Not found by the last scan (suspected)** and select
   **Filter**. A library folder's page links to the same list for that
   folder and the folders below it: **Files here and below that the last
   scan did not find**. Files that a second scan has marked missing stay
   listed for 30 days: to forget those, set **Scan state** to **Missing**.
   The same buttons are there.
2. Tick the files you removed, and select **I removed these: forget them
   now**. To tick or untick every file on the page at once, use the box in
   the **Name** heading or the links **Select all** and **Select none**
   above the list. To take every file of the list, select **I removed all
   N files of this list: forget them now** instead. That button takes at
   most 500 files. When the list holds more, it says **forget the first 500
   now**, and you select it again for the rest.

Axis first looks for each file on its disk:

- A file that is not there: Axis removes its record now. This is what the
  next complete scan and then **Remove this record now** would do. The
  file's links to a movie or an episode go with the record, and the movie
  or the episode is wanted again if it is monitored.
- A file that is there after all: Axis leaves it as it is. It does not mark
  it present: the next complete scan finds it and keeps its record.
- A file on a disk that is away, or that did not answer: Axis leaves it.
  Nothing is concluded from a disk that cannot be read.

Nothing on any disk is changed. Axis comes back to the list with a notice,
for example: "The record of 1 file was removed: it was not on its disk. Its
links to a movie or an episode went with it. 1 is on its disk after all: it
is left as it is, and the next scan finds it and keeps its record."

The second button takes the files that the list holds when you select it.
If a complete scan finished after the list was shown, Axis refuses and
removes nothing: load the list again and choose again. A user who is not an
administrator sees the list without the tick boxes and the buttons.

A movie's next file goes into the folder that its missing file was in, while
that folder is still on the disk and the record of the missing file is
kept. See
[Where the movie's file goes](04-find-and-download-a-movie.md#where-the-movies-file-goes).

## Clear the leftovers

A leftover is a file or folder in a client's folder for Axis that belongs to
no download and no import. Examples are a download Axis gave up on whose files
the client kept, a download that failed, and what a rule left of a
download's folder.

1. Open **Activity**, then **Download leftovers**, beside **Imports**. The
   page is called **Leftovers in the download folders**, and only
   administrators see it. When something is left, the **Downloads** page
   also says so, for example "1 file or folder in the download clients'
   folders for Axis belongs to no download and no import, so none of it was
   imported", and links to the same page.
2. For each client, the page shows a card named **Leftovers at** the client,
   with **Download folder for Axis** and the **Disk** it is on. The table has the columns **Name**, **Size**,
   **Changed** and **Can be deleted**. A folder shows a **Folder** badge.
3. For an entry that says **Yes**, select **Delete**. The page **Delete a
   leftover** shows the entry's **Name**, **What** it is (a file, or a
   folder with everything in it), its **Size** and the folder it is **In
   folder**.
4. Tick **Delete NAME for good**, and select **Delete this leftover**. Deleting cannot be
   undone. Only this entry goes. Axis follows no symbolic link, enters no
   other filesystem, and keeps a file that has another name in the library.

Axis deletes nothing unless you ask: one entry, or many after a review, as
described in [Delete many leftovers at once](#delete-many-leftovers-at-once).
Nothing is deleted by itself, on a schedule or by a setting.

An entry that does not say **Yes** gives its reason: it is in use at the
client, Axis cannot tell it apart from what the client has, or it is not
Axis's to delete.

Axis asks each client for everything it has, in every category or label,
not only Axis's. A download of another program, or a torrent you moved to a
category of your own, is not a leftover. Axis also asks every other
download client whose path mappings reach the folder, including one you
switched off in Axis, because its program may still be running. While such
a client cannot be reached, nothing in the folder can be deleted, so
remove a client from Axis when you no longer use it. When a client lists
an entry that Axis cannot read, nothing in the folder can be deleted
either, and the page names that entry and says why.

Give each client a folder of its own for Axis. If two clients keep Axis's
downloads in the same folder, or one inside the other, the page lists
nothing in it and names the other client. The page does the same when
another client whose mappings reach the folder keeps Axis's downloads in
no folder of their own, because they may be in this one. Each client's
page says the same under **Problem**: within a minute after you select
**Test**, and otherwise within the hour.

![The Leftovers in the download folders page: nothing left at qBittorrent, and a folder and a file at SABnzbd that belong to no download and no import](images/05-leftovers.png)

### Delete many leftovers at once

When a client's card has an entry that says **Yes**, the card has one or
two more buttons:

- **Delete the empty folders (N)** deletes the folders that hold nothing
  at all. A folder that holds only empty folders is not empty, so it is not
  counted. This button appears only when the card has at least one empty
  folder that can be deleted.
- **Delete every leftover that can be deleted (N, SIZE)** deletes every
  entry that says **Yes**: files, and folders with everything in them.

To delete many leftovers:

1. On the client's card, select one of the two buttons. A review page
   opens. It shows the client, its **Download folder for Axis**, the
   **Disk**, the number of entries, their **Size**, and the first 50
   entries by name. Opening the page deletes nothing.
2. Read the list. Tick **Delete these N empty folders for good** or
   **Delete these N leftovers for good**, then select **Delete these empty
   folders** or **Delete these leftovers**. Deleting cannot be undone.
3. The result page says how many entries were deleted, which were left and
   why, grouped by reason, and what is left in the client's folder.

Axis deletes only the entries that the review listed. An entry that appears
after the review is not deleted. When Axis comes to each entry, it asks the
client again and checks every rule again, as **Delete** on one entry does.
Axis leaves an entry when one of these is true:

- It became a download's or an import's after the review, or it is in use
  at the client.
- Axis cannot tell it apart from what the client has now.
- It changed after the review: another file or folder has its name, a file
  was written to, a file or folder was added to, removed from or written to
  anywhere inside a folder, or an empty folder holds something now. Axis
  checks the whole folder before it removes the first name in it, and leaves
  all of it when anything changed. It goes by the time of change, which
  setting a file's modification time back does not hide.
- It is not Axis's to delete any more.

Axis removes an empty folder alone and never anything in it. A folder that
gets a file before Axis comes to it stays, with the file.

Axis deletes nothing more from the point where something stops the whole
folder: the client cannot be asked what it has, the disk is away or cannot
be written, **Read-only storage** is on, or another client keeps Axis's
downloads in the same folder. If that is met at the first entry, nothing is
deleted. If it is met later, what Axis deleted before stays deleted and the
result page counts it, says why it stopped and how many it did not reach.

A review can be confirmed once, by the person who opened it, within 30
minutes. If Axis restarts in between, open the review again. Axis deletes
one client's leftovers at a time, and works for at most 30 seconds on one
confirmation. When the time is up, the result page says how many entries
Axis did not reach. Open the review again to go on with them. Axis writes
one line to its log for each confirmation, with the counts.

## Run a cleanup job of your own

A job of your own that deletes old things in the download folders, such as
a cron job that removes every folder in a client's completed folder older
than a day, is safe beside Axis. Axis expects it. Give Axis's category or
label a folder of its own at the client, so that its downloads are not
mixed with other programs' downloads.

Here is what happens in each case:

| Your job deletes | What Axis does |
| --- | --- |
| A download before its import | The import ends as **Files gone**, which is final. Axis gives up on that download for good, and looks for the movie or episode again. |
| A folder after its import | Axis records the download as gone. Nothing is lost: the library has its own copy. |
| The files of a seeding torrent | The library's hardlink is not affected. The import's page says the files are gone. |

## What can go wrong

| What you see | What to do |
| --- | --- |
| The import is **Waiting** with "Storage is read-only" | Switch **Read-only storage** off in **Settings**. |
| **I removed these: forget them now** says a file "is on its disk after all" | The file is still there. Remove it first, or leave it: the next complete scan finds it and keeps its record. |
| **I removed all N files of this list** answers "A scan has completed since this list was shown" | Load the list again and select the button again. |
| A download of VOB files is blocked, and says that no worker can read its disk | This happens only when **Where converted files are checked** is **Only on a worker**. Mount the download's disk on a worker and retry, or choose another value so that this server assembles the title. See [Import a download that is a DVD disc folder](#import-a-download-that-is-a-dvd-disc-folder). |
| A DVD's import says "failed check" with a number | The file Axis made from the disc did not pass that check, and nothing was imported. Select **Retry this import** to make it again. If it fails the same way, the disc copy is damaged or unusual: dismiss the import. |
| A DVD's import says the disc is encrypted (CSS) | Axis does not decrypt discs. Dismiss the import, or delete the download and search again. |
| A DVD's import says the quality is not one of the profile's | The file made from a DVD is DVD quality. Change the movie's quality profile to one that includes DVD, or select **Import anyway**. |
| **Retry job** on the **Jobs** page says "This job cannot be retried from the Jobs page. Retry the import on its page under Imports" | An import is tried again from its own page, which resets it and checks that no other import of its title is open. Open the import under **Imports** and select **Retry** there. Axis also takes up a waiting import by itself. |
| The import is **Blocked** | Open it. The **What resolves it** card lists what you can do. Reasons Axis never lets you override: a volume that is away or read-only, a copy that does not verify, a path outside a volume. |
| A torrent's import waits for its client | The client has not confirmed that it let go. Check that it answers, then **Import anyway** on the import's page if you know it is safe. |
| Ticking the box in a list's heading does not tick the boxes of the rows | The page could not load its script library, or Axis did not answer. Select **Select all** or **Select none** above the list: each loads the page again with every box ticked or none. On a phone the heading is not shown, and these links do the same. |
| **Blocked imports** has no boxes and no **Import the selected anyway** button | No blocked import in the list can be imported anyway, or you are not an administrator. Open each import to resolve it on its own page. |
| After **Import the selected anyway**, the page says that some imports were "left as they are" | "Import anyway" cannot override what blocks them, they were not ticked (you left them out, or they were blocked after you opened the page), or Axis refused them when it looked again. Each is still under **Blocked imports**. Open it to see what blocks it. |
| Every import is a copy and space doubles for a while | The download folder and the library are on different disks, or on one disk mounted twice. See the layout rule above. |
| **Files gone** on an import you did not expect | A cleanup job deleted the download first. Make its age longer than your slowest import. |
| An import is **Fake release** | The download held a program, a script or a shortcut that was large, or named like the release or the title, or the download held nothing to import. Axis blocked the release, asked the client to remove it with its files, and searches again by itself. You don't need to do anything. See [Fake releases](#fake-releases). |
| An import is blocked and says the download or folder "holds a program" | The program is large or is named like the release, and Axis didn't grab the download, so there is no release to block. Delete the download, or dismiss the import. See [Fake releases](#fake-releases). |
| An import says "a program, not imported" for a file such as `RARBG_DO_NOT_MIRROR.exe` | The program is small, its name has nothing of the release, and the download holds files that Axis imports. Axis left the program alone and imported the rest. You don't need to do anything. See [Fake releases](#fake-releases). |
| A leftover does not say **Yes** | Read its reason. Delete it by hand on the disk if you are sure. |
| After you confirm many leftovers, the page says "this review is not current" | The review was confirmed already, it is more than 30 minutes old, or Axis restarted since. Nothing was deleted. Select **Review it again**. |
| The result page says "Axis stopped after about 30 seconds" | The folder holds more than Axis deletes in one run. Select **Review it again** to go on with the rest. |
| A folder stays after **Delete the empty folders** | It holds something, even if only empty folders, or it got something after the review. Delete it with **Delete** on its row. |
| **Duplicates** says "Nothing was removed: the files, their links or their disks changed since this page was shown" | Something changed after you opened the review. The page shows the files as they are now. Look again, then confirm. |
| **Duplicates** says "An import of ... is open" or "A download for ... is on the way" | An import or a download of the same title can replace these files. Let it finish, or dismiss the import or remove the download, then open the review again. |
| **Duplicates** says a file "cannot be removed here" | The file is hard-linked, on a disk that cannot be written, or the only file of another episode. The message says which. Nothing was removed. |
| **Duplicates** says that no file that would stay "is one Axis can leave it with" | The file to keep is missing from its disk, empty, not analysed yet, or unreadable. The message names the file and the reason. Bring the disk back, scan the library, or wait for the analysis, then open the review again. |
| **Duplicates** says "Removing these files would leave ... without a file" | A ticked file also holds another episode, and that episode has no other real, readable file. Nothing was removed. Keep that file, or get another file for the other episode first. |
| **Duplicates** recommends nothing and says "These files run for different lengths" or "Axis could not read one of these files" | The files might not be copies of the same thing, or one might be damaged. Play the files to check them, then tick the one to remove yourself. |
| **Duplicates** says a file was "moved, but not recorded" | Axis lost the database after it moved the file. The file is in the recycle folder. The hourly job **Removing old replaced files and download leftovers after imports** finishes the record. |
| A file's page says "Nothing was deleted: the file, its link or its disk changed since this page was shown" | Something changed after you opened the review. The page shows the file as it is now. Look again, then confirm. |
| A file's page says "The file on its disk is not the one the library records" | Another file has the name now, or the file changed. Scan the library, then open the review again. |
| A file's page says "Nothing was deleted:" and a reason from the disk | Axis could not move the file into the recycle folder, for example because something else has the name `.axis-recycle` at the top of the disk. The file is where it was. |
| A file's page says "Delete and search for a replacement is not offered" | Axis cannot search for the title now. The sentence says why. You can still delete the file without a search. |
| **Put this file back?** says "A file is at its place again" | Another file has the name that the removed file had. Axis never replaces it. Move that file away first, or move the removed file back by hand under another name. |
| **Put this file back?** says that the folder "is not there any more" | The folder that the file was in is gone. Axis does not make it again. Make the folder, then open the page again. |
| **Put it back** is missing under a removed file | The file is deleted from the recycle folder in less than two minutes, it was deleted already, or you are not an administrator. |
| **Assign by hand** says "the files it left are not where they were" | The import's download was removed from its client with its files, or its folder was deleted after the import. Nothing is left to assign. Download the episodes again. |
| The Leftovers page says a client's folder for Axis "is not its own" | Two clients keep Axis's downloads in one folder. Give each client a folder of its own for Axis at the client. |
| The Leftovers page says a client's folder for Axis "may not be its own" | Another client whose path mappings reach the folder keeps Axis's downloads in no folder of their own. Give that client a folder of its own for Axis, or change its path mapping so that it does not reach this folder. |
| The Leftovers page says the client has something "Axis cannot read" | The client lists an entry that Axis cannot read, which the page names. Look at that download in the client. Nothing in the folder can be deleted until the entry can be read or is gone. |
| **Dismiss** says the import "cannot be dismissed now" | A run was interrupted after it moved a file into the library under a temporary name, and Axis cannot put the file back in the download now. Select **Retry this import**: Axis gives the file its name. Then dismiss the import if you still want to. If the message says to try again once it can be looked at, a disk is away, storage is read-only, or a folder cannot be opened. Fix that first, then dismiss again. |
| **Delete this download?** says "Axis does not delete this download" and shows no button | A rule refuses, and the sentence says which. The files are where the page says. Common causes: the client keeps Axis's category or label in no folder of its own, the download is in a library folder, you moved the torrent in its client, or the client's path mapping changed. Fix the cause, or select **Dismiss this import** and delete the files yourself. |
| **Delete this download?** says "It cannot be deleted now" | The client does not answer, the disk is offline or mounted read-only, or **Read-only storage** is on. Nothing was changed. Fix that, then open the page again. |
| After you confirm, the page **Delete this download?** is shown again and says that something "changed since this page was made" | The download, its place or the import changed after the page was made. Nothing was deleted. Read the page as it is now, then confirm again. |
| After you confirm, the page **Delete this download?** says "The blocklist changed since this page was made" | Someone put the release on the blocklist, or took it off, after the page was made. Nothing was deleted. Read the first line under the heading, then confirm your choice again. |
| An import's page says "This release is not on the blocklist" after you chose to delete its files | You chose **Delete its files only**, which does not block. To block it later, use **Block this release** on the **Downloads** page, or the movie's or series' page. |
| The import's page says the download "is not deleted yet" | The client did not answer, or the disk could not be written, in the moment after you confirmed. Axis looks again every hour. **At the download client** on the import's page says what is still to be done. |
| The import's page says the download's files "were left where they are" | A rule applied after you confirmed, for example because the client moved the torrent. The import is closed. **At the download client** and the line after it say which rule and where the files are. Delete them yourself, or on the **Leftovers in the download folders** page. |
| **Delete this download** says the download "cannot be deleted now" and names a temporary name | A run was interrupted after it moved a file into the library under a temporary name, and Axis cannot put the file back now. Select **Retry this import**, then delete the download if you still want to. |
| A dismissed import is **Blocked** again, saying "It was dismissed, but" | It was dismissed before Axis put such files back first, and its download's folder is gone. Select **Retry this import** to give the file its name. |
| **Retry this import** says "Nothing new was asked for: the import is waiting for its turn already" | The import is queued, and Axis looks at it as soon as its turn comes. The line under its state says how many jobs are ahead of it. Nothing more is needed. |
| A download waits with a path that "begins or ends with white space" | The client named the download's folder with a space at its start or end. Axis never trims a path, because the trimmed name can be another folder. Rename the folder at the client, or download the title again. |
| The client's line on **Downloads** says its list is not whole | The client holds more of Axis's downloads than Axis reads in one request (SABnzbd: 500), or lists an entry whose identifier Axis cannot read. Axis keeps the downloads it does not see as they were, and never takes them for gone. After an hour, the **Downloads** page says so too. |
| The client's line says Axis "cannot read its entries" for some downloads | The client lists those downloads without a name, a category or a label that Axis can read. Axis keeps those downloads as they were, and follows the others as before. Look at them in the client. |

## Verified

- The audio language check at import, its sentence, **Import anyway** for it
  and its notice for each title (the change `add-region-rule`) have run in
  tests only, on a real database and a real directory, with a script that
  stands in for ffprobe and says each stream's language and title. The
  page of such an import was looked at in a headless Chrome on the demo
  instance, with a made-up movie. No real file's audio was read for the
  check, and no real dubbed release was held.

- **Delete this copy** for an album has run in tests only, with made-up
  files on a scratch folder and a real database: `tests/test-web-music.c`
  and `tests/test-music-import-folder.c`, on 2026-12-28. The tests cover a
  file replaced meanwhile, a database that fails before or after files
  went, a renamed folder, a file moved out of the folder, a disk whose
  folder is empty as when it isn't mounted, a changed recycle time, two
  requests at once, and a download that starts at that moment. No real disk
  was unmounted for the check.

- **I removed these: forget them now** has run in tests only, with made-up
  files on a scratch folder and a real database. It has not been seen in a
  browser or run on a real library yet.

- The box in the heading of a list's tick boxes, and **Select all** and
  **Select none**, on **Blocked imports** and on the files that the last
  scan did not find, have run in tests, on a real database. On **Blocked
  imports** they have also run in a headless Chrome on the demo instance,
  with made-up imports. They have not run on a real server yet.

- **Play** on an import's file has run in tests only, with an HTTP client, on
  a real database and a real directory. No browser, VLC or mpv has played a
  file this way.

- Importing a DVD disc folder has run in tests only, on made-up discs
  whose VOB files ffmpeg made, on a real database, with a real worker
  process on the same machine. No real disc was used. ffmpeg's DVD reader
  (in the image) read the made-up discs' information files but none of
  their pictures, so the file was made from the title's cells. ffmpeg's
  DVD reader has made no file in a test: a stand-in that finds files as
  the reader does was used to test what Axis gives it. The lines that
  check 3 allows (a timestamp the same as the one before, or one step
  earlier) were seen in the decodes of real discs' files. That check 3
  passes them has run in tests only.

- Importing a download that is the disc folder itself, from the work area,
  has run in tests only, on made-up discs, on a real database and a real
  directory for the disk: with a hardlink and with a move on one disk, a
  run taken up again, a retry of an import that an earlier release
  blocked, and read-only storage. A copy across disks, and a series' DVD
  of this kind, have not run.

- Deleting the download's folder with its disc folder after the import has
  run in tests only, on made-up discs, on a real database and a real
  directory for the disk, with a stand-in for SABnzbd: a download that is
  the disc folder itself (moved, and hardlinked), and a disc folder inside
  a download (moved). So have the folders it leaves: a title not placed, a
  title chosen and not taken, a second disc folder, a Blu-ray folder and a
  disc image. It has not run on a real server.

- **Import a series by hand**, **Assign by hand** on an import that ended
  imported, renaming a file to match its link, and putting a removed
  duplicate back have run in tests only, on a real database and a real
  directory for the disk. They have not run on a real server or in a
  browser.

- On a real server, one Usenet download and one torrent were
  each moved into the library on the same disk. The torrent moved after
  its client confirmed it was gone. The **Leftovers in the download folders** page listed and deleted
  what was left.
- **Delete the empty folders** and **Delete every leftover that can be
  deleted** have run in tests only, with a test double for the client, on
  a real database and a real directory for the disk. They have not run on a
  real server or in a browser.
- The cross-disk copy path (**Moved (copied, verified)**) has not run on
  real hardware. The tests cover it.
- The behaviour of your own cleanup job (**Files gone**, the recorded
  gone folder) has been tested with test doubles. It has not been seen on
  a real server.
- Deluge's answer has been seen for real. qBittorrent's has not, so the
  torrent steps with qBittorrent are believed and not proven.
- **Block this release and delete its files** and **Delete its files only** have been tested with test doubles for the
  clients and a real directory for the disk. It has not run on a real
  server, with a real client or in a browser. A disk mounted read-only has
  no test of its own: the tests cover an offline disk and **Read-only
  storage**, which Axis refuses in the same place.
- The import page's line of its job, the answer to **Retry this import** while the
  import waits, and the return to the **Ways to resolve this import** card after an
  action have run in the tests only; they have not been seen in a browser.
- **Import the selected anyway** has run in tests only, on a real database with
  made-up imports of movies and of a series. It has not run on a real
  server or in a browser.
