# Find and add a book

This page shows you how to switch the Books module on, find an ebook by its
title, its author or an ISBN, and add it to the list of books that Axis
looks after. The example book is "The Saltmere Ledger" by Ann Example.
Allow about 10 minutes.

This version of Axis keeps the list of books you want. It does not search
for books or download them yet: a book you add reads **Wanted** and waits.
Searching, downloading and filing books come in later versions.

## Before you begin

You need:

- An administrator account. Only administrators can switch the module on
  and add, change or remove a book. Everyone who can sign in can see the
  books and their states.
- Axis able to reach `openlibrary.org` and `covers.openlibrary.org`. Open
  Library gives the details and the covers of books, and its covers come
  from the Internet Archive (`archive.org`). Open Library needs no account
  and no key.

A library folder for books is optional for now. A book can wait without
one, and Axis needs one before it files books in a later version.

## Switch the Books module on

1. Open **System**, then **General**, then **Modules**.
2. Switch **Books** on.

**Media** now has a **Books** section with the pages **All**, **Wanted**
and **History**, and **Format profiles** for administrators. The search box
at the top of every page gets a **Books** choice in **Search in**.

While the module is off, Axis asks Open Library nothing, and the books you
added stay with their history until you switch it on again.

## Give Open Library a contact address

Open Library asks the applications that use it to say who to contact. With
a contact address, Axis asks Open Library up to three times a second.
Without one, Axis asks at most once a second, so a search can take a few
seconds longer.

1. Open **System**, then **General**, then **Settings**.
2. In the **Books** card, type an email address of yours in **Contact
   address for Open Library**, such as `books@example.com`.
3. Select **Save**.

Axis sends the address with each request to Open Library, and to no one
else.

## Find and add a book

1. Open **Media**, then **Books**, then **All**, and select **Add a book**.
2. In **Title, author or ISBN**, type `The Saltmere Ledger`, the author's
   name, or an ISBN such as `978-0-00-000001-9`, and select **Find**.

   An ISBN can have hyphens or none, and can be an ISBN-10 or an ISBN-13.
   An ISBN finds the book that the edition belongs to.

3. Above the results, choose:

   - **Format profile**: which files of the book Axis would take, and which
     first. **Ebook, EPUB first** takes EPUB, then AZW3, then MOBI.
     **Ebook, any format** also takes PDF and a release that names no
     format.
   - **Library folder**: a library folder for books, or **None yet**. With
     exactly one library folder for books, Axis chooses it for you.
   - **Monitored**: whether Axis looks for the book. It is ticked by
     default.

4. On the card of "The Saltmere Ledger", select **Add**.

The book's page opens and says "Added to Books." Its state reads
**Wanted**, with the reason: Axis has no file of it, and this version keeps
the list of books and does not search for them or download them yet.

A book is the work, not one edition. Its page lists the **Editions** that
Open Library knows, with their ISBNs. Axis keeps them to recognize a file
of the book later. It never looks for one edition.

If the book is in Books already, its card says **In Books: open it**
instead of **Add**, and adding it again is refused with a link to it.

You can also find a book with the search box at the top of any page:
choose **Books** in **Search in**. An administrator sees **Add to Books** on
the card of a book that Axis doesn't manage yet.

## Read a book's state

Each book has one state, worked out from what Axis knows of it:

| State | What it means |
| --- | --- |
| **Wanted** | Axis has no file of the book. This version does not search for it yet. |
| **Not out yet** | The book is first published on a day in the future. The reason gives the day, the month or the year, as precisely as Open Library knows it. Nothing is searched for it before then. |
| **Not monitored** | An administrator stopped it. Axis does not look for it. |

**All** has a tab for each state. **Wanted** lists the wanted books, each
with its reason. The dashboard counts the books in each state.

## Change or remove a book

1. Open the book's page.
2. In **Settings**, change the **Format profile**, the **Library folder**,
   or **Monitored**, and select **Save**.

To stop managing a book, tick **Yes, remove it from Books** in **Remove**,
and select **Remove**. Axis keeps the book's details, and **History** keeps
its name.

**History** lists every book added, changed and removed, the latest first,
with the account that did it.

## See where the details come from

Open **System**, then **Sources**, then **Book details**. The page says:

- That Open Library gives the details and covers of books.
- That Hardcover sign-in is not available yet. Hardcover knows series and
  their order, which Open Library doesn't always know. A later version lets
  an administrator sign in to Hardcover here.
- Whether a contact address for Open Library is set.

Every page that shows a book's details or cover names Open Library.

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
| "... knows no book with the ISBN ..." | Open Library has no edition with that ISBN. | Check the digits, or search by the title or the author. |
| "Axis manages that book already." | The book is in Books, perhaps found by another edition's ISBN. | Follow **Open the book**. |
| A cover is missing | Open Library has no cover for the book, or Axis could not fetch it yet. | Open the page again later. |

## Verified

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
- Not tried in a browser.
- Hardcover is not built yet.
