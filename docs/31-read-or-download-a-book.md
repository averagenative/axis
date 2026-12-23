# Read or download a book

This page shows you how to read a book in your browser, on Axis's own
pages, and how to download a book's file to read it in another program or
on a reader. It also shows an administrator how to let a user do both, and
explains what the reader shows of a book and what it leaves out. The
example book is "The Saltmere Ledger" by Ann Example. Allow about 5
minutes.

Axis shows the text and the pictures of an EPUB or a KEPUB, a chapter at a
time, cut into pages. It keeps your place in each book for you alone. A
MOBI, an AZW or an AZW3 is shown through an EPUB copy that Axis makes of
it: see [Read a MOBI, AZW or AZW3 book](#read-a-mobi-azw-or-azw3-book). A
PDF is offered for download only. Axis downloads a book's file as it is,
and never changes it.

## Before you begin

You need:

- The Books module switched on, and the book in Axis with its file. See
  [Find and download a book](29-find-and-download-a-book.md).
- The book's file in a library folder that Axis keeps. A book that Axis
  handed to an ingest folder has no file in Axis to read or download: you
  read it in the program that took it. See
  [Hand books to Calibre-Web-Automated](30-hand-books-to-calibre-web-automated.md).
- An administrator account, or a user account that an administrator
  allowed to read and send books. A requester account can't read or
  download books.

## Let a user read and download books

An administrator always may read and download books. A user may only while
the switch **May read and send books** is on for that user. The switch is
off for every user until an administrator turns it on.

1. Sign in as an administrator.
2. Open **System**, then **Access and network**, then **Users**. While the
   Books module is on, each user's row says whether the user may read and
   send books.
3. In the user's row, click **Allow reading and sending books**.

The change takes effect at the user's next page. To take it back, click
**Stop reading and sending books** in the same row. The switch shows only
for users, and only while the Books module is on. When you change a user's
role and change it back, the switch keeps its state.

## Read a book in the browser

1. Open **Media**, then **Books**, and open "The Saltmere Ledger".
2. On the book's page, find the **Read** card, and click
   **Start reading**. When you read the book before, the button is
   **Continue reading**, and it opens the page where you stopped.
3. Read the page. Under and above the text are the reader's buttons:
   - **Next** opens the next page, or the first page of the next chapter.
   - **Previous** opens the page before, or the last page of the chapter
     before.
   - **Contents** opens the book's table of contents.
   - **Page 2 of 5** says where you are in the chapter.

The **Contents** page lists the book's chapters as the book names them,
with a button to start reading or to continue. A link inside the book, to
another chapter or to a place in a chapter, opens the right page at that
place.

Axis keeps your place in each book: the last page that you opened from
Axis's own pages. Another person's place in the same book is theirs, and
you don't see it. A page opened from a link on another site doesn't move
your place. When the book's file changes, for example when the book is
downloaded again, your place starts again at the beginning, and the
**Contents** page says so.

## Read a MOBI, AZW or AZW3 book

The reader shows EPUB only. For a book whose file is a MOBI, an AZW or an
AZW3 (the MOBI family), Axis makes an EPUB copy and shows the copy. The
book's own file stays as it arrived: Axis never replaces or changes it,
and the copy is a second file of Axis's own.

The copy keeps the book's text, its headings, its pictures and its table
of contents. It drops the book's styles and fonts, so formatting that the
book carried only in its styles, such as a centered line or a small-caps
heading, is lost. The reader drops them anyway.

### Where the copy is kept

Axis keeps each copy in a hidden folder named `.axis-converted` at the top
of the disk that holds the book's file, for example
`/media/disk1/.axis-converted` for a book under `/media/disk1/books`. The
copy is not in the book's own folder. Axis names the copy by numbers of
its own, so open it through Axis, not from the folder. A copy takes about
as much room as the book's file.

### When the copy is made

1. Axis files the book, as
   [Find and download a book](29-find-and-download-a-book.md) shows.
2. In the background, Axis makes the EPUB copy. A book usually takes less
   than a second. Until the copy is ready, the **Read** card says
   "This book is a MOBI file. Axis reads it through an EPUB copy that it
   makes; until then, download it to read it."
3. When the copy is ready, the **Read** card offers **Start reading**,
   **Download the file** and **Download as EPUB (made by Axis)**, and says
   when Axis made the copy.

When you open **Contents** before the copy is ready, Axis puts this book's
copy ahead of the others, and the page says "Axis is making an EPUB copy
of this book, for reading and sending." Reload the page after a few
seconds.

**Download as EPUB (made by Axis)** saves the copy under the name
`<Title> - <Author>.epub`, for example
`The Saltmere Ledger - Ann Example.epub`. **Download the file** saves the
book's own file, as for any book.

### What Axis converts and what it doesn't

- Axis converts a MOBI, an AZW or an AZW3 that it keeps in a library
  folder. It converts nothing else: no PDF, nothing to MOBI or AZW3, and no
  book handed to an ingest folder.
- Axis never removes DRM. A file locked by DRM gets no copy, and its page
  says "This file is locked by DRM, and Axis does not convert it."
  Download the file and read it in the program that it was sold for.
- A print replica isn't converted. The page says "Axis does not convert
  this kind of MOBI file (such as a print replica)."
- A KFX file isn't filed as a book, so it isn't converted either.
- A file named `.prc` is filed as a MOBI, and converted, when it's a
  Mobipocket book inside. Axis doesn't take any other `.prc` file.
- The **Never converted** choice of the **Keep list** doesn't hold back
  the EPUB copy: Axis makes a copy of a book on the list too, because the
  book's own file stays as it is. See
  [Filter, delay and protect](27-filter-delay-and-protect.md).

### When Axis uses the copy

Axis checks at each page, picture and download that the copy still
matches the book's file:

- The book's file is still there. When its disk is offline or a scan
  can't find the file, Axis doesn't offer the copy, and the **Contents**
  page says "The book's file cannot be found on Disk one right now. Axis
  offers the EPUB copy only while the file is there." The copy stays for
  when the file is back.
- The book's file is the one that Axis converted. When the file changes on
  the disk, Axis reads it again. When its content is the same, for example
  after a backup tool copied it back, Axis goes on using the copy. When
  its content differs, Axis doesn't use the copy again, and makes a new
  one.
- The copy is still there and whole. When someone removes the copy or
  replaces it, Axis makes the copy again, and the page says "Axis is
  making the EPUB copy again."

Axis makes a copy again too when a newer Axis comes with a newer
converter. Until the new copy is ready, you read the old one. When the new
copy is ready, your place in the book starts again at the beginning, and a
page that you had open goes to **Contents**, which says "Axis made the
EPUB copy of this book again since that page was shown, so the place in it
starts again."

### Settings for the EPUB copies

An administrator finds these settings in the **Books** card under
**System**, then **General**, then **Settings**:

| Setting | Default | What it does |
| --- | --- | --- |
| **Make an EPUB copy of each MOBI, AZW and AZW3 book** | On | Off: Axis makes a copy only when someone opens **Contents** of the book, or when an administrator clicks **Make an EPUB copy** on the book's page. |
| **EPUB copies made again per hour** | 20 | When a newer Axis has a newer converter, how many copies it makes again in an hour, in the background. A copy that someone waits for goes first. |
| **Folder of the book converter's programs** | `/usr/lib/axis/helpers` | Where the converter's two programs are. The image installs them there; change it only for an installation of your own. |

The converter is two helper programs, `axis-book-convert` and
`axis-book-normalise`, which run in the same sandbox as Axis's other
helper programs, with no network. **System**, then **Health**, then
**Helper programs** shows their versions, when each last passed its
self-test, and the notice and licence of libmobi, the library that reads
the MOBI file.

### When a copy can't be made

Some problems are the book's: the file is locked, broken, or too large for
the converter. Axis then makes no copy, says why on the book's page, and
tries again only when a newer Axis comes with a newer converter. An
administrator can click **Try the EPUB copy again** on the book's page.

Other problems are Axis's, and Axis waits and tries again by itself:

- Axis runs read-only, or the disk is mounted read-only. The page says
  "Disk one is read-only, so Axis cannot keep an EPUB copy there."
- The disk is short of room. The page says "There is not enough room on
  Disk one to convert the book."
- The converter's programs don't run or don't pass their self-test. The
  page says "Axis's converter is not working; an administrator has a
  notice."

When the converter stops on the same book three times, for example
because it took too long or ran out of memory, Axis gives up on that book
and the administrators get a notice that names the book and links to its
page. When the converter doesn't run at all, the administrators get one
notice, **Open Helper programs**, until it works again. See
[See what needs your attention](19-see-what-needs-your-attention.md).

Sending a copy to a Kindle isn't in Axis yet.

## What the reader shows and what it leaves out

A book is a file that someone else made, so Axis never copies a book's own
markup into its pages. It reads each chapter and builds the page again
from a fixed list of the elements of text: headings, paragraphs, emphasis,
lists, quotations, tables, code, line breaks, and pictures. Axis's own
style shows the text in one column, in the theme that you chose.

The reader shows:

- The book's text, its headings, lists, quotations and tables. A wide
  table scrolls inside the column.
- Pictures in JPEG, PNG, GIF and WebP. Axis checks each picture's first
  bytes and its size before it sends it.
- A cover drawn as an SVG that holds one picture, as that picture.

The reader leaves out, or shows in their place a short note in italics:

- The book's styles, fonts, colors and layout.
- Scripts, forms, frames, embedded objects, sound and video. The text
  inside them stays when there is any.
- Drawings in SVG and formulas in MathML.
- Pictures past the page's limit: after 100 pictures, or 200 million
  pixels, on one page, a picture is shown as its description.
- An animated picture of more than 1,000 frames, or one that is too large,
  is shown as its description. So is a picture with a frame that is larger
  than the picture says it is.

A link to a page outside the book is not a link in the reader. Its text
stays, followed by the address in brackets, for example
`[https://www.example.org/ledger]`, so that you can copy the address and
decide whether to open it. The address always reads from left to right, and
nothing in the book's text can turn it around.

A book laid out page by page, such as a picture book, shows its text and
pictures in one column, and the **Contents** page says that it may read
better downloaded.

## Download a book

On the book's page, in the **Read** card, click **Download**. Your browser
saves the book's file as it is, under the name that it has on the disk,
for example `The Saltmere Ledger.epub`.

The **Download** button is the only way to read a PDF from Axis. The
**Read** card says so: "This book is a PDF. Download it to read it." For a
MOBI, an AZW or an AZW3 with an EPUB copy, the card has two buttons:
**Download the file** for the book's own file, and
**Download as EPUB (made by Axis)** for the copy.

Only the people who may read a book may download it: an administrator, and
a user with **May read and send books** on.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| The book's page has no **Read** card. | You are a user without **May read and send books**, the book has no file yet, or its file is in an ingest folder. | Ask an administrator to allow it under **Users**, or wait for the book's file. |
| "You may not read or download books: an administrator can allow it under Users." | The switch is off for your account. | Ask an administrator to turn it on. |
| "Axis cannot show this book: ..." on the **Read** card | Axis can't read the book's file: for example, it is locked by DRM, or it isn't a whole EPUB. | Download the file and read it in another program, if it can. |
| "Axis cannot show this book: Axis cannot open its file now" | The user that Axis runs as may not read the file or its folder, or the disk gives an error. | Let that user read the file and its folder, or check the disk. Then open the page again. |
| A MOBI, AZW or AZW3 book has no **Start reading** | Axis hasn't made its EPUB copy yet, or couldn't. The **Read** card says which. | Open **Contents** to put the copy first, and reload after a few seconds. When the card says why the copy can't be made, download the file. |
| "This file is locked by DRM, and Axis does not convert it." | The book's file is locked. Axis never removes DRM. | Download the file and read it in the program that it was sold for. |
| "Axis's converter is not working; an administrator has a notice." | The converter's programs are missing, aren't of this Axis, or don't pass their self-test. | An administrator opens **System**, then **Health**, then **Helper programs**, and reads the **The book converter** card. |
| "Disk one is read-only, so Axis cannot keep an EPUB copy there." | **Read-only storage** is on, or the disk is mounted read-only. | Switch **Read-only storage** off, or mount the disk read-write. Axis then makes the copy. |
| "Axis cannot show this chapter: ..." | That one chapter breaks a rule of the reader: for example, it isn't written in UTF-8, or it is larger than the reader takes. | Click **Next** for the next chapter, or download the book. |
| "Axis is busy showing other pages. Try again in a moment." | Axis builds two pages at a time, and more people are reading than it can serve now. | Wait a few seconds and reload the page. |
| "Too many files being sent" | Axis sends at most eight files at once, books and videos together. | Wait a few seconds and try again. |
| "The disk is not there" | The disk that holds the book's file is offline. | Try again when the disk is back. See [Add disks and library folders](02-add-disks-and-library-folders.md). |

## Verified

- No browser was used. The reader's pages, the pictures and **Download**
  were checked by the test programs `test-web-books-read` and
  `test-book-read`, which read the answers as HTML and as headers.
- The EPUB copy was checked by the test programs `test-books-convert`,
  `test-web-books-read`, `test-book-convert` and `test-book-normalise`, on
  made-up MOBI files, with the real converter in its sandbox: the copy
  made and placed, the reader and **Download as EPUB** reading it, a copy
  removed or replaced by a link made again, a disk offline, a restart in
  each step of a conversion, and the notices. No real book was converted
  for this page. How the
  pages look in a browser, the column and the theme, a wide table that
  scrolls, pictures that load as you scroll, and the file that a browser
  saves are not seen.
- The rebuild of a chapter, the table of contents and the check of a
  picture were run for 60 seconds each under a fuzzer, with hostile
  chapters, contents and pictures as seeds.
- The switch **May read and send books** on the **Users** page, and the
  user's next page that sees it, were checked by the test program
  `test-web-auth`.
- Sending a book to a Kindle by e-mail isn't in Axis yet: the switch is
  named for both because it will allow both. When it is built, it sends a
  MOBI, AZW or AZW3 book's EPUB copy.
