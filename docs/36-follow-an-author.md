# Follow an author

This page shows you how to follow an author, so that Axis adds each new
book of theirs as Hardcover lists it. You can take only new books, or first
review every book of theirs and choose which ones Axis adds. It also shows
you why Axis leaves a book out, and how to stop following. The example
author is Ann Example. Allow about 10 minutes.

Following adds books to **Books** as **Add** does, each with the follow's
format profile and library folder. Axis then searches for each book, as for
any book that you add. Following never changes a book that Axis already
manages, and never deletes a file.

Movies and TV have no people to follow. To follow one series of books
instead, see [Follow a book series](35-follow-a-book-series.md).

## Before you begin

You need:

- An administrator account. Only administrators can follow an author, read
  the follow again, or stop following. Everyone who can see **Books** can see
  the **Authors** page.
- The Books module switched on, under **System**, then **General**, then
  **Modules**. See [Find and download a book](29-find-and-download-a-book.md).
- Axis signed in to Hardcover. Open Library doesn't list an author's books
  for Axis, so Axis follows an author only through Hardcover. See
  [Sign Axis in to Hardcover](29-find-and-download-a-book.md#sign-axis-in-to-hardcover).
- A book of the author in **Books**, found while Axis was signed in to
  Hardcover, so that Axis knows the author.

## Choose only new books or all books

When you follow an author, you choose one of these:

- **Only new books**: Axis adds nothing now. It adds each book of the
  author first published from today on, as Hardcover lists it.
- **All books**: Axis first lists every book of the author that Hardcover
  knows, with the ones it would leave out unticked and the reason beside
  each. It adds only the books that you leave ticked. After that, it adds
  each new book, as **Only new books** does.

## Follow an author with only new books

1. Open **Media**, then **Books**, then a book of the author, such as "The
   Saltmere Ledger".
2. In **About this book**, find the **Follow** line, such as "The author Ann
   Example". Select **Follow this author**.

   You can also open **Media**, then **Books**, then **Authors**. The
   **Authors of your books** card lists the authors of the books that Axis
   manages, with **Follow this author** beside each.

3. On the page **Follow the author Ann Example**, choose the **Format
   profile of the books it adds** and the **Library folder of the books it
   adds**.
4. Select **Only new books**, then **Follow this author**.

Axis asks Hardcover for the author's books, notes them, and adds none. The
follow's own page opens. When Hardcover lists a new book of hers, such as
"The Saltmere Reckoning", first published in 2090, the next refresh adds it
as **Not out yet**. Its page says "The follow of the author Ann Example" in
its **Added by** line, with a link to the follow's page.

A book that Hardcover lists only after you follow, but that was first
published before that day, isn't added. The follow's card counts these as
earlier books.

A book that Hardcover lists without a date yet, or with only the year of
the day you followed, waits for its date. The card says **Waiting for its
date**. Axis adds it once Hardcover dates it on or after the day you
followed.

## Follow an author with all books

1. Open the page **Follow the author Ann Example**, as in steps 1 and 2
   above, and choose the format profile and the library folder.
2. Select **All books**, then **Follow this author**.

   Axis lists every book of hers that Hardcover knows, the newest first.
   Nothing is added yet. Each book that Axis would leave out is unticked,
   with the reason beside it. For example:

   | Add | Book | First published | Why it is unticked |
   | --- | --- | --- | --- |
   | Unticked | Das Saltmere-Kontobuch | 2020 | Its editions are in German, while most of Ann Example's books are in English: it is likely a translation. |
   | Unticked | Saltmere Cycle Omnibus | 2022 | A compilation, such as a box set or an omnibus. |
   | Ticked | The Copperfen Gate | 2021 | |
   | Unticked | Summary of The Saltmere Ledger | 2019 | Its title says it is a summary of a book or a guide to one. |
   | Can't be ticked | The Saltmere Ledger | 2019 | Axis manages it already. |

3. Tick or untick the books as you want. You can tick a book that Axis
   unticked. A book that Axis already manages can't be ticked.
4. Select **Follow and add the ticked books**.

Axis keeps the follow with your list, then adds the ticked books. A book
that you left unticked isn't added later; the card says **Left unticked**.
After that, Axis adds each new book of hers, as **Only new books** does.

If a ticked book can't be added at once, Axis says "Followed, but not all
of its books could be added yet". It adds exactly the books that you
ticked at the next read of the follow, or when you select **Read it again
now**, without asking Hardcover for the list again.

## Why Axis leaves a book out

Axis leaves out a book of the author, and says why, when:

- Axis manages it already.
- It's already in your library: in a Calibre library that Axis reads, or a
  file that Axis recognized in a Books folder. See
  [Recognize the books you already have](34-recognize-the-books-you-already-have.md).
- It's a compilation, such as a box set or an omnibus, or a part of a book
  published on its own.
- Its title says that it's a summary of a book or a guide to one.
- Its language isn't one that you want. When the format profile names
  languages, Axis takes those. When it names none, Axis takes the author's
  own language: the one that most of the author's books are in. A book
  whose editions are all in another language is likely a translation.
- You removed it from **Books**, or it has the same title and author as a
  book that Axis manages or one that you removed.

Axis takes a book whose language Hardcover doesn't say. Axis counts only
the books that the author wrote, not the ones they translated or wrote a
foreword for.

Axis never adds a book twice, and never changes a book that it manages. A
book that you remove from **Books** isn't added again by any follow, and a
book that you stop monitoring stays stopped. A book left out for a reason
that can change, such as its language, is weighed again at each read.

## When Hardcover lists a new book

Axis reads each followed author again once a day, as it reads followed
series. To read the author again at once, select **Read it again now** on
the follow's card. Reading an author is one question to Hardcover for each
100 of their books.

The refresh keeps to its share of Hardcover's day, and a failed read is said
on the card and, after three in a row, in **Needs attention**, as for a
series. When Hardcover lists no book of the author any more, though it
listed some before, the read fails and changes nothing, and the problem says
that Hardcover may have merged the author into another. See
[How the refresh shares Hardcover's questions](35-follow-a-book-series.md#how-the-refresh-shares-hardcovers-questions)
and [When a read fails](35-follow-a-book-series.md#when-a-read-fails).

## Stop following an author

1. Open **Media**, then **Books**, then **Authors**.
2. In the author's card, leave **Also remove the books it added that have
   no file** unticked to keep every book that the follow added, or tick it
   to remove each one that has nothing anywhere: no file of it in any
   state, none in a Calibre library, none handed over, and no download,
   search or import under way. A book that another follow also lists
   stays.
3. Select **Stop following**.

Nothing on a disk is deleted either way.

## Troubleshooting

| What you see | Cause | What to do |
| --- | --- | --- |
| "Hardcover does not know this author by a key, so they cannot be followed." | Axis knows the author only from Open Library. | Sign Axis in to Hardcover, and add a book of the author that **Find** shows from Hardcover. |
| "Following needs Axis signed in to Hardcover" on the **Authors** page | Axis isn't signed in to Hardcover. Nothing new is added. | [Sign Axis in to Hardcover](29-find-and-download-a-book.md#sign-axis-in-to-hardcover). |
| A book in the author's own language is unticked as a translation | Most of the author's books that Hardcover knows are in another language. | Tick it in the list, or add it from **Add**. |
| "A book ticked is not one of the author's that the list showed." | The list was changed after Axis made it, or is too old. | Start the follow again from the author's book. |
| An old book of the author isn't added | **Only new books** adds only books first published from the day you followed. | Add it from **Add**. |
| "Hardcover lists no book of the author Ann Example now, though it listed some before. It may have merged the author into another" | Hardcover lists no book under the author's key. | Find a book of the author again. If Hardcover now lists it under another author, follow that author and stop following this one. |

## What Axis doesn't do yet

- **Send to Kindle when it arrives** on a followed author isn't built.
- A follow's format profile, library folder and choice of books can't be
  changed. Stop following and follow again: the books stay.
- Axis reads at most 1,000 books of an author. For an author with more,
  the list is cut, and Axis marks no book as no longer listed by it.
- An author whom only Open Library knows can't be followed.

## Verified

- Following Ann Example with **Only new books** from the **Authors** page,
  nothing added at once, a book listed later and added, and an older book
  listed later left out, are covered by the test suite, with a real
  database and a stand-in Hardcover that answers made-up books
  (`tests/test-web-books.c`, `/books/author/only-new`).
- **All books** reviewed: the list with the German translation, the omnibus
  and the summary unticked with their reasons, the managed book that can't
  be ticked, nothing added before you confirm, a book the list didn't show
  refused, a viewer refused, and only the ticked books added, are covered
  by `/web/books/author-all-reviewed`.
- A start cut short and finished with exactly the ticked books is covered
  by `/books/follow/start-cut-short`. A book listed with no date that waits
  for it and is added once dated is covered by
  `/books/follow/weighed-again`. An author with no book any more read as a
  failed read that changes nothing is covered by
  `/books/follow/failed-reads`. A list cut at 1,000 books, or by a page
  answered twice, read as not whole is covered by
  `/meta/hardcover/author-list-cut` (`tests/test-meta-hardcover.c`).
- Not run against the real Hardcover, and not tried in a browser.
