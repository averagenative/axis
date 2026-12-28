# Put books into an import folder

This page shows you how to give Books an import folder: a folder that you
copy ebook files into, and that Axis files them from. Axis waits until each
file stops changing, checks it, finds its book, adds the book to Books when
it isn't there yet, and moves the file into a Books folder that Axis keeps.
It then cleans up after the book: a second copy of it that Axis knows to be
one, and the covers and other small files left beside it, go to the recycle
folder of the disk, and
a folder left empty is removed. A file that Axis can't file stays where it
is, and the **Import folder** page lists it with the reason. The example import folder is `books-import`
on the disk at `/srv/media`, the example Books folder is `Books` on the same
disk, and the example book is "The Saltmere Ledger" by Ann Example. Allow
about 10 minutes.

Music has an import folder of its own; see
[Put music into an import folder](44-put-music-into-an-import-folder.md).
Movies and TV have no import folder yet.

## Before you begin

You need:

- An administrator account. Only administrators can add a library folder
  and see the **Import folder** page.
- The Books module switched on. See
  [Find and download a book](29-find-and-download-a-book.md).
- A **Books** library folder of the kind **A folder Axis keeps itself**.
  Axis files the books from the import folder there. See
  [Add disks and library folders](02-add-disks-and-library-folders.md).
- A books details provider that answers, such as Open Library. Axis finds
  each file's book there.
- **Read-only storage** switched off in **Settings**, so that Axis can
  move files on your disks. See
  [Imports, leftovers and cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md).

## Make the import folder

1. Make the folder on the disk, inside the disk and not at its top:

   ```sh
   sudo mkdir /srv/media/books-import
   sudo chown 1000:1000 /srv/media/books-import
   ```

   Use the user that Axis runs as. Axis needs to rename files out of the
   folder, so it needs to write to the folder and to each folder below it.
2. Open **Library**. On **Disks and library folders**, select **Library
   folders on these disks**.
3. In the **Add a library folder** card, choose the **Disk** that holds the
   folder, and in **Directory**, enter `books-import`.
4. For **What it holds**, choose **Books**.
5. Under **Kind of folder (Books and Music only)**, choose **An import
   folder: Axis takes the books or the music put here and files them**.
6. In **Name**, enter a name you'll recognize, for example `Book import`.
7. Select **Add the library folder**.

Axis refuses an import folder, when you add it or change a folder's kind,
and says why, when:

- The folder is the top of the disk.
- The folder is Axis's work area (`.axis-work`), its recycle folder
  (`.axis-recycle`), its folder of EPUB copies (`.axis-converted`), or a
  folder inside one of them.
- The folder is inside another library folder, or holds one.
- The folder holds files that Axis keeps in its library, or books have it
  as their library folder.
- What it holds isn't **Books**.

A Books folder that an import folder files into stays a folder that Axis
keeps: Axis refuses to change its kind until you choose another folder for
the import folder.

Axis also refuses to remove an import folder, or to change its kind, while
it's moving one of the folder's files, or while it keeps one of them in the
work area of its disk. The folder's record is the one that says where that
file is. Let Axis finish, or move the file where you want it, and then try
again. For the same reason, Axis refuses to remove the Books folder that a
file is on its way into, and the book that the file is for.

Axis never scans an import folder as a library folder, and no book has it
as its library folder.

## Choose where its books are filed

Open **Media**, then **Books**, then **Import folder**. The page has a card
for each import folder.

1. In **Where its books are filed**, choose a Books folder that Axis keeps.
   When you have exactly one, Axis chooses it for you.
2. In **Format profile of the books it adds**, choose the profile of the
   books that the folder adds. The profile also says which formats and
   sizes Axis takes from the folder. The default, **Ebook, any format**,
   takes EPUB, AZW3, MOBI and PDF files of up to 300 MiB.
3. Leave **Add books that Books does not have yet** selected for Axis to add
   each new book, monitored. Clear it for Axis to file only the books that
   Books has, and to list the others for you.
4. Leave **Clean up after filing** selected for Axis to clean up after each
   book that it files. Clear it for Axis to move nothing out of the folder
   but the books that it files. See
   [Clean up after filing](#clean-up-after-filing).
5. Select **Save**.

Until a folder is chosen, Axis checks and identifies the files that you put
into the import folder, but moves none of them.

## Put books into the folder

Copy book files into the import folder, or folders of them, up to four
levels deep. For example:

```sh
cp -r "/mnt/old-disk/Ebooks/Ann Example" /srv/media/books-import/
```

Axis looks at the folder once a minute, and sooner when it sees a new file
at the top of the folder. It takes a file once the file has stayed the same
(the same size, times and inode) for two looks two minutes apart, and two
minutes after its last change by the system's clock. A copy that keeps
the time stamp of the original, such as `cp -p`, still waits for its last
change. Where the system can say so, Axis also waits while a program still
has the file open for writing.

To wait longer, set **Take a file from an import folder after it is
unchanged for** in the **Books** card under **System**, then **General**,
then **Settings**.

Axis works on the files of its import folders for up to a minute at each
look, and then lets its other jobs run. When you copy in hundreds of books
at once, Axis files them over several minutes.

Axis passes by, and doesn't list, a name that begins with a dot and a name
that ends in `.part`, `.partial`, `.crdownload`, `.download`, `.tmp`,
`.temp` or `~`, which programs use for a file they're still writing.
A `.prc` file is a book when it's a Mobipocket book inside: Axis then files
it as `.mobi`. The **Passed by** card lists any other `.prc` file.
The folder's card counts the covers, `.opf` files and other files that
aren't books. Axis takes them away only when it cleans up after a book. See
[Clean up after filing](#clean-up-after-filing).

## What Axis does with each file

1. **Checks it** as it checks a downloaded book: the format its name says,
   the bounds of its format profile, and what it reads inside it. See
   [How Axis checks and files a book](29-find-and-download-a-book.md#how-axis-checks-and-files-a-book).
   Axis reads the file through one open handle, and when the file changed
   during the read, it waits for the file to settle again and keeps
   nothing of the read.
2. **Finds its book**: by the ISBN that the file gives, then by its title
   and first author at the details provider, then by the names of its
   folders (`Author/Title/file` or `Author - Title/file`). One work must
   fit, or stand out from the others that do. What the file says of itself
   comes first:
   - Axis trusts an ISBN only when its book fits the file's own title and
     authors. When it doesn't, the file waits for you with both books,
     unless one other book has exactly the file's title and author and the
     file's name says the same.
   - When Hardcover lists a book twice, or lists its volumes, radio plays
     and comics beside it, Axis takes the entry with exactly the file's
     title and author. Of two such entries, Axis takes the one that Books
     has already, otherwise the one that most people read.
   - Axis also reads a title with its series in front, such as "Saltmere 2 -
     Grey", and a file that has its title and author swapped. See
     [How Axis matches a title](29-find-and-download-a-book.md#how-axis-matches-a-title).
   - Axis uses the folders' names only when the file gives no title, or
     when the names fit the file's title. A PDF often gives no title, so
     it's found by its folders' names. A file whose title Axis doesn't find,
     in folders that name another book, waits for you, and Axis doesn't
     file it by its folders.
   - Before the folders' names, Axis reads the file's own name, such as
     `Ann Example - [SALTMERE 06] - Grey Harbor (v5.0).mobi`. A book that
     only comes close to what the file says is offered to you, never filed.
3. **Adds the book** when Books doesn't have it and the folder adds books:
   monitored, into the chosen Books folder, with the folder's format
   profile. The book's history says "Added by the import folder Book
   import, for the file ...; monitored."
4. **Moves the file.** Axis first renames the file into the work area of
   its disk (`.axis-work`) as `.axis-import-` followed by a number and a
   token, compares it with the file it checked, and then renames it into
   the book's folder as `<Author>/<Title>/<Title> - <Author>.<ext>`, as for
   a downloaded book. See
   [Where the file goes](29-find-and-download-a-book.md#where-the-file-goes).
   When the chosen Books folder is on another disk, Axis copies the file
   there, checks the copy's SHA-256, flushes the copy and its folders to
   the disk, and only then removes the file from the work area. When the
   disk doesn't confirm the flush, Axis keeps the file in the work area,
   and the **Import folder** page says where it is.
5. **Records it**: the book's file, an import on the **Imports** page, and
   the book's history. Axis makes an EPUB copy of a MOBI, AZW or AZW3 book
   as for a downloaded one.

When one look finds several files of one book, such as an EPUB and a MOBI
in one folder, Axis files the one whose format comes first in the folder's
format profile. In the built-in profiles, EPUB comes before AZW3, AZW3
before MOBI, and MOBI before PDF. The others are second copies. So that
the best format is the one filed, a file waits:

- While another file in its folder is still settling or still to be
  identified. At the top of the import folder, only a file of the same
  name with another ending holds it, such as `saltmere.epub` for
  `saltmere.mobi`.
- While a file of its book of a better format waits for you or is still to
  be moved, and, in one run, once the best format of its book wasn't filed.

A file that comes after its book has a file is a second copy: Axis never
replaces a file that a book has by itself. When its format is the same as
the book's file or a worse one, Axis treats it as described in
[Clean up after filing](#clean-up-after-filing). When its format is a
better one, it waits for you with "A better format than the file Axis
has". To use it, see
[Replace a book's file with a second copy](#replace-a-books-file-with-a-second-copy).
To keep the file that the book has, select **Delete this file** or
**Dismiss**.

The **Moved in the last hour** card lists each file that Axis filed, with
where it went and whether Axis added its book.

If Axis stops in the middle of a move, it takes the move up again when it
starts: it finds the file by its names and its SHA-256, at the book's
place, in the work area or at its first name, and finishes the move or
starts it again. It never adds a book twice for one file, and it removes
the partial copy that it was writing.

When Axis can't put a file back under its name after a move that didn't
end, for example because a new file has that name now, the file stays in
the work area of its disk. The **Import folder** page lists it with
**Where it is**, and Axis lets the row go once you move the file away. A
new file at the old name is a new file to Axis.

## Clean up after filing

With **Clean up after filing** selected, which it is for a new import
folder, Axis cleans up after each book that it files:

- **Second copies.** A file that Axis checked and matched to a book that
  has a file, with the same certainty that a move needs, is a second copy.
  When its format is the same as the book's file, or one that the folder's
  format profile names after it, and Axis knows it to be a copy of the
  book's file, Axis moves it to the recycle folder, wherever it is in the
  import folder, even at the top. The book's history says "A second copy,
  MOBI, was removed from the import folder Book import". Axis checks the
  book's files again right before the move. A second copy of a better
  format waits for you, and so does every copy that Axis doesn't know to
  be one: see [Which second copy goes by itself](#which-second-copy-goes-by-itself).
- **What is left of a book.** Once no book file is left in the folder that
  held a filed book, a second copy that Axis removed, or a file that you
  deleted, Axis moves the small files that go with a book from that folder
  and the folders below it to the recycle folder: images (`.jpg`, `.jpeg`,
  `.png`, `.gif`, `.webp`), `.opf`, `.nfo`, `.url`, `.sfv`, `.md5`, `.nzb`
  and `.torrent` files, `.txt` files of 64 KiB at most, `Thumbs.db`,
  `.DS_Store`, `desktop.ini`, and the `._` files that a Mac leaves, each of
  20 MiB at most. The same holds once a file that waited for you is gone
  because you removed it yourself.
- **Empty folders.** Axis then removes the folders that it emptied so, and
  each folder above them that's empty then, up to the import folder, which
  stays. A folder that held book files that are gone, and that has been
  empty for a day, goes the same way, such as one that you emptied
  yourself. An empty folder that never held a book file that Axis saw
  stays, such as a mount point whose disk isn't mounted.

Axis waits, and looks again on a later run, while anything in the folder
is still being written or changed within the settle time, such as a book
file that a program copies in under a temporary name. Axis lists the
folder again right before it moves anything, and moves nothing when a file
came or changed in the meantime.

What always stays:

- A file that waits for you, that's still settling, or that you
  dismissed, and everything in its folder.
- An archive, and everything in its folder.
- A file that Axis doesn't know, such as a `.docx` file, a larger image,
  a longer `.txt` file, and a symbolic link. The folder that holds one
  stays.
- Covers and other small files at the top of the import folder, and in a
  folder above the folder of a book, such as the wallpapers in
  `Fantasy/Wallpapers` beside `Fantasy/Saltmere Ledger`. Axis removes a
  folder above the folder of a book only when it's empty.
- The import folder itself.

The recycle folder is `.axis-recycle` at the top of the disk. Axis moves
each file there under its path in the import folder, for example
`/srv/media/.axis-recycle/books-import/Ann Example/cover.jpg`. The hourly
job **Removing old replaced files and download leftovers after imports**
deletes it from there after two days, as it does every recycled file. To
keep recycled files longer or shorter, set **Keep files replaced by an
upgrade for** in the **Imports** card of the settings. See
[How an import moves files](05-imports-leftovers-and-cleanup-jobs.md#how-an-import-moves-files).
Until then, you can take a file back from there yourself. Put it somewhere
other than the import folder: while **Clean up after filing** is selected,
Axis removes a second copy that you put back there again.

Axis removes only the very file that it judged. It reaches each file
without following a link, touches nothing outside the import folder, and
removes a folder only when the system finds it empty. A file that changed
since Axis judged it stays, and Axis looks at it again. If Axis stops in
the middle of a removal, it finds the file by its inode when it starts
again: in the recycle folder, it records the removal; at its place, it
starts over. It never moves a file twice.

The **Moved to the recycle folder** card of the **Import folder** page
lists what Axis moved there and still keeps there, and until when it
stays.

### Which second copy goes by itself

The match that files a book is good enough to file it, not to delete a
file: a provider that doesn't list a sequel, a part or a translation of a
book gives the book for it. So Axis removes a second copy by itself only
when it knows that the copy is a copy of a file of the book that it sees on
its disk now. In every doubt, the copy waits for you with the reason, and
**Force import**, **Delete this file** and **Dismiss**.

Right before the move, Axis looks at each file that the library lists for
the book, on its disk, without following a link. When it sees none of them
at its place, as when you deleted the book's file since the last scan, its
disk is dead, or its library folder is renamed, the copy may be the only one
there is. It waits with "This book has a file in the library's index, ...,
but Axis cannot see it on its disk now", which names the file. Scan the
library folder. Once the scan finds the file gone, Axis files the copy as
the book's file by itself. Until then, Axis looks at the copy again once a
file of the book changes in the library's index, and every hour.

Of a file that Axis sees, the copy is a copy when either holds:

- It has the same SHA-256 as the book's file: the very bytes.
- All of these hold:
  - The copy gives a title and an author of its own, inside it. Its name,
    its folders and an ISBN alone are never enough.
  - One of its authors is one of the book's, by the family name, as for the
    match.
  - Its title, whole, is the title that the book's file gives of itself, or
    the book's title with the book's own subtitle while the book's file
    gives the title without it. Case, accents, an apostrophe, a leading
    article ("The", "A", "An") and a publisher's label at the end, word for
    word ("A Novel", "A Novella", "A Thriller", "A Memoir", "A Mystery",
    "A Romance"), may differ. Nothing else may be left out: no bracket, no
    number, no series with a position, no part, volume or subtitle that only
    one of them has.
  - Its language is not another one than the book's file gives. A language
    that either doesn't give, or that is "und", is no other one.
  - It isn't clearly longer than the book's file: when both lengths are
    counted the same way (two EPUB files, or two of AZW3, AZW and MOBI) and
    the copy's is more than a quarter greater, it waits, since the book's
    file may be a sample or cut short.

The card of a copy that waits says which of these didn't hold, such as
"Axis does not move this file to the recycle folder by itself, since it
does not know that it is a copy of that one: its title is not the one of
the file that Axis has".

For a book whose file is "The Saltmere Ledger" by Ann Example, in English:

| The second copy says | What happens |
| --- | --- |
| "The Saltmere Ledger" by Ann Example, an EPUB or a MOBI | Goes to the recycle folder |
| "Saltmere Ledger", or "The Saltmere Ledger: A Novel" | Goes |
| "The Saltmere Ledger", when the book's record has a subtitle that neither file gives | Goes |
| "The Saltmere Ledger" by Bo Sample and Ann Example, beside a file by Ann Example and Bo Sample | Goes |
| Anything, with the very bytes of the book's file | Goes |
| "The Saltmere Ledger: Embers", "The Saltmere Ledger: Book Two" or "The Saltmere Ledger II" | Waits: its title is not the one of the file that Axis has |
| "The Saltmere Ledger (The Saltmere Ledger #2)" or "(Saltmere Series Part 2 of 2)" | Waits: the same |
| "The Saltmere Ledger: The Graphic Novel", "The Official Companion" or "Recipes from the Harbour" | Waits: the same |
| "The Saltmere Ledger (Sample)" | Waits: the same |
| "The Saltmere Ledger" in French | Waits: another language |
| "The Saltmere Ledger" of more than a quarter more pages, both EPUB | Waits: the book's file may be a sample |
| A PDF, or any file that gives no title or no author of its own | Waits: it says nothing of itself |
| "The Saltmere Ledger" by another author | Waits: none of its authors is the book's |
| A copy of a book whose file gives no title, such as a PDF | Waits: there is nothing to compare it with |
| Any copy, while the book's file isn't seen on its disk | Waits, and is filed once a scan finds the book's file gone |

A file may wait before this rule is asked, for a reason of its own, such as
"Axis found no book that this file's ISBN, title and authors fit" for "The
Saltmere Ledger II" when the provider doesn't list it. It waits all the
same.

Files that say nothing of themselves get one more rule before any of this,
because their folders' names alone would make them the book:

- Two files of one folder that give no title and no ISBN, and that fit one
  book alike, such as `The Saltmere Ledger, part 1.pdf` and
  `The Saltmere Ledger, part 2.pdf` in `Ann Example/The Saltmere Ledger`:
  Axis can't tell which of them is the book, files neither, and both wait
  with "This file and ..., in the same folder, give no title of their own".
  Select **File it as this book** on the one that is the book: Axis files it,
  and the other stays for you.
- A file that gives no title, and whose own name says it is something else
  than the book that its folders name, such as `maps.pdf`, `errata.pdf`,
  `Map of Saltmere.pdf`, `exercises.pdf`, a teacher's or reading guide,
  questions, an interview or a sample: Axis doesn't take it for that book,
  and it waits with the book offered. A word that the folder's title has
  too, as in `The Map of Salt/The Map of Salt.pdf`, doesn't count.
- One such file alone in its folder is filed by its folders' names, as
  before.

With **Clean up after filing** cleared, Axis moves nothing out of the
folder but the books that it files and the files that you delete, and
removes no folder.

## Replace a book's file with a second copy

Axis never replaces a book's file by itself. You can have it done for one
file at a time. For example, Books has *The Saltmere Ledger* as a MOBI file,
you put an EPUB file of it into the import folder, and you want the EPUB
file:

1. Open **Media**, then **Books**, then **Import folder**.
2. In the **Waiting for you** card, find the EPUB file, and select **Force
   import**.
3. Read the page that opens. It names the file that Axis files, the folder
   and name that the file gets, and each file of the book that it replaces.
   When the book has several files, Axis replaces all of them. When the
   folder's format profile names the format of the book's file before the
   format of the new one, the page says so. When other files wait for the
   same book, the page also says which of them go to the recycle folder once
   the new file is filed, and which stay.
4. Select **Force import, and recycle the MOBI file**.

Within a minute, Axis files the EPUB file, and then moves the MOBI file to
the recycle folder of its disk. The book stays in the library all the while,
and Axis searches for nothing. The **Moved in the last hour** card lists both
files, and the book's history says which file replaced which, and who chose
it.

What goes with the file that is replaced:

- The EPUB copy that Axis made from it for reading, if there is one.
- Each reader's place in it. Reading starts at the beginning of the new
  file.

Axis keeps the replaced file for as long as any recycled file, two days
unless you change it. Until then, you can put it back: open **Duplicates**,
then **Recycled duplicates**, and select **Put it back**. When the new file
has the name that the replaced file had, that name must be free first.

What you confirm is for that one file and for the files that the page
showed. Axis replaces nothing, and the file waits for you again with the
reason, when:

- The file, or a file of the book, changed since the page showed it, or the
  book gained or lost a file. If this happens before you confirm, the page
  answers **Nothing is replaced**.
- A disk can't be written to.
- The new file gets the very name of the book's file, and the file system of
  the disk can't exchange the names of two files at once or make a second
  name (a hard link), as some network and FAT file systems can't.

Axis never leaves the book without a whole file, even when it stops in the
middle. It files and records the new file before it moves the other one. When
both have the same name, Axis first gives the book's file a second name in
the recycle folder, and then exchanges the two names in one step. When Axis
starts again, it finishes what it began. If the book's file changed in the
meantime, Axis undoes it instead. If Axis can't look into the book's folder
then, for example because you renamed the folder, it touches neither file. The
file's card says what Axis waits for, and Axis goes on by itself once it can.

Axis doesn't offer **Force import** for a book whose file was handed to an
ingest folder, or for a book that has no file now.

## What stays in the folder

Axis never replaces a file that a book already has unless you select
**Force import**. It never unpacks an archive, never follows a symbolic
link, and never runs anything that it finds.

A file that Axis can't file stays where it is, and the **Waiting for you**
card of the **Import folder** page lists it. For each file, you see:

- What the file says it is, such as "The Saltmere Ledger" by Ann Example.
  When the file gives no title, you see its name instead.
- Its format, its size, about how many pages it has, and its ISBN. Axis
  reckons the pages from the length of the text, so take them as a hint.
  A file of 1,500 pages or more may hold several books, and its card
  says so. The length is missing for a PDF file, for a file of less than 10
  pages, and for a file whose sizes can't be right.
- Why the file waits.
- **What is in it**, for an EPUB file that has a table of contents. Select it
  to see the first 12 entries. The titles of several novels there tell you
  that the file is a collection.
- Each book that Axis offers, with why it's offered, and the year, the series,
  and whether Books has the book already. For example: "The ISBN in the file
  is this book's. From 2019; Saltmere Cycle, book 3; in Books, with an EPUB."
- Where the file is.

A file that waited before you updated to a version of Axis that shows the
pages and the contents gets them when Axis next looks for its book. To have
that done now, select **Try the import again**.

What you can do with the file:

- **Choose the book** opens a search, as **Add a book** does, for the title
  that the file or its name gives. If the right book isn't there, change the
  words and select **Find**. Select **File it as this book** beside the right
  book. Axis adds the book if Books
  doesn't have it, even when the folder adds no books, and files the file
  within a minute.
- **File it as this book** is beside each book that fits, when more than
  one fits, or beside the one book that waits to be added.
- **Try the import again** checks the file again when it was refused, and
  otherwise looks for its book and files it again. The button is there only
  when that can end another way, for example once you let Axis write to a
  folder. It's not there for a file that is locked, too small, or not what
  its name says: Axis looks at such a file again by itself when it changes.
  When a new version of Axis matches titles better, Axis looks for each file
  that waits for its book once more by itself.
- **Force import** is there for a second copy of a book that has a file. It
  opens a page that says what happens, and then files the second copy in
  place of the book's file. See
  [Replace a book's file with a second copy](#replace-a-books-file-with-a-second-copy).
- **Delete this file** opens a page that says which file goes, that it
  goes to the recycle folder of the disk and for how long, and that
  nothing in your library changes. Select **Delete this file** there to
  move the file to the recycle folder. Axis moves only the file that the
  page showed: when the file changed, or another file has its name, since
  the page showed it, Axis says so, leaves it, and looks at it again. With
  **Clean up after filing** selected, Axis then cleans up its folder as
  after a filed book.
- **Dismiss** leaves the file where it is, and Axis doesn't look at the
  file again while it stays as it is. When the file changes, Axis takes it
  as a new file.

When more than one file waits for the same reason, the card also has a
button for all of them, such as **Delete the 3 locked files**. It opens a
page that lists the files, and works as **Delete this file** does. A file
that changed since the page showed it stays, and Axis looks at it again.

Archives, links and the like are listed in the **Passed by** card, and
make no notice.

**Needs attention** has one notice for each file that waits for you. The
notice names the file and links to its row on the **Import folder** page.
It ends when the file no longer waits.

When Axis finds more than three new files in one look, as when you copy a
folder in, the ones of them that wait for you share one notice instead.
The notice says how many wait, names the first three, and links to the
**Waiting for you** card. It ends when none of them waits. A file that waits because the
details provider doesn't answer makes a notice only after a day; until
then, Axis asks again after 5 minutes, 15 minutes, an hour, and then every
6 hours. A file whose answer Axis couldn't read waits the same way, and its
reason says so and why, as in "Hardcover's answer about this file could not
be read: ...; Axis tries again later." So does a file that fits none of
the books of an answer from which Axis left books out, since a book that
was left out may be the file's: "Hardcover's answer about this file left
out 2 books it could not read: ...; Axis tries again later."

When 1,000 files wait for you in one import folder, Axis lists each new
file without reading it, until fewer wait.

## Known limits

- Axis doesn't unpack archives. Unpack a ZIP or RAR file in the folder,
  and Axis takes the books in it.
- On a network file system, or for files of another owner, the system
  can't say whether a program still writes a file. Axis then judges by the
  file's looks alone (two looks two minutes apart), and the folder's card
  says so.
- Axis sees new files sooner only at the top of the folder. A file in a
  folder below waits for the next look, within a minute.
- With **Clean up after filing** cleared, a second file of a book stays in
  the import folder and is listed on the **Import folder** page, and in the
  **Books** section of the **Duplicates** page.
- With **Clean up after filing** selected, a second copy of the same or a
  worse format that Axis knows to be a copy goes to the recycle folder in the
  look that finds it, so there is no time to select **Force import** for it.
  Clear the setting first when you want such a file in place of the one that
  the book has.
- Nothing tells you outside the **Import folder** page and the book's
  history that a second copy was removed: no notice is made for it. The
  **Moved to the recycle folder** card lists it until it's deleted.
- A copy of a book whose file is a PDF, or another file that gives no title,
  always waits for you, since there is nothing to compare it with.
- Axis cleans up covers and other small files only in the folder of a
  book and the folders below it. Covers and other small files at the top
  of the import folder, and in a folder above the folder of a book, stay.
  Second copies are removed wherever they are.
- A file that Axis moved out of the import folder to the recycle folder
  isn't listed on the
  **Duplicates** page under **Recycled duplicates**, so Axis doesn't put
  it back for you. Take it back from the recycle folder yourself, and put
  it somewhere other than the import folder: while **Clean up after
  filing** is selected, Axis removes a second copy put back there again.
- A file that settles in a folder holds the other files of that folder
  until it's identified. A folder that a program keeps writing into holds
  the files in it for as long as that goes on.
- Movies and TV have no import folder yet.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| "Choose where this folder's books are filed" on the folder's card | No Books folder that Axis keeps is chosen. | Choose one in **Where its books are filed**, and select **Save**. |
| "Axis found no book that this file's ISBN, title and authors fit, or its folders' names" | The details provider knows no work that fits. | Select **Choose the book**, or put the file into a folder named `Author/Title`. |
| "No book is exactly what this file says it is" | The books offered come close: a letter or two of the title differs, the book holds the two books that the title names, or only the file's name gives it. The line under each book says which. | Select **File it as this book** if it's the book, otherwise **Choose the book**. |
| "More than one book fits this file" | The title and author fit more than one work, and none stands out. | Select **File it as this book** beside the right one. |
| "The one book that fits this file is another form of it" | The details provider lists only a comic, a play or a guide of the book. | Select **File it as this book** if the file is that, otherwise **Choose the book**. |
| "... which Books does not have, and this import folder does not add books" | **Add books that Books does not have yet** is cleared. | Select **File it as this book**, or select the option and save it: Axis then tries the file again. |
| "... which this folder added to Books once and which was removed since" | You removed the book that the folder added for this file. | Select **File it as this book** to add it again, or **Dismiss**. |
| "This book already has a file" | The book has a file. Axis gives a book one file and never replaces it by itself. **Clean up after filing** is cleared, or Axis couldn't move the file. | Select **Delete this file**, or **Dismiss** it. To use it in place of the book's file, select **Force import**. |
| "Axis does not move this file to the recycle folder by itself, since it does not know that it is a copy of that one: ..." | The file may be another book, part, edition or language than the book's file, or say nothing of itself. The text says which rule of [Which second copy goes by itself](#which-second-copy-goes-by-itself) didn't hold. | Look at the file. Select **Delete this file** if it's a copy, **Force import** to use it in place of the book's file, or **Dismiss**. If it's another book, move it out of the import folder and add that book. |
| "This book has a file in the library's index, ..., but Axis cannot see it on its disk now" | The book's file was deleted, moved or renamed since the last scan, its library folder or its disk is away, or the disk can't be read. | Scan the library folder that the text names. When the book's file is gone, Axis then files this file as the book's file by itself. When the disk is only away, bring it back: Axis looks again within an hour. |
| "This file and ..., in the same folder, give no title of their own" | Two or more files of one folder say nothing of themselves, and the folder's names fit them all to one book, such as the parts of a book or a map beside it. | Select **File it as this book** on the file that is the book, and delete or dismiss the others. |
| "The file gives no title of its own, and its name says that it is something else than ..." | The file says nothing of itself, and its name says it's a map, errata, a guide or the like, which Axis doesn't take for the book of its folder. | If it is that book, select **File it as this book**. Otherwise delete it, dismiss it, or leave it. |
| "This book's file was handed to the ingest folder ... and waits to be taken" | The library application hasn't taken the book's file yet. | Wait until it has, or take the file back on the book's page. Then select **Try the import again**, or **Dismiss**. |
| "The file is locked by DRM" | Axis doesn't remove DRM. | Select **Delete this file**, or **Dismiss** it. |
| "Axis cannot read the file within its bounds ... it is broken, or was cut short" | The file is broken, or its copy stopped part of the way. | Copy the file again. Axis takes the new file. |
| "Parts of this file are blank, as in a download that did not finish" | At least a tenth of the file holds nothing but zeros. The download or the copy that made it stopped before its end. | Get the file again, and copy it into the folder. Repairing the file you have doesn't bring the missing parts back. |
| "That is long for one novel: it may hold several books" | The file has about 1,500 pages or more. | Open **What is in it**. If the file is a collection, select **Choose the book** and look for the collection, not for its first novel. |
| "A .prc file that is not a Mobipocket book" | The name `.prc` is also used for programs and data of Palm handhelds. | Nothing: Axis leaves the file. Remove it if you don't need it. |
| "The file is not what its name says" | The name's ending doesn't match what is inside. | Rename the file to its real format, or remove it. |
| "The format profile ... does not take ... files" or "... larger than the format profile ... takes" | The folder's format profile refuses the format or the size. | Choose another profile for the folder and save it: Axis then checks the file again. When you change the profile itself, select **Try the import again**. |
| "The file is smaller than 10 KiB" | No book is that small. | Remove the file. |
| "An archive: Axis does not unpack archives" | The file is a ZIP, RAR or other archive. | Unpack it in the folder. |
| "A symbolic link: Axis never follows a link" | The file is a link. | Copy the file itself into the folder. |
| "A folder more than four levels below the import folder" | The folder is too deep. | Move its files up a level or more. |
| "The file changed while Axis moved it" | A program wrote to the file during the move. Axis put it back under its name. | Nothing: Axis takes it once it stops changing. |
| "A file named ... is in the folder ... already" | A file has the book's name in the Books folder. Axis never replaces a file by itself. On a disk that ignores case, such as an SMB share or an exFAT disk, a name in other letters is the same name. The file waits as it is, and Axis doesn't move it. | Move or rename that file, then select **Try the import again**. |
| "Axis could not make the book's folder ... (Permission denied)" | The user that Axis runs as can't write to the Books folder, for example a Compose mount left `:ro`. The file waits as it is. | Let that user write to the Books folder, then select **Try the import again**. |
| "Axis cannot find the file it was moving" | The file was removed or moved during the move. | Nothing, if you removed it. Otherwise look in the places the reason names. |
| "The file's ISBN is that of another book than the file says it is" | The ISBN's book doesn't fit the file's own title and authors. A collection often has the ISBN of its first novel. | Select **File it as this book** beside the right one, or **Choose the book** if it isn't there. |
| "The file says it is ..., which Axis did not find, and its folders name ..." | The folders' names don't fit the file's own title. | Select **File it as this book** beside the right one, or **Choose the book**. |
| "Axis cannot move files out of this folder: permission denied" | The user that Axis runs as can't write to the folder that holds the file. | Let that user write to the folder, then select **Try the import again**. |
| "Axis cannot move files out of this folder: the folder is on another mount" | The folder is mounted on its own, for example by a bind mount, so it isn't on the same mount as the work area at the disk's top. | Mount the disk's top instead, or add the folder's mount as a disk of its own, then select **Try the import again**. |
| "Where it is: ..." | Axis couldn't put the file back after a move that didn't end, or the disk didn't confirm a copy. | Move the file from the work area where you want it. Axis lets the row go once it's no longer there. |
| "Axis could not handle this file" | Something failed while Axis handled this one file. | Nothing: Axis tries again an hour later. Report it if it stays. |
| "A folder that holds a name whose path within the import folder is too long" | A path in the folder is over 4,096 bytes. | Give the file or folder a shorter name, or move it up a level. |
| "Axis could not finish with this folder on its last run" on the folder's card | Something failed for the whole folder. Axis went on with the other import folders. | Nothing: Axis tries again at the next look. Report it if it stays. |
| Axis refuses to remove the import folder or change its kind | Axis is moving one of its files, or keeps one in the work area. | Let Axis finish, or move the file that the **Import folder** page lists, then try again. |
| "Axis checks and identifies the files here, but moves none of them now" on the folder's card | **Read-only storage** is on, or the disk can't be written to. | Switch **Read-only storage** off in **Settings**, or bring the disk back. Axis then files what waits. |
| A file stays out of the list for minutes | It's still settling: Axis waits for two looks two minutes apart. | Wait. The folder's card counts the files settling. |
| A cover or a folder stays after its book was filed | A file in the folder waits for you, is an archive, or is one that Axis doesn't know, or the cover is at the top of the import folder or in a folder above the book's folder, or the folder never held a book file that Axis saw. | Deal with the file that waits, or remove what Axis doesn't know yourself. |
| "A better format than the file Axis has" | The book has a file of a format that the folder's profile names after this one. Axis never replaces a book's file by itself. | To use the better format, select **Force import**. To keep the book's file, select **Delete this file** or **Dismiss**. |
| "Axis did not force the import of this file, and the book keeps its file" | Something changed after you selected **Force import**, or a disk refused. The text says what. | Put right what it names, then select **Force import** again if you still want to. |
| "Axis waits for the folder ..., which is not there now" | Axis stopped while it exchanged two files of the same name, and the book's folder was renamed, moved or deleted before Axis went on. | Put the folder back under its old name. If you deleted it, make an empty folder of that name: Axis then ends the import, and says where the book's old file is. |
| "Axis waits, since it cannot look into the folder", or "cannot read the file" | The same, and the user that Axis runs as can't open the book's folder or the file, or the disk fails. | Let that user read and write the folder, or mend the disk. Axis goes on within a minute. |
| "This file is the book's file now. Axis waits before it records that" | The new file is in place, but the disk or the folder refuses the last step. | Put right what the text names. Axis tries again each minute. |
| "Axis did not finish the Force import of this file" | The book's file was moved, replaced, or deleted while Axis was stopped, or before it began. | Read what the text says of each file. When the old file is in the recycle folder, put it back from **Duplicates**, then **Recycled duplicates**, before its time is over. |
| **Nothing is replaced** with "This file is the book's own file" | The file in the import folder is a hard link of the book's file: one file with two names. | Nothing to replace. Select **Delete this file** if you don't want it in the import folder. |
| **Not removed** with "Axis is moving a file of an import folder to this book now" | You removed a book, or its Books folder, while Axis was filing a file there. | Wait a minute or two, then try again. If it stays, the **Import folder** page says what Axis waits for. |
| **Nothing is replaced** with "The page is out of date" | The file, a file of the book, or the folder that it's filed into changed after the page showed it. | Open **Force import** again, and look at what it would replace now. |
| **Nothing is replaced** with "is not on its disk as the library records it" | The book's file changed on the disk since the last scan. | Scan the library, then select **Force import** again. |
| "which Axis still has to move to the recycle folder of its disk" in the **Moved in the last hour** card | The new file is filed, and the disk of the replaced file can't be written to now. | Nothing: Axis tries again by itself. The book has both files until then. |
| "which Axis did not move to the recycle folder" in the **Moved in the last hour** card | The replaced file changed after you confirmed, or the new file is gone. Axis leaves the file where it is. | Look at both files on the **Duplicates** page, and delete the one that you don't want. |
| **Not deleted** with "The file at that name is not the one the page showed any more" | The file was changed or replaced after the page showed it. | Nothing: Axis looks at it again. Delete it again once the page lists it. |

## Verified

- Run on 2026-12-18 with a built `axisd` against a test database, with an
  import folder and a Books folder added through the Storage pages in a
  scratch directory, and made-up EPUB files. A file whose book Books had was
  moved within about two minutes. A second file of that book stayed in the
  folder and was listed as such. A file that matched no book stayed and was
  listed with **Choose the book**, and a notice linked to its row. A file
  written in parts 20 seconds apart, with a settle time of 30 seconds, waited
  while it was written and was moved about a minute after its last part.
  A cover image and the folder stayed. Not run in a container, not on a
  network share, and not with a real library.
- Clean up after filing is covered by the test suite, with a real database
  and real folders (`tests/test-books-import-folder.c`, on 2026-12-20): the
  best format of a drop filed and the rest moved to the recycle folder, a
  later EPUB kept for a person while the MOBI filed first stays, a later
  MOBI removed, covers and folders removed up to the import folder, a
  folder with a file that waits kept
  until the file is deleted, unknown files, large images, links and
  archives kept, a file changed or replaced after it was judged kept, a
  restart before and after a move to the recycle folder, the recycled files
  deleted by the hourly clean-up, the setting cleared, and deletes refused
  for another folder's file, a filed file, a link and a read-only disk.
  After the review of the change, also: covers in a folder above a book's
  folder and at the top kept, a folder being written by rsync or
  qBittorrent or changed within the settle time kept for now, a file that
  settles later or a best format not yet filed waited for, a Mac's `._`
  files removed, an empty folder that never held a book kept, a folder
  emptied by hand of a waiting file cleaned up, a book file copied in just
  before the moves stopping them, a delete of a file that is not the one
  the page showed refused, a delete and a removal at the same time, a
  person's choice made during a removal kept, a stop with a file linked
  elsewhere, and second copies judged before the setting was on judged
  again. **Delete this file**, the deletes for one reason, and the setting
  are covered by `tests/test-web-books.c`. Not yet run with a built
  `axisd`.
- **Force import** is covered by the test suite, with a real database and real
  folders (`tests/test-books-import-folder.c`, on 2026-12-22): an EPUB file in
  place of a MOBI file, on one disk and across two (a second disk recorded on
  the same file system), and in place of an EPUB file of the same name; a book
  with two files; a stop at each step, with the next run finishing the import,
  and the book with a whole file at each; a stop followed by a change of the
  book's file, which undoes it; a file, a file of the book, or a folder that
  is not what the page showed; a disk that can't be written to, before and
  after the new file is filed; and the replaced file deleted from the recycle
  folder at its time. After the review of the change, on 2026-12-23, also: the
  book's folder renamed, deleted or closed to Axis after a stop, a file that
  can't be read or flushed to the disk, the new file changed or taken away
  before Axis recorded it, the Books folder and the book refused their
  removal meanwhile, a hard link of the book's own file, and other files that
  wait for the same book. The page is covered by `tests/test-web-books.c`.
  Not yet run with a built `axisd`, on a file system without hard links, with
  two real disks, or through a power cut.
- Covered by the test suite, with a real database and real folders
  (`tests/test-books-import-folder.c`, on 2026-12-18): a file filed and its
  book added, a file still being copied, a modification time in the past,
  a file open for writing, the names passed by, a file changed during its
  read, a file cut short, a MOBI, a second file of a book, locked, broken
  and refused files, folders left as they are, a file replaced or changed
  during the move, symbolic links, archives, a Books folder on another
  disk (a second disk recorded on the same file system), a provider that
  doesn't answer, a folder that adds no books, a restart at each step of a
  move, the bounds of depth, entries and files waiting, Read-only storage,
  and the kind refused where it can't be.
- The page, **Choose the book**, **Try the import again**, **Dismiss** and the
  notice are covered by `tests/test-web-books.c`.
- What the page tells of a file that waits, on 2026-12-23: its length, its
  contents, why each book is offered, blank parts, and `.prc` files are
  covered by `tests/test-book-file.c`, `tests/test-identify-books.c`,
  `tests/test-books-import-folder.c` and `tests/test-web-books.c`, with
  made-up files. The cards of three made-up files were looked at in Chrome,
  400 and 1,400 pixels wide, from pages that a test saved. Not yet run with a
  built `axisd` or with real files.
- The rule of which second copy goes by itself, on 2026-12-23, after an
  attack on the import folder: covered by `tests/test-books-import-folder.c`
  (the rows of the table above, with the copy put into the import folder
  beside a filed book, but the copy by another author and the copy of a book
  whose file gives no title; the book's file deleted by hand, moved into the
  import folder, its Books folder renamed and its disk gone; and files that
  say nothing beside a book, alone, in two parts and beside a map),
  `tests/test-identify-books.c` (the rule itself, every row of the table
  included), `tests/test-web-books.c` (the card of two files that say
  nothing) and the fuzz target `fuzz-books-copy`, run for about 17 minutes.
  Not yet run with a built `axisd` or with real files.
- A file whose book's name is taken, or whose Books folder can't be
  written, waits as it is through ten runs a minute apart, and **Try the
  import again** files it once the cause is gone; and a book filed into
  folders that were there in other letters, on a disk that ignores case, is
  indexed by the names that the disk lists. Covered by
  `tests/test-books-import-folder.c` on 2026-12-23, the second with a
  stand-in for such a disk. A name taken in other letters and folders in
  other letters were also run once by hand on a tmpfs with casefolding. Not
  run on an SMB share, an exFAT disk or a Mac's bind mount.
- The rest of the page wasn't tried in a browser.
