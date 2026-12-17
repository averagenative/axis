# Design: a Books module

## Context

What exists today, read from the code at `3c1496a` (1.0.1):

- **A module is a row of a static table.** `AxisModuleInfo` (`src/core/axis-module.h`) holds the id, the name, start and stop hooks, job handlers and schedules, routes, navigation entries, settings, flags (`AXIS_MODULE_DISABLED_BY_DEFAULT`) and the modules it depends on. `src/axisd/main.c` registers the shared layers first, then identification, movies (`axis_movies_get_module()`), TV, requests, Discover, the Radarr and Sonarr migration and YouTube, each handed the layers it uses (`axis_movies_new(pool, settings, meta, indexers, downloads, storage, quality)`, then `axis_movies_set_import()` and `axis_movies_set_identify()`).
- **What movies supplies, file by file** (`src/modules/movies/`, listed in `axis-movies-private.h`): `axis-movies.c` (settings, add, edit, remove, the three job handlers and the navigation: All, Wanted, History); `-state.c` (the state worked out from facts, no database); `-store.c` (the facts query, events, the search queue); `-search.c` (its `AxisAcquireOwnerInfo`: `prepare` builds a film query with year and identifiers; grab, grab by hand, grab by force); `-follow.c` (follow-up, pruning, the scheduler, through the acquire layer); `-import.c` (its `AxisImportOwnerInfo`, with `match` left empty, which makes an import a film's); `-identify.c` (its `AxisIdentifyOwnerInfo` of the kind film); `-ask.c` (Search now and the manual search); `-brought.c` (films brought over from Radarr); `-links.c` and `-library.c` (files linked by hand, films on disk that Axis does not manage); `-list.c` (the list's paging, its state in SQL); `-web*.c` (the pages, the dashboard part, two notice sources, the activity words).
- **Its tables** (`data/migrations/0023_movies.sql`): `movie`, `movie_search`, `movie_candidate`, `movie_grab`, `movie_blocklist`, `movie_event`, `movie_file`. The acquire layer is shared, but its tables are not: an owner names its own search, candidate, grab, blocklist and pace tables "of the same shape" as the movies' (`src/acquire/axis-acquire.h`, `AxisAcquireOwnerInfo`). A movie's states are `not_available`, `wanted`, `searching`, `downloading`, `to_import`, `in_library`, `upgrade_wanted` and `attention` (`axis-movies.h`).
- **The shared layers have hooks** that a third module can fill: the acquire owner's callbacks (`load`, `prepare`, `judge`, `claim_check`, `event`, `retry`, `monitored`, `force`, and others), the import owner's (`resolve`, `match`, `link`, `dup_list`, `file_title`, `own_folder`, and others), the identification owner's (`link`, `unlink`, `manage`, and a kind), a provider's table of the metadata layer, a download client kind, the notice sources and dashboard parts of the web shell, and a module's own settings table.
- **One thing is ready for books.** A library folder can already be of the kind Books: `AXIS_MEDIA_BOOKS` exists (`src/storage/axis-storage.h`), the database accepts `books` (`0005_storage.sql`), and the page that adds a folder offers it under "What it holds".
- **Almost everything else assumes a film or an episode**, listed below under "Where shared code assumes video".

## Goals and non-goals

Goals:

- A person adds a book, a series or an author, and Axis finds the book, downloads it once, checks it from inside and files it where its library folder says, without a second application.
- A book's state and every choice Axis makes for it are explained on its page, as a film's are.
- Shared code learns what a book is where it must, and the movies' and the series' behaviour and tests stay as they are.
- A direct source is fetched only under its own terms and limits, after an administrator switched it on.
- Nothing in the data model makes audiobooks hard later.
- Axis becomes the one place for a household's media: the Books module covers what the owner uses of Calibre-Web-Automated and of Shelfmark, so that both can be retired (owner, 2026-12-15; see "The one place for a household's books" below).

Non-goals: audiobooks, comics and magazines, and sources of audiobooks; any conversion but the MOBI family's to EPUB (stage 2c), and removing DRM in any way; editing a file's metadata (the repaired copy of stage 2b is not the filed book); writing to a Calibre library except through its ingest folder, and opening its database at all; Z-Library, Soulseek, debrid services and sites behind a browser challenge; passing a browser challenge in any way; an OPDS catalogue served by Axis; exposing anything new to the internet; Kobo and KOReader sync; shelves; Discover lists for books; requests for a series or an author.

## The one place for a household's books

Decided by the owner on 2026-12-15, after first using stage 1a, and written into this change by its revision of that day. Axis is to be the one place for a household's media. The Books module therefore grows to cover what the owner uses of Calibre-Web-Automated (a library that a person reads from and sends to a Kindle from) and of Shelfmark (a book downloader with direct sources and IRC), and both can then be retired. The hand-over to Calibre-Web-Automated (stage 2) stays, next after the import: it serves the household while Calibre-Web-Automated still runs, and the later stages make it unnecessary.

What the revision decided, and where each is:

- **Where to get it** (every stage, decision 14): a page that asks for something of an outside service says where to get it.
- **Direct sources made concrete** (section 5): Library Genesis and Anna's Archive's download for members first, with hosts that are settings with no default; no browser challenge is ever passed; and IRC as stage 6b, with a design pass of its own.
- **A book in a person's hands** (section 6b): a repaired copy for a Kindle, "send when it arrives", and SMTP with an app password recommended as the simple route.
- **No converter in this change** (decision 13, section 6b). Reversed by the owner on 2026-12-17 (below).
- **A Calibre library read from its folders** (section 7), and duplicates of books on the Duplicates page.
- **What stays out** (the non-goals above, and `proposal.md`).
- **The order of the work**: 1b, 1c, 2, 2b, 3, 4, 5, 6, 6b, 7 (see "Stages"). Since 2026-12-17: 1b, 1c, 2, 2b, 2c, the EPUB check, 3, 4, 5, 6, 6b, 7.

## The revision of 2026-12-17

A trial ran the library libmobi on a person's own MOBI, AZW3 and PRC files, and Axis's reader on their EPUB files (section 6e, "The trial"). The files are the person's own: this document gives only counts and the kinds of construct found, never a title, an author or a file name. After it, the owner decided, and this revision writes in:

- **A converter from the MOBI family to EPUB** (owner, 2026-12-17: "yes to build it"). It reverses decision 13 and "no converter" wherever this change said it. Axis converts a book of the MOBI family (Mobipocket, AZW, AZW3 or KF8, and PRC) to EPUB, as a derived copy beside the book's own file, which never changes. Axis still converts nothing else: no PDF, nothing between other formats, nothing to MOBI or AZW3; and it never removes DRM: a locked file is refused as today. This is stage 2c, placed after stage 2b (decisions 22 to 25, section 6e).
- **The EPUB check relaxed for two strictnesses** that the trial found real collections fail: a `mimetype` entry that is not first, and a package document that declares another encoding. A task of its own, not a part of the converter (decision 26, section 6f).
- **An import folder** (owner, 2026-12-17: "an 'import' directory that we can dump folders/files into that will just process them and bring them into axis"), and its scope (owner, 2026-12-17: "do books first then the rest afterwards"): an import folder for books in stage 3, and one for Movies and TV afterwards, in a change of its own (decision 27, section 7).
- **The order of the work**: stage 2c and the task on the EPUB check come after stage 2b and before stage 3 ("Stages").
- **Questions for the owner**: C1 to C8 (section 6e), D1 and D2 (section 6f) and E1 to E6 (section 7), each with the default that this design takes.

## Decisions

Each decision has its reason. The alternatives that were weighed follow in the sections below.

| # | Decision | Reason |
|---|---|---|
| 1 | A module of its own, `src/modules/books/`, with its own tables, registered after TV, off by default. | The module rule of `openspec/project.md`: what is specific to a media type is in its module, and the core knows nothing of it. |
| 2 | The unit a person follows and Axis searches for is the work, never an edition. Editions are evidence for matching and identification only. | Readarr kept a monitored edition for each book, switched it by itself to wrong ones, and let foreign editions in (see "What Readarr teaches"). |
| 3 | A work is a title of a new kind, `book`, in the metadata layer's store, as a series is a title with seasons. Its authors, editions and series are tables of the metadata layer beside `meta_season`. What a person manages is in the module's own tables, which refer to the title as `movie` does. | The store, its refresh within limits, its references, its artwork, the header's search and the requests all work by title. A book needs authors, editions with ISBNs and series with positions, which no title column holds, so those are tables of their own. |
| 4 | Hardcover is the primary provider of works, authors, series and editions. Open Library is the second: ISBN lookups, a search while Hardcover is not signed in or not answering, and covers. Every catalogue row keeps the keys of both providers where known, and its ISBNs. | Hardcover is the only candidate with series positions, compilation and partial-book flags, and bibliographies by role. Open Library has had series only since 2026, and few. Readarr's one provider was the single point that ended it. Owner's question 1. |
| 5 | A format profile of the module's own: formats in order, languages, a largest size. No upgrades, no cutoff, no ladder of resolutions. | A book's quality is its format and language. Axis never replaces a file by itself, so a cutoff would decide nothing. |
| 6 | A release name is read by a new reader for book names in `src/release/`, beside the video parser, with its own fuzz target. | Book names are "Author - Title (Year) [epub]", not "Title.Year.1080p". The video parser's words would misread them. |
| 7 | A finished book is checked from inside (EPUB's package document, MOBI's and AZW3's headers, a PDF's trailer) before it is filed or handed over. A file that contradicts the book, or that is locked by DRM, is blocked with its reason. | A book's name is weak evidence; what the file says of itself is strong. A file with DRM opens in no reader the person runs. |
| 8 | A Books library folder has a hand-over mode: "Keep the book here" (filed as Author/Title) or "Hand it to Calibre-Web-Automated" (the folder is an ingest folder). | Owner's decision 4. The mode is a property of the folder, so a person can have both. |
| 9 | A hand-over writes the file to the volume's work area and renames it into the ingest folder in one step. Axis then only watches that the file is taken. | The library application must never see a partly written file (Calibre-Web-Automated's README warns that downloading into its folder can corrupt its database), and the file is the application's once handed over. |
| 10 | A direct source over HTTPS is a definition read as data, with its terms, its limits, the hosts it may reach and whether it permits automated clients; IRC, which no definition can describe, is a source built into Axis (stage 6b). Each is off until an administrator switches it on, and Axis fetches through a built-in client like the YouTube kind. | Owner's decision 2b, the precedent of site definitions and of the YouTube downloader, and the terms of the sites (see "Direct sources"). |
| 11 | Following a series adds its main books (whole-number positions) by default; following an author with "all books" shows a list to review before anything is added. | Readarr took a whole bibliography when one book or one author was added, and monitored again what a person had stopped (see "What Readarr teaches"). Owner's question 6. |
| 12 | One file of a book is the norm. A second format is kept only by a person's choice, and the Duplicates page lists it. | The project's rule of one copy. |
| 13 | Format profiles prefer EPUB, and a book is filed in the format in which it came. The first answer was "no converter in this change". **Reversed by the owner on 2026-12-17** ("yes to build it"): a book of the MOBI family gets an EPUB copy that Axis makes (stage 2c, decisions 22 to 25); nothing else is converted, nothing is converted to MOBI or AZW3, and DRM is never removed. | The project's rule of safe-only conversions holds: the book's own file never changes, and the copy is derived and can be made again. Amazon takes EPUB by e-mail and converts it itself (believed), and no longer MOBI, so the MOBI family could not reach a Kindle by mail or the reader without a converter. Calibre-Web-Automated still converts after the hand-over when it is set to. |
| 14 | Wherever Axis asks for a key, an account, an address or an approval of an outside service, the page names where a person gets it and links straight to that page of the service, or writes out the steps when the service has no stable address for it. A link is an address in Axis's code (its host added to `NAMED_HOSTS` with the code) or is made from the host an administrator set for a source, and carries nothing of the installation. | Owner, 2026-12-15. A person who sets Axis up should not have to search another site's help for what Axis asks of them. |
| 15 | The hosts of Library Genesis and Anna's Archive are settings with no default. An answer that is not of the shape a source's definition reads is reported as a host that may be parked or seized, never as "nothing found". | Owner, 2026-12-15. Their domains move and are seized; the project names none of their addresses and does not keep one current (question 3). |
| 16 | Axis never solves, automates or imitates a browser to pass a browser challenge, bundles no browser and calls no challenge solver. | A stated non-goal (owner, 2026-12-15). A later decision of the owner could add an outside solver that the owner runs; it is not taken. |
| 17 | A copy of an EPUB is repaired for Amazon before it is mailed; the filed book never changes. | Owner, 2026-12-15. Amazon refuses some EPUB files for faults that other readers forgive (section 6b). |
| 18 | A Calibre library is read from its folders (`metadata.opf` and the book files), read only, and its database is never opened. | Owner, 2026-12-15, question 5 revisited. The folders hold what Axis needs, and a database that another process writes is not Axis's to open. |
| 19 | A book is mailed only to a device address that an administrator approved, of an allowed domain, and of the person who sends; an administrator decides for each person whether they may read and send books. | Design of stage 2b (section 6c, M1 and M2). Axis holds a household's mail account, and a household has children and guests. |
| 20 | Mail leaves over TLS only, from a message whose headers Axis writes, as a job whose end of message is sent at most once by the run that recorded `ending` under its lease and never sent again by Axis, whatever the server answers or the run is told, under a traffic kind of its own that the outbound binding covers. SMTP is the one way built in 2b; the Gmail sign-in is designed and deferred (question A1, default taken). | Design of stage 2b (section 6c), revised after its review and after the second reading of its state table and data model. |
| 21 | A chapter is rebuilt on the server from an allow-list into Axis's own elements, its text placed only as escaped text, and the pages' content security policy is unchanged. | Design of stage 2b (section 6d). A rebuild lets through only what it names. |
| 22 | A file of the MOBI family is converted to EPUB by libmobi in a helper program of Axis's own, `axis-book-convert`, run only through the helpers' sandbox under the probe profile: the file given as a descriptor to read, one descriptor to write, no name opened for writing, no network, and limits of time, memory and size. libmobi is never linked into `axisd` or `axis-worker`, and is built without its code for DRM. | Owner, 2026-12-17. libmobi is about 21,000 lines of C that parse hostile files, and Axis had not fuzzed it (section 6e). |
| 23 | Nothing that the helper writes is trusted. The daemon reads it with the bounded EPUB reader and rebuilds a clean EPUB from the allow-list of section 6d, mending tags that end in the wrong order by a bounded rule that never moves, adds or drops text, and splitting a book that comes as one part. The reader is not loosened. | Section 6e. The trial found libmobi's output for old Mobipocket files unreadable as written, and a clean copy also serves a Kindle and other readers. |
| 24 | The EPUB is a derived copy: one for each file, in a folder of Axis's own at the top of the file's volume (`.axis-converted`), never a file of the book, and made again whenever it is gone or stale. The book's own file stays as it arrived. | Section 6e, "What is kept". The project's rule of one copy of a title, and a library folder that holds only the person's files. |
| 25 | A conversion is a job of its own after the file is recorded; an import never fails or waits because of it. The copy serves the reader, Send to Kindle and a second Download; a hand-over gives the file as it arrived. | Section 6e. |
| 26 | The check of an EPUB accepts a `mimetype` entry that is not first, stored or deflated, when its content is exactly `application/epub+zip`, and a `container.xml` or package document that declares ISO-8859-1 or windows-1252, which it decodes by a fixed table. Everything that makes the check safe stays. | Owner's decisions of 2026-12-17 and the trial's baseline: 2 of 144 real EPUB files were refused for these alone (section 6f). |
| 27 | An import folder is a fourth kind of Books folder. A file in it that has stopped changing is checked as a download is, identified from inside, added when Books does not have its book, and moved into a folder Axis keeps. Nothing that is not matched, a duplicate, a locked or broken file and folders are never moved or deleted. Books first; Movies and TV afterwards in a change of their own. | Owner, 2026-12-17 (section 7, "The import folder"). |

## Architecture

```
 person -> Books pages (src/modules/books/axis-books-web*.c)
             |
             v
 books module: follows, state, format profiles, search owner, import owner,
               identification owner, hand-over
   |          |              |              |                 |
   v          v              v              v                 v
 meta:      indexer:       release:       download:         import:
 kind book, book search    book name      SABnzbd, Deluge,  one book file,
 Hardcover, t=book, 7000s  reader (new)   qBittorrent,      checked inside,
 Open Lib.                                direct (new,      Author/Title or
                                          built-in)         ingest hand-over
```

The module joins the shared layers as movies does, through the owners' hooks: a work from the metadata store, releases from the indexers and from direct sources, read by the book name reader and decided by the work's format profile, the best sent to a download client once and followed until it has arrived, then checked and placed by the import through the volume write layer. Its files are `src/modules/books/axis-books*.c`, split as the movies' are: store, state, search, follow, import, identify, ask, list, web.

## Where shared code assumes video

Each row is a place the books module cannot pass through as it is, with what books need instead and the stage that changes it. Every change keeps the movies' and the series' behaviour and their tests; where a branch on "film or series" exists, it becomes a question to the owner's hooks.

| Layer | What assumes a film or an episode | What books need | Stage |
|---|---|---|---|
| Metadata | `AxisMetaKind` is film or series only (`src/meta/axis-meta-model.h`, "Music and books add theirs later"); a provider must offer one of the two, `find_by_external` and `image_path`, and `season` for series (`axis-meta.c`); `AxisMetaTitle` has no person, no series membership and no position; `meta_title.kind`, `meta_external_id.kind` and `meta_search.kind` are checked `IN ('film','series')` (`0018`). | The kind `book`; a provider table part for books (a work with authors, editions and series; an author's works; a series' works; an edition by ISBN); the tables `meta_book_author`, `meta_book_credit`, `meta_book_edition`, `meta_book_series`, `meta_book_series_member`; the checks widened. | 1a, 4, 5 |
| Header search, title page | The kinds `all`, `film`, `series` (`src/web/axis-web-search.c`); "TV series" or "Movie" and minutes an episode on the title page (`axis-web-title.c`). | A Books tab; a book's own page in the module rather than the shared title page. | 1a |
| Acquire | Stated identifiers are IMDb, TMDb and TheTVDB only (`src/acquire/axis-acquire-ids.c`); every name is read by the film reader and matched by `axis_release_match` (`axis-acquire-search.c`); runtime and episodes go to the quality decision; the preferred kind of source is Usenet, torrent or any, and `axis_acquire_read_clients` counts every client that is not Usenet as torrent, a built-in one included (`axis-acquire.c`); readiness knows Movies and TV folders and film and series providers (`axis-acquire-ready.c`). | An owner's own reader and matcher of names; the owner's `judge` (empty for movies) as the decision when given; an ISBN as a stated identifier; a direct kind of source; "A library folder for Books" and the books provider in readiness. | 1b, 6 |
| Indexers | The query kinds are film, episode, season and text, and a request has no author or ISBN (`src/indexer/axis-indexer-model.h`); Newznab's capabilities are read for search, tv-search and movie-search, and `book-search` is ignored (`axis-indexer-newznab-parse.c`); each source has `movie_categories` and `tv_categories` only (`0035_indexer_native.sql`); Prowlarr is asked with `movie` or `tvsearch` (`axis-indexer-prowlarr-parse.c`); the built-in sites and the definition engine drop every result in 1000s, 3000s, 4000s and 7000s (`axis_sites_category_not_video()`, `not_video()` in `src/indexer/def/axis-def-engine.c`), and a definition with no movie or TV search is refused as "nothing Axis would search it for" (`axis-def.c`). | A book query with author and title; `book-search` read; `book_categories` for each source (7000 and its children); Prowlarr's `book` type; a filter that keeps what the asking module wants: book categories for books, video for the rest; a definition that searches books usable for books only. The name table of the definition engine already knows 7000 to 7060. | 1b |
| Release names | `AxisRelease` has no author, no format of a book and no ISBN (`src/release/axis-release.h`); `epub`, `mobi`, `azw3` and `pdf` are not known extensions (`axis-release-tables.c`). | A book name reader beside the film reader, sharing the title key's folding; the book extensions known to both. | 1b |
| Quality | The ladder is 24 video qualities by resolution and source; sizes are per minute; rule conditions are codec, HDR, audio; profiles are global with no media type (`src/quality/axis-quality.h`, `0022_quality_profiles.sql`). | A format profile of the module's own (`book_profile`), decided by the owner's `judge`; the Quality page untouched. | 1b |
| Downloads | The protocol is Usenet, torrent or YouTube (`src/download/axis-download-model.h`); a built-in kind must be YouTube (`axis_downloads_add_kind()`), and an address is sent only for YouTube (`axis-download-send.c`); the checks of `download.protocol`, `import.protocol`, `movie_grab` and `series_grab` list those protocols (`0072`, `0024`, `0092`); YouTube's own folder is special in the follow-up and the import (`axis-acquire-follow.c`, `axis-import-run.c`). The category at a client is one for Axis, not one per module (`0019_downloads.sql`); a download already records the module that asked. | The protocol `direct` and a second built-in kind, whose fetch is HTTPS or, for IRC, a DCC transfer; a built-in kind's own folder as a property of the kind, not a YouTube branch. No category of its own is needed. | 6, 6b |
| Outbound | Every outbound connection is made by `src/core/axis-http.c`, which asks the binding before each connect (`src/core/axis-outbound.h`); the traffic kinds (`AxisOutboundTraffic`) are indexer, metadata, download client, media server, Radarr or Sonarr, definitions and plugin. | A traffic kind for book sources, bound as an indexer's under the scope "internet"; the IRC connection and each DCC transfer, made outside the HTTP client, bound by the same call on their socket before connect. | 6, 6b |
| Import | An import is a film's when its owner gives no `match` (`film_run()`, `axis-import-run.c`), and its folder must be of the kind Movies or TV; only files of the kind video become candidates (about twelve places, such as `axis-import-decide.c`, `axis-import-walk.c`, `axis-import-assign.c`); a file is probed, its runtime judged, a small one taken for a sample; `import_file.kind` and `import_file.role` are checked to video kinds (`0024_import.sql`); names are `Title (Year) {tmdb-N}`; Duplicates needs a probe and a running time (`axis-import-duplicates.c`). | The owner says which file kinds it takes, its folder kind, its names and its own check of a file (the book reader); no probe, no runtime, no sample rule; `book` in the kind and role checks; duplicates of a work by ISBN, then by title and first author, without a probe. An archive is never unpacked today: a ZIP received from IRC is unpacked within the EPUB reader's bounds, for books only. | 1c, 2, 3, 6b |
| Library and probe | `AxisFileKind` has no book (`src/library/axis-library-kind.h`), so a book indexes as "other" (`axis-library-kind.c`, `0006_library.sql`); the probe reads video and audio only, which suits books; Analysis is video only. | A file kind `book` for `epub`, `kepub`, `azw3`, `azw`, `mobi` and `pdf`, so that a scan counts books and identification finds them. | 3 |
| Identification | Owners are keyed by `AxisMetaKind`; folders are `IN ('movies','tv')` and files `kind = 'video'` (`src/identify/axis-identify.c`, `axis-identify-store.c`); a run's SQL names `movie_file` and `series_file` with durations and resolutions (`axis-identify-run.c`); the rules fit a year and a runtime, and the identifiers are TMDb, IMDb, TheTVDB and `.nfo` files. | A books owner of the kind `book`; Books folders; evidence from inside the file and its ISBN; the run's SQL asked of the owner. | 3 |
| Requests and the portal | `AxisRequestKind` is movie or series (`src/requests/axis-requests.h`); `request.kind` is checked and has `movie_id` and `series_id` (`0083_requests.sql`); the settings and the accounts' columns are per kind; `axis_requests_new()` takes the two modules; the portal's protocol knows two kinds (`clients/portal/axis-portal-wire.c`, `src/api/axis-portal-proto.c`). | The kind `book`, a `book_id`, `requests.books_per_window`, the defaults for requested books, the module's handle, and a third kind in the portal. | 7 |
| History, plugins, notices | History's retention names `movie_event`, `movie_grab`, `series_event`, `series_grab` (`src/jobs/axis-history.c`); plugin triggers and the facts of grabs and imports name the movie and series tables and modules (`0101_plugins.sql`, `20261213194955_notice_grouping.sql`); a plugin's title is a film or a series with TMDb, TheTVDB and IMDb identifiers (`axis-plugin-catalogue.c`); `AxisPluginRequests` has `movies` and `tv`. | The books module's tables in retention; triggers on its grab and file tables; the title kind `book` with its authors in the events, so that notices outside Axis tell of a book. | 1c |
| Web | Links and words about "a wanted movie or episode" (`axis-web-downloads-pages.c`, `axis-web-imports-byhand.c`, `axis-web-title-files.c`); the setup guide and a disk's page count Movies and TV folders only (`axis-web-setup-pages.c`, `axis-web-storage-disk.c`). | Books in those words and counts where a book can be. | 1c |

The places that will cost the most, most first:

1. **The metadata kind.** Every layer keys on `AxisMetaKind`, its checks are in four tables, and a work needs authors, editions and series that no title holds.
2. **The import takes probed video files only.** About twelve call sites, the probe, the runtime and sample rules, the film-or-series branch and the folder check, and Duplicates by running time.
3. **The quality layer is a video ladder.** Books do not pass through it; the cost is making acquire ask the module's own decision instead, without changing the films' and the series' decisions.
4. **Indexer queries and categories.** A query kind, a column of categories for each source, Prowlarr's type, the capabilities, and the "not video" filters in the sites and the definition engine, which must keep dropping books for films and series.
5. **Direct fetches are YouTube's.** The built-in kind, the address send, the protocol checks of four tables, the YouTube branches of the follow-up and the import, and the built-in client counted as a torrent client.
6. **The release parser and acquire's name check through it.**
7. **SQL that names the movies' and the series' tables** in history retention, plugin triggers, the facts for notices and identification runs: each needs a third branch now, and a registry is the cheaper road for music after books.
8. **Requests and the portal** are two kinds through the stack, the portal's protocol included.

## The details providers

What each candidate gives, read on 2026-12-15 (see "Sources" for where):

| Provider | Works and editions | Series | An author's books | Access | Limits | Terms that matter |
|---|---|---|---|---|---|---|
| Hardcover (GraphQL) | Apart. A book (the work) has its first release date, `compilation`, `is_partial_book`, and `canonical_id` for a merged duplicate; an edition has ISBN-10, ISBN-13, language, format and release date; both map to other catalogues. | `book_series` with a numeric `position` and a text `details` ("1-3" for a compilation). | Through `contributions` with the role "author"; complete as far as its librarians merged duplicate author records. | An account. Personal tokens expire and have scopes; the documentation says never to ask a person to paste one into an application. OAuth with PKCE, and the device authorization grant with a public client id; access tokens last a week, refresh tokens six months, renewed on use. | 60 requests a minute, bursts of 10, 5,000 a day on the free plan; each top-level field of a query counts as one; 30 s for a query, 2 s for a search; rate-limit headers and `Retry-After`; a User-Agent is asked for. | In beta, "heavily in flux", tokens may be reset without notice. No claim over the data's copyright. Data owned by users is not for commercial or public sites, and aggregate figures are credited to Hardcover. No training of public or commercial language models. Nothing on caching. |
| Open Library | Apart: works, editions, lookup by ISBN-10 or ISBN-13, a work's editions. Its search returns works, and its schema is "not guaranteed to be stable". | Since July 2026 a series has a key and a work a position in it; a query on 2026-12-15 found 4,334 works with a series. | 50 works a page, up to 1,000; translations and duplicates are often works of their own. | No key. | 1 request a second, or 3 with a User-Agent that names the application and an e-mail address; "not intended to serve as a bulk data backend"; covers by ISBN 100 per 5 minutes per address, by cover id not limited. | Monthly dumps. The Internet Archive asserts no new copyright over the data. A link back is appreciated. |
| Google Books | Volumes only: no works. ISBNs, dates, language, covers. | None. | By an `inauthor:` search. | A key of a Google Cloud project of each administrator's. | Not confirmed. | Its API terms forbid permanent copies and caching beyond the cache header, against Axis's rule that what is used is stored. |
| Wikidata | Apart, with ISBNs and dates. | P179 with the ordinal P1545, where entered; coverage not measured. | By query. | No key; a User-Agent with contact details. | 60 s a query, 5 at once per address. | CC0. |
| BookBrainz | Apart. | Yes. | Yes. | No key. | Not found. | "Alpha" software; data free for any use; weekly dumps. |
| ISBNdb | Editions; no series. | None. | By search. | Paid plans only. | 1 to 5 a second by plan. | Paid. |
| Goodreads | | | | Its API was retired from December 2020. | | |

**Recommendation: Hardcover first, Open Library second.** Hardcover is the only provider with what the owner's decision 3 needs: series with positions, compilation and partial-book flags, and an author's books by role. Open Library, with no key, answers ISBN lookups and covers by id, and searches when Hardcover is not signed in or not answering. Wikidata and BookBrainz are not used in the first version; either could later check a series' order.

What the recommendation costs:

- **A Hardcover account for each installation, and a sign-in.** Hardcover's documentation forbids asking a person to paste a personal token, so the sign-in is the device authorization grant: the Book details page shows a code and Hardcover's address, the administrator approves Axis there, and Axis keeps the refresh token as a secret setting. The grant needs a public client id registered with Hardcover. Either the project registers one and Axis ships its id (an id, not a secret, but the first thing of the project's that a provider sees), or each administrator registers an application of their own and types its id. This is owner's question 2.
- **A budget.** 5,000 requests a day and 60 a minute for each account. A query that reads a series with its books, or a page of an author's books, is one request. The refresh of follows is held to `books.provider_budget` (2,000 a day by default), and the rest is left to a person's searches and adds. A `Retry-After` is obeyed as the metadata layer obeys TMDb's.
- **Beta.** A change at Hardcover can break the reader. The reader is strict and fails closed; a page then shows the stored record with its age, as for TMDb, and a notice says that Hardcover's answers cannot be read.
- **Data as good as its librarians.** Every catalogue row keeps Hardcover's key, Open Library's key where one is known, and the ISBNs, so that a provider can be replaced by matching ISBNs.
- **Open Library's pace.** Axis names itself and a contact address from the setting `books.contact` in its User-Agent, and keeps to 3 requests a second with it and 1 without it. Covers are fetched by cover id, never by ISBN.

**As built in task 1.3 (2026-12-15), and where it departs from the above.** Hardcover is `src/meta/axis-meta-hardcover.c`, its reader `axis-meta-hardcover-parse.c`, and the sign-in `axis-meta-signin.c`; everything taken as given about Hardcover is in `axis-meta-hardcover-assumed.h` for task 1.5 to confirm.

- **The sign-in is on the Book details page** (`/books/details`), not on the Metadata page: the code, Hardcover's address and the address with the code in it, followed by a part of the page that htmx asks for every 3 seconds (no script of the page's own), with Cancel, and when signed in, since when, the day's questions used, and Sign out (the refresh token revoked at Hardcover, then forgotten). It does not say which account Axis is signed in with: Hardcover's `me` needs the scope `read:me`, and Axis asks for `read:catalog` only.
- **The refresh token is an internal secret setting** (`metadata.hardcover_refresh_token`, with the new flag `AXIS_SETTING_INTERNAL`): never on the Settings page, never taken from the environment, never formatted. The access token is in memory only. The sign-in's state without any token (since when, a renewal under way, how it ended) is the new table `meta_signin`. A renewal marks itself there and takes the token out of the store before it sends it, so that a daemon stopped in the middle knows at its next start whether the token it holds is good; a token whose renewal's answer was lost is never sent again, and the sign-in is lost (Hardcover revokes a chain whose token is used twice).
- **No image of Hardcover's was fetched in task 1.3.** Hardcover asks for a takedown policy for public images, and its image host is not documented. A work whose record is Hardcover's took Open Library's cover: after an add, Axis looks up one of the work's ISBN-13s at Open Library, whose work joins the same title (found twice) and lends it its cover. The new column `meta_title.poster_provider` says whose image the poster is, and the page names both providers. Changed after the owner first used stage 1a: see "Covers from Hardcover" below.
- **An ISBN is asked of Hardcover first while Axis is signed in**, and of Open Library otherwise; Open Library is also asked by ISBN for covers. The design said Open Library answers ISBN lookups; asking Hardcover keeps the work's record, with its series, Hardcover's.
- **The series tables came in stage 1a**, with the migration `books_hardcover`, not in stage 4: a work's places in series are stored from the first answer that has them. A series' keys are rows of `meta_book_series_key` (scheme, value), as an author's are.
- **A search was two questions** of the day's budget in task 1.3: `search` gives the ids in order, then one `books` query gives them. It is three since the owner first used stage 1a: see "A search by an author's name, page by page" below. A duplicate merged into another (`canonical_id`) is left out of a search; an ISBN's book is followed to the one it was merged into, once; a book asked for by its own id is kept as it is, so that a stored work is never answered by another.
- **Notices**: the sign-in refused or lost ("Waiting for you") and Hardcover's answers not readable ("Worth a look"), both linking to the Book details page. Hardcover not signed in while books need it, and the day's budget spent, are not notices: Open Library answers then, and the Book details page says so. The page that shows results says when Open Library answered because Hardcover did not.
- **The budget's share for follows** (`books.provider_budget`) waits for stage 2, which has follows. Without RateLimit headers, Axis counts its own questions since midnight UTC.

**Changed after the owner first used stage 1a (2026-12-15).** The owner switched Books on, signed in to Hardcover, and found that the search results had no covers, that a search by an author's name listed books whose titles hold the name's words before the author's own, and that a search showed one page of 20 results with no way to see more. These decisions were made in one pull request, with the owner's direction.

- **Covers from Hardcover.** Axis reads a book's `image { url }` in a search's briefs and in a work's record, and keeps it only when it is `https` on the one allowed host, `assets.hardcover.app`, with no user, port, query or fragment, and with a path that Axis keeps as an image reference as written (letters, digits, `.`, `_` and `-` in each segment, no `.` or `..` segment, at most 200 bytes). Any other address is ignored, and the work's cover is Open Library's, as before.
  - What was read and what is assumed: Hardcover's documentation has the images table (url, width, height and more) and a book's `image`, and names no host in any page or in its history. Hardcover's own SDK shows covers at `https://assets.hardcover.app/editions/<id>/<file>.jpg`. That every cover is there is assumed (item 12 of `axis-meta-hardcover-assumed.h`); task 1.5 checks it against the real Hardcover.
  - The fetch is the artwork cache's, as for any provider: server-side, without the Authorization header or any token, at most 4 MiB, JPEG, PNG or WebP only, and no redirect followed. A cover is fetched only while Axis is signed in to Hardcover, so that the promise "without a sign-in nothing is sent to Hardcover" holds for covers too.
  - Axis shows the image only from its own copy (`/art/<hash>`), on its own pages, to people signed in to Axis. Hardcover asks those who show its users' images in public to keep a takedown policy; Axis's pages are not public.
  - A cover of Open Library's already stored for a work is never replaced: when Hardcover's record of the work is fetched again, the poster is replaced only while the title has no `poster_provider`.
- **A search by an author's name, page by page.** A search by words asks two searches of each provider and merges them:
  - Hardcover: the plain search (`fields` and `weights` left to Hardcover's defaults), and a search of `author_names` alone with `weights: "1"`, `typos: "0"` and `sort: "users_count:desc"`, 20 a page each; then one `books` query for both pages' ids. A page is three questions of the day's budget, or two with a year (the search of the authors' names is not asked then).
  - Open Library: `search.json?q=` and `search.json?author=...&sort=readinglog`, 20 a page each, with the fields Axis reads named. A page is two requests, or one with a year.
  - The merge (`axis_meta_book_merge_search`) puts first a book whose title is the words searched for (folded: case, accents and punctuation do not count), then the works of an author whose name has every word, in the order of the search of the authors' names (most read first), then the other books of the plain search, in its order. A book is on a page once, and a work of the matched author is taken from the search of the authors' names only, so the author's works are complete across the pages and in one order.
  - This departs from "title matches first" read loosely: only a book whose title is the words comes before the author's works. Books whose titles merely hold some of the words come after them, because those are what pushed the author's works off the first page in the owner's report.
  - Pages: the Add page shows "Next page" while either search has more (its count is above what the pages so far held, or, without a count, a page came back full), "Previous page" after the first, "First page" from the third, and says how many books the provider found when it says: the larger of the two searches' counts. A page is asked up to the hundredth. A page after the first goes to the provider that answered the first, so that a search Open Library answered because Hardcover did not stays with Open Library.
  - Each page's answer is stored in `meta_search` as the lookup `search` (page 1) or `searchN`, with the count and whether there is more. The migration `books_search_pages` adds those columns, widens the lookup check, and drops the book searches stored before, which have no count.

## 1. The data model

The catalogue is the metadata layer's and holds what the providers said. The managed tables are the module's, prefixed `book_`, and hold what a person asked for and what Axis did.

### The catalogue, in the metadata layer

| Table | Holds | Notes |
|---|---|---|
| `meta_title` of the kind `book` | One work: the title, the original title, the first publication date and how precise it is (day, month or year), the overview, the cover as its poster, when it was fetched; the providers' keys in `meta_external_id` as for any title. | The unit a person follows. A work that the provider marks a compilation or a partial book says so. A translation the provider keeps as its own work is its own title. |
| `meta_book_author` | One author: each provider's key, the name, the sort name, a photo, when it was fetched. | An author known under two providers' keys is one row, as a title is. |
| `meta_book_credit` | A work's people in order, each with a role (`author`, `editor`, `translator`). | An audiobook's narrator belongs to an edition and is added with audiobooks. |
| `meta_book_edition` | One edition: the work, each provider's key, ISBN-13, ISBN-10, ASIN, the title as printed, the language, the format family (`ebook`, `print`, `audio`), the publisher, the publication date. | Evidence only. No edition is followed, searched for or chosen in the first version. |
| `meta_book_series` | One series: each provider's key, the name, the number of works the provider gives, when it was fetched. | |
| `meta_book_series_member` | A work's place in a series: the position as text (`3`, `2.5`, `0`, `1-3`), the position as a number for sorting, and whether it is a main book. | A work may be in several series. A main book has a whole-number position and is neither a compilation nor a partial book. |

"Series" already means a TV series in the code (`AxisMetaKind` SERIES, `/series`, the plugin subject `series:`), so every name of the books' kind says "book".

### What a person manages

| Table | Holds |
|---|---|
| `book` | A managed work: the title (unique), the format profile, the library folder, monitored or not, who added it and when, why (by hand, a followed series, a followed author, a request), the follow that added it, when it is searched from, and the search schedule (last, next, the interval that grows). |
| `book_follow` | A followed series or author: the kind, the series or author, the mode for an author (`all` or `new`), since when, whether only main books are taken (series), the profile and the library folder for books it adds, who followed it. |
| `book_file` | A book's file: the book, the library file (the file index's row) or, for a hand-over, none, the edition it was matched to when one was, the format, the language, the size, the SHA-256, what the file said of itself (title, authors, ISBN, language), and how it came (import, identification, by hand). |
| `book_handover` | One hand-over to an ingest folder: the book, the import, the folder, the name written, the size, the inode, the SHA-256, when it was written, when it was seen taken, and its state (`handed`, `taken`, `not taken`, `taken back`). |
| `book_profile` | A format profile: a name, the accepted formats in order, the accepted languages, the largest size, whether a retail release is preferred within a place, words that a name must not have. Built-in: "Ebook, EPUB first" (EPUB, AZW3, MOBI) and "Ebook, any format" (EPUB, AZW3, MOBI, PDF). |
| `book_source` | Stage 6: an installed direct source: its definition (or, for IRC, its kind), on or off, who switched it on and when, its settings (its host when the definition leaves it to a setting, a member key when the definition takes one, kept as a secret setting), its limits as set, the quota last read and when, its last refusal and why. |
| `book_source_use` | Stage 6: one row for each search and each fetch of a direct source, so that a daily limit is counted from rows and survives a restart. |

The acquire layer works on tables that each owner keeps, of the shape of the movies' (`0023_movies.sql`), so the module has its own: `book_search`, `book_candidate`, `book_grab`, `book_blocklist` and `book_event`, with the protocol `direct` allowed in stage 6. Downloads, imports and their files are the shared tables, with the module named on each row, as for the other modules.

### States of a book

A book has one state, worked out from the facts as a film's is:

| State | When |
|---|---|
| Not out yet | Its first publication date is in the future, or the provider gives none and lists it as upcoming. It is not searched for. |
| Wanted | Monitored, out, no file and no hand-over taken, no grab in flight. |
| Searching | A search job is queued or running. |
| Downloading | A grab is in flight at a client or a direct source. |
| To import | The download finished and its import waits or runs. |
| In library | A file of it is in a Books folder that Axis keeps, or (stage 3) Axis found it in the library application's library. |
| Handed over | Its file was placed in an ingest folder and taken by the library application. |
| Needs attention | Something waits for a person: nothing acceptable found after the searches the profile allows, an import blocked, a hand-over not taken, a source that refuses. The book says why and links to what resolves it. |
| Not monitored | A person stopped it. Nothing is searched. |

## 2. Adding and following

**A single book.** The Add form searches the provider by title, by author or by ISBN. A result shows the work's title, its authors, its first year, its series and position, and whether Axis manages it already. An administrator adds it with a format profile and a Books library folder. A book whose first publication is in the future is added as "Not out yet". When an ISBN is typed, the work of that edition is added, never the edition.

**A series.** Following a series adds each of its main books that Axis does not manage, with the follow's profile and folder, and keeps the follow. A refresh of followed series (daily by default, `books.refresh_follows`) reads each series again and adds a main book that appeared. A book that leaves the series at the provider is not removed: it stays managed, and its page says that the provider no longer lists it in the series. "Only main books" is on by default; switched off, positions such as `0.5` and compilations are added too.

**An author.** Following an author with "only new books" adds nothing at once and adds each work of the author whose first publication is after the follow's date, in a language of the profile, as the refresh finds it. "All books" first shows the author's works from the provider in a list, with the ones Axis would leave out unticked and the reason beside each (a compilation, a language the profile does not take, a work Axis already manages, a work found in the library, a title that the provider marks as a summary or a guide), and adds what the person leaves ticked. After that it behaves as "only new books".

A book that a follow added stays when the follow is removed, unless the person ticks "Also remove the books it added that have no file".

## 3. Format profiles

A book's release is judged by its format profile:

- **Formats in order.** A release whose name states a format not in the profile is refused with the format. A release that states no format is ranked after every stated format, and is accepted only when the profile says "a release that names no format" is acceptable (on in "Ebook, any format", off in "Ebook, EPUB first"). The file's real format is checked at import.
- **Languages.** A release whose name states a language not in the profile is refused. A release that states none is taken as the profile's first language, and the file's own language is checked at import.
- **Largest size.** A release larger than the profile's limit (50 MiB by default, 300 MiB with PDF) is refused. A release smaller than 10 KiB is refused as no book.
- **Never accepted.** A pack (a collection, an omnibus that is not the work, "Books 1-5"), a summary, a study guide, a workbook, an audio release in a book category, and a release on the blocklist. A person may still grab a pack by force for one book and assign its file by hand.
- **Ranking.** Formats in order, then a retail release first when the profile prefers it, then the preferred kind of source (the existing tie-break, which becomes an ordered list of three when direct sources exist, as `openspec/project.md` foresees under "Smaller items"), then the most seeders, then the newest.

No profile waits for a better format and no profile upgrades: once a book has a file, Axis searches for it no more, whatever its format. A person can replace it from a manual search.

## 4. Search and matching

**What the indexers offer.** Newznab documents `t=book` with `title` and `author`, but its own example of capabilities defines only the search and the TV search. Torznab 1.3 defines `book-search` with `supportedParams`, and Prowlarr writes it from `q`, `title`, `author`, `publisher`, `genre` and `year`. The standard categories are 7000 Books, 7010 Magazines, 7020 Ebook, 7030 Comics and 3030 Audiobook; 7040 to 7060 mean different things at different indexers (Prowlarr: Technical, Other, Foreign). Torznab's book attributes are `booktitle`, `author`, `publishdate` and `pages`. Readarr asked `t=book` only of Torznab indexers whose capabilities listed `q`, `author` and `title`, and asked Newznab indexers with `t=search` in tiers.

**The search.** For each enabled indexer, Axis asks with `t=book`, `author` and `title` when its capabilities list a book search with both fields, and otherwise with `t=search` and the words "author title", then "title author" when the first finds nothing. Every search is limited to the book categories that the indexer's capabilities list under 7000, without 7010 and 7030 (magazines and comics are out of scope); when the capabilities cannot be read, 7000 and 7020. Prowlarr is asked with its `book` type. Site definitions are asked in the categories they map to 7000. Direct sources (stage 6) are asked by their definitions.

**Reading a name.** Book names have no identifier and no fixed order. The forms seen in the parsers of other tools and in the categorisers of indexers: `Author - Title (Year) (retail) (epub)`, `Author - Series 04 - Title`, `Surname, Given - Title`, `Title by Author [ENG / epub]`, `Title (Year) - Author.epub`, the scene form `Author-Title-RETAIL-EPUB-Year-GROUP` with underscores for spaces, an archive whose format is only in brackets (`(Epub).rar`), and packs named `Collected Works`, `Books 1-4` or `Complete Series`. The book name reader reads, from a name of at most 512 bytes: the authors (in either order), the title, a series and a number, a year, the formats (`epub`, `kepub`, `azw3`, `azw`, `mobi`, `pdf`), a language, `retail`, and the marks of a pack, a summary or a study guide, and an audio release. It reports what it did not understand, as the film reader does, and never infers a format.

**Matching a release to a work.** A release is a match only when:

1. its title, folded as the title key is folded, is the work's title, its title without the subtitle, or the title of one of its editions in a language of the profile; and
2. an author's family name, folded, is in the release's author part, or, when the name has no author part, anywhere in it; and
3. no other work of the same author, or of the provider's answers for the same title, fits as well. A work whose title is the start of another of the author's titles ("The Lanternwright" and "The Lanternwright's Daughter") is told apart by the whole title only.

Each refusal names its rule, and no percentage decides. Other tools score names: LazyLibrarian with a fuzzy ratio against a threshold, Readarr at a fixed 80 percent. A score that passes the wrong book takes a file Axis then never replaces, so Axis refuses what its rules cannot settle, and the manual search lists it with the reason, where a person can grab it by force.

The identifiers an indexer states on a release (an ISBN, when it gives one) are compared as `match-by-stated-identifier` compares an IMDb identifier: an ISBN of an edition of the work settles the match, and an ISBN of another work rules the release out.

**Pacing.** Wanted books are searched on a schedule (`books.searches_per_run`, 5, every 15 minutes), least recently searched first, with the time between searches of one book growing from 6 hours to 7 days while nothing is found. An ebook is posted to an indexer once or not at all, so a wanted book searched 20 times without an acceptable release needs attention (another profile, a manual search or, in stage 6, a direct source may settle it) and is searched weekly from then on.

## 5. Sources

### Usenet and torrents

Through the indexers and the download clients that Axis has. A client keeps all of Axis's downloads under one category or label, and each download already records the module that asked, so books need no category of their own. After import, a torrent is let go of as any other: by default it is removed, and with `import.torrents_after` set to `seed` it is left seeding and its file is copied or hardlinked, never moved. Some private trackers for books ask their members to seed; that is a person's setting, as it is for films.

### Direct sources

A direct source is a site that Axis searches and fetches a file from over HTTPS itself, with no download client between. The owner chose that Axis talks to such sites itself. What kinds exist, read on 2026-12-15 (see "Sources"):

| Candidate | Kind | How it is searched | How a file is fetched | What its terms say of automated clients | Limits | Standing in law |
|---|---|---|---|---|---|---|
| Project Gutenberg | Public domain in the United States. | Its catalogues: RDF daily, a CSV weekly, OPDS feeds (the XML ones to be retired in 2027). | From a mirror, or its harvest address for robots with a wait of 2 seconds. | "This website is intended for human users only"; automated tools are blocked; bulk copies come from a mirror; no large-scale deep linking. The harvest address and mirrors are the permitted way. | A wait of 2 seconds between requests on the harvest address. | Blocked in Germany from 2018 to 2021 (three authors still are) and in Italy since 2020. Public domain differs by country. |
| Standard Ebooks | Public domain; its own work is CC0. | OPDS and Atom feeds. "New releases" is open to everyone; the other feeds and bulk downloads are for members of its Patrons Circle. | Direct links in the feeds. | Feeds are offered for programs; a hidden link bans an address for 24 hours. | None published. | No proceedings found. |
| Anna's Archive | A search engine over shadow libraries (Library Genesis, Z-Library, Sci-Hub, the Internet Archive). | An HTML page; no search API. Its FAQ suggests its database dumps for a search of one's own. | A JSON API for paying members, by a file's MD5 and the member's secret key, gives a download address; 25, 50, 200 or 1,000 fast downloads a day by tier. Slow downloads are behind a browser check "because otherwise bots and scrapers will abuse them". | No terms page found. Nothing beyond the members' API is offered to programs. | By tier, counted over 18 hours. | Blocked by internet providers in Italy, the Netherlands, the United Kingdom, Belgium and Germany; in the United States, default judgments in 2026, one with an order against its domains worldwide; its domains change often. |
| Library Genesis | A shadow library, in several forks. | HTML pages; a JSON endpoint known only from programs of third parties. | Mirror pages; not verified. One fork's server is slow and does not resume. | None found. | None found. | An injunction in New York (2015), a default judgment of 30 million dollars (2024), a domain seized (2024), blocks in at least seven countries. |
| Z-Library | A shadow library. | Not verified; an account for some features and a personal domain for each user. | Not verified. | Not verified. | About 10 a day for a free account, by community pages only. | More than 240 domains seized in 2022, its alleged operators indicted in New York, more seizures since, blocks in two countries. |
| The Internet Archive's and Open Library's lending | Controlled lending. | | Loans are read in the browser or downloaded with DRM (LCP or Adobe). | Its API is "not intended to serve as a bulk data backend". | | The Archive lost Hachette v. Internet Archive on appeal in 2024. |
| IRC (#ebooks on IRCHighway) | Bots of its users. | A message to a search bot; results by DCC. | By DCC, often a ZIP or RAR. | Not verified. | | Not verified. |

Feedbooks closed in 2024. Shelfmark, a self-hosted book downloader, supports Anna's Archive (with an optional donor's key for fast downloads), Library Genesis, Z-Library, Welib and OceanofPDF as direct sources, each off until a person gives it the addresses of its mirrors, and solves browser challenges with a bundled Chromium or an outside solver; it also takes torrents, Usenet, IRC, Soulseek and Webshare. Welib, OceanofPDF and Webshare were not surveyed.

**What Axis does with that, as the owner decided on 2026-12-15.** The first version of this section ruled IRC out because it is not HTTPS, and left the shadow libraries to definitions that an administrator installs from a file. The owner revisited both (question 3, revisited): the owner uses Library Genesis, Anna's Archive as a member and IRC with good results, and Axis is to replace Shelfmark for them. So:

- **Library Genesis and Anna's Archive's download for members come first**, as definitions that the project ships with no host (below), then Project Gutenberg and Standard Ebooks, as question 3 first answered.
- **IRC is stage 6b**, a source built into Axis with a design pass of its own (below).
- **Out of scope among Shelfmark's sources:** Z-Library, Soulseek, debrid services, every site that answers with a browser challenge, and sources of audiobooks. Welib, OceanofPDF and Webshare were not surveyed and are not planned.
- **Lending** gives files with DRM, which the import refuses.

A definition, read as data, says for one source:

- its name, its kind (public domain, members' API, other), the address of its terms and what they say of automated clients (permitted, permitted by a stated route, not stated, not permitted);
- the hosts it may reach, HTTPS only, or that its host is a setting with no default (below);
- whether it takes a key, which is then a secret setting of the source, sent only to its hosts, and the page of the source where a person finds their key (decision 14);
- how it is searched: a request template with the title, the author and the ISBN, and the reading of the answer (JSON, OPDS or HTML, with the selectors of the site definitions' engine), each result giving a title, authors, a year, a language, a format, a size and, where the source gives one, a checksum; a definition may take a file's MD5 from another source's result instead of searching (Anna's Archive's download for members, below);
- how a file is fetched: one or more requests, each to a listed host, the last answering the file (a step may instead take the address that an answer gave, only when it says so and under the rules in "Anna's Archive for members" below);
- what its answers mean: which status or field says that a key is refused, that a quota is spent or that a file is unknown, and where an answer gives a quota (left, and a day);
- its limits: searches and fetches a minute and a day, the wait between two requests.

The engine of site definitions (`src/indexer/def/`) already reads YAML within bounds, selects in HTML and JSON, refuses a host outside its site and tells a browser challenge by what only a challenge has. A direct source reuses it for the search, and adds the fetch steps, the meanings of answers and the quota.

**The built-in client.** A release of a direct source has the protocol `direct`, and its fetch is a download of a second built-in client kind, as the YouTube kind is today: no address and no secret of its own, one client that Axis makes, the file written into the work area of the downloads folder's volume under a temporary name, checked (size, first bytes, the stated checksum), and then handed to the import as a completed download. Every request goes through `src/core/axis-http.c` under the outbound binding, as a traffic kind of its own that the scope "internet" binds as it binds an indexer's. A release of the IRC source is of the protocol `direct` too: the same client receives its file by DCC instead of HTTPS (stage 6b).

**Off until switched on.** Every source is off until an administrator switches it on on Book sources, which shows its terms and what they say of automated clients, and says that the terms and the law are theirs to answer for, as the YouTube downloader does. A source whose terms do not permit automated clients needs a second confirmation that names it.

**Which definitions the project ships** was owner's question 3. Its first answer was (b): the definition format, and definitions for Project Gutenberg and Standard Ebooks. Revisited on 2026-12-15: those, and definitions for Library Genesis and Anna's Archive's download for members, whose hosts are settings with no default, so that the repository still names no address of a shadow library; and IRC as stage 6b.

#### Library Genesis

What the research for the revision of 2026-12-15 found: its search answers plain requests, without a browser check, and gives each file's MD5, format, size, language, title and authors, and often an ISBN. Axis uses it in two ways:

- **As a source of its own.** Its results are releases of a book, judged by the profile as any release, and a file is fetched from its download pages. Whether the download pages answer plain requests was not read; it is in "Believed and not confirmed", and the first fetch on the owner's system checks it.
- **As the finder of a file's MD5** for Anna's Archive's download for members (below). When both sources are on and the member's quota has downloads left, a Library Genesis result is fetched through the download for members; otherwise from Library Genesis's own download pages. The MD5 that Library Genesis lists is the checksum that the fetched file is checked against.

Like every direct source, it is off by default, and its host is a setting with no default ("Hosts that move", below).

#### Anna's Archive for members

- **The interface.** A JSON interface for members, the "fast download", takes a file's MD5 and the member's key, and answers an address to download the file from and the account's quota: the downloads left, and the downloads a day. Its other answers are 400 (a request it cannot read), 403 (the key is not a member's), 404 (no such file) and 429 (no downloads left). A file downloaded recently does not spend the quota again. This is as a source from 2023 gives it.
- **The key** is a secret setting of the source. It is sent only to the host set for the source, and never appears in a page, a log line, a job's payload or an error message; where it travels in a request's address, it is blanked in every message, as other keys in addresses are.
- **The quota.** Axis reads the quota from each answer and shows it on the source's row on Book sources, with when it was read. When none is left (429, or 0 left), Axis stops asking until the quota renews, the source's releases wait, and one notice says so. A 403 stops the source and is a notice that links to its row, where the page says that a paid membership is needed and links to the account page that shows the key (decision 14). A 404 refuses that release only.
- **Finding the MD5.** The site's search and file pages are behind a browser challenge that a member's key does not lift, and Axis passes no browser challenge ("Browser challenges", below). So Axis never searches Anna's Archive. It takes a file's MD5 from a Library Genesis search result, or from a file that Axis already identified and whose MD5 it knows.
- **Settled before the code, by one request with the owner's key, on the owner's word:** whether the interface for members is itself behind the challenge, and the shape of its answer today, since the source read is from 2023; and on which hosts its download addresses are. If the interface is behind the challenge, the download for members cannot be used, and this part is dropped and the plan says so. Nobody contacts Anna's Archive for this plan before then.
- **The download address** that the answer gives is fetched over HTTPS only, at a public address, with no redirect followed, and with nothing of Axis's sent to it: no key, no cookie, no header but the User-Agent. When the request above shows that the addresses are on hosts other than the one set, the definition's fetch step names that it takes the address from the answer, for that one step only, and the file is checked as any direct download.

#### Hosts that move

The hosts of Library Genesis and Anna's Archive are settings with no default. The project names no address of theirs and does not keep one current. A source whose host is not set cannot be switched on, and its row on Book sources says to set it. Their domains change and are seized (see the table above), so a host may answer with a page that is not the source's: a parked domain, a notice of seizure, or a site that imitates the source. An answer that is not of the shape that the definition reads is never taken for "nothing found": the source rests for an hour, and its row says plainly that the host it names does not answer as the source does and may be parked or seized, and that an administrator sets another host. Axis never looks for a new host by itself.

#### Browser challenges

Axis never solves a browser challenge or a captcha, never automates or imitates a browser to pass one, bundles no browser and calls no challenge solver. A source that answers with a challenge rests for an hour and is a notice. This is a stated non-goal. A later decision by the owner could add an outside solver that the owner runs beside Axis; that decision is not taken, and nothing in this change prepares for it.

#### IRC (stage 6b)

Owner's decision (2026-12-15), which reverses "IRC is not HTTPS and is out of scope": the owner uses IRC with good results. What is planned, for the design pass of stage 6b to start from:

- **Settings.** The network, by default IRCHighway at its TLS port, and the channel, by default `#ebooks`, are both settings. The nickname is a setting whose default is made up and names no person and no installation: a plain word and four digits drawn again at each connection, such as `reader4821`. The network's host is added to `NAMED_HOSTS` with the code that names it.
- **One standing connection** while the source is on: TLS where the network offers it, with its certificate checked, joining the channel. A lost connection is made again by itself, after a pause that grows from 30 seconds to 30 minutes. Its state (connected since when, or trying since when and why) is on the source's row on Book sources, and it is a notice only when it stays down for an hour.
- **Searches in the background.** A search is queued, and no page waits for it. Searches are sent one at a time and spaced to the channel's pace and its rules: at least a minute apart by default, and the design pass reads the channel's rules and sets the default. The search bot answers with a list sent as a file (believed: a ZIP that holds a text file, one line for each file, with the command that asks the bot that holds it, the file's name and often its size). The list is unpacked and read within bounds, each file's name is read by the book name reader of stage 1b, matched to the wanted book by the rule of section 4, and judged by the profile.
- **The file.** For the release chosen, Axis asks the bot that holds it once, as the list says, and receives the file by DCC into the work area of the built-in direct client, which checks it as any direct download.
- **The manual search** on a book's page shows the releases of the indexers and the HTTPS sources at once, and IRC's beside them as the list arrives, each with its verdict, through a part of the page that htmx asks for every few seconds, as the Hardcover sign-in does. The page has no script of its own.
- **The scheduler.** Assumed, and the design pass may change it: the scheduler asks IRC for a wanted book only when its last search of the other sources found nothing acceptable, so that the channel's pace is spent on books that nothing else has, and a search by hand asks IRC at once. An acceptable IRC release that arrives after the search ended is grabbed when it arrives, if the book still has no grab.

The design questions, and the conservative answers that the design pass starts from:

1. **Which offers Axis takes.** Only an offer of a file that Axis asked for: from the nickname it asked, of the file name it asked for (for a search, the name the search bot gives its lists), of about the size expected (within the profile's largest size, and within 10 percent of the size the list gave, when it gave one), and within a window after the request (10 minutes for a search's list, 2 hours for a book, which a bot may hold in its queue). Every other offer is ignored: no answer, no connection, nothing written.
2. **Passive or active DCC, and outward only.** In a DCC SEND as most clients make it, the sender listens and the receiver connects to the address and port that the offer names. Axis takes only such offers, so it connects outward and never listens on a port. A passive offer (port 0 and a token), which would need Axis to listen, is refused, and the source's row says that the bot offered passive DCC only. If the channel's bots turn out to offer passive DCC only, the source needs a port that Axis listens on and that the internet reaches, through the VPN's port forwarding when there is one: that is out of scope, and needs the owner's decision and a change of its own. The address that an offer names is untrusted: Axis connects only to a public address (never a loopback, private, link-local or reserved one), on a port from 1024 to 65535.
3. **Bounds on size and time.** An IRC line is at most 512 bytes, and Axis asks for no IRCv3 capability that makes lines longer; a longer line is dropped. A server that does not answer a ping within 5 minutes is left, and the connection is made again. A search bot's list is at most 4 MiB as received, 16 MiB unpacked and 20,000 lines. A book's transfer is never longer than the offer's stated size, which is within the profile's limit; no byte for 2 minutes ends it, and it ends within an hour.
4. **Resume and retry, without asking twice.** A bot is asked for one file once, and not again while it holds the request in its queue. A transfer that breaks is tried again at most twice, an hour apart, each time by one new request. When the bot's new offer is the same file and size, Axis resumes from the bytes it has (DCC RESUME and DCC ACCEPT, as mIRC defined them), and otherwise starts over. Whether the channel's bots answer DCC RESUME is not known; without it, Axis starts over. After the third failure the release is put on the blocklist.
5. **The received file is untrusted.** It goes through the checks of any direct download (size and first bytes) and then the import's check from inside, as any book, before it is filed.
6. **Archives, unpacked within bounds.** A ZIP (a search bot's list, and some books) is unpacked into the work area within the bounds of the EPUB reader of stage 1c (GIO's raw deflate, the number of entries, the sizes, no entry whose path has `..` or starts with `/`). A ZIP that holds more than one book is a pack, and is blocked. A RAR, or any other archive, is not unpacked: Axis has no reader of RAR files, and a new one is a new parser of hostile input that this change does not add. Such a release is refused with the reason.
7. **Outbound.** The IRC connection and each DCC transfer are of the book sources' traffic kind and bound by the outbound binding as an indexer's traffic is. They are not made by `src/core/axis-http.c`, so the same check is made on their socket before connect, and nothing is sent another way while the interface is down.
8. **In the clear.** DCC transfers are not encrypted. What they carry is checked as any book. The nickname and the searches cross the network inside TLS when the network offers it, and in the clear otherwise, which the source's row says.
9. **What a client must answer.** Some networks ask a client's version when it connects. The design pass reads the network's rules for what a client must answer, and Axis answers nothing else.

With stage 2b's mail client, IRC brings Axis's first protocols that are not HTTP. It is the first that keeps a connection open, reads lines from many strangers, and connects to an address that another party names. So it gets the book sources' traffic kind and the binding, fuzz targets for an IRC line, a DCC offer and a search bot's list, a design pass reviewed by someone who did not write it before any code, and a review of the code.

## 6. Import and the two hand-over modes

A finished book's download goes through the shared import, with the module's decision:

1. **Find the book's file.** Files of a book format are the candidates; images, `.opf`, `.nfo` and text files are left. Several files of one work in different formats: the first in the profile's order is taken, the rest are left with the download. Files of more than one work: the import is blocked as a pack, and a person assigns a file by hand.
2. **Read it from inside.** The reader is bounded in size, depth and time, never follows a link inside the file, and has a fuzz target for each format.
   - EPUB: a ZIP whose first entry is `mimetype` with `application/epub+zip` (since section 6f, a `mimetype` entry anywhere in the ZIP, stored or deflated, with exactly that content). Its `META-INF/container.xml` names the package document, whose `dc:title`, `dc:creator`, `dc:language` and `dc:identifier` are read. An EPUB is locked by DRM when `META-INF/encryption.xml` names an algorithm other than the two font obfuscations, or `META-INF/rights.xml` or `META-INF/license.lcpl` is present. The ZIP is read through GIO's raw deflate (`GZlibDecompressor`), so no new library is needed. XML is read by libxml2 without network access and without entity expansion.
   - MOBI and AZW3: the PalmDB header, the MOBI header and its EXTH records (100 author, 503 title, 104 ISBN, 524 language). A file is locked when the PalmDOC header's encryption field is not 0. KFX is refused as a format Axis does not file.
   - PDF: the header and the trailer only. A file with an `/Encrypt` dictionary is locked. A PDF's own title and author are often empty, so a PDF is matched by its release and its size alone, and its page says so.
3. **Judge it.** The file's format must be one its name states (`.epub` is an EPUB). Its title and authors, where it gives them, must fit the work by the matching rule above, and its language a language of the profile; an ISBN it gives must be an edition of the work or unknown to the provider. A contradiction blocks the import with what the file says and what the book is, and "Import anyway" is the person's (the existing "import-all-anyway" rule).
4. **Place it,** as the folder's mode says.

**Keep the book here.** The file is placed through the volume write layer, moved or hardlinked by `import.take_files` as any import, as `<Author>/<Title>/<Title> - <Author>.<ext>`: the first author's name as the provider gives it, the title without its subtitle, each made safe for a file name as the import makes a film's. Two works of one author with the same title get the first year after the title in both names: `<Title> (<Year>)`. A file is never placed over another.

**Hand it to Calibre-Web-Automated.** What Calibre-Web-Automated does with its ingest folder, read in its documents and source on 2026-12-15:

- The folder is `/cwa-book-ingest` in its container. "All files placed here are REMOVED AFTER PROCESSING." A copy goes to its own `processed_books` folders, one of them for files that failed.
- It takes about 28 formats, EPUB, AZW3, AZW, MOBI and PDF among them, and by default converts every book to EPUB.
- It watches with `inotifywait`, recursively, for a closed write and a move into the folder, and reads what is there at start. With `NETWORK_SHARE_MODE` or `CWA_WATCH_MODE=poll` it looks every 5 seconds instead. NFS is not supported since its version 3.
- It passes over names that end in `crdownload`, `download`, `part` and `uploading`, deletes such files after 120 minutes, and waits up to 15 minutes for no process to hold the file open for writing. Its README warns that downloading straight into the folder "can cause duplicate imports and potentially a corrupt database".
- The first subfolder's name is taken for the name of a user to send the book to.
- A duplicate is added as a new record by default (`calibredb add --automerge` with `new_record`).
- Files must be owned by a user, not by root.
- It has no API for ingest. A page of its own runs the ingest on demand, behind its login.

The hand-over follows from that:

0. **Which kind of folder, said plainly.** The form of a Books library folder (added under Storage, changed on the folder's page) asks which of two kinds the folder is, and says under each what follows from it, so that nobody points Axis at a library application's ingest folder as if Axis kept it, or the other way round:
   - **A folder Axis keeps itself.** Axis files each book in it as `Author/Title/Title - Author.ext` and keeps the file there. A book's page offers its file (Download, Send to Kindle and Read, from stage 2b). Stage 3 recognizes books already in it, and Duplicates lists a second file of a work. Another program should not move or rename what is in it.
   - **An ingest folder that a library application watches** (Calibre-Web-Automated first). Axis puts each checked book at the top of it in one step, and the application takes it and removes it from there. Axis keeps no copy, so the book is read through the library application, not through Axis: a book's page says "Handed over" and offers no Download, Send to Kindle or Read. The folder must not be the volume's top, the scanner leaves it out, and the application's user must be able to delete files in it.
   - Stage 3 adds a third kind, **a Calibre library that Axis only reads** (section 7), and the form says what follows from it in the same way.
1. **Where.** The ingest folder is a Books library folder whose mode is "Hand it to Calibre-Web-Automated". It must be on a known volume and must not be the volume's top, so that the volume's marker and work area are never inside the watched folder. The scanner does not index it.
2. **In one step.** The import writes the checked file into the work area of the ingest folder's volume (`.axis-work`), copying it there from another volume when it must, flushes and verifies it, and renames it into the ingest folder, at its top and never in a subfolder, as `<Title> - <Author>.<ext>`, never over a name. Calibre-Web-Automated sees one move into the folder and a whole file.
3. **Readable by the application.** The file is written readable by others (mode 0644), and the guide says that the application's user must be able to delete files in the folder.
4. **Recorded.** The hand-over is recorded with the name, the size, the inode and the SHA-256, and the download's own file is retired as after any import that moved a file. Axis keeps no second copy.
5. **Watched.** Axis looks for its file by name, size and inode at most once a minute for the first hour and hourly after that. Gone means taken: the book is Handed over. "Taken" means only that the application processed the file; whether it imported it, converted it or set it aside as failed, the ingest folder does not say (stage 3 can). Still there after `books.handover_wait` (one hour) is a notice on the book's page, which offers "Take it back": Axis moves its own file, still the same by inode and size, into the recycle folder of its volume.
6. **Duplicates.** Because the application's default makes a new record for a duplicate, Axis hands over a book only when it has no record of a hand-over taken for the same work, and, with stage 3, only when the application's library does not hold the work.

## 6b. A book in a person's hands (stage 2b)

Added by the owner on 2026-12-15, after first using stage 1a, as a stage of its own right after the hand-over. It is numbered 2b so that the stages after it keep their numbers. It covers a book whose file Axis keeps in a folder of its own: a book handed over to a library application is read there, and its page says so.

This stage brings **Axis's first mail client and its first reader**. Each gets its own design pass, written before any code, as a section of this document or a change of its own, and each design is reviewed by someone who did not write it before code is written. The code is reviewed again before it is merged. What follows is the plan that the design passes start from, not the design.

**Download.** A **Download** button on a book's page, for a file Axis keeps, for administrators, and in stage 7 for the household members who may make requests. Axis sends the file as an attachment under its filed name, read through the volume layer, with the content type of its format. A book with no file, or one handed over, has no button. (Changed by section 6c, question A5, default taken: the switch "May read and send books" gives Download to a household member in 2b; requesters never download.)

**Send to Kindle.**

- **Device addresses for each person.** On their own account page, each person keeps the addresses of their devices, each with a name ("Kitchen tablet"). A person sends only to their own addresses; an administrator does not see another person's. (Changed by section 6c: an administrator approves each address, and so sees the addresses on Sending books, never on the person's own page.)
- **Both ways of sending from the start**, chosen by an administrator under Books settings. (Changed by section 6c, question A1, default taken: SMTP only in 2b; the Gmail sign-in is designed and deferred to task 10.12.)
  - **An SMTP server**: server, port, user, and a password kept as a secret setting (never on a page, in a log line or in a job). TLS is required (implicit TLS or STARTTLS) and its certificate checked; a server that offers no TLS is refused.
  - **A Gmail sign-in**: Google's OAuth for sending mail, with the refresh token a secret setting, the access token in memory only, and the client set up as the Hardcover one was: the project registers one client with Google and ships its id, and a setting overrides it.
- **What was read about Gmail on 2026-12-15**, for the design pass. Google's device authorization grant, the one the Hardcover sign-in uses, allows only the sign-in, Drive and YouTube scopes, not Gmail's. So the Gmail sign-in needs another grant, and the design pass chooses it. The scope `gmail.send` is "sensitive", and Google gives a client in "Testing" publishing status refresh tokens that expire after 7 days, so the project's client needs Google's verification before administrators can rely on it. Gmail's scope for full access to the mailbox, which SMTP with OAuth would need, is "restricted", so the plan is to send through the Gmail API with `gmail.send`, not through Gmail's SMTP. Google keeps at most 100 refresh tokens for each account and client, and drops the oldest without a warning.
- **Which way to send, recommended.** With those facts, SMTP with an app password is the simple route for a Gmail account: Google offers an app password to an account with 2-Step Verification on (believed; the design pass reads Google's help page), and the administrator types it into the SMTP settings. Nothing is registered with Google or verified by it, and no token expires after 7 days or is dropped as the 101st. The Gmail sign-in stays in the plan by the owner's choice (2026-12-15), and the design pass designs both.
- **Limits.** Before a send, Axis checks the file against the smaller of the two limits: the mail service's and Amazon's for a personal document. A file over it is not sent, and the page says why. Believed until read from Amazon's page: 50 MB for an e-mail, that Amazon takes EPUB by e-mail and converts it itself (MOBI no longer, and AZW3 not), and that the sender must be on the approved list (below). The design pass reads Amazon's page and confirms them.
- **No converter.** Because Amazon converts an EPUB itself, an EPUB-first library needs no converter, and this change has none (decision 13). A book whose only file is a MOBI or an AZW3 is filed as it is; its page says that it cannot be sent to a Kindle by e-mail as it is, offers no Send to Kindle, and offers Download. A converter, run as a separate program in the helpers' sandbox on a copy, is a possible later change that needs the owner's decision. This plan makes no claim about the licence of any converter. (Changed by the owner on 2026-12-17, decision 13: a book of the MOBI family is sent as the EPUB copy that stage 2c makes, section 6e, which also reads libmobi's licence. Until its copy is ready, the page says so and offers no Send.)
- **A repaired copy.** Amazon refuses some EPUB files for faults that other readers forgive. The ones known: a document without its UTF-8 declaration, a link of the contents that points at a body element by its id, a missing or malformed language tag in the package document, and an image element without a source. Before Axis mails an EPUB, it copies the file into the work area of its volume and repairs those faults on the copy: it adds the declaration to a document that is valid UTF-8 without one (a document that is not valid UTF-8 is not repaired, and the book is not sent), points such a link at its document without the fragment, sets the language tag from the book's language as Axis knows it (the file's own when it is well formed, else the matched edition's, else the profile's first), and removes an image element without a source. The filed book never changes, and the copy is removed after the send. The repair is Axis's own code, bounded as the EPUB reader of stage 1c is, with a fuzz target. It is Axis's first writer of ZIP files: `mimetype` first and stored, the other entries deflated through GIO's `GZlibCompressor`. A copy that cannot be repaired within bounds is not sent, and the page says why. The list of faults comes from the research for the revision of 2026-12-15 and is believed; the design pass confirms it with Amazon's own words where Amazon gives them.
- **Send when it arrives.** Off by default. On a book's page, or on a followed series or author, a person may choose "Send to <device> when it arrives", for one of their own device addresses. When the book is filed in a folder that Axis keeps, Axis sends it once, for that person, with the same checks, limits and record as a send by hand. A book handed over, or one that cannot be sent as it is, is not sent, and the book's history says why. One person's choice never sends to another person's device.
- **The approved sender.** Amazon delivers mail only from an address on the person's "Approved Personal Document E-mail List". The page where a person adds a device address shows the address Axis sends from, and says to add it at Amazon first.
- **Where to get it** (decision 14). The page where a person adds a device address says where Amazon shows a Kindle's address and where the approved senders list is: believed to be the Preferences tab of Amazon's "Manage Your Content and Devices", under "Personal Document Settings", and the device's own settings. Amazon's pages differ by country store, so the design pass decides between a link made for the store the person picks and the steps written out. The SMTP settings link to Google's page where an app password is made. The Gmail sign-in's setting for an administrator's own client links to the page of the Google Cloud console where a client is made, with the steps.
- **Recorded.** Each send is an event of the book: who sent it, when, to which named device (not the address), whether by hand or because it arrived, and the result. Sends are limited for each person and day, sends when a book arrives included.

**Reading in the browser.**

- **Plain chapter pages**, made on the server from an EPUB that Axis keeps, through the bounded EPUB reader of stage 1c: its spine gives the chapters, and a long chapter is split into pages of a bounded size.
- **Sanitized to a strict allowlist.** Each chapter's XHTML is read with libxml2, without network access or entity expansion, and rebuilt from an allowlist of elements (paragraphs, headings, emphasis, lists, quotations, simple tables, line breaks, images and links within the book) and of attributes (a link's target and an image's source, both rewritten, and an image's alternative text). Everything else goes, its text kept where it has some: script, style, the book's own CSS, forms, frames, objects, SVG, event attributes, and links out of the book. The page is styled by Axis's own stylesheet and themes.
- **Images through Axis.** An image of the book is served by Axis from the EPUB, at an address under the book's page, for signed-in people only, after a check of its type (JPEG, PNG, GIF or WebP) and its size. Nothing of the book is served as it is.
- **The place kept for each person.** Axis keeps the last page each person opened, and the book's page offers "Continue reading".
- **No script and the content security policy unchanged.** Links between pages do the work, and htmx attributes of the library already shipped are allowed. The policy is not loosened for the reader.
- EPUB only. A MOBI, AZW3 or PDF file is offered for Download and not read in the browser. (Changed on 2026-12-17: a file of the MOBI family is read through its EPUB copy, section 6e. A PDF is still Download only.)

**Out of scope for now: OPDS.** An OPDS catalogue served by Axis, for reading applications to browse and download from, was offered with this stage and not chosen; it may come later. Also out of scope: syncing a reader's place with Kobo devices or KOReader, shelves, and anything that exposes Axis to the internet beyond what it serves today.

**Why the design passes and the reviews.** The mail client holds a person's mail credentials, or a Google sign-in with a sensitive scope, and sends traffic that is not HTTP, which must keep to the outbound binding as HTTP does. The reader puts a book's own content, which can be hostile, inside Axis's pages under Axis's own origin: its allowlist is a security boundary. The repair rewrites a hostile file into a new one. The review of the mail client follows the password and the refresh token through every request and log line, and tries a server that offers no TLS or a wrong certificate. The review of the reader tries a book with script, event attributes, `javascript:` and data addresses, CSS, SVG, external images, entities, a path with `..` in it, and a chapter that is too large. The review of the repair tries a ZIP bomb, an entry with `..` in its path, a document in another encoding, and checks that the filed file is the same byte for byte after a send.

**The designs.** The two design passes are written: the mail client, with the device addresses, the repaired copy and "send when it arrives", is section 6c, and the reader is section 6d. Both were reviewed on 2026-12-16 by someone who did not write them (task 10.3) and revised for every finding; each section ends with where each finding is answered. The state table and the data model of section 6c were then read a second time, by someone who wrote neither (task 10.92), and section 6c was revised again for that reading's findings. Where they depart from the plan above, they say so. The departures, in short:

- an administrator approves every device address and so sees the addresses that wait (the plan said an administrator does not see another person's);
- an administrator decides for each person whether they may read and send books, and the same switch gives Download in 2b (the plan: from stage 7; question A5, default taken);
- the Gmail sign-in is designed and not built in 2b (question A1, default taken): SMTP with an app password of an account made only for Axis's sending is the one way built;
- a PDF is sent to a Kindle as it is;
- Amazon's pages are written out as steps, with no link;
- the repair reads the filed file once into a copy and works only on that copy; it also removes the fragment of every link to a body's id, not only those of the contents; and it copies as stored, never edited, a document that Axis's strict reader refuses, saying so on the page;
- no notice is made about a person's send; one notice names the mail server (question A10, default taken);
- chapters are read by Axis's own bounded XML reader in an XHTML mode, not by libxml2, as stage 1c already reads the package document.

## 6c. The mail client: design (stage 2b, task 10.1)

Written on 2026-12-16, before any code, for the review by someone who did not write it (task 10.3). Section 10 of `tasks.md` names the two design passes of stage 2b "the mail client" and "the reader", the same two that the owner's decision of 2026-12-15 expects: sending a book by mail to a Kindle address, by SMTP and by a sign-in to Gmail, and reading a book in the browser. This section is the first, and it holds what task 10.1 puts in it: the device addresses and who approves them, the two ways of sending, the limits, the message, the repaired copy, the send and its record, "send when it arrives", the outbound binding, and where to get each thing. Nothing here was checked against Amazon or Google, and nobody contacted either for it. What it says of them is marked **believed**, with what would confirm it, and is listed again under "Believed and not confirmed".

**Revised after the review.** The review of 2026-12-16 (task 10.3) found six places where a builder would have had to guess (M1 to M6) and seventeen things to change (S1 to S17), with notes (N1 to N15). This section is revised for each of them, and its last part, "The review's findings, and where each is answered", says where. Where a fix differs from the one the review offered, the section says why. The state table of "The send" and the data model of "What is stored" were then read a second time, by someone who wrote neither, against the job queue's code (`src/jobs/axis-job-lifecycle.c`, `src/jobs/axis-job-queue.c`, `src/web/axis-web-jobs.c` and `src/core/axis-module.h`), before the mail client's code (task 10.92). That reading found five things to change before code (M1 to M5) and ten more to change (S1 to S10), each checked here against the code it cites. This section is revised for each, and its last part, "The second reading's findings, and where each is answered", says where and where a fix differs from the one offered; in the text, they are "second reading, M1" and so on, to keep them apart from the review's. Where the review and this design agreed on a question for the owner, the agreed answer is the default, and the question stays under "Decisions for the owner" marked "default taken".

### What it does

A person who may take books (below) sends a book that Axis keeps in a folder of its own to one of their own device addresses, which an administrator approved. Axis reads the filed file once into a copy in the work area of its volume, checking its SHA-256 as it reads, repairs a second copy when the book is an EPUB, builds one message with the copy as its only attachment, and hands the message to one mail server over TLS (SMTP). "Sent" means that the server took the message. Nothing else is mailed, and nothing in Axis receives mail. The Gmail sign-in is designed below and is not built in stage 2b (question A1, default taken).

### Decisions

| # | Decision | Reason |
|---|---|---|
| M1 | A book is mailed only to a device address that an administrator approved, whose domain is on a list (`books.device_domains`, by default only addresses that end in `@kindle.com`), and that belongs to the person who sends. An address that an administrator adds for themselves is approved by that act. | Owner's constraint. Axis holds a household's mail account, and must not become a way to mail anyone. |
| M2 | An administrator decides for each person whether they may read and send books: a switch, "May read and send books", on the person's page under Users, off by default. Administrators always may; a requester never. The switch gives Download too (question A5, default taken). | A household has children and guests. Reading or sending a whole book is more than seeing that it exists, which every user may. |
| M3 | SMTP over TLS is the one way of sending built in stage 2b, and the recommended way for a Gmail account: an app password of an account made only for Axis's sending. The Gmail sign-in is designed in full below and deferred to a task of its own (10.12, question A1, default taken). | "Gmail: what is possible", below. |
| M4 | TLS always: implicit TLS or STARTTLS, the server's certificate checked against its name, TLS 1.2 or later. No setting turns any of it off. | Owner's constraint. The password crosses the network. |
| M5 | Nothing taken from a book reaches a header of the message except the attachment's file name, written in a form that cannot hold a line break, a quote or a semicolon. The subject is fixed. | Header injection is ruled out by how the message is made, not by a filter. |
| M6 | A send is a job whose payload is the send's id only. Axis writes the final line of a send's message once at most, only from a run that moved the send from `sending` to `ending` under its own lease, in a transaction that committed. Once that run has begun the final line, the send leaves `ending` only for `sent` (a 2xx), for `failed` on the server's own refusal (a 4xx or a 5xx), or for "not known" (anything else, any stop, cancel, shutdown or lost lock included), and Axis never sends it again (the state table, under "The send"; question A12). | A book mailed twice is worse than one that a person sends again by hand. |
| M7 | The mail client runs inside the daemon. No program is started, and nothing passes through a command line. | Owner's constraint on secrets. |
| M8 | Mail is a traffic kind of its own, bound as a metadata provider's traffic is: under the scope "internet" when its server's address is public, under "all" always. | Owner's constraint: outbound only, under the binding. |
| M9 | Amazon's pages are written out as steps, with no link. Google's App passwords page is linked. | Believed: Amazon's addresses differ by country store; Axis cannot confirm any of them (question A3). |
| M10 | The repair edits the bytes of the few documents it must change and could read whole, and copies every other entry of the ZIP as it is stored. A document that Axis's strict reader refuses is copied as it is stored, never edited, and the send goes on with the page saying so. | The less the copy differs from the filed book, the less the repair can break or hide. Axis never changes what it does not understand. |
| M11 | The filed file is read once, whole, into a copy in the work area, and hashed from the same bytes. Everything after that reads only the copy. | A file replaced between a check and a later read cannot be sent unchecked. |
| M12 | No notice is made about a person's send. One notice names the mail server when the server or its settings fail sends (question A10, default taken). | A notice links to where it can be acted on. An administrator cannot act on another person's send, and a person follows their own on the book's page. |

### Who may send, and to which addresses

| | Administrator | User with "May read and send books" | User without it | Requester |
|---|---|---|---|---|
| Keep their own device addresses | Yes, approved when added | Yes, each waits for an administrator | No | No |
| Send a book to their own approved address | Yes | Yes | No | No |
| "Send to <device> when it arrives" for their own device | Yes | Yes | No | No |
| Read in the browser (section 6d) | Yes | Yes | No | No |
| Download | Yes | Yes (question A5, default taken) | No | No |
| Approve, refuse or revoke an address | Yes | No | No | No |
| Set up sending | Yes | No | No | No |

A requester signs in through the request portal only, which has no books before stage 7 and no reading, sending or download in this change.

**Device names.** On their account page (`/account`, "Your devices"), a person who may take books keeps up to 10 addresses, each with a name of their own: 1 to 60 characters, such as "Kitchen tablet", unique for that person with case ignored. A name holds no control character, and the bidirectional controls (U+061C, U+200E, U+200F, U+202A to U+202E, U+2066 to U+2069) are taken out as it is typed, so that a name cannot be made to read as another on Sending books (N13).

**Device addresses.** One rule, `axis_book_device_address_check()`, checks an address and writes it in lower case. Anything else is refused as it is typed, with the rule:

- ASCII only, at most 254 bytes in all, and exactly one `@`.
- A local part of 1 to 64 characters, each a letter, a digit, `.`, `_`, `+` or `-`, with no dot at either end and no two dots together. Not `%`: believed, some relays send `a%b@c` on to `b` (the "percent hack"), and a Kindle's address is believed never to need it. So no quote, comment, space, comma, `<`, `>`, CR or LF can pass.
- A domain of at least two labels joined by dots, each label 1 to 63 letters, digits and hyphens with no hyphen at either end, at most 253 bytes, with no dot at its end. An `xn--` label is taken as written and never shown decoded.

The same rule checks `books.mail_from` when it is saved and when a session begins, and checks the stored address of the device when a send's job begins and in the transaction that writes `ending` (below), so that an address changed in the database by hand is refused there too. This rule is the only thing that keeps CR, LF, `<` and `>` out of `MAIL FROM`, `RCPT TO`, From and To, and it has a test of its own (`/books/devices/address-form`). The column also has a CHECK of the same form, so that the database refuses such a row.

An address also:

- must have a domain of `books.device_domains`, matched whole: with `kindle.example` on the list, `a@kindle.example` is taken and `a@other.kindle.example` is not. The setting is a list of domains, in lower case, written without the `@`; its default holds only Amazon's. Believed: a Kindle's address ends in `@kindle.com`, and Amazon has used other domains for some country stores; an administrator adds those. When an administrator adds a domain, Sending books warns that every address on it can then be approved, so that a general mail domain opens every address there (question A7).
- is unique for its person. Two persons may hold the same address, such as a household's shared Kindle: Sending books then marks the row "also a device of <the other person's name>", while it waits and after, so that an administrator who approves it knows (S7).
- is never changed. A person removes it and adds another, which waits again.
- waits ("Waiting for an administrator") when a person who is not an administrator adds it, and is approved at once ("Approved by you") when an administrator adds it for themselves.

An administrator sees every address that waits on Sending books (`/books/sending`), with the person, the device's name and when it was added, and approves or refuses it. An approved address can be revoked there. Each approval, refusal and revocation is recorded with who and when. This departs from section 6b, which said that an administrator does not see another person's addresses: an administrator must read an address to approve it. An administrator sees another person's addresses on Sending books only, never on that person's account page, and never sends to them. An administrator who sends to a child's Kindle keeps it among their own devices.

**An administrator made a user.** In the transaction that makes an administrator a user, the addresses that the person approved for themselves go back to waiting, and Sending books lists them again (N10; `/books/devices/demoted`).

**At send time.** When a send is asked for, when its job begins, and in the transaction that writes `ending`: the device must still exist, belong to the person who asked, be approved, and have a domain still on the list; the person must still exist, not be disabled, and be allowed to take books; the book and its file must still exist; and the way of sending must still be the one the run began with. When any of these fails, the end of the message is not sent, the send is `failed` (or `not_sent`, for a send when it arrived), and the book's page says which (S17).

The transaction that writes `ending` checks what the send's own row names, and holds what it checked until it commits (second reading, S2), so that a change committed between its check and its commit cannot be missed:

1. It reads the send's `user_id`, `device_id`, `book_id` and `book_file_id`.
2. It reads, `FOR SHARE`, the person (`app_user`, by that id), the device (`book_device`, by that id and that person), the book's file (`book_file`, by that id and that book), and the rows of `books.mail_way` and `books.device_domains` in `setting`, a setting without a row being its default. A locking read under READ COMMITTED reads a row's latest committed version, so a revocation, a demotion, a switch turned off or a setting saved that committed before it is seen; and a change of a row it read waits for this transaction to end. The rows are read in the order in which a removal's cascade reaches them (the person before the device, the file before the send), so that a removal and this transaction wait for each other and never deadlock.
3. It checks them, and changes the send from `sending` to `ending` by statement 2 of "The send", with `user_id`, `device_id` and `book_file_id` still the ones it read, under a lock timeout of 10 seconds and a statement timeout of 30 ("The session", step 7).

A removal or a change that comes once this transaction has read its rows waits for its commit, and is then too late to stop the final line, which follows the commit at once.

### The two ways of sending

An administrator chooses the way on Sending books (`books.mail_way`: `off` or `smtp`; `off` by default; the deferred Gmail sign-in adds `gmail`). While it is off, no Send button is shown, a send when a book arrives is `not_sent` with the reason "sending books is off", and the book's page says why (`/web/books/mail-off`).

#### SMTP

What the person needs:

| Setting | What it holds | Notes |
|---|---|---|
| `books.smtp_host` | The server's DNS name. | From the mail provider's help page for mail apps. Labels as for a device address's domain, at most 253 bytes. An IP address is refused, because the certificate is checked against the name (N7); a relay on the local network is set by its DNS name. |
| `books.smtp_port` | The port, 465 by default. | 465 for implicit TLS, 587 for STARTTLS. |
| `books.smtp_security` | `tls` or `starttls`. | Its default follows the port. There is no value without TLS. |
| `books.smtp_user` | The user name. | Empty for a relay that takes mail without a sign-in, which is then still sent over TLS. |
| `books.smtp_password` | The password. | A secret setting: write-only, shown as set or not set. The deployment may give it from an environment variable or from a file that one names, which keeps it out of the database and its backups; the guide recommends that. |
| `books.mail_from` | The address Axis sends from. | The address that each person adds to Amazon's approved list; for Gmail, the account's own address. Checked by the rule of a device address, without its list of domains. |

Where to get it, on Sending books: for any provider, that the server, the port and the security are on the provider's help page for mail apps; for a Gmail account, the steps of an app password, written out, with a link to the App passwords page of the Google Account. The steps: make a Gmail account only for Axis's sending, not a person's own mailbox (below); turn on 2-Step Verification (believed to be needed); open App passwords; make one named "Axis"; type its 16 letters in the password field, or give them to the deployment from a file; type the Gmail address as the user and as the address Axis sends from; take the server's name and port from Google's help page for mail apps (believed: port 465 with TLS, and 587 with STARTTLS). Believed: an account with Google's Advanced Protection, or a work or school account whose administrator does not allow it, cannot make an app password; the page says so. The steps and the link are confirmed by a person, by hand, in the build's pull request.

**Why an account only for sending** (S14). Believed: an app password gives IMAP, POP and SMTP access to the whole mailbox, reading and deleting mail included. A secret setting is stored in the database as it is, by design (`src/core/axis-settings.h`: a key on the same host would protect nothing), so every backup of the database would hold full access to that mailbox. An account made only for Axis's sending holds nothing but what Axis sent, and a password given from a file is in no backup of the database. The page and the guide say both.

**Read once for each try** (second reading, S10). A run reads `books.smtp_host`, `books.smtp_port`, `books.smtp_security`, `books.smtp_user`, `books.smtp_password` and `books.mail_from` once, when its try's session begins, and uses what it read for the whole session. A change saved while a session runs applies from the next try, and Check the server reads the settings as they are when it is pressed. `books.mail_way` and `books.device_domains` are read again, under their locks, in the transaction that writes `ending` ("At send time").

The session (RFC 5321, RFC 3207 for STARTTLS, RFC 4954 for AUTH, RFC 1870 for SIZE, RFC 3463 for enhanced status codes):

1. **Connect** through the mail traffic's binding (below), within 30 seconds.
2. **TLS.** With `tls`, the handshake comes first. With `starttls`: read the greeting, send `EHLO`, and require `STARTTLS` among the capabilities, or leave saying "the mail server does not offer TLS, and Axis sends mail only over TLS"; send `STARTTLS` and require 220; leave when any byte follows that answer before the handshake (text injected before TLS); after the handshake, forget every capability and send `EHLO` again.
3. **The certificate.** GIO's TLS client, with the server's name as set (never its address) as the identity. Any validation error ends the session before anything else is sent. After the handshake, a protocol below TLS 1.2 (`g_tls_connection_get_protocol_version()`, GLib 2.70 or later) ends it too. A relay with a private certificate authority is trusted by adding that authority to the container's trust store, as for any HTTPS service Axis reaches. No switch skips the check.
4. **Greeting.** `EHLO [127.0.0.1]`: an address literal that names nothing of the installation. Believed: submission servers accept it.
5. **Sign-in**, only inside TLS and only when a user is set: `AUTH PLAIN` when offered, else `AUTH LOGIN`, and no other mechanism. When neither is offered after TLS and a user is set, Axis leaves ("the mail server offers no sign-in that Axis uses"). A refusal (530, 534 or 535) fails the send without a retry and begins the notice of the mail server (below). Of an answer to AUTH, Axis keeps the code and its enhanced status code, such as `5.7.9`, and none of its text (N6): believed, Gmail answers `534 5.7.9` when an app password is needed, and the page says so from those codes.
6. **The limit and the envelope.** When the server lists `SIZE` with a number above 0 among its capabilities after TLS, that number is its limit. `SIZE` with no number, or `SIZE 0`, announces no limit (RFC 1870, section 4), so `books.mail_max_bytes` applies, as it does when the server lists no `SIZE`. The size compared is the message's size as RFC 1870 counts it: the octets that Axis writes after the answer to `DATA`, CRLF pairs included, before dot-stuffing and without the final line. Axis knows it exactly before `DATA`, from the headers, the text part, and the base64 of the copy in lines of 76 characters. A message larger than the limit is not sent ("the mail server takes messages up to N MB"), and the limit is kept for the page. Then `MAIL FROM:<from>`, with ` SIZE=<that size>` when the server listed `SIZE`, and `RCPT TO:<device address>`, one recipient, always.
7. **The message.** `DATA`, then the message (below), dot-stuffed, in lines of at most 998 bytes, written as it is encoded from the copy. **Line endings** (second reading, S3): every line ending that Axis writes before the final line is CRLF, and Axis writes no CR and no LF but in a CRLF pair, so that no server finds the end of the data before the final line, one that also takes a bare LF for a line's end included; the message builder refuses, as a fault of Axis, a CR or an LF that is not part of a pair. The message is written and flushed up to the CRLF that ends its last line. Then the run writes `ending` ("The end of the message", under "The send"): one transaction that checks again what "At send time" names, under its locks, and changes the send from `sending` to `ending` by statement 2. It runs with a lock timeout of 10 seconds and a statement timeout of 30 seconds, well inside the 5 minutes that a server should wait for more from its client (RFC 5321, section 4.5.3.2.7). The final line (`.` and CRLF) is written only after that transaction committed and changed one row, and then at once. When it changes no row, the connection is closed without the final line, and the server does not take the message (RFC 5321, section 4.1.1.4: a message is taken only at its end). When it fails, or its commit does not answer, the connection is closed without the final line too, and "The end not begun" says what the run writes.
8. **The answer to the final line** (second reading, M1 and M3). The run waits for it up to 10 minutes (RFC 5321, section 4.5.3.2.6), with the session's own cancellable, and no stop request shortens the wait. Every answer, and every lack of one, has one outcome:

   | What comes after the final line | The send |
   |---|---|
   | An answer whose code begins with 2 | `sent`. |
   | An answer whose code begins with 4 | `failed`: "the mail server said it did not take it", with its code. Not tried again (question A12, default taken). |
   | An answer whose code begins with 5 | `failed`: "the mail server refused it", with its code. |
   | An answer whose code begins with 3, such as a second 354 | `not_known`: an answer that does not fit the end of a message. |
   | An answer that the parser refuses: a first digit outside 2 to 5 (`1yz`, `0yz`, `6yz` to `9yz`), a second digit outside 0 to 5, no code, a line that is too long or not ended by CRLF, lines of two codes, or too many lines | `not_known`. |
   | No answer within 10 minutes; the connection or TLS closed or lost; any other error of the session | `not_known`. |

   After `failed` on such an answer, and after `not_known`, the book's page says that Send again can deliver a second copy if the server took the message.
9. `QUIT`. Its answer decides nothing.

Time limits: 30 seconds to connect, 2 minutes for each answer, 10 minutes for the answer to the end of the message, and 30 minutes for the whole session up to the final line; the wait for the answer to the final line is never cut short.

Answers are read by a bounded parser (`src/mail/axis-mail-reply.c`, with the fuzz target `tests/fuzz/fuzz-mail-smtp-reply.c`): a line of at most 1,000 bytes ending in CRLF, three digits, the first from 2 to 5 and the second from 0 to 5 (RFC 5321, section 4.2), then a space or a hyphen; at most 64 lines in one answer, all with one code (second reading, M3). Anything else ends the session as "the mail server's answer could not be read": a try that may pass before the end, and `not_known` after it. So every code that Axis keeps is from 200 to 559 with a second digit from 0 to 5, which the CHECK of `book_send.server_code` allows, and no record of a code can fail. An enhanced status code is kept only when its first digit is the answer's own and is 2, 4 or 5, as the CHECK of `server_status` allows. Of an answer, a page, the history or a job's error keeps the code, the enhanced status code when there is one, and at most 200 characters of its first line with control characters taken out, after the password, the user name and the base64 of the AUTH lines are blanked from it. Of an answer to AUTH, only the two codes.

**Check the server**, a button on Sending books, runs steps 1 to 5 and `QUIT`, sends no message, and says what it found: the TLS version, the name the certificate holds, the SIZE, the AUTH mechanisms, and whether the sign-in was taken. It runs at most once a minute. A check that passes ends the notice of the mail server; one that fails on the server or its settings begins it.

#### Gmail: what is possible

What was established on 2026-12-15 (section 6b): Google's device authorization grant does not allow Gmail's scopes; `gmail.send` is a sensitive scope; a client in "Testing" publishing status gets refresh tokens that expire after 7 days; Gmail's scope for SMTP with OAuth is restricted; Google keeps at most 100 refresh tokens for each account and client. Believed besides, and to be confirmed with a test Google account by a person before any code of the sign-in:

- Google retired the out-of-band flow, in which its page shows a code to copy, in 2022 (believed).
- A client of the type "Desktop app" may redirect to `http://127.0.0.1` at any port without registering the port (believed).
- Google gives a Desktop app client a client secret that it does not treat as confidential, and its token endpoint asks for it (believed).
- A client whose publishing status is "In production", with the user type External, gets refresh tokens that do not expire after 7 days even before it is verified; its consent screen warns that Google has not verified the app, and it is capped at 100 users (believed).
- A Web application client must redirect to an address on a public domain over HTTPS (believed), which an installation with no public address does not have.
- `gmail.send` does not allow reading the account's own address (believed), so the sign-in asks for `openid` and `email` too.
- Changing the Google account's password revokes its tokens that have Gmail's scopes (believed).
- Gmail takes at most 25 MB of attachments in a message, and the Gmail API's media upload at most 35 MB (both believed).

So, for a program with no public address, one grant is possible: the authorization code with PKCE (RFC 7636) and a loopback redirect, finished by hand. Axis never listens for the redirect. After the administrator allows Axis, their browser fails to open `http://127.0.0.1:<port>/?state=...&code=...`, as expected, and the administrator copies that address from the address bar into a field on Sending books. Whose client:

- **(a) The project's.** The project registers one Desktop client and ships its id and secret, as it did for Hardcover. Until Google verifies it for `gmail.send` (believed: a privacy policy and a home page on a domain the project proves, and a review by Google), the client is in testing: believed, at most 100 test users that the project names, and tokens that expire after 7 days. It cannot serve installations before it is verified, and after that the project answers to Google for every installation.
- **(b) Each administrator's own.** Each administrator makes a Desktop client in a Google Cloud project of their own and sets it "In production" without verification: one household, one user, and the warning screen passed by the person who made the client. Believed: its tokens do not expire after 7 days. The cost is about ten steps in the Google Cloud console, written out on Sending books.
- **(c) Testing status, with either client.** A sign-in again every 7 days. Not offered.

**The default taken (question A1): build SMTP, and do not build the Gmail sign-in in 2b.** SMTP with an app password sends from a Gmail account with no client, no console, no verification, no warning screen and no token that expires, and it serves every other mail provider too; its secret is one password. The Gmail sign-in adds a second transport (the Gmail API), a second secret (a refresh token, and a client secret), a sign-in finished by a pasted address, and about ten steps at Google for each administrator, to reach the same Kindle. Its gain is in what its secret can do (S14): believed, an app password opens the whole mailbox, reading and deleting mail included, and is stored in the database as it is, while a `gmail.send` token can only send. The default holds because the guide recommends an account made only for Axis's sending, whose mailbox holds nothing of a person's, and a password given from a file, which is in no backup of the database; with both, an app password exposes little more than a `gmail.send` token would. The sign-in becomes worth building when app passwords stop working for the owner's account (believed: Google has retired sign-ins by password alone before), or when the owner wants no password of the account stored at all. Then it is built as (b), as task 10.12, in a pull request of its own.

#### The Gmail sign-in: designed and deferred (task 10.12)

Not built in stage 2b (question A1, default taken). This design is kept for task 10.12, which builds it after stage 2b and only on the owner's word, in a pull request of its own that someone who did not write it reviews, with a migration of its own (`book_mail_signin`) and its own spec requirements. Stage 2b's code, migration, pages and tests have none of it.

- **Settings.** `books.gmail_client_id` (not secret); `books.gmail_client_secret` (a secret setting); `books.gmail_refresh_token` (secret and internal, as Hardcover's: never on the Settings page, never given by the deployment). The sign-in's state without its token (since when, how it ended) is a row of `book_mail_signin`, as `meta_signin` keeps Hardcover's. The access token is in memory only.
- **Where to get it.** Sending books writes out the steps: make a project in the Google Cloud console; switch on the Gmail API; set up the OAuth consent screen with the user type External, the scope `gmail.send`, and the publishing status "In production"; make an OAuth client of the type "Desktop app"; type its id and secret here. It links to the Credentials page of the console, and says that Google's sign-in will warn that it has not verified the app, and that the administrator who made the client may go on.
- **Starting.** "Sign in with Google" (a form) makes one attempt, held in memory only: a state of 32 random bytes, a PKCE verifier of 32 random bytes (method S256), and a port drawn from 49152 to 65535, valid for 10 minutes, one attempt at a time. The page shows a link to Google's authorization page with the client id, the redirect `http://127.0.0.1:<port>/`, the scopes `openid`, `email` and Gmail's `gmail.send`, the challenge, the state, `access_type=offline` and `prompt=consent`, and a field: "Paste the address your browser shows after you allowed Axis".
- **Finishing.** The pasted address, at most 2,048 bytes, is taken only when it is `http://127.0.0.1:<port>/` with the attempt's port and nothing else before its query, when its query has at most 10 parameters of at most 1,024 bytes each, and when its `state` is the attempt's, compared in constant time. An `error` parameter ends the attempt with Google's reason from a fixed list of words, else "Google did not allow Axis to send". The `code` is exchanged once, by Axis, at Google's token endpoint, with the verifier and the client's secret, through the HTTP client under the mail traffic kind, with no redirect followed.
- **The answer** must hold a refresh token, an access token, an ID token and a `scope`. The `scope` must hold `gmail.send`, and no scope but `openid`, `email`, Gmail's `gmail.send` and the long name of `email`, an address that ends in `/auth/userinfo.email`, in which Google is believed to return `email` (S13). The ID token, which came straight from Google's token endpoint over TLS (believed: OpenID Connect Core, section 3.1.3.7, lets a client rely on that TLS check instead of the token's signature), must have an `aud` that is the client id, an `iss` of Google's, and `email_verified` true, and its `email` must pass the rule of a device address before it becomes the address Axis sends from (S13). Any other answer ends the sign-in, and a refresh token that came with it is revoked at once.
- **Renewing.** Not Hardcover's rule (S13). Believed: Google does not rotate its refresh tokens, so a refresh whose answer was lost is tried again with the same token, three times a minute apart, before Sending books says that the sign-in is failing. Only an answer `invalid_grant` loses the sign-in, and the notice of the mail server names the Gmail sign-in and links to Sending books. A new refresh token in an answer is stored before the access token is used.
- **Sending.** The Gmail API's `messages.send`, with a media upload of the message (`message/rfc822`) and at most 25 MB of attachment. The send is written `ending` before the request, by the same transaction as for SMTP. A 2xx with a message id: `sent`. A request that was never sent (`AxisHttpResponse.sent` false): the end was not begun, and the run moves the send back to `queued` to be tried again, as "The end not begun" says for SMTP. Anything else after the request went out, a 429 or a 503 with `Retry-After` included: `not_known` (M3e), and not tried again. Believed, Google did not take a message that it answered 429 or 503 to, but at most once does not rest on a belief. (An SMTP server's 4xx to the final line is its own statement about the message, and is `failed` with the warning beside Send again, question A12; an HTTP 429 or 503 speaks of the request, so the sign-in keeps `not_known`.)
- **Signing out.** The refresh token is revoked at Google, then forgotten.
- **Its tests**, with task 10.12: `/books/kindle/gmail-paste`, `/books/kindle/gmail-scope`, `/books/kindle/gmail-id-token`, `/books/kindle/gmail-renew`, `/books/kindle/gmail-after-request` and `/web/books/gmail-client-where` (under "Tests", below).

### Limits checked before a send

| Limit | Value | Status | Confirmed by |
|---|---|---|---|
| Amazon: the size of an e-mail | 50 MB, taken as 50,000,000 bytes of attachment, the smaller reading of "MB". | Believed. | A person reading Amazon's help page for sending documents by e-mail, in the build's pull request. |
| Amazon: the formats taken by e-mail | EPUB, taken and converted by Amazon; PDF, taken as it is; MOBI no longer; AZW3 not. | Believed. | The same page. |
| Amazon: the sender | Mail from an address that is not on the person's Approved Personal Document E-mail List is dropped. | Believed. | The same page, and one send from an address that is not on the list to a test Kindle address. |
| Amazon: a refusal | Amazon reports a document it cannot take by mail to the address it came from. | Believed. | A test send of a made-up EPUB that Amazon refuses. |
| An SMTP server | The SIZE it announces, when above 0, compared with the message's size. | Read from the server. | |
| An SMTP server that announces no SIZE, `SIZE` with no number, or `SIZE 0` | `books.mail_max_bytes`, 25,000,000 bytes by default, compared with the message's size. | A setting (question A6, default taken). | |
| A person's sends | `books.sends_per_person`, 20 in any 24 hours, sends when a book arrives included. | A setting (question A6, default taken). | |
| The installation's sends | `books.sends_per_day`, 100 in any 24 hours. Believed: a personal Gmail account sends at most about 500 messages a day. | A setting (question A6, default taken). | |

**What counts** (S5). A person's limit and the installation's count the sends made in the last 24 hours, by when each was made (`created_at`), in the states `queued`, `preparing`, `sending`, `ending`, `sent` and `not_known`. Each send counts once, however many times it was tried. A send that is `failed` or `not_sent` does not count. The count is made:

- when a send is asked for, in the transaction that makes it, under a transaction lock for every send of the installation (`pg_advisory_xact_lock()` with the key that `AXIS_BOOKS_SEND_LOCK` names), so that a thousand quick posts make no more sends than the limit allows; the rest are refused with the limit's words;
- again when its job begins, over the sends made before it (lower ids), so that a limit lowered since, and sends when a book arrived (made in the import's transaction without this count), are held to it. Past the limit, a send by hand is `failed` and a send when it arrived is `not_sent`, each with the limit's words.

What is sent, by format:

- **EPUB:** the repaired copy (below).
- **PDF:** a copy as it is, never repaired. The subject never says "convert" (believed: that word asks Amazon to convert a PDF), so Amazon keeps it a PDF. This adds to section 6b, which named no PDF.
- **KEPUB:** not sent. The book's page says that it cannot be sent to a Kindle by e-mail as it is.
- **MOBI, AZW, AZW3 and PRC:** never sent as they are (believed: Amazon no longer takes MOBI by mail, and does not take AZW3). Since 2026-12-17 (decision 13, section 6e), the EPUB copy that stage 2c made is sent in their place, through the steps of "The repaired copy" like any EPUB, with its SHA-256 checked against the copy's record. Until the copy is ready, or when it could not be made, the book's page says so and offers no Send.

On the book's page, before a send: the format, the file's size against the smallest limit that applies (Amazon's for its attachment; the SIZE last seen, else `books.mail_max_bytes`, for the message that the filed file would make: its base64 in lines of 76 and 2 KiB of headers), the device's state, and the person's and the installation's last 24 hours. A Send button is shown only when all pass, and otherwise the page says which does not. In the job, all again, then the copy's size, and the exact size of the message against the SIZE that the server announces in that session.

### The message

Made by Axis (`src/mail/axis-mail-message.c`), every header written by Axis:

```
Date: <now, as RFC 5322 writes it, in +0000>
From: <books.mail_from>
To: <the device address>
Subject: A book from Axis
Message-ID: <the send's message_token@the domain of the From address>
MIME-Version: 1.0
Content-Type: multipart/mixed; boundary="axis-<32 random hexadecimal digits>"

--axis-<the same digits>
Content-Type: text/plain; charset=us-ascii
Content-Transfer-Encoding: 7bit

Sent by Axis.
--axis-<the same digits>
Content-Type: application/epub+zip
Content-Transfer-Encoding: base64
Content-Disposition: attachment; filename="The Saltmere Ledger - Ann Example.epub";
 filename*0*=UTF-8''The%20Saltmere%20Ledger%20-%20Ann%20Example.epub

<the copy in base64, 76 characters a line>
--axis-<the same digits>--
```

- **The file name** is the only part of a header that a book gives. It comes from the filed name (`<Title> - <Author>.<ext>`), cut to 120 characters on a character boundary, in two forms. `filename` is ASCII: letters, digits, space, `.`, `-`, `_`, `(` and `)` kept, every other character written as `_`, at most 60 characters before the extension, in quotes. `filename*` (RFC 2231, MIME's form) is the name in UTF-8 with every byte other than a letter, a digit, `.`, `-` or `_` percent-encoded, split into continuations of at most 60 bytes. Neither form can hold a quote, a backslash, a semicolon, a CR or an LF. HTTP has no continuations, so Download writes the same name in HTTP's form (section 6d, S1).
- **The attachment's type** is fixed by the format: `application/epub+zip` or `application/pdf`.
- **No display name** in From or To, and the device's name never appears in the message. No header names Axis's version or its host. No Reply-To, Cc or Bcc.
- **The Message-ID** is the same for every try of one send (second reading, S5): its left part is the send's `message_token`, the 32 hexadecimal digits of a random UUID made with the send's row, and its right part the domain of the From address that the session read. Believed: some receivers drop a message whose Message-ID they have already seen; Axis does not rely on it. A change of `books.mail_from` to another domain between two tries of one send changes the right part. Send again is a new send, and a new Message-ID.
- **The boundary** holds a hyphen, which base64 never writes, so it cannot occur in the attachment.
- **Addresses** pass the rule of a device address when the send begins and again when `ending` is written, so nothing in `MAIL FROM`, `RCPT TO`, From or To can end a line.
- **Built once, from the copy,** and written into the session as it is encoded, every line ended by CRLF ("The session", step 7).

### The repaired copy

Made in the job, before the session opens. An EPUB takes every step; a PDF takes steps 1, 2 and 5, and its copy of step 2 is the one sent.

1. **Room.** The copies need, in the work area (`.axis-work`) of the book's volume and above `import.free_space_floor`, the file's size, and for an EPUB twice the file's size and 1 MiB. With too little, the try fails for a reason that may pass ("too little room on <the volume's name> to copy the book"), on the retry schedule of "The send" (S6).
2. **Read the filed file once.** It is opened through the volume guard, read only, and its size must be `book_file.size_bytes`. It is read once, from its start to its end, into the run's `-copy` ("The copies' names"), made exclusively in the work area through the volume write layer, and its SHA-256 is taken from the same bytes as they are written; the copy is then flushed. The SHA-256 must be `book_file.sha256`. A file whose size or SHA-256 differs is not sent ("the book's file changed since Axis filed it"), and the copy is removed. From here on nothing reads the filed file: the repair, the check and the message read only the copy's descriptor (M2, M11).
   - **No SHA-256 recorded** (`book_file.sha256` is empty: a file that stage 3 links by identification or by hand, or one whose import could not read it whole). The send goes on without the check (question A11, default taken). The send's row records it (`hash_checked` false), the book's page says "Axis had no checksum of this file to compare, and sent it as it is on disk", and the SHA-256 just taken is written to `book_file.sha256` (`... WHERE sha256 IS NULL`), so that the next send of the file is checked.
3. **Find the faults and write the repaired copy** (EPUB). The container is read from the copy by the EPUB reader: the container code of stage 1c, split out of `axis-book-file.c` into `src/import/axis-book-epub.c` and shared with the import's reader and with the reader of section 6d. A file that is locked, not an EPUB, or not readable within the bounds is not sent. The repair reads the documents below, records each edit as a byte span and the bytes that replace it, and writes the run's `-repaired` copy as "The ZIP that the repair writes" says.
4. **Check the repaired copy.** It is read again by the EPUB reader, and must be readable, not locked, and have the same title, authors and ISBNs as the copy of step 2. Otherwise it is not sent.
5. **Send it, then remove the copies that the run made**, whatever came of the send and whether or not the run still holds it, by their names, which hold the run's own token, and nothing else (second reading, S4).

**The copies' names** (second reading, S4). `.axis-kindle-<send id>-<run token>-copy` and `.axis-kindle-<send id>-<run token>-repaired`: the send's id, 1 to 19 digits with no leading zero, and the run's lease token, the 32 lower-case hexadecimal digits of the UUID that its claim of the job gave it, without hyphens. Every claim gives a new token, and a run makes its copies only after its take wrote that token into the send's `lease`, so no two runs ever make the same name, and a name says which run made it. A run makes each copy exclusively, never opens or removes a name that exists already, and removes only names that hold its own token: the copies it made, which no other run makes or removes. A run that lost its send removes those and nothing else, and never a copy of another token, which may belong to the run that holds the send now. A copy is never told by its inode, since an inode's number names a file only while that file exists and is given to the next one after it (the lesson of c766258). The volume write layer gains this form (`axis_volume_write_kindle_name_valid()`), which `axis_volume_write_work_name_valid()` takes and `axis_volume_write_temp_name_valid()` does not. So a copy is never taken for an import's temporary file (`.axis-partial-` and digits), whose handling on every volume, those of Movies and TV included, is unchanged. The copies of the runs before it, which hold other tokens, a run leaves to the tidy; until the tidy removes them, they count against the room of step 1.

**The work area's tidy** (`src/transcode/axis-conversion-tidy.c`) accounts for a copy by its send and its token (S12; second reading, S4). It leaves a copy whose token is the `lease` of its send while that send is in `preparing`, `sending` or `ending`: it belongs to the run that holds the send. After its grace time, it removes a copy whose token is not its send's lease, a copy of a send in `queued` or in a final state, and a copy of a send that no longer exists: each was made by a run that no longer holds its send, since the lease changes only by a take and is kept in `ending` and after it. A run that still reads such a copy keeps reading it after its name is removed. The name and the send's row decide whose copy a file is; as for every leftover of the work area, the tidy removes a name only when it is still, after the grace time, the file it listed.

**The four faults, and what each edit changes.** The list comes from the research of 2026-12-15, and is believed: a repair tool that the community uses before Send to Kindle repairs these four (believed), and no page of Amazon's that was read names them. A person confirms it before code, by sending a made-up EPUB with each fault to a test Kindle address, once as it is and once repaired (task 10.3).

| Fault | Where Axis looks | The edit | What it never does |
|---|---|---|---|
| A document without its UTF-8 declaration | Each item of the manifest of the type `application/xhtml+xml`: the chapters and the navigation document. | When the document's bytes, after an optional UTF-8 byte order mark, do not begin with `<?xml`, the whole document is valid UTF-8, and the strict reader read it whole: insert `<?xml version="1.0" encoding="utf-8"?>` and a line feed at its start, after the mark. | A document that has a declaration keeps it, whatever encoding it names. A document without one that is not valid UTF-8 and not UTF-16 is not repaired, and the book is not sent ("a chapter is not in UTF-8, and Axis does not convert text"): it is the one fault of the list that Axis finds and cannot repair. |
| A link to a body element by its id | `href` of every `a` in every XHTML document of the manifest, and `src` of every `content` in the NCX. | For each XHTML document whose `body` has an id: a link that resolves (by the rules of section 6d) to that document with that id as its fragment loses the fragment. The new value is the same address without `#` and what follows it. | Any other link, any id, the `body` itself. A link to a document that the reader refused keeps its fragment, since Axis cannot know that document's body id. Section 6b named the links of the contents only; the edit covers every link, because the same link in a chapter is believed to be refused too. |
| A missing or malformed language tag | The package document's `metadata`. | No `dc:language`: insert `<P:language>xx</P:language>` before the end of `metadata`, with P the prefix that the document binds to the Dublin Core namespace, or with a declaration of that namespace on the element when it binds none. The first `dc:language` empty, or not shaped as a language tag (2 or 3 letters, then subtags of 1 to 8 letters or digits joined by hyphens, at most 35 characters): its text replaced. The value: the file's first well-formed `dc:language`; else the language of the book's file that Axis stored at import; else the matched edition's; else the first language of the book's profile. It is written as a language tag: the ISO 639-1 code when the language has one, else the three-letter code that Axis holds (BCP 47 takes either; N8). When Axis knows neither, the book is not sent. | A well-formed tag is left as it is, even of a language that Amazon may not take (believed: Amazon takes some languages only). Axis does not give a book a language that it does not have. |
| An image element without a source | `img` in every XHTML document of the manifest. | An `img` with no `src`, or with one that is empty or only white space: when it has no content (`<img .../>`, or its start tag followed at once by its end tag), it is removed, from its `<` to the end of its end tag or of its `/>`. When it has content, which XML allows, only its start tag and its end tag are removed, and its content stays (S11). | Any `img` with a source; any other element; any text. |

**Documents that the strict reader refuses** (M1). The repair edits a document only when the bounded XML reader, in the XHTML mode of section 6d, read it whole. A document that the reader refuses is copied as it is stored, with no edit at all, the declaration included, and the send goes on: Axis never changes what it does not understand. Such a document is one:

- whose declaration names an encoding other than UTF-8 or US-ASCII, such as `windows-1252`;
- that begins with a UTF-16 byte order mark (`FE FF` or `FF FE`), or with `<?` in UTF-16 (`00 3C 00 3F` or `3C 00 3F 00`);
- with white space before its declaration, an internal subset, a second document type declaration, a named reference outside the table, or anything else that the reader refuses;
- past a bound of the reader.

Edits that depend on such a document are not made either: a link to it keeps its fragment. The send's row counts the documents copied unchecked, and the book's page and the send say so: "Axis could not check 2 of the book's documents (written in an encoding Axis does not read) and sent them as they are. Amazon may refuse the book." Two cases stop the send instead: the package document, which the EPUB reader must read for the book to be read at all; and a document without a declaration that is neither valid UTF-8 nor UTF-16, as the table says (`/book-file/kindle-fix/unreadable-document`, and a fuzz seed of each form).

What the repair never changes: the text of any document; any element or attribute but those edits; any entry's name, order or presence; the manifest, the spine, the package's unique identifier (to which font obfuscation is keyed) and every piece of metadata but the language; anything under `META-INF/`; images, fonts and styles; a document that the reader refused; the filed file, which it reads once, read only, into the copy of step 2 (and the tests check its SHA-256 after). It adds no entry and no script, and converts nothing.

**How the edits are made.** The documents are read by the bounded XML reader in the XHTML mode of section 6d, which also gives the byte span of each start tag, each attribute's value and each element's content. An edit replaces exactly such a span, and every other byte of the document is copied. A value that Axis writes has `&`, `<` and the quote of the attribute escaped.

**The ZIP that the repair writes** (S11). Axis's first writer of ZIP files:

- Every entry, in the order of the original's central directory, `mimetype` first.
- An entry with no edit is copied as stored: its packed bytes, method, CRC-32, sizes, time and name unchanged.
- An entry with edits is inflated, edited, deflated through GIO's `GZlibCompressor` (raw), and given its new sizes and CRC-32, computed by Axis with the table that ZIP uses (GLib has none).
- `mimetype` is written stored and first, whatever the original did; when the original's was deflated, it is the one entry packed anew without being one of the four faults.
- The general-purpose flags. Bit 11 (the name is UTF-8) is kept as the original's central directory has it, so that a name outside ASCII is still read as the manifest names it. Bit 3 (a data descriptor follows) is cleared on every entry, since the sizes and the CRC-32 are in the local header. Bits 1 and 2 (the deflate options) are cleared on an entry deflated anew and kept on one copied. Every other bit is kept. An entry with bit 0 (encrypted) set is refused by the reader before the repair begins, as today.
- Local headers are written from the central directory's values: no data descriptor, no ZIP64 (the reader refuses ZIP64), no extra field and no comment. "Version needed to extract" is 20; "version made by" and the external attributes are the original's.

**Bounds.** At most 10,000 entries (the reader's bound); each document it reads at most 8 MiB inflated and 16 MiB packed; at most 128 MiB inflated in all; at most 100,000 edits; a repaired copy no larger than the original plus 1 MiB, and within the send's limit; 2 minutes in all, looked at between entries. Past a bound, the book is not sent: "Axis could not prepare the book for a Kindle: <which bound>."

**Its fuzz target**, `tests/fuzz/fuzz-book-kindle-fix.c`, asserts more than that nothing crashes: every input is either refused within the bounds, or gives a copy that the EPUB reader reads with the same title, authors and ISBNs, whose entries without edits are the original's bytes, whose documents that the reader refused are the original's bytes, whose edited documents differ from the original only inside the edits' spans, and that a second repair leaves as it is.

### The send

A send is a row of `book_send` and a job of the kind `books.send`, on a queue of its own, `books.mail`, with a concurrency of 1, so that sends run one at a time in the daemon. The job's payload is `{"send": <id>}` and nothing else. Its de-duplication key is `books.send:<id>`. It has 4 attempts, with the queue's back-off from 5 minutes, capped at 2 hours (`axis_job_fail()`). The send's row and its job are written in one transaction. `books.send` is not a remote kind: `axis-worker`, which claims only remote kinds and is outside the outbound binding, can never take it (N1).

**The Jobs page.** The Books module registers `books.send` with a sentence of its own (`AxisModuleInfo.job_retry_elsewhere`, `src/core/axis-module.h`), so that the Jobs page refuses Retry of a send's job and says: "This job cannot be retried from the Jobs page. Open the book's page and use Send again, which says first whether the mail server may already have taken the book." A Retry there would set the job's attempts back to none (`retry_sql`, `src/jobs/axis-job-lifecycle.c`) and run a send again as itself (second reading, M1 and S8). Cancel stays, and does what "A stop request" says. `books.send-check` is retried as itself.

**What a run knows of its job.** Every claim of a job gives it a new lease token (`claim_sql`, `src/jobs/axis-job-lifecycle.c`), which the job's context gives its handler (`axis_job_context_get_lease_token()`, a getter that `src/jobs/axis-job-context.h` gains with task 10.5). While a run lives, the queue renews its lease, and this daemon's sweep passes over its own busy workers, so within one daemon no second run of a send starts while one runs. A second run starts only after the first lost its job: its daemon was killed, or lost the database's lock (the lease is then not renewed, and the daemon ends itself when its handlers have not returned 25 seconds later, `AXIS_DAEMON_LOCK_STOP_GRACE_MS`), and another daemon or the next start took the job back. The job's context tells a run to stop when a person cancels its job on the Jobs page, when the daemon shuts down (with a grace of 30 seconds by default, `AXIS_JOBS_GRACE_PERIOD`) or loses its lock, and when its lease is lost.

**The statements that change a send** (second reading, M5). Four, each one committed statement. A job's clause in them is read from the statement's snapshot, which can be older than the job's row; what keeps two runs of one send apart is the send's own `lease`, which PostgreSQL checks again on the row's latest version before it changes the row. Every statement that a run makes keeps `lease` as it finds it, but the take, which writes it.

1. **The take**, by a run that claimed the send's job, as it begins. From `queued`, `preparing` or `sending`, never from `ending` or a final state, while the job is the run's; it writes the run's token into `lease`:

   ```
   UPDATE book_send SET state = 'preparing', lease = <the run's token>, tries = tries + 1,
          started_at = coalesce(started_at, now())
    WHERE id = <the send> AND state IN ('queued', 'preparing', 'sending')
      AND EXISTS (SELECT 1 FROM job
                   WHERE job.id = book_send.job_id AND job.state = 'running'
                     AND job.lease_token = <the run's token>)
   ```

   When it changes no row, the run reads the send. In `ending`, it makes statement 4, which changes nothing unless the job is still the run's. In a final state, or with its job lost, it changes nothing. Either way it sends nothing, removes nothing and ends.

2. **A change under the lease**: every other change that a run makes, from the state it expects, while the send's lease is the run's token and its job is the run's:

   ```
   UPDATE book_send SET state = <new>, ...
    WHERE id = <the send> AND state = <expected> AND lease = <the run's token>
      AND EXISTS (SELECT 1 FROM job
                   WHERE job.id = book_send.job_id AND job.state = 'running'
                     AND job.lease_token = <the run's token>)
   ```

   A run whose change finds no row has lost the send, or, in the transaction that writes `ending`, the send's person, device or file changed under it ("At send time"): it closes its session without the final line, sends nothing more, writes nothing more, and removes only the copies it made ("The copies' names"). When its job is still its own, it ends its try as one that may pass, and the job's next run finds why.

3. **The end's record**, by the run that wrote `ending`, once it began to write the final line. With no job's clause: the take never takes a send in `ending`, and no statement changes the lease of a send in `ending` or after it, so the run whose token the row holds in `ending` is the one that wrote the final line, and it alone knows the answer, whoever holds the job by then.

   ```
   -- A 2xx answer (sent), or a 4xx or a 5xx answer (failed, with the code):
   UPDATE book_send SET state = <sent | failed>, server_code = ..., ended_at = now(), ...
    WHERE id = <the send> AND lease = <the run's token> AND state IN ('ending', 'not_known')
   -- Anything else (not_known):
   UPDATE book_send SET state = 'not_known', reason = <why>, ended_at = now()
    WHERE id = <the send> AND lease = <the run's token> AND state = 'ending'
   ```

   So an answer that comes to that run after another writer recorded `not_known` (statement 4) still replaces it, and nothing else does.

4. **Not known, by another writer**: a run that claimed the send's job and whose take found the send in `ending`, or `books.send-check` ("Left behind"). It keeps the lease it finds, so that statement 3 can still record a late answer:

   ```
   UPDATE book_send SET state = 'not_known', reason = 'interrupted', ended_at = now()
    WHERE id = <the send> AND state = 'ending'
      AND <the run's job is running under its token | no job of the key books.send:<id> is queued or running>
   ```

A post of a send by hand makes the row and its job; an import, or `books.send-check` after it, makes the sends of "Send when it arrives"; `books.send-check` and a post end a send left behind ("Left behind"). Nothing else changes a send.

**The end of the message.** In `sending`, the run writes the message as "The session", step 7, says, up to the CRLF that ends its last line, and flushes it. Then it writes `ending` in one transaction (statement 2, with the checks of "At send time" under their locks), and, only when that transaction committed and changed one row, writes the final line at once, with nothing between the commit and the write. From the moment it begins to write the final line, the run has **begun the end**. The final line's write and the answer's read use a cancellable of the session's own, which only the 10-minute limit for that answer cancels; the job's cancellable is never passed to them, so that no stop request cuts the wait for the server's answer (second reading, M1).

**The end not begun** (second reading, S1). A transaction that writes `ending` can commit and still return an error, when the database's answer to the commit is lost. A run whose transaction did not answer that it committed never writes the final line: it closes the session without it, and, once the database answers again, reads the send. In `sending` under its lease, the transaction did not commit, and the try failed for a reason that may pass (statement 2, from `sending`). In `ending` under its lease, with its job still its own, it changes the send from `ending` to `queued`, or to `failed` on the job's last attempt, with the reason "the database did not answer before the end of the message was sent" and `ending_at` made null (statement 2, from `ending`): the end was never begun, so no server can have taken the message. Anything else (its lease or its job lost): it writes nothing, and another writer records `not_known` ("What Axis cannot know"). This is the one change out of `ending` that does not record the end, and only the run that wrote `ending` makes it, because only it knows that it never began the final line.

**A stop request** (second reading, M1): a Cancel on the Jobs page, a shutdown, a lost lock, or a lost lease.

- **Before the end is begun** (in `preparing`, in `sending`, and in `ending` before the final line's write begins, which follows the commit at once): the run stops at its next check (between steps, and within any read or write of the session, which uses the job's cancellable until then), closes the session without the final line, and:
  - on a Cancel, writes `failed` with the reason `cancelled` ("Cancelled on the Jobs page.") by statement 2, so that the send is final at once and frees the unique index of one open send; its job then ends as cancelled;
  - on a shutdown or a lost lock, writes nothing: the queue hands the job back without using an attempt (`axis_job_hand_back()`), and the next run takes the send by statement 1;
  - on a lost lease, writes nothing (its statements would find no row), and leaves the send to the run that holds it.

  A Cancel of a job that no run holds (queued, or waiting on its back-off) ends the job at once and changes no send: `books.send-check`, or the person's next post of the same send, ends the send `failed` with the reason `cancelled` ("Left behind").
- **Once the end is begun**, no stop request changes what comes of the send. The run waits for the answer, up to 10 minutes, and records it by statement 3: `sent` on a 2xx, `failed` on a 4xx or a 5xx, `not_known` on anything else ("The session", step 8). After a Cancel, the Jobs page shows the cancel as asked while the run waits; the job then ends as succeeded (`sent`) or as cancelled (anything else). A shutdown waits for the answer until its grace ends, and a lost lock until the daemon ends itself: the send stays `ending`, and the next run records `not_known` by statement 4. A lost lease does not stop the wait, and statement 3 needs no job. A send whose end was begun is never `queued`, never `not_sent`, and `failed` only on the server's own refusal of the final line.

From `ending` on, a run returns to the queue as a job that must not run again: a success for `sent`, a permanent failure (`AXIS_JOB_ERROR_PERMANENT`) for anything else. A job that the queue hands back all the same (a failure at a shutdown is handed back, `src/jobs/axis-job-queue.c`) finds the send in `ending` or a final state at its next run, and ends there.

| State | Written before it is entered | Every way out | A restart of the daemon in this state | What the book's page shows |
|---|---|---|---|---|
| `queued` | The row (the book, its file, the person, the device, the key of the device's address, their names as they were, why, the way, the Message-ID's token) and its job, in one transaction: a post, under the lock of "What counts"; or the import's savepoint, or `books.send-check`, for a send when it arrived. Or, by statement 2 from `preparing` or `sending`, after a try that failed for a reason that may pass and was not the job's last, the reason and when, as the job goes back on its back-off; or from `ending` when the end was not begun. | `preparing`, by statement 1, by the run that claimed its job. `failed` ("Left behind"), when no job of its key is queued or running. | Nothing to undo. The job is claimed as usual. | "Waiting to be sent." After a try: "Tried at 14:05: <reason>. Axis tries again in about 10 minutes." With no job of its key queued or running: "Axis stopped trying: <its job was cancelled, or it was interrupted>." |
| `preparing` | By statement 1, from `queued`, `preparing` or `sending`: the run's token in `lease`, `tries` counted, `started_at`. Then the checks of "At send time", of the format and of the limits are made, and the copies. | By statement 2: `sending` (the copies made and checked); `queued` (a reason that may pass, not on the job's last attempt); `failed` (a reason that cannot pass, the job's last attempt, a check that failed for a send by hand, a Cancel); `not_sent` (a check, the format, a limit or the way of sending that failed for a send when it arrived). By statement 1: `preparing` again, by a run that took the job back. `failed` ("Left behind"). | The job was handed back at a graceful stop or a lost lock (no attempt used), or is taken back after a kill (its attempt used). The next run takes the send by statement 1 and makes copies of its own; the copies of the run before it are left to the tidy. No mail server was given a message. | "Preparing a copy for a Kindle." |
| `sending` | By statement 2 from `preparing`: the copy's size, the message's size and the repairs. Then the session is opened, and the message written up to the CRLF that ends its last line. | `ending`, by statement 2 in the transaction that checks "At send time" again under its locks. Otherwise as `preparing`: `queued`, `failed` or `not_sent` by statement 2, a Cancel and a check made in that transaction included; `preparing` by statement 1; `failed` ("Left behind"). | As for `preparing`. The final line was never written, and a server takes a message only at its end (RFC 5321, section 4.1.1.4), so the next run sends the message again from its start, in a new session. | "Sending." |
| `ending` | By statement 2 from `sending`, in the transaction that checks "At send time" again under its locks: `ending_at`. Committed before the final line is written, which follows at once. | Once the end is begun, only a record of it: `sent` on a 2xx, `failed` on a 4xx or a 5xx, by statement 3 (the run that wrote `ending`); `not_known` on anything else, any stop of that run included, by statement 3, or by statement 4 (a run that took the job later, or `books.send-check`). Before the end is begun, and only by the run that wrote `ending`: `queued`, or `failed` on the job's last attempt ("The end not begun"). | The next run's take finds no row. It writes `not_known` by statement 4, keeping the lease it finds, sends nothing for this send, and removes nothing. | "Sending.", while the run that wrote it waits for the answer; then as the state recorded. |
| `sent` | By statement 3, from `ending` or `not_known`, on a 2xx answer to the final line: the code, `ended_at`. | None. | Final. | "Sent to Kitchen tablet at 14:02: the mail server took it. Amazon delivers it to the device when the address Axis sends from is on your approved list. If it does not arrive, Amazon may have refused it, and says so by mail to the address Axis sends from." |
| `not_known` | From `ending`: by statement 3 (no answer to the final line within 10 minutes, the connection or TLS lost, a 3xx answer, an answer that the parser refuses, or any other error of the session); or by statement 4 (a restart in `ending`, or the end's run stopped). The reason, `ended_at`; the lease kept. | `sent`, or `failed`, by statement 3 only: an answer that came late to the run that wrote `ending`. Nothing else, and nothing tries it again; Send again makes a new send. | Final for every writer but statement 3. | "Axis cannot tell whether the mail server took it: <why>. Look on the device before you send it again: if the server took it, Send again delivers a second copy." |
| `failed` | The reason, `ended_at`. By statement 2: from `preparing` or `sending` (a reason that cannot pass, the job's last attempt, a check that failed for a send by hand, a Cancel), or from `ending` when the end was not begun. By statement 3: from `ending` or `not_known`, on a 4xx or a 5xx answer to the final line, with its code. By `books.send-check` or a post, from `queued`, `preparing` or `sending` ("Left behind"). | None. | Final. | Before the end was begun: "Not sent: <reason>.", with Send again, and for an administrator a link to Sending books when the reason is the mail server's. On a refusal of the final line (`ending_at` set), never "Not sent": "The mail server said it did not take it (451 4.3.0)." for a 4xx, or "The mail server refused it (554 5.6.0)." for a 5xx, then "If it took it anyway, Send again delivers a second copy: look on the device first.", with Send again. |
| `not_sent` | By statement 2, from `preparing` or `sending`: a send when it arrived whose checks of "At send time", format, limits or way of sending failed; the reason, `ended_at`. | None. | Final. | "Not sent when it arrived: <reason>." |

**Sent twice, read off the table.** Axis writes the final line of one send's message at most once. Only the run that moved the send from `sending` to `ending` under its own lease writes it, once, after that transaction committed. Once that run has begun the end, the send leaves `ending` only by a record of the end (statements 3 and 4), and no record leads to a state from which a run sends: the take never takes a send in `ending` or after it. The one way from `ending` back to `queued` is made only by that run, and only when it never began the final line. Two runs of one send at once (one that lost its job and one that took the job back) cannot both write the final line: either the second took the send with its own token, and the first's change to `ending` finds no row, because PostgreSQL checks `lease` again on the row's latest version; or the first wrote `ending` first, and the second's take finds no row.

So Axis never mails one send twice by itself, and no answer to the final line is tried again. A second copy can arrive only when a person presses Send again, which makes a new send with a new id and a new Message-ID, after a send whose end was begun: after `not_known`, or after `failed` on the server's 4xx or 5xx answer to the final line. Axis takes such an answer as true (question A12), but an answer can be untrue (believed: a filter or proxy in front of a provider's queue that lost the queue's 250 answers 451 although the message was queued), and the server may have taken the first copy. The page says so beside Send again after either, and Send again asks to confirm within 24 hours of the person's send of the same book to the same address. Two persons who hold one address each send on their own (question A13).

**What Axis cannot know, and says so:**

- whether a server took the message when it gave no answer to the final line, a 3xx answer, or an answer that the parser refuses (`not_known`);
- whether a send whose run stopped once the end was begun was taken (`not_known`);
- whether a server's refusal of the final line is true: a 4xx or a 5xx is taken as true, the send is `failed` and not tried again, and Send again delivers a second copy if the server took the message all the same (question A12);
- a server's 2xx whose record could not be written. The run tries its record for 10 minutes, by statement 3, which needs no job; if the daemon stops first, the send stays `ending` and becomes `not_known` by statement 4, though the server took it. An answer that reaches the run that wrote `ending` after another writer recorded `not_known` replaces it (statement 3), and nothing else does;
- a send whose run wrote `ending`, lost the database before it began the final line, and lost its job before the database answered again: another writer records `not_known` (statement 4), though the end was never sent ("The end not begun");
- whether Amazon delivered a book that the server took: `sent` never means delivered.

**Tries** (second reading, S8). A try fails for a reason that may pass when, before the end is begun: a connection could not be made, the outbound interface is down, an answer did not come in time, an answer could not be read, or the server answered 4xx; there is too little room for the copies (S6: on the same schedule, and it uses a try, so that a send that cannot be copied fails with its reason within the hour instead of waiting without end); or the transaction that writes `ending` did not commit, or its answer was lost ("The end not begun"). The send goes back to `queued` and its job back on the queue's back-off: tried again after about 5, 10 and 20 minutes (each delay scaled by a random factor of 0.5 to 1), then `failed` with the last reason. The last try is the job's: the run's job context gives its attempt and the job's 4 attempts (`axis_job_context_get_attempt()`, `axis_job_context_get_max_attempts()`), and a run that fails on the last writes `failed`, not `queued`. `book_send.tries` counts the runs that took the send, for the page, and decides nothing. A run that a graceful stop or a lost lock stopped before the end uses no try: the queue hands its job back and gives the attempt back (`hand_back_sql`). A run whose daemon was killed uses the try it began: the sweep and the take-back keep the attempt. Nothing sets the attempts back, since the Jobs page's Retry is refused for `books.send`. A 4xx answer to the final line is not a reason that may pass: it is the server's refusal, and the send is `failed` (question A12).

**Failed at once:** a certificate that does not check, TLS below 1.2, no TLS offered, no AUTH PLAIN or LOGIN while a user is set, a sign-in refused, a 5xx answer before the final line, a 4xx or a 5xx answer to the final line, a message above the server's SIZE or `books.mail_max_bytes`, a recipient refused, a copy that cannot be repaired, a file that changed, a chapter not in UTF-8, a book whose language Axis does not know, a Cancel before the end is begun, and a device, a person, a book, a file or a way of sending that no longer passes the checks of "At send time".

**Left behind.** A send whose job ended without ending the send (its attempts used by daemons that were killed, its job cancelled while no run held it, or its job removed) is ended by a job that runs when the daemon starts and every hour (`books.send-check`): `ending` becomes `not_known` (statement 4), and `queued`, `preparing` or `sending` becomes `failed`, with the reason `cancelled` ("Cancelled on the Jobs page.") when its job was cancelled and `interrupted` ("Axis stopped trying after it was interrupted.") otherwise, each only when no job of its key is queued or running. A post of a send by hand makes the same change, in its own transaction and before it makes the new send, to a send left behind of the same file to the same address by the same person, so that such a send never holds the person back for the hour. The condition on the job is read from the statement's snapshot; a send's job can only end (its key names one send, and its Retry is refused), so a stale read only leaves a send for the next check (`/books/kindle/left-behind`). `books.send-check` also makes the sends of "Send when it arrives" that an import's savepoint could not make.

**On the book's page.** The sends card shows, for each of the last 10 sends: the device's name, when, by hand or because it arrived, the repairs made ("added a UTF-8 declaration to 3 chapters, set the language to en"), the documents copied unchecked, whether the file had a checksum to compare, and the state in one sentence (the table). An administrator sees every person's sends with the person's name; anyone else sees only their own (S4). While one of the shown sends is not final, the card asks for itself again every 5 seconds (`hx-get`, `hx-trigger="every 5s"`, `hx-swap="outerHTML"`, as the Hardcover sign-in's card of the Book details page does), so that a person who sent sees it end; a card with only final sends does not ask. "Send again" is offered after `failed` and `not_known`, with the sentence that it can deliver a second copy whenever the end of the first was begun. A second send of the same book to the same address by the same person within 24 hours asks to confirm first, a device removed and added again included (second reading, S7). While a send of that file to that address by that person is not final, no second one is made (a unique index, under "What is stored"); a post that meets it is answered "A send of this book to Kitchen tablet is already on its way."

**The history** (`book_event`) gains four kinds: `sent_to_device`, `send_failed`, `send_not_known`, and `send_not_made` (a send when it arrives that was not made). The kind `not_sent` already exists, for a grab that never reached its download client, and is not reused. Every user may read History, so an event of a send names neither the person nor the device: its text is a fixed sentence with the reason, such as "A copy was sent to a Kindle by mail." or "A send to a Kindle failed: the mail server refused the sign-in.", and its `by_user` is empty. Who sent it and to which device are on the send's row, shown on the book's page only to that person and to administrators (S4), as section 6d keeps a reading place private. Never the address.

**Notices** (question A10, default taken; S3). One kind, under "Needs attention", for administrators:

- `books.mail`, "Waiting for you": names the mail server (its name as set) and links to Sending books, when the server or its settings fail sends: a certificate that does not check, no TLS or TLS below 1.2, no AUTH mechanism that Axis uses, a sign-in refused, or the sender refused (a 5xx answer to `MAIL FROM`). It is worked out from `book_mail_status` (since when, and the reason's code), which a send and Check the server keep, and it goes when a send is taken or Check the server passes.

No notice is made about a person's send. An administrator cannot act on another person's send, and a person sees their own on the book's page, which follows it while it runs. A send when it arrives that is `not_sent` makes no notice either; otherwise a device that waits for approval would raise a notice for each book that arrives. The book's page says why to its person. Notices for each person are left out ("Left out"). A notice holds no address and no secret.

### Send when it arrives

Off by default. On a book's page, while the book has no file and is not handed over, a person who may take books ticks "Send to <device> when it arrives" for one of their own approved devices. The choice is a row of `book_send_wish` (the person, the device, the book), one for each; the page lists the person's own, each with a way to take it back. A post that names another person's device, for a wish or to remove a device, is answered as for a device that does not exist (`/web/books/device-ids-of-others`). From stages 4 and 5, the same choice on a followed series or author is a row with the follow instead of the book (tasks 6.4 and 7.3).

In the transaction that records a book's file filed by an import (`book_file.came` is `import`) in a folder Axis keeps, each wish of that book, and each wish of a follow that added it made before the file arrived, becomes a `book_send` row `queued` "because it arrived", with its job, and the wish of the book ends. A file that stage 3 links by identification or by hand was already on disk; it is not an arrival and fulfils no wish (N9; `/books/kindle/arrival-only-import`).

**A send never fails an import** (second reading, M4). The sends are made after a savepoint of the import's transaction, by statements that no conflict can fail:

1. One `INSERT ... SELECT` makes, for each person with a wish of the book (or, from stages 4 and 5, of a follow that added it), one send for each of their devices that a wish names: `queued`, "because it arrived", for the file just recorded, with the key of the device's address, the names as they are (cut in the statement to their columns' lengths), and a Message-ID's token. One row for each person and address (`DISTINCT ON (user_id, address_key)`), so that a book's wish and a follow's wish of one person that name one device make one send. It ends with `ON CONFLICT (book_file_id, user_id, address_key) WHERE state IN ('queued', 'preparing', 'sending', 'ending') DO NOTHING`, so that an open send of that file to that address by that person makes no row and no error. (None can exist for a file that this transaction records; the statement does not rely on it.)
2. A job for each row that the insert returned (`axis_job_enqueue()`, whose key `books.send:<id>` is new).
3. The wishes of the book are removed. A wish that made no row adds `send_not_made` to the history ("A send when it arrived was not made: one to the same device was already on its way."), and its person sees the open send on the book's page.

Before these statements, the savepoint sets the key that ties a send's device to its person (`book_send_device_owner`, which the database otherwise checks at the commit; "What is stored") to be checked at once, so that it is checked inside the savepoint and can never fail the import's commit. If a statement after the savepoint fails all the same, the import rolls back to the savepoint and commits the file's record without the sends: the wishes stay, and `books.send-check` makes their sends within the hour, by the same statements, for each wish of a book whose file an import filed after the wish was made and that has no send of that file to that device by that person. An import never fails, and its record never rolls back, because of a send.

The sequence that the second reading gave: a person's send of book B to "Kitchen tablet" is `queued` after a connection that could not be made; the person removes B's file, so the send's `book_file_id` becomes null while it stays open; the person ticks "when it arrives"; a new file of B is imported before the send's next try. The insert makes a second send, for the new file, since an open send whose file was removed has a null `book_file_id` and holds no other file back; the first send fails at its next try, "the book's file was removed" (`/books/kindle/arrival-never-fails-import`).

Because the rows and their jobs are written in the import's transaction (or, after a savepoint that failed, in that of `books.send-check`), a crash neither loses nor doubles them. The checks of "At send time", the format, the limits (counted over the sends made before it) and the way of sending are made when the job begins. A send that fails one is `not_sent`, with the reason on the book's page for its person: "Not sent to Kitchen tablet when it arrived: the address waits for an administrator's approval." A book handed over, or of a format that is not sent, ends the wish unsent, with `send_not_made` in the history. Past the person's limit, a send when it arrived is `not_sent` with that reason, and the person can send the book by hand later. One person's choice never sends to another person's device (`/books/kindle/arrival-not-sent`).

### The outbound binding

- A traffic kind of its own, `AXIS_OUTBOUND_TRAFFIC_MAIL`, among the kinds that the scope "internet" binds (`axis_outbound_traffic_is_internet()`), for the SMTP connection (and, with task 10.12, the Gmail sign-in's and the Gmail API's HTTPS requests). Under "internet", a server at a public address is bound, and a relay on the local network is reached directly, as a Prowlarr on the same network is. Under "all", every one is bound.
- The SMTP connection is the daemon's first outbound connection that `src/core/axis-http.c` does not make. Its socket is made, the binding is asked (`axis_outbound_decide()`, with the address judged by `axis_http_address_is_public()`), the socket bound (`axis_outbound_bind_socket()`) or the connection refused, and then connected, by one helper, `axis_outbound_connect()` in `src/core/`, which stage 6b's IRC and DCC connections use too. Each of the server's addresses is tried in turn under the same rule.
- With the interface missing, down or without an address, no connection is made, the try fails for a reason that may pass, and the book's page and Sending books say that the outbound interface is down. Nothing leaves by another route.
- The Outbound network page lists "Mail for books" with whether it is bound. The other traffic kinds bind as before (`/outbound/kinds-unchanged`).
- `books.send` runs in the daemon only, never in `axis-worker` (N1).
- Believed: Google may question a sign-in to a Gmail account that comes from a VPN's address. The guide says so.

Nothing listens: the SMTP client only connects out.

### What is stored

The migration `books_in_hand` adds the tables below (M5). Every foreign key has its index. A send keeps the names it shows as they were, so that its row outlives what it names, and the record that keeps a send at most once is never deleted under a running send.

**`book_device`**: a person's device address.

| Column | Type | Rule |
|---|---|---|
| `id` | bigint, identity | Primary key. |
| `user_id` | bigint, not null | `app_user`, ON DELETE CASCADE. |
| `name` | text, not null | 1 to 60 characters, no control character. |
| `address` | text, not null | CHECK: at most 254 characters, `address = lower(address)`, and the rule of a device address as a regular expression. |
| `state` | text, not null | CHECK: `waiting`, `approved`, `refused` or `revoked`. |
| `added_at` | timestamptz, not null | Default now. |
| `decided_by` | bigint | `app_user`, ON DELETE SET NULL. |
| `decided_by_name` | text | The deciding administrator's name as it was, 1 to 200 characters. |
| `decided_at` | timestamptz | CHECK: null exactly while `waiting`. |

Unique: `(id, user_id)`, which the keys from `book_send` and `book_send_wish` that tie a device to its person name (second reading, S6); `(user_id, address)`; and `(user_id, lower(name))` as a unique index. Indexes: `decided_by`; `address` (for "also a device of"); `added_at` where `state = 'waiting'` (Sending books).

**`book_send`**: a send.

| Column | Type | Rule |
|---|---|---|
| `id` | bigint, identity | Primary key. |
| `book_id` | bigint | `book`, ON DELETE SET NULL. |
| `book_file_id` | bigint | `book_file`, ON DELETE SET NULL. (`book_file` cascades from `library_file` and from `book`, so removing a file or a book sets this to null and is never blocked by a send.) |
| `user_id` | bigint | `app_user`, ON DELETE SET NULL. |
| `device_id` | bigint | `book_device`, ON DELETE SET NULL. With `user_id`, also the key `book_send_device_owner` (below). |
| `address_key` | bytea, not null | The SHA-256 of the device's address when the send was made (`sha256(convert_to(address, 'UTF8'))`); CHECK 32 bytes. It lets the database compare a send's address with another's after the device is removed or added again, without keeping the address on a send (second reading, S7). Never shown. |
| `message_token` | text, not null | Default the 32 hexadecimal digits of a random UUID (`replace(gen_random_uuid()::text, '-', '')`); CHECK `^[0-9a-f]{32}$`. The left part of the Message-ID, the same for every try (second reading, S5). |
| `job_id` | bigint | `job`, ON DELETE SET NULL. |
| `book_label`, `user_label`, `device_label` | text, not null | The names as they were: 1 to 600, 200 and 60 characters. Never the address. |
| `why` | text, not null | CHECK: `by_hand` or `arrived`. |
| `way` | text, not null | CHECK: `smtp` (task 10.12 adds `gmail`). |
| `state` | text, not null | CHECK: `queued`, `preparing`, `sending`, `ending`, `sent`, `not_known`, `failed` or `not_sent`. |
| `lease` | uuid | The token of the run that holds it; null until a first run takes it. Only the take changes it, so it is kept in `ending` and after. CHECK: set in `preparing`, `sending` and `ending` (second reading, S9). |
| `tries` | integer, not null | Default 0; CHECK at least 0, with no upper bound. The runs that took the send, shown on the page; the last try is the job's last attempt, not this count (second reading, S8). |
| `reason` | text | A code from a fixed list, CHECK `^[a-z_]{1,40}$`; the sentence shown is the code's. |
| `server_code` | smallint | CHECK from 200 to 559, with a second digit from 0 to 5 (`server_code % 100 < 60`): exactly the codes that the parser reads (second reading, M3). |
| `server_status` | text | The enhanced status code, CHECK `^[245]\.[0-9]{1,3}\.[0-9]{1,3}$`. |
| `server_text` | text | At most 200 characters, cleaned and blanked as "The session" says; never of an answer to AUTH. |
| `hash_checked` | boolean | False when the file had no SHA-256 to compare. |
| `fix_declarations`, `fix_links`, `fix_images`, `unchecked` | integer, not null | Default 0; CHECK at least 0. |
| `fix_language` | text | The language tag set, at most 35 characters. |
| `copy_bytes`, `message_bytes` | bigint | CHECK at least 0. |
| `created_at` | timestamptz, not null | Default now. |
| `started_at`, `ending_at`, `ended_at` | timestamptz | CHECK: `ended_at` is set exactly in `sent`, `not_known`, `failed` and `not_sent`, which a send never leaves for an open state. CHECK, one way only: `ending_at` is set in `ending`, `sent` and `not_known` (`state NOT IN ('ending', 'sent', 'not_known') OR ending_at IS NOT NULL`); a `failed` send keeps it after a refusal of the final line, which the page's warning reads, and "The end not begun" makes it null as it moves the send back (second reading, S9). |

Unique: one open send of a file to an address for each person, `(book_file_id, user_id, address_key) WHERE state IN ('queued', 'preparing', 'sending', 'ending')` (second reading, S7 and M4). A device removed and added again has the same address, so it cannot open a second send while the first is open; a send whose file was removed has a null `book_file_id` and holds no new file of the book back; and two persons who hold one address each send on their own (question A13). Key: `book_send_device_owner`, `FOREIGN KEY (device_id, user_id) REFERENCES book_device (id, user_id) ON DELETE NO ACTION DEFERRABLE INITIALLY DEFERRED`, a check that a send's device is its person's, made at the commit, which `device_id`'s and `user_id`'s own keys keep true when a device or a person is removed by setting their columns to null first, in whatever order PostgreSQL runs them (second reading, S6). A transaction that must not fail at its commit (an import's) sets it `IMMEDIATE` before it makes a send. Indexes: `(book_id, created_at DESC)` for the book's page; `(book_id, user_id, address_key, created_at)` for the confirmation within 24 hours; `(user_id, created_at)` and `(created_at)` for the limits; `(state) WHERE state IN ('queued', 'preparing', 'sending', 'ending')` for `books.send-check`; `book_file_id`, `device_id` and `job_id`.

**`book_send_wish`**: `id` (bigint, identity, primary key); `user_id` (not null, `app_user`, ON DELETE CASCADE); `device_id` (not null); `book_id` (not null, `book`, ON DELETE CASCADE; stages 4 and 5 make it nullable beside a follow, with a CHECK that exactly one is set); `created_at`. Key: `FOREIGN KEY (device_id, user_id) REFERENCES book_device (id, user_id) ON DELETE CASCADE`, so that a wish names a device of its own person in the database too (second reading, S6); both of its actions remove the wish, so their order does not matter. Unique: `(user_id, device_id, book_id)`. Indexes: `book_id`, `(device_id, user_id)`. The page still checks that the device is the person's when the wish is made, to answer a post that names another's as one for a device that does not exist.

**`book_place`** (section 6d): `user_id` (not null, `app_user`, ON DELETE CASCADE); `book_id` (not null, `book`, ON DELETE CASCADE); `book_file_id` (`book_file`, ON DELETE SET NULL, which "a place in another file" needs); `item` (integer, CHECK 1 to 5,000); `page` (integer, CHECK 1 to 200); `updated_at`. Primary key: `(user_id, book_id)`. Indexes: `book_id`, `book_file_id`.

**`book_mail_status`**: one row (`id` smallint primary key, CHECK `id = 1`): `failing_since` (timestamptz), `reason` (a code, as `book_send.reason`), `checked_at` (timestamptz). The notice of the mail server is worked out from it.

**`app_user.books_in_hand`**: boolean, not null, default false (question A4).

**`book_event_kind`** is replaced, as each stage replaces it, with the four kinds of a send added.

**Settings:** `books.mail_way`, `books.smtp_host`, `books.smtp_port`, `books.smtp_security`, `books.smtp_user`, `books.smtp_password` (secret), `books.mail_from`, `books.mail_max_bytes`, `books.device_domains`, `books.sends_per_person`, `books.sends_per_day`.

**A send when what it names is removed:**

| Removed | Its rows | A send in `queued`, `preparing` or `sending` | A send in `ending` | A final send |
|---|---|---|---|---|
| The book | `book_send.book_id`, and by `book_file`'s cascade `book_file_id`, become null; the book's wishes and places go. | Its run finds the book gone at its next check (when it begins, or in the transaction that writes `ending`): `failed`, "the book was removed"; the final line is never sent. | A removal that comes while the transaction that writes `ending` holds its rows waits for its commit. The final line is then sent or being sent, and its answer is recorded as usual. | Kept, with its names, for the installation's count and Sending books. |
| The book's file (delete with files, an import that replaces the record) | `book_file_id` becomes null. | `failed`, "the book's file was removed". | As above. | As above. |
| The device address | `device_id` becomes null; its wishes go. | `failed`, "the device was removed". | As above. | As above. |
| The person | `user_id` becomes null, and `device_id` too, by their own keys, in either order; their devices, wishes and places go. | `failed`, "the person was removed". | As above. | Kept, counting for the installation. |

The copies of a send that failed so are removed by its run, or by the tidy (`/books/kindle/removed-during-send`).

Never stored: a message, a copy after its send, a transcript of a session, the text of an answer to AUTH, an access token, a device's address on a send (only its key). A send's row in a final state is removed by the history's retention (`src/jobs/axis-history.c`) as the book's events are, never within 24 hours of its end.

**Secrets.** The SMTP password is read with the settings' getter when a session begins, held in memory that is wiped when it is dropped (`axis_secret_free()`), and put only in the AUTH line inside TLS. The AUTH line and its base64 are wiped once written. It is never in a page (a secret setting is write-only: "set", "not set", or "given by" the variable that gave it), a log line at any level, debug included (`docs/REPORTING.md` asks people to turn debug on and send their logs), a job's payload (the send's id only), a plugin's event (a send makes none), a notice, the history, an error's text (fixed sentences, and a server's text with it blanked), or a command line (no program is started; the deployment gives a secret by an environment variable or a file that one names, as for the other secrets).

### Pages and addresses

- **Sending books** (`/books/sending`, for administrators, in Books' third row after Format profiles): the way of sending; the SMTP settings with where to get them, and why an account only for sending; Check the server; the address Axis sends from, which each person adds at Amazon; the domains, with the warning when one is added; the limits in force and the SIZE last seen; the last 24 hours' sends of every person; and the device addresses by person, waiting first, with Approve, Refuse and Revoke, and "also a device of <name>" where two persons hold one address.
- **Your devices** on the account page (`/account`), for a person who may take books: their addresses and states; add and remove; the address Axis sends from, or that sending is not set up yet; and where Amazon shows a Kindle's address and where its approved list is, written out: "On Amazon, open Manage Your Content and Devices, then Preferences, then Personal Document Settings. Each Kindle and Kindle app is listed there with its Send to Kindle e-mail address. Under Approved Personal Document E-mail List on the same page, add <the address Axis sends from>." Believed: the names of those pages, and that a Kindle also shows its address in its own settings.
- **A book's page:** Send to (a choice of the person's approved devices, and Send); Send again; Send to <device> when it arrives, while the book has no file; the sends card; and, when there is no Send, why.

| Method and address | What |
|---|---|
| `POST /books/<id>/send` | Send to one of the person's devices (its id; `again` to confirm a second send within 24 hours). |
| `GET /books/<id>/sends` | The sends card alone, which the card asks for while a send runs. |
| `POST /books/<id>/arrival` | A wish on or off (the device's id). |
| `POST /account/devices`, `POST /account/devices/<n>/remove` | Add a device address; remove one. |
| `GET /books/sending`, `POST /books/sending` | The page; its settings. |
| `POST /books/sending/check` | Check the server. |
| `POST /books/sending/devices/<n>/approve`, `.../refuse`, `.../revoke` | An administrator's decision. |

Every form carries the session's token against forged requests, as every form of Axis does. A device id of another person, in any of these, is answered as one that does not exist.

### Threats and how each is met

| Threat | How it is met |
|---|---|
| A password in a page, a log line, a job, an event, an error or a command line. | A secret setting, write-only; the job's payload is an id; no plugin event; fixed sentences, and a server's text with the secrets and their base64 blanked; no text of an answer to AUTH kept; nothing run as a program. Tested with every path forced, at the debug log level (`/mail/secrets/nowhere`, `/mail/secrets/no-command-line`). |
| A database backup that opens a person's mailbox. | The guide recommends an account only for Axis's sending, and the password given from a file. |
| Credentials sent to a server that is not the one set, or in the clear. | TLS before AUTH, always; the certificate checked against the name set, which must be a DNS name; no switch to skip it. |
| STARTTLS taken away by someone in the path, or text injected before TLS. | STARTTLS required on a STARTTLS port; bytes after the answer to STARTTLS end the session; the capabilities read again after TLS. |
| A title or an author that adds a header or a recipient. | Headers written by Axis; a book gives only the file name, in forms that hold no quote, semicolon or line break; one recipient, from an approved device's id, never from text typed at send time. |
| An address that adds a recipient or a command. | One rule for device addresses and the sender's address, checked when typed, when a job begins and when `ending` is written, and by the column's CHECK; no `%`, quote, comment, comma, `<`, `>`, CR or LF. |
| Axis used to mail anyone, or to send spam through the household's account. | Addresses on an allowed domain only, approved by an administrator, the person's own; limits for each person and for the installation, counted when asked under a lock and again in the job; one recipient; no form takes a free address at send time. |
| A person sending to another person's device. | The device's owner checked when asked, when the job begins and when `ending` is written; refused for everyone, administrators included. |
| A device revoked, or a person's switch turned off, while a session runs. | Checked again in the transaction that writes `ending`, before the final line, on what the send's own row names, with the person, the device, the file and the two settings read `FOR SHARE`, so that a change committed before is seen and one after waits for the commit (second reading, S2). |
| A hostile EPUB passed on to the mail, or the filed book changed. | The filed file read once into a copy, hashed from the same bytes; the repair reads only the copy; the repaired copy made within bounds and read again before it is sent; never made from a locked file; documents the reader refuses copied as stored, never edited; the copies only in the work area, under a name of their own form, and removed after. |
| A book mailed twice. | The final line only from the run that wrote `ending` under its lease, once; never again by Axis after it, whatever the server answers or the run is told (a 4xx to the final line is not retried, question A12); a confirmation for a second send of the book to the same address by the same person within 24 hours, and a warning beside Send again after a send whose end was begun; one open send of a file to an address for each person; the job keyed by the send's id, and its Retry refused on the Jobs page. A server whose refusal is untrue, and two persons who hold one address, can still bring a second copy (questions A12 and A13). |
| A cancel, a shutdown or a lost lock that turns a send whose end was sent into "not sent". | Once the end is begun, the final line's write and the answer's read use the session's own cancellable, and the send leaves `ending` only for `sent`, `failed` on the server's refusal, or `not_known` (second reading, M1). |
| An import that fails because of a send. | The sends made after a savepoint, by an insert that skips a conflict, one send for each person and address, with the device's key checked inside the savepoint; a failure there leaves the file recorded, and `books.send-check` makes the sends (second reading, M4). |
| A run that removes another run's copy. | Each run's copies hold its own token in their names, and a run removes only those; the tidy removes the rest after its grace time, never by an inode alone (second reading, S4). |
| Mail leaving by another route while a VPN is down. | The mail traffic kind under the binding; refused while the interface is down; nothing falls back. |
| A hostile or broken mail server. | Its answers read by a bounded, fuzzed parser; their text cut, cleaned and escaped where shown; TLS checked, so a server that is not the one set cannot pass as it. |
| An address changed after it was approved. | Addresses cannot be changed; a new one waits again; approvals are recorded; an administrator made a user loses their own approvals. |
| A person's devices seen by others. | Shown to their owner, and to administrators on Sending books only; the history names neither the device nor the person; the logs name the device, never its address. |
| A device name made to read as another. | Bidirectional controls taken out of names. |

### Tests

Test programs: `tests/test-mail.c` (the SMTP client and the message, against a stand-in mail server with TLS from a test authority, no database), `tests/test-books-kindle.c` (the sends, the devices and the copies, with a database and the stand-in), `tests/test-book-file.c` (the repair), `tests/test-web-books.c` (the pages), `tests/test-outbound.c` (the binding), and the tests of the shared code named below. Each rule above has a test here, and each test here a rule above.

Devices and who may:

- `/books/devices/address-form`: With `books.device_domains` set to `kindle.example` for the test, each of these fails the rule's form, and is refused both as a device address and as `books.mail_from`: `a@kindle.example@evil.example`, `"a"@kindle.example`, `a@kindle.example.`, `a@kindle.example,b@evil.example`, `a(c)@kindle.example`, `a%b@kindle.example`, an address with CR, LF and `RCPT TO:` in it, a local part of 65 characters, and an address of 255 bytes. `A@KINDLE.EXAMPLE` is stored as `a@kindle.example`. `a@evil.kindle.example` and `a@xn--kndle-9ya.example` pass the form and are refused as device addresses by the list of domains, and the second is shown as written. A device row altered in the database to hold CR and LF is refused by the column's CHECK; with the CHECK dropped for the test, the job refuses it before any command is sent, and a `books.mail_from` altered in the database is refused when the session begins.
- `/books/devices/name-form`: A device name with a bidirectional control is stored without it; a second name that differs only in case is refused.
- `/books/devices/waits-for-approval`: An address that a user adds waits, no Send names it, and Sending books lists it.
- `/books/devices/domain-refused`: An address whose domain is not in `books.device_domains` is refused when added and cannot be approved; adding a domain shows the warning.
- `/books/devices/shared-address`: An address that another person holds is taken, and Sending books marks it "also a device of" that person.
- `/books/devices/own-only`: A send to another person's approved device is refused, an administrator's post included.
- `/books/devices/approved-by-admin`: An administrator's approval is recorded with who and when, and a send to the address is then queued.
- `/books/devices/revoked`: An address revoked after a send was queued is not sent to, and the send fails with the reason.
- `/books/devices/demoted`: When an administrator is made a user, the addresses they approved for themselves wait again.
- `/web/books/rights`: Read, Send and Download for an administrator, a user with and without the switch, and a requester.
- `/web/books/device-ids-of-others`: `POST /books/<id>/arrival`, `POST /books/<id>/send` and `POST /account/devices/<n>/remove` with another person's device id are answered as for a device that does not exist, and change nothing.
- `/web/books/mail-off`: With `books.mail_way` off, no Send is shown, a posted send is refused, and a book that arrives with a wish is `not_sent` with the reason.

The session (stand-in server):

- `/mail/smtp/no-starttls`: A server on a STARTTLS port that offers no STARTTLS is left before AUTH or MAIL.
- `/mail/smtp/wrong-certificate`: A certificate of another name or authority ends the session before anything else is sent.
- `/mail/smtp/tls-version`: A server that agrees only TLS 1.1 is left before AUTH or MAIL.
- `/mail/smtp/starttls-injection`: A byte after the answer to STARTTLS ends the session.
- `/mail/smtp/capabilities-again`: After STARTTLS, `EHLO` is sent again, and AUTH offered only before TLS is not used.
- `/mail/smtp/no-auth-mechanism`: A server that offers neither AUTH PLAIN nor AUTH LOGIN after TLS, while a user is set, is left, and the send fails with the reason.
- `/mail/smtp/auth-refused`: A 535 fails the send at once, begins the notice of the mail server, and keeps no text of the answer; `534 5.7.9` keeps both codes, and the page says that an app password is needed.
- `/mail/smtp/host-name`: An IP address as `books.smtp_host` is refused when saved.
- `/mail/smtp/size`: A message larger than the server's SIZE is not sent, and the page names the server's limit; with `SIZE 0` and with `SIZE` alone, `books.mail_max_bytes` applies; the size compared is the encoded message's, and `MAIL FROM` carries it.
- `/mail/smtp/accepted`: A 250 to the end of the message makes the send `sent`, with the time.
- `/mail/smtp/final-answer`: Each answer to the final line has the outcome of step 8: a 250 makes the send `sent`; a 451 makes it `failed` with "the mail server said it did not take it" and the code, is not tried again, and the page says beside Send again that it can deliver a second copy; a 554 makes it `failed` with the same warning; a 354, an answer of each code that the parser refuses (`150`, `099`, `600`, `999`, `260`, `590`), an answer that cannot be read, no answer and a connection lost make it `not_known`; every code recorded passes the column's CHECK; in each, the stand-in received exactly one end of data, and no second session comes.
- `/mail/smtp/lost-after-end`: The connection lost after the end of the message makes the send `not_known`, and no retry is made.
- `/mail/smtp/temporary`: A 4xx before the end of the message, an answer that does not come within its time limit, and an answer that cannot be read before the end are tried again on the queue's back-off, at most three times, then fail.
- `/mail/smtp/reply-codes`: The parser reads codes from 200 to 559 with a second digit from 0 to 5, and refuses a first digit outside 2 to 5 and a second outside 0 to 5 as an answer that cannot be read; the fuzz target has a seed of each (second reading, M3).
- `/mail/smtp/settings-per-try`: A password, a host and `books.mail_from` changed while a session runs are not used in that session, and are used by the next try (second reading, S10).
- `/web/books/check-server`: Check the server says the TLS version, the certificate's name, the SIZE, the AUTH mechanisms and whether the sign-in was taken, sends no message, and refuses a second check within a minute.
- `/mail/message/header-injection`: A title and an author with CR, LF, quotes, a semicolon, "Bcc:" and characters outside ASCII give the headers Axis writes, one recipient, and a file name in its two safe forms.
- `/mail/message/shape`: One recipient, the fixed subject, a text part and the attachment, base64 lines of 76 characters, no line over 998 bytes.
- `/mail/message/line-endings`: In the bytes that the stand-in receives between the answer to `DATA` and the final line, every CR is followed by an LF and every LF follows a CR, and no line begins with an unstuffed `.`; a stand-in that also ends data at a bare LF and a `.` finds the end only at the final line (second reading, S3).
- `/mail/secrets/nowhere`: With the SMTP password set and the log level at debug, no page, log line, job row, event, history entry, notice or error of a send (sent, refused, failed, each fault forced) holds the password or its base64.
- `/mail/secrets/no-command-line`: A send starts no program.

The send:

- `/books/kindle/ending-fenced`: A run whose lease was taken by another run, and a run whose send is no longer `sending`, do not send the final line, and the stand-in sees no end of data from them; each removes only the copies it made.
- `/books/kindle/take-and-records`: The four statements of "The send": the take moves a send from `queued`, `preparing` or `sending` only while the job is the run's, and refuses one in `ending` or a final state; a change under the lease finds no row after another run's take; a run whose take finds `ending` records `not_known` and keeps the lease; the end's record writes `sent` from `ending` and from `not_known` under the run's lease with the job no longer the run's, and `not_known` only from `ending`; a run that holds neither the lease nor the end records nothing (second reading, M5).
- `/books/kindle/stop-while-ending`: A Cancel on the Jobs page, a shutdown and a lost lock, each while the stand-in holds back its answer to the final line: the run keeps waiting with the session's own cancellable; a 250 then makes the send `sent`, a 451 `failed`, and no answer `not_known`; after a shutdown whose grace ends first, the next run records `not_known`; the send is never `queued`, `not_sent` or `failed` without the server's answer, and the stand-in sees one end of data (second reading, M1).
- `/books/kindle/cancel-before-ending`: A Cancel while a send is `preparing` and while it is `sending`: the final line is not sent, the send is `failed` ("cancelled") at once, and a new send of the book to the device can be made at once; a Cancel of a job that no run holds leaves the send `queued` until `books.send-check` or the person's next post ends it `failed` ("cancelled") (second reading, M1).
- `/web/jobs/send-retry-elsewhere`: The Jobs page refuses Retry of a failed or cancelled `books.send` job with its sentence that points to Send again, and leaves the job's attempts as they were; `books.send-check` is retried as itself (second reading, M1 and S8).
- `/books/kindle/end-not-begun`: The commit of `ending` made to return an error after it committed: the final line is not written; the run, once the database answers, moves the send back to `queued` with a try used and `ending_at` null, or to `failed` on the job's last attempt; the stand-in sees no end of data from that session (second reading, S1).
- `/books/kindle/at-send-time-locked`: A revocation, a demotion, the switch turned off and `books.device_domains` changed, each committed after the run's last check before `ending` and before the transaction reads its rows, stop the final line; the same change made while the transaction holds its rows waits for its commit; a person removed while it holds them waits, and neither deadlocks (second reading, S2).
- `/books/kindle/tries-from-attempts`: A run handed back at a graceful stop uses no try, a run whose daemon is killed uses one, the send is `failed` on the job's fourth attempt whatever `tries` says, `tries` past 10 is stored, and a send handed back many times is not refused by any CHECK (second reading, S8).
- `/books/kindle/restart-in-each-state`: A daemon stopped in `queued`, `preparing` and `sending` gives, at its next start, exactly one message at the stand-in; stopped in `ending`, it gives `not_known`, no retry and no message; a 250 that reaches the run that wrote `ending` after another writer recorded `not_known` makes the send `sent` (statement 3).
- `/books/kindle/revoked-during-session`: A device revoked, a switch turned off, a device removed and sending turned off while the message is being written: the final line is not sent, and the send fails with the reason.
- `/books/kindle/removed-during-send`: The book, its file, the device and the person, each removed while a send is `queued` and while it is `sending`: the send fails before `ending`, its row is kept with its names, and its copies go; removed while it is `ending`: the answer is recorded.
- `/books/kindle/left-behind`: A send left in `ending` with no job becomes `not_known`, and one left in `preparing` with no job becomes `failed` ("interrupted"), or `failed` ("cancelled") when its job was cancelled; a person's post of the same file to the same address ends such a send first and makes the new one.
- `/books/kindle/schema`: The database refuses a second device of one person with the same address or a name that differs only in case, a second open send of a file to an address by one person, a second wish of one person, device and book, a second place of one person and book, and a state outside each CHECK; it refuses a send in `preparing`, `sending` or `ending` without a lease, one in `ending` without `ending_at`, a `server_code` of 600 or 260 and an `address_key` that is not 32 bytes, and takes a `failed` send with `ending_at` and a `queued` one after "The end not begun" (second reading, S9 and M3).
- `/books/kindle/limits-before-send`: A book above the smallest limit has no Send, and a posted send is refused naming the limit.
- `/books/kindle/per-person-day`: A person's send past `books.sends_per_person` in 24 hours is refused; queued, running, sent and not-known sends count, failed and not-sent ones do not, and a send tried three times counts once; 1,000 posts made at once make 20 sends; a send when it arrived past the limit is `not_sent`.
- `/books/kindle/per-installation-day`: A send past `books.sends_per_day` in 24 hours, of any person, is refused with the limit's words.
- `/books/kindle/again`: A second send of one book to one device within 24 hours asks to confirm.
- `/books/kindle/same-address`: A device removed and added again with the same address while a send of the book to it is open makes no second open send, and a send to it within 24 hours asks to confirm; two persons who hold one address each send without a confirmation, and neither sees the other's send (second reading, S7; question A13).
- `/books/kindle/message-id-kept`: Every try of one send carries the same Message-ID, a session cut off before the end included; Send again carries a new one (second reading, S5).
- `/books/kindle/device-owner-tied`: The database refuses, at the commit, a send whose device is another person's, and at once a wish whose device is another person's; a device removed, and a person removed with their devices, leave each send with `device_id` null, whatever order the keys' actions run in (second reading, S6).
- `/books/kindle/one-at-a-time`: Two sends queued together run one after the other, on the queue `books.mail`, and `axis-worker` cannot claim a `books.send` job.
- `/web/books/mobi-not-sent`: A book whose only file is a MOBI, and whose EPUB copy is not ready or could not be made, offers Download and no Send, and says why. (With a ready copy, `/books/kindle/converted-sent`, section 6e.)
- `/books/kindle/no-room`: Too little room for the copies is tried again on the schedule, uses a try, and fails with the reason after the last.
- `/books/kindle/hash-check`: The filed file is read once; a file replaced after the copy was made is never read again; a file whose size or SHA-256 differs is not sent; a file with no SHA-256 is sent, the page says so, and its SHA-256 is recorded.
- `/books/kindle/pdf-as-it-is`: A PDF is sent as it is, with no repair; a KEPUB is not sent; and a MOBI and an AZW3 are never sent as they are, only as their EPUB copy (section 6e).
- `/books/kindle/copy-tidy`: The work area's tidy leaves the copies of a send in `sending` whose token is the send's lease, and removes, after its grace time, those of a `failed` send and those of an earlier run of a send in `sending` whose token is not its lease; an `.axis-partial-` file on a Movies volume and on a TV volume is handled as before.
- `/web/books/send-state`: The book's page says "the mail server took it", "cannot tell" or why it failed, that Amazon may still refuse it, the documents copied unchecked, and asks for the card again only while a send runs; beside Send again, after `not_known` and after `failed` on a refusal of the final line, it says that Send again can deliver a second copy, and after a failure before the end it does not; a send left behind says that Axis stopped trying.
- `/web/books/history-private`: A send's events in History name neither the person nor the device; the sends card shows a send to its person and to administrators only, with the person's name to administrators.
- `/web/books/notice-mail-server`: A refused sign-in makes one notice that names the mail server and links to Sending books, and a passing check ends it; a person's failed, not-known or not-sent send makes no notice.

The repaired copy:

- `/book-file/kindle-fix/repaired-copy`: A repaired copy has the book's language and no image element without a source, and the filed file's SHA-256 is unchanged.
- `/book-file/kindle-fix/hostile`: A copy that cannot be repaired within the bounds is not sent, with the bound named, and each fuzz seed passes.
- `/book-file/kindle-fix/untouched`: Each entry without an edit is copied byte for byte, `mimetype` is first and stored, and a second repair finds nothing.
- `/book-file/kindle-fix/zip-flags`: An entry whose name is outside ASCII keeps bit 11 and is read under the manifest's name; bit 3 is clear on every entry; an `img` without a source that holds text keeps the text.
- `/book-file/kindle-fix/never-changes`: The unique identifier, the manifest, the spine, the text of every document and every image are the same in the copy.
- `/book-file/kindle-fix/not-utf8`: A chapter without a declaration that is not UTF-8 stops the send with the reason.
- `/book-file/kindle-fix/unreadable-document`: A chapter that declares `windows-1252`, a UTF-16 chapter with a byte order mark, and a chapter with an internal subset are copied byte for byte, the other chapters are repaired, a link to one of them keeps its fragment, the send goes on, and the page says that 3 documents could not be checked.
- `/book-file/kindle-fix/body-id-link`: A link to a body's id, in the NCX, the navigation document and a chapter, loses its fragment and nothing else.
- `/book-file/kindle-fix/language`: A missing, an empty and a malformed `dc:language` are set from the file, the import, the edition or the profile in that order; a three-letter code with no two-letter form is written as it is; a well-formed tag is left; with no language known, nothing is sent.
- `/book-file/kindle-fix/filed-unchanged`: After a send that is sent, failed or not known, the filed file's SHA-256 is the same and the work area holds nothing of the send.

Send when it arrives:

- `/books/kindle/send-when-it-arrives`: A wish of a book whose file an import files becomes one send, made in the import's transaction.
- `/books/kindle/arrival-never-fails-import`: The second reading's sequence (an open send whose file was removed, a wish, a new file imported) records the file and makes one send of the new file, and the first send fails with "the book's file was removed"; two wishes of one person naming one device make one send; an open send of the same file, address and person makes no send and adds `send_not_made`; the sends' statements made to fail leave the file recorded and the wishes kept, and `books.send-check` then makes the send (second reading, M4).
- `/books/kindle/copies-by-token`: Two runs of one send, the first having lost its lease to the second: each run's copies hold its own token; the first, when its change finds no row, removes its own copies and not the second's; the second never removes the first's (second reading, S4).
- `/books/kindle/send-when-it-arrives-off`: Without a wish, nothing is sent when a book is filed.
- `/books/kindle/arrival-not-sent`: A send when it arrived whose device waits, was revoked, whose person's switch is off, or that is past the limit is `not_sent` with the reason, sends nothing, and makes no notice.
- `/books/kindle/arrival-only-import`: A file linked by identification or by hand fulfils no wish.

The binding, the pages and the shared code:

- `/outbound/mail/interface-down`: With the interface down, no connection to a public mail server is made, and the send waits.
- `/outbound/mail/local-relay`: Under the scope "internet", a relay at a private address is reached directly.
- `/outbound/kinds-unchanged`: The traffic kinds that existed before bind as before, and the Outbound network page lists "Mail for books".
- `/web/users/books-switch-unchanged`: The Users page shows the switch only while the Books module is on, and a change of role or of the switch leaves every other column of the person as it was.
- `/web/books/device-address-where`, `/web/books/mail-app-password-where`: The steps for Amazon written out, the steps of an app password with an account only for sending, and the link to Google's App passwords page, none carrying anything of the installation.

Deferred, with task 10.12 (not in stage 2b): `/books/kindle/gmail-paste` (a pasted address with another state, port, host or path is refused; one with the attempt's state signs in and keeps the refresh token only as the internal secret), `/books/kindle/gmail-scope` (a grant without `gmail.send`, or with a scope outside the four named, is refused and its token revoked), `/books/kindle/gmail-id-token` (an ID token of another `aud`, without `email_verified`, or whose `email` fails the address rule ends the sign-in), `/books/kindle/gmail-renew` (a refresh whose answer was lost is tried again with the same token; `invalid_grant` loses the sign-in with the notice), `/books/kindle/gmail-after-request` (a 429 or a 503 after the request went out is `not_known`; a request never sent is tried again), and `/web/books/gmail-client-where` (the steps and the link for a Google client).

### Left out

E-mail of any other kind (notices stay out, as `openspec/project.md` says); receiving mail; sending to an address that is not an approved device, or to several at once; a second attachment; converting (but for the EPUB copy of a MOBI-family file that stage 2c makes, which is sent in the file's place), and asking Amazon to convert a PDF; SMTP without TLS, and a switch that skips the certificate's check; the Gmail sign-in in stage 2b (designed above, task 10.12); sign-ins to other mail services (such as Outlook) and OAuth over SMTP (restricted for Gmail); signing mail with DKIM; learning whether Amazon delivered a book (that needs reading a mailbox); the project's own Google client; links to Amazon's pages for each store (question A3); sending a KEPUB; a plugin event for a send; and notices for each person, so that a person's own failed send is followed on the book's page only.

### Decisions for the owner

Each has a default, which this design and the spec deltas take. Each is marked "default taken; the owner may change it".

- **A1. Build the Gmail sign-in in 2b?** The owner chose both ways from the start on 2026-12-15. Default taken: no. Build SMTP; recommend an app password of a Gmail account made only for Axis's sending, given to the deployment from a file; keep this design as a deferred section and task 10.12; build the sign-in when app passwords stop working for the owner's account, or when the owner wants no password of the account stored. The review agreed, and added what each secret can do (S14). Default taken; the owner may change it.
- **A2. If it is built, whose Google client?** Default taken: each administrator's own Desktop client, "In production" and unverified, finished by a pasted address. A client of the project's needs Google's verification for a sensitive scope before any installation can rely on it. Default taken; the owner may change it.
- **A3. Amazon's pages: steps only, or links?** Default taken: steps written out in 2b. Links for each Amazon store can come later, once a person has opened each store's address by hand and it is added to `NAMED_HOSTS`. Default taken; the owner may change it.
- **A4. Who may read and send?** Default taken: a switch for each person, "May read and send books", set by an administrator, off by default for users; always for administrators; never for requesters. Default taken; the owner may change it.
- **A5. Download for household members in 2b?** The plan gave it to them in stage 7. Default taken: the switch of A4 gives Download in 2b too. A person who may read the whole book in the browser and send it to their own Kindle holds it already, and the switch is the administrator's decision. Default taken; the owner may change it.
- **A6. The limits by default.** Default taken: 20 sends for each person and 100 for the installation in any 24 hours, counting the sends queued, running, sent and not known, and not those that failed or were not sent; 25,000,000 bytes when an SMTP server announces no SIZE, `SIZE` alone or `SIZE 0`. Default taken; the owner may change it.
- **A7. The domains by default.** Default taken: Amazon's domain only, the one in `@kindle.com`; an administrator adds others to `books.device_domains`, and the page warns that a general mail domain opens every address on it, once approved. Default taken; the owner may change it.
- **A8. A private relay's certificate.** Default taken: trusted through the container's trust store only, with no setting that skips the check. Default taken; the owner may change it.
- **A9. Mail under the scope "internet".** Default taken: bound, as metadata is, so that mail fails closed with the rest when the VPN is down; the guide notes that Google may question a sign-in from a VPN's address. Default taken; the owner may change it.
- **A10. Notices of sends.** The first design made a notice for each book whose last send failed or was not known. The review disagreed (S3), and its side is taken: one notice, `books.mail`, names the mail server and links to Sending books when the server or its settings fail sends; no notice is made about a person's send, which the person follows on the book's page, until notices for each person exist. Default taken; the owner may change it.
- **A11. A file with no SHA-256 recorded** (new, M2). Default taken: sent without the check, the page and the send saying so, and the SHA-256 taken then recorded, so that the next send is checked. The other way: refuse to send such a file until stage 3 or a person records one. Default taken; the owner may change it.
- **A12. A 4xx answer to the end of the message** (new, M3; its default changed by the second reading, M2). Default taken, (b): Axis does not try the send again. The send is `failed` with the sentence that the mail server said it did not take it and its code, and the book's page offers Send again, with the sentence that pressing it can deliver a second copy if the server had in fact taken the first. A 5xx answer to the end is shown the same way. The other way, (a): the send goes back on the retry schedule, as the first revision of this design had it. Its cost: whenever a server took the message and answered 4xx all the same (believed: a filter or proxy in front of a provider's queue that lost the queue's 250 answers 451 although the message was queued; RFC 1047 describes the same lost answer one hop nearer), the book arrives twice with no person asked, and the design, the spec and the guide would have to say so; the stored Message-ID softens it only where a receiver drops a repeated Message-ID (believed). (b) keeps every second copy behind a person's Send again and the page's warning. Under either, a 4xx answer before the end of the message is tried again on the schedule, since nothing was taken. Default taken; the owner may change it.
- **A13. Two persons who hold one address** (new, second reading, S7). A household's shared Kindle may be a device of two persons. Default taken: each person's sends are their own. The unique index of one open send and the confirmation within 24 hours count a person's own sends to an address, a device removed and added again included, so that two persons who send one book to one shared address within a day each send it, and it arrives twice. The other way: count every person's sends to an address, so that the second person is asked to confirm, or is told that the book is already on its way; its cost is that a person learns from it what another person sent to that address, which the book's page and History otherwise keep to that person and the administrators (S4). Sending books already marks such an address "also a device of" for the administrator who approves it. Default taken; the owner may change it.

### The review's findings, and where each is answered

| Finding | Answered in |
|---|---|
| M1, a document that the strict reader refuses | "The repaired copy", "Documents that the strict reader refuses": copied as stored, never edited, the send goes on, and the page says so; a document without a declaration that is neither UTF-8 nor UTF-16 still stops the send. |
| M2, the SHA-256 check | "The repaired copy", step 2: one read into a copy, hashed from the same bytes, and the repair reads only the copy; no SHA-256 recorded is question A11; a PDF takes the same steps. |
| M3, at most once | "The session", steps 6 to 8, and "The send": the state table; the change to `ending` under the run's lease; every answer to the final line; the restart in each state; SIZE 0 and the encoded size; the Gmail exception removed ("The Gmail sign-in: designed and deferred"). |
| M4, mixed content in htmx-glib | Section 6d, "From the EPUB to a chapter", step 7. |
| M5, keys and delete rules | "What is stored", with "A send when what it names is removed"; `not_sent` is a state; the replaced `book_event_kind`. |
| M6, the address rule's test | "Device addresses" and `/books/devices/address-form`; `%` dropped. |
| S1 | Section 6d, "Download"; "The message". |
| S2 | Section 6d, "Images", "Download" and "The security headers". |
| S3 | "The send", "Notices"; question A10. |
| S4 | "The send", "On the book's page" and "The history". |
| S5 | "Limits checked before a send", "What counts". |
| S6 | "The repaired copy", step 1, and "The send", "Tries": the retry schedule, using a try. |
| S7 | "Device addresses". |
| S8, S9, S10 | Section 6d. |
| S11 | "The four faults" (the image) and "The ZIP that the repair writes" (the flags). |
| S12 | "The work area's tidy". |
| S13 | "The Gmail sign-in: designed and deferred". |
| S14 | "SMTP", "Why an account only for sending"; "Gmail: what is possible"; question A1. |
| S15 | "Tests" (this section and section 6d). |
| S16, S17 | Section 6d, "The security headers"; "At send time" and the transaction that writes `ending`. |
| N1, N6, N7, N8, N9, N10, N13 | "The send" and "The outbound binding"; "The session", step 5; "SMTP"; "The four faults"; "Send when it arrives"; "An administrator made a user"; "Device names". |
| N2 | `book_mail_signin` is task 10.12's own migration (section 11). |
| N3, N4 | Section 6b, "The designs". |
| N5 | "Decisions" (M9), "Gmail: what is possible", and the sentence of `sent`, whose "about ten minutes" is gone. |
| N11, N12, N14, N15 | Section 6d. |

### The second reading's findings, and where each is answered

The state table of "The send" and the data model of "What is stored" were read a second time on 2026-12-16 (task 10.92), by someone who wrote neither, against `src/jobs/axis-job-lifecycle.c`, `src/jobs/axis-job-queue.c`, `src/web/axis-web-jobs.c` and `src/core/axis-module.h`. Its findings were checked against that code before each fix was taken: every claim gets a new token (`claim_sql`); the sweep passes over this daemon's busy workers; a graceful stop hands a job back and gives its attempt back (`hand_back_sql`); the take-back ignores leases; the Jobs page's Retry sets the attempts to none (`retry_sql`) unless the kind is registered with `job_retry_elsewhere`; a Cancel of a running job asks its handler to stop through its context and records it as cancelled unless the handler succeeds; a daemon that lost its lock ends itself when its handlers have not returned after `AXIS_DAEMON_LOCK_STOP_GRACE_MS`. Every finding held.

| Finding | Answered in |
|---|---|
| M1, `ending` left to "not sent" by a stop | "The send": "The end of the message", "A stop request" and the state table: once the end is begun, the send leaves `ending` only for `sent`, `failed` on the server's 4xx or 5xx, or `not_known`, whatever stops the run; the final line's write and the answer's read use the session's own cancellable. A Cancel before the end is `failed` ("cancelled") at once, and a Cancel of a job that no run holds is ended by `books.send-check` or the next post. The Jobs page refuses Retry of `books.send`, with a sentence that points to Send again ("The Jobs page"). Decision M6; "The session", step 8. Tests `/books/kindle/stop-while-ending`, `/books/kindle/cancel-before-ending`, `/web/jobs/send-retry-elsewhere`. |
| M2, a retry after a 4xx to the final line | Option (b) is the default of question A12: no retry, `failed` with the server's code, and Send again with the warning; option (a) and its cost are kept in A12. "Sent twice, read off the table", "What Axis cannot know", "Tries" and the threats no longer claim that a retry cannot duplicate. A 4xx before the end is still tried again. Test `/mail/smtp/final-answer`. |
| M3, answers that fit no class | "The session", step 8: a table of every answer to the final line, with a 3xx, an answer that the parser refuses, and any other error `not_known`; the parser refuses a first digit outside 2 to 5 and a second outside 0 to 5; the CHECK of `server_code` is exactly what the parser reads. Tests `/mail/smtp/reply-codes`, `/mail/smtp/final-answer`, `/books/kindle/schema`. |
| M4, an import failed by the open-send index | "Send when it arrives", "A send never fails an import": the sends after a savepoint, by an insert with `ON CONFLICT ... DO NOTHING` and one row for each person and address, the device's key checked inside the savepoint, `send_not_made` for a wish that makes no send, and `books.send-check` making the sends when the savepoint failed. The unique index is on the file, not the book, so the reading's sequence gives a send of the new file. Test `/books/kindle/arrival-never-fails-import`. |
| M5, the late answer and the lease | "The send", "The statements that change a send": the take, a change under the lease, the end's record (with no job's clause, from `ending` or `not_known`) and the not-known of another writer (which keeps the lease). The late 2xx is kept, since the four statements agree. Tests `/books/kindle/take-and-records`, `/books/kindle/restart-in-each-state`. |
| S1, a commit with an unknown outcome | "The send", "The end not begun": the run that wrote `ending` and never began the final line moves the send back to `queued` (a try used) or to `failed` on the last attempt, and `ending_at` is made null. When it lost its job first, `not_known` covers a send that was not sent, and "What Axis cannot know" says so. Test `/books/kindle/end-not-begun`. |
| S2, "At send time" against a snapshot | "At send time": the row's own columns, the person, the device, the file and the two settings read `FOR SHARE` in the order of a removal's cascade, and the change to `ending` made with the columns read. Test `/books/kindle/at-send-time-locked`. |
| S3, line endings | "The session", step 7: CRLF only before the final line, no bare CR or LF. Test `/mail/message/line-endings`. |
| S4, copies removed after the send was lost | "The repaired copy", step 5, "The copies' names" and "The work area's tidy": each run's copies hold its token, a run removes only its own, and the tidy decides by the name and the send's lease. The fix differs from the one offered ("a run that lost the send removes nothing"): a run that lost the send still removes the copies that its token proves its own, and nothing else. Test `/books/kindle/copies-by-token`. |
| S5, the Message-ID | "The message": `book_send.message_token`, the same for every try. Test `/books/kindle/message-id-kept`. |
| S6, device and person not tied | "What is stored": `UNIQUE (id, user_id)` on `book_device`; the wish's key `(device_id, user_id)` with CASCADE; the send's `book_send_device_owner`. The send's key differs from the one offered (`ON DELETE SET NULL (device_id)`): when a person is removed, PostgreSQL may run the send's own `user_id` key first, after which a key half null matches nothing and would leave the removed device's number in `device_id`, so the send's key is a check made at the commit (`NO ACTION`, deferred), and the columns' own keys set them to null. Test `/books/kindle/device-owner-tied`. |
| S7, rows, not addresses | "What is stored": `address_key`, and the unique index and the confirmation keyed on the person and the address. Two persons who hold one address are left to send on their own, which question A13 puts to the owner. Test `/books/kindle/same-address`. |
| S8, the try count | "The send", "Tries": the last try is the job's last attempt; `tries` counts takes, with no upper bound; a graceful stop uses no try and a kill does; the Jobs page's Retry is refused. Test `/books/kindle/tries-from-attempts`. |
| S9, CHECKs on `book_send` | "What is stored": `ending_at` one way, kept by a refusal of the final line and made null by "The end not begun"; `lease` set in `preparing`, `sending` and `ending`. Test `/books/kindle/schema`. |
| S10, settings | "SMTP", "Read once for each try". Test `/mail/smtp/settings-per-try`. |

## 6d. The reader: design (stage 2b, task 10.2)

Written on 2026-12-16, before any code, for the review by someone who did not write it (task 10.3). It is the second design pass of section 10 of `tasks.md`, "the reader". The owner's constraints are the frame: no hand-written JavaScript, with no exception; server-rendered pages with links and forms, and htmx attributes of the shipped library only; the content security policy kept strict; and a book treated as hostile, so that nothing from inside a book may run, load from another host, or style the page outside its own content.

**Revised after the review** of 2026-12-16 (task 10.3), as section 6c is: its findings on the reader (M4, S1, S2, S8 to S10, S15, S16, N11, N12, N14, N15) are answered below, and the last part of this section says where.

### What it does

A person who may read opens a book that Axis keeps in a folder of its own, as an EPUB or a KEPUB, and reads it in Axis's pages: a contents page, then one page of a chapter at a time, with links to the previous and the next page. Each page is made on the server for its request, from the filed file: the chapter is read by the bounded EPUB reader, rebuilt from an allow-list into elements that Axis makes, and placed in Axis's page. A book's images come through Axis after a check. Nothing of the book runs, loads from another host or styles anything, nothing of it is unpacked to a disk, and nothing of it is kept in the browser.

### Decisions

| # | Decision | Reason |
|---|---|---|
| R1 | A chapter is rebuilt, never filtered: the page holds elements that Axis makes from a fixed table, the book's text, and attribute values and addresses that Axis writes. | A filter must know every danger; a rebuild lets through only what it names. |
| R2 | The book's CSS, fonts, scripts, forms, frames, objects, media, MathML and SVG (but one cover form) are dropped. | Owner's constraints. Reading CSS safely is a parser of its own. |
| R3 | The pages' content security policy is unchanged. The answers that carry a book's bytes (an image, the file) add a second, narrower policy that sandboxes them, appended after the security headers so that both reach the browser. | Owner's constraint. |
| R4 | The bounded XML reader gains an XHTML mode: one document type declaration with no internal subset, and the named references of XHTML 1.0 from a fixed table. | EPUB chapters begin with a document type declaration and may use named references; the reader of stage 1c refuses both. |
| R5 | A chapter is cut into pages by its amount of text and its number of nodes, at the edges of its blocks, the same way every time. | A page's number is then a place; no script measures a screen. |
| R6 | A person's place is written when a page is opened by the person's own navigation. | It needs no script and no button. |
| R7 | EPUB and KEPUB are read. PDF and the MOBI family are offered for Download only. (Changed on 2026-12-17: the MOBI family is read through the EPUB copy of section 6e, by this reader, unchanged. PDF stays Download only.) | Each would need a large new parser, or the browser's own viewer on Axis's origin. The converter of section 6e runs libmobi in the helpers' sandbox, not in this reader. |
| R8 | Who may read is the switch of section 6c (question A4), which gives Download too (question A5). | One decision for each person covers reading, sending and downloading. |
| R9 | A book's text is placed only as text: each run of it is an htmx-glib fragment whose text is set, never markup. | htmx-glib escapes text; its raw markup calls would place a book's string as HTML. |
| R10 | Nothing of a book is kept in the browser: reader pages and images are `no-store`, and reader pages carry `hx-history="false"`. | A household shares devices; htmx's history otherwise keeps a page's body in local storage. |

### Who may read

An administrator, and a user whose switch "May read and send books" is on (section 6c, question A4). Never a requester. The book must have a present file of the format EPUB or KEPUB in a Books folder that Axis keeps, or, since stage 2c, a present file of the MOBI family there whose EPUB copy is ready (section 6e), which is read in its place: a book handed over is read in the library application, and a book found only in a Calibre library waits for open question 6. Each person's place is their own.

### Routes

| Method and address | What it answers |
|---|---|
| `GET /books/<id>/read` | The contents page: the book's title and authors, Start or Continue reading, the table of contents, and a note for a book laid out page by page. |
| `GET /books/<id>/read/<n>` | The first page of the n-th item of the spine. With `?to=<fragment>`: 303 to the page that holds that id, with `#bk-N`. |
| `GET /books/<id>/read/<n>/<p>` | Page p of the n-th item of the spine. |
| `GET /books/<id>/read/<n>/last` | 303 to the last page of the n-th item of the spine, worked out when the link is followed; when that item cannot be read, 303 to `/books/<id>/read/<n>`, which says why (S9). |
| `GET /books/<id>/read/image/<f>/<m>` | The m-th item of the manifest of the book's file f, when it is an image that passes the checks. |
| `GET /books/<id>/file` | The file, as an attachment (Download). |

Every address is GET: the reader has no form. Each answer checks, in order: the module is on; the person is signed in and may read (Download: may download); the book exists; it has a present file of a readable format in a folder Axis keeps; for an image, `f` is that file. A number in an address is ASCII digits only, 1 to 9 of them, with no leading zero, and not 0. `?to=` is at most 256 bytes as written, and its value, percent-decoded, must be valid UTF-8; a longer or invalid one leads to the item's first page (N15). Anything that fails is the answer of an address that does not exist, except that a signed-in person who may not read gets 403 with one sentence (`/web/books/read-numbers`).

### From the EPUB to a chapter

1. **The file** is opened through the volume guard, read only, as the import opens it, and read with `pread` on that descriptor.
2. **The container** is read by the code of the EPUB reader of stage 1c, split out of `axis-book-file.c` into `src/import/axis-book-epub.c` and shared with the import's reader and the repair of section 6c: the ZIP directory, the entries, `mimetype`, the marks of DRM, `container.xml` and the package document, within the bounds of `axis-book-file.h`. From the package document it also reads the manifest (each item's id, its address resolved to an entry's name, its media type and its properties; at most 10,000 items), the spine (each item and whether it is linear; at most 5,000), the navigation document (the item whose properties hold `nav`), the NCX (the spine's `toc`) and `rendition:layout`. A file that is locked, not an EPUB, or not readable within the bounds is not read at all. The import's reader reads what it read before, and its tests and fuzz seeds pass unchanged.
   - **The container kept in memory** (S8e). What the reader made of a container (the directory's entries, the manifest, the spine and the contents) is kept in memory for the last 4 files read, keyed by the file's identity as `fstat` gives it on the descriptor just opened: its device, inode, size, and change and modification times to the nanosecond. A request whose file differs in any of these reads the container again, and an entry is dropped after 10 minutes unused. Each chapter and each image is still inflated from the file at each request and checked as hostile, so a file changed under the cache gives a chapter or an image that fails its checks, never one that is not checked. Without it, each image would read the directory (up to 4 MiB) and the package document (up to 1 MiB) again, up to 100 times for one page (`/book-read/container-cache`).
3. **The chapter's entry** is inflated within a chapter's bound: 8 MiB inflated and 16 MiB packed, beside the 1 MiB of the metadata. A spine item whose media type is not `application/xhtml+xml` is not shown ("a part of the book that Axis does not show"), and Next passes it.
4. **The XML** is read by the bounded reader of `src/indexer/axis-indexer-xml.h`, in an XHTML mode that the indexers do not use:
   - One document type declaration, before the root, of the forms `<!DOCTYPE name>`, `<!DOCTYPE name PUBLIC "id" "address">` or `<!DOCTYPE name SYSTEM "address">`, with no internal subset, is skipped and never acted on. Nothing is fetched: the reader does no I/O. A declaration with `[`, a second one, or one after the root is refused, and so is every other `<!` declaration, as today.
   - The five predefined entities, numeric references, and the 253 named references of XHTML 1.0 (its Latin-1, symbol and special sets) are read, from a fixed table in the code, each as one character. Any other name is refused. No document can define one.
   - UTF-8 only, as today. A declaration that names another encoding is refused ("written in an encoding that Axis does not read"), and so is a document in UTF-16.
   - The limits of a chapter: 8 MiB, a nesting of 64, 32 attributes on an element, 100,000 elements, and names of 128 bytes. A KEPUB wraps each sentence in a `span` of Kobo's, which brings a long chapter closer to 100,000 elements, so some KEPUB chapters are expected to be refused; the guide's known limits say so (N12).
   - For the repair of section 6c only: the byte spans of start tags, of attribute values and of contents.
   - Everything else as the reader does today: no DTD, no external reference, no character that XML forbids, no invalid UTF-8, no document cut short. With the mode off, the reader refuses a document type declaration and a named reference as before (`/indexer-xml/xhtml-mode-off`). Its fuzz target, `tests/fuzz/fuzz-indexer-xml.c`, gains seeds of the mode.
5. **The rebuild.** The reader's events go through the allow-list (below) into a tree of Axis's own: a node is a tag number from Axis's table, a few attributes with values that Axis wrote, text, and children. The ids and links are collected. GLib only, in the fuzz library: `src/import/axis-book-chapter.c`, with the fuzz targets `tests/fuzz/fuzz-book-chapter.c` (the string writer) and `tests/fuzz/fuzz-book-chapter-served.c` (the writer that is served, `src/modules/books/axis-books-read-page.c`), which assert that every element and attribute of the output is in the allow-list, that every address is of a form that Axis makes, and that the output keeps the content model (below).
6. **The pages** are cut (below).
7. **The page** (M4). The nodes of page p become htmx-glib nodes:
   - An element is made by `htmx_node_new()` with a tag name that is a constant of Axis's table, and its attributes are set from Axis's names and values. htmx-glib writes an attribute's name as it is given, so only constants are given; it escapes a value's `&` and `"`.
   - htmx-glib has no text node, and a node's own text is written before all of its children (`htmx_node_real_render_content()` in `deps/htmx-glib/src/element/htmx-node.c`). So mixed content such as `a <em>b</em> c` is built as children in their order: each run of text is an `HtmxFragment`, which writes no tag, whose text is set with `htmx_node_set_text_content()`, which htmx-glib escapes (`&`, `<`, `>`, `"` and `'`). An element's own text is never set.
   - The void elements of the table, `br`, `wbr`, `hr` and `img`, are marked with `htmx_node_set_void_element()`. `htmx_node_new()` leaves them not void, and a `</br>` would be read by every HTML parser as a second `br`.
   - `htmx_node_set_html_content()`, `htmx_node_append_html_content()`, `htmx_node_html()`, `htmx_builder_raw_html()` and a template's raw substitution are never called in `src/import/axis-book-chapter.c` or in the reader's views (`src/modules/books/axis-books-read.c`). A check that builds nothing, `make check-book-markup` (`tests/tools/check-book-markup.py`, among the checks that `make check` runs first), refuses them in those files. It also refuses `htmx_response_set_content`, the string writer's name (`axis_book_chapter_page_html`) in the reader's files, token pasting (`##`), and `htmx_element_set_attribute` with a name that is not a string literal, except the one named call that passes an attribute name of Axis's own constants.
   - No string of a book's is ever placed in HTML as markup (`/book-read/chapter/text-runs`).

### The allow-list

**Namespaces.** The reader reports names as written, so the rebuild resolves namespaces itself from the `xmlns` attributes in scope. Only an element in the XHTML namespace is kept or unwrapped. In an `epub:switch`, the content of `epub:default` is kept and every `epub:case` is dropped. An element of any other namespace is dropped with its content, except the SVG cover form below.

**Elements.**

| What becomes of it | Elements |
|---|---|
| Kept as itself | `p`, `h1` to `h6`, `blockquote`, `pre`, `hr`, `ul`, `ol`, `li`, `dl`, `dt`, `dd`, `figure`, `figcaption`, `table`, `caption`, `thead`, `tbody`, `tfoot`, `tr`, `th`, `td`, `a`, `em`, `strong`, `i`, `b`, `u`, `s`, `small`, `sub`, `sup`, `cite`, `q`, `abbr`, `code`, `kbd`, `samp`, `var`, `mark`, `dfn`, `del`, `ins`, `ruby`, `rt`, `rp`, `bdi`, `bdo`, `br`, `wbr`, `img` |
| Kept as `div` | `div`, `section`, `article`, `aside`, `header`, `footer`, `nav`, `main`, `address`, `hgroup`, `center`, `details`; `summary` as `p` |
| Unwrapped: the element goes, its text and children stay | `span`, `font`, `big`, `tt`, `time`, `data`, `label`, `legend`, `fieldset`, `form`, `dialog`, and every XHTML element not named in this table |
| Dropped with its content, nothing in its place | `script`, `noscript`, `template`, `style`, `head` with `title`, `meta`, `link` and `base`, `input`, `button`, `select`, `option`, `optgroup`, `textarea`, `datalist`, `epub:case`, `epub:trigger`, and any element of another namespace |
| Dropped with its content, a placeholder in its place | `iframe`, `frame`, `frameset`, `object`, `embed`, `applet`, `param` ("Something embedded that Axis does not show"); `audio`, `video`, `source`, `track` ("Sound or video that Axis does not show"); `canvas`, `map`, `area`, `svg` but the cover form ("A drawing that Axis does not show"); `math` ("A formula that Axis does not show") |

A placeholder is text that Axis writes, in brackets, in a `span` of Axis's own class.

**The SVG cover form.** An `svg` whose one drawable child is a single `image` (with `xlink:href` or `href` to an image of the manifest of the four types below), as EPUB tools write a cover page, becomes one `img` of that image, with the book's title as its `alt`.

**The content model** (S10). The page is a document in no-quirks mode (`<!DOCTYPE html>`), and the browser's HTML parser must build from it the tree that Axis wrote: no rule of HTML's tree construction may close, move or reopen an element of Axis's. The rebuild applies these rules from the root down, each element as it is placed:

| Rule of HTML's parser ("in body" and "in table" modes) | What the rebuild does |
|---|---|
| A start tag of `address`, `article`, `aside`, `blockquote`, `center`, `details`, `dialog`, `dir`, `div`, `dl`, `fieldset`, `figcaption`, `figure`, `footer`, `form`, `h1` to `h6`, `header`, `hgroup`, `hr`, `li`, `dd`, `dt`, `listing`, `main`, `menu`, `nav`, `ol`, `p`, `plaintext`, `pre`, `search`, `section`, `summary`, `table`, `ul` or `xmp` closes an open `p`. Of the tags that Axis writes, these are `blockquote`, `dd`, `div`, `dl`, `dt`, `figcaption`, `figure`, `h1` to `h6`, `hr`, `li`, `ol`, `p`, `pre`, `table` and `ul`. | A `p` with one of these at any depth below it becomes a `div`. |
| A heading's start tag pops a heading that is the current node. | A heading whose parent is a heading is unwrapped. |
| An `a` start tag while an `a` is open closes the first. | An `a` inside an `a`, at any depth, is unwrapped. |
| An `li` start tag closes an open `li`, looking past `div`; a `dd` or `dt` start tag closes an open `dd` or `dt` the same way. | An `li` is kept only as a child of `ul` or `ol`, and a `dd` or `dt` only as a child of `dl`; elsewhere each becomes a `div`. |
| An `rt` or `rp` start tag inside a `ruby` closes an open `rt`, `rp` or `p`. | `rt` and `rp` are kept only as children of `ruby`; elsewhere they are unwrapped. |
| In a `table`, `thead`, `tbody`, `tfoot` or `tr`, an element that is not a table part, and text that is not white space, are moved before the table (foster parenting). | Such an element, and such text in a `p`, are placed after the table; white space there is dropped. |
| A `table` start tag in a `table`, `thead`, `tbody`, `tfoot` or `tr` closes the first table. | Such a table is placed after the outer table. A table in a `td`, a `th` or a `caption` stays. |
| A `tr` directly in a `table` gets a `tbody`; a `td` or `th` directly in a table section gets a `tr`; a table part's start tag in a cell closes the cell. | A `tr` in a `table` is put in a `tbody`, and cells side by side in a table section in one `tr`. `caption` is kept only as a table's first child, `thead`, `tbody` and `tfoot` only as a table's children, `tr` only in those three, and `td` and `th` only in a `tr`; any other table part is unwrapped. |
| A line feed right after `<pre>` is dropped. | A `pre` whose text begins with a line feed gets one more line feed first. |
| `</br>` is read as `<br>`. | Void elements are written as void (step 7). |
| The content of raw text elements (`script`, `style`, `textarea`, `title`, `xmp`, `iframe`, `noembed`, `noframes`, `plaintext`) is not markup, and `svg` and `math` are foreign content. | None of them is kept. |
| Some browsers flatten nesting past a depth of a few hundred. | Elements nested deeper than 32 are unwrapped. |

Every text and attribute value is escaped, so the browser's reading of the page could at worst move text, never make an element: this is a matter of a page looking as its book does, not of script. It is tested by `/book-read/chapter/content-model`, which gives each row an input and the exact HTML that Axis must write, and by the fuzz target, which checks each output against this table with a checker of its own, written from HTML's rules and not from the rebuild's code. The review asked for a test that reads the output with an HTML5 tree builder. The project links none and its test image has none, and adding one as a dependency for a check that cannot reach script is out of proportion. Instead, in the build's pull request, a person opens the pages of `/book-read/chapter/content-model` in a browser, compares the tree that its developer tools show with the tree Axis wrote, and records the result in the guide page's **Verified** note.

**Attributes.** Every attribute not in this table is dropped.

| On | Attribute | Kept as |
|---|---|---|
| Every kept element | `lang`, `xml:lang` | `lang`, when shaped as a language tag (section 6c), at most 35 characters. |
| Every kept element | `dir` | `dir`, when `ltr`, `rtl` or `auto`. |
| Every kept element | `id` | `id="bk-N"`, N Axis's number for it in this chapter (below). |
| `a` | `href` | An address that Axis makes (below), or none. |
| `img` | `src` | Axis's address of the image, or the image is not shown. |
| `img` | `alt` | Text, at most 500 characters. |
| `img` | `width`, `height` | Whole numbers from 1 to 10,000. |
| `img` | `loading`, `decoding` | Not the book's: Axis writes `loading="lazy"` and `decoding="async"` on every `img` it keeps (S8d). |
| `td`, `th` | `colspan`, `rowspan` | Whole numbers from 1 to 100. |
| `th` | `scope` | `row`, `col`, `rowgroup` or `colgroup`. |
| `ol` | `start`, `reversed`, `type` | A whole number within a million either side of 0; present or not; `1`, `a`, `A`, `i` or `I`. |
| `li` | `value` | A whole number within a million either side of 0. |
| `abbr` | `title` | Text, at most 200 characters. |
| `bdo` | `dir` | `ltr` or `rtl`; a `bdo` without one is unwrapped. |

Among those dropped: `style`, `class`, `name`, every `on...` event attribute, every `hx-...` and `data-...` attribute (so `data-hx-...` too), `sse-...` and `ws-...`, `xml:base`, `epub:type`, `role` and `aria-...`, `srcset`, `usemap`, `ismap`, `target`, `rel`, `download`, `ping`, `cite`, `longdesc`, `background`, `poster` and every `xlink:` attribute.

**The container.** The content sits in `<article class="book-text" hx-disable lang="<the book's language>">`, with Axis's own Previous, Contents and Next outside it, above and below. htmx processes nothing under `hx-disable`. That is a second wall behind the allow-list, which matters because the page's `body` carries the session's token for htmx's requests (`hx-headers`): an htmx attribute of a book's, were one ever to pass, could otherwise send a request with that token. The navigation and the `article` sit in Axis's wrapper, `<div class="book-reader" hx-history="false">`, outside the `hx-disable` (below, "The security headers").

**Ids.** An id is kept as `bk-N`, with N its number in the order of the chapter, from 1 to 10,000. Ids past that are dropped, and a second element with an id already seen gets none. No id that a book writes reaches the page, so a book cannot take an id that Axis's pages or htmx use, and with `name` dropped it cannot shadow a part of the page's document.

**Addresses.** Every address in a page is one that Axis makes, from numbers and a percent-encoded fragment. A book's `href` or `src` is read so:

1. It is split at its first `#`. A query (`?`), a scheme (letters, then `:`), or a start of `//` makes it an address outside the book. A path that starts with `/` is refused.
2. The path is percent-decoded (valid UTF-8 only), resolved against the folder of the document that holds it (`.` dropped; `..` takes off one folder and is refused above the top; an empty segment refused), at most 1,024 bytes, and looked up among the manifest's items by exact entry name.
3. **A link** to an item of the spine becomes `/books/<id>/read/<n>`, with `?to=` and the fragment percent-encoded when it has one of at most 256 bytes. A link to an id of the same chapter becomes `/books/<id>/read/<n>/<p>#bk-N`, or `#bk-N` on the same page. A link to an item that is not in the spine, or to nothing, is no link, and its text stays.
4. **`?to=`:** the chapter's handler finds the page that holds that id and answers 303 there, with `#bk-N`. An id it does not find leads to the first page.
5. **An address outside the book**, `http` or `https`, is no link: its text stays, followed by the address in brackets, at most 200 characters, with the bidirectional controls (U+061C, U+200E, U+200F, U+202A to U+202E, U+2066 to U+2069) taken out, so that a person can copy it and it cannot be made to read as another address (N13). The address is in an element of Axis's own, `<bdi class="book-address" dir="ltr">`, which isolates it from the text around it, so that a control in the book's text before or inside the link cannot read it backward. Any other scheme (`javascript:`, `data:`, `vbscript:`, `file:`, `mailto:`, `blob:` and the rest) is no link, its text stays, and no address is shown.
6. **An image** whose `src` resolves to an item of the manifest of the type `image/jpeg`, `image/png`, `image/gif` or `image/webp`, whose entry exists, becomes `/books/<id>/read/image/<f>/<m>`. Anything else (another type, SVG, an address outside the book, `data:`) is not shown, and its `alt`, else the placeholder "A picture that Axis does not show", is in its place.

**Bounds.**

| What | Bound | Past it |
|---|---|---|
| A chapter's entry | 8 MiB inflated, 16 MiB packed | The chapter is not shown. |
| Elements read | 100,000 | The chapter is not shown. |
| Nesting read | 64 | The chapter is not shown. |
| Nesting kept | 32 | Deeper elements are unwrapped. |
| Ids kept | 10,000 a chapter | Later ids are dropped. |
| Links kept | 10,000 a chapter | Later links keep their text only. |
| A page's text | 64 KiB, cut at the edges of blocks | The next page. |
| A page's nodes (elements and runs of text) | 5,000, cut at the edges of blocks (S8c) | The next page. |
| A block that cannot be opened (a table, a list) | 256 KiB of text or 20,000 nodes | Cut there; the page says that the rest is in the book's file. |
| Pages of a chapter | 200 | The rest is not shown, and the last page says so. |
| Images | 100 a page, and 200 million pixels in all on a page, by their headers (S8d) | Later images give their `alt` or the placeholder. |
| An image | 10 MiB inflated, 16 MiB packed; 10,000 pixels a side and 40 million pixels in all; 1,000 frames, and width times height times frames at most 400 million | The image route answers as for an address that does not exist. |
| Text kept from attributes | `alt` 500 characters, `title` 200 | Cut. |
| `?to=` | 256 bytes as written | The item's first page. |
| The contents | 2,000 entries, 6 levels, 300 characters a label | The rest is dropped; deeper entries are shown at the sixth level. |

### Pages of a chapter

The blocks of a chapter are the children of `body` in the rebuilt tree. While `body` holds one element only, a `div`, with no text beside it, that `div` is opened and its children are the blocks. A page ends after the block that brings its text to 64 KiB or more, or its nodes to 5,000 or more. A `div` whose own text is more than 64 KiB, or whose nodes are more than 5,000, is opened too, and its children are taken as blocks in its place. A table, a list or another block of more than 256 KiB of text or 20,000 nodes is cut there, and the page says that the rest is in the book's file. A chapter of 99,000 empty `br` elements is so cut into pages of 5,000 nodes, of which the reader shows at most 200. The cut is the same for the same file every time, so a page's number is a place. An id's page is known once the chapter is cut, which is how `?to=` and the links within a chapter find it.

Next goes to the next page of the chapter, then to the first page of the next linear item of the spine. Previous goes to the page before; from the first page of an item, it links to `/books/<id>/read/<n'>/last`, n' the previous linear item, which is worked out only when it is followed, so that the previous chapter is not read to make the page, and a previous chapter that cannot be read breaks nothing (S9).

### Images

The image route reads item m of the manifest of the book's file f:

- Its entry is at most 10 MiB inflated and 16 MiB packed.
- Its first bytes must be those of JPEG (`FF D8 FF`), PNG (its eight-byte signature), GIF (`GIF87a` or `GIF89a`) or WebP (`RIFF`, then `WEBP` at byte 8). Anything else, SVG and HTML and a script named `.jpg` included, is the answer of an address that does not exist.
- Its width and height, read from its header, are at most 10,000 pixels a side and 40 million pixels in all: JPEG's frame header, found by walking its segments within 1 MiB and 200 segments; PNG's IHDR; GIF's screen descriptor; WebP's VP8, VP8L or VP8X header. A header that cannot be read is refused. A frame that extends past the size counted, its offset included, is refused: a GIF's image descriptor past its screen, an animated PNG's `fcTL` past its header, an animated WebP's `ANMF` or a still one's bitstream past its canvas, so that the size counted is the largest a decoder would allocate.
- An animated image's frames are counted (S8d): a GIF's image descriptors, by walking its blocks within the entry, and an animated WebP's `ANMF` chunks. At most 1,000 frames, and width times height times frames at most 400 million.
- This is a small reader of its own, `src/import/axis-book-image.c`, with the fuzz target `tests/fuzz/fuzz-book-image.c`; it keeps a picture made to exhaust a browser's decoder off the person's screen. Each page's images also share a budget of 200 million pixels, and each `img` carries `loading="lazy"` and `decoding="async"`, so that a page of many large images is not decoded at once.
- The answer has the type that its first bytes show (never the manifest's), `X-Content-Type-Options: nosniff`, `Content-Disposition: inline`, the security headers of every answer, `Cache-Control: no-store` as every page has (R10; the first design kept images for a day in the browser's cache, which would keep a book's pictures on a shared device after its person signs out), and a second policy, `default-src 'none'; sandbox`.
- How the second policy is added (S2): the shell's `apply_headers()` (`src/web/axis-web.c`) sets the page policy with `htmx_response_add_header()`, which keeps one value for each name, so a second policy added that way would replace the first or be replaced by it. The image route adds it with `htmx_response_append_header()`, which htmx-glib writes after the others with `soup_message_headers_append()`: both reach the browser, which applies both.

No image is written to a disk, converted, resized or encoded again.

### Styles, fonts and embedded objects

- **Styles.** `style` elements, `link` elements, and `style` and `class` attributes are dropped, and the book's CSS entries are never read or served. The page is styled by `data/web/axis.css` and the themes: the content's width, line height and spacing; images no wider than the content; a table in a box that scrolls sideways; `pre` that wraps; long words that break. Nothing of a book styles the page, and nothing of the page's style changes for a book.
- **Fonts** are never served. `@font-face` is CSS, which is dropped, and the obfuscated fonts of `encryption.xml` stay in the file.
- **Embedded objects** (`iframe`, `frame`, `object`, `embed`, `applet`, `audio`, `video`, `canvas`, `math`, and `svg` but the cover form) are dropped with their content, and a placeholder is in their place. Forms and their fields go, and a form's labels and text stay.
- **Scripts** (`script`, `noscript`, `template`, and every event attribute) are dropped. EPUB 3's scripted content never runs.

### The table of contents

The contents page reads, in this order: the navigation document's `nav` whose `epub:type` is `toc`, with its nested `ol`, `li`, `a` and `span`; else the NCX's `navMap`, with its nested `navPoint`s, each with `navLabel/text` and `content src`; else the spine in order, each item named "Part N". Both are read by the XHTML mode of the reader, within the bounds of a chapter and of the contents. Each entry's target is resolved as a link is: an item of the spine gives `/books/<id>/read/<n>`, with `?to=` for a fragment, and anything else is shown as text with no link. A label is text only, placed as a run of text (step 7). The contents also say when the book is laid out page by page (`rendition:layout` is `pre-paginated`): "This book is laid out page by page, such as a picture book. Axis shows its text and pictures in one column, and it may read better downloaded." The fuzz target `tests/fuzz/fuzz-book-contents.c` reads both forms.

### The place kept

A row of `book_place` for each person and book (section 6c, "What is stored"): the person, the book, the book's file, the item of the spine (n) and the page (p), and when. Each chapter page that answers 200 writes it when it changed, so the place is kept with no script and no button. A `?to=` redirect and a `/last` redirect write nothing.

The place is written by a GET, and it changes nothing but the person's own place. The session cookie is `SameSite=Lax` (`src/web/axis-web-auth.c`), which a browser sends with a link followed from another site, so another site could otherwise move a person's place with a link. A chapter page therefore writes the place only when the request's `Sec-Fetch-Site` is `same-origin` or `none` (an address typed, or a bookmark), or when a browser sends no `Sec-Fetch-Site`; a page asked for `cross-site` or `same-site` is shown and writes nothing (N14). The review's note took SameSite to stop this; with `Lax`, it does not.

The book's page offers "Continue reading" at the place, or "Start reading" at the first linear item of the spine when there is none. A place in a file that is no longer the book's (`book_file_id` changed or null), or at a chapter or page that no longer exists, gives "Start reading", and the contents say that the place was in another file of the book. Only that person sees their place: no page lists another person's, administrators' included. Removing a person removes their places, and removing a book removes its places (the foreign keys cascade). It is in the migration `books_in_hand`.

### What a book that cannot be shown safely gives instead

- **PDF: Download only.** Showing it in a page would need either the browser's own PDF viewer, on a file served from Axis's origin, whose handling of a PDF's own scripts and forms differs from one browser to another, or a PDF renderer inside the daemon, which is a large parser of hostile input. Neither is in 2b. The book's page says: "This book is a PDF. Download it to read it."
- **MOBI, AZW and AZW3: Download only.** Their text is compressed in formats of their own (PalmDOC, and HUFF/CDIC), and AZW3 holds KF8's parts; reading them needs a new decoder of hostile input. The page says so in the same way. (Changed on 2026-12-17: that decoder is libmobi, run in the helpers' sandbox by stage 2c, and the reader shows the EPUB copy it leads to, section 6e. While the copy is not ready, or when it could not be made, the page says so and offers Download.)
- **An EPUB that is locked or cannot be read as a whole:** the read page says why in one sentence, and offers Download to a person who may download.
- **A chapter that cannot be read:** "Axis cannot show this chapter: <the reason>.", with Previous, Contents, Next and Download.
- **An element that is not shown:** its `alt` text, or its placeholder.
- **A book laid out page by page:** shown in one column, with the note.

**Download** (`GET /books/<id>/file`, for a person who may download: an administrator, or a user with the switch, question A5) goes through the file handler with byte ranges of the file preview (`src/web/axis-web-preview.c`). The file is streamed through the volume guard, with the type of its format (`application/epub+zip` for EPUB and KEPUB, `application/pdf`, and `application/x-mobipocket-ebook` for the MOBI family), `nosniff`, `Cache-Control: no-store`, the sandboxing policy, and the file's name:

- **The name** (S1): `Content-Disposition: attachment; filename="<ascii>"; filename*=UTF-8''<percent-encoded>`. The two names are made as for a message (section 6c): the ASCII form with every other character written as `_`, and the UTF-8 form with every byte other than a letter, a digit, `.`, `-` or `_` percent-encoded. In HTTP's form (RFC 6266, section 4.3; RFC 8187), `filename*` is one parameter: HTTP has no continuations, which are MIME's (`filename*0*=`).
- **The second policy** (S2): the preview handler writes a streaming answer's headers itself, with `axis_web_replace_security_headers()` (`answer()` in `src/web/axis-web-preview.c`), which replaces the policy and sets `no-store`. Download appends its `Content-Disposition` and its second policy after that call, on the same headers, with `soup_message_headers_append()`, for the 200, the 206 of a range, and the HEAD answer. A film's or an episode's preview gets neither, as before (`/web/preview/unchanged`).
- **The limit** (N11): Download shares the preview's limit of 8 answers at once (`AXIS_WEB_PREVIEW_MAX_STREAMS`) with the previews of films and episodes; a ninth gets 503 with `Retry-After`, as a preview does.

A book's file is never served inline.

### The security headers

Every page of the reader carries the headers of every page, with `AXIS_WEB_CSP` (`default-src 'self'; media-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'`) unchanged: no inline script or style, and nothing from another host. The reader adds no exception, hash or nonce. The answers of the image route and of Download carry a second policy as well, `default-src 'none'; sandbox`, appended as "Images" and "Download" say, which only narrows the first: a browser applies both. Why: `default-src 'self'` lets a page load a script or a stylesheet from Axis's own origin, so an answer of Axis that served a book's bytes as a script, a stylesheet or a page would be a way in. No route does: a book's bytes leave Axis only as an image whose type its first bytes proved, or as the file, an attachment of a book's type; always with `nosniff`; and an answer opened by itself as a page is sandboxed.

**Nothing kept in the browser** (S16). The header's search box uses `hx-push-url` (`src/web/axis-web-search.c`). With htmx 2.0.4's defaults (`historyCacheSize` 10), htmx saves the current page's body in the browser's local storage before it pushes a new address, whatever `Cache-Control: no-store` says, so a chapter left through the search box would stay on the device after its person signs out. Every reader page (the contents and each chapter page) therefore carries `hx-history="false"` on the reader's wrapper, outside the `hx-disable` container: htmx 2.0.4 saves no page that holds an element with it (`/web/books/read-no-history`). Reader pages and images are `no-store`.

### Load

- **Pages.** Each page is made for its request, on a thread, as the pages' deferred answers are: at most two at once in the daemon. At most 8 more wait, each up to 10 seconds; a request beyond those 8, or one that waited 10 seconds, gets 503 with `Retry-After: 5`: "Axis is busy showing other pages. Try again in a moment." (S8a).
- **Images.** At most four are read at once; at most 16 more wait, each up to 10 seconds, then get 503 with `Retry-After: 5`, and the browser shows the image's alternative text (S8b).
- **What is read again.** The container is kept in memory as step 2 says; a chapter is inflated and rebuilt again for each of its pages, and nothing is cached on a disk. The SHA-256 of the file is not taken for each page, which would read the whole file each time; the file is read as hostile every time instead.

### Threats and how each is met

| Threat | How it is met |
|---|---|
| Script in a chapter: `script`, an event attribute, a `javascript:` link, script in SVG, `iframe srcdoc`, `object data`, `embed`, `base`, `meta` refresh, a form's `action`. | The rebuild keeps none of these: elements from Axis's table, attributes from its list, addresses that it makes. The policy forbids inline script, besides. |
| A book's string placed as markup. | Text only through fragments whose text is set, which htmx-glib escapes; no raw markup call in the reader's files, refused by `make check-book-markup`. |
| An htmx attribute that sends a request with the session's token, which the page's `body` carries. | No `hx-...`, `data-...` or `sse-...` attribute is kept, and the content sits under `hx-disable`. |
| A book's id taking an id of Axis's (which htmx swaps target), or a `name` shadowing part of the page's document. | Ids rewritten as `bk-N`; `name` dropped. |
| A book that looks like Axis's interface, covers it, or asks for a password. | No `style` or `class`, no forms or fields, no outside links that can be clicked; the content in a framed `article` with Axis's own navigation outside it. |
| Loading from another host: a tracking image, a font, a stylesheet. | Images rewritten to Axis's address or not shown; CSS and fonts dropped; `default-src 'self'` besides. |
| A book's bytes served from Axis's origin as a script, a stylesheet or a page. | Only checked images and attachments of a book's type, with `nosniff` and a sandbox policy that reaches the browser beside the page's; SVG never served. |
| A path out of the book: `..`, an absolute path, an encoded `%2e%2e`. | References resolved by Axis and refused above the top; looked up in the manifest only; ZIP names checked by the reader; the image route takes numbers, never a path. |
| An XML attack: an internal DTD, entity expansion, an external entity. | The XHTML mode takes a declaration with no internal subset only, and named references from a fixed table; the reader does no I/O. |
| A ZIP bomb, a huge or deep chapter, a chapter of countless elements. | The bounds of the container and of a chapter; pages cut by text and by nodes; a page made on a thread, two at once, eight waiting. |
| An image made to exhaust the browser, or a page of many. | Its size, dimensions and frames checked from its header; a pixel budget for each page; lazy loading. |
| The browser reading Axis's markup otherwise than Axis wrote it. | No raw-text or foreign elements kept; every text and value escaped; void elements written as void; the content model enforced by the rebuild and checked by the fuzz target. |
| Another person's place, a book of another id, a book handed over, the module off. | Each route checks the module, the person's right, the book, its file and its folder; the place is keyed to the person. |
| Another site moving a person's place with a link. | The place written only for `Sec-Fetch-Site` `same-origin` or `none`. |
| A book's text or pictures kept on a shared device after sign-out. | `no-store` on pages and images; `hx-history="false"` on reader pages. |
| An outside address made to read as another. | Bidirectional controls taken out of the address shown, and the address in a `bdi` with `dir="ltr"` that isolates it. |
| Many pages asked at once. | Two renders at once, eight waiting up to 10 seconds, then 503. |
| What a person reads leaking to another host. | Nothing loads from another host; `Referrer-Policy: same-origin`. |
| A filed file replaced on disk by a hostile one. | Every page reads the file as hostile, with the same bounds and the same rebuild; the container kept in memory is keyed by the file's identity. |

### Tests

Test programs: `tests/test-book-read.c` (the container, the XHTML mode, the rebuild, the pages, the contents and the image header reader, no database), `tests/test-web-books.c` (the routes, the headers, the rights, the place), the tests of the shared code named below, and the fuzz targets named above. Each rule above has a test here, and each test here a rule above.

- `/book-read/chapter/script-and-style`: `script`, `style`, `noscript`, `template`, `on...` attributes, `style` and `class` leave nothing on the page but the book's text.
- `/book-read/chapter/attributes`: Only the attributes of the allow-list are kept, each within its range: a `colspan` of 101, a `width` of 0, `dir="sideways"`, a `lang` of 36 characters and a book's own `loading` are dropped, and every kept `img` has Axis's `loading` and `decoding`.
- `/book-read/chapter/text-runs`: `a <em>b</em> c` is written in its order; text with `<`, `&` and quotes is escaped; `br`, `wbr`, `hr` and `img` are void; `make check-book-markup` refuses a raw markup call put in the reader's files.
- `/book-read/chapter/addresses`: `javascript:`, `data:`, `vbscript:`, `file:`, `//` and `http` addresses make no link and no image; an outside link's address is shown as text, without its bidirectional controls.
- `/book-read/chapter/htmx-and-ids`: `hx-...`, `data-hx-...`, `sse-...` and `name` are gone, ids are `bk-N`, and the content is under `hx-disable`.
- `/book-read/chapter/doctype-entities`: A chapter with `<!DOCTYPE html>` or XHTML 1.1's declaration is shown, and its named references are read; one with an internal subset, or a name not in the table, is not shown and says why.
- `/book-read/chapter/xhtml-mode`: A chapter that declares another encoding, one in UTF-16, and one with a second document type declaration are not shown, and say why.
- `/indexer-xml/xhtml-mode-off`: With the mode off, the reader refuses a document type declaration and a named reference as before, and the indexers' tests pass unchanged.
- `/book-read/chapter/objects`: `iframe`, `object`, `embed`, `audio`, `video`, `canvas`, `math`, a form and its fields give placeholders or their text; the SVG cover form gives its image.
- `/book-read/chapter/content-model`: For each row of the content model, an input gives the exact HTML that Axis must write: a block in a `p`, a heading in a heading, an `a` in an `a`, a stray `li`, `dt` and `rt`, text and an element in a `tr`, a table in a table, cells without a `tr`, and a `pre` that begins with a line feed.
- `/book-read/chapter/links-inside`: A link to another chapter, to an id on another page of this chapter, and to an id in another chapter reach the right page and place; Next passes a spine item that is not XHTML.
- `/book-read/chapter/bounds-and-pages`: A chapter past 8 MiB, 100,000 elements or a nesting of 64 is not shown, and one at the bounds is; a chapter of 300 KiB of text, and one of 99,000 empty `br` elements, are cut into the same pages every time, the second at 5,000 nodes a page.
- `/book-read/image/checked`: An image is served only with JPEG, PNG, GIF or WebP first bytes, within its size and dimensions, with its proved type, `nosniff`, `no-store` and both policies; an SVG, a script named `.jpg`, an item not in the manifest, and the number of another file give 404.
- `/book-read/image/animated`: A GIF and a WebP of 1,001 frames, and one whose width times height times frames passes 400 million, give 404.
- `/book-read/image/budget`: A page with 101 images, or with images of more than 200 million pixels in all, shows the later ones as their `alt`; every `img` has `loading="lazy"` and `decoding="async"`.
- `/book-read/image/reads-bounded` and `/web/books/read-image-reads`: A chapter of 9,980 images reads the headers of 100 (counted through a hook, not timed); a book of 300 pictures does the same through the route, for each view.
- `/book-read/image/frames-inside`: A GIF whose frame is larger than its screen or offset past it, an animated PNG and a WebP with a frame past their canvas, and a still WebP whose bitstream is past its canvas are refused; frames inside are served.
- `/book-read/chapter/address-isolated`: The address shown after an outside link is in a `bdi` with `dir="ltr"`, with a control of the book's text before or inside the link left in the text.
- `/book-read/views-write-the-same-on-seeds`: The writer that is served writes what the string writer does for every page of every seed of the chapter target.
- `/book-read/container-cache`: A second image of the same file does not read its directory again; a file replaced or changed in place is read again.
- `/book-read/contents`: The navigation document, else the NCX, else the spine, within their bounds, with targets outside the spine as text, and the note for a book laid out page by page.
- `/web/books/read-numbers`: Addresses with a number with a leading zero, `0`, or 10 digits answer as addresses that do not exist; a `?to=` of 257 bytes, or not UTF-8, leads to the first page.
- `/web/books/read-previous-last`: Previous on an item's first page links to the previous item's `/last`, which answers 303 to its last page, or, when that item cannot be read, to its first address, which says why.
- `/web/books/read-place`: The place is kept for each person, never shown to another, and starts again when the book's file changed; a `?to=` and a `/last` redirect write nothing; a page asked `cross-site` writes nothing; places go with their person and with their book.
- `/web/books/read-rights`: An administrator, a user with and without the switch, a requester, the module off, a book handed over, and the image route with another book's file number.
- `/web/books/read-not-epub`: A PDF, a MOBI and an AZW3 offer Download and no Read; a locked EPUB and a chapter that cannot be shown say why and offer Download. (Since stage 2c, a MOBI and an AZW3 offer Read once their EPUB copy is ready; the test keeps the case of a copy not ready, and `/web/books/converted-read` covers the rest, section 6e.)
- `/web/books/read-csp`: Every reader page carries `AXIS_WEB_CSP` unchanged and alone; the image answers, and the file's 200, 206 and HEAD answers, carry it and the sandbox policy as two policies.
- `/web/books/read-no-history`: Every reader page has `hx-history="false"` outside the `hx-disable` container, and `no-store`.
- `/web/books/read-busy`: A third render at once waits, and past 10 seconds answers 503; a request beyond the eight waiting answers 503 at once; a fifth image waits, and past its sixteen answers 503.
- `/web/books/download`: Download is an attachment with `filename` and a single `filename*=UTF-8''`, the type of its format, `nosniff` and the sandbox policy, streamed through the volume guard; a ninth stream with eight running answers 503.
- `/web/preview/unchanged`: A film's and an episode's preview answers carry the headers they carried before, one policy and no `Content-Disposition`.

### Left out

The book's own CSS, even read and limited to its content; its fonts; MathML and SVG drawings; sound and video; laying out a fixed-layout book as pages; reading a PDF in the browser, and a MOBI-family file other than through its EPUB copy (section 6e); highlights, notes and bookmarks beyond the one place; searching inside a book; a choice of type size or typeface beyond the themes; reading offline; OPDS; Kobo and KOReader sync; reading in the request portal; and pages cut to the size of a screen.

### Decisions for the owner

Each is marked "default taken; the owner may change it". The review agreed with every default, and added what is said with B3, B4, B5 and B6.

- **B1. The book's own CSS.** Default taken: dropped entirely, as designed. A later change could read a small, safe part of it (such as alignment and italics), served as a stylesheet of Axis's own; that is a CSS parser of hostile input, and is not in 2b. Default taken; the owner may change it.
- **B2. Who may read.** Default taken: the switch of question A4. Default taken; the owner may change it.
- **B3. The size of a page.** Default taken: 64 KiB of text, and at most 5,000 nodes (S8c). A chapter of ordinary length is then one page, read by scrolling, and only long chapters are cut. Default taken; the owner may change it.
- **B4. Keeping the place.** Default taken: written when a page is opened by the person's own navigation, with no button; `?to=` and `/last` write nothing, and nor does a page reached from another site. The other way, a "Keep my place" button, would keep a place that a person only glanced at off the record, at the cost of a press on every page. Default taken; the owner may change it.
- **B5. Links outside the book.** Default taken: their text, with the address shown as text to copy, without bidirectional controls, and no link. Default taken; the owner may change it.
- **B6. Images' dimensions.** Default taken: checked from their headers, with the small reader and its fuzz target, with frames counted, a pixel budget for each page, and lazy loading. Default taken; the owner may change it.

### The review's findings, and where each is answered

| Finding | Answered in |
|---|---|
| M4 | "From the EPUB to a chapter", step 7; `make check-book-markup`. |
| S1 | "What a book that cannot be shown safely gives instead", "Download": HTTP's form, with no continuations. |
| S2 | "Images" and "Download": the second policy appended after the security headers, for 200, 206 and HEAD. |
| S8 | (a) and (b) "Load"; (c) "Pages of a chapter" and the bounds; (d) "Images", the bounds and the `img` attributes; (e) "From the EPUB to a chapter", step 2: the container kept in memory, keyed by the file's identity. |
| S9 | "Routes" and "Pages of a chapter": `/read/<n>/last`. |
| S10 | "The content model": a table instead of a list of cases, tested by its golden pages and by the fuzz target's checker; a browser's reading checked by a person, because the project has no HTML5 tree builder. |
| S15 (the reader's part) | "Tests": numbers in addresses, `?to=` writing no place, places removed, the XHTML mode's refusals, the images per page, and the shared code unchanged (the XML reader's mode, the preview handler). |
| S16 | "The security headers", "Nothing kept in the browser". |
| N11, N12, N13, N14, N15 | "Download"; "From the EPUB to a chapter", step 4; "Addresses", step 5; "The place kept"; "Routes". |

## 6e. The MOBI converter: design (stage 2c)

Decided by the owner on 2026-12-17 ("yes to build it"), after the trial below. It reverses decision 13's first answer and every place of this change that said "no converter" (section 6b, section 6c's formats, section 6d's R7, and the spec requirement that this revision rewrites). Written on 2026-12-17, before any code, for the review by someone who did not write it (task 13.2). Nobody contacted an outside service for it.

### What it does, and what it never does

A book whose file is of the MOBI family (Mobipocket, AZW, AZW3 or KF8, and PRC) and that Axis keeps in a folder of its own gets an EPUB copy, which Axis makes in the background after the file is recorded. The reader shows the copy, Send to Kindle sends it, and Download offers it beside the file.

Axis never:

- changes, converts or replaces the book's own file, which stays as it arrived: one file for each book, as before;
- converts anything else: no PDF, no EPUB, KEPUB or PDF into another format, and nothing into MOBI or AZW3;
- removes DRM, in any way. A locked file is refused at import as today (section 6, step 2), never reaches the converter, and the converter is built without libmobi's code for DRM;
- runs libmobi inside `axisd` or `axis-worker`;
- trusts what the converter writes.

### The trial

Run on 2026-12-17 on a person's own files, with nothing committed: libmobi v0.12 on 361 files of the MOBI family, and Axis's reader on 144 EPUB files of the same person as a baseline. Only counts and kinds of construct are written here.

- **The files.** 357 named `.mobi`, 3 `.azw3`, 1 `.prc`. By their headers: 354 Mobipocket version 6, 3 KF8 (the three AZW3), 2 version 4, 1 version 7 (the PRC), 1 unreadable. None was encrypted; 3 carried the records of a DRM scheme's identity without being encrypted, and converted. No hybrid file (KF7 and KF8 in one) was among them.
- **The run.** libmobi's own tool, in a sandbox (no network, the system and the input read only, a folder of its own to write, 60 seconds, 1 GiB). 360 of 361 converted. The one that failed begins with zero bytes, an unfinished download, which Axis's check refuses too. No crash and no hang. Time: median 0.12 seconds, worst 0.69. Memory: median 6 MB, worst 25 MB. libmobi was not built with sanitizers; the program of the trial that read its output was (AddressSanitizer and UndefinedBehaviorSanitizer), with no finding over 505 files.
- **What libmobi wrote.** Every output a ZIP with `mimetype` first and stored, `container.xml`, a manifest, and a spine whose items exist.
- **Axis's reader on that output as written.** The check of section 6 accepted all 360, with title, author and language read for 360 and an ISBN for 305. KF8, 3 of 3: 183 chapters rebuilt with text, 53 images, contents from the NCX. Old Mobipocket, 357: one spine item each, which the rebuild of section 6d left empty in 352, because libmobi writes `<html>` with no XHTML namespace and the rebuild keeps only XHTML elements; and refused in 5: 4 for an end tag that does not match the element it would end (`<font><div>...</font></div>`, in files of 880 KB to 1.6 MB), and 1 for an XML declaration in the middle of its body. So 3 of 360 books were readable as libmobi wrote them.
- **The constructs.** `<html>` without a namespace; `<guide>` with `<reference>` inside `<head>`; `<mbp:pagebreak/>` with a prefix that nothing declares; attributes of old HTML (`height`, `width` and `align` on `p`); `<img ...></img>` and `<br></br>`; elements that end in the wrong order; a stray XML declaration.
- **After a plain clean-up by hand** (the namespace added; `guide`, `mbp:` elements and the stray declaration removed; nothing mended): 356 of 360 books fully readable, 536 of 540 chapters rebuilt with text, none empty. The rebuilt text was 1.00 to 1.07 of the text with its tags stripped (median 1.02: nothing lost; the excess is placeholders and alternative text). Pages of the reader for each book: median 10, most 118, none cut at the bound of 200. The 4 with elements in the wrong order still failed: they need a mend.
- **Against an EPUB of the same book** (44 pairs): text 0.99 to 1.03 of the EPUB's; images equal or one more in all but one, which had fewer in its MOBI edition; contents in 34 of the 44 MOBI files against 39 of the EPUB files. An old Mobipocket book comes as one spine item that holds the whole book, with its contents as anchors in it.
- **Not determined**: whether a Kindle or Amazon's mail takes the output; files with DRM; hybrid files; files made to be malformed; and the PRC and the unreadable file are single cases.
- **The baseline, 144 EPUB files**: 142 accepted, 2 refused (section 6f). Of the 142: 5,964 spine items, every one rebuilt, 5 without text (pictures only); 982 images, none refused; contents in 134. No crash and no sanitizer finding.

### Decisions

| # | Decision | Reason |
|---|---|---|
| V1 | Only the MOBI family is converted, and only to EPUB. A file that is locked never reaches the converter, and libmobi is built without its code for DRM (its build's `--disable-encryption`). | Owner, 2026-12-17. |
| V2 | libmobi runs in `axis-book-convert`, a helper program of Axis's own, started only through `axis_probe_run()` under the helper sandbox's probe profile: the input as descriptor 3, the one output as descriptor 4. No network, no name opened for writing, limits of time, memory and size. | A large parser of hostile files that Axis had not fuzzed. One descriptor to write is narrower than a folder to write. |
| V3 | libmobi comes from a submodule, `deps/libmobi`, pinned to the commit of its release v0.12, built by Axis's own build for the image, the tests and the fuzz targets, and linked as a shared library. Not the distribution's package. | One source tested, fuzzed and shipped; built without DRM code; replaceable, as its licence asks (question C5). |
| V4 | The helper writes a raw EPUB, what libmobi makes of the file. The daemon trusts none of it: it reads it with the bounded EPUB reader and writes a new EPUB. | The daemon's readers stay strict. |
| V5 | The new EPUB is rebuilt from the allow-list of section 6d, written as XHTML of Axis's own, EPUB 3 with an NCX. The reader of section 6d is not loosened. | A copy that the reader, a Kindle and other readers take. |
| V6 | Elements that end in the wrong order are mended by a bounded rule that only moves where an element ends: text is never moved, added or dropped. Past the bound, the book cannot be converted. | 4 of 360 in the trial (question C4). |
| V7 | A book that comes as one part is split into chapters: at the contents' targets, else at page breaks, else at headings, then by size. | Chapters for the contents, the reader's bounds, and readers that handle long documents poorly (question C3). |
| V8 | The copy is derived: one file in `.axis-converted` at the top of the volume that holds the book's file, never a file of the book, made again whenever it is gone or stale. | Question C1. |
| V9 | A conversion is a job of its own, after the file is recorded. An import never fails or waits because of it. | |
| V10 | The copy serves the reader, Send to Kindle, and a second Download. A hand-over gives the file as it arrived. | Below, "What the copy is used for". |
| V11 | A crash, a hang or an output too large is never tried again for the same file and versions by Axis itself, and is one notice "Worth a look". | It is the file's doing, or a fault of the converter worth reporting (question C6). |

### The helper program

`axis-book-convert`, in `clients/book-convert/`: its `main()` is a few lines, and the conversion is a function of its own (`axis_book_convert_run()`, in `axis-book-convert-run.c`) that the fuzz target calls. It links libmobi, GLib, and the ZIP writer that the repair of section 6c needs (`src/import/axis-book-zip-write.c`, built by whichever of task 10.8 and stage 2c comes first). It is installed beside `axisd` and found by the path the build gives it, which the setting `books.converter_path` overrides, as `probe.ffprobe_path` does for ffprobe; it is never looked for in `PATH`.

1. It reads the file from descriptor 3 (`fdopen()` and libmobi's `mobi_load_file()`), and takes no argument from the book: its command is the program and fixed numbers only.
2. When libmobi says the file is encrypted (`mobi_is_encrypted()`), it writes nothing and exits with the code for "locked". It never calls a function of libmobi's for DRM, and with libmobi built without that code there is none to call. A print replica (`mobi_is_replica()`, a PDF inside a MOBI) exits with "a kind this converter does not convert". A hybrid file is read through its KF8 part, which is libmobi's default (believed; the trial had none).
3. It parses the file (`mobi_parse_rawml_opt()`, with the contents read and the links rebuilt) and writes to descriptor 4 a ZIP, deflated, in the form that libmobi's own tool writes with its option `-e`: `mimetype`, `META-INF/container.xml`, the package document and NCX that libmobi builds, its markup parts, its flow parts and its resources. At most 10,000 entries.
4. Its exit codes: 0, done; 10, locked; 11, a kind it does not convert; 12, libmobi could not read the file; 13, past one of its own bounds. Its standard output is discarded, and at most 4 KiB of its standard error is kept, written to the log at the debug level only, with control characters taken out, and never shown on a page.

**How it is run** (`axis_probe_run()`, section "helper-sandbox" of the specifications):

- the profile `AXIS_SANDBOX_PROBE`: it reads the descriptors it is given and the system's own files, opens nothing by name to write, and makes no socket; with the sandbox enforced and a required layer missing, it is not run, as any helper;
- descriptor 3: the run's copy of the book's file (below, "The run"), opened read only; descriptor 4: the run's raw file in the work area, made by the daemon (`O_CREAT | O_EXCL`), the only file it can write;
- a wall-clock limit of 60 seconds and a CPU limit of 60 seconds; an address space of 512 MiB; a file size limit (`RLIMIT_FSIZE`) of 4 times the input and 16 MiB, at most 1 GiB; the minimal environment of every helper; its own process group; the lowest priority;
- in the daemon only, never on a worker: the job's kind is not a remote kind;
- one at a time, on the queue `books.convert` with a concurrency of 1.

**When it fails.** Nothing that the helper wrote is used unless the daemon's own reading of it passes (below). Each failure is recorded on the conversion with its reason, the run's work files are removed, and the book's page says why and offers Download:

| What happens | Reason recorded | Tried again by Axis | The book's page |
|---|---|---|---|
| Exit 10 | `locked` | No | "This file is locked by DRM, and Axis does not convert it." (The import refuses a locked file, so this means that libmobi saw what the import did not.) |
| Exit 11 | `not_convertible` | No | "Axis does not convert this kind of MOBI file (such as a print replica)." |
| Exit 12, or another exit code | `unreadable` | No | "The converter could not read this file." |
| Exit 13 | `too_large` | No | "This book is past what the converter takes." |
| Dies of a signal that Axis did not send (`axis_probe_run_crashed()`) | `crashed`, with the signal's name | No | "The converter stopped on this file." The notice below. |
| Killed at its time or CPU limit, or survives the kill (`AXIS_PROBE_RUN_UNKILLABLE`, whose child a thread then waits for) | `too_slow` | No | "The converter took too long on this file." The notice below. |
| Past its file size limit (the write fails, or `SIGXFSZ`) | `too_large` | No | As exit 13. The notice below. |
| Not started: the sandbox refused the run, or the program is missing | `not_started` | Yes, on the queue's back-off, without counting against the file | "Axis could not start its converter: <the sandbox's reason>." The sandbox's own notice says what to change. |
| Exit 0, and the output is not an EPUB that the daemon reads within its bounds, or the normaliser refuses it | `not_epub` or `cannot_normalise`, with the rule | No | "The converter's output was not a book Axis could use: <the rule>." |
| Too little room in the work area | `no_room` | Yes, on the back-off | "There is not enough room on <the disk> to convert the book." |

"No" means that Axis does not try the same file with the same versions again by itself. An administrator's **Try again** makes a new conversion. A newer converter or normaliser (below, "When the converter is upgraded") tries failed conversions once more, except `locked` and `not_convertible`.

**Fuzzed and run under sanitizers.** The trial found no crash in 361 real files, but libmobi was not built with sanitizers and real files are not files made to break it. So:

- `tests/fuzz/fuzz-book-convert.c` calls `axis_book_convert_run()` on its input, linked with libmobi built from the submodule with the fuzz build's sanitizers, and asserts that the run ends within its bounds and that its output is either nothing or a ZIP that the EPUB reader reads or refuses within its bounds. Its seeds: the MOBI seeds of stage 1c, made-up files of each header version (4, 6, 7, KF8 and a hybrid) that a script writes (`tests/tools/make-mobi-seeds.py`: the PalmDB, the MOBI header, EXTH records and PalmDOC text, all made up), and hostile ones (a record past the end of the file, a count of records past the bound, an index that points at itself, a HUFF/CDIC table too large, an EXTH record longer than its file).
- `make check` builds the helper with AddressSanitizer and UndefinedBehaviorSanitizer and runs it under the sandbox over every seed (`/book-convert/seeds-under-sanitizers`).
- A finding in libmobi is fixed by a patch kept in the repository (`deps/patches/libmobi/`, applied by the build, and offered to libmobi's project), with the seed that found it.

### libmobi in the image

- **Where it comes from.** The submodule `deps/libmobi`, pinned to the commit tagged v0.12. A file of the repository, `deps/libmobi.pin`, records the tag, its commit id and the SHA-256 of the release archive of that tag; the build fails when the submodule is at another commit, and the stage's first pull request checks that the archive's files are the submodule's. The image's build stage builds it from that source, as it builds Axis from the repository, with libmobi's own build (autotools; a C99 compiler and zlib, which the image has): `--disable-encryption` (no code for DRM), `--with-zlib` (the system's zlib, not its bundled miniz), and its XML writer on (`--enable-xmlwriter`), which libmobi needs to write a package document and an NCX. The build checks that libmobi's configuration says encryption is off, and fails otherwise. libmobi can write XML with libxml2's writer, which the trial used, or with its own (`--with-libxml2=no`), which adds no library to the image. Default: its own. The first build of the stage compares the output of both on the seeds; when they differ, libxml2's writer is used (libxml2 is believed to be in the image already, as a library of ffmpeg's, and the build checks it), and the pull request says what it found.
- **Why not the distribution's package.** It would be built with the code for DRM, at a version the tests and fuzz targets did not run, and without sanitizers. Whether Debian's stable release carries libmobi was not checked (question C5).
- **The licence.** libmobi is under the LGPL-3.0-or-later (its `COPYING`); Axis is under the AGPL-3.0-or-later, and `axis-book-convert` is Axis's code that uses libmobi as a library, which the LGPL allows. What the image does, as the project reads the two licences (the owner confirms this reading before the first image with libmobi is published, task 13.13):
  - libmobi is a shared library (`libmobi.so`), and the helper is linked to it dynamically, never statically, so that a person can replace it with another build of the library (LGPL-3.0, section 4).
  - The image holds libmobi's licence (the text of the LGPL-3.0 and of the GPL-3.0 that it adds to) and a notice, in `/usr/share/doc/axis/third-party/libmobi/`: its name, its version and commit, that it is under the LGPL-3.0-or-later, that Axis's book converter uses it, and that its source is in Axis's repository at `deps/libmobi` at the same commit as the image's Axis, with any patch in `deps/patches/libmobi/`.
  - The source of each image is Axis's source at its commit, submodules included; the release notes of a release that carries libmobi say so.
  - `COPYRIGHT` names libmobi as a part with its own licence, as it names the parts under `deps/`.
- **Its version** (the helper's own version and libmobi's) is printed by `axis-book-convert --version`, read once at start, shown on Helper programs beside ffmpeg's, and recorded on each conversion.

### What is kept, and where

**The book's own file stays as it arrived.** It is opened only read only, through the volume guard, and only to copy it (below). The rule "a book has one file" becomes: a book has one file of its own (`book_file`, which `has_file` reads), the one Axis filed or found, and only that file makes a book In library, is counted by the scanner, the library, identification and Duplicates, and is handed over. A file of the MOBI family may in addition have one EPUB copy that Axis made from it. The copy is not a file of the book: it has no row of `library_file` or `book_file`, it is a row of `book_conversion` that names the `book_file` it was made from, and it can be removed at any time and made again.

**Where the copy lives: `.axis-converted/` at the top of the volume that holds the book's file**, beside `.axis-work` and `.axis-recycle`, named `<book_file id>-<conversion id>.epub` (`axis_volume_write_converted_name_valid()`). The volume write layer makes the folder when it is first needed, and writes in it only through its guard.

Why not beside the book's file, as a second file in its folder (question C1):

- A library folder holds the person's files, which other programs browse: a reading application, a backup, another library application. A second file would show there as a second book or a second format of it, and the project keeps one copy of a title.
- The scanner, identification and Duplicates would have to tell Axis's copy from a file that a person put there, by its name alone.
- The copy can be made again, so a backup of the library has no need of it.

Why not in Axis's own data folder: it is small in most deployments and is not where the books are; the book's volume has the room, the write layer, the work area and the tidy, and a copy made on the same volume is placed with a rename.

The cost: a person who browses the library on disk sees the file as it arrived and not the EPUB; the book's page offers the EPUB. A volume that Axis cannot write (a disk added read-only) gets no copy, and the page says so.

**Never taken for a book's file.** The scanner leaves `.axis-converted` out at every volume's top, as it leaves `.axis-work` and `.axis-recycle` out, so no copy is ever in the library's index, identification, Duplicates, Leftovers, the import or the import folder of stage 3 (which refuses a folder in or above it). The disk's page under Storage counts the folder apart, as "EPUB copies made by Axis". A copy that a person copies by hand into a library folder or an import folder is a new file there, and is treated as any file.

**When the book's file is removed** (by Delete with files, by a person, or found gone by a scan): its `book_conversion` rows go with its `book_file` row (ON DELETE CASCADE), and a copy whose row is gone is removed by the tidy (below). A copy is Axis's own and can be made again, so it is removed, never put into the recycle folder, which holds a person's files.

**When the book's file is replaced by hand.** Each conversion records the source's identity when it was copied (device, inode, size, and the change and modification times to the nanosecond) and its SHA-256. Each use of the copy (a page of the reader, a send, a download of the EPUB) compares the file's identity, as `fstat` gives it on a descriptor just opened, with the record:

- the same: the copy is used;
- not the same: Axis reads the file's SHA-256 again (on the books module's worker thread; the page meanwhile says "Axis is checking the book's file"). The same SHA-256 (a file copied back by a backup tool): the record takes the new identity and the copy is used. Another SHA-256: the copy is not used again; its row becomes `superseded` (reason `source_changed`) and the tidy removes it. A new copy is made only when the file is again the one Axis recorded (`book_file.sha256`), or when its record is replaced (identification in stage 3, or a person linking it again); until then the page says "the book's file changed since Axis filed it", as section 6c says for a send. An identity is never taken as proof that a file is the same: only the SHA-256 is.

**When the converter is upgraded.** Each conversion records the helper's version, libmobi's version and the normaliser's version (a number in the code, raised whenever the normaliser's output for the same input changes). A copy made by older versions is still used. When Axis starts with a newer normaliser, `books.convert-check` queues a new conversion for each copy of an older normaliser, at most `books.convert_remakes_per_hour` (20) an hour, one at a time; the old copy is used until the new one is ready, then its row becomes `superseded` and its file is removed. A newer libmobi alone remakes nothing, but tries failed conversions once more (question C7). A reading place in the old copy starts again, as a place in another file does (section 6d, "The place kept"); `book_place` gains `conversion_id` for this.

**The tidy** (`src/transcode/axis-conversion-tidy.c`, which already accounts for the work area): in `.axis-converted`, it removes, after a grace time of an hour, a file whose name is of the form above when no `book_conversion` row in `placing` or `ready` names it, and when it is still, at the removal, the file it listed. A name of any other form is never removed, and is listed as a leftover on the disk's page. In the work area, the run's files (below) are accounted for by their names and the conversion's lease, as section 6c's copies are. Nothing is ever told by its inode alone.

### The run

A conversion is a row of `book_conversion` and a job of the kind `books.convert`, whose payload is the conversion's id and nothing else, keyed `books.convert:<id>`, with 3 attempts on the queue's back-off for the reasons that may pass. Every run takes the conversion with its own lease token, as a send does (section 6c, "The statements that change a send"), and names its work files with it.

1. **Room.** In the work area of the volume that holds the book's file, above `import.free_space_floor`: 6 times the file's size and 32 MiB (the copy, the raw output at its limit, the new EPUB). With less, the run waits (`no_room`).
2. **Read the book's file once.** Opened read only through the volume guard; read once, whole, into `.axis-convert-<conversion id>-<run token>-source`, made exclusively in the work area, its SHA-256 taken from the same bytes. The SHA-256 must be `book_file.sha256`, or nothing is converted ("the book's file changed since Axis filed it"). A file with no SHA-256 recorded (one linked in stage 3) is converted, and its SHA-256 recorded, as question A11's default does for a send. The identity of the file, read on the same descriptor, is recorded.
3. **Run the helper** on the copy, into `.axis-convert-<conversion id>-<run token>-raw`.
4. **Normalise** the raw file into `.axis-convert-<conversion id>-<run token>-epub` (below), and check it.
5. **Place.** Record the new file's SHA-256, size and final name, and the state `placing`, in one transaction under the lease; then rename it into `.axis-converted/` under its final name, without replacing a name (`renameat2(RENAME_NOREPLACE)`, or the volume write layer's fallback); then record `ready`.
6. **Remove the run's own work files**, by their names, which hold its token, whatever came of the run.

| State | Written before it is entered | Ways out | A restart of the daemon in this state | The book's page |
|---|---|---|---|---|
| `queued` | The row and its job, in the transaction that records the book's file (after a savepoint, below), or by `books.convert-check`, or by a person's Try again | `running`, by the take | The job is claimed as usual | "Axis is making an EPUB copy of this book, for reading and sending. The book's own file stays as it is." |
| `running` | The take: the run's token in `lease` | `placing`; `failed`; `queued` (a reason that may pass, not the job's last attempt) | The next run takes it with its own token; the files of the run before it, which hold another token, are left to the tidy | As `queued` |
| `placing` | The new file's SHA-256, size and final name, under the lease | `ready` | At the final name, a regular file of the recorded size whose SHA-256 is the recorded one: `ready`. Else, the run's `-epub` work file with that SHA-256: renamed now, then `ready`. Else: `queued` again, for a new run. Nothing is told by its inode | As `queued` |
| `ready` | The rename made | `superseded` (the file changed, or a newer copy is ready) | Final until then | Read, Send, and Download of both files; "An EPUB copy that Axis made on <date> from the MOBI file", with the tags mended and the parts made |
| `failed` | The reason | None. Try again, or a newer converter, makes a new row | Final | The reason, from the table of "When it fails", and Download |
| `superseded` | The reason (`source_changed`, `newer`) | None | Final; its file goes to the tidy | Not shown |

At most one conversion of a `book_file` is open (`queued`, `running` or `placing`), and at most one is `ready` (two unique indexes).

**An import never fails or waits because of a conversion.** The conversion's row and its job are made in the transaction that records a `book_file` of the MOBI family in a folder that Axis keeps (an import, the import folder, and in stage 3 a link by identification or by hand), after a savepoint, by an insert that skips a conflict (`ON CONFLICT DO NOTHING` on the open conversion's index). When it fails all the same, the transaction goes back to the savepoint and commits the file's record without it, and `books.convert-check` (at start and hourly) makes the conversion. The import's own work never waits for a conversion: the conversion is a job of its own, on its own queue.

**When.** By default, when a file is recorded (`books.convert`, on; question C2). With `books.convert` off, a file is converted when a person who may read first opens Read or asks for Send, or when an administrator presses "Make an EPUB copy" on the book's page; the page says that the copy is being made. A book handed over to an ingest folder is never converted: Axis keeps no file of it.

### The normaliser

In the daemon, `src/import/axis-book-normalise.c`, GLib only, in the fuzz library. Its input, the raw file, is hostile: it may be anything a compromised helper chose to write.

1. **The container** is read by the bounded EPUB reader (section 6d, step 2), with its bounds and with section 6f's, except two that the normaliser widens for itself: one markup part may hold up to 64 MiB inflated (an old Mobipocket book is one part), and the whole raw file up to 256 MiB inflated.
2. **Each XHTML item of the spine** is read by the bounded XML reader in its **mending mode** (below), and rebuilt into Axis's tree by the rebuild of section 6d (`src/import/axis-book-chapter.c`), with the allow-list, the content model and the bounds of section 6d, except: up to 1,000,000 elements in a part (the nesting stays 64 read and 32 kept), and with the converter's rules (below).
3. **Split** the parts (below).
4. **Images.** An image of the raw manifest that a kept `img` names, or that the raw package names as its cover, is checked by the header reader of section 6d (`src/import/axis-book-image.c`) and copied byte for byte when it is a JPEG, a PNG, a GIF or a WebP within its bounds. Anything else (a BMP, an SVG) is dropped, and its `alt`, else the placeholder "A picture that Axis does not show", is in its place. Fonts, stylesheets and scripts are never copied.
5. **The contents** are read as section 6d reads them (the navigation document, else the NCX, within 2,000 entries and 6 levels), each target resolved to its new part and id. A book with no contents gets one entry for each part, named by its first `h1` to `h3` when it has one, else "Part N".
6. **Write the new EPUB** with the ZIP writer: `mimetype` first and stored; `META-INF/container.xml` of fixed text; `OEBPS/package.opf`, `OEBPS/nav.xhtml`, `OEBPS/toc.ncx`, `OEBPS/text/part0001.xhtml` and on, and `OEBPS/images/image0001.<ext>` and on, deflated, each entry's time fixed. The same input and versions give the same bytes.
7. **Check the result** (below, "The checks of the result"). Any failure: `cannot_normalise`, with the rule.

**The converter's rules,** besides those of section 6d:

- **No namespace means XHTML.** In a part of the raw file, an element with no namespace in scope is read as XHTML, since libmobi writes old HTML without one. The reader of section 6d keeps its rule.
- **Unknown prefixes.** An element whose prefix no `xmlns` declares is dropped with its content, except `mbp:pagebreak`, which becomes a split mark and nothing else. `guide` goes with `head`, which the allow-list drops whole.
- **Ids for the whole book.** An id becomes `bk-N`, N its number in the whole book, at most 100,000, since parts are cut from one document. A link becomes a relative address in the new EPUB (`part0007.xhtml#bk-212`), made by Axis from the target's part and id; any other address is handled as section 6d says (no link, its text kept, an address outside the book shown as text).
- **The XHTML that Axis writes.** `<?xml version="1.0" encoding="utf-8"?>`, `<!DOCTYPE html>`, an `html` element in the XHTML namespace with `lang` and `xml:lang`, a `head` with `<meta charset="utf-8"/>` and the book's title as text, and a `body` with the part's tree; every text and attribute value escaped; void elements written as `<br/>`. No stylesheet: formatting that the book carried only in CSS (italics by a class, centred text) is lost, as in the reader (section 6d, question B1).

**The mending mode** of the bounded XML reader (`src/indexer/axis-indexer-xml.c`), a third mode beside the indexers' and the XHTML mode. Only the normaliser uses it: the reader of section 6d, the repair of section 6c and the indexers never do, and their tests pass unchanged. It is the XHTML mode with exactly three mends:

1. An XML declaration or a processing instruction after the start of the document is skipped.
2. An end tag that matches no open element is skipped.
3. An end tag that matches an open element that is not the current one ends every element above that element, in order, and then that element.

Everything else is refused as in the XHTML mode: a DTD, an internal subset, an entity outside the table, invalid UTF-8, a document cut short, and the bounds. At most 10,000 mends in a part: past it, the book cannot be converted (`cannot_normalise`). A mend never moves, adds or drops text: it only changes where an element ends, so that text after a mended end tag belongs to an element further out. `<font><div>T</font></div>` becomes `<font><div>T</div></font>`, and `font` is then unwrapped by the allow-list. Some text may lose its emphasis; none is lost. The page says how many tags were mended. (Question C4: the other way is that such a book cannot be converted.)

**Splitting.** A part is split when the raw spine has one XHTML item (old Mobipocket), and when a part has more than 256 KiB of text or 20,000 nodes. A KF8 book's parts are kept as libmobi gives them unless they pass that size.

1. Split points are the edges between blocks at the top level of the rebuilt `body`, after a lone wrapper `div` is opened, as section 6d's pages open it.
2. The marks come from one source, the first of these that gives two parts or more: the contents' targets (a part begins at the top-level block that holds a target's id); else the page breaks (a `mbp:pagebreak` at the top level, or first in a top-level block); else the headings `h1` and `h2` at the top level.
3. Then a part with more than 256 KiB of text or 20,000 nodes is cut at block edges by size, as section 6d cuts pages, and a part with no text and no image is joined to the next.
4. At most 5,000 parts, the spine's bound of section 6d: a book that would need more cannot be converted.
5. The cut is the same for the same input every time, and the parts' text joined is the text before the cut (`/book-normalise/split-*`).

Why not one long item that the reader pages (question C3): a whole book in one item passes the reader's bounds of a chapter (8 MiB and 100,000 elements) for long books; its contents become anchors in one chapter; and readers other than Axis's handle one long document poorly (believed: older devices limit a document to about 300 KB).

**The package document** that Axis writes, EPUB 3:

- `dc:identifier`, the unique identifier: `urn:uuid:` and a UUID made from the first 16 bytes of the book's file's SHA-256 (RFC 9562, version 8), so the same file gives the same identifier; and an ISBN that the file gives, as `urn:isbn:`;
- `dc:title` and `dc:creator`: what the file said of itself, as the import stored it (`book_file`), else the title and first author of the book's filed name;
- `dc:language`: the file's own, else section 6c's order (the edition's, then the profile's first);
- `dcterms:modified`: when the book's file was recorded, to the second, in UTC;
- the cover image marked `cover-image`, when it passed its checks;
- the manifest and the spine of the parts, all linear, the navigation document and the NCX. Nothing of a provider's record is written into the copy beyond the filed name's title and author.

**The checks of the result.** Each conversion, not only the tests:

- **The text is kept.** The characters that are not white space, in order, of the raw parts' bodies (outside the elements that the allow-list drops with their content) are the same as those of the new parts (outside the placeholders and alternative text that Axis writes). The normaliser takes both from its own trees as it builds them, and refuses its output when they differ.
- **A fixed point.** The new EPUB is read by the EPUB reader with its usual bounds, and each part, rebuilt by section 6d's rebuild in its XHTML mode, gives the tree that the normaliser wrote: every part is one that the reader shows whole.
- **Clean for a Kindle.** The repair of section 6c ("The repaired copy", step 3) finds none of its four faults in it.

### What the copy is used for

| Use | What is used | Why |
|---|---|---|
| Reading in the browser (section 6d) | The copy, read as any EPUB, through the same routes; the image route's file number is the book's file's | The reader stays as it is. |
| Send to Kindle (section 6c) | The copy, through the steps of "The repaired copy", read once into the send's own copy and its SHA-256 checked against the conversion's; `book_send.conversion_id` records it. The attachment is named `<Title> - <Author>.epub`. A send when the book arrives (section 6c) waits for the copy: its job is put back while the conversion is open, for at most an hour after the file's record, and is not sent, with the reason, when the conversion failed or the hour passed | Believed: Amazon takes EPUB by mail and converts it, and takes MOBI no longer and AZW3 not. Until the copy is ready, no Send. |
| Download | Both: "Download the file" (as it arrived) and "Download as EPUB (made by Axis)" (`GET /books/<id>/file/epub`), with Download's headers, named `<Title> - <Author>.epub` | A Kindle by cable takes the original, and an AZW3 keeps what the copy drops; other readers take the EPUB (question C8). |
| A hand-over to an ingest folder | The file as it arrived, as today | The hand-over happens at import, before any copy exists, and Axis keeps nothing of a book after it; the application converts by its own settings (Calibre-Web-Automated converts to EPUB by default), and a copy of a copy would lose what the original keeps (styles, fonts, KF8's layout). |
| A library browsed on disk | The file as it arrived | The copy is in Axis's own folder (above). |

### Pages, notices and settings

- **The book's page**, for a book of the MOBI family: the copy's state in one sentence (the state table), Read and Send once it is ready, the two Download buttons, the tags mended and the parts made, and for administrators Try again after a failure, or "Make an EPUB copy" when `books.convert` is off.
- **Helper programs** (System) lists the book converter with its version, libmobi's version, and what its profile lets it do.
- **The disk's page** counts `.axis-converted` apart.
- **The notice** `books.convert`, "Worth a look", for administrators: one for each book whose conversion `crashed`, was `too_slow` or `too_large`, naming the book and linking to its page; it ends when a later conversion of the file is ready, or the file goes. Other failures are said on the book's page only (question C6).
- **Settings**: `books.convert` (on), `books.converter_path`, `books.convert_remakes_per_hour` (20).
- **The guide**: the page "Read or download a book" (`docs/31-read-or-download-a-book.md`), which today says that Axis converts nothing, says what the copy is, where it lives and what it drops, in the same pull request.

### What is stored

The migration `books_convert`:

- **`book_conversion`**: `id`; `book_file_id` (not null, `book_file`, ON DELETE CASCADE); `state` (CHECK: `queued`, `running`, `placing`, `ready`, `failed`, `superseded`); `lease` (uuid; CHECK: set in `running` and `placing`); `job_id` (`job`, ON DELETE SET NULL); `reason` (a code, CHECK `^[a-z_]{1,40}$`); `signal_name` (text, at most 16 characters); `source_sha256` (bytea, 32 bytes), `source_device`, `source_inode`, `source_size`, `source_ctime_ns`, `source_mtime_ns`; `sha256` (bytea, 32 bytes), `size_bytes`, `file_name` (CHECK of the name's form) and the volume, set from `placing` on; `converter_version`, `libmobi_version` (text, at most 40 characters each); `normaliser_version` (integer); `mends`, `parts`, `images_dropped` (integer, at least 0); `created_at`, `started_at`, `ended_at`. Unique: one open (`queued`, `running`, `placing`) and one `ready` for each `book_file_id`. Indexes: `book_file_id`, `job_id`, `(state)` for the check job.
- **`book_place.conversion_id`** (`book_conversion`, ON DELETE SET NULL).
- **`book_send.conversion_id`**, in the mail client's own migration (section 6c), when the mail client and stage 2c are both built.
- `book_event_kind` replaced with `converted` and `convert_failed`, whose text names neither a person nor a device.

### Threats and how each is met

| Threat | How it is met |
|---|---|
| A MOBI made to exploit libmobi | libmobi only in the helper, under the probe profile: no network, no socket, no name opened to write, its one output a descriptor, limits of time, memory and size, the minimal environment; fuzzed with sanitizers, and run under them over the seeds in `make check`. |
| A helper made to write a hostile EPUB: a ZIP bomb, a name with `..`, an entity, a part of countless elements | Nothing of it is trusted: the bounded EPUB reader, the normaliser's bounds, the mending mode's refusals, the allow-list. |
| Script, styles or addresses outside the book carried into the copy, and from it into a Kindle or another reader | The allow-list of section 6d; only addresses that Axis makes inside the copy; images checked; no stylesheet, font or script copied. |
| Text lost, added or moved by the mend, the rebuild or the split | The check of the text on every conversion, and the fixed point. |
| The book's own file changed | Opened read only, read once into a copy; the helper reads only that copy; its SHA-256 recorded and compared. |
| DRM removed | Locked files never reach the converter; the helper refuses an encrypted file; libmobi built without its code for DRM, which the build checks. |
| A copy taken for a book's file, or a person's file removed as a copy | A folder of Axis's own that the scanner leaves out; a name form; rows; the tidy removes only its own form without a row, never by an inode alone; a name of another form is never removed. |
| A stale copy served after the file was replaced | The identity compared at each use, and the SHA-256 read again when it differs. |
| A disk filled | The room checked first; the helper's file size limit. |
| A converter that hangs | Its time limits; one conversion at a time; the import never waits for one. |
| A secret reaching the helper | The helper gets the minimal environment and the descriptors of the book only. |
| The image breaking libmobi's licence | A shared library, its licence and notice in the image, its source in the repository at the image's commit; the owner confirms the reading. |

### Tests

Test programs: `tests/test-book-convert.c` (the helper and its run, against seeds and stand-in programs, no database), `tests/test-book-normalise.c` (the normaliser and the mending mode, no database), `tests/test-books-convert.c` (the job, the states, the folder and the uses, with a database), `tests/test-web-books.c` (the pages), and the fuzz targets `tests/fuzz/fuzz-book-convert.c` and `tests/fuzz/fuzz-book-normalise.c`. The normaliser's target asserts that every output it accepts passes the three checks of the result and contains only elements and attributes of the allow-list and addresses that Axis made.

- `/book-convert/helper/run-spec`: The helper is run with the probe profile, the copy as descriptor 3, the raw file as descriptor 4, no working directory to write, the limits above, and not on a worker; the helper-sandbox tests cover what the profile refuses.
- `/book-convert/helper/locked`: A made-up MOBI whose encryption field is set exits "locked" and writes nothing; a locked file at import never makes a conversion.
- `/book-convert/helper/no-drm-code`: The built libmobi's configuration says encryption is off, and the helper names no function of libmobi's for DRM (`make check-book-convert`).
- `/book-convert/helper/not-convertible`: A made-up print replica and a KFX container exit as a kind the converter does not convert.
- `/book-convert/helper/crashed`, `/book-convert/helper/too-slow`, `/book-convert/helper/too-large`, `/book-convert/helper/not-epub`: A stand-in program in the converter's place that kills itself with SIGSEGV, that sleeps past the limit, that writes past its file size limit, and that writes a ZIP bomb, a name with `..` and a part with an entity: each is `failed` with its reason, nothing is placed, the work files are gone, and the first three make the notice.
- `/book-convert/helper/no-sandbox`: With the sandbox set to enforce and a layer of the probe profile missing, the helper is not started, the conversion waits with the sandbox's reason, and libmobi reads nothing in the daemon.
- `/sandbox/book-convert`: Under the sandbox, the helper reads descriptor 3 and writes descriptor 4 within its limit, and opening a file of the book's folder by name, writing a file by name, making a socket and writing past its limit are refused or end the run.
- `/book-convert/not-in-daemon`: `axisd` and `axis-worker` do not link libmobi, and the helper is the only program that does (`make check-book-convert`).
- `/book-convert/seeds-under-sanitizers`: The helper built with AddressSanitizer and UndefinedBehaviorSanitizer converts or refuses every seed under the sandbox with no finding.
- `/book-normalise/no-namespace`: A raw part with `<html>` without a namespace, `guide` in `head`, `mbp:pagebreak`, the attributes of old HTML, `<img></img>` and `<br></br>` gives XHTML in the XHTML namespace with the text in order.
- `/book-normalise/mend`: `<font><div>T</font></div>`, an end tag that matches nothing and an XML declaration after the start are mended and counted, with the text in order; 10,001 mends in a part make the book `cannot_normalise`; a document cut short is refused.
- `/book-normalise/mending-mode-only-here`: With the mending mode off, the XML reader refuses each of those as before; the reader of section 6d, the repair of section 6c and the indexers' tests pass unchanged.
- `/book-normalise/text-kept`: Over every seed, the characters that are not white space are the same before and after; a normaliser made to drop one run, through a test hook, refuses its own output.
- `/book-normalise/split-contents`, `/book-normalise/split-pagebreaks`, `/book-normalise/split-headings`, `/book-normalise/split-size`: A one-part book is split at its contents' targets, else at its page breaks, else at its headings, then by size; the same every time; the parts' text joined is the text before; the contents point at the right part and id; 5,001 parts are refused.
- `/book-normalise/kf8-parts-kept`: A made-up KF8 book keeps its parts, and a part past the size is cut.
- `/book-normalise/images`: A JPEG and a GIF are copied byte for byte, a BMP and an SVG are dropped with their `alt`, and the cover is marked.
- `/book-normalise/output`: The output is read by the EPUB reader, every part is a fixed point of the rebuild, the repair of section 6c finds none of its four faults, `mimetype` is first and stored, and two conversions of one input give the same bytes.
- `/book-normalise/package`: The title, the authors, the language and the ISBN are the file's own; the identifier is the same for the same file.
- `/books/convert/after-import`: A MOBI filed by an import makes one conversion in the import's transaction; the import does not wait for it; with the conversion's insert made to fail, the file is recorded and `books.convert-check` makes it.
- `/books/convert/restart-in-each-state`: A daemon stopped in `queued`, `running` and `placing` gives, at its next start, one ready copy, and the work files of the run before are removed by the tidy.
- `/books/convert/never-a-book-file`: The scanner leaves `.axis-converted` out; Duplicates, identification, Leftovers and the import folder never list a copy; the book's `has_file` and state are as before; the disk's page counts the folder apart.
- `/books/convert/original-unchanged`: The book's file has the same SHA-256, size and times after a conversion that succeeded and after each failure.
- `/books/convert/original-removed`: The copy of a removed file is removed by the tidy after its grace time; a file of another name form in the folder is left and listed.
- `/books/convert/original-replaced`: A file with a new identity and the same SHA-256 keeps its copy; one with another SHA-256 makes the copy `superseded`, not served, and the page says why.
- `/books/convert/upgraded`: A newer normaliser remakes copies in the background within the hourly pace, the old copy is served until the new is ready, and a reading place in it starts again.
- `/books/convert/no-room`: Too little room waits on the back-off and says why.
- `/books/convert/only-mobi-family`: An EPUB, a KEPUB and a PDF are never converted; a handed-over book never is.
- `/web/books/converted-read`: A MOBI with a ready copy offers Read, and the reader shows its parts and images.
- `/web/books/converted-download-both`: Both Download buttons, with the file as it arrived and the EPUB, each with Download's headers and its own name.
- `/books/kindle/converted-sent`: A send of a MOBI sends its copy, checked against the conversion's SHA-256, named `.epub`, and records the conversion; with no ready copy, no Send. Built with the mail client, after stage 2c.
- `/books/kindle/converted-when-it-arrives`: A send when a MOBI arrives waits for its copy, is sent once the copy is ready, and is not sent, with the reason, when the copy fails or an hour passes.
- `/books/convert/notice`: A crash makes one notice that names the book and links to its page; a later ready copy ends it; a refusal as `not_epub` makes none.
- `/books/handover/original-not-converted`: A MOBI handed to an ingest folder is handed over as it arrived, and no conversion is made.
- `/web/books/convert-state`: The page says each state of the table, offers Download after each failure and Try again to administrators only; `books.convert` off shows "Make an EPUB copy".

### Review

The design is reviewed by someone who did not write it before any code (task 13.2), and the code before it is merged (task 13.12). The review of the code tries a MOBI that makes libmobi crash or hang under the sanitizers; a stand-in helper that writes a ZIP bomb, a name with `..`, a part with script, an entity and a part of 64 MiB; a book's file replaced during a run; a crash at each step of "The run"; it checks the book's file's SHA-256 before and after, that no copy reaches the library, Duplicates or Leftovers, that no function for DRM is linked, and the image's notices.

### Left out

Converting a PDF, a KEPUB or an EPUB; converting to MOBI, AZW3 or KFX; KFX at all; removing DRM; a print replica's PDF; the book's own CSS, fonts and layout in the copy; converting a book that Axis does not keep (handed over, or found only in a Calibre library, open question 6); a copy beside the book's file; and running the converter on a worker.

### Decisions for the owner

Each is marked "default taken; the owner may change it".

- **C1. Where the copy lives.** Default taken: `.axis-converted` at the top of the book's volume, never a file of the book, made again when it is gone. The other way: beside the book's file, as a second file in its folder, which the scanner, Duplicates and identification must then tell from a person's file by name. Default taken; the owner may change it.
- **C2. When a file is converted.** Default taken: in the background, as soon as the file is recorded (`books.convert` on), so that Read and Send work at once. The other way: only when a person first reads or sends it, or at a button, which keeps the disk's room for books that are used. Default taken; the owner may change it.
- **C3. A book that comes as one part.** Default taken: split at the contents' targets, else at page breaks, else at headings, then by size. The other way: one long item that the reader pages, which a long book's size can push past the reader's bounds. Default taken; the owner may change it.
- **C4. Elements that end in the wrong order.** Default taken: mended by the three rules, at most 10,000 in a part, never changing the text. The other way: such a book cannot be converted, its page says so, and Download is offered (4 of 360 in the trial). Default taken; the owner may change it.
- **C5. Where libmobi comes from.** Default taken: the submodule pinned to v0.12, built without DRM code. The other way: the distribution's package, where one exists, which is built with that code and at a version the tests did not run. Default taken; the owner may change it.
- **C6. A notice when the converter crashes, hangs or writes too much.** Default taken: one "Worth a look" notice for each such book, linking to its page. The other way: the book's page only. Default taken; the owner may change it.
- **C7. Copies made by an older normaliser.** Default taken: remade in the background, 20 an hour, the old copy served meanwhile, and a reading place in it starting again. The other way: remade only when a person presses Try again. Default taken; the owner may change it.
- **C8. Download of a converted book.** Default taken: both the file as it arrived and the EPUB. The other way: the file only, with the EPUB used only by the reader and Send. Default taken; the owner may change it.

## 6f. The EPUB check: two strictnesses relaxed (task 14)

Decided on 2026-12-17 from the trial's baseline (section 6e): Axis's check of section 6 accepted 142 of 144 real EPUB files, whose 5,964 spine items its reader rebuilt with none refused. It refused two, both common in real collections:

- one whose package document declares `encoding="iso-8859-1"` while every byte of it is ASCII; with that one word changed to `utf-8`, it passed;
- one whose `mimetype` entry is not the first entry of its ZIP. It is not strictly an EPUB, and every reader the person used opened it.

A task of its own (task 14), not a part of the converter, and reviewed by someone who did not write it.

### What makes the check safe, and stays

- The ZIP is read through its central directory within the bounds of `src/import/axis-book-file.h` (10,000 entries, a directory of 4 MiB, the sizes of each entry), with no ZIP64, no encrypted entry, and no name with `..` or starting with `/`.
- Every entry is inflated to exactly its stated size, no more, within its bound.
- The marks of DRM.
- The XML reader: no DTD (one document type declaration without an internal subset in the XHTML mode), no entity outside its fixed table, no external reference, no I/O, well-formed UTF-8 as it reads.
- A `mimetype` entry whose content is exactly `application/epub+zip`: a ZIP without one is not an EPUB.
- The format that the file's name states.
- Chapters in UTF-8 only (section 6d).

### What real collections fail, and is relaxed

1. **`mimetype` first and stored.** The EPUB container asks for it so that a program can tell an EPUB from its first bytes. Axis never tells a format that way: it reads the central directory. So the check takes the `mimetype` entry at any place in the directory, stored or deflated, when it is the only entry of that name and its content, inflated, is exactly `application/epub+zip` (at most 64 bytes inflated; a longer, different or second `mimetype` is refused). The first-bytes check of a download (stage 6) takes `PK` and the bytes 3 and 4 of a ZIP's local header for an EPUB, never `mimetype` at byte 30. Every ZIP that Axis writes, the repaired copy of section 6c and the copy of section 6e, has `mimetype` first and stored, whatever the original did. Download serves a file as it is.
2. **A declared encoding other than UTF-8.** For `META-INF/container.xml` and the package document only, the two documents that the check reads (each at most 1 MiB), a declaration of ISO-8859-1 (`iso-8859-1`, `iso_8859-1`, `latin1` or `l1`, case ignored) or windows-1252 (`windows-1252` or `cp1252`) is taken. The bytes are decoded by a fixed table into UTF-8 before the reader reads them, and the reader is told that the declaration's encoding is handled. ISO-8859-1: each byte is the character of its value. windows-1252: the same, except that the bytes 0x80 to 0x9F are the characters of its table, and 0x81, 0x8D, 0x8F, 0x90 and 0x9D, which have none, make the document refused. The result is valid UTF-8 by construction, at most twice the document's size. A document whose every byte is below 0x80 is the same in UTF-8 and is read as it is. Any other declared encoding (UTF-16, Shift_JIS and the rest) is refused, as today, with the encoding named.

### What follows elsewhere

- **The repair of section 6c** edits a document by byte spans of what the reader read. A package document that the check decoded (a byte at or above 0x80 with a declaration of section 6f) is copied as it is stored, never edited; when it needs the language edit, the book is not sent ("the book's package document is written in ISO-8859-1 or windows-1252, and Axis does not edit it"). An ASCII one is edited as any.
- **Chapters are unchanged:** a chapter that declares another encoding is still not shown, and says why (section 6d), and the repair still copies it as stored (question D1).
- **What the file says of itself** is decoded, so a title written in ISO-8859-1 is stored and matched as the same title in UTF-8.

### Tests

In `tests/test-book-file.c`, with fuzz seeds of each form in `tests/fuzz/fuzz-book-epub.c`:

- `/book-file/epub/mimetype-not-first`: An EPUB whose `mimetype` is the third entry is accepted, and its title is read.
- `/book-file/epub/mimetype-deflated`: A deflated `mimetype` with the right content is accepted.
- `/book-file/epub/mimetype-content`: A `mimetype` of `application/zip`, one with a line feed after the type, one of 65 bytes inflated, and two `mimetype` entries are refused with the reason.
- `/book-file/epub/no-mimetype`: A ZIP without `mimetype` is refused as not an EPUB.
- `/book-file/epub/package-latin1`: A package document declared ISO-8859-1 that is all ASCII is accepted with its bytes as they are; one with the byte 0xE9 in its title gives the title with U+00E9 (a small e with an acute accent) in UTF-8.
- `/book-file/epub/package-windows-1252`: The byte 0x93 is read as a left double quotation mark; the byte 0x81 refuses the document.
- `/book-file/epub/package-other-encoding`: A package document declared Shift_JIS, and one in UTF-16, are refused, naming the encoding.
- `/book-file/epub/strict-unchanged`: Every hostile seed of stage 1c is refused as before (an entity, a ZIP bomb, a `..` entry, an encrypted entry, ZIP64).
- `/book-read/chapter/xhtml-mode`: Unchanged; a chapter declared ISO-8859-1 is still not shown.
- `/book-file/kindle-fix/latin1-package`: A decoded package document is copied as stored, and a missing language then stops the send with the reason.
- `/book-file/download-first-bytes`: A direct download of an EPUB whose `mimetype` is not first passes the first-bytes check (with stage 6).

### Decisions for the owner

- **D1. Other encodings in chapters.** Default taken: chapters stay UTF-8 only; ISO-8859-1 and windows-1252 are decoded in `container.xml` and the package document only, where the trial met them. The other way: decode chapters the same way, which makes the repair of section 6c copy every such chapter as stored. The trial's 5,964 chapters had none. Default taken; the owner may change it.
- **D2. A deflated `mimetype`.** Default taken: taken, stored or deflated, when its content is exact. The other way: only a stored one. Default taken; the owner may change it.

## 7. Books already on disk (stage 3)

Identification learns books. In a Books folder that Axis keeps, each book file is read from inside as the import reads it, and matched to a work by its ISBN first (an edition the provider knows), then by its title and authors, then by its folder's names (`Author/Title`). A loose file, one that is not under `Author/Title` (a file at the folder's top, or in a folder of any other name), is identified the same way, without the folder's names. A match by ISBN, or by title and authors that only one work fits, is sure and linked; the rest wait for a person on the Identify page, with what the file says. Nothing on disk is changed, and a loose file is not moved.

**What the library application holds: a Calibre library, read from its folders.** When books are handed over, they live in Calibre's library, which Calibre-Web-Automated keeps, and Axis must not hand over a book that is already there (its default for a duplicate is a new record). Question 5 first chose Calibre-Web's OPDS catalogue; the owner revisited it on 2026-12-15 and chose the library's folders. Calibre keeps a library as folders, `Author/Title (id)/`, each with the book's files, `cover.jpg` and `metadata.opf`, beside its database, `metadata.db`. Axis reads it so:

- **Read only.** The library is a Books library folder of a third kind, "A Calibre library that Axis only reads", on a disk that may be added read-only (a read-only disk without a marker is recognised as `openspec/project.md` says under "Volumes and the scanner"). Axis writes, moves, renames and deletes nothing in it, and the guide says to mount it read-only. An ingest folder names the Calibre library that its application fills, so that a hand-over can be confirmed and a book already there is not handed over (section 6, step 6).
- **Never its database.** Axis never opens `metadata.db`, to read or to write: it is SQLite written by another process, and a library that Axis does not link.
- **From the package document.** For each book folder, Axis reads `metadata.opf`, an OPF package document read as the EPUB's is (libxml2 without network access or entity expansion, at most 1 MiB), for its identifiers (an ISBN first, then the others it gives), its title and its authors. A book folder without one is read from its book file. The book is matched to a work as identification matches a file: an ISBN of an edition of the work settles it, then a title and authors that only one work fits.
- **Bounded.** At most two levels below the library's top, at most 100,000 book folders, read at most once a day and when a person asks, by a job paced so that a large library on a slow disk does not hold the disk.
- **What it gives.** A managed book found there is In library with the evidence ("in the Calibre library, by ISBN"), and is not searched for or handed over. A hand-over taken for it is confirmed as imported.
- Believed, not confirmed: that Calibre-Web-Automated's way of adding a book writes its `metadata.opf` at once. A book folder without one is still read, from its book file.

The other two ways that question 5 weighed: Calibre-Web's OPDS catalogue, behind its login (an account in Calibre-Web-Automated, and an answer believed to carry ISBNs), first chosen and now not; and Calibre's database, never.

**Duplicates.** Files of books join the Duplicates page. Two files are listed as one work's when they give an ISBN of the same work, or, when either gives none, when their titles (folded as the title key is folded, without a subtitle) and their first authors are the same. Each file is listed with its format, size, folder and what it says of itself, and no probe is needed. Nothing is removed, moved or replaced without a person's word on that page, and a file in a Calibre library is listed and never offered for removal.

### The import folder

Decided by the owner on 2026-12-17: "an 'import' directory that we can dump folders/files into that will just process them and bring them into axis", and its scope, "do books first then the rest afterwards". So this stage builds an import folder for books, and Movies and TV get one afterwards, in a change of their own (below, "Movies and TV, afterwards"). Written on 2026-12-17, before any code; the stage's review reads it (task 5.9).

**What it is.** A fourth kind of Books library folder, beside "A folder Axis keeps itself", "An ingest folder that a library application watches" and "A Calibre library that Axis only reads": **"An import folder: Axis takes the books put here and files them"**, the value `import` of `library_root.mode`. A kind of library folder, not a thing of its own under Storage, because the three kinds before it are, and because a library folder already brings what it needs: a disk that Axis knows, the volume guard, the write layer, the work area, the scanner's rules for what it reads and the form on the folder's page. Its settings, on that form:

- **Where its books are filed** (required): a Books folder of the first kind, "A folder Axis keeps itself". An import folder is never filed into an ingest folder or a Calibre library: a person who wants that files the book into a folder Axis keeps and lets the hand-over do the rest by its own rules.
- **The format profile** of the books it adds (by default the built-in "Ebook, any format").
- **Add books that Books does not have yet** (on). Off: a file of an unknown book waits for a person like one that cannot be matched.

What the form says under the kind: "Put book files here, or folders of them. Axis takes each file once it stops changing, checks it, finds its book, and moves it into <the folder>. A file that it cannot match, a second file of a book, and a locked or broken file stay here, and Axis lists them on the Import folder page. Axis never deletes anything here, and never removes a folder." When the destination is on another disk: "The folder's disk is not the destination's, so Axis copies each file, checks the copy, and then removes the file here."

The kind is refused at a volume's top, at or under `.axis-work`, `.axis-recycle` or `.axis-converted`, for a folder above or below another library folder, and for a folder whose files Axis keeps in its library, as stage 2 refuses an ingest folder (`axis_storage_set_root_mode()`). The scanner never reads an import folder as a library: its files are not in the library's index, Leftovers or Duplicates, and are not books until they are moved.

**Where the code lives.** The watch, the state table and the move are the shared import layer's (`src/import/axis-import-folder.c`), which knows nothing of books, as the hand-over's steps are (`import_handover`); a module gives hooks: which names and sizes it takes, the checks of a file, the identification, the name it is filed under, and the record. Books gives them in this stage; the change for Movies and TV gives its own.

**When a file has stopped changing.** A person copying a folder in over a network may take an hour, and a time stamp alone says little: a copy keeps the source's modification time, and a clock may be wrong. So a file is taken only when all of these hold:

1. **Seen still twice.** The watch (`books.import-folder`, every minute, and sooner on an inotify event, which is only ever a hint: a lost event, a folder on a network or an overflow of the queue changes nothing) lists the folder and records each regular file's device, inode, size, modification time and change time, to the nanosecond. A file is settled once two looks at least `books.import_settle` (2 minutes) apart, and the last one at least that long after its change time by the system's clock, see the same five values. Any change starts the wait again.
2. **Not being written, where the kernel can say.** When Axis's user owns the file on a local file system, Axis asks for a read lease (`fcntl(F_SETLEASE, F_RDLCK)`), which the kernel refuses while any process has the file open for writing; a refusal for that reason starts the wait again. Where a lease cannot be asked for (another owner, a network file system), the two looks alone decide, and the folder's page says so.
3. **Not a name that a program writes to first.** A name that begins with a dot or ends in `~`, `.part`, `.partial`, `.crdownload`, `.download`, `.tmp` or `.temp` is passed by and not listed.
4. **The same after it is read.** The file is read through one descriptor, and its five values are taken again on that descriptor after the read: any difference starts the wait again, and nothing is recorded of the read.
5. **Whole.** A file that the checks below refuse as cut short (a ZIP whose directory is missing, a MOBI whose records pass its end, a PDF without its end) is looked at again after `books.import_settle`: when its five values changed meanwhile, it was still being written, and it settles again; when they did not, it is refused as broken.

**The checks.** Each settled file gets the checks that a downloaded book gets (section 6, step 2), on the bytes that Axis read: a size between 10 KiB and the profile's limit; a format by its extension and by its contents, which must agree; the format among the profile's; the marks of DRM; the bounds of the readers; and, for an EPUB, section 6f's check. A file that fails is **refused**, with its reason, and left where it is. A locked file is refused as locked, never converted, and its row says so.

**Identification, from inside the file.** What the file says of itself (stored by `axis_book_file_stored()`) is matched as stage 3 matches a loose file:

1. **An ISBN** that the file gives, looked up at the provider: an edition of one work settles it.
2. **The title and the authors** that the file gives, searched at the provider (Hardcover when it is signed in, else Open Library, decision 2): a work that only one candidate fits, by the rules of "Hold and ask" (a clean candidate only, never a guess).
3. **The folder's names**, when the file is in a folder of the import folder named like `Author/Title` or `Author - Title`, are used as stage 3 uses them, after the file's own words.
4. When the work is a book of Books, the file is that book's. When it is not, and "Add books that Books does not have yet" is on, Axis adds it, as Add a book does, into the destination with the folder's profile, monitored, and the book's history says that the import folder added it. When it is off, the file waits.

A provider that cannot be reached, or the day's budget spent, is not a failure: the file stays in `identifying` and is tried again on the provider's back-off, never matched by a guess. A file with no ISBN, no title and no folder's names waits at once.

**The move.** Putting a file into an import folder is the person's permission for Axis to move it out: that is what the folder is for, and the form says so. Axis moves a file only when it is checked, identified, and the book has no file of its own:

1. **Claim it.** Record the state `placing` with the run's token, the file's SHA-256 and its five values; then rename the file, on its own disk, into the work area: `.axis-work/.axis-import-<item id>-<run token>`, without replacing a name (`renameat2(RENAME_NOREPLACE)`). The person's folder no longer shows it, and no other program takes it half-moved.
2. **Check that it is the same file.** Open the claimed name, compare its device, inode and size with the record, and read its SHA-256 again from the same descriptor. Any difference: rename it back under its first name (without replacing one; if the name was taken meanwhile, it stays in the work area and the row says where), and the file waits with the reason "the file changed while Axis moved it".
3. **Place it** under the destination as `<Author>/<Title>/<Title> - <Author>.<ext>`, as an import places a book, by the film's placing (`place_film()`) and its refusal of a name that is taken (`name_taken`). On the same disk, a rename. On another disk, a copy into the destination's work area (`.axis-partial-<import id>`), flushed, its SHA-256 compared with the record, renamed into place, and only then the claimed file removed by its work name, which holds the run's token, after a last comparison of its device, inode, size and SHA-256 with the record.
4. **Record it** in one transaction: the `book_file` with `came = 'import_folder'`, the import's record (`import_file`), the item's state `done`, and, for the MOBI family, the conversion of section 6e (which never holds this up).

**What is never moved or deleted:**

- a file that cannot be matched, or that waits for a person: it stays where the person put it;
- a second file of a book that already has one (below);
- a refused file: locked, broken, of a format the profile does not take, too large or too small;
- a file that changed while Axis read it;
- folders: an import folder's folders are never removed, even when Axis has moved every file out of them, and an empty folder is left as it is (question E6);
- anything outside the import folder, and anything that is not a regular file (a link, a device, a socket): a symbolic link is passed by and listed as passed by, never followed.

**Duplicates.** A file whose book already has a file of its own is never filed, and never replaces that file, whatever its format or size (no upgrades, ever). It stays where it is, its row says "This book already has a file" with a link to the book, and it is listed on Duplicates beside the book's file. A person may then remove it by hand, or dismiss it on the Import folder page. Two files in the folder of one book are taken in order of their names, the first filed and the second a duplicate.

**What waits for a person: the Import folder page** (`/books/import-folder`, for administrators, under Books). One row for each file that needs a person, with its name and its folder within the import folder, its size and format, what it says of itself, and the reason:

| Reason | What the person can do |
|---|---|
| No book found (no ISBN, no clean match, or "add books" off) | **Choose the book**: search by title, author or ISBN as Add a book does, and pick a book of Books or a work to add; the file, already checked, is then moved as above. **Dismiss**: Axis forgets it and leaves it where it is, and does not look at that file again while its five values stay the same. |
| More than one book fits | The candidates, each with why, to choose from; or Choose the book; or Dismiss. |
| This book already has a file | A link to the book, and Duplicates; Dismiss. |
| Refused: locked by DRM, broken, not a format the profile takes, too large or too small | Dismiss. The reason says what the file is, and that Axis does not remove DRM. |
| The file changed while Axis moved it, or a claimed file could not be named back | Where it is now; Try again; Dismiss. |
| An archive | "Unpack it here, and Axis takes the books in it." Dismiss. |

The page also lists, for an hour after each, the files that Axis moved, with a link to each book, and its header says how many files are being watched and settling. A row leaves the page when its file is moved or gone, or when it is dismissed.

**Formats, archives and the rest.**

- **Formats**: the profile's. A file of the MOBI family is filed as it is and then converted (section 6e); an EPUB, a KEPUB and a PDF are filed as they are.
- **Archives**: none. A `.zip`, `.rar`, `.7z` or `.tar` file is listed as an archive and left, with "Unpack it here" (question E1). An EPUB is a ZIP, and is told apart by its extension and its `mimetype`, never unpacked.
- **Cover images, `metadata.opf` and other files** beside a book (`.jpg`, `.png`, `.opf`, `.nfo`, `.txt`, `.html` and any name of no book format) are left as they are, not listed one by one, and counted on the page as "other files left here". Axis takes the cover from the provider, and what the book says of itself from the book.
- **Nested folders**: read to four levels below the import folder's top; deeper ones are listed once as "too deep".
- **Bounds**: 10,000 entries a look (the rest on the next), 1,000 rows waiting for a person (past it, new files are listed as waiting without being read, and the page says so), one file checked at a time, and a file read once whole into memory only within the profile's size limit, else from its descriptor in parts as the import reads.

**Notices.** One notice, `books.import_folder`, "Waiting for you", for each file that needs a person (any reason of the table but the archive, which the page alone says), naming the file and linking to its row on the Import folder page (`/books/import-folder#item-<id>`). It ends when the row leaves the page. A file that waits on the provider makes no notice until it has waited a day.

**The state table.** One row of `book_import_item` (stage 3's migration) for each file seen, keyed by the folder and the file's path within it, with its five values and, once read, its SHA-256. The lesson of stage 2: nothing is told by its inode alone, since a file system gives a freed inode to the next file made, so every decision on a file at a name compares its device, inode and size and, before anything is moved or removed, its SHA-256 read through an open descriptor.

| State | Written before it is entered | Ways out | A restart of the daemon in this state |
|---|---|---|---|
| `settling` | The file's five values, at a look | `checking` (settled); gone | Nothing on disk changed: the wait starts again at the next look. |
| `checking` | Settled | `identifying`; `refused`; `settling` (it changed) | Nothing on disk changed: checked again. |
| `identifying` | The checks passed, with the SHA-256 | `placing`; `waiting`; `duplicate`; `settling` (it changed) | Nothing on disk changed: identified again; a book that this item added is found by the item's id on the book's history, never added twice. |
| `waiting` | The reason | `placing` (a person chose the book); `dismissed`; `settling` (it changed) | Final until a person acts. |
| `duplicate` | The book with a file | `dismissed`; `placing` (the book's file is gone, and a person asks) | Final until a person acts. |
| `refused` | The reason | `dismissed`; `settling` (it changed) | Final until a person acts. |
| `placing` | The run's token, the SHA-256, the five values, the destination's name | `done`; `waiting` (it changed, or a name is taken) | Decided by names and the SHA-256: a file at the destination's name whose SHA-256 is the record's, with no `book_file`: recorded, and on another disk the claimed name, still the record's by its values and SHA-256, removed. Else the claimed name in the work area whose values and SHA-256 are the record's: placing resumed. Else the file at its first name with the record's values and SHA-256 (the claim was not made): placing resumed. Else nothing found: `waiting`, "Axis cannot find the file it was moving", with the names it looked at. A claimed name with another SHA-256 is never removed or moved: it is listed with the work area's leftovers, and the row says where. |
| `done` | The `book_file` and the import's record | None | Final. |
| `dismissed` | A person's word | `settling`, when the file's five values change | Final while the file stays as it was. |
| `gone` | The file not at its name at a look that could read the folder | None | Final. A folder that cannot be read concludes nothing. |

A file that is the record's by its values is the same item; a new file at a name whose item is final, with other values, is a new item. A row that is `done`, `gone` or `dismissed` is removed after `import.recycle_retention`.

**Restart in each state** is in the table. The claim's name holds the item's id and the run's token, so a run never takes another's claimed file, and the work area's tidy leaves a claimed name whose item is `placing` and lists, never removes, any other: it is a person's file.

**Tests** are tasks 5.20 to 5.42. **The review** of the stage tries a file written slowly over two minutes, a file replaced during each step, a crash at each step of the move, a second file of a book, a file named like Axis's work names, a symbolic link to a file outside, a folder of 100,000 files, an archive, and a locked file, and checks that no file but a moved one leaves the folder and that no folder is removed.

#### Decisions for the owner

The scope, books first and Movies and TV afterwards, is the owner's decision of 2026-12-17, not a question. Each of these is marked "default taken; the owner may change it".

- **E1. Archives.** Default taken: none; an archive is listed and left, with "Unpack it here". The other way: ZIP only, unpacked into the work area within bounds (entries, sizes, names, depth), its books taken as files of the folder and the archive left. Default taken; the owner may change it.
- **E2. How long a file must stay unchanged.** Default taken: two looks at least 2 minutes apart, and 2 minutes after its change time, with a read lease where the kernel gives one. The other way: longer (10 minutes) for folders on a network. Default taken; the owner may change it.
- **E3. The profile of the books it adds.** Default taken: "Ebook, any format", so that what a person puts in is taken in its format. The other way: the folder's destination's own default profile. Default taken; the owner may change it.
- **E4. Books that Books does not have.** Default taken: added, monitored, into the destination. The other way: such a file waits for a person, who adds the book. Default taken; the owner may change it.
- **E5. A destination on another disk.** Default taken: allowed, as a verified copy and then the removal of the file in the import folder, which the form says. The other way: the destination must be on the import folder's disk, so a move is only ever a rename. Default taken; the owner may change it.
- **E6. Folders emptied by the moves.** Default taken: left as they are; Axis never removes a folder. The other way: an empty folder that Axis emptied, holding nothing else, is removed after a day. Default taken; the owner may change it.

#### Movies and TV, afterwards

The owner decided on 2026-12-17 that books come first and the rest afterwards. An import folder for Movies and TV is a change of its own, on the same shared layer (its state table, its settledness and its move), with its own design pass. Its open questions, for that change and not this one:

- **What says what a file is.** A film's file says almost nothing of itself: its name and its folder's name are the evidence, read by the release-name parser, with the probe; no ISBN.
- **What a release is.** A folder of one film with extras, samples, subtitles and a `.nfo`; a season pack; a disc's folder (`VIDEO_TS`, `BDMV`); which files go together, and which are left.
- **Settling large files.** A file of 60 GB copied over a network for an hour; whether two looks two minutes apart are enough.
- **Files that another program still uses**, such as a torrent client that seeds them: the folder must not take a file that a client seeds, and the project keeps nothing for seeding.
- **Its overlap with Import by hand**, which already moves a download's files into the library at a person's word.
- **No upgrades, and one copy of a title**: a second file of a film is a duplicate, never a replacement, as here.
- **TV's structure**: a series, its seasons and episodes, and an episode found without its series.
- **Which library folder** a file goes to, when there are several of a kind.
- **The conversions** of the media layer, which a film may then get.

## 8. Pages

Named plainly, under Media, Books:

| Page | Address | What it shows |
|---|---|---|
| All | `/books` | Every managed book, with its cover, author, series and position, and state; filters for state, author and series; three views as the other lists. |
| Wanted | `/books/wanted` | Wanted books and books that need attention, each with why. |
| Series | `/books/series` | Followed series, each with its books in order and their states (stage 4). |
| Authors | `/books/authors` | Followed authors, with their mode and their books (stage 5). |
| History | `/books/history` | What Axis did for books: added, searched, grabbed, imported, handed over, blocked. |
| A book | `/books/<id>` | The cover, the authors, each series with the position, the state and why, the file or the hand-over, the editions that matched, the last search's releases with their verdicts, Search now, Search by hand (with IRC's releases joining as they arrive, from stage 6b), and the settings card (profile, folder, monitored). |
| Add a book | `/books/add` | Search by title, author or ISBN, and the results; also reached from the search box in the header, whose results get a Books tab. |
| Format profiles | `/books/profiles` | The format profiles, for administrators. |
| Sending books | `/books/sending` | Stage 2b: the way of sending books to devices and its settings, Check the server, the device addresses that wait for approval and those decided, and the last 24 hours' sends. For administrators (section 6c). |
| Book sources | `/books/sources` | Stage 6: the installed direct sources, with their terms, hosts, limits, use, quota and switch, and where to get a key; from stage 6b, the IRC source with its network, channel, nickname and the state of its connection. For administrators. |
| Import folder | `/books/import-folder` | Stage 3: for each import folder, the files that wait for a person with the reason and what can be done, the files moved in the last hour, and how many are settling. For administrators, in Books' row while an import folder exists (section 7, "The import folder"). |

Library folders of the kind Books get the hand-over choice on their page, under Library, with what each kind means (section 6, step 0). Stage 3 adds the third kind, a Calibre library that Axis only reads, the field of an ingest folder that names its Calibre library, and the fourth kind, an import folder, with its destination, its profile and whether it adds books.

Stage 2c adds, on a book's page, the state of its EPUB copy, the second Download (`/books/<id>/file/epub`), and for administrators Try again and "Make an EPUB copy"; and the book converter on Helper programs (section 6e).

Stage 2b adds a book's chapter pages (`/books/<id>/read`, with the page in the address) and its images (section 6d), its file (`/books/<id>/file`), Sending books, each person's device addresses on their account page, and "Send to <device> when it arrives" on a book's page and on a follow's (section 6c).

## 9. Notices

Each names its one book, folder or source and links to the page where it is acted on:

- A book that needs attention (nothing acceptable after its searches, an import blocked, a file locked by DRM): the book's page.
- A hand-over not taken within `books.handover_wait` (one hour): the book's page, which offers to take the file back.
- Hardcover not signed in while books need it, its sign-in refused, its answers not readable, or the day's budget spent: the Book details page.
- A direct source that answers with a browser challenge, refuses its key (Anna's Archive's 403), reached its daily limit or its quota, or whose host does not answer as the source does: the source's row on Book sources.
- The IRC source's connection down for an hour: its row on Book sources.
- A followed series or author whose refresh failed three times in a row: its page.
- Stage 2c: a conversion that crashed, took too long or wrote too much, "Worth a look", for administrators: the book's page (section 6e, question C6).
- Stage 3: a file in an import folder that needs a person, "Waiting for you": its row on the Import folder page (section 7).
- Stage 2b: the mail server, when it or its settings fail sends (its certificate, TLS, a sign-in refused, the sender refused): Sending books (section 6c, question A10, default taken). No notice is made about a person's send, which its person follows on the book's page, until notices for each person exist.

A book added by a follow is history, not a notice. It is an event that notices outside Axis can carry.

## 10. Requests (stage 7)

A request gains the kind `book`: a work, never a series or an author. The person finds it in the portal's Books tab by title or author, and asks; the quota counts books apart from films and seasons (`requests.books_per_window`); the defaults for placement gain a Books library folder and a format profile for requested books; an approval adds the work through the module's own add, as an approval of a film calls `axis_movies_add()`. `axis_requests_new()` takes the module's handle beside the two it takes today, and the portal API's operations that name a kind take `book`. The request's derived states are the book's: Available (in library or handed over), Downloading, Approved, Requested, Declined.

## 11. Migrations

One migration for each stage that needs one, each only adding tables, columns and wider check constraints:

| Stage | Migration | Adds |
|---|---|---|
| 1a | `books_catalogue` | The kind `book` in the checks of `meta_title`, `meta_external_id` and `meta_search`; `meta_book_author`, `meta_book_credit`, `meta_book_edition`; `book`, `book_profile` with the two built-in profiles, `book_event`. |
| 1a | `books_hardcover` | `meta_title.poster_provider`; `meta_book_series`, `meta_book_series_key`, `meta_book_series_member` (moved from stage 4); `meta_signin`. |
| 1a | `books_search_pages` | Added after the owner first used stage 1a: `meta_search.total` and `meta_search.more`, and the lookups `search2` to `search100` in its check. |
| 1b | `books_search` | `book_search`, `book_candidate`, `book_grab`, `book_blocklist`, of the shape of the movies' (`0023_movies.sql`); `book_categories` on each indexer source, defaulting to 7000 and 7020. |
| 1c | `books_import` | `book_file`; `book` and `book_file` in the checks of `import_file.kind` and `import_file.role`; the file kind `book` in the library's check (`0006_library.sql`); the plugin triggers on `book_grab` and `book_file`. |
| 2 | `books_handover` | `book_handover`; `book_root` (a Books folder's mode, keyed by the folder). As built: `library_root.mode`, `import_handover` and `book_handover` ("Stage 2 as built"). |
| 2b | `books_in_hand` | As built ("Stage 2b as built"): `app_user.books_in_hand` and `book_place` only, the mail client's tables in a migration of their own. As the designs decide (sections 6c and 6d): `book_device` (each person's device addresses and their approval), `book_send`, `book_send_wish` (for a book; stages 4 and 5 add a follow), `book_place`, `book_mail_status` (the notice of the mail server), `app_user.books_in_hand` (question A4), and the four new kinds of `book_event`, with the keys, unique constraints and delete rules of section 6c, "What is stored". The deferred Gmail sign-in (task 10.12) has a migration of its own, `book_mail_signin`, when it is built. |
| 2c | `books_convert` | `book_conversion`, `book_place.conversion_id`, and the kinds `converted` and `convert_failed` of `book_event` (section 6e, "What is stored"). `book_send.conversion_id` is the mail client's migration's. |
| 3 | `books_identify` | The kind `book` where identification's tables check a kind; the third kind of Books folder (a Calibre library that Axis only reads) in `book_root` (since stage 2, a third value of `library_root.mode`), and the Calibre library that an ingest folder names. The import folder: the value `import` of `library_root.mode`, its settings (the destination, the profile, whether it adds books), `book_import_item` (section 7, "The state table"), and `import_folder` in the check of `book_file.came`. |
| 4 | `books_series` | `book_follow` (the series tables came in 1a). |
| 5 | None expected | The author mode is a column `book_follow` has from stage 4. |
| 6 | `books_sources` | `book_source` (with its host, its quota last read and when), `book_source_use`; the protocol `direct` in the checks of `download.protocol`, `import.protocol`, `book_grab` and `book_candidate`. |
| 6b | `books_irc` | Expected: the IRC source's requests (a search or a file, the bot asked, the name, the size expected, when asked, when offered, the bytes received, the tries). Its design pass decides. |
| 7 | `books_requests` | The kind `book` and `book_id` on `request`; the switch and the limit for books on `app_user`. |

Each is made with `make new-migration`, and each new foreign key gets its index.

## Stages

Each stage stands alone, ends in something the owner can use on their own system, and adds its guide page and its known limits. The rows are in the order of the work that the owner accepted on 2026-12-15, with stage 2c and the task on the EPUB check placed on 2026-12-17: 1b, 1c, 2, 2b, 2c (the MOBI converter), the EPUB check (task 14), 3, 4, 5, 6 (Library Genesis and the download for members first), 6b (IRC, with its own design pass), 7. Stage 1a is built. The "Review" column says which stages someone who did not write them reviews before they are merged: 1a, 1c, 2, 2b (design and code), 2c (design and code), the EPUB check, 3, 6, 6b (design and code) and 7.

| Stage | What the owner can do at its end | Pull requests | Review |
|---|---|---|---|
| 1 | Add a book by search, have it found on Usenet or a torrent indexer, downloaded, checked and filed as Author/Title. | Three. 1a: the module, the kind `book`, the two providers and the Hardcover sign-in, the Add form, the book's page, the list and Wanted (nothing searched yet: a list of wanted books). 1b: the name reader, the book search at the indexers, the format profiles, the search, the grab and the follow-up. 1c: the file readers, the import, the notices, the events for plugins, the guide page. | 1a keeps a provider's token and 1c writes into a library: each is reviewed by someone who did not write it. |
| 2 | Have the book handed to Calibre-Web-Automated instead, with the folder's form saying which kind of folder it is. | One. | Writes into an ingest folder: reviewed. |
| 2b | Download a book, send it to a Kindle by SMTP (a Gmail account through an app password) as a repaired copy, have it sent when it arrives, and read it in the browser. | Three: the design passes first (the mail client with the repair, the reader), then one for Download and Send to Kindle, and one for the reader. | Axis's first mail client and first reader: each design reviewed before code, and each pull request reviewed, by someone who did not write it. |
| 2c | Read a MOBI or an AZW3 in the browser, send it to a Kindle, and download it as an EPUB, through a copy that Axis makes; the book's own file unchanged. | Two: the design's review first, then the converter (the helper, libmobi in the image, the normaliser and the copy). | A library of another project that parses hostile files, and a new file written beside a person's books: the design reviewed before code, and the pull request reviewed, by someone who did not write it. |
| The EPUB check | File an EPUB whose `mimetype` is not first, or whose package document is in ISO-8859-1 or windows-1252. | One (task 14). | Widens what a check of hostile files accepts: reviewed. |
| 3 | See the books already in a Books folder, loose or filed, or in a Calibre library, and not download them again; see two files of one work on Duplicates; put books into an import folder and have them filed. | Two or three: identification and the Calibre library, then the import folder. | Reads another application's library and parses its files, removes a duplicate at a person's word, and moves the files that a person put into the import folder: reviewed. |
| 4 | Follow a series. | One. | |
| 5 | Follow an author. | One. | |
| 6 | Search and fetch from Library Genesis and through Anna's Archive's download for members, then from Project Gutenberg and Standard Ebooks. | Three: the definition format, its engine and the built-in client with made-up sources; then the Book sources page with Library Genesis and the download for members, after the one request with the owner's key; then Project Gutenberg and Standard Ebooks. | Fetches from the internet, holds a member's key and writes files: reviewed. |
| 6b | Search IRC and receive books from its bots. | Two: the design pass first, then the IRC source. | A new protocol, a standing connection and files from strangers: the design reviewed before code, and the pull request reviewed, by someone who did not write it. |
| 7 | Let others ask for a book, in Axis and in the portal. | One or two. | Touches the portal API: reviewed. |

The order is the recommendation of "Decisions for the owner", question 4, with stage 2b, which the owner added on 2026-12-15, right after stage 2, and stage 6b, which the owner added the same day, right after stage 6. Stage 2b needs stage 1c, which files books and reads EPUB files; its Download for household members comes with the switch of question A4 (section 6c, question A5, default taken), and requesters never download. Stages 4 and 5 need only stage 1; stage 6 needs only stage 1; stage 6b needs stage 6's built-in client and Book sources page; stage 3 needs stage 2 for its part on the library application. Stage 2c needs stage 1c (the MOBI reader and the import) and the reader and Download of stage 2b, which are built; it does not need the mail client, which waits on checks that only the owner can make (task 10.3), so it can be built first, and brings the ZIP writer that the mail client then uses. Send to Kindle takes the copy when both are built (`/books/kindle/converted-sent`). The task on the EPUB check needs nothing new, and comes before stage 3, whose identification and import folder read real collections. The import folder needs stage 3's identification, and converts through stage 2c when it is built (before it, a MOBI is filed as it is, and converted by `books.convert-check` once stage 2c is built). "Send when it arrives" comes for a book in stage 2b, and for a followed series or author in stages 4 and 5, which bring the follows.

### Stage 1b as built

Where stage 1b differs from the sections above, or settles what they leave open:

- **A book needs a library folder before it is searched.** Stage 1a lets a book be added without one, so a wanted book with no folder is not searched, by the scheduler or by hand, and its reason says so and links to its settings. A newly added book is not searched at once: the scheduler takes the books never searched first, within 15 minutes, and Search now is on its page.
- **To import, before stage 1c.** A download that has arrived leaves its grab open and marked completed, and the book reads To import with the words that this version does not file books. Nothing moves or deletes the download: the follow-up treats it as arrived, Leftovers does not list a download Axis follows, and import by hand does not offer a book's download. A download that the client no longer has leaves the book To import, with a reason that says so; stage 1c decides what happens then.
- **Needs attention** is, in stage 1b, only the twentieth search in a row without an acceptable release. It is written to the book's history once; the notice is stage 1c's (task 3.4).
- **Wanted** lists Searching beside Wanted and Needs attention, so that a book does not leave the page while its search runs.
- **The ranking** keeps the films' rule that a torrent its indexer says no one seeds comes after every other release. Its keys are the format's place, retail when the profile prefers it, the preferred kind of source, the seeders of a torrent, and the newest. A plugin's judge may reorder releases of one format only.
- **`book_categories`** is read only when an indexer's capabilities cannot be read, and no form changes it yet.
- **A blocklist card** on the book's page, with one entry taken off at a time, and **a manual search** on the shared manual-search page, whose words name the format profile.
- **Readiness** asks for a books provider only in a daemon that has one. Open Library needs no key, so the item is met whenever the module is on; it fails only in a build without Open Library while Hardcover is not signed in.
- **The count of fruitless searches** is a column of the book (`searches_unfound`), reset by a grab and by another format profile, so that "twenty searches in a row" survives a restart without reading the history.

### Stage 1c as built

Where stage 1c differs from the sections above, or settles what they leave open:

- **XML through Axis's own reader, not libxml2.** `container.xml` and the package document are read by the bounded pull reader the indexers already use (`src/indexer/axis-indexer-xml.h`), which refuses a document type declaration and every entity, so no new library and no parser that could be talked into expanding one. The ZIP is read through GIO's raw deflate as planned. Each bound is in `src/import/axis-book-file.h`: 10,000 directory entries, a 4 MiB directory, 1 MiB for one XML entry inflated and 16 MiB as stored, a MOBI's first record of 1 MiB, 1,024 EXTH records, the first and the last 64 KiB of a PDF (a linearized PDF names `/Encrypt` in its first-page trailer near the start), 1,000 bytes of a title, an author or a language, 20 authors and 20 ISBNs.
- **A ZIP entry's CRC-32 is not checked.** An entry is inflated to exactly its stated size, no more; the bytes are not compared with the CRC the directory gives. A damaged entry that still inflates is read as it is.
- **The MOBI family is one reader.** MOBI, AZW and AZW3 are read alike (the PalmDB, the MOBI header and EXTH); a KFX container is refused as not a format Axis files, and a KFX with DRM's mark as locked.
- **A PDF's own title and author are not read at all**, not even when present: the import's page says that Axis reads its header, its end and whether it is encrypted, so nothing in a PDF contradicts the book.
- **The run of a book is the film's run** with a third owner hook, `book_judge()` (`AxisImportOwnerInfo`), rather than a separate pipeline: the decision of a run of a book is `axis-import-book.c` (one file, of the first format of the profile that the download holds; no probe, runtime or sample rule), the placing is the film's (`place_film()`, with the two folders `<Author>/<Title>`), and the take mode, the client removal and the leftover folder are the film's. The file is opened through the volume guard and read from that descriptor, and its SHA-256 is taken from the same descriptor; a run taken up after a crash reads the placed file again.
- **A book that has a file is never filed over.** The decision blocks a book that has a present file (`has_file`, not overridable), the placing refuses a name that is taken before it makes a folder (`name_taken`, with the path), and the film's same-name replacement is never taken for a book. A manual search of a book with a file still lists releases and lets a person grab one, and its import is then blocked. The book's files are read again by `resolve()` once the run holds the book (`existing_again()`), before anything is placed, so that an import that finished between this run's first read and its hold cannot lead to a second file; and the owner's `link()` holds the book's row (`FOR NO KEY UPDATE`) and refuses a second present file as a last line.
- **What a file says is made to fit before it is stored.** `axis_book_file_stored()` gives the title, the authors, the language and the first ISBN each as one line of valid UTF-8 within its column's bounds (1,000, 1,000 and 35 characters) or not at all, and the ISBN only as thirteen ASCII digits beginning 978 or 979 (the reader takes an X only as the last of ten characters). The language column holds an ISO 639-1 code only when Axis knows the language (the discs' table of ISO 639-1 codes, the editions' three-letter codes, and the names a release gives, such as "English" and "Deutsch"); `und`, an odd tag or an unknown name is not stated, and an ISBN of an edition of the work outweighs a language the profile does not take.
- **A placed file that cannot be linked is never left running.** When the link of a book's placed file fails, the run waits and tries again a few times for what may pass (a disk, a database that does not answer, a lock), and otherwise blocks the import at once (`link_failed`, not overridable) with a sentence that names the book, the library folder and the file's path; nothing is deleted or moved back, and a retry links the file where it is. A run taken up after a crash whose second read of the file fails keeps the SHA-256 and the said fields that its first run stored.
- **A file locked by DRM stays a blocked import.** Its release is put on the book's blocklist (reason `refused`), its grab is closed `not_imported`, the history has `blocklisted`, and a search is queued (`retry`); the download is left at its client. The import stays blocked until a person dismisses it, so that it can be seen; because a book has one open import at a time (the films' unique index `import_open_owner`), the import of the next release of the same book waits ("busy") until then. The notice of the blocked import says what to do.
- **Notices.** One kind, `books.attention`, one notice for each book that has a blocked import or that twenty searches left needing attention, "Waiting for you", naming the book and linking to its page, where the import's link is. The generic "imports are blocked" count leaves a book's import out, so that a book is never only behind a link to an overview.
- **Words.** The empty list of Downloads and the intro of Imports name books while the module is on. The setup guide and a disk's page still count Movies and TV folders only.
- **No import by hand.** The books owner gives no `list` hook, so Import by hand still does not offer a book's download; a book's download is imported only through its grab.
- **The plugin naming hook** is given the joined folder `<Author>/<Title>` as the folder of a film.
- **The history's retention** keeps the movies' rules for `book_event` (the added and removed events and a person's are kept) and `book_grab` (one still referenced by the blocklist or an event is kept), and an import referenced by a `book_file` is kept.
- **The independent review of the import** (task 3.6) is left to someone who did not write it: this pull request does not include it.

### Stage 2 as built

Where stage 2 differs from section 6 and the plan above, or settles what they leave open:

- **The folder's kind is a column of the folder, not a table of the module.** The migration `books_handover` (`20261216194913_books_handover.sql`) adds `library_root.mode` (`keep` or `handover`) instead of the planned `book_root`, because the scanner, the storage pages and the import core read it and know nothing of books. Its check allows `handover` only for a Books folder below its volume's top. Stage 3's third kind becomes a third value of the same column. The migration also adds `import_handover` (where an import's run is in its hand-over, the core's table) and `book_handover` (the module's record, watched), and the four new kinds of `book_event`.
- **The names of the two kinds.** The form and the folder's page call them "A folder Axis keeps itself" and "An ingest folder that a library application watches (such as Calibre-Web-Automated)", not the plan's "Keep the book here" and "Hand it to Calibre-Web-Automated" (decision 8, section 6 and the spec's requirements, which keep the plan's names): task 4.6 asks for the kind of folder in plain words, and the second kind serves any application that empties an ingest folder. Under each, the form says what happens to a book in it, and links to the guide for the second.
- **A hand-over is not a `book_file`.** `book_file.file_id` is not null since stage 1c, and a handed file is not in Axis's library, so `book_handover` alone records it: the name (stored form), the size, the inode, the SHA-256, the format, the release, the folder (its id while it is one, and its volume, place and name as they were) and its state (`handed`, `not_taken`, `taken`, `taken_back`). A book has at most one open hand-over (a unique index).
- **The temporary name, and why Calibre-Web-Automated never sees it.** The copy is written as `.axis-work/.axis-partial-<import id>` at the top of the ingest folder's volume: the volume's work area, the name form the import already uses for its temporary files (`AXIS_VOLUME_TEMP_PREFIX`). It is renamed into the ingest folder's top under its final name with `renameat2(RENAME_NOREPLACE)` (`axis_volume_write_hand_over()`), so the folder gets one move of a whole, flushed file (an `IN_MOVED_TO` event, which Calibre-Web-Automated watches for). Calibre-Web-Automated does not see the temporary name because the name is outside the folder it watches: the ingest folder must be below the volume's top, so `.axis-work` is never inside it, and the guide says to mount exactly the ingest folder at `/cwa-book-ingest`. The temporary name is **not** one that Calibre-Web-Automated passes over by its own rule (names ending in `crdownload`, `download`, `part` or `uploading`): `.axis-partial-17` ends in none of these. Whether it passes over a name that begins with a dot is not established by the plan, and nothing relies on it. A person who mounts the volume's top or a folder above the ingest folder at `/cwa-book-ingest` would let Calibre-Web-Automated see the work area; the guide warns against it, and Axis cannot detect it.
- **Where the rename cannot refuse to replace.** On a filesystem without `RENAME_NOREPLACE`, the volume write layer falls back to a hard link under the final name and the removal of the temporary name (as for every placed file). The folder then gets an `IN_CREATE`, not a move or a closed write, so Calibre-Web-Automated in its inotify mode may not see the file until it restarts or polls; the guide says to use its poll mode there. This was not tried on such a filesystem; the tests make the write layer take that path with a switch of their own (`axis_volume_write_test_hand_over_no_noreplace()`).
- **The hand-over is made when the kernel gives the name.** The application may take the file the moment it has its name, and another file may be at that name before Axis could look. So once the rename (or the link) succeeded, the hand-over has succeeded: the hand-over has its own function in the write layer, not the general `rename_checked()`, and it never looks at, moves or removes anything at the final name after that. In the fallback it then removes the work area's name when that name still leads to the copy. A run cut short between the link and that removal finds the file in the folder by its inode on its next run and removes the second name in the work area. One case is left: on such a filesystem, a run cut short there whose file the application took before Axis came back finds the work file whole again and hands the book over a second time; without a step recorded between the link and the removal, it cannot be told from a rename that was never made.
- **Always a verified copy.** Section 6 step 2 copies "when it must"; as built the hand-over always copies, even on the same volume and whatever `import.take_files` says, because the application changes or deletes the file it takes and a hard link or a move would hand it the download's own data. The copy's SHA-256 must be the one of the file the decision read (`book_sha256`), or nothing is handed over: a copy that differs is removed at once and never recorded as `copied`, and the import is blocked (`copy_changed`), saying that the book's file changed after it was checked. `copied` is only ever recorded with the decision's SHA-256. A decision with no `book_sha256` (the check could not read the file whole) copies nothing: the import tries again (`place_failed`). The download's own file is therefore not "retired" as step 4 says: it is left as it is, and the download is removed from its client by the usual rules after a copy (`axis_import_client_removals()`).
- **The steps of a run, for a crash.** `import_handover.step` is `copying` (recorded before anything is made; the work file's inode as soon as it exists), `copied` (verified), `handed` (renamed into the folder), then `recorded` (the module's `book_handover` and the import's mode, in one transaction). A run taken up after a crash: in `copying` or `removing` it removes its work file if it is there (by the inode recorded as soon as the file exists; a run that died between the file's creation and that record removes the regular file at the import's own work name, as the import does for its other temporary files) and starts again; in `copied` it finds the file in the folder by the work file's inode (handed; a second name of it left in the work area by the fallback is removed), or the work file still the verified copy (renames it now), or a file at the work name that is not the verified copy, its SHA-256 read through an open descriptor (never removed, whatever its inode is, for an inode number proves nothing: a file system gives a freed one to the next file made; left as it is, nothing handed over, `removing` recorded with no inode so that nothing is ever removed by it, and blocked `copy_changed` with one sentence that names the book and the file; a retry while the file is there blocks again, and a retry after the person removed it starts afresh), or neither, with the work area and the folder both looked at (the rename was made and the application took the file before the run came back: handed, and said); in `handed` it records; in `recorded` it finishes. Only a work file that is not found where the work area and the folder could both be read says that the application took it: a work area that is gone or cannot be opened, or a name in it or in the folder that cannot be looked at, concludes nothing and removes nothing (the import looks again three times a minute apart, then blocks, `file_unreadable`). A work file is removed only after `removing` is recorded, so a run never mistakes its own removal for the application's. The download's file gone before it could be copied whole blocks the import (`source_problem`), with nothing recorded as copied.
- **The limit of that rule.** In the `copying` state an unfinished work file is recognized by its name in Axis's own work area and its inode, and is removed: the run died while writing it, so there is no SHA-256 yet to prove it by.
- **What blocks and what waits.** A folder that is missing blocks (`ingest_missing`: Axis never makes an ingest folder, since the application must be watching it); a folder that is a link or on another filesystem blocks (`ingest_refused`); a folder Axis may not write to blocks (`ingest_not_writable`); a name taken in the folder blocks (`name_taken`); a copy that is not the checked file, or a file at the work name that is not the verified copy, blocks (`copy_changed`); the download's file gone before it was copied blocks (`source_problem`); a folder that is no longer a library folder when the hand-over begins blocks (`no_root`); a folder whose kind changed as the import began waits a minute (`folder_changed`); a work area or a folder that a run taken up again cannot look at waits, three times a minute apart, then blocks (`file_unreadable`); too little room waits ten minutes (`no_space`, the copy and `import.free_space_floor`); a disk gone waits a minute; anything else is tried three times a minute apart and then blocks (`place_failed`). Nothing is written in the folder in any of these, and Axis's work file is removed unless it is the verified copy of a download whose file is gone (kept, still `copied` with the decision's SHA-256, for a retry to hand over); a work file that could not be removed is said, and a retry removes it.
- **Duplicates.** A book whose hand-over waits is not handed over or filed again (`handover_open`, not overridable: take it back first); one whose hand-over was taken is blocked (`handed_over`), and "Import anyway" hands it over again, as the requirement's "unless a person asks". Neither the scheduler nor an automatic search takes a release of such a book; a manual search and a grab by hand still may, as for a book that has a file, and their import is blocked the same way.
- **The watch looks by name, inode and size.** No file at the name, another inode, or the same inode with another size is "taken", and that file is never touched. A disk or a folder that cannot be read changes nothing. It runs as `books.handover` every minute; a hand-over is due once a minute in its first hour and hourly after. Each look holds the hand-over's row from the look to its record (`SELECT ... FOR UPDATE SKIP LOCKED`): a hand-over being taken back is passed by. A file no longer at its name whose "Take it back" moved it and could not record it (its `import_recycle` row still `moving`) is looked for in the recycle folder first: found there, it is recorded as taken back, not taken; a recycle folder that cannot be read changes nothing.
- **The book's states.** A waiting hand-over is To import with a reason that names the folder and the file; one not taken after `books.handover_wait` is Needs attention with one notice (`books.handover`, "Waiting for you") that names the book and links to its page; a taken one is Handed over; a taken-back one leaves the book Wanted. Step 5's notice "on the book's page" is the "Needs attention" notice that links to the page, where "Take it back" is.
- **Take it back** moves Axis's file, still the same by inode, size and SHA-256 (read on a descriptor held open until the move), into `.axis-recycle/<folder>/<name>` under the folder's write guard, with an `import_recycle` row of the hand-over's import, deleted after `import.recycle_retention`; a file that is gone, or at the name with the same inode and size and other content, is recorded as taken and not moved; a file whose size changed is left where it is, with the reason. The hand-over's row is held (`SELECT ... FOR UPDATE`) from the look to the record, which is made in the same transaction: a second "Take it back" waits and then finds nothing to take back, and a change of state that does not apply fails the take-back. The recycle row is committed as `moving` before the move, and marked kept in that transaction: when the move is made and the record fails, the page says where the file is, the row stays `moving`, and the next look, of a "Take it back" or of the watch, finds the file in the recycle folder and records it as taken back, its retention counted from then (`axis_import_handed_recycled()`).
- **Changing the kind.** The folder's page changes it (`axis_storage_set_root_mode()`), refused at the volume's top, at or under the work area (`.axis-work`) or the recycle folder (`.axis-recycle`) at any depth (refused there too when a folder is added as an ingest folder), for a folder that holds files Axis keeps in its library, and while an import has begun to place or hand over a file into it and has not finished. A book's import reads the kind again under the share lock of the folder's row before it writes anything there, and records its first step (`import_handover` for a hand-over) before it lets go, or places its file while it holds it (a folder Axis keeps); the change takes the row for update and then counts, in a statement of its own, the imports that have begun. So a book is never filed as Author/Title into an ingest folder, nor handed to a folder Axis keeps: an import that finds the kind changed writes nothing and waits a minute (`folder_changed`), then takes the folder as it is. A book's import that began to file into a folder before it became an ingest folder goes on as it began.
- **Removing an ingest folder.** `axis_storage_remove_root()` refuses while an import has begun to hand a book into the folder and has not recorded it, naming the book, under the same lock. A hand-over whose folder is gone all the same (removed by hand, or by an older Axis) is finished in the place it began and recorded with no folder (`book_handover.root_id` null), with the place and the name of the folder as they were.
- **The work file of a dismissed import** is no longer accounted for by the work area's tidy: it is listed as a leftover and, not being a name of the conversions', never removed by it.
- **The independent review of the stage** (task 4.5, with the guide page) is left to someone who did not write it: this pull request does not include it.

### Stage 2b as built: the reader, Download and the switch

The first part of stage 2b: reading an EPUB or a KEPUB in the browser (section 6d), Download, and the switch "May read and send books" (section 6c, question A4). The mail client (sections 6c and 10.5 to 10.12, 10.16) is not built in it. Where it differs from sections 6c and 6d, or settles what they leave open:

- **The migration is split.** `books_in_hand` (`20261217025830_books_in_hand.sql`) holds only what the reader stores: `app_user.books_in_hand` and `book_place`, with the keys, checks, delete rules and indexes of section 6c, "What is stored". `book_device`, `book_send`, `book_send_wish`, `book_mail_status` and the four new kinds of `book_event` come in a migration of their own with the mail client, so that no table is made before the code that keeps its rules. Task 10.17 stays open until then.
- **Who may is read in memory.** The web shell's request state carries the person's switch, filled from the account the session store holds (`axis_web_request_may_handle_books()`, `src/web/axis-web.c`); the Users page updates that account when it changes the switch, so the person's next request sees it, with no query of the database for each request.
- **The switch is a row action on the Users page.** There is no page of one person under Users, so the switch is the button "Allow reading and sending books" or "Stop reading and sending books" in a user's row (`POST /admin/users/<id>/books`, for administrators), and the role column says "User, may read and send books" or "User, may not read or send books". It shows only for a user and only while the Books module is on; a post for an administrator, a requester, or while the module is off answers as an address that does not exist. A change of role keeps the column: a user made a requester and a user again may read again (an administrator or a requester is decided by the role, whatever the column says).
- **The image route's `f`** is the `book_file`'s id.
- **A `?to=` that names no id** of the chapter, or that is too long or not UTF-8, gives the item's first page (200), not a redirect.
- **A chapter that cannot be shown, or a book whose container cannot be read,** answers 200 with the sentence, the reader's buttons and Download, not an error status: the address exists, and the page says why it shows nothing.
- **The 200 pages of a chapter** cannot be reached within the other bounds: 8 MiB of chapter makes at most about 128 pages of 64 KiB of text, and 100,000 elements at most about 60 pages of 5,000 nodes (the 99,000 `br` of the design make 20). The bound is enforced in `cut_pages()` and tested through a hook that lowers it (`axis_book_chapter_set_test_max_pages()`).
- **The manifest's 10,000 items are a bound of their own:** a test makes an EPUB whose manifest names 10,001 items with one entry in the ZIP, so that it is the manifest's bound, not the ZIP's 10,000 entries, that refuses it.
- **The frames of an animated PNG** (its `acTL` chunk) are counted with GIF's and WebP's, under the same limits.
- **An image whose header cannot be read**, within a page's budget, is shown as its `alt` (or its placeholder), as an image past the budget is; the image route refuses it.
- **A wrapper `div` that is opened** to cut a page (section 6d, "Pages of a chapter") is written on each page that holds part of it, with its attributes; its id only on the page that holds its start.
- **"Continue reading" checks the item, not the page.** The book's page and the contents check that the place's item is still in the spine of the same file; finding whether its page is still there would rebuild the chapter for each view of the book's page. A place is in one `book_file`, whose file Axis does not change, so the page is there unless the file was changed in place; then the link answers as a page that does not exist, and the contents still offer the start.
- **The book's page opens the container** (through the cache of the last 4 files) on the books module's worker thread, outside the reader's gate of two renders, to say whether the book can be read; it reads no chapter.
- **The download's name** is the file's name on the disk (for a book filed by Axis, `<Title> - <Author>.<ext>`), made into the two names of section 6c, "The message", in HTTP's form: cut to 120 characters on a character boundary with its extension kept, the ASCII name with letters, digits, space, `.`, `-`, `_`, `(` and `)` and at most 60 characters before the extension, the UTF-8 name percent-encoded (`axis_web_preview_disposition()`).
- **Download is answered by the preview's handler** through a resolver that the books module gives it (`axis_web_preview_serve_attachment()`), run on the preview's thread: the book, its file in a folder Axis keeps, and the name and the type. The preview's own routes do not change (`/web/preview/unchanged` passes on the code before this change and after it).
- **The guide page** is "Read or download a book" (`docs/31-read-or-download-a-book.md`). Task 10.7's page, "Read a book, or send it to a Kindle", is this page grown with the mail client, under a name chosen then.
- **The fuzz target of the contents found a label cut on a space** (a label of more than 300 characters whose 300th is a space kept it at its end); the cut now drops it, with a test in `/book-read/contents`.
- **The review's findings of 2026-12-16 are fixed** (S1 to S3 and the notes on the checker and the fuzz targets):
  - **A page reads at most 100 image headers.** The count and the pixel budget are checked before an image's header is read (`budget_walk()`), so that a book of 9,980 pictures each inflating 1 MiB costs 100 reads, not 9,980; a test hook counts the reads (`axis_books_read_get_head_reads()`), and the tests assert the count, not a time. A header read is not kept for the next view: the container cache holds the structure only.
  - **A frame past the picture's size is refused** (`axis-book-image.c`), in a GIF, an animated PNG and a WebP, with `frame_right` and `frame_bottom` in the image's info; `fuzz-book-image` asserts that no passed image has a frame outside its size, by those and by a walk of its own for a GIF.
  - **The address after an outside link is a `bdi`** with `class="book-address"` and `dir="ltr"` (a note of the rebuild with its `address` flag), in both writers.
  - **The writer that is served is in its own file**, `src/modules/books/axis-books-read-page.c`, which needs htmx-glib and the rebuild only, and `tests/fuzz/fuzz-book-chapter-served.c` checks every page it writes with the checker that the string writer's target uses (`tests/fuzz/fuzz-book-chapter-check.h`); the equivalence test runs over every seed of the chapter target too.
  - **`make check-book-markup`** refuses the three more ways in that the review found, each in its self-test.
- **The review of the reader by someone who did not write it** (task 10.6) is not part of this change.

## What Readarr teaches

Readarr was a book manager of the same family as Sonarr and Radarr. Its model, read in its source (`src/NzbDrone.Core/Books/Model`): an Author with a folder, a metadata profile, a Monitored flag and "monitor new items" (all, none or new); a Book, the work, belonging to one author, with Monitored and "any edition OK"; an Edition with a Monitored flag of its own, a language, a format, an ISBN and an ASIN; and a Series whose positions are in a link table and which has no Monitored flag. One installation handled one format, ebooks or audiobooks. Its details came from one server that the project ran, a closed proxy over Goodreads' data, after Goodreads retired its API in December 2020.

What went wrong, from its wiki and its issues:

- The proxy failed for weeks at a time: 429 answers from July to September 2024, 522 in December 2024, and again from June 2025. Large authors could not be added at all, and the data ran about three months behind.
- Records were keyed by Goodreads' identifiers only. A move to Open Library needed a mapping that only ISBNs could give, and a migration of every installation, and it stalled.
- The project retired Readarr on 2025-06-27 and archived its repository: the metadata had become unusable, and nobody had the time to mend it.
- Adding one book monitored all of the author's books. Adding an author took the whole bibliography, filtered by popularity. A series that was not monitored was monitored again after a refresh. Editions were switched by themselves to wrong ones, and a profile that named no language let foreign editions in. An import matched at a fixed 80 percent.
- Its users said it was focused on authors rather than on books.

What this design does instead:

1. **No server of the project's in between.** Axis asks Hardcover and Open Library itself, with each installation's own sign-in, and stores what it used, so that pages work while a provider is down (decision 4).
2. **Two providers' keys and the ISBNs on every row,** so that a provider can be replaced by matching rather than by a mapping that does not exist (decision 4).
3. **The book is the root.** Following an author is a choice of its own, and "all books" is a list the person reviews (decisions 2 and 11).
4. **A series is followed,** with "only main books" on by default (section 2).
5. **No edition is monitored or switched.** Editions are evidence (decision 2).
6. **Compilations, partial books and translations are flags** that the search and the follows read (sections 1 to 3).
7. **Matching by rules that state their reasons,** never by a percentage (section 4).
8. **The format family is a column,** so that ebooks and, later, audiobooks live in one installation.

Readarr is published under GPL-3.0, and Axis is AGPL-3.0-or-later. This design takes lessons from its model and its history, described in our own words; it ports no code.

## Where it is hard

Found by reading the code and the outside documents:

- **The metadata kind runs through everything.** `AxisMetaKind` gains `book`, and with it four check constraints, the provider's validation (a books provider has no `season`; its `find_by_external` is by ISBN; its artwork is a cover), the header's search, and the branches on "film or series" in `axis-meta-model.c`, `axis-meta-fetch.c`, `axis-meta.c` and `axis-meta-store.c`. Each branch must keep its two answers and gain a third, and the TMDb and TheTVDB tests must pass unchanged.
- **The import is shaped around a video file.** A third kind of run beside "film" and "series" (today told apart by whether the import owner gives `match`) means asking that owner which file kinds it takes, which folder kind it places into, what its names are and how it checks a file, at about twelve places that filter on video. That is a change to the code that writes into libraries, so it is in the review of stage 1, and the films' and the series' import tests are the guard.
- **Parsing hostile files in the daemon.** The book readers run inside `axisd`, as the DVD information reader does, not in a sandboxed helper as ffprobe does. A ZIP bomb, an entity in XML, a ZIP entry with `..` in its path, and a MOBI header that points outside the file must each fail within bounds. Each format has a fuzz target, and the review of stage 1 tries them. If the review finds the bounds not enough, the readers move into a helper run in the sandbox. The converter of stage 2c does not change this: libmobi, a parser of another project, runs only in a helper in the sandbox (section 6e), and the daemon reads its output with its own bounded readers.
- **Two "series".** "Series" means a TV series in the code, the addresses, the plugins' subjects and the requests. Every name for a book series says "book" (`meta_book_series`, `/books/series`, `book-series:` as a plugin subject).
- **Shared SQL that names two modules.** History's retention, the plugin triggers and the facts that notices read name the movies' and the series' tables. A third branch is the cheap road now; a registry of each module's tables would be the cheaper one for music after books, and is not in this change.
- **The definition engine's filter.** `not_video()` and `axis_sites_category_not_video()` must keep dropping books for films and series and keep them for books: the filter becomes the asking module's, with the films' and the series' tests unchanged.
- **The built-in client is YouTube's.** `axis_downloads_add_kind()` accepts one built-in kind, the send accepts an address only for YouTube, `axis_acquire_read_clients()` counts a built-in client as a torrent client, and the follow-up and the import have YouTube branches for its folder. Making these a property of the kind touches the YouTube paths, whose tests are the guard.
- **A hand-over is a write into a folder that another program empties.** Calibre-Web-Automated may take the file between two of Axis's looks; "Take it back" must check the file by inode and size under the folder's guard and give up when it is gone. A crash between the copy into the work area and the rename must leave nothing in the ingest folder, and the next run must finish or remove the work file.
- **Provider data.** Series and an author's books are as good as Hardcover's librarians made them; Hardcover's API is in beta and may reset tokens. Publication dates are often a year only, so "Not out yet" is to the precision given, and a work dated only by a year is out from the 1st of January.
- **Indexers carry few books, under names that vary.** Release names have no identifier, put the author first or last, and on Usenet are often obfuscated. The check from inside the file is the strong evidence, and a release may be grabbed that the import then blocks; the blocklist then keeps it from being taken twice.
- **Direct sources move.** Their addresses change, and imitations of such sites exist. Axis never looks for a new address, as for the built-in torrent sites: a definition names its hosts, or leaves its host to a setting with no default, and an answer of another shape is reported as a host that may be parked or seized.
- **Anna's Archive's interface for members is known from 2023.** Its answer's shape, its codes, and whether it sits behind the browser challenge are settled by one request with the owner's key before any code. If it is behind the challenge, the download for members is dropped.
- **IRC is a protocol of strangers.** A channel's lines come from anyone on the network, a bot's list is a file that anyone could send, and a DCC offer names an address and a port that Axis is asked to connect to. Every one of them is untrusted input with a fuzz target, the offers are taken only as Axis asked for them, and the connection is to a public address only, bound as other outbound traffic is. The standing connection is also the first long-lived connection that Axis keeps to the internet: its reconnection, its state on a page and its notice must not make noise while a network has a bad hour.
- **The repair writes a ZIP.** Axis has read ZIP files since stage 1c and writes its first in stage 2b. The repaired copy must be an EPUB that Amazon reads (`mimetype` first and stored), and a hostile file must fail within bounds without touching the filed book.
- **The converter brings a library of another project into the image.** libmobi is about 21,000 lines of C that parse hostile files, under the LGPL-3.0-or-later. It is kept out of the daemon by the sandbox, and its licence is met by a shared library, its notice and its source in the repository (section 6e); its fuzzing is Axis's, and a finding needs a patch kept in the repository until its project takes it.
- **A rebuild that must not lose text.** The normaliser mends tags that end in the wrong order and splits a book that comes as one part. Each is bounded, and each conversion checks that the text that comes out is the text that went in (section 6e, "The checks of the result"); the mending mode is the XML reader's third mode, which no other reader may use, and the tests of the other two pass unchanged.
- **The import folder moves a person's files.** It is the first place where Axis moves a file that a person, not a download, put somewhere. It must tell a file still being written from one that is done without trusting time stamps alone, never move a file that changed between its check and its move, and recover from a crash at each step of the move by names and SHA-256, not by inodes (section 7, "The state table").

## Believed and not confirmed

- That Hardcover's device authorization grant works for an application with no address of its own to return to, and that its tokens can be refreshed by a daemon for six months, rotating on every use, as its documentation says.
- That Hardcover's terms allow a private installation to keep what it read for as long as it is used (they say nothing of caching), and that showing a book's details in the request portal to the people of a household is not a "public site".
- That Open Library gives covers by cover id without a limit, and keeps to its published rate for a User-Agent with a contact.
- That every cover Hardcover gives is on `assets.hardcover.app`, served whole and within 4 MiB (item 12 of `axis-meta-hardcover-assumed.h`), and that a search of `author_names` sorted by `users_count` lists an author's works most read first (item 9).
- For stage 2b: Amazon's limits for a personal document sent by mail (50 MB for an e-mail), which formats it takes by mail (EPUB is believed to be taken and converted by Amazon, PDF taken as it is, MOBI no longer, and AZW3 not), that mail from an address that is not on the approved-sender list is dropped and that the list is the only check on the sender, that a refusal is reported by mail to the address the document came from, that "convert" in a subject asks Amazon to convert a PDF, that a Kindle's address ends in `@kindle.com` (with other domains for some stores) and never needs a `%`, that Amazon's addresses differ by country store, and the names of its pages ("Manage Your Content and Devices", "Preferences", "Personal Document Settings", "Approved Personal Document E-mail List"). Amazon's help page could not be read on 2026-12-15, and the design pass of 2026-12-16 contacted no outside service. A person reads Amazon's help page in the build's pull request, and one send to a test Kindle address from an address that is not on the list settles the sender.
- For stage 2b: that the four faults named in section 6b are the ones for which Amazon refuses an EPUB, that a link to a body's id is refused in a chapter as in the contents, and that a copy repaired of them is taken. A made-up EPUB with each fault, sent to a test Kindle address as it is and repaired, settles it before code (section 6c).
- For stage 2b, about Google: that an app password gives IMAP, POP and SMTP access to the whole mailbox; that Gmail answers `534 5.7.9` when an app password is needed; that an app password needs 2-Step Verification on and is not offered under Advanced Protection or where a work or school administrator forbids it; the port of Gmail's SMTP server for each kind of TLS; that a consumer Gmail account sends at most about 500 messages a day and takes 25 MB of attachments, and the Gmail API's media upload 35 MB; that the out-of-band flow is retired; that a Desktop app client may redirect to `http://127.0.0.1` at any port and has a secret that Google does not treat as confidential; that a client "In production" and unverified gets refresh tokens that do not expire after 7 days, behind a warning screen and a cap of 100 users; that a client in testing is limited to 100 test users; that a Web application client needs an HTTPS redirect on a public domain; that `gmail.send` cannot read the account's address; that a password change revokes tokens with Gmail's scopes; that Google does not rotate its refresh tokens; that Google returns the `email` scope by its long name, an address that ends in `/auth/userinfo.email`; that a 429 or a 503 with `Retry-After` means the message was not taken (which at most once does not rely on); that verification of a sensitive scope needs a privacy policy, a home page on a proved domain and a review; that a sign-in from a VPN's address may be questioned; and that OpenID Connect lets a client rely on TLS for an ID token from the token endpoint. An app password made for a test Gmail account, and one send through it, settle those that SMTP needs, in the build's pull request; a sign-in with a test Google account settles those that the deferred sign-in needs, before any code of it (section 6c, task 10.12).
- For stage 2b: that submission servers accept `EHLO [127.0.0.1]`, and that some relays send `a%b@c` on to `b`. The first is settled by the send through a test Gmail account above.
- For stage 2b: that a filter or proxy in front of a mail provider's queue that loses the queue's answer to the end of a message can answer 4xx although the message was queued, and that some receivers drop a message whose Message-ID they have seen. Neither changes what Axis does: it never tries a send again after the end of its message (question A12), and it does not rely on a repeated Message-ID being dropped.
- That indexers state `book-search` in their capabilities as Torznab 1.3 and Prowlarr write it; Newznab's own documentation does not list it.
- For stage 2c: that a Kindle and Amazon's mail take the EPUB that the normaliser writes (the trial did not send one); that libmobi reads a hybrid file through its KF8 part; that libmobi's own XML writer gives the same output as libxml2's, which the trial used; that libmobi's build without encryption still reads every file that is not locked; that a reader other than Axis's handles a long document poorly (the reason for the split); and that Debian's stable release does or does not carry libmobi, which was not checked. The trial's counts are of one person's collection: 357 of its 361 files are of one kind (Mobipocket version 6), and a PRC, a version 7 file and an unreadable file are single cases.
- For stage 2c: that the image's way of meeting the LGPL-3.0 (a shared library, its licence and notice in the image, its source in Axis's repository at the image's commit) is enough. It is the project's reading, which the owner confirms before an image with libmobi is published (task 13.13).
- For the EPUB check: that a package document declared ISO-8859-1 or windows-1252 is in fact in one of them. A document that declares one and is in another is read wrongly, never unsafely: the table makes valid UTF-8 of any byte it maps.
- For stage 3: that Calibre-Web-Automated's way of adding a book writes its `metadata.opf` at once, and that the identifiers in it carry the ISBN when the book has one.
- For stage 3, the import folder: that a read lease is refused while another process has a file open for writing on the file systems that Axis's disks use (local ones; not on a network file system, where the two looks alone decide); and that a person's copy into the folder changes a file's size, modification time or change time at least once in every two minutes while it is written.
- For stage 6: the shape of Anna's Archive's answer for members, its codes, its quota and that a file downloaded recently does not spend it, as a source from 2023 gives them; and that the interface is not behind the browser challenge. One request with the owner's key settles them before any code.
- For stage 6: that Library Genesis's search answers plain requests and lists each file's MD5, format, size, language, title, authors and often an ISBN, as the research of 2026-12-15 found, and that its download pages answer plain requests too.
- For stage 6b: that the search bot of `#ebooks` answers with a ZIP that holds a text file of lines as section 5 describes; that the bots offer DCC SEND to which the receiver connects, not passive DCC only; whether they answer DCC RESUME; IRCHighway's TLS port; and the channel's rules on pace. Nobody connected to an IRC network for this plan.
- That Calibre-Web-Automated never takes a file whose name it has not seen moved in or closed after a write, so that a rename from the work area is seen as one whole file; its watcher reacts to `moved_to`, and its README warns only against downloading into the folder.
- That EPUB files with DRM carry `META-INF/rights.xml`, `META-INF/license.lcpl`, `META-INF/sinf.xml` or a non-font encryption in `META-INF/encryption.xml`, and that a MOBI's encryption field tells every locked MOBI and AZW3.
- The figures of the direct sources above, which change, and which for Library Genesis and Z-Library come partly from secondary pages.

## Sources

Every address read for this design is listed in the description of the pull request that proposed it, with what was read there. The repository's check of made-up values (`make check-made-up`) accepts only the hosts that Axis's code and documents must name, so the addresses are not repeated here; each stage that names a provider's or a source's host in code adds it to that check's list (`tests/tools/made_up.py`, `NAMED_HOSTS`). The documents read were: Hardcover's API documentation (Getting started, OAuth, the schemas of books and editions, the guides to a series' books and an author's books); Open Library's developer pages (API, search, books, authors, covers, licensing, dumps) and its issues on series; Google Books' API documentation and terms; Wikidata's licensing, WikiProject Books and its query service manual; BookBrainz's pages; ISBNdb's plans; Readarr's repository (its model, its metadata client, its parser and its tests) and the Servarr wiki's pages on Readarr; rreading-glasses' repository; the Newznab API documentation; the Torznab 1.3 specification; Prowlarr's categories and capabilities; nZEDb's categoriser; LazyLibrarian's matcher and filters; the openbooks project; Anna's Archive's FAQ, members' API and donation page; the Wikipedia articles on Anna's Archive, Library Genesis, Z-Library, Project Gutenberg and Feedbooks; Project Gutenberg's robot access policy, terms of use and offline catalogues; Standard Ebooks' feeds and bulk downloads; the Internet Archive's lending help and its post on Hachette v. Internet Archive; Shelfmark's README, configuration and environment variables; and Calibre-Web-Automated's README, schema, ingest processor, ingest service, wiki and web functions.

The revision of 2026-12-15 writes in the owner's decisions and the results of the research done for them: Anna's Archive's interface for members as a source from 2023 gives it, Library Genesis's search, the faults for which Amazon refuses an EPUB, and Calibre's library folders. Nothing in the revision was checked against those services by the revision itself: Anna's Archive, Library Genesis and IRC networks were not contacted. What is not confirmed is in "Believed and not confirmed" above.

## Independent review

Stage 1 keeps a provider's token (1a) and writes into a library (1c), stages 2 and 6 write into an ingest folder or fetch files from the internet, stage 2b sends mail with a person's credentials, rewrites a copy of a book and shows a book's content in Axis's pages, stage 2c runs another project's parser of hostile files and writes a new file beside a person's books, the task on the EPUB check widens what a check of hostile files accepts, stage 3 reads another application's library, removes a duplicate at a person's word and moves the files that a person put into an import folder, stage 6b takes files from strangers over a new protocol, and stage 7 changes the portal API, so each is reviewed by someone who did not write it before it is merged, and this section is updated with the reviewer and the findings. Stages 4 and 5 are not. The designs of stage 2b (section 6b), of stage 2c (section 6e) and of stage 6b (section 5) are also reviewed before their code is written. The designs of stage 2b were reviewed on 2026-12-16 and revised for its findings (sections 6c and 6d end with where each is answered); the state table and the data model of section 6c were read again on 2026-12-16, by someone who wrote neither, against the job queue's code, before the mail client's code (task 10.92), and section 6c was revised for that reading's findings ("The second reading's findings, and where each is answered"). The review of 1a follows Hardcover's tokens from the sign-in to every request and every log line; the review of 1c tries the file readers with hostile files (a ZIP bomb, an entity in the package document, a path in a ZIP entry, a MOBI header that points outside the file); the review of stage 2 tries a crash at each step of the hand-over and an ingest folder that is a link; the review of stage 3 tries a `metadata.opf` with an entity or of 2 MiB, a library folder that is a link, and checks that no file named `metadata.db` is opened and nothing in the library changes, and the import folder as section 7 says; the review of stage 2c is in section 6e, "Review"; the review of the EPUB check tries each relaxed form with a hostile twin (a `mimetype` of 65 bytes, two `mimetype` entries, a package document declared windows-1252 with an undefined byte, one declared ISO-8859-1 with an entity) and the seeds of stage 1c; the review of stage 6 tries a definition that names another host, a redirect to a private address, a file larger than its limit, a source that answers with a challenge or as a parked host, and follows the member's key through every request and log line; the review of stage 6b tries an offer not asked for, from another nickname, of another size or after its window, a passive offer, an offer to a private address or a low port, a transfer longer than it said, a list that is a ZIP bomb, lines that are too long, a server that goes silent, a wrong certificate and the interface down.

## Open questions

The questions that change the design are "Decisions for the owner" below. Smaller ones, with what is assumed:

1. **The name of a book's folder.** Assumed: `Author/Title/Title - Author.ext`, the first author only, the title without its subtitle. A series and its number are not in the name.
2. **Positions such as `2.5`.** Assumed: not a main book, so a series follow leaves it unless "Only main books" is off.
3. **A book with two authors.** Assumed: filed under the first, as the provider orders them.
4. **PDF.** Assumed: accepted only by "Ebook, any format".
5. **What "Handed over" counts as.** Assumed: as had, for searches, Wanted and requests.
6. **A book found in a Calibre library, in a person's hands.** Does a book that stage 3 finds only in a Calibre library offer Download, Send to Kindle and Read from that file? Each would only read it, and it is the step that lets a household retire Calibre-Web-Automated. Assumed: not in stage 3; the owner decides before stage 3 is built.
7. **When the scheduler asks IRC.** Assumed: only for a wanted book whose last search of the other sources found nothing acceptable; a search by hand asks it at once (section 5, IRC). The design pass of stage 6b may change it.
8. **Library Genesis and the download for members together.** Assumed: a Library Genesis result is fetched through the download for members while the member's quota has downloads left, and from Library Genesis's own download pages otherwise.
9. **The default nickname on IRC.** Assumed: a plain word and four digits drawn again at each connection, so that it names no person and is not the same installation's mark from one connection to the next.

The revision of 2026-12-17 adds its questions where they are decided, each with the default taken: C1 to C8 for the converter (section 6e), D1 and D2 for the EPUB check (section 6f), and E1 to E6 for the import folder (section 7). The import folder's scope, books first and Movies and TV afterwards, is not a question: the owner decided it on 2026-12-17.

## Decisions for the owner

Each answer changes the design. The answer in force, the recommendation or the revisited answer, is what this design and the specifications assume.

Answered by the owner on 2026-12-15: every recommendation was chosen. For stage 1a this means that the Hardcover client id comes from one place, the build-time constant `AXIS_BOOKS_HARDCOVER_CLIENT_ID`, which the setting `books.hardcover_client_id` overrides. A build may blank the constant; with no client id, the Book details page says that Hardcover sign-in is not available, and everything in stage 1a works with Open Library alone.

The project registered its Hardcover client on 2026-12-15, and the constant holds its id. What is known of the client, for task 1.3:

- It is a public client (Hardcover's type "Mobile, desktop, or CLI"), with no secret and the device authorization grant switched on. Its id belongs in the source as the default; it is not a key.
- Axis asks for the scope `read:catalog` only (`AXIS_BOOKS_HARDCOVER_SCOPE`). The client is also allowed `read:lists`, which Axis does not use.
- Access tokens last one week. Refresh tokens last six months and rotate on every use, and a refresh token used twice revokes the whole chain. So Axis stores the newest refresh token before it uses the new access token, and never retries a refresh with an old refresh token: a refresh whose answer is lost ends in a sign-in again, not in a second try.
- The address that the administrator opens is `hardcover.app/link`, and the code is shaped like `ABCD-1234`.
- Task 1.5, the first session against the real Hardcover, needs the owner's sign-in.
- Where to get it (decision 14, task 1.44): the Book details page links to the page of Hardcover's account settings where an authorised application is revoked, so that an administrator can end Axis's access from Hardcover's side too. Its address is read in task 1.5; if Hardcover has no stable address for it, the page writes out the steps.

Revisited by the owner on 2026-12-15, after first using stage 1a: question 3 (which direct sources) and question 5 (how Axis learns what the library holds). Each question below ends with its first answer and, where it was revisited, the answer now in force.

1. **Which provider leads?** Recommended: Hardcover first, for works, authors, series and new books, and Open Library second, for ISBN lookups, covers and a search when Hardcover is not signed in. The other choice is Open Library alone: no account and no budget, but it has had series only since 2026 (4,334 works with one on 2026-12-15) and few books not yet out, so following a series or an author's new books would miss much. Cost of the recommendation: a Hardcover account for each installation, a budget of 5,000 requests a day, and an API that Hardcover calls beta. **Answer (2026-12-15):** Hardcover first, Open Library second, as recommended.
2. **How does Axis sign in to Hardcover?** Hardcover's documentation forbids asking a person to paste a personal token into an application. Recommended: the project registers one public client with Hardcover and ships its id (an id, not a secret), and each administrator signs in with the device authorization grant on the Book details page. The other choice is that each administrator registers an application of their own at Hardcover and types its id into Axis. Cost of the recommendation: the project holds an account at Hardcover and answers for its client; Axis's rule "no key is shipped" holds, since a public client id is not a key, but the project becomes known to Hardcover. **Answer (2026-12-15):** the project registers one public client with Hardcover, and administrators sign in with the device authorization grant, as recommended.
3. **Which direct sources does the project ship?** (a) None: the definition format and its engine only, and an administrator installs a definition from a file, as for Jackett's definitions. (b) The format, and definitions for Project Gutenberg (its catalogue and its mirror or harvest address, as its robot policy permits) and Standard Ebooks (its open feed, and its other feeds with a Patrons Circle key), each off. (c) As (b), and definitions for shadow libraries, each off. Recommended: (b). The repository then names no shadow library's address, as the games plan names no game site: their terms grant programs nothing beyond Anna's Archive's members' API, their addresses move, they are under court orders and blocks in several countries, and imitations of such sites exist. A definition that an administrator installs from a file is read as data, is off until switched on with its terms shown, and what it fetches is theirs to answer for. Cost: out of the box, direct sources give public-domain books only; and with Axis's rule of no browser and no challenge solving, a site that answers with a browser check cannot be used whoever writes its definition. **Answer (2026-12-15):** (b), the definition format and definitions for Project Gutenberg and Standard Ebooks, each off, as recommended. **Revisited (2026-12-15):** the owner uses Library Genesis, Anna's Archive as a member and IRC, and Axis is to replace Shelfmark for them. The project ships, each off: definitions for Library Genesis and for Anna's Archive's download for members first, with hosts that are settings with no default, so that the repository still names no address of a shadow library; then the definitions of (b); and the IRC source of stage 6b, built into Axis. Axis passes no browser challenge, so Anna's Archive is never searched, and Z-Library, Soulseek, debrid services and sites behind a challenge stay out (section 5).
4. **Which stage comes second?** Recommended: the hand-over to Calibre-Web-Automated (stage 2), the first connector the owner chose, because a person who runs it reads books there and not in a folder; then books already there (3), series (4), authors (5), direct sources (6) and requests (7). The other choice is direct sources second, since other book downloaders lead with them. Cost: direct sources wait for four smaller stages; in exchange, Axis knows what the library holds before it fetches from a site with a daily limit, and the duplicates that the application's default would make are avoided from the start. **Answer (2026-12-15):** the stage order as recommended.
5. **How does Axis learn what Calibre-Web-Automated already holds?** Its default for a duplicate is a new record, so a hand-over of a book it has makes a second copy. Recommended: read Calibre-Web's OPDS catalogue with an account made for Axis that can only read. The other choices: read the library's `metadata.opf` files from a read-only mount, or nothing (Axis knows only what it handed over). Cost: an account in Calibre-Web-Automated and a read of the whole catalogue once a day; that the feed carries ISBNs is not confirmed until stage 3 is built. **Answer (2026-12-15):** Calibre-Web's OPDS catalogue with an account that can only read, as recommended. **Revisited (2026-12-15):** the library's folders, read only: each book folder's `metadata.opf` (or its book file), matched by its identifiers and then by title and author; Calibre's database, `metadata.db`, is never opened, and no account in Calibre-Web-Automated is needed (section 7).
6. **What does "follow an author, all books" do?** Recommended: show the author's works first, with compilations, other languages, books already there and summaries unticked and the reason beside each, and add what the person leaves ticked. The other choice is to add them all at once, as Readarr did. Cost: one more step for the person; in exchange, no bibliography of hundreds of works arrives unasked. **Answer (2026-12-15):** show the works first as a ticked list, as recommended.

Decided by the owner on 2026-12-17, after the trial of section 6e, and written into this revision (section "The revision of 2026-12-17"):

7. **A converter from the MOBI family to EPUB.** **Answer (2026-12-17):** "yes to build it". Stage 2c, a derived copy, the book's own file unchanged; nothing else converted, nothing converted to MOBI or AZW3, and DRM never removed (decision 13, revised, and decisions 22 to 25). Its own questions are C1 to C8 (section 6e).
8. **An import folder, and its scope.** **Answer (2026-12-17):** "an 'import' directory that we can dump folders/files into that will just process them and bring them into axis", and "do books first then the rest afterwards": an import folder for books in stage 3, and one for Movies and TV afterwards in a change of its own (decision 27). Its own questions are E1 to E6 (section 7).
