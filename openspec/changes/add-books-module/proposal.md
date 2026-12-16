# Add a Books module

## Why

Axis finds, downloads and files movies and series. Books are the next media type on the roadmap (`openspec/project.md`, "New modules"). Today a person who wants ebooks runs a separate book downloader beside Axis, with its own search, its own sources and its own idea of what is already in the library. The owner decided on 2026-12-15 what the first version of a Books module holds:

1. **Ebooks only.** Audiobooks are a later step. The design must not make them hard, and they are out of scope here.
2. **Two kinds of source.** Usenet and torrents, through the indexers and download clients that Axis already has. And direct-download sources that Axis talks to itself, not through another application.
3. **Three things to follow.** A single book; a book series, including books published later; and an author, with all their books or only new ones.
4. **Two places a finished book goes, set for each library folder.** An ingest folder that a library application watches (the first connector is Calibre-Web-Automated), or a book folder that Axis keeps itself, filed as Author/Title.

The project's standing rules hold for books as for films: Axis never replaces a file with a "better" one by itself, one copy of a title is the norm, nothing is kept seeding after import by default, a notice names its one thing and links to where it can be acted on, page names are plain, and Axis is built for containers.

Books differ from films in ways that reach into shared code. A book is one work with many editions, translations and formats. Its quality is a file format and a language, not a resolution. It has no running time. It is identified best from the metadata inside the file and from an ISBN, and only weakly from a file name. Its release names follow "Author - Title" forms that the release parser does not read. And a direct source is fetched by Axis itself, which no module does today except the YouTube downloader. `design.md` lists each place where shared code assumes video, with what books need instead.

## What Changes

The change is built in eight stages: stages 1 to 7, and stage 2b, which the owner added on 2026-12-15 right after the hand-over (it is numbered 2b so that the later stages keep their numbers). Each stage ends in something the owner can use on their own system, and each is one pull request or a few. Nothing is on until an administrator switches the Books module on.

- **Stage 1: one book from Usenet or torrents into a book folder.** A Books module, off by default. Works, editions, authors and series from Hardcover, which an administrator signs Axis in to, with Open Library, which needs no account, for ISBN lookups, covers and a search while Hardcover is not signed in (see "Decisions for the owner" in `design.md`). An administrator finds a book by title, author or ISBN and adds it with a format profile and a Books library folder. Axis searches the indexers in their book categories, reads each release name with a new reader for book names, ranks the acceptable releases by the profile (formats in order, languages, size), sends the best to a download client and follows it. The import opens the file, checks its embedded title, author, language and ISBN against the book, refuses a file locked by DRM, and files it as `Author/Title/Title - Author.epub`. Pages: All, Wanted, History, a book's page, the Add form and Format profiles. Notices link to the book's page.
- **Stage 2: hand a book to Calibre-Web-Automated.** A Books library folder can be an ingest folder. The form of a Books library folder says plainly which of two kinds the folder is, a folder Axis keeps itself (filed as Author/Title) or an ingest folder that a library application watches, and what follows from each. The import writes a checked file into the volume's work area and renames it into the folder in one step, as Calibre-Web-Automated asks, and records the hand-over. Axis then watches that the application takes the file, and says so on the book's page. The book's state is "Handed over", and a file left untaken is a notice.
- **Stage 2b: a book in a person's hands.** A book that Axis keeps in its own folder can leave Axis for a person to read. A **Download** button on the book's page, for administrators, and in stage 7 for the household members who may make requests. **Send to Kindle**: each person keeps their own device addresses, and Axis mails the book to one of them; both ways of sending are there from the start, an SMTP server (server, port, user, and a password kept as a secret setting) and a Gmail sign-in (Google's OAuth for sending mail, its refresh token a secret setting, its client set up as the Hardcover one was), with the size limits checked before a send and the note that the sender address must be approved at Amazon. **Reading in the browser**: plain chapter pages that Axis makes from the EPUB on the server, cleaned to a strict allowlist, with the book's images served through Axis, each person's place kept, no script, and the content security policy unchanged. This stage brings Axis's first mail client and its first reader. Each needs its own design pass before any code is written, and that design is reviewed by someone who did not write it.
- **Stage 3: books you already have.** Axis identifies the books in a Books folder from their embedded metadata and ISBNs, and reads what Calibre-Web-Automated's library holds without writing to it. A book that is already there is neither searched for nor handed over again. Two files of one work are listed on the Duplicates page.
- **Stage 4: series.** A person follows a series. Axis adds its books in order and adds a book that the provider lists later. A book can belong to several series, and the page shows each with the book's position.
- **Stage 5: authors.** A person follows an author, with all their books (from a list the person reviews first) or only books published from now on. Axis adds a new book when the provider lists it, in the languages of the profile.
- **Stage 6: direct sources.** A direct source is a definition that tells Axis how to search a site and fetch a file over HTTPS, with its terms, its limits and whether it permits automated clients. Axis fetches through a built-in download client of its own, under the source's rate limits, and the import is the same as for any download. No direct source is switched on by default. Which definitions, if any, the project ships is the owner's decision; `design.md` lays out the candidates and what each permits.
- **Stage 7: requests for books.** A person who may make requests asks for a single book in Axis's pages and in the request portal, under a quota of their own, and an administrator approves it as a film or a series is approved.

What stays out:

- Audiobooks, comics, magazines and newspapers. The data model leaves room for audiobooks (a format family, a narrator, files of many parts), and no table names "ebook" where "book" serves.
- Conversion between formats by Axis. When the library application converts (Calibre-Web-Automated does), it does so after the hand-over. Axis never runs a converter on a book.
- Replacing a book's file with a better format or edition by itself. A person can still replace one from a manual search.
- Editing a book's metadata or cover inside the file, and renaming or reorganising a library that Axis did not file.
- Writing to a Calibre library, its database or its folders, by any route but the ingest folder.
- A client for IRC, Soulseek or any other protocol. Direct sources are HTTPS only.
- Discover lists for books.
- Requests for a whole series or an author.
- An OPDS catalogue that Axis serves to reading applications. It was offered with stage 2b and not chosen; it is out of scope for now. (Stage 3 reads Calibre-Web's OPDS catalogue; that is a different thing.)
- E-mail of any other kind. The mail client of stage 2b sends a book to a person's device when that person asks, and nothing else: e-mail notices stay out, as `openspec/project.md` says.

## Capabilities

### New Capabilities

- `books`: the Books module: a book as a work with editions as evidence; adding and following a book, a series or an author; a book's state and why; format profiles; matching and pacing a book's search; checking a finished book from inside and filing it, or handing it to an ingest folder and watching it taken; downloading a book, sending it to a Kindle and reading it in the browser (stage 2b, whose requirements its design pass writes); books already on disk and in the library application; direct sources and their limits; and the module's notices and rights.

### Modified Capabilities

- `metadata`: Hardcover and Open Library as providers of books, Hardcover's sign-in and limits, both providers' keys on each record, and their attribution.
- `indexers`: a book search (`t=book` where an indexer offers it, else a text search) in each source's book categories; book results kept for books and left out of every film and episode search.
- `release-parsing`: a reader of book release names (authors, title, series and number, format, language, retail, pack, summary).
- `downloaders`: a built-in client for direct sources, driven as the YouTube kind is, and the preferred kind of source as an ordered list of three.
- `requests`: a request for a single book.
- `web-shell`: Books as a media type under Media.

## Impact

- **Database.** One migration for each stage that needs one, each only adding tables, columns and wider check constraints, safe on a live database (outline in `design.md`, "Migrations").
- **Daemon.** A new module, `src/modules/books/`, registered in `src/axisd/main.c` after the TV module, with its acquire, import and identification owners. New code in `src/meta/` (the kind `book`, its tables and the two providers), `src/release/` (the book name reader), `src/indexer/` (the book search and categories), `src/download/` (the direct client), `src/import/` (a third kind of run beside films and series, and the hand-over), `src/identify/` (books on disk), and readers of EPUB, MOBI, AZW3 and PDF metadata with their fuzz targets. `src/requests/` and `clients/portal/` learn a third kind in stage 7.
- **Shared code made less video-shaped.** The places in shared code that assume a film or an episode (listed in `design.md`, "Where shared code assumes video") ask the owner's hooks instead. Each such change keeps the movies' and the series' behaviour and their tests.
- **Settings.** `books.*` (the Hardcover sign-in, the contact for Open Library, the default languages, the pace of searches, the refresh of follows and its share of the provider's budget, the wait for a hand-over, and in stage 2b the way of sending mail with its SMTP password or Gmail refresh token as secret settings), and each direct source's own settings.
- **Outbound traffic.** Two new providers and, in stage 6, direct sources, all through `src/core/axis-http.c` with the outbound binding. Stage 2b adds the first traffic that is not HTTP, mail to an SMTP server, and the Gmail API; its design pass says how both keep to the outbound binding.
- **Review.** The import writes into a library and into an ingest folder, stage 2b sends mail with a person's credentials and shows a book's own content inside Axis's pages, a direct source fetches files from the internet, and the requests reach the portal API, so stages 1, 2, 2b, 6 and 7 are reviewed by someone who did not write them before they are merged. Stage 2b's design is also reviewed before its code is written.
- **Decisions for the owner.** Six questions, each with a recommendation, end `design.md`: which provider leads, how Axis signs in to Hardcover, which direct sources the project ships, which stage comes second, how Axis learns what Calibre-Web-Automated holds, and what following an author with all books does.
- **User guide.** A page for each stage, as the stage lands.
- **Known limits.** Each stage adds its limits to `openspec/project.md`. The ones known before any code is written are in `design.md`.
