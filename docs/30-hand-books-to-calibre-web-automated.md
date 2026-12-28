# Hand books to Calibre-Web-Automated

This page shows you how to have Axis hand each book it downloads to
Calibre-Web-Automated, instead of keeping the book in a folder of its own.
You share one folder between the two containers, give it an owner and a
mode that both programs can use, and tell Axis that the folder is an
ingest folder. It also shows you how to read what Axis says about a book
it handed over, and what to do when Calibre-Web-Automated doesn't take a
file. The example folder is `books-inbox` on the disk at `/srv/media`, and
the example book is "The Saltmere Ledger" by Ann Example. Allow about 15
minutes.

Calibre-Web-Automated watches one folder, its ingest folder, takes each
book that appears there into its own library, and removes the file from
the folder. When a book's download has arrived, Axis checks the book's file
as it does for any book, copies it into the work area of the ingest
folder's disk, checks the copy, and moves it into the ingest folder in one
step, as `The Saltmere Ledger - Ann Example.epub`. Calibre-Web-Automated
sees one whole file arrive, never a part of one. Axis keeps no copy of the
book: you read it in Calibre-Web-Automated.

## Before you begin

You need:

- An administrator account. Only administrators can add a library folder,
  change its kind, and take a file back.
- The Books module switched on, with an indexer and a download client that
  find and download books. See
  [Find and download a book](29-find-and-download-a-book.md).
- Calibre-Web-Automated running in a container on the same machine as
  Axis. Axis doesn't install it, set it up or sign in to it. To install it,
  follow its README at
  [Calibre-Web-Automated on GitHub](https://github.com/crocodilestick/Calibre-Web-Automated).
- Access to the files of both containers' compose file, and a shell on the
  machine, to make the folder and set its owner.
- **Read-only storage** switched off in **Settings**, so that Axis can
  write to your disks. See
  [Imports, leftovers and cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md).

## Share the ingest folder between the two containers

The ingest folder is a folder inside a disk that Axis knows, never the top
of the disk. Axis keeps its work area (`.axis-work`), its recycle folder
(`.axis-recycle`) and the disk's marker at the top of the disk, and
Calibre-Web-Automated takes every file in the folder it watches, in its
subfolders too. Mount exactly the ingest folder into Calibre-Web-Automated,
and the whole disk into Axis.

1. Make the folder on the disk:

   ```sh
   sudo mkdir /srv/media/books-inbox
   ```

2. In your compose file, mount the disk into Axis, writable, and only the
   ingest folder into Calibre-Web-Automated, at `/cwa-book-ingest`:

   ```yaml
   services:
     axis:
       user: "1000:1000"
       volumes:
         - /srv/media:/media/disk1
     calibre-web-automated:
       environment:
         - PUID=1000
         - PGID=1000
       volumes:
         - /srv/media/books-inbox:/cwa-book-ingest
   ```

   Don't mount `/srv/media`, or any folder above `books-inbox`, at
   `/cwa-book-ingest`. Calibre-Web-Automated would then see Axis's work
   area and recycle folder, and take what it finds there.

3. Restart both containers:

   ```sh
   docker compose up -d
   ```

## Set the folder's owner and mode

Axis writes each file into the folder as the user it runs as, readable by
everyone (mode `0644`). Calibre-Web-Automated must be able to delete that
file, and to delete a file a user needs to write to the folder that holds
it. Calibre-Web-Automated also expects its files to belong to a user, not
to root.

The simplest way is to run both containers as the same user, as in the
preceding example (`1000:1000`), and give that user the folder:

```sh
sudo chown 1000:1000 /srv/media/books-inbox
sudo chmod 0775 /srv/media/books-inbox
```

If the two containers run as different users, give the folder a group that
both users belong to, and let the group write to it:

```sh
sudo chgrp media /srv/media/books-inbox
sudo chmod 2775 /srv/media/books-inbox
```

Axis doesn't change the owner or the mode of the folder, and doesn't make
the folder if it's missing: a missing folder means that the application
isn't watching it.

## Use poll mode on a network share

Calibre-Web-Automated notices a new file through the kernel's file events
(`inotify`), when a file is closed after writing or moved into the folder.
Two cases need its poll mode instead, in which it looks at the folder every
5 seconds:

- The disk is a network share, such as SMB. A file that another machine
  writes there makes no event on this machine. Calibre-Web-Automated
  doesn't support NFS since its version 3.
- The disk's filesystem can't rename a file without replacing a file of
  the same name. Axis then gives the file its name in the folder by a
  second link and removes the first, which the file events report as a
  new name, not as a move, so Calibre-Web-Automated may not see it until
  it restarts. On such a filesystem, if Axis stops between those two steps
  and Calibre-Web-Automated takes the file before Axis starts again, Axis
  hands the book over a second time.

To switch poll mode on, add `NETWORK_SHARE_MODE=true` (or
`CWA_WATCH_MODE=poll`) to the environment of the Calibre-Web-Automated
container, and restart it.

## Make the folder an ingest folder in Axis

1. Open **Library**. On **Disks and library folders**, select **Library
   folders on these disks**.
2. In the **Add a library folder** card, choose the **Disk** that holds the
   folder.
3. In **Directory**, enter `books-inbox`.
4. For **What it holds**, choose **Books**.
5. Under **Kind of folder (Books and Music only)**, choose **An ingest folder that a
   library application watches (such as Calibre-Web-Automated)**. The form
   says what follows from each kind.
6. In **Name**, enter a name you'll recognize, for example `Reader inbox`.
7. Select **Add the library folder**.

To change the kind of a Books folder that you added before, open the
folder's page from **Library folders on these disks**, choose the kind
under **Kind of folder**, and select **Save the kind of folder**. The folder's page shows
its kind, and that Axis never scans an ingest folder.

Axis refuses an ingest folder, when you add it or change its kind, and
says why, when:

- The folder is the top of the disk.
- The folder is Axis's work area (`.axis-work`) or recycle folder
  (`.axis-recycle`), or a folder inside one of them.
- The folder holds files that Axis keeps in its library. Move them to
  another library folder first.
- An import began to put a file into the folder and hasn't finished. Let
  it finish, or dismiss it under **Imports**.

If you change the kind while an import of a book into the folder is
starting, the import writes nothing, waits a minute, and then uses the
folder as it is now.

Axis doesn't remove an ingest folder from its library folders while an
import is handing a book into it, and names the book. Let the import
finish, or dismiss it under **Imports**, then remove the folder.

Then choose the ingest folder as the **Library folder** of your books: on
the **Add** form for a new book, or in the **Settings** card of a book's
page.

## What happens when a book arrives

When a book's download has arrived, its import checks the file as
[How Axis checks and files a book](29-find-and-download-a-book.md#how-axis-checks-and-files-a-book)
says. If the book's folder is an ingest folder, the import then:

1. Checks the folder: that it's there, that it's a folder of the disk
   itself and not a link to another place or another filesystem, that
   Axis may write to it, that no file already has the book's name in it,
   and that the disk has room for the copy and the free-space floor.
2. Copies the book's file into the work area of the folder's disk, as
   `.axis-work/.axis-partial-` followed by the import's number. The copy
   is always a copy, never a move or a hard link, whatever **Files taken
   from a download** says in **Settings**, because Calibre-Web-Automated
   removes the file it takes.
3. Checks that the copy's SHA-256 is the one of the file it checked. If
   it isn't, the book's file changed after Axis checked it: Axis removes
   the copy, hands nothing over, and blocks the import. If the check
   couldn't read the whole file, Axis copies nothing and tries again a
   minute later.
4. Makes the copy readable by everyone, and moves it into the top of the
   ingest folder as `<Title> - <Author>.<ext>`, never over a file that has
   that name.
5. Records the hand-over with the name, the size, the inode and the
   SHA-256, and finishes the import. The download is then removed from its
   client by the usual rules, as after any import that copied a file.

The book now reads **To import**, with the reason "Its file was handed to
the ingest folder Reader inbox as The Saltmere Ledger - Ann Example.epub
on ...". Its page has a **Handed over** card with the folder, the file's
name and when Axis handed it over. Axis doesn't search for the book again.

If Axis is stopped in the middle, the next run of the import finishes the
hand-over or starts it again. The ingest folder never holds a part of the
file. If that run can't look at the work area or the ingest folder, it
removes nothing and records nothing, and looks again.

If the run finds a file at the work file's name after a restart, it
removes that file only when its SHA-256 shows that it's the copy Axis
verified, and then it hands the copy over. Any other file there stays as
it is, whatever its inode number is, because an inode number doesn't prove
that Axis made a file: a file system gives a freed number to the next file
made. Axis hands nothing over, writes nothing in the ingest folder, and
blocks the import until you remove or move that file. The limit is the
copy itself: while Axis is still writing its copy into the work area, it
recognizes an unfinished file by its name in its own work area and its
inode number, and removes it when the run is taken up again.

The hand-over is made when the file gets its name in the ingest folder.
Calibre-Web-Automated may take the file at once, and the book counts as
handed over all the same.

## What "Handed over" does and doesn't say

Axis looks for its file in the ingest folder once a minute for the first
hour, and once an hour after that. It looks at the one name it wrote, and
at nothing else in the folder.

When the file is no longer there, or a file at that name isn't the one
Axis wrote (another file, or the same file changed in size), the book is
**Handed over**, and its history says when. Axis never touches a file at
that name that isn't its own.

**Handed over** says only that Calibre-Web-Automated took the file. It
doesn't say that Calibre-Web-Automated added the book to its library:
it may have converted the book, or set it aside as failed. To find out,
look in Calibre-Web-Automated, which keeps a copy of each file that failed
in its `processed_books` folders.

### Have Axis confirm that the book is in the library

When Axis can read Calibre-Web-Automated's Calibre library, it confirms
each hand-over itself:

1. Add the library's folder to Axis as a Books library folder of the kind
   **A Calibre library that Axis only reads**, preferably on a disk mounted
   read-only. See
   [Recognize the books you already have](34-recognize-the-books-you-already-have.md#have-axis-read-a-calibre-library).
2. Open **Media**, then **Books**, then **Calibre library**. In the card
   **The Calibre library of each ingest folder**, choose that library beside
   the ingest folder, and select **Save**.

Once a read of the library finds a book folder of the book that appeared,
or gained a book file, after the hand-over (by its ISBN, another
identifier, or a title and authors that only one book fits), the book's
history says
"The library application imported the file handed to ... as ...: it is in
the Calibre library ..., at ...". Axis reads the library once a day, and
within a minute when you select **Read now** on that page. A book that is
in the library already is **In library**, and Axis doesn't hand it over.

Calibre-Web-Automated adds a book that it already has as a new record. So
that you don't get the same book twice, Axis doesn't hand a book over
again by itself:

- While its file waits in the ingest folder, another import of the book is
  blocked. Take the file back first if you want to hand over another one.
- After the file was taken, another import of the book is blocked, and you
  can select **Import anyway** on the import's page to hand it over again.

## When Calibre-Web-Automated doesn't take a file

If the file is still in the ingest folder after one hour, the book reads
**Needs attention**, and **Needs attention** has a notice that names the
book and links to its page. To change how long Axis waits, set **Notice
when a book handed over is not taken after** in the **Books** card under
**System**, then **General**, then **Settings**.

First check that Calibre-Web-Automated is running, that it watches the
folder (see the preceding sections), and that its user may delete files in
the folder.

To take the file back instead:

1. Open the book's page.
2. In the **Handed over** card, select **Take it back**.

Axis moves its file, while it's still the one it handed over (the same
file, size and SHA-256), into the recycle folder of its disk
(`.axis-recycle/books-inbox/` at the top of the disk), where it's deleted
after the retention time of **Keep files replaced by an upgrade for**. The
book is wanted again. If Calibre-Web-Automated took the file in the
meantime, or the file at that name isn't the one Axis wrote, nothing is
moved, and the book is **Handed over**. If the file's size changed, Axis
leaves it where it is, because Calibre-Web-Automated may be working on it.

If you select **Take it back** twice, or two people select it at once, the
second finds nothing to take back. If Axis moved the file but couldn't
record that, the page says where the file is in the recycle folder, and
Axis records the book as taken back the next time it looks at the ingest
folder, within the hour.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| "The ingest folder must be a folder inside the disk, not the top of the disk" | You chose the top of a disk as an ingest folder. | Make a folder inside the disk, and choose that folder. |
| "The ingest folder cannot be Axis's work area (.axis-work) or recycle folder (.axis-recycle), nor a folder inside them" | Calibre-Web-Automated would take Axis's unfinished copies or the files kept for you to get back. | Make a folder of its own on the disk, and choose that folder. |
| "The library folder was not removed": "Axis is handing ... to this ingest folder" | An import is handing a book into the folder and hasn't recorded it. | Let the import finish, or dismiss it under **Imports**, then remove the folder. |
| "The folder holds ... files that Axis keeps in its library" | Calibre-Web-Automated would take those files. | Choose an empty folder for the ingest folder. |
| An import is blocked: "... is not there ... Axis never makes an ingest folder itself" | The folder is missing, or the disk isn't mounted. | Make the folder, or mount the share, then select **Retry this import**. |
| An import is blocked: "Axis may not write in the ingest folder ..." | The user Axis runs as can't write to the folder. | Set the folder's owner and mode as described earlier, then select **Retry this import**. |
| An import is blocked: "Axis does not hand a book to the ingest folder ...: The path passes through a symbolic link" | The folder is a link, or another filesystem is mounted on it. | Make the folder a folder of the disk itself, then select **Retry this import**. |
| An import is blocked: "A file named ... is in the ingest folder ... already" | A file with the book's name waits in the folder. Axis never replaces it. | Wait until Calibre-Web-Automated has taken that file, or move it away, then select **Retry this import**. |
| An import waits: "... has ... free; the book's copy needs ..." | The disk is too full for the copy and the free-space floor. | Free some space. Axis tries again in 10 minutes. |
| An import is blocked: "The book's file changed after it was checked" | The download's file changed between the check and the copy. Axis removed its copy and handed nothing over. | Select **Retry this import** to check the file again. If the download's file is gone, dismiss the import. |
| An import is blocked: "... the file at .axis-work/.axis-partial-... in the work area of disk ... is not the copy Axis verified" | After a restart, the file at the name of Axis's work file isn't the copy Axis verified: it changed, or another file has that name. Axis left it as it is, handed nothing over, and wrote nothing in the ingest folder. A retry while the file is there blocks again. | Remove or move that file, then select **Retry this import**; it starts afresh from the download's file, if that is still there. Or dismiss the import. |
| An import is blocked: "the download's file is no longer there as it was checked" | The download's file was removed or replaced before Axis could copy it. | Check the download, then select **Retry this import**, or dismiss the import. |
| An import waits: "Axis cannot tell whether the book was handed to ..." | After a restart, Axis can't look at its work area at the top of the disk, or at the ingest folder. | Put right what stops Axis from reading there. Axis looks again three times, a minute apart, and then blocks the import until you retry it. |
| An import waits: "The library folder ... changed its kind ... as this import began" | You changed the folder's kind as the import began. Nothing was written. | Nothing: Axis begins again in a minute, with the folder as it is now. |
| An import is blocked: "... was handed to the ingest folder ... and it waits there for the library application to take it" | The book's earlier file still waits in the ingest folder. | Wait for it to be taken, or take it back on the book's page, then retry. |
| An import is blocked: "... The library application has the book, and Axis does not hand it over or file it again by itself." | Calibre-Web-Automated took the book's earlier file, and would add this one as a second record. | Select **Import anyway** if you want the book twice. Otherwise dismiss the import. |
| A book stays **To import** with "Its file was handed to the ingest folder" | Calibre-Web-Automated hasn't taken the file yet. | Check that it's running and watches the folder. After one hour, **Needs attention** tells you. |
| **Needs attention**: "... the library application has not taken it" | The file is still in the folder after the waiting time. | Check Calibre-Web-Automated, or select **Take it back** on the book's page. |
| **Take it back** says "the file was moved into the recycle folder of its disk ..., and Axis could not record that" | Axis couldn't write to its database right after the move. | Nothing: the file is in the recycle folder, and Axis records the book as taken back the next time it looks, within the hour. |

## Verified

- Not run against a real Calibre-Web-Automated. What it does with its
  ingest folder (the folder `/cwa-book-ingest`, the removal of each file
  it processes, its file events and its poll mode, the names it passes
  over, and a duplicate made a new record) was read in its documents and
  its source on 2026-12-15, and is not confirmed against a running copy.
- Handing a book over, a run stopped before the rename (in the copy and
  after it) and after it (before and after the record, and with the file
  taken meanwhile), a file taken, another file at its name, a file grown, a file at the work file's name that is not the verified copy (written over, or replaced by another file, with or without the old inode number),
  a file not taken after the waiting time, **Take it back** (moved, gone,
  and grown), a missing folder, a folder Axis may not write to, a folder
  that is a link, a name taken in the folder, a disk without room, and a
  second hand-over of the same book are covered by the test suite, with a
  real database and a real disk (`tests/test-books.c`, on 2026-12-16). A
  watch on the folder in the test sees one move into it under the book's
  name, and no other name, write or read.
- So are, from the review of this stage (on 2026-12-16): **Take it back**
  twice at once, during the watch's look, cut short after the move, and of
  a file of the same size with other content; the download's file changed
  or gone during the hand-over; a check with no SHA-256; the file taken
  the moment it gets its name, with another file put at that name, and
  the same where the rename can't refuse to replace (that path taken by a
  switch of the test's own); a second link left in the work area; a work
  area that a run taken up again can't look at; the folder's kind changed
  as an import began; an ingest folder at or under `.axis-work` or
  `.axis-recycle`; removing an ingest folder while a book is handed into
  it, and one removed all the same; and something that isn't Axis's at
  the work file's name, retried.
- The ingest folder on another filesystem than the download, and a full
  disk, are covered with a small `tmpfs` in a namespace of the test's own;
  where namespaces aren't available, that test is skipped. The folder that
  Axis may not write to isn't tried when the tests run as root.
- The two kinds of folder on the form and on a folder's page, the top of a
  disk refused, the notice of a file not taken, the book's **Handed over**
  card and **Take it back** from the page are covered by
  `tests/test-web-books.c`.
- Not tried in a browser, and not run on a network share or on a
  filesystem without a rename that refuses to replace a file.
