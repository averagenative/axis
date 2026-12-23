# Get books from a direct source

This page shows you how to let Axis search a site for your books and fetch
the files from it itself, with no indexer and no download client between.
Such a site is a direct source. Axis comes with three that you can install,
and you can install others from a file:

| Source | What it has | What you give Axis first |
| --- | --- | --- |
| [Project Gutenberg](#set-up-project-gutenberg) | Older books, free, in many languages, whose copyright has ended in the United States. | An email address of yours, which Axis sends to the site. |
| [Standard Ebooks](#set-up-standard-ebooks) | New editions of older books, free, in English, whose copyright has ended in the United States. | Nothing. |
| [Library Genesis](#set-up-library-genesis) | Books that its users upload, most of them under copyright. | The address of the site that you use. |

The page also shows you how to read what a source is doing, and what to do when
one stops answering. The example book is "The Saltmere Ledger" by Ann Example.
Allow about 10 minutes.

Every direct source is off until you switch it on. Your indexers and
download clients work as before: a direct source is asked after them, and
its releases are weighed with theirs.

> **Caution:** What a site's terms and the law where you live allow you to
> take from it is yours to answer for. Axis shows you what a source's terms
> say of programs, and doesn't decide it for you. Most books on Library
> Genesis are under copyright, and courts in several countries have acted
> against it. The books of Project Gutenberg and Standard Ebooks are free of
> copyright in the United States. In another country a book can still be under
> copyright, and it's yours to check.

A channel of an IRC network is a direct source too, built into Axis, with a
page of its own: [Get books from IRC](38-get-books-from-irc.md).

Movies and TV have no direct sources. See
[Connect indexers and download clients](03-connect-indexers-and-download-clients.md)
for those, and [Download a video from YouTube](17-download-from-youtube.md)
for single videos.

## Before you begin

You need:

- An administrator account. Only administrators see **Book sources**.
- The Books module switched on, a library folder for Books, and a book in
  **Books**. See [Find and download a book](29-find-and-download-a-book.md).
- A disk that Axis can write to. Axis fetches a file into its own work folder,
  `.axis-work`, on the disk of your **Downloads** folder, or on the disk of the
  book's library folder when you have no **Downloads** folder. See
  [Add disks and library folders](02-add-disks-and-library-folders.md).
- **Read-only storage** switched off in **Settings**.
- For Library Genesis: the address of the site that you use. Axis has none,
  because the site's addresses change, and Axis doesn't look for one.
- For Project Gutenberg: an email address at which the site can reach you.

## Set up Project Gutenberg

Project Gutenberg's website is for people, and the site blocks the internet
address of a program that behaves otherwise. Its terms make an exception for
programs that use its catalog feed: they must say in each request what they
are and how to reach the person who runs them, and ask for one page of results
for each search. Axis does both, and fetches the files from
`gutenberg.pglaf.org`, one of the mirrors that the site lists. Read the site's
[terms of use](https://www.gutenberg.org/policy/terms_of_use.html).

1. Give Axis a contact address:

   1. Open **System**, then **General**, then **Settings**.
   2. In the **Books** card, type an email address of yours in **Contact
      address for book services that ask for one**, such as
      `books@example.com`.
   3. Select **Save**.

   > **Note:** Axis sends this address to `www.gutenberg.org` with each search,
   > and to no other host of the source. Axis also sends it to Open Library,
   > whether a direct source is on or not. See
   > [Give book services a contact address](29-find-and-download-a-book.md#give-book-services-a-contact-address).

2. Open **Media**, then **Books**, then **Book sources**.
3. In the **Project Gutenberg** card, read what it is and what its terms say.
   Then select **Install Project Gutenberg**.
4. Read **Your contact address** on the card, which says which address goes to
   which host. Then select **Switch Project Gutenberg on**.

   The card says "Switched on by" your name, and when.

Without a contact address, Axis doesn't let you switch the source on, and the
card links to the setting. If you empty the setting later, the source stays on,
Axis asks it nothing, and its card says why.

### The language of a book from Project Gutenberg

Project Gutenberg has books in many languages, and its list of results doesn't
say which language a book is in. Axis doesn't guess. When your format profile
takes English alone:

- Axis takes a release of Project Gutenberg that has the book's title and
  author, because nothing says that it's in another language.
- Axis reads the language in the file before it files the book. A file in
  English is imported. A file in another language is never filed by itself: its
  import is blocked, and the import's page says "its language (fr) is not one
  its format profile takes (en)".
- Axis then waits for you, and doesn't look for another release of the book
  meanwhile. Dismiss the import, block the release on the book's page, and
  search again. See
  [When the file says it's another book](29-find-and-download-a-book.md#when-the-file-says-its-another-book).

This happens with a book whose title is the same in two languages, such as a
title that is a person's name.

## Set up Standard Ebooks

1. Open **Media**, then **Books**, then **Book sources**.
2. In the **Standard Ebooks** card, read what it is and what its pages say.
   Then select **Install Standard Ebooks**.
3. Tick **Switch Standard Ebooks on, although its terms do not say whether
   programs such as Axis are permitted**, and select **Switch Standard Ebooks
   on**.

Axis asks Standard Ebooks for its public search page and for the file, and for
nothing else. It doesn't use the feeds that the site keeps for its paying
members.

## Set up Library Genesis

1. Open **Media**, then **Books**, then **Book sources**.
2. In the **Library Genesis** card, read what it is and what its terms say.
   Then select **Install Library Genesis**.

   The source is installed and off. Its card says "Its host is not set."

3. Find the host. Library Genesis is several sites, and Axis reads one kind
   of them:

   1. Open the site that you use in your browser, and search it for any
      book.
   2. Look at the address of the results. When it has `/index.php?req=` in
      it, Axis can read the site.
   3. Copy the address, or the part between `https://` and the next slash,
      such as `books.example.org`.

   If you don't know an address, or yours stopped working, select
   **open-slum.org** on the card. That page isn't part of Axis. It lists the
   addresses of several libraries, and shows which of them answer now. Use one
   under Library Genesis that it shows as **UP**. Axis can't use one that it
   marks **PROTECTED**, because that one only answers a browser. Beware of
   sites that only look like Library Genesis.

4. Enter it in **Host**, and select **Save the host**. When you paste a whole
   address, Axis leaves out the `https://` and what follows the name, and the
   page says which name it saved.
5. Tick **Switch Library Genesis on, although its terms do not say whether
   programs such as Axis are permitted**, and select **Switch Library Genesis
   on**.

   The card says "Switched on by" your name, and when.

## Search a source

Open the page of a book that is **Wanted**, such as "The Saltmere Ledger", and
select **Manual search**.

Axis asks each source that is on. Its releases are in the list with those of
your indexers, **From** the source's name, and named like this: `Ann Example -
The Saltmere Ledger (2019) [en] (epub) [axis-library-genesis 0123abcd]`. A name
has a year and a language only when the source states them.

From now on the scheduler asks the source for each wanted book, as it asks
your indexers.

## What Axis sends, and what it checks

For each book that it searches for, Axis sends:

| Source | What Axis sends for a search |
| --- | --- |
| Project Gutenberg | The first author, the title, and your contact address. |
| Standard Ebooks | The title. |
| Library Genesis | The first author, the title, and an ISBN. |

It says that it's Axis, and never that it's a browser. It sends no cookie and no
account. Your contact address goes to the hosts that a source's card names, and
never to a host that a source's answer leads to.

When a release of the source is the best one that the book's format profile
accepts, Axis fetches the file:

1. For Library Genesis, it opens the source's download page for the file. For
   the other two, it knows the file's address from the search.
2. It fetches the file. Library Genesis keeps its files on another server,
   whose name changes. Axis asks that server for the one file, and tells it
   nothing else. The files of Project Gutenberg come from its mirror, which
   isn't told your contact address.
3. It checks the file before it keeps it. The file must begin as a book's
   file does, and must have the checksum that the source listed. A file that
   isn't the one listed is deleted, and its release goes on the book's
   blocklist. Project Gutenberg and Standard Ebooks list no checksum and no
   size, so for them the import's checks decide.
4. It imports the file as any download: Axis reads it from inside, checks
   that it's the book, and files it. See
   [How Axis checks and files a book](29-find-and-download-a-book.md#how-axis-checks-and-files-a-book).

**Activity**, then **Downloads**, lists the fetch under **Direct sources**
while it runs.

Every connection is over HTTPS. When you tie Axis to a VPN's interface, a
direct source is asked through it, or not at all. See
[Send Axis's connections through a VPN](22-send-axis-traffic-through-a-vpn.md).

## Choose when a direct source is used first

Axis weighs a release by its format and language first. Between two that the
format profile ranks equal, **Prefer book releases from** decides: in
**System**, then **General**, then **Settings**, in the **Books** card, choose
the order of **Usenet**, **Torrent** and **Direct**.

## Read a source's card

| On the card | What it tells you |
| --- | --- |
| **On**, **Off** | Whether Axis asks it. |
| **On, and not asked now** | It's on, and Axis isn't asking it for now. The card says why, and from when it asks again. |
| **Terms** | What its terms say of programs such as Axis, with a link to them when it has a page of them. |
| **Your contact address** | For a source that asks programs for one: the address that Axis sends, and to which host. The card of a source that asks for none doesn't have this line. |
| **Searches**, **Files** | How often Axis asked it today, and the most it asks in a day and a minute. A day begins at 00:00 UTC. A search can be more than one request, which the card says: Library Genesis is asked twice for each book, by its author and title, and by its ISBN, and that counts as one search. |
| **Wait** | How long Axis leaves between two requests. |
| **Its last refusal** | What went wrong last, and when. It stays after the source answers again. |
| **Installed** | Which version of the source's definition is installed, by whom, and when. |

To ask a source less often, open **Its limits** on its card. You can set
lower limits than the source's definition, and not higher ones.

A source that takes a key has a field for it, and a link to the page where
you find yours. Axis never shows a key again after you save it. If the source
gives the key back, such as in the address of a file or in a title, Axis
blanks it out of everything it keeps and logs, and leaves a listed file whose
details hold it out of the list.

## Install a source from a file

A direct source is described by a definition: a YAML file that says which
hosts Axis may ask, how the source is searched, how a file is fetched, what
its terms say, and how often it may be asked. Axis reads it as data, and runs
nothing in it. The definitions of Prowlarr and Jackett have another form, and
go under **Indexers**. For the form of this one, see
[Definitions of direct sources](CONTRIBUTING-definitions.md#definitions-of-direct-sources).

1. On **Book sources**, go to **Install a source from a file**.
2. Choose the file, and select **Install the definition**. The source is
   installed, and off.
3. Read what its card says of its terms. Set its host and its key when it asks
   for them, then switch it on.

A file with the id of a source that is installed replaces its definition.
When the new one says something else, Axis switches the source off, because
its terms may have changed. An id can't begin with `axis.`, which is kept for
sources that are built into Axis, or with `axis-`, which is kept for the
definitions that come with Axis. To try a changed copy of one of those, give
it another id. The definition that comes with Axis itself installs from its
card, as before.

When a new version of Axis comes with a newer definition of a source that you
installed, the card says so, and has a button that installs it.

## Switch a source off, or remove it

- To stop asking a source, select **Switch Library Genesis off** on its card.
  Its host, its key and its limits stay.
- To forget it, open **Remove it** on its card, tick **Remove Library Genesis
  for good**, and select **Remove this source**.

Either way, a file that is on its way is given up: its download fails, Axis
searches for its book again, and the release goes on no blocklist. A file that
has arrived is imported as ever, and the books that you have stay.

## Troubleshooting

| What you see | Why | What to do |
| --- | --- | --- |
| "Its host is not set." | Axis has no default host for the source, because its addresses change. | [Find the host](#set-up-library-genesis), and save it. |
| "Project Gutenberg asks programs for a contact address, and none is set." | The site blocks a program that doesn't say how to reach the person who runs it, so Axis asks it nothing without an address. | Select **Set the contact address in Settings** on the card, and type an email address of yours. |
| "Project Gutenberg answered 403." | The site refused the request. It blocks an internet address that it takes for an automated tool. | Open the site in a browser on the same network. If it says that your address is blocked, switch the source off, and do what the site says. Otherwise do nothing: Axis leaves the source alone for an hour. |
| A book's import is blocked: "its language (fr) is not one its format profile takes (en)" | The source didn't say which language the book is in, and the file does. | See [The language of a book from Project Gutenberg](#the-language-of-a-book-from-project-gutenberg). |
| "books.example.org does not answer as Library Genesis does, and may be parked or seized. Set another host for it." | The host answered with a page that isn't the source's: its owner lost it, a court took it, or it's another kind of site. | Open the host in your browser. If the site moved, find its new host with the link beside **Host**, and save it. If it works there, its address must have `/index.php?req=` in it after a search. |
| "Library Genesis answered with a browser challenge, which Axis does not pass." | The host asks its visitors to prove that they use a browser. Axis never passes such a challenge, and no setting makes it. | Use a host of the source that doesn't ask, or switch the source off. |
| "Library Genesis could not be reached: ..." | The host is down, slow, or your provider blocks it. | Nothing: Axis tries again after an hour, or after 10 minutes when it was too slow. If it stays so, look on the page that the card links to beside **Host** whether the host answers others, and set another one. |
| "Library Genesis asked Axis to wait" | The source asked for a pause. | Nothing. Axis asks again when the time is up. |
| "Library Genesis has given its 25 files of the day" | Axis reached the most files that it fetches from the source in a day. | Nothing. The book waits, and Axis searches for it again when the day ends, at 00:00 UTC. Another indexer's release is taken meanwhile if there is one. |
| A book's release says "it waits: ..." | The source can't give the file now, or gave an error for it a while ago. | Nothing. The text says from when Axis tries again. Once the source is asked again, **Grab this one** in a **Manual search** tries without waiting for the day to end. |
| "Library Genesis sent Axis to files7.example.net for the file, which could not be reached: ..." | The host that you set answered, and sent Axis to another server for the file, which is down, slow or refused. The server isn't one that you set, and its name changes. | Nothing, and don't change the host. Axis tries again after an hour, and gives up on the release after three such failures within a week. |
| "Library Genesis does not have the file.", "Standard Ebooks does not have the file (it answered 404)." | The source lists the release, and has no such file. At Project Gutenberg this can be a book that is an audio recording. At Standard Ebooks it can be a book that is listed before it's made. | Nothing. The release goes on the book's blocklist, and Axis takes the next best. |
| "The file the source gave is not the one it listed." | The file didn't have the checksum that the source listed. Axis deleted it. | Nothing. The release is on the book's blocklist, and Axis takes the next best. |
| "The outbound interface tun0 is down: nothing is sent to Library Genesis until it is back." | Axis is tied to a VPN that is down. | Bring the VPN up. |
| The source is never asked | It's off, it rests after a failure, or its searches of the day are used up. | Read its card, which says which. |

When a source answers with a challenge, when its host doesn't answer as it
does, or when it refuses its key, **Needs attention** has a notice that names it
and links to its card. The notice goes when the source answers again, or when
you set another host, switch it off or remove it. When its files or searches of
the day are used up, there is a notice only while a book waits for it.

Axis leaves a source that failed alone for an hour, for 10 minutes when it was
only too slow to answer, or for as long as the source asked. It never takes a
wrong answer for "nothing found".

## What Axis doesn't do yet

- Axis fetches the EPUB alone from Project Gutenberg and Standard Ebooks, and not
  their other formats.
- Axis learns the language of a book from Project Gutenberg only from the file.
- Project Gutenberg says that it retires the feed that Axis reads in 2027. A
  later version of Axis has to read the new one.
- Axis reads one kind of Library Genesis site, the one whose search is at
  `/index.php?req=`.
- Axis never passes a browser challenge or a captcha, and uses no other
  program for it.
- Axis doesn't tell you by a notice when a source can't be reached at all. Its
  card says so.
- A direct source gives ebooks only: comics, articles, magazines and audiobooks
  are left out.

## Verified

- Standard Ebooks: three pages of its public search were read by hand on
  2026-12-23, one of them a search that finds nothing, and its definition
  reads them. No file was fetched.
- Project Gutenberg: nothing was asked of it, by Axis or by hand. Its
  definition is written from what its pages and its public software say, read
  on 2026-12-23. An answer of its search and the name of a file on its mirror
  weren't seen.
- Their searches, their files, a file that isn't there, a file in another
  language, and the contact address (not set, set, taken away, and never sent
  to another host or by another source) are covered by the test suite with
  made-up answers on stand-in servers
  (`tests/test-books-sources.c`, `/books/sources/gutenberg`,
  `/books/sources/standard-ebooks` and `/books/sources/contact`), and their cards
  by `tests/test-web-books-sources.c`.
- Not run against a real Library Genesis from a running Axis. On 2026-12-22 one of
  its sites was asked by hand for a search, an empty search, a search with the
  ISBNs of two editions beside a title, a search with a series before a title,
  a download page, the link on it, which answered with a redirect to another
  server, and the download page of a file that the site doesn't have. No file
  was fetched. The definition is written from those answers. A row of five
  cells, which other programs' notes tell of, wasn't seen.
- Installing the source, a host that isn't set, the confirmation, switching it
  on and off, a key that is never shown, limits, a file that is refused, removing
  a source, and a user who isn't an administrator are covered by the test suite,
  with a real database (`tests/test-web-books-sources.c`).
- A key that the source gives back, in the host of a file's address, in a
  redirect, or in a title, is covered by the test suite with made-up pages
  (`tests/test-books-sources.c`, `/books/sources/key/given-back`).
- A search, a download page and a redirect to a second server, with the file kept
  only when its checksum is the one listed, are covered by the test suite with
  made-up pages of the same shape
  (`tests/test-books-sources.c`, `/books/sources/libgen-own-pages`), as are an
  empty download page, a challenge, a host that isn't the source's, the daily
  limits, and their notices.
- What is wrong with a file, and whose fault it is, is covered by
  `tests/test-download-direct.c`.
- Not tried in a browser.
