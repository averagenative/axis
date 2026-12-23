# Recognize the books you already have

This page shows you how to let Axis recognize the ebooks that are already on
your disks: the files in a Books folder that Axis keeps, filed or loose, and
the books in a Calibre library that Calibre or Calibre-Web-Automated keeps.
Axis then doesn't download or hand over a book that you have, and the
**Duplicates** page lists two files of one book. The example Books folder is
`Books` on the disk at `/srv/media`, the example Calibre library is
`/srv/calibre`, and the example book is "The Saltmere Ledger" by Ann
Example. Allow about 20 minutes, plus the time that a first look takes on a
large library.

Recognizing a book changes nothing on your disks. Axis never moves, renames
or changes a file that it recognizes, and it never writes, moves, renames
or deletes anything in a Calibre library.

Movies and TV differ: Axis recognizes them by the names of their folders and
files (see
[Recognize movies and series on disk](06-identify-movies-and-series-on-disk.md)),
and they have no kind of library folder like a Calibre library. Axis
recognizes a book from inside its file.

## Before you begin

You need:

- An administrator account. Only administrators can add a library folder,
  review what Axis found, and see the **Calibre library** page.
- The Books module and the Identify module switched on, under **System**,
  then **General**, then **Modules**.
- A books details provider that answers, such as Open Library. Axis finds
  each file's book there. See
  [Find and download a book](29-find-and-download-a-book.md).
- For your files: a **Books** library folder of the kind **A folder Axis
  keeps itself**, scanned at least once. See
  [Add disks and library folders](02-add-disks-and-library-folders.md).
- For a Calibre library: its folder, the one that holds `metadata.db`,
  where Axis can read it.

## Recognize the files of a Books folder

Axis looks at a Books folder that it keeps within ten minutes of each
complete scan, as it does for movies and series.

1. Open **Library**, then **Identify**. The page is headed **Identify
   movies, series and books on disk**. Each library folder shows its
   progress, for example "12 of 40 book files looked at". To start at once,
   select **Identify new and changed files now** on the folder's page.
2. Open the Books folder. Axis reads each book file from inside, as it
   reads a downloaded book: its ISBN, title, authors and language. It
   recognizes EPUB, KEPUB, AZW3, AZW, MOBI and PDF files.
3. Read how Axis matched each file. Exactly one book must fit, and Axis
   never guesses:
   - **Linked, sure**: the file gives an ISBN of an edition of a book whose
     title fits the file's own title; or it gives another identifier that
     Axis knows, such as an ASIN; or only one book fits its title and
     authors at the details provider.
   - **Likely**: the file says nothing of its title, and its folders,
     `Author/Title/`, name exactly one book. It waits for you to confirm.
   - **Unknown**: more than one book fits, its ISBN is of another book than
     its title, or no book fits. It waits for you, with what the file says
     and the books that fit.
   - **Waiting for the details provider**: the provider didn't answer for
     this file, Axis couldn't read its answer, or the answer left out books
     that Axis couldn't read and none of the others fits. Axis goes on with
     the other files, and tries this one again later by itself.
   - A file that Axis filed itself, or that you linked by hand, is its
     book's already, and is linked as **Imported**.

   A title fits a book's when it's the same, or when only one of the two has
   a subtitle. Two different subtitles never fit, so "Ember Road: Book One"
   isn't "Ember Road: Book Two". A leading "The", "A" or "An" on one side
   only doesn't matter, and an author written "Example, Ann" is Ann Example.
   These don't matter either: a subtitle that's only a label, such as
   "A Novel" or "A Memoir"; a series in brackets at the end, such as
   "(Saltmere Cycle, Book 3)" or "[Saltmere 3]"; the author's name and a
   dash at the start of the title, as in "Example, Ann - The Lanternwright";
   a stray ";" or "," after an author's name; and hyphens in a name.

   A note of the edition in brackets at the end of the file's title, such
   as "(with bonus short story The Copperfen Gate)" or "(Movie Tie-in
   Edition)", matters only when no book fits the title as the file writes
   it: Axis then tries the title without it. A book's own title at the
   provider is never cut, so a file named "Grey" isn't the book "Grey
   (Movie Tie-in Edition)". A bracket that names a sample, an omnibus, a box
   set, a volume or a number, such as "(Sample)", "(Omnibus Edition)",
   "(Part 2)" or "(Deluxe Edition 2)", always matters: those can be other
   books. For the full rule, see [How Axis matches a
   title](29-find-and-download-a-book.md#how-axis-matches-a-title).

   Axis uses the names of a file's folders only for a file filed as
   `Author/Title/` at the top of the Books folder. A loose file, one at the
   top of the folder, in a folder such as `Ann Example - The Saltmere
   Ledger/`, or deeper down, is matched by what it says of itself and by its
   own name only. Axis doesn't move it. A book that Axis finds by a name
   alone waits for you to confirm it.
4. Review what waits. For each file, select **Confirm** for the book that
   Axis offers, **Choose this book** beside the right one, **Search for the
   book** (by title, author or ISBN), or **Mark as not a book**.

A file locked by DRM, or one that Axis can't read, waits with the reason.

### Have Axis manage the books it recognized

Recognizing a book doesn't add it to Books. To add every book recognized in
a folder at once, use the **Manage every identified book** card on the
folder's page:

1. In **Monitoring**, choose **Not monitored** (nothing is searched for) or
   **Monitored** (a book whose file goes from the disk is searched for
   again).
2. Select **Manage N books**.

Each book is then **In library**, with its file where it is. It takes the
folder as its library folder and the format profile **Ebook, EPUB first**.
Each book's page changes either. Nothing is searched for, and a book file
is never replaced by a better one.

Axis makes no EPUB copy of a MOBI, AZW or AZW3 file that it recognized,
because the file is yours. To have one, select **Make an EPUB copy** on the
book's page.

## Have Axis read a Calibre library

Axis reads a Calibre library from its folders. It never opens Calibre's
database, `metadata.db`, to read or to write: another program writes it.

1. Give Axis the library read-only. In a container, mount it read-only, for
   example in Compose:

   ```yaml
   volumes:
     - /srv/calibre:/calibre:ro
   ```

   Then add `/calibre` as a disk under **Library**, **Disks and library
   folders**. Axis recognizes a read-only disk without writing its marker
   file, `.axis-volume`, on it, when its filesystem has an identifier of
   its own (ext4, XFS or Btrfs, for example). A read-only network share,
   FUSE filesystem or `tmpfs` has none, so Axis asks you to mount it
   read-write once for the marker. On a disk that Axis can write to, Axis
   writes that marker at the top of the disk, which is inside the library
   when the library is the whole disk. See
   [Add disks and library folders](02-add-disks-and-library-folders.md).

   When the library is on a disk that Axis has already, as a folder of it,
   don't add it as another disk: one filesystem is one disk in Axis. Use
   the library's folder on that disk in the next step instead.
2. On **Library folders on these disks**, in the **Add a library folder**
   card, choose the disk. In **Directory**, enter the library's folder, or
   leave it empty when the library is the top of the disk.
3. For **What it holds**, choose **Books**. Under **Kind of folder (Books
   only)**, choose **A Calibre library that Axis only reads**.
4. In **Name**, enter a name you'll recognize, for example `Calibre
   Library`, and select **Add the library folder**.

Axis refuses the kind for a folder that holds something other than Books,
and for a folder that holds files Axis keeps. Remove such a folder (nothing
on the disk is deleted) and add the folder again as a Calibre library.

A folder that holds `metadata.db` at its top can only be a Calibre library.
Axis refuses every other kind for it, for movies and series too, because as
any other kind Axis would scan, move or hand over the files that Calibre
keeps. A Calibre library also stays one: its folder's page offers no other
kind. To use the folder as another kind, remove the library folder (nothing
on the disk is deleted) and add the folder again.

### What Axis reads

Open **Media**, then **Books**, then **Calibre library**. The page has a
card for each library, with when Axis last read it and what it found.

- Axis reads the library once a day, and within a minute when you select
  **Read now**. A large library is read a minute at a time, over
  several runs.
- It reads two levels: author folders, and the book folders in them
  (`Ann Example/The Saltmere Ledger (12)/`). It reads at most 100,000 book
  folders.
- From each book folder, it reads `metadata.opf` (at most 1 MiB, without
  entities or anything from the network) for its ISBNs, other identifiers,
  title and authors. When there is none, it reads one book file of the
  folder, EPUB first. It reads a book folder again only when its files
  changed.
- It passes by names that begin with a dot, symbolic links, and folders on
  another file system. It opens no other file.
- Axis removes a book folder from its list only after a read that saw the
  whole library. When it can't open or list a folder of the library, or
  the library lists no book folder while Axis knew some, the read doesn't
  finish: the card says why, Axis removes nothing from its list, and it
  reads the library again in an hour.
- A folder of more than 10,000 entries is read to 10,000. The card says
  that the read was cut and where, and Axis removes nothing from its list.

Axis matches each book as it matches a file: by an ISBN of an edition of a
book whose title fits, then by another identifier, then by a title and
authors that only one book fits. It never matches a Calibre book by the
names of its folders. A book that it can't match is listed on the card with
what it says and why. Axis tries it again when you select **Read now**, and
when you add or manage a book of its title or ISBN.

When Axis didn't match a book folder, you can tell it which book the
folder holds:

1. Select **Choose the book** beside it. The search starts with what the
   book folder says.
2. Search by title, author or ISBN if you need to, and select **This is the
   book** beside the right one.

Axis then treats the book folder as matched to that book, and keeps your
choice when the book folder's files change. It writes nothing in the
library.

### What follows from a match

A book that Books manages and that Axis found in the library is **In
library**. Its page says "It is in the Calibre library Calibre Library, at
Ann Example/The Saltmere Ledger (12) (found by its ISBN). Axis does not
search for it or hand it over." Its history says when Axis found it there.

- Axis doesn't search for it on its schedule, and doesn't hand it over.
- A search that you start by hand still may find it. When that download
  finishes, its import waits for you, because Calibre-Web-Automated makes a
  second record of a book that it's given again. Select **Import anyway**
  to import it all the same.
- When its book folder goes from the library, the book is **Wanted** again
  after the next read.
- When the book folder's files change, Axis matches it again. The book
  stays **In library** until the new match is made.

## Name the Calibre library of an ingest folder

When Calibre-Web-Automated takes the books of an ingest folder into a
Calibre library that Axis reads, name that library for the folder:

1. Open **Media**, then **Books**, then **Calibre library**.
2. In the card **The Calibre library of each ingest folder**, choose the
   library beside the ingest folder, and select **Save**.

Axis then confirms each hand-over once a book folder of the book appears in
the library, or gains a book file, after the hand-over: the book's history
says "The library application imported the file handed to Book ingest as
...". An older copy of the book whose metadata changes confirms nothing.
See
[Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md).

## See two files of one book on Duplicates

Open **Media**, then **Duplicates**. Below the movies and episodes, the
**Books** section lists the files of one book, wherever Axis knows them: in
a Books folder that Axis keeps, in a Calibre library that it reads, and a
second file of a book in an import folder.

Two files are one book's when they give ISBNs of editions of the same book,
or are linked to it, or, when one gives no ISBN, when their titles and
first authors are the same. A subtitle that one of them lacks doesn't
matter, but two different subtitles are two books, so the books of a
series aren't listed as one. A leading article and an author written
"Last, First" don't matter either. Each file is listed with its format,
size, folder and what it says of itself.

Axis removes nothing by itself:

- For a file in a Books folder that Axis keeps, **Delete this file** opens
  a page that says what happens before anything is deleted: the file goes
  to the recycle folder of its disk, and Axis deletes it from there after
  the time set for the recycle folder. Axis deletes it only while another
  file of the book stays in a Books folder that it keeps: the page names
  that file, and says that the book stays in the library and that Axis
  searches for nothing. The last file of a book is never deleted from
  there; to be rid of the book, remove it on its page. A copy in a Calibre
  library doesn't count as a file that stays.
- A file in a Calibre library is never offered for removal. Remove it in
  Calibre, if you want.
- A second file in an import folder links to its row on the **Import
  folder** page, where you can dismiss it.

## Known limits

- Axis reads `metadata.opf`, not Calibre's database. A book folder with
  neither a `metadata.opf` nor a book file that Axis reads is listed as
  holding no book. Calibre's tags, series and custom columns aren't read.
- A book in a Calibre library has no **Download** or **Read** in Axis. Read
  it in Calibre-Web.
- Axis doesn't make an EPUB copy of a book that it recognized unless you
  ask for one.
- Movies and TV have no kind of library folder like a Calibre library.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| "No books provider can be asked now" on the Books folder's card | The Books module is off, or no books details provider answers. | Switch Books on, or see **Book details** under **Settings**. |
| A file waits under **Unknown** with "2 books fit what it says" | Its title and authors fit more than one book. | Select **Choose this book** beside the right one. |
| A file waits under **Likely** | It says nothing of its title, and its folders name one book. | Select **Confirm** if the folders are right. |
| A file waits with "The books provider did not answer for it" | The details provider didn't answer for that file. Axis went on with the others. | Nothing: Axis tries the file again later. |
| "The details provider did not answer: identification goes on later" on the Books folder's card | The details provider stopped answering, and Axis paused it. Axis stops the run there, and the files after it wait too. | Nothing: Axis tries again after the time the card gives. Check your connection to Open Library if it goes on. |
| Adding the Calibre library's disk read-only is refused: "has no marker yet" | Its filesystem gives no identifier of its own (a network share, FUSE or `tmpfs`). | Mount it read-write once, so that Axis writes `.axis-volume` at its top, then read-only again. |
| Adding the Calibre library's disk is refused: "on the same filesystem as disk" | The library is a folder of a disk that Axis has. | Add it as a library folder of that disk instead. |
| "Its disk is not online: the read waits for it." on the Calibre library's card | The library's disk is away. | Bring the disk back. Axis reads it within an hour. |
| "Axis could not open the library" | The folder isn't there, or the user that Axis runs as can't read it. | Check the mount and its permissions, then select **Read now**. |
| "The library has more than 100,000 book folders" | Axis reads at most 100,000. | Nothing: Axis read the first 100,000 by their authors' names. |
| "The last read did not finish: Axis could not read 1 folder of the library" | The user that Axis runs as can't open or list that folder. Axis removed nothing from its list. | Fix the folder's permissions. Axis reads the library again within an hour. |
| "The last read did not finish: the library listed no book folder" | The library's folder was empty when Axis read it, often a mount that wasn't ready. Axis removed nothing from its list. | Check the mount. Axis reads the library again within an hour. |
| "The last read was cut" | A folder of the library holds more than 10,000 entries. Axis removed nothing from its list. | Move what doesn't belong to Calibre out of that folder, then select **Read now**. |
| A Calibre book "Not matched" with "its metadata.opf is larger than 1 MiB" | Axis reads at most 1 MiB of a package document. | Nothing. The book isn't matched. |
| A Calibre book "Not matched" with "N books fit its title and authors" | Axis doesn't guess. | Select **Choose the book** beside it, and choose the right one. |
| Axis refuses "A Calibre library that Axis only reads" | The folder holds something other than Books, or files that Axis keeps. | Choose **Books**, or remove the folder and add it again as a Calibre library. |
| Adding a folder is refused: "The folder holds metadata.db at its top" | The folder is a Calibre library. | Add it as **A Calibre library that Axis only reads**. |
| A Calibre library's page says "A Calibre library stays one" | Axis never scanned it, so it can't become another kind. | Remove the library folder and add the folder again as the other kind. |
| **Delete this file** says "This is the last file of" the book | Axis keeps no other file of the book. | Nothing, or remove the book on its page. |

## Verified

- Covered by the test suite, with a real database and real folders
  (`tests/test-identify-books.c`, on 2026-12-19): a file linked by its
  ISBN and managed with its file where it is, two books that fit one file,
  loose files and a file that says nothing, a file Axis filed itself, a
  managed book found in a Calibre library by its ISBN, a hand-over
  confirmed, a library whose `metadata.db` is watched and never opened
  while nothing in the library changes, a package document with an entity
  or of 2 MiB, a link not followed, and the duplicates by ISBN and by title
  and first author. After the review of pull request 140, also: a Calibre
  library that stays one and a folder with `metadata.db` that can be
  nothing else, a folder that doesn't open, an empty listing and a cut
  read that remove nothing, a match kept while the provider is silent,
  **Choose the book** and Read now, a hand-over not confirmed by an older
  copy, titles with subtitles, articles and "Last, First", a file whose
  lookup isn't answered, the last file of a book kept on **Delete this
  file** (`tests/test-books.c`), and the Calibre library page
  (`tests/test-web-books.c`).
- Run on 2026-12-19 with a built `axisd` against a test database, with no
  route to the internet, a Books folder and a Calibre library of made-up
  books on two disks of their own: the Calibre library was read when it
  was added, a managed book found in it read **In library** with that
  reason, identification linked a filed file and a loose copy by their
  ISBN and left a file that says nothing under **Unknown**, **Manage 1
  book** made the book **In library** with its files where they were, and
  **Duplicates** listed the two copies and the Calibre book as one book's
  files, with **Delete this file** for the two copies only. A watch on the
  library saw its two `metadata.opf` files opened, nothing else in it read,
  `metadata.db` never touched, and, on a disk Axis could write to, only its
  `.axis-volume` marker written. A file that needs the details provider,
  with none answering, stopped the run with why, and it went on later.
- Not run in a container, against a real Calibre library, or against
  Calibre-Web-Automated. That Calibre-Web-Automated writes a book's
  `metadata.opf` as soon as it adds the book is believed, not confirmed.
  Not tried in a browser.
