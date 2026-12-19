# Follow a book series

This page shows you how to follow a book series, so that Axis adds each
book of the series that it doesn't manage yet, now and whenever Hardcover
lists a new one. It also shows you why Axis leaves a book of the series out,
how the daily refresh shares Hardcover's questions with your own searches,
and how to stop following. The example series is "Saltmere Cycle" by Ann
Example. Allow about 10 minutes.

Following adds books to **Books** as **Add** does, each with the follow's
format profile and library folder. Axis then searches for each book, as for
any book that you add. Following never changes a book that Axis already
manages, and never deletes a file.

Movies and TV differ: a series of TV is added on its own page, with its
seasons (see [Add a series](07-add-a-series.md)), and there is no collection
of movies to follow. To follow every new book of an author instead of a
series, see [Follow an author](36-follow-an-author.md).

## Before you begin

You need:

- An administrator account. Only administrators can follow a series, read
  it again, or stop following it. Everyone who can see **Books** can see the
  **Series** page.
- The Books module switched on, under **System**, then **General**, then
  **Modules**. See [Find and download a book](29-find-and-download-a-book.md).
- Axis signed in to Hardcover. Open Library doesn't list the books of a
  series, so Axis follows a series only through Hardcover. See
  [Sign Axis in to Hardcover](29-find-and-download-a-book.md#sign-axis-in-to-hardcover).
- A book of the series in **Books**, found while Axis was signed in to
  Hardcover, so that Axis knows the series. Its page has a **Series** line,
  such as "Saltmere Cycle, book 1".
- A **Books** library folder, if you want Axis to search for the books at
  once. The books can wait without one. See
  [Add disks and library folders](02-add-disks-and-library-folders.md).

## Follow a series

1. Open **Media**, then **Books**, then a book of the series, such as "The
   Saltmere Ledger".
2. In **About this book**, find the **Follow** line. It names each series
   of the book, such as "The series Saltmere Cycle". Select
   **Follow this series**.

   You can also open **Media**, then **Books**, then **Series**. The
   **Series of your books** card lists the series of the books that Axis
   manages, with **Follow this series** beside each.

3. On the page **Follow the series Saltmere Cycle**, choose:
   - **Format profile of the books it adds**: the profile that each book
     gets, such as **Ebook, EPUB first**.
   - **Library folder of the books it adds**: the Books folder where Axis
     files them, or **None yet**.
   - **Only main books**: ticked by default. See
     [Which books Axis adds](#which-books-axis-adds).
4. Select **Follow this series**.

Axis asks Hardcover for the series' books, adds each one that it takes, and
opens the **Series** page at the follow. The follow's card lists every book
of the series with its place, its state, and why Axis didn't take it. For
example:

| Place | Book | State | Why it is not taken |
| --- | --- | --- | --- |
| 1 | The Saltmere Ledger (2019) | Wanted | |
| 1-3 | Saltmere Cycle Omnibus (2022) | Not taken | A compilation of books 1-3, not a main book of the series. |
| 2 | The Brinewater Oath (2020) | Wanted | |
| 2.5 | A Saltmere Interlude (2020) | Not taken | Its place is 2.5, between the series' main books, so it is not one of them. |
| 3 | The Copperfen Gate (2021) | Wanted | |

A book that the follow added says so on its page, in the **Added by** line:
"The follow of the series Saltmere Cycle". Its history says "Added by the
follow of the series Saltmere Cycle."

## Which books Axis adds

With **Only main books** ticked, Axis adds each main book of the series
that it doesn't manage yet. A main book:

- has a whole number in the series, such as 1, 2 or 3;
- isn't a compilation, such as an omnibus or a box set;
- isn't a part of a book published on its own;
- is the first book at its place, when Hardcover lists two at one place.

Untick **Only main books** to add every book of the series, novellas such
as 2.5 and compilations too.

Axis never adds a book twice, and never changes a book that it manages:

- A book that Axis already manages is listed with its state, and keeps its
  profile, folder and **Monitored** setting.
- A book that you remove from **Books** isn't added again by the follow.
- A book that you stop monitoring stays stopped.

A book whose first publication is after today is added as **Not out yet**.
Axis searches for it once it's out.

## When Hardcover lists a new book

Axis reads each followed series again once a day. When Hardcover lists a
new main book, such as "The Saltmere Reckoning", book 4, Axis adds it with
the follow's profile and folder.

To read a series again at once, select **Read it again now** on its card.

To change how often Axis reads the followed series and authors, set **Read
each followed series and author again every** in the **Books** card under
**System**, then **General**, then **Settings**. The default is a day; the
shortest is 6 hours.

### How the refresh shares Hardcover's questions

Hardcover answers each account at most 5,000 questions a day on its free
plan. Reading a series is one question. The refresh of followed series and
authors asks at most **Hardcover questions a day for followed series and
authors** (2,000 by default) of them a day, counted from midnight UTC, so
that your own searches and adds keep the rest. The **Series** page says how
many the refresh asked today.

When the refresh has used its share, the series that are left wait, and
Axis reads them after midnight UTC. Your own searches, adds, follows and
**Read it again now** still ask Hardcover until the day's 5,000 are used.

Axis counts the refresh's share in its memory. A restart of Axis starts that
count again.

### When Hardcover no longer lists a book

A book that Hardcover takes out of the series stays in **Books**. The
series' card says "Hardcover no longer lists it here", and the book's page
says "Hardcover no longer lists it in the series Saltmere Cycle; it stays in
Books."

### When a read fails

When Axis can't read a followed series at Hardcover, it tries again after a
quarter of the refresh's interval, at least an hour later. The card's
**Problem** line says what went wrong. After three failed reads in a row,
**Needs attention** says "The followed series Saltmere Cycle could not be
read at Hardcover 3 times in a row", with what Hardcover answered, and links
to the follow's card. The notice ends at the next good read. See
[See what needs your attention](19-see-what-needs-your-attention.md).

## Stop following a series

1. Open **Media**, then **Books**, then **Series**.
2. In the series' card, choose what happens to its books:
   - Leave **Also remove the books it added that have no file** unticked
     to keep every book that the follow added.
   - Tick it to also remove each book that the follow added and that has
     nothing anywhere: no file in a Books folder, none in a Calibre library,
     none handed over, and no download under way. The other books stay.
3. Select **Stop following**.

Nothing on a disk is deleted either way. A book that you added yourself,
or that Axis managed before the follow, always stays. The history of
**Books** records the follow and its end.

## Troubleshooting

| What you see | Cause | What to do |
| --- | --- | --- |
| The book's page has no **Follow** line | The book has no series that Hardcover gave, or you aren't an administrator. A book that Open Library found first keeps Open Library's details. | Sign Axis in to Hardcover, then add a book of the series that **Find** shows from Hardcover. |
| "Hardcover does not know this series by a key, so it cannot be followed." | Axis knows the series only from Open Library. | Sign Axis in to Hardcover, and find a book of the series again. |
| "Following needs Axis signed in to Hardcover" on the **Series** page | Axis isn't signed in to Hardcover. Nothing new is added. | [Sign Axis in to Hardcover](29-find-and-download-a-book.md#sign-axis-in-to-hardcover). |
| "You follow this series already." | The series has a follow. | Open its card on the **Series** page. |
| A novella or an omnibus isn't added | **Only main books** is ticked. | Stop following, and follow again with **Only main books** unticked. The books stay. |
| A new book is listed at Hardcover but not added | The refresh hasn't read the series yet, or has used its share for the day. | Select **Read it again now**. |
| A book that you removed isn't added back | Axis never adds again a book that you removed. | Add it from **Add**. |

## What Axis doesn't do yet

- **Send to Kindle when it arrives** on a followed series isn't built.
- A follow's format profile and library folder can't be changed. Stop
  following and follow again: the books stay.
- A series that only Open Library knows can't be followed.

## Verified

- Following a series of four from a book's page and the **Series** page,
  the novella and the omnibus left out with their reasons, a series
  followed once, a viewer refused, the follow's books on their pages, and
  **Stop following** with **Also remove the books it added that have no
  file** are covered by the test suite, with a real database and a stand-in
  Hardcover that answers made-up series (`tests/test-web-books.c`,
  `/books/series/four`).
- A fourth book listed later and added as **Not out yet**, its history, no
  book added twice, a removed book not added again, a stopped book left
  stopped, a book no longer listed kept, and the notice after three failed
  reads are covered by `/books/series/published-later`.
- The refresh's share of Hardcover's day, the series that wait for the next
  day, and a person's search still answered are covered by
  `/meta/hardcover/refresh-share-spent` (`tests/test-meta-hardcover.c`).
- Not run against the real Hardcover, and not tried in a browser.
