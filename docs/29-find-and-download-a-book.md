# Find and download a book

This page shows you how to switch the Books module on, find an ebook by its
title, its author or an ISBN, add it to the list of books that Axis looks
after, and have Axis search for it, download it and file it in a library
folder. It also shows you how to sign Axis in to Hardcover, which knows the
series a book belongs to and its place in them, how to read why Axis chose
a release, and what to do when a downloaded file isn't filed. The example
books are "The Saltmere Ledger" and "The Copperfen Gate" by Ann Example.
Allow about 15 minutes, and 5 more for Hardcover.

Axis searches your indexers for a wanted book, takes the best release that
the book's format profile accepts, and sends it to a download client. When
the download has arrived, Axis reads the book's file from inside, checks
that it's the book and that it isn't locked by DRM, and files it in the
book's library folder as `Ann Example/The Saltmere Ledger/The Saltmere
Ledger - Ann Example.epub`. To have Axis hand each book to
Calibre-Web-Automated instead, see
[Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md).

## Before you begin

You need:

- An administrator account. Only administrators can switch the module on
  and add, change or remove a book. Everyone who can sign in can see the
  books and their states.
- Axis able to reach `openlibrary.org` and `covers.openlibrary.org`. Open
  Library gives the details and the covers of books, and its covers come
  from the Internet Archive (`archive.org`). Open Library needs no account
  and no key.

To search for books and download them, you also need:

- An indexer that offers books, and a download client of the same kind:
  Usenet or torrent. See
  [Connect indexers and download clients](03-connect-indexers-and-download-clients.md).
  Axis asks for books only the indexers whose capabilities list book
  categories (7000, Books, and its children except magazines and comics).
  Or a direct source, which needs neither: Axis searches a site and
  fetches the files from it itself. See
  [Get books from a direct source](37-get-books-from-a-direct-source.md) and
  [Get books from IRC](38-get-books-from-irc.md).
- A library folder for books. A book can wait without one, but Axis
  searches for a book only once it has one. When you add the first
  library folder for Books, every book that has no folder takes it, and
  the confirmation says how many did. When another folder for Books
  exists, no book is given one: the confirmation says how many books
  still have none, and you choose a folder in each book's **Settings**. Axis files each book in a
  folder of the kind **A folder Axis keeps itself**. The folder that a
  library application watches for new books is the other kind, an ingest
  folder, and this page doesn't cover it. See
  [Add disks and library folders](02-add-disks-and-library-folders.md).
- **Read-only storage** switched off in **Settings**, so that Axis can
  write to your disks. See
  [Imports, leftovers and cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md).

Optional: a Hardcover account, to sign Axis in to Hardcover. Axis then
also reaches `api.hardcover.app`, and `assets.hardcover.app` for covers.
Without a sign-in, Open Library gives everything, and nothing is sent to
Hardcover.

## Switch the Books module on

1. Open **System**, then **General**, then **Modules**.
2. Switch **Books** on.

**Media** now has a **Books** section with the pages **All**, **Wanted**
and **History**, and **Format profiles** for administrators. The search box
at the top of every page gets a **Books** choice in **Search in**.

While the module is off, Axis asks Open Library nothing, and the books you
added stay with their history until you switch it on again.

## Give book services a contact address

Some services ask the applications that use them to say who to contact:

- **Open Library.** With a contact address, Axis asks Open Library up to three
  times a second. Without one, Axis asks at most once a second, so a search can
  take a few seconds longer.
- **Project Gutenberg**, a [direct source](37-get-books-from-a-direct-source.md)
  that is off until you switch it on. Without a contact address, Axis asks it
  nothing.

To set the address:

1. Open **System**, then **General**, then **Settings**.
2. In the **Books** card, type an email address of yours in **Contact
   address for book services that ask for one**, such as `books@example.com`.
3. Select **Save**.

Axis sends the address with each request to Open Library, and to each direct
source that asks for one while you have that source switched on. Of the sources
that come with Axis, only Project Gutenberg asks. The card of a source says so
before you switch it on. Axis sends the address to no one else: when Open
Library sends Axis on to another host for a cover, such as the Internet
Archive, Axis names itself there without the address.

## Sign Axis in to Hardcover

Hardcover knows the series of a book and the book's place in each, which
Open Library doesn't always know. Axis signs in to Hardcover with your
approval: it shows a code, and you enter the code at Hardcover. You never
type a password or a token into Axis.

1. Open **System**, then **Sources**, then **Book details**.
2. In the **Hardcover** card, select **Sign in to Hardcover**.

   The card shows a code, such as `WXYZ-2345`, and the address
   `https://hardcover.app/link`. The code is good for a few minutes.

3. Open `https://hardcover.app/link` in a browser, sign in to Hardcover if
   it asks, enter the code, and approve Axis. You can also open the second
   address on the card, which has the code in it.

The card follows the sign-in by itself and says "Axis is signed in to
Hardcover since" the time you approved it. If the card doesn't change,
reload the page. To stop waiting, select **Cancel the sign-in**.

Axis asks Hardcover for one kind of access, `read:catalog`: reading
Hardcover's catalog of books. It reads nothing of your account, so the
card doesn't say which account it is signed in with.

Axis keeps what Hardcover gives it as secrets. They are on no page, in no
log line and in no output of `axisd --check-database`, and the **Settings**
page doesn't list them. If Hardcover ever repeats one in an error, whole or in
part, Axis blanks it out before it keeps or shows the error.

### What changes when Axis is signed in

- **Find** asks Hardcover first, for a title, an author or an ISBN. The
  results name Hardcover.
- A book's page has a **Series** line, such as "Saltmere Cycle, book 3",
  and a **Details** line that says where its details came from and when.
- Covers come from Hardcover, in the results and on a book's page. Axis
  fetches each cover itself, keeps a copy, and shows only its copy, to
  people signed in to Axis. It takes covers only from Hardcover's image
  host, `assets.hardcover.app`, and ignores a cover address of any other
  form.
- A book that Hardcover has no cover for gets Open Library's, when Open
  Library has one. Axis asks Open Library for the book by its ISBNs, at most
  three of them. The page names both, Hardcover for the details and Open
  Library for the cover. A cover that Open Library gave a book stays, even
  when Hardcover has one too.

  When you add a book from a search, Axis asks at once. For every other book
  that Axis manages, or finds in a library folder or a Calibre library, it
  asks in the background: every five minutes, for at most five books. If no
  ISBN gives a cover, Axis asks again after 30 days. A book with no ISBN in
  its details keeps the placeholder.
- If Hardcover doesn't answer, refuses, or Axis has used the day's
  questions, Open Library answers, and the page says so.

### Hardcover's limits

Axis asks Hardcover at most 60 questions a minute, at most 10 at once, and
at most 5,000 a day, as Hardcover's free plan allows. The **Hardcover**
card shows how many questions Axis used today. When the day's questions
are used up, Open Library answers until the day renews, at the time the
card gives.

### Sign out of Hardcover

In the **Hardcover** card, select **Sign out of Hardcover**. Axis asks
Hardcover to revoke its access, then forgets it. Open Library then gives
the details of books. If Hardcover doesn't confirm the revocation, the
page says so: remove Axis from the applications you approved at
`https://hardcover.app/account/api/authorized-apps`.

### When the sign-in ends by itself

Hardcover renews Axis's access every week. The access can end without you:

- **Hardcover refused Axis's sign-in**: for example, you removed Axis at
  Hardcover. Axis sends nothing more to Hardcover.
- **Axis's sign-in to Hardcover was lost**: the answer to a renewal didn't
  arrive, so the access may have been used up. Hardcover cancels access
  that is used twice, so Axis doesn't try it again.

In both cases, Open Library gives the details of books, **Needs
attention** lists the line "sign in to Hardcover again" with a link to
**Book details**, and you sign in again as in the preceding steps.

## Find and add a book

1. Open **Media**, then **Books**, then **All**, and select **Add a book**.
2. In **Title, author or ISBN**, type `The Saltmere Ledger`, the author's
   name, or an ISBN such as `978-0-00-000001-9`, and select **Find**.

   An ISBN can have hyphens or none, and can be an ISBN-10 or an ISBN-13.
   An ISBN finds the book that the edition belongs to.

   The results show, in this order: a book whose title is the words you
   typed, then the books of an author whose name has every word you typed,
   the most read first, then the other books that match. Each book is
   listed once. Above them, the page says how many books the provider
   found, when the provider says.

   The results come a page at a time. Under them, the pager shows **First**,
   **Previous**, the page numbers, **Next** and **Last**, and "Page 3 of 12".
   Select a number to go to that page. The last page is the smaller of what
   the provider counts and the 100 pages Axis asks for. When the provider
   does not say how many results it has, the pager has **First**,
   **Previous** and **Next** only. A search by an author's name lists all of the
   author's books over its pages. Each page asks Hardcover three
   questions of the day, or Open Library two.

3. Above the results, choose:

   - **Format profile**: which files of the book Axis would take, and which
     first. **Ebook, EPUB first** takes EPUB, then AZW3, then MOBI.
     **Ebook, any format** also takes PDF and a release that names no
     format.
   - **Library folder**: a library folder for books, or **None yet**. With
     exactly one library folder for books, Axis chooses it for you. With
     none, the form says so and links to **Storage**: open a disk there and
     add a library folder whose **What it holds** is **Books**.
   - **Monitored**: whether Axis looks for the book. It is ticked by
     default.

4. On the card of "The Saltmere Ledger", select **Add**.

The book's page opens and says "Added to Books." Its state reads
**Wanted**, with the reason: Axis has no file of it, and it is searched for
automatically, the books never searched first. Axis doesn't search at the
moment you add a book: the scheduler takes it within 15 minutes, or select
**Search now** on its page.

A book is the work, not one edition. Its page lists the **Editions** that
the details provider knows, with their ISBNs. Axis keeps them to recognize
a file of the book later. It never looks for one edition. A book that
Hardcover and Open Library both know is one book in Axis.

If the book is in Books already, its card shows the book's state, such as
**Wanted** or **In library**, instead of **Add**. Select the state to open
the book. Adding the book again is refused with a link to it.

You can also find a book with the search box at the top of any page:
choose **Books** in **Search in**. An administrator sees **Add to Books** on
the card of a book that Axis doesn't manage yet. Books that you have a file
of come first, under **In your library**.

The card of a book in Books opens the book's page, and **Back to the search
results** there takes you back to the card. If you open the title page of
such a book instead, for example from an older link, select **Open in your
library**, or **Open in Books** when Axis has no file of the book yet.

The provider's description of a book is at the top of the card **About this
book**, and on a title page at the top of **Details of this book**. A long
description is cut after six lines: select **Show all** to read the rest.

A search of **Books** doesn't wait for movies or TV, and a search of
**Movies** or **TV** doesn't wait for the book providers, which are slower.
In **All**, the books arrive after the movies and TV: the page shows "Looking
for books." until they do. See [Read the search results](04-find-and-download-a-movie.md#read-the-search-results).

To see only the books you have a file of, select **In your library only**
under the tabs. Axis then asks no book provider. See [Search your library
only](04-find-and-download-a-movie.md#search-your-library-only).

## Sort your books

Open **Media**, then **Books**, then **All**. Select a link after **Sort** to
order the list by **Title**, **Author**, **Recently added**, **Release date** (the
publication date), **Oldest release** or **Size**. Select a
letter above the list to jump to it. For what each order means, see
[Sort a list and jump to a letter](04-find-and-download-a-movie.md#sort-a-list-and-jump-to-a-letter).

To see only the books of one author, series or decade, use the filters above
the list. See
[Filter a list](04-find-and-download-a-movie.md#filter-a-list).

## Read a book's state

Each book has one state, worked out from what Axis knows of it:

| State | What it means |
| --- | --- |
| **Wanted** | Axis has no file of the book and looks for it. The reason says what its last search found, or that the book has no library folder yet. |
| **Searching** | A search for the book is queued or running. |
| **Downloading** | A release of the book is at a download client. Axis follows it, and tries the next best release if it fails. |
| **To import** | The release has downloaded. Its import checks the file and files it in the book's library folder. |
| **In library** | The book's file is in its library folder. The reason gives the folder and the file's name. Axis doesn't search for the book again, even when the file isn't of the first format of its profile. |
| **Needs attention** | The import of the book's download is blocked and needs you: its file says it's another book, can't be read, or its name is taken. Or Axis searched for the book 20 times without finding a release its profile accepts, and now searches once a week. |
| **Not out yet** | The book is first published on a day in the future. The reason gives the day, the month or the year, as precisely as Open Library knows it. Nothing is searched for it before then. |
| **Not monitored** | An administrator stopped it. Axis doesn't look for it. A download already sent goes on. |

**All** has a tab for each state. **Wanted** lists the books Axis looks
for, each with its reason: those that are **Wanted**, **Searching** and
**Needs attention**. The dashboard counts the books in each state.

A book whose import is blocked is also listed in **Needs attention** with a
link to the book's page. See
[See what needs your attention](19-see-what-needs-your-attention.md).

## Search for a book and download it

Axis searches for wanted books by itself. Every 15 minutes, the scheduler
takes at most five books, those never searched first and then those
searched least recently. It leaves out a book that is not monitored, not
out yet, has no library folder, has a download in flight, or has a file in
the library.

Each search of one book that grabs nothing doubles the wait before the
next, from 6 hours up to 7 days. After 20 searches in a row without a
release that its profile accepts, the book reads **Needs attention** and is
searched once a week. A grab, or a change of its format profile, starts
the count over.

Axis asks only the indexers that offer books, and only in their book
categories. An indexer whose capabilities offer a book search with an
author and a title is asked for both. Any other is asked for the words
"author title", then "title author" when that finds nothing. A search for a
movie or a series never takes a book.

After the indexers, Axis asks the direct sources that are switched on under
**Book sources**. Their releases are weighed with the indexers'. See
[Get books from a direct source](37-get-books-from-a-direct-source.md). An IRC
channel answers later than the others: Axis asks it only when the others had
nothing, or when you search by hand, and looks at the book again when the
answer comes. See [Get books from IRC](38-get-books-from-irc.md).

On a book's page, the **Releases** card has two buttons for an
administrator:

- **Search now** queues a search of the book ahead of the scheduler's, and
  grabs the best release the profile accepts, as the scheduler would.
- **Manual search** lists every release the indexers answer, grouped by
  what the format profile and the fixed rules make of each. It grabs
  nothing by itself. From its list, **Grab this one** sends a release with
  the format profile set aside, and **Grab it by force** sends a release
  that a rule about its name rules out, such as a pack of several books,
  once you confirm that it's the book. **Block this release** puts a
  release on the book's blocklist.

The **Blocklist** card on the book's page lists the releases that no search
takes again: one that failed to download, one you blocked, one you gave up
on, or a fake release whose download held a program. Select **Take it off
the blocklist** to let a search take it again.

These settings are in the **Books** card under **System**, then
**General**, then **Settings**:

| Setting | Default | What it does |
| --- | --- | --- |
| **Book searches per 15-minute run** | 5 | How many books one run of the scheduler searches for. |
| **Shortest time between two searches of a book** | 6 hours | Where the doubling starts. |
| **Longest time between two searches of a book** | 7 days | Where the doubling stops. |
| **Give up on a stalled book download after** | 6 hours | A download that hasn't grown for this long is put on the blocklist, removed, and the next best release is sought. |
| **Prefer book releases from** | No preference | Between two releases the profile ranks equal, the one from the kind of source that comes first in this order goes first. **Direct** is a [direct source](37-get-books-from-a-direct-source.md), which Axis fetches the file from itself. With none switched on, only the order of Usenet and torrent matters. |
| **Usenet retention for book searches, in days** | 0 | How long your Usenet provider keeps articles. An older Usenet release is refused. 0 means not known. |

## Read why Axis chose a release

The **Releases** card on a book's page lists what the book's last search
found. A line above the table says when it ran, who asked for it, and what
came of it. Each row is one release with its **Format**, its **Size**, the
indexer it came **From** with the number of seeders of a torrent, and its
**Verdict**: **Accepted, ranked first.**, **Accepted.**, or each reason it
was refused.

### How Axis knows that a release is the book

Axis reads a book's release name with a reader of its own, not the one for
movies. It finds the author part, the title, a series and its number, a
year, the formats the name states, a language, and the words that mark a
retail release, a pack, a summary, a study guide or an audio release.

A release is the book when all of these hold:

- Its title is the book's title, with or without the subtitle, or the
  title of one of its editions in a language of the profile. Case,
  punctuation and accents don't count. An article that a list writes after
  the title is the same title: `Saltmere Ledger, The - Ann Example` names
  "The Saltmere Ledger".
- It names one of the book's authors, by the family name, in its author
  part. A name with no author part must name the author anywhere.
- No other book of the same author, and no other book with that title that
  Open Library or Hardcover knows, fits as well.

When the indexer gives an ISBN with the release, the ISBN settles it: an
edition of the book is the book, and an edition of another book is not.

Sometimes Open Library or Hardcover lists two works with the same title by
the same author, such as two records of one novel, or a novel and a short
story of the same name. Every release of that title then fits both, and Axis
can't tell which work the file is. No search takes such a release by itself.
A manual search lists it with **Grab this one**, and its row says "Axis
cannot tell which of two works of this title by Ann Example it is", with the
other work's name. If you know that the release is the book you want, select
**Grab this one**: the confirmation page says the same, and the grab is made
when you confirm.

### What is never taken

These rules hold whatever the format profile says:

| Verdict | Why |
| --- | --- |
| "it is not this book (another of Ann Example's works: ...)" | The name gives another title of the same author. |
| "it is not this book (no author of this book is named ...)" | The title fits, but the name gives no author of the book. |
| "it could be more than one book" | Another book fits the name as well. An administrator can grab it by force from a manual search. When the other book has the same title and the same author, the release isn't refused this way: see above. |
| "it is a pack of several books" | The name says "Books 1-4", "Collected Works", "Box Set", "Omnibus" or the like. You can grab it by force from a manual search. |
| "it is a summary of the book" or "it is a study guide or a workbook" | The name says so. |
| "it is an audio release, not an ebook" | The name or the indexer's category says it's an audiobook. |
| "its indexer does not file it under ebooks or books" | The indexer gave it another category. |

### What the format profile decides

A format profile refuses a release when:

- Its name states a format that the profile doesn't take, such as PDF under
  **Ebook, EPUB first**. A name that states several formats is taken in the
  best of them that the profile takes.
- Its name states no format, and the profile wants one. **Ebook, any
  format** takes a release that names no format, after every format it
  names.
- Its name states a language that the profile doesn't take.
- It's larger than the profile's largest size, or smaller than 10 KiB.
- It's a Usenet release older than your provider's retention.
- Its name has a word the profile refuses.

The languages a profile takes are the installation's: the two built-in
profiles name none of their own, so they take the **Languages you want** of
**Region and language** (English on a new installation), and any language
when that names none. The **Format profiles** page says which, for example
"English (follows Region and language)". See
[Choose your region and languages](01-install-and-look-read-only.md#choose-your-region-and-languages).
The same languages count for the language a file gives, below, for the
works of a followed author, and for the other languages of a request.

The profile ranks the releases it accepts:

1. By the place of their format in the profile. Under **Ebook, EPUB
   first**, an EPUB comes before an AZW3, and an AZW3 before a MOBI.
2. A retail release first, when the profile prefers one.
3. The order of the kinds of source set in **Prefer book releases from**.
4. The most seeders, for a torrent, or the youngest post, for Usenet.
5. The newest.

A torrent whose indexer says that no one seeds it comes after every other
release. For example, a search that finds
`Ann Example - The Saltmere Ledger (2021) (retail) (mobi)` and
`Ann Example - The Saltmere Ledger (2021) (epub)` under **Ebook, EPUB
first** grabs the EPUB: its format comes first, so being retail doesn't
lift the MOBI above it.

## How Axis checks and files a book

When the download client says that the release has arrived, the book reads
**To import**, and Axis opens an import of the download. The import is
listed under **Activity**, then **Imports**, like a movie's, and runs within
a minute.

### Which file is the book

Axis takes one file of the download: of the formats that the book's format
profile takes, the first one that the download holds. Under **Ebook, EPUB
first**, an EPUB is taken before an AZW3, and an AZW3 before a MOBI. Axis
recognizes a file by its name: `.epub`, `.kepub.epub`, `.kepub`, `.azw3`,
`.azw`, `.mobi` and `.pdf`. It also takes a `.prc` file that is a Mobipocket
book inside, as a MOBI, and files it as `.mobi`. Covers, `.opf` files and the
other formats aren't imported.

The import is blocked when the download holds no file of a format the
profile takes, or holds several files of the chosen format, such as a pack
of several books. For a pack, open the import and choose the book's file.
The pack's other books aren't filed: they go with the download once its
import is done, and a Usenet download's folder is removed whole. To keep
them, copy them out of the download's folder first, for example into an
[import folder](33-put-books-into-an-import-folder.md) of Books.

### What Axis reads in the file

Axis reads the file from inside, without opening it in any program and
within fixed bounds of size and count, so a broken or hostile file can't
make Axis read without end:

- **EPUB and KEPUB**: the ZIP's list of files, its `mimetype`, its
  `META-INF/container.xml` and the package document that it names. Axis
  takes the title, the authors, the language and the ISBNs. It takes a
  `mimetype` entry at any place in the ZIP, stored or deflated, as long as
  its content is `application/epub+zip` (a line feed or spaces after it are
  fine) and the file starts with the ZIP's first entry. It takes a
  `container.xml` or package document that declares ISO-8859-1 or
  windows-1252, and reads it as that encoding. The book's chapters must
  still be UTF-8. It doesn't read a file whose ZIP has a name that leads
  out of the archive, or an entry that inflates past its bound, or XML that
  declares an entity, or a `container.xml` or package document in another
  encoding (Shift_JIS or UTF-16, for example), or a `mimetype` that says
  anything else or appears twice.
- **MOBI, AZW and AZW3**: the header of the file and its EXTH records: the
  title, the authors, the language and the ISBN.
- **PDF**: the header, the first and the last 64 KiB of the file, and
  whether it's encrypted. Axis doesn't read a PDF's title or authors, so
  nothing in a PDF can contradict the book.

An ISBN counts only when its check digit is right: 13 digits that begin
with 978 or 979, or 10 digits whose last one can be an X. Axis keeps what
the file says with the book's file, each part cut to its length or left
out, so nothing that a file says can stop the import after the file is
placed.

The import's page shows what the file says, such as "The file says "The
Saltmere Ledger" by Ann Example, in en, ISBN 9780000000026."

### When the file says it's another book

Axis compares what the file says with the book, by the same rule as a
release's name:

- An ISBN of an edition of the book settles it: the file is the book.
- An ISBN of an edition of another book that Axis knows makes it that
  book.
- Otherwise, the title must be the book's title, with or without its
  subtitle, or the title of one of its editions, and one of the authors
  must have the family name of one of the book's authors.
- A language the file gives must be one that the format profile takes.
  An ISBN of an edition of the book outweighs the language.

What the file doesn't say isn't held against it, and neither is a language
that Axis doesn't know, such as `und` (undetermined) or `English (US)`:
Axis takes that as not stated. Axis knows a language by its two-letter or
three-letter code, such as `en`, `en-GB` or `eng`, or by a common name,
such as `English` or `Deutsch`. When something contradicts the book, the
import is blocked, and its page says what the file says and what the book
is. For example: "The file says it is "Copper
Lanterns" by Bo Sample, ..., and the book is "The Saltmere Ledger" by Ann
Example: its title is not the book's and its author is not one of the
book's."

To decide:

1. Open the book's page. The **Import** line says why the import is
   blocked. Select **Open the import**.
2. Do one of the following:
   - If the file is the book, in **Ways to resolve this import**, tick **I
     checked: it is this book**, and select **Import anyway**.
   - If it isn't, select **Dismiss this import**. The download stays at
     its download client. Remove it there, and block the release on the
     book's page if you don't want it again.

### When the file is locked by DRM

A file is locked by DRM when an EPUB holds `META-INF/rights.xml` or
`META-INF/license.lcpl`, or encrypts more than its fonts, when a MOBI's
encryption field isn't 0, when it's a KFX file, or when a PDF names an
`/Encrypt` dictionary in its last trailer, in the cross-reference stream that
its last `startxref` points to (the trailer of a PDF of many objects, such as
a long textbook), or, for a linearized PDF, in the first-page trailer near
its start. Axis doesn't import a locked file, and
there's no **Import anyway** for it. Instead:

- The import is blocked, and says that the file is locked.
- The release goes on the book's blocklist, so no search takes it again.
- Axis searches for the book again at once.
- The download stays at its download client. Axis doesn't remove or
  delete it.

Remove the download at its client, then select **Dismiss this import** on
the import's page. A book has one import at a time, so the import of the next release
waits until you dismiss the blocked one.

### When the download holds a program

A program alone doesn't make a book's download a fake. Many genuine releases
carry a small harmless program, such as the dummy `RARBG_DO_NOT_MIRROR.exe`.
Axis imports the book as usual, never imports the program, and says on the
import's page "a program, not imported".

When the download holds a program, a script or a shortcut and one of these
is true, Axis takes the release for a fake and needs nothing from you: no file
in the download would be imported for the book, the program is larger than 16
MiB, or the program's name carries the release's name or the book's title,
such as `The Saltmere Ledger.pdf.exe` beside the book's EPUB.

- Nothing is imported, not even the EPUB. The import ends as **Fake
  release**, and names the program.
- The release goes on the book's blocklist, so no search takes it again,
  from any indexer.
- Axis asks the download client to remove the download with its files.
- Axis searches for the book again after the removal, as after a failed
  download.

The book formats are never taken for programs: EPUB, Kobo EPUB, MOBI, AZW,
AZW3, PDF, CBZ and CBR, and the cover, the `.opf` file and the notes that
come with a book are not either. The list of extensions is under [Fake
releases](05-imports-leftovers-and-cleanup-jobs.md#fake-releases).

### When the file can't be read

A file that isn't what its name says, such as a `.epub` that isn't a ZIP,
or one that Axis can't read within its bounds, blocks the import. Nothing
of it is written to the library, and there's no **Import anyway**. Dismiss
the import, block the release on the book's page, and search again.

### Where the file goes

Axis files the book in its library folder as
`<Author>/<Title>/<Title> - <Author>.<ext>`:

- The author is the first author as the details provider gives the name.
- The title is the book's title with its subtitle, and the colon between
  them becomes ` - `, as in a movie's name. A subtitle that's only a
  publisher's label, such as "A Novel" or "A Memoir", is left out.
- A title longer than 100 bytes is cut after a word.
- Characters that a file name can't hold are replaced, as for a movie. In
  the author and the title, each of `<`, `>`, `"`, `|`, `?` and `*` is also
  replaced with `_`, as Calibre names its folders, so that Windows shows
  the folders and the file over a share. A book filed before keeps its
  names.
- When two books that Axis manages have the same first author and the same
  title, both names get the first year after the title, such as `The
  Saltmere Ledger (2019)`.
- A KEPUB keeps its `.kepub.epub` ending.

For example, the EPUB of "The Saltmere Ledger: A Novel" by Ann Example, in
the library folder `/books`, is filed at
`/books/Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub`.
The EPUB of "Saltmere: The House of Copperfen" is filed at
`/books/Ann Example/Saltmere - The House of Copperfen/Saltmere - The House of Copperfen - Ann Example.epub`.

Axis takes the file as it takes a movie's file. By default it moves it: a
rename when the download is on the same disk, otherwise a copy that is
verified before the download's file is deleted. It hardlinks the file
instead when torrents are left seeding, or when **Files taken from a
download** (**Settings**, **Imports** card) is **Always hardlink**. After
the import, the download is removed from its client as a movie's is, with
the files of it that Axis didn't import. See
[Imports, leftovers and cleanup jobs](05-imports-leftovers-and-cleanup-jobs.md).

The book then reads **In library**, its page has a **File** line with the
folder and the name, and **History** says that it was imported. Axis keeps
what the file said, its size and its SHA-256.

### When the file is placed but not recorded

Rarely, Axis places the file in the library and then can't record it as
the book's file, for example when the database refuses the record, or when
another file was linked to the book meanwhile. The import is then blocked,
and its reason names the book, the library folder and the path of the
file, such as "The file of The Saltmere Ledger by Ann Example is in the
library folder Books at Ann Example/The Saltmere Ledger/The Saltmere
Ledger - Ann Example.epub, and Axis could not record it as the book's file:
...". Nothing is deleted, and the file stays where it is. When the cause
can pass, such as a disk or the database that doesn't answer, Axis tries
again a few times first.

Put right what the reason names, then select **Retry this import**: Axis
records the file where it is. Or dismiss the import: the file stays in the
library, and no book owns it.

### When the name is taken

Axis never puts a file over another. When a file is already at the book's
name, the import is blocked with the path, and nothing is written. Move
that file away, then select **Retry this import** on the import's page. Or
dismiss the import.

### A book that has a file

A book that has a file in its library folder isn't searched for again, by
the scheduler or by **Search now**, and a second download of it isn't
filed: Axis never replaces a book's file by itself. The import checks this
again when it starts to file the book, before it places anything, so two
imports of one book never file two files. A **Manual search** still lists
releases, and you can grab one by hand, but its import is blocked and the
download stays at its client.

## Change or remove a book

1. Open the book's page.
2. Select **Book settings**, the button in **About this book**. It leads to
   the **Settings** card on the same page.
3. In **Settings**, change the **Format profile**, the **Library folder**,
   or **Monitored**, and select **Save**.

A book with no library folder says **None yet** in **Library folder**. A
book that is added before any library folder for Books exists takes the
first one that you add, and its **History** says "Library folder set to
NAME: it is the only one for Books." For
an administrator, the line links to **Settings** on the same page when a
library folder for books exists, and to **Storage** when none exists yet.

Changing the **Format profile** starts the count of searches over, and
the book is due for a search at once.

To stop managing a book, tick **Yes, remove it from Books** in **Remove**,
and select **Remove**. Axis keeps the book's details, and **History** keeps
its name. A download of the book already sent stays at its download client,
and Axis no longer follows it.

**History** lists every book added, changed and removed, every search,
grab, download that arrived and import, the latest first, with the account
that did it.

## See where the details come from

Open **System**, then **Sources**, then **Book details**. The page says:

- Which provider gives the details of books: Hardcover while Axis is
  signed in to it, and Open Library otherwise. Open Library gives the
  cover of a book that Hardcover has none for.
- Whether Axis is signed in to Hardcover, since when, and how many of the
  day's questions it used.
- When Hardcover last gave an answer that Axis could read, in UTC.
- If Axis couldn't read Hardcover's last answer: when, why, and how many
  answers in a row Axis couldn't read.
- Whether a contact address for Open Library is set.

Every page that shows a book's details or cover names the provider that
gave them.

### When Axis can't read Hardcover's answers

Axis reads each of Hardcover's answers strictly, and keeps nothing it can't
read. When one book, edition or series place in an answer has a shape that
Axis doesn't read, Axis leaves that one out and uses the rest of the
answer. The system log has one line for such an answer: how many entries
Axis left out, why it left out the first, and the first one's Hardcover
id.

A search whose answer left out a book isn't kept as current: the next
search asks Hardcover again. When a file of the import folder fits none of
the books that Axis could read in such an answer, Axis doesn't decide that
no book fits, because the book that was left out may be the file's. The
file waits, and Axis tries again later. When Axis leaves out one of the
series of a book, it keeps the series that it stored for the book before,
so a series that you follow doesn't lose the book.

Axis can't read an answer when the answer as a whole has another shape:
it isn't JSON, it has no data, a list is missing, or none of a list's
entries can be read. Axis then shows the details it stored before, and the
**Hardcover** card says when that happened and why.

One such answer among good ones is no notice. After three answers in a row
that Axis can't read, **Needs attention** lists "Hardcover's answers cannot
be read" with the reason. The next answer that Axis can read ends it.

When Hardcover says that Axis's question no longer fits its catalog, the
card and the notice also say that a newer version of Axis may be needed.
When Hardcover answers with an error of its own, such as a timeout or a
database error, Axis asks that question again later, and the answers
aren't marked as unreadable. Axis's other questions go on as before: Axis
waits before it asks Hardcover anything again only when Hardcover doesn't
answer at all. When Hardcover's answer says that it doesn't take Axis's
sign-in, Axis renews the sign-in once, as it does when Hardcover's access
expires.

### How Axis matches a title

Axis first looks a file's title up as the file writes it, without a
series in brackets and without a publisher's label such as "A Novel". Only
when no book fits does Axis look the title up again without a last bracket
that only notes the edition. For example, Axis looks up "The Lanternwright
(with bonus short story The Copperfen Gate): A Novel" first as "The
Lanternwright (with bonus short story The Copperfen Gate)", and then as
"The Lanternwright". So a file named "Grey (Movie Tie-in Edition)" matches
the book of that name when Hardcover lists one, and "Grey" otherwise. A
file named "Grey" never matches "Grey (Movie Tie-in Edition)".

A note of the edition holds a word such as "bonus", "edition",
"unabridged", "tie-in", "illustrated", "anniversary" or "deluxe". A bracket
that starts with "with", "includes", "including", "plus" or "featuring" is
a note only when it names something that comes with the book, such as a
bonus story, an excerpt, a chapter or an afterword, so "(With Love)" stays.
These brackets also stay, because they can name another book:

- A sample, an excerpt or a preview, such as "(Sample)".
- An omnibus or a box set, such as "(Omnibus Edition)".
- A volume or a number, such as "(Part 2)", "(Deluxe Edition, Book Two)"
  or "(Deluxe Edition 2)". A year, as in "(2019 Edition)", and an
  anniversary, as in "(25th Anniversary Edition)", aren't numbers here.

When no book fits the title that way, Axis reads the file otherwise:

- **A series in front of the title.** "Saltmere 2 - Grey" and "Saltmere
  Trilogy: Grey" are looked up as "Grey".
- **The title and the author swapped.** A file that says it is "Ann
  Example" by "Grey" is looked up as "Grey" by Ann Example. Axis takes only
  a book with exactly that title by an author of exactly that name.
- **No author.** When the file says "Unknown" or nothing, Axis takes the
  author that the file's name gives beside the title, as in `008 Grey
  Harbor - Ann Example.epub`.
- **A title that is a number.** "1931" and "Nineteen Thirty-One" are the
  same title. When no book has the title as the file writes it, Axis looks
  up the other way of writing it too. A title that only contains a number,
  such as "Saltmere Two", stays as it is.

When the file's own words find no book, Axis reads the name of the file, in
one of these forms:

- `Ann Example - [SALTMERE 06] - Grey Harbor (v5.0).mobi`
- `[SALTMERE 06] - Grey Harbor.epub`
- `23. Grey Harbor by Ann Example.mobi`
- `Ann Example - Grey Harbor.epub` or `Grey Harbor - Ann Example.epub`
- `Grey Harbor - A Tale of Saltmere - Ann Example.epub`, as Axis names the
  file of a book with a subtitle
- `Ann Example - Stories - 1999 - Grey Harbor.epub`

The name never overrides what the file says of itself. Axis takes a book by
the file's name only when the book has exactly that title and that author,
and one of these is true:

- The file gives no title.
- The file gives only its series and number as its title, and its name gives
  the same ones, such as "Saltmere VI, The" beside `[SALTMERE, THE 06]`.

In every other case, Axis offers the book, and you choose. It also only
offers the book when the name has words that can mean another book, such as
"(Part 2)", "(Sample)" or `[SALTMERE 01-03]`.

The names of the folders come after the name of the file. A folder that
can't be a person's, such as `Top 100 Tales of the Sea`, `Ebooks 2019` or
`Fantasy Pack`, isn't an author.

Axis also offers, and never takes by itself, a book that comes close:

- **A slip in the title.** The titles differ by one or two letters, such as
  "Soulf of the Tide" and "Soul of the Tide", and the author is exactly the
  same. Axis doesn't do this for a title of fewer than eight letters, or
  when the numbers in the titles differ, such as "Saltmere 2" and "Saltmere
  3".
- **Two books in one file.** For a file titled "Grey & Lantern Hours", Axis
  offers the book "Grey / Lantern Hours". When the file's ISBN is that of
  "Grey" alone, Axis looks the two up together.

An ISBN that the file gives settles more: its book is the file's when one
of the two titles ends with the other after a series, as "Saltmere 7 -
Grey" does with "Grey", and when the author, misspelled inside the file, is
right in the file's name. A volume alone, such as "Book Two", settles
nothing.

An ISBN can also be that of a comic, a play or a study guide of the novel
that the file says it is, such as "Notes on Grey" for a file titled "Grey".
Axis then looks the novel up and offers it first, and you choose.

## The checklist on the dashboard

While the Books module is on and no library folder for books exists, the
dashboard card **Still needed before Axis can download** has the item **A
library folder for Books**. To add one, open **Media management**, then
**Storage**, open a disk, and add a library folder whose **What it holds**
is **Books** ([Add disks and library folders](02-add-disks-and-library-folders.md)).

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| **Books** is missing from **Media** | The Books module is off. | Switch it on under **System**, then **General**, then **Modules**. |
| "No books provider can answer now" | Axis can't use Open Library, for example because the module was switched off while the page was open. | Open **Book details**, which says why. |
| "Hardcover did not answer (...), so Open Library answered instead." | Hardcover refused, didn't answer in time, or Axis used the day's questions. | Open **Book details**, which says why. |
| "Hardcover sign-in is not available" | This build of Axis has no Hardcover client id, and none is set in **Settings**. | Set **Hardcover client id** in the **Books** card of **Settings**, or use a build that has one. |
| "Hardcover's answers cannot be read" in **Needs attention** | Three of Hardcover's answers in a row had a shape that Axis doesn't read. The notice gives the reason. Axis keeps the details it stored before and shows them. | Open **Book details** to read when and why. If the notice says that a newer version of Axis may be needed, update Axis. Otherwise, wait: the next answer that Axis can read ends the notice. |
| "Hardcover's answer about this file could not be read: ..." on a file of the import folder | Hardcover answered about the file, and Axis couldn't read the answer. | Nothing. Axis tries again later, as when Hardcover doesn't answer. |
| "Hardcover's answer about this file left out 2 books it could not read: ..." on a file of the import folder | Axis left books out of Hardcover's answer, and none of the books it could read fits the file. | Nothing. Axis tries again later. If the reason stays, the system log says why Axis left the books out. |
| "The sign-in was declined at Hardcover." | Someone declined Axis at Hardcover. | Start the sign-in again. |
| "... knows no book with the ISBN ..." | Open Library has no edition with that ISBN. | Check the digits, or search by the title or the author. |
| "Axis manages that book already." | The book is in Books, perhaps found by another edition's ISBN. | Follow **Open the book**. |
| A cover is missing | Neither provider has a cover for the book, Hardcover gave its cover at an address Axis does not take, or Axis could not fetch it yet. | Open the page again later. |
| An author's books are not all on the first page | A page holds one page of each of the provider's two searches. | Select **Next**, or a page number. |
| "There are no more results." | You opened a page after the last one. | Select **First**. |
| A book reads **Wanted** with "it has no library folder" | Axis searches for a book only once it has a library folder. | Choose one in the book's **Settings**, or add one under **Storage**. |
| "Not searched yet." under **Releases** | The scheduler hasn't reached the book yet. | Wait up to 15 minutes, or select **Search now**. |
| Every search finds nothing, at every indexer | None of the indexers that are switched on offers books: Axis asks only those whose capabilities list book categories. | Open **Indexers**, test each indexer, and add one that offers books. Or set up a [direct source](37-get-books-from-a-direct-source.md) or [IRC](38-get-books-from-irc.md). |
| Every release is refused | The profile takes none of them, or none is certainly the book. | Read each release's verdict under **Releases**. Try **Ebook, any format**, or grab one from a **Manual search**. |
| **Needs attention**: "Searched 20 times without an acceptable release" | An ebook is often posted once or not at all. | Run a **Manual search**, or change the format profile, which starts the count over. |
| A book stays **To import** | Its import waits: for example, **Read-only storage** is on, the disk is offline, or an earlier import of the book is blocked. | Open **Imports**, which says why it waits. Dismiss an earlier blocked import of the book. |
| **Needs attention**: "The import of ... is blocked: The file says it is ..." | The file says it's another book. | Open the import from the book's page. Select **Import anyway** if it's the book, otherwise **Dismiss this import**. |
| "The file is locked by DRM" | The release is a locked ebook. Axis put it on the book's blocklist and searches again. | Remove the download at its client, and dismiss the import. |
| An import is **Fake release** | The download held a program, a script or a shortcut. Axis put the release on the book's blocklist, asked the client to remove it with its files, and searches again. | Nothing. See [When the download holds a program](#when-the-download-holds-a-program). |
| "Axis cannot read the file within its bounds" or "The file is not what its name says" | The file is broken, cut short, or not an ebook. | Dismiss the import, block the release, and search again. |
| "A file is already at the book's name" | Another file holds the path where Axis would file the book. | Move that file away, then select **Retry this import** on the import's page. |
| "... is in the library folder ... and Axis could not record it as the book's file" | The file was placed, and recording it failed. The reason says why. | Put right what the reason names, then select **Retry this import**. Or dismiss the import, and the file stays in the library. |
| "The download holds 2 EPUB files" | The release is a pack, or holds the book twice. | Open the import and choose the book's file. The other files go with the download once the import is done: copy any other book that you want out of the download's folder first. |

## Verified

- The built-in format profiles following the languages of **Region and
  language** (the change `add-region-rule`) have run in tests only, with a
  made-up book whose file gives French: it is held while English is wanted,
  and imported when no language is wanted. The search's judgement, a
  followed author's works and a request's other languages read the same
  languages; they have not been tested with them one by one.
- Not run against the real Open Library from a running Axis. The shape of
  its answers (a search, a work, its people and editions, an edition by its
  ISBN, and a cover) was checked on 2026-12-15 with five requests, and the
  tests use made-up answers of that shape.
- Switching the module on and off, finding a book by ISBN, adding it,
  adding it a second time, a book that is not out yet, the pages for an
  administrator and for someone who is not one, the attribution, the
  Books section of **Media**, the header search's **Books** choice, and the
  checklist item are covered by the test suite, with a real database and a
  stand-in Open Library (`tests/test-books.c`, `tests/test-web-books.c`,
  `tests/test-meta-openlibrary.c`).
- A book's search, its ranking (EPUB before a retail MOBI), the refusal of
  a format the profile doesn't take, of a pack, of another book of the same
  author and of another author, the grab, the download that arrives, the
  scheduler's five a run, and the twentieth search are covered by the test
  suite, with a stand-in Newznab indexer that offers a book search and a
  stand-in download client (`tests/test-books.c`). The reading of release
  names is covered by `tests/test-release.c` and its fuzz target, and the
  indexers' book searches by `tests/test-indexer-newznab.c`,
  `tests/test-indexer-sites.c` and `tests/test-indexer-cardigann.c`.
- The import of a book is covered by the test suite on 2026-12-16, with
  made-up EPUB and MOBI files, a real database and a real disk
  (`tests/test-books.c`): the right book filed at
  `Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub`
  and **In library**, a file that says it's another book blocked and then
  imported anyway, a file locked by DRM blocked with its release on the
  blocklist and a search queued, a ZIP that inflates past its bound and an
  entity blocked as unreadable, a name that is taken left as it was, a
  MOBI file that the scheduler doesn't search past, an ISBN with an X
  inside 13 characters left out, a placed file whose record is refused
  blocked with its path and then recorded by a retry, a file linked to the
  book while the import ran blocking it, languages that Axis doesn't know
  taken as not stated, and a run taken up after a crash keeping the stored
  SHA-256 (on 2026-12-16). The notice of a blocked import, its link to the
  book's page and the book's **Import** line are covered by
  `tests/test-web-books.c`. The readers of EPUB, MOBI and PDF
  are covered by `tests/test-book-file.c` and three fuzz targets, run for
  60 seconds each. A PDF locked in the cross-reference stream that its last
  `startxref` points to, more than 64 KiB from either end, is covered by
  `tests/test-book-file.c` and a seed of `fuzz-book-pdf` (on 2026-12-23).
- Not run against a real indexer or a real download client, and not run
  with a real ebook. The **Releases** card, the **Blocklist** card, the
  manual search of a book and the import's page of a book are not covered
  by a test of the pages.
- A search by a made-up author's name with 25 books, over two pages, at
  Open Library and at Hardcover, and a cover from Hardcover's image host,
  are covered by the test suite with stand-ins
  (`tests/test-meta-hardcover.c`).
- Hardcover's answers with a book, an edition or a series place of another
  shape, a question that no longer fits, an error of Hardcover's own, the
  notice after three answers in a row and the **Hardcover** card are
  covered by the test suite on 2026-12-21 with a stand-in Hardcover
  (`tests/test-meta-hardcover.c` and its fuzz target), and so are a search
  answer with a book left out, an error that refuses Axis's sign-in, and a
  followed series whose book's series place was left out
  (`tests/test-web-books.c`). A title with a note of its edition is covered
  by `tests/test-identify-books.c` and `tests/test-meta-hardcover.c`, and
  the import folder's reason by `tests/test-books-import-folder.c`.
- The name of a file as the source of its book, titles that are numbers,
  folders that aren't an author's, slips in a title, two books in one file
  and the ISBN of a study guide are covered by the same three programs on
  2026-12-23, with made-up names and a stand-in Hardcover. Not run against
  the real Hardcover, or with real files.
- That the contact address is not sent to the host of a cover behind Open
  Library's redirect, and that a token that Hardcover repeats in an error is
  blanked out, are covered by the test suite on 2026-12-23
  (`tests/test-http.c`, `tests/test-meta-hardcover.c`), not against the real
  services.
- A title whose article a list writes after it, and two works of one title
  by one author (no search takes the release, and a manual search's **Grab
  this one** and its confirmation page say why), are covered by the test
  suite on 2026-12-23 with made-up names (`tests/test-books.c`,
  `tests/test-web-books-sources.c`). A live search of a real IRC channel
  showed both. Not run against a real indexer.
- Not tried in a browser.
- Not run against the real Hardcover. The sign-in, the renewal of its
  access, the questions and their limits follow Hardcover's documentation,
  and the tests use a stand-in Hardcover with made-up answers of the shape
  the documentation shows (`tests/test-meta-hardcover.c`). Each thing Axis
  takes as given about Hardcover is listed in
  `src/meta/axis-meta-hardcover-assumed.h`, among them that its covers are
  on `assets.hardcover.app`, which its documentation does not say.
