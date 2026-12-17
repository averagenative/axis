# Read or download a book

This page shows you how to read a book in your browser, on Axis's own
pages, and how to download a book's file to read it in another program or
on a reader. It also shows an administrator how to let a user do both, and
explains what the reader shows of a book and what it leaves out. The
example book is "The Saltmere Ledger" by Ann Example. Allow about 5
minutes.

Axis shows the text and the pictures of an EPUB or a KEPUB, a chapter at a
time, cut into pages. It keeps your place in each book for you alone. A
PDF, a MOBI, an AZW or an AZW3 is offered for download only. Axis
downloads a book's file as it is: it converts nothing.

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

The **Download** button is the only way to read a PDF, a MOBI, an AZW or
an AZW3 from Axis. The **Read** card says so, for example "This book is a
PDF. Download it to read it."

Only the people who may read a book may download it: an administrator, and
a user with **May read and send books** on.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| The book's page has no **Read** card. | You are a user without **May read and send books**, the book has no file yet, or its file is in an ingest folder. | Ask an administrator to allow it under **Users**, or wait for the book's file. |
| "You may not read or download books: an administrator can allow it under Users." | The switch is off for your account. | Ask an administrator to turn it on. |
| "Axis cannot show this book: ..." on the **Read** card | Axis can't read the book's file: for example, it is locked by DRM, or it isn't a whole EPUB. | Download the file and read it in another program, if it can. |
| "Axis cannot show this chapter: ..." | That one chapter breaks a rule of the reader: for example, it isn't written in UTF-8, or it is larger than the reader takes. | Click **Next** for the next chapter, or download the book. |
| "Axis is busy showing other pages. Try again in a moment." | Axis builds two pages at a time, and more people are reading than it can serve now. | Wait a few seconds and reload the page. |
| "Too many files being sent" | Axis sends at most eight files at once, books and videos together. | Wait a few seconds and try again. |
| "The disk is not there" | The disk that holds the book's file is offline. | Try again when the disk is back. See [Add disks and library folders](02-add-disks-and-library-folders.md). |

## Verified

- No browser was used. The reader's pages, the pictures and **Download**
  were checked by the test programs `test-web-books-read` and
  `test-book-read`, which read the answers as HTML and as headers. How the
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
  named for both because it will allow both.
