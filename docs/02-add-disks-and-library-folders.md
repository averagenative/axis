# Add disks and library folders

This page shows you how to tell Axis which disks it may use and which
folders on them hold your movies and TV. Allow about 10 minutes, plus the
time the first scan takes.

Two words matter here:

- A **disk** is one disk or filesystem. Axis recognizes it by a small
  marker file, `.axis-volume`, at its top, and not by where it is mounted.
  Until Axis can write the marker, it uses the filesystem's identifier.
  A disk that is not mounted shows as offline, never as empty.
- A **library folder** is a folder on a disk that holds one kind of media,
  such as movies or TV. Axis scans each library folder, and imports
  downloads into the library folder a title is set to.

## Before you begin

You need:

- Axis running, and an administrator account
  ([Install Axis](01-install-and-look-read-only.md)).
- Each disk mounted into the Axis container, whole, at a path of its own
  such as `/media/disk1`. Read-only (`:ro`) is fine. Use the directory as
  Axis sees it inside the container, and not the path on the host.

## Add a disk

1. Open **Library**, then **Disks**. The page is headed
   **Disks and library folders**.
2. In the **Add a disk** card, enter the **Path** the disk is mounted
   at, such as `/media/disk1`. Enter a **Name** if you want one. The name is
   optional, and the directory's own name is used when it is empty.
3. Select **Look at this directory**. Axis looks at the directory and writes
   nothing yet.
4. Read the **What Axis found in this directory** card. It shows:

   | Fact | What it tells you |
   | --- | --- |
   | **Path** | The path Axis looked at. |
   | **Filesystem** | The filesystem type and its device. |
   | **Mount point** | **Yes** when the directory is the top of a mounted disk. |
   | **Mounted** | **Read-write** or **Read-only**. |
   | **Space** | Free and total space. |
   | **Marker** | **None**, or the identifier of a marker already there. |
   | **Contents** | **Empty** or **Has files or folders**. |

   ![The Add a disk page for /media/disk4: a mount point, mounted read-write, with no marker and nothing in it, and the button Write the marker and add the disk](images/02-add-disk.png)

5. If Axis shows a warning, read it. The most common one is that the
   directory is not a mount point. A disk mounted here later would then look
   like a missing disk. If the directory is meant to be a disk, tick **This
   directory is not a mount point; add it as a disk anyway.**
6. Check the **Name**. The button depends on the disk:

   - A disk mounted read-write with no marker: **Write the marker and add
     the disk**. Axis writes one small file, `.axis-volume`, and nothing
     else.
   - A disk mounted read-only with no marker: **Add the disk**. The page
     says the disk is mounted read-only, so Axis writes nothing now. Axis
     recognizes the disk by its filesystem's identifier, its type, and the
     directory, until it can write the marker. For a filesystem whose
     identifier is only its device number, such as XFS, Axis uses the
     filesystem's UUID instead, so a reboot that finds the disks in another
     order does not lose the disk. The size does not count: a disk that you
     grow, or a ZFS dataset whose size moves as its pool fills, is still
     recognized. The first time Axis finds the disk mounted read-write, it
     writes the marker, even while **Read-only storage** is on.
   - A disk that already carries an Axis marker: **Add the disk**. Axis
     writes nothing.

Axis shows "The disk has been added." The new disk appears in the list
with a state badge. A disk without a marker also shows "(no marker yet)"
beside its filesystem. Its page says "Its filesystem identifier: ... It has
no marker yet." in **Recognised by**, and **Marker written** says **Not
yet**.

| State | Meaning |
| --- | --- |
| **Online** | The disk is there and Axis recognizes it. |
| **Mounted read-only** | The disk is there, but mounted read-only. |
| **Offline** | The disk is not mounted, did not answer, or (for a disk without a marker) the filesystem or directory at the path is not the one recorded. Axis never deletes anything it knows about because a disk is offline. |
| **Not recognised** | The directory has files but no marker, or carries another disk's marker, or the marker is damaged. |

A disk without a marker can be scanned, browsed and identified. No
conversion worker is given work on it, because a worker recognizes a disk
only by its marker. The **Conversion workers** and **Conversions** pages
name such disks.

Open a disk to see its reason in words, to select **Check this disk now**,
or to change its path when you mount the disk somewhere else. Changing the
path writes nothing: Axis checks that the marker there is this disk's.

If you swap two disks between their mount points, each disk shows
**Not recognised** with the other's marker. Open either disk and give the
other disk's path as the new path. When the other disk is at this disk's
path, Axis changes both paths at once. If the other disk is somewhere else,
Axis refuses and names that disk: point it at its disk first.

## Restore a deleted marker

If someone deletes a disk's `.axis-volume` file, the disk shows
**Not recognised** and its page offers **Restore this disk's marker**. The
page compares the filesystem at the disk's path with the one Axis last saw
the disk on, and says which it is:

- The same filesystem: the page says so, and **Write the marker again**
  writes the disk's own marker.
- Another filesystem, or one that Axis cannot tell apart (a filesystem
  whose identifier is only its device number): the page says so plainly.
  Folders with the names of the disk's library folders can be on any disk,
  so they do not prove it. Tick the box only if you are sure this is the
  same disk.

Axis never writes the marker into a directory of another disk's
filesystem, whether or not that disk is online.

## Add library folders

1. On **Disks and library folders**, select **Library folders on these
   disks**.
2. In the **Add a library folder** card, choose the **Disk**. A disk that is
   not online is disabled in the list.
3. Enter the **Directory**. The simplest is the folder's name relative to
   the top of the disk, such as `Books`. A full path is the path as Axis
   sees it: inside a container, the container's path, as shown beside the
   disk's name in the **Disk** list, not the path on the host. A trailing
   slash or a doubled slash makes no difference. Empty means the whole disk.
   If a full path is not inside the chosen disk, Axis says so, names the
   disk's path, and suggests the relative form.
4. Choose **What it holds**: **Movies**, **TV**, **Music**,
   **Audiobooks**, **Books**, **Downloads**, **Other** or **YouTube**. Axis
   uses **Movies** and **TV** library folders for finding, downloading and
   identifying today, and **Books** folders for finding, downloading and
   recognizing books.
   A **Music** folder is where Axis files the albums it downloads, as
   Artist/Album/NN - Title, into an artist's folder that is there already
   when it has one; it never replaces a file in it
   ([Find and download music](39-find-and-download-music.md)). In a Music
   folder of the kind **A folder Axis keeps itself**, Axis also recognizes
   the albums that are there already, without changing a file
   ([Recognize the music you already have](43-recognize-the-music-you-already-have.md)). An **Audiobooks**
   folder is scanned, and nothing is found or downloaded for it. **YouTube** holds videos that you download from
   YouTube, apart from your movies and series; see [Download a video from
   YouTube](17-download-from-youtube.md).
5. For a **Books** folder, choose its **Kind of folder**, one of four:
   - **A folder Axis keeps itself**: Axis files its books here.
   - **An ingest folder that a library application watches**: Axis hands
     each book to that application. See
     [Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md).
   - **An import folder: Axis takes the books or the music put here and files them**:
     you copy ebook files into it, and Axis files each one in a folder
     that it keeps. See
     [Put books into an import folder](33-put-books-into-an-import-folder.md).
   - **A Calibre library that Axis only reads**: a library that Calibre or
     Calibre-Web-Automated keeps. Axis reads its book folders' `metadata.opf`
     files once a day to know which books you have, never opens its
     `metadata.db`, and never writes in it. It may be the top of its disk.
     On a disk that Axis can write to, Axis writes one small file, its
     marker `.axis-volume`, at the top of the disk: inside the library when
     the library is the whole disk.
     See [Recognize the books you already have](34-recognize-the-books-you-already-have.md).

   For a **Music** folder, choose one of two kinds: **A folder Axis keeps
   itself**, where Axis files its albums, or **An import folder: Axis takes
   the books or the music put here and files them**, which you copy album
   folders into, and that Axis files each album from. See
   [Put music into an import folder](44-put-music-into-an-import-folder.md).

   A folder that holds anything else is always one that Axis keeps, and
   Axis refuses an ingest folder, an import folder or a Calibre library for
   another kind of media. Movies and TV have no import folder and no
   Calibre library, and Music has no ingest folder and no Calibre library. A folder that holds `metadata.db` at its top can only
   be a Calibre library, for any kind of media, and a Calibre library stays
   one: to use its folder as another kind, remove the library folder
   (nothing on the disk is deleted) and add the folder again.
6. Enter a **Name** if you want one. Select **Add the library folder**.

Axis shows "The library folder has been added." and starts to scan it. When
the folder is the only library folder for **Books**, every book that has no
library folder takes it, and the confirmation says how many did. When another
library folder for **Books** exists, no book is given one, and the
confirmation says how many books still have none.
Library folders on one disk never contain one another.

Repeat for each folder. A typical setup has one **Movies** library folder and
one **TV** library folder on each disk that holds them, and one **Books**
library folder where you want the books, or an ingest folder, with an import
folder beside it if you have ebook files to bring in, and a Calibre library
if Calibre-Web-Automated keeps one.

## Act on a disk that is filling up

Open the disk from **Disks and library folders**. Under **State of this
disk**, a bar beside the free space shows how full the disk is. Three cards
below **Library folders on this disk** help you decide what to do.

### Save space on this disk

This card is for administrators, and appears when the **Conversions** module
is switched on. It names the disk's movie, TV and other library folders, and
shows:

- The conversion runs that are not over and already look at this disk, each
  with a link to its page.
- What converting would save on this disk, for each profile, from the latest
  **Space savings** figures, and when those figures were made. Axis does not
  make a new estimate here.

To plan a run for this disk:

1. Select **Plan a conversion run for this disk**. When a run already looks
   at the disk, the button is **Plan another conversion run for this disk**.
2. The plan opens with this disk's library folders ticked and **The library
   folders ticked below** chosen. Choose the profile and the order.
3. Select **Make the list**, and continue as in
   [Convert a whole library with a conversion run](10-convert-a-whole-library.md).

A run that looks at every movie or TV library folder counts as looking at
this disk only when the disk had such a folder when the run was planned, or,
for a standing run, when the run has reached the folder. A folder that you
add later is not covered until the standing run looks again.

Nothing is converted until you read the list and start the run. The card
offers no plan when the disk has no movie, TV or other library folder, is not
online, or is mounted read-only, and it says why. A run takes at most 64
library folders. When the disk has more, the card says so, and the plan opens
with none of them ticked.

If Axis cannot read one of the cards, for example because the database is
busy, that card says "This could not be read just now" and the other cards
and the rest of the page still show. Reload the page to try again. The
cause is in the server log.

### What will add to this disk

This card lists the monitored series and movies that can still get a file
on this disk. Axis puts a new episode or movie in the library folder that
its series or movie is set to, whatever disk its other files are on. A
series whose older seasons are on another disk is listed here when it is set
to a library folder on this disk, and its new episodes come here.

For each series, the table shows:

| Column | What it means |
| --- | --- |
| **Aired, no file** | Monitored episodes that have aired and have no file, not counting held ones (see below). Axis searches for these. |
| **Still to air** | Monitored episodes that have not aired yet, including those with no air date. |
| **Next air date** | The first air date still to come, **Not known** when no date is given yet, or **None**. |

The series with an aired episode missing come first, the most recently aired
first. The others follow by their next air date. The card lists 20 series
and counts the rest. Under the table, the card says how many monitored
movies set to this disk have no file yet, with a link to **Wanted**.

A series or movie that you brought over from Radarr or Sonarr and have not
started searching for is held, and so is an episode for which the other app
has a file that Axis does not see. Axis does not search for a held title
until you start searching, so the card does not count it. A line under the
list says how many series, episodes and movies are held and left out.

The card shows a count, not a size: Axis does not know how big a file is
until it downloads it. When the **Movies** or **TV** module is switched
off, its titles are not listed. When both are off, the card says that Axis
downloads no movie or episode to this disk. The card counts movies and
episodes only: it doesn't count the books that are waiting for a file. The **YouTube** module can
still save videos to a **YouTube** library folder on the disk.

### Largest files on this disk

This card lists the 25 largest files in the disk's library folders, without
the files of a **Downloads** library folder. Each row shows the size, the
movie or series the file belongs to with a link to its page, the file name,
and whether the file is pinned. A pinned file has more than one link on the
disk, or is in a download client's folder. Axis does not convert a pinned
file in place, and deleting one of its names frees no space.

The card is read-only. Axis cannot move files to another disk yet.

## What the screen shows

- On **Disks and library folders**, each disk has a **Checked** time and a
  **Space** figure. A disk that is online also has a bar of how full it is,
  the same bar as on the dashboard, in the warning color from 90% used. A
  disk that is offline shows "Last known: ..." with the figures from when
  it was last online, and no bar. The **Files** page (under **Library**)
  shows the same words and bar under each disk's name. On a phone, the
  **Space** figure of the disk list keeps its heading and its place in the row.
- On **Files** (under **Library**), a library folder shows
  "Scanning: ..." until its first scan completes. Select **Scan now** on a
  library folder to scan it again. Axis also rescans on a schedule.
- After the first complete scan of a **Movies** or **TV** library folder,
  Axis starts to identify what is on it within ten minutes
  ([Recognize what is already on your disks](06-identify-movies-and-series-on-disk.md)).

## What can go wrong

| What you see | What to do |
| --- | --- |
| "There is no directory at this path." | Use the path inside the container. Check the `volumes:` lines of `compose.yaml`. |
| "The directory is empty and is not a mount point: this is what a disk that is not mounted looks like. Mount the disk first." | The disk is not mounted on the host, or the mount did not reach the container. |
| "The filesystem is mounted read-only and has no marker yet." followed by a reason (a network, FUSE or layered filesystem, or one that reports only a device number) and "Mount it read-write once so that Axis can write its marker; it may be read-only after that." | Axis cannot recognize this disk without a marker. Remove `:ro` from the disk's line, restart the container, add the disk, and then put `:ro` back. |
| "The filesystem is mounted read-only, has no marker yet, and this directory is empty." | An empty directory looks like a disk that is not mounted, so Axis refuses it. Add it once it holds files, or mount it read-write once. |
| The disk is **Offline** and its page says the disk has no marker yet and the directory is not the filesystem or directory recorded | Another disk is mounted at the path, or the disk was reformatted. Mount the right disk. If the disk really changed, remove the disk and add it again. |
| "This directory is on the same filesystem as disk ..." | Two directories of one disk cannot be two disks. Add the disk's top directory once, and use library folders for the folders. |
| "This directory is on the filesystem of disk ..., which is not online now" | The directory is on the disk that disk was last found on. If that disk is mounted here now, change that disk's path instead of adding a new disk. If that disk is somewhere else, change its path to there first, or remove it if it is gone for good. Axis then no longer counts this filesystem as that disk's. |
| "This is already the path of disk ..." when you change a disk's path | Another disk is recorded at that path, and it is not there, so the two cannot swap. Point the other disk at its path first. |
| "This directory carries the marker of disk ... " | The disk is already added under another path. Change that disk's path instead of adding it again. |
| The state is **Not recognised** after a reboot | Another disk is mounted at the path, or the mount failed and the empty directory shows. Mount the right disk, and then select **Check this disk now**. |
| The **Disk** list on the library folder form has no usable disk | Add a disk first, or bring an offline disk back. |

To remove a disk, open it and select **Remove this disk**. Axis forgets the
disk and what it knows about its files. Nothing on the disk is changed.
If the disk had a marker, the marker stays, so adding the directory again
recognizes the disk.

## Verified

- Adding disks and library folders, and the scans that follow, have been
  used on a real server: the real imports and the real identification run
  listed on the other pages needed them.
- Adding a disk that is mounted read-only, and recognizing it by its
  filesystem until the marker is written, is built and tested on generated
  data. It has not been seen on a real server.
- The queue records no run on a real server for a disk that goes offline
  and comes back. The tests cover it.
- Repairing two swapped disks, restoring a marker, and recognizing XFS by
  its UUID after a reboot are tested on generated data and on small test
  filesystems. They have not been seen on a real server, and no ZFS dataset
  has been tried.
- The bar of how full a disk is, and the cards **Save space on this disk**,
  **What will add to this disk** and **Largest files on this disk**, are
  tested on generated data only. They have not been seen on a real server.
