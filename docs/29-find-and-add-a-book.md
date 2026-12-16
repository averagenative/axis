# Find and add a book

This page shows you how to switch the Books module on, find an ebook by its
title, its author or an ISBN, and add it to the list of books that Axis
looks after. It also shows you how to sign Axis in to Hardcover, which
knows the series a book belongs to and its place in them. The example
books are "The Saltmere Ledger" and "The Copperfen Gate" by Ann Example.
Allow about 10 minutes, and 5 more for Hardcover.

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

Optional: a Hardcover account, to sign Axis in to Hardcover. Axis then
also reaches `api.hardcover.app`, and `assets.hardcover.app` for covers.
Without a sign-in, Open Library gives everything, and nothing is sent to
Hardcover.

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
page doesn't list them.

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
- A book that Hardcover has no cover for gets Open Library's: when you add
  it, Axis asks Open Library for the book by one of its ISBNs, and the page
  names both, Hardcover for the details and Open Library for the cover. A
  cover that Open Library gave a book stays, even when Hardcover has one
  too.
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

   The results come a page at a time. Select **Next page** to see more,
   to the last page the provider has, and **Previous page**, or from the
   third page **First page**, to go back. A search by an author's name lists all of the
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
**Wanted**, with the reason: Axis has no file of it, and this version keeps
the list of books and does not search for them or download them yet.

A book is the work, not one edition. Its page lists the **Editions** that
the details provider knows, with their ISBNs. Axis keeps them to recognize
a file of the book later. It never looks for one edition. A book that
Hardcover and Open Library both know is one book in Axis.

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

A book with no library folder says **None yet** in **Library folder**. For
an administrator, the line links to **Settings** on the same page when a
library folder for books exists, and to **Storage** when none exists yet.

To stop managing a book, tick **Yes, remove it from Books** in **Remove**,
and select **Remove**. Axis keeps the book's details, and **History** keeps
its name.

**History** lists every book added, changed and removed, the latest first,
with the account that did it.

## See where the details come from

Open **System**, then **Sources**, then **Book details**. The page says:

- Which provider gives the details of books: Hardcover while Axis is
  signed in to it, and Open Library otherwise. Open Library gives the
  cover of a book that Hardcover has none for.
- Whether Axis is signed in to Hardcover, since when, and how many of the
  day's questions it used.
- Whether Hardcover's answers could not be read, and when.
- Whether a contact address for Open Library is set.

Every page that shows a book's details or cover names the provider that
gave them.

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
| "Hardcover's answers cannot be read" in **Needs attention** | Hardcover answered in a shape that this version of Axis doesn't read. Axis keeps the details it stored before and shows them. | Update Axis. |
| "The sign-in was declined at Hardcover." | Someone declined Axis at Hardcover. | Start the sign-in again. |
| "... knows no book with the ISBN ..." | Open Library has no edition with that ISBN. | Check the digits, or search by the title or the author. |
| "Axis manages that book already." | The book is in Books, perhaps found by another edition's ISBN. | Follow **Open the book**. |
| A cover is missing | Neither provider has a cover for the book, Hardcover gave its cover at an address Axis does not take, or Axis could not fetch it yet. | Open the page again later. |
| An author's books are not all on the first page | A page holds one page of each of the provider's two searches. | Select **Next page**. |
| "There are no more results." | You opened a page after the last one. | Select **First page**. |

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
- A search by a made-up author's name with 25 books, over two pages, at
  Open Library and at Hardcover, and a cover from Hardcover's image host,
  are covered by the test suite with stand-ins
  (`tests/test-meta-hardcover.c`).
- Not tried in a browser.
- Not run against the real Hardcover. The sign-in, the renewal of its
  access, the questions and their limits follow Hardcover's documentation,
  and the tests use a stand-in Hardcover with made-up answers of the shape
  the documentation shows (`tests/test-meta-hardcover.c`). Each thing Axis
  takes as given about Hardcover is listed in
  `src/meta/axis-meta-hardcover-assumed.h`, among them that its covers are
  on `assets.hardcover.app`, which its documentation does not say.
