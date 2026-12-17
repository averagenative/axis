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

Non-goals: audiobooks, comics and magazines, and sources of audiobooks; a converter in this change; editing a file's metadata (the repaired copy of stage 2b is not the filed book); writing to a Calibre library except through its ingest folder, and opening its database at all; Z-Library, Soulseek, debrid services and sites behind a browser challenge; passing a browser challenge in any way; an OPDS catalogue served by Axis; exposing anything new to the internet; Kobo and KOReader sync; shelves; Discover lists for books; requests for a series or an author.

## The one place for a household's books

Decided by the owner on 2026-12-15, after first using stage 1a, and written into this change by its revision of that day. Axis is to be the one place for a household's media. The Books module therefore grows to cover what the owner uses of Calibre-Web-Automated (a library that a person reads from and sends to a Kindle from) and of Shelfmark (a book downloader with direct sources and IRC), and both can then be retired. The hand-over to Calibre-Web-Automated (stage 2) stays, next after the import: it serves the household while Calibre-Web-Automated still runs, and the later stages make it unnecessary.

What the revision decided, and where each is:

- **Where to get it** (every stage, decision 14): a page that asks for something of an outside service says where to get it.
- **Direct sources made concrete** (section 5): Library Genesis and Anna's Archive's download for members first, with hosts that are settings with no default; no browser challenge is ever passed; and IRC as stage 6b, with a design pass of its own.
- **A book in a person's hands** (section 6b): a repaired copy for a Kindle, "send when it arrives", and SMTP with an app password recommended as the simple route.
- **No converter in this change** (decision 13, section 6b).
- **A Calibre library read from its folders** (section 7), and duplicates of books on the Duplicates page.
- **What stays out** (the non-goals above, and `proposal.md`).
- **The order of the work**: 1b, 1c, 2, 2b, 3, 4, 5, 6, 6b, 7 (see "Stages").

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
| 13 | No converter in this change. Format profiles prefer EPUB; a book that exists only as MOBI or AZW3 is filed as it is, and its page says that it cannot be sent to a Kindle by e-mail as it is. A converter run as a separate program in the helpers' sandbox, on a copy, is a possible later change that needs the owner's decision. | The project's rule of safe-only conversions. Amazon takes EPUB by e-mail and converts it itself, so an EPUB-first library needs no converter for a Kindle, and Calibre-Web-Automated converts after the hand-over when it is set to. |
| 14 | Wherever Axis asks for a key, an account, an address or an approval of an outside service, the page names where a person gets it and links straight to that page of the service, or writes out the steps when the service has no stable address for it. A link is an address in Axis's code (its host added to `NAMED_HOSTS` with the code) or is made from the host an administrator set for a source, and carries nothing of the installation. | Owner, 2026-12-15. A person who sets Axis up should not have to search another site's help for what Axis asks of them. |
| 15 | The hosts of Library Genesis and Anna's Archive are settings with no default. An answer that is not of the shape a source's definition reads is reported as a host that may be parked or seized, never as "nothing found". | Owner, 2026-12-15. Their domains move and are seized; the project names none of their addresses and does not keep one current (question 3). |
| 16 | Axis never solves, automates or imitates a browser to pass a browser challenge, bundles no browser and calls no challenge solver. | A stated non-goal (owner, 2026-12-15). A later decision of the owner could add an outside solver that the owner runs; it is not taken. |
| 17 | A copy of an EPUB is repaired for Amazon before it is mailed; the filed book never changes. | Owner, 2026-12-15. Amazon refuses some EPUB files for faults that other readers forgive (section 6b). |
| 18 | A Calibre library is read from its folders (`metadata.opf` and the book files), read only, and its database is never opened. | Owner, 2026-12-15, question 5 revisited. The folders hold what Axis needs, and a database that another process writes is not Axis's to open. |
| 19 | A book is mailed only to a device address that an administrator approved, of an allowed domain, and of the person who sends; an administrator decides for each person whether they may read and send books. | Design of stage 2b (section 6c, M1 and M2). Axis holds a household's mail account, and a household has children and guests. |
| 20 | Mail leaves over TLS only, from a message whose headers Axis writes, as a job made at most once, under a traffic kind of its own that the outbound binding covers. SMTP is built first; building the Gmail sign-in in 2b is the owner's question A1. | Design of stage 2b (section 6c). |
| 21 | A chapter is rebuilt on the server from an allow-list into Axis's own elements, and the pages' content security policy is unchanged. | Design of stage 2b (section 6d). A rebuild lets through only what it names. |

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
   - EPUB: a ZIP whose first entry is `mimetype` with `application/epub+zip`. Its `META-INF/container.xml` names the package document, whose `dc:title`, `dc:creator`, `dc:language` and `dc:identifier` are read. An EPUB is locked by DRM when `META-INF/encryption.xml` names an algorithm other than the two font obfuscations, or `META-INF/rights.xml` or `META-INF/license.lcpl` is present. The ZIP is read through GIO's raw deflate (`GZlibDecompressor`), so no new library is needed. XML is read by libxml2 without network access and without entity expansion.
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

**Download.** A **Download** button on a book's page, for a file Axis keeps, for administrators, and in stage 7 for the household members who may make requests. Axis sends the file as an attachment under its filed name, read through the volume layer, with the content type of its format. A book with no file, or one handed over, has no button.

**Send to Kindle.**

- **Device addresses for each person.** On their own account page, each person keeps the addresses of their devices, each with a name ("Kitchen tablet"). A person sends only to their own addresses; an administrator does not see another person's. (Changed by section 6c: an administrator approves each address, and so sees the addresses on Sending books, never on the person's own page.)
- **Both ways of sending from the start**, chosen by an administrator under Books settings:
  - **An SMTP server**: server, port, user, and a password kept as a secret setting (never on a page, in a log line or in a job). TLS is required (implicit TLS or STARTTLS) and its certificate checked; a server that offers no TLS is refused.
  - **A Gmail sign-in**: Google's OAuth for sending mail, with the refresh token a secret setting, the access token in memory only, and the client set up as the Hardcover one was: the project registers one client with Google and ships its id, and a setting overrides it.
- **What was read about Gmail on 2026-12-15**, for the design pass. Google's device authorization grant, the one the Hardcover sign-in uses, allows only the sign-in, Drive and YouTube scopes, not Gmail's. So the Gmail sign-in needs another grant, and the design pass chooses it. The scope `gmail.send` is "sensitive", and Google gives a client in "Testing" publishing status refresh tokens that expire after 7 days, so the project's client needs Google's verification before administrators can rely on it. Gmail's scope for full access to the mailbox, which SMTP with OAuth would need, is "restricted", so the plan is to send through the Gmail API with `gmail.send`, not through Gmail's SMTP. Google keeps at most 100 refresh tokens for each account and client, and drops the oldest without a warning.
- **Which way to send, recommended.** With those facts, SMTP with an app password is the simple route for a Gmail account: Google offers an app password to an account with 2-Step Verification on (believed; the design pass reads Google's help page), and the administrator types it into the SMTP settings. Nothing is registered with Google or verified by it, and no token expires after 7 days or is dropped as the 101st. The Gmail sign-in stays in the plan by the owner's choice (2026-12-15), and the design pass designs both.
- **Limits.** Before a send, Axis checks the file against the smaller of the two limits: the mail service's and Amazon's for a personal document. A file over it is not sent, and the page says why. Believed until read from Amazon's page: 50 MB for an e-mail, that Amazon takes EPUB by e-mail and converts it itself (MOBI no longer, and AZW3 not), and that the sender must be on the approved list (below). The design pass reads Amazon's page and confirms them.
- **No converter.** Because Amazon converts an EPUB itself, an EPUB-first library needs no converter, and this change has none (decision 13). A book whose only file is a MOBI or an AZW3 is filed as it is; its page says that it cannot be sent to a Kindle by e-mail as it is, offers no Send to Kindle, and offers Download. A converter, run as a separate program in the helpers' sandbox on a copy, is a possible later change that needs the owner's decision. This plan makes no claim about the licence of any converter.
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
- EPUB only. A MOBI, AZW3 or PDF file is offered for Download and not read in the browser.

**Out of scope for now: OPDS.** An OPDS catalogue served by Axis, for reading applications to browse and download from, was offered with this stage and not chosen; it may come later. Also out of scope: syncing a reader's place with Kobo devices or KOReader, shelves, and anything that exposes Axis to the internet beyond what it serves today.

**Why the design passes and the reviews.** The mail client holds a person's mail credentials, or a Google sign-in with a sensitive scope, and sends traffic that is not HTTP, which must keep to the outbound binding as HTTP does. The reader puts a book's own content, which can be hostile, inside Axis's pages under Axis's own origin: its allowlist is a security boundary. The repair rewrites a hostile file into a new one. The review of the mail client follows the password and the refresh token through every request and log line, and tries a server that offers no TLS or a wrong certificate. The review of the reader tries a book with script, event attributes, `javascript:` and data addresses, CSS, SVG, external images, entities, a path with `..` in it, and a chapter that is too large. The review of the repair tries a ZIP bomb, an entry with `..` in its path, a document in another encoding, and checks that the filed file is the same byte for byte after a send.

**The designs.** The two design passes are written: the mail client, with the device addresses, the repaired copy and "send when it arrives", is section 6c, and the reader is section 6d. Where they depart from the plan above, they say so. The departures, in short: an administrator approves every device address and so sees the addresses that wait (the plan said an administrator does not see another person's); an administrator decides for each person whether they may read and send books; a PDF is sent to a Kindle as it is; Amazon's pages are written out as steps, with no link; the repair also removes the fragment of every link to a body's id, not only those of the contents; and building the Gmail sign-in in 2b is a question for the owner again, with a recommendation not to (section 6c, question A1).

## 6c. The mail client: design (stage 2b, task 10.1)

Written on 2026-12-16, before any code, for the review by someone who did not write it (task 10.3). Section 10 of `tasks.md` names the two design passes of stage 2b "the mail client" and "the reader", the same two that the owner's decision of 2026-12-15 expects: sending a book by mail to a Kindle address, by SMTP and by a sign-in to Gmail, and reading a book in the browser. This section is the first, and it holds what task 10.1 puts in it: the device addresses and who approves them, the two ways of sending, the limits, the message, the repaired copy, the send and its record, "send when it arrives", the outbound binding, and where to get each thing. Nothing here was checked against Amazon or Google, and nobody contacted either for it. What it says of them is marked **believed**, with what would confirm it, and is listed again under "Believed and not confirmed".

### What it does

A person who may take books (below) sends a book that Axis keeps in a folder of its own to one of their own device addresses, which an administrator approved. Axis copies the file into the work area of its volume, repairs the copy when it is an EPUB, builds one message with the copy as its only attachment, and hands the message to one mail server: an SMTP server over TLS, or Gmail through a Gmail sign-in. "Sent" means that the server took the message. Nothing else is mailed, and nothing in Axis receives mail.

### Decisions

| # | Decision | Reason |
|---|---|---|
| M1 | A book is mailed only to a device address that an administrator approved, whose domain is on a list (`books.device_domains`, by default only addresses that end in `@kindle.com`), and that belongs to the person who sends. An address that an administrator adds for themselves is approved by that act. | Owner's constraint. Axis holds a household's mail account, and must not become a way to mail anyone. |
| M2 | An administrator decides for each person whether they may read and send books: a switch, "May read and send books", on the person's page under Users, off by default. Administrators always may; a requester never. Download follows question A5. | A household has children and guests. Reading or sending a whole book is more than seeing that it exists, which every user may. |
| M3 | SMTP over TLS is built first, and is the recommended way, for a Gmail account with an app password. The Gmail sign-in is designed in full below; whether it is built in 2b is question A1. | "Gmail: what is possible", below. |
| M4 | TLS always: implicit TLS or STARTTLS, the server's certificate checked against its name, TLS 1.2 or later. No setting turns any of it off. | Owner's constraint. The password crosses the network. |
| M5 | Nothing taken from a book reaches a header of the message except the attachment's file name, written in a form that cannot hold a line break, a quote or a semicolon. The subject is fixed. | Header injection is ruled out by how the message is made, not by a filter. |
| M6 | A send is a job whose payload is the send's id only, and it is made at most once: once the end of the message was sent, it is never tried again, and an outcome that Axis cannot know is shown as not known. | A book mailed twice is worse than one that a person sends again by hand. |
| M7 | The mail client runs inside the daemon. No program is started, and nothing passes through a command line. | Owner's constraint on secrets. |
| M8 | Mail is a traffic kind of its own, bound as a metadata provider's traffic is: under the scope "internet" when its server's address is public, under "all" always. | Owner's constraint: outbound only, under the binding. |
| M9 | Amazon's pages are written out as steps, with no link. Google's App passwords page and the Credentials page of the Google Cloud console are linked. | Amazon's addresses differ by country store, and Axis cannot confirm them (question A3). |
| M10 | The repair edits the bytes of the few documents it must change, and copies every other entry of the ZIP as it is stored. | The less the copy differs from the filed book, the less the repair can break or hide. |

### Who may send, and to which addresses

| | Administrator | User with "May read and send books" | User without it | Requester |
|---|---|---|---|---|
| Keep their own device addresses | Yes, approved when added | Yes, each waits for an administrator | No | No |
| Send a book to their own approved address | Yes | Yes | No | No |
| "Send to <device> when it arrives" for their own device | Yes | Yes | No | No |
| Read in the browser (section 6d) | Yes | Yes | No | No |
| Download | Yes | Question A5 (the plan: from stage 7) | No | No |
| Approve, refuse or revoke an address | Yes | No | No | No |
| Set up sending | Yes | No | No | No |

A requester signs in through the request portal only, which has no books before stage 7 and no reading, sending or download in this change.

**Device addresses.** On their account page (`/account`, "Your devices"), a person who may take books keeps up to 10 addresses, each with a name of their own: 1 to 60 characters, such as "Kitchen tablet", once for that person. An address:

- is ASCII and at most 254 bytes: a local part of letters, digits, `.`, `_`, `%`, `+` and `-` (1 to 64 of them, with no dot at either end and no two dots together), then `@`, then a domain of labels of letters, digits and hyphens (each 1 to 63 long, at least two, with dots between), kept in lower case. Anything else is refused as it is typed, with the rule. The same check runs again when a send begins, so that no `<`, `>`, quote, space, CR or LF can reach an SMTP command or a header.
- must have a domain of `books.device_domains`, matched whole with case ignored. The setting is a list of domains, written without the `@`; its default holds only Amazon's. Believed: a Kindle's address ends in `@kindle.com`, and Amazon has used other domains for some country stores; an administrator adds those.
- is never changed. A person removes it and adds another, which waits again.
- waits ("Waiting for an administrator") when a person who is not an administrator adds it, and is approved at once ("Approved by you") when an administrator adds it for themselves.

An administrator sees every address that waits on Sending books (`/books/sending`), with the person, the device's name and when it was added, and approves or refuses it. An approved address can be revoked there. Each approval, refusal and revocation is recorded with who and when. This departs from section 6b, which said that an administrator does not see another person's addresses: an administrator must read an address to approve it. An administrator sees another person's addresses on Sending books only, never on that person's account page, and never sends to them. An administrator who sends to a child's Kindle keeps it among their own devices.

**At send time.** When a send is asked for and again when its job begins, the device must belong to the person who asked, be approved, have a domain still on the list, and the person must still be allowed to take books. When any of these fails, nothing is sent, and the book's page and history say which.

### The two ways of sending

An administrator chooses the way on Sending books (`books.mail_way`: `off`, `smtp` or `gmail`; `off` by default). While it is off, no Send button is shown, a send when a book arrives is not made, and the book's history says why.

#### SMTP

What the person needs:

| Setting | What it holds | Notes |
|---|---|---|
| `books.smtp_host` | The server's name. | From the mail provider's help page for mail apps. |
| `books.smtp_port` | The port, 465 by default. | 465 for implicit TLS, 587 for STARTTLS. |
| `books.smtp_security` | `tls` or `starttls`. | Its default follows the port. There is no value without TLS. |
| `books.smtp_user` | The user name. | Empty for a relay that takes mail without a sign-in, which is then still sent over TLS. |
| `books.smtp_password` | The password. | A secret setting: write-only, shown as set or not set, and one that the deployment may give from an environment variable or a file it names. |
| `books.mail_from` | The address Axis sends from. | The address that each person adds to Amazon's approved list; for Gmail, the account's own address. Checked by the form of a device address, not by its list of domains. |

Where to get it, on Sending books: for any provider, that the server, the port and the security are on the provider's help page for mail apps; for a Gmail account, the steps of an app password, written out, with a link to the App passwords page of the Google Account. The steps: turn on 2-Step Verification (believed to be needed); open App passwords; make one named "Axis"; type its 16 letters in the password field; type the Gmail address as the user and as the address Axis sends from; take the server's name and port from Google's help page for mail apps (believed: port 465 with TLS, and 587 with STARTTLS). Believed: an account with Google's Advanced Protection, or a work or school account whose administrator does not allow it, cannot make an app password; the page says so. The steps and the link are confirmed by a person, by hand, in the build's pull request.

The session (RFC 5321, RFC 3207 for STARTTLS, RFC 4954 for AUTH, RFC 1870 for SIZE):

1. **Connect** through the mail traffic's binding (below), within 30 seconds.
2. **TLS.** With `tls`, the handshake comes first. With `starttls`: read the greeting, send `EHLO`, and require `STARTTLS` among the capabilities, or leave saying "the mail server does not offer TLS, and Axis sends mail only over TLS"; send `STARTTLS` and require 220; leave when any byte follows that answer before the handshake (text injected before TLS); after the handshake, forget every capability and send `EHLO` again.
3. **The certificate.** GIO's TLS client, with the server's name as set (never its address) as the identity. Any validation error ends the session before anything else is sent. After the handshake, a protocol below TLS 1.2 (`g_tls_connection_get_protocol_version()`, GLib 2.70 or later) ends it too. A relay with a private certificate authority is trusted by adding that authority to the container's trust store, as for any HTTPS service Axis reaches. No switch skips the check.
4. **Greeting.** `EHLO [127.0.0.1]`: an address literal that names nothing of the installation. Believed: submission servers accept it.
5. **Sign-in**, only inside TLS and only when a user is set: `AUTH PLAIN` when offered, else `AUTH LOGIN`, and no other mechanism. When neither is offered after TLS and a user is set, Axis leaves. A refusal (530, 534 or 535) fails the send without a retry and makes the notice of the mail server (below). Axis keeps the code of an answer to AUTH, and none of its text.
6. **Envelope.** `MAIL FROM:<from>`, with `SIZE=<bytes>` when the server announced SIZE. A message larger than the announced SIZE is not sent ("the mail server takes messages up to N MB"), and the SIZE is kept for the page. `RCPT TO:<device address>`, one recipient, always.
7. **The message.** `DATA`, then the message (below), with dot-stuffing, in lines of at most 998 bytes. Before the final `.` line, the send is recorded as `ending`, durably. Then the final line and its answer.
8. `QUIT`.

Time limits: 30 seconds to connect, 2 minutes for each answer, 10 minutes for the answer to the end of the message, and 30 minutes for the whole session.

Answers are read by a bounded parser (`src/mail/axis-mail-reply.c`, with the fuzz target `tests/fuzz/fuzz-mail-smtp-reply.c`): a line of at most 1,000 bytes ending in CRLF, three digits, then a space or a hyphen; at most 64 lines in one answer, all with one code. Anything else ends the session as "the mail server's answer could not be read". Of an answer, a page, the history or a job's error keeps the code, the enhanced status code when there is one, and at most 200 characters of its first line with control characters taken out, after the password, the user name and the base64 of the AUTH lines are blanked from it. Of an answer to AUTH, only the code.

**Check the server**, a button on Sending books, runs steps 1 to 5 and `QUIT`, sends no message, and says what it found: the TLS version, the name the certificate holds, the SIZE, the AUTH mechanisms, and whether the sign-in was taken. It runs at most once a minute.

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

- **(a) The project's.** The project registers one Desktop client and ships its id and secret, as it did for Hardcover. Until Google verifies it for `gmail.send` (believed: a privacy policy and a home page on a domain the project proves, and a review by Google), the client is in testing: at most 100 test users that the project names, and tokens that expire after 7 days. It cannot serve installations before it is verified, and after that the project answers to Google for every installation.
- **(b) Each administrator's own.** Each administrator makes a Desktop client in a Google Cloud project of their own and sets it "In production" without verification: one household, one user, and the warning screen passed by the person who made the client. Believed: its tokens do not expire after 7 days. The cost is about ten steps in the Google Cloud console, written out on Sending books.
- **(c) Testing status, with either client.** A sign-in again every 7 days. Not offered.

**Recommendation: build SMTP, and do not build the Gmail sign-in in 2b.** SMTP with an app password sends from a Gmail account with no client, no console, no verification, no warning screen and no token that expires, and it serves every other mail provider too; its secret is one password. The Gmail sign-in adds a second transport (the Gmail API), a second secret (a refresh token, and a client secret), a sign-in finished by a pasted address, and about ten steps at Google for each administrator, to reach the same Kindle. Its one gain is that no password of the account is stored: a refresh token that can only send mail is stored instead. It becomes worth building when app passwords stop working for the owner's account (believed: Google has retired sign-ins by password alone before), or when the owner wants no password of the account stored at all. If the owner keeps the Gmail sign-in in 2b (question A1), it is built as (b), after SMTP, in a pull request of its own.

#### The Gmail sign-in, if it is built

- **Settings.** `books.gmail_client_id` (not secret); `books.gmail_client_secret` (a secret setting); `books.gmail_refresh_token` (secret and internal, as Hardcover's: never on the Settings page, never given by the deployment). The sign-in's state without its token (since when, how it ended) is a row of `book_mail_signin`, as `meta_signin` keeps Hardcover's. The access token is in memory only.
- **Where to get it.** Sending books writes out the steps: make a project in the Google Cloud console; switch on the Gmail API; set up the OAuth consent screen with the user type External, the scope `gmail.send`, and the publishing status "In production"; make an OAuth client of the type "Desktop app"; type its id and secret here. It links to the Credentials page of the console, and says that Google's sign-in will warn that it has not verified the app, and that the administrator who made the client may go on.
- **Starting.** "Sign in with Google" (a form) makes one attempt, held in memory only: a state of 32 random bytes, a PKCE verifier of 32 random bytes (method S256), and a port drawn from 49152 to 65535, valid for 10 minutes, one attempt at a time. The page shows a link to Google's authorization page with the client id, the redirect `http://127.0.0.1:<port>/`, the scopes `openid`, `email` and Gmail's `gmail.send`, the challenge, the state, `access_type=offline` and `prompt=consent`, and a field: "Paste the address your browser shows after you allowed Axis".
- **Finishing.** The pasted address, at most 2,048 bytes, is taken only when it is `http://127.0.0.1:<port>/` with the attempt's port and nothing else before its query, when its query has at most 10 parameters of at most 1,024 bytes each, and when its `state` is the attempt's, compared in constant time. An `error` parameter ends the attempt with Google's reason from a fixed list of words, else "Google did not allow Axis to send". The `code` is exchanged once, by Axis, at Google's token endpoint, with the verifier and the client's secret, through the HTTP client under the mail traffic kind, with no redirect followed. The answer must hold a refresh token, an access token, and a `scope` that holds `gmail.send`; any other answer ends the sign-in, and a refresh token that came with it is revoked at once. The account's address is read from the `email` claim of the ID token, which came straight from Google's token endpoint over TLS (believed: OpenID Connect Core, section 3.1.3.7, lets a client rely on that TLS check instead of the token's signature), and becomes the address Axis sends from.
- **Renewing.** As for Hardcover: the refresh token is never sent twice after an answer was lost. Believed: Google does not rotate it; a new one in an answer is stored before the access token is used. An answer `invalid_grant` loses the sign-in, and a notice names the Gmail sign-in and links to Sending books.
- **Sending.** The Gmail API's `messages.send`, with a media upload of the message (`message/rfc822`) and at most 25 MB of attachment. The send is recorded as `ending` before the request. A 2xx with a message id: sent. A request that was never sent (`AxisHttpResponse.sent` false), or a 429 or a 503 with `Retry-After` (believed: Google did not take the message then): tried again. Anything else after the request went out: not known.
- **Signing out.** The refresh token is revoked at Google, then forgotten.

### Limits checked before a send

| Limit | Value | Status | Confirmed by |
|---|---|---|---|
| Amazon: the size of an e-mail | 50 MB, taken as 50,000,000 bytes of attachment, the smaller reading of "MB". | Believed. | A person reading Amazon's help page for sending documents by e-mail, in the build's pull request. |
| Amazon: the formats taken by e-mail | EPUB, taken and converted by Amazon; PDF, taken as it is; MOBI no longer; AZW3 not. | Believed. | The same page. |
| Amazon: the sender | Mail from an address that is not on the person's Approved Personal Document E-mail List is dropped. | Believed. | The same page, and one send from an address that is not on the list to a test Kindle address. |
| Amazon: a refusal | Amazon reports a document it cannot take by mail to the address it came from. | Believed. | A test send of a made-up EPUB that Amazon refuses. |
| Gmail, by the sign-in | 25 MB of attachments. | Believed. | Google's help page on attachment sizes. |
| An SMTP server | The SIZE it announces. | Read from the server. | |
| An SMTP server that announces no SIZE | `books.mail_max_bytes`, 25,000,000 bytes by default. | A setting. | |
| A person's sends | `books.sends_per_person`, 20 in any 24 hours, sends when a book arrives included. | A setting. | |
| The installation's sends | `books.sends_per_day`, 100 in any 24 hours. Believed: a personal Gmail account sends at most about 500 messages a day. | A setting. | |

What is sent, by format:

- **EPUB:** the repaired copy (below).
- **PDF:** a copy as it is, never repaired. The subject never says "convert" (believed: that word asks Amazon to convert a PDF), so Amazon keeps it a PDF. This adds to section 6b, which named no PDF.
- **KEPUB, MOBI, AZW and AZW3:** not sent. The book's page says that it cannot be sent to a Kindle by e-mail as it is (decision 13).

On the book's page, before a send: the format, the file's size against the smallest limit that applies (Amazon's; Gmail's with the sign-in; the SIZE last seen with SMTP, else `books.mail_max_bytes`, with the size that base64 adds), the device's state, and the person's and the installation's last 24 hours. A Send button is shown only when all pass, and otherwise the page says which does not. In the job, all again, then the copy's size, and with SMTP the SIZE that the server announces in that session.

### The message

Made by Axis (`src/mail/axis-mail-message.c`), every header written by Axis:

```
Date: <now, as RFC 5322 writes it, in +0000>
From: <books.mail_from>
To: <the device address>
Subject: A book from Axis
Message-ID: <32 random hexadecimal digits@the domain of the From address>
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

- **The file name** is the only part of a header that a book gives. It comes from the filed name (`<Title> - <Author>.<ext>`), cut to 120 characters on a character boundary, in two forms. `filename` is ASCII: letters, digits, space, `.`, `-`, `_`, `(` and `)` kept, every other character written as `_`, at most 60 characters before the extension, in quotes. `filename*` (RFC 2231) is the name in UTF-8 with every byte other than a letter, a digit, `.`, `-` or `_` percent-encoded, split into continuations of at most 60 bytes. Neither form can hold a quote, a backslash, a semicolon, a CR or an LF.
- **The attachment's type** is fixed by the format: `application/epub+zip` or `application/pdf`.
- **No display name** in From or To, and the device's name never appears in the message. No header names Axis's version or its host. No Reply-To, Cc or Bcc.
- **The boundary** holds a hyphen, which base64 never writes, so it cannot occur in the attachment.
- **Addresses** pass the rule of a device address when the send begins, so nothing in `MAIL FROM`, `RCPT TO`, From or To can end a line.
- **Built once, from the copy:** with SMTP it is written into the session as it is encoded; with the Gmail sign-in it is built in memory, within the 25 MB limit and the base64 it adds, as the body of the one request.

### The repaired copy

For an EPUB only. Made in the job, before the session opens:

1. **Read the filed file.** It is opened through the volume guard, read only, and read by the EPUB reader (the container code of stage 1c, split out of `axis-book-file.c` into `src/import/axis-book-epub.c` and shared with the import's reader and with the reader of section 6d). A file that is locked, not an EPUB, or not readable within the bounds is not sent. Its SHA-256 is taken as it is read, and must be `book_file.sha256`: a file that changed since Axis filed it is not sent ("the book's file changed since Axis filed it").
2. **Make the copy** in the work area (`.axis-work`) of the book's volume, under a name of its own form, `.axis-kindle-<send id>`, made exclusively through the volume write layer. The write layer's names gain that form beside `AXIS_VOLUME_TEMP_PREFIX` (`.axis-partial-` and digits), so that the copy is never taken for an import's temporary file, and the work area's tidy knows it as Axis's. The room it needs is counted against `import.free_space_floor`; with too little, the send waits 10 minutes, as an import does.
3. **Find the faults and write the copy.** The repair reads the documents below, records each edit as a byte span and the bytes that replace it, and writes the copy: every entry in the order of the original's directory, `mimetype` first. An entry with no edit is copied as stored: its packed bytes, method, CRC-32, sizes, time and name unchanged. An entry with edits is inflated, edited, deflated through GIO's `GZlibCompressor` (raw), and given its new sizes and CRC-32, computed by Axis with the table that ZIP uses (GLib has none). `mimetype` is written stored, first, without an extra field, whatever the original did; when the original's was deflated, it is the one entry packed anew without being one of the four faults. Local headers are written from the central directory's values, with no data descriptor, no ZIP64 and no comment.
4. **Check the copy.** It is read again by the EPUB reader, and must be readable, not locked, and have the same title, authors and ISBNs as the filed file. Otherwise it is not sent.
5. **Send it, then remove it**, whatever came of the send. The work area's tidy removes a copy that a crash left.

**The four faults, and what each edit changes.** The list comes from the research of 2026-12-15, and is believed: a repair tool that the community uses before Send to Kindle repairs these four (believed), and no page of Amazon's that was read names them. A person confirms it before code, by sending a made-up EPUB with each fault to a test Kindle address, once as it is and once repaired (task 10.3).

| Fault | Where Axis looks | The edit | What it never does |
|---|---|---|---|
| A document without its UTF-8 declaration | Each item of the manifest of the type `application/xhtml+xml`: the chapters and the navigation document. | When the document's bytes, after an optional UTF-8 byte order mark, do not begin with `<?xml`, and the whole document is valid UTF-8: insert `<?xml version="1.0" encoding="utf-8"?>` and a line feed at its start, after the mark. | A document that has a declaration keeps it, whatever encoding it names. A document without one that is not valid UTF-8 is not repaired, and the book is not sent ("a chapter is not in UTF-8, and Axis does not convert text"). |
| A link to a body element by its id | `href` of every `a` in every XHTML document of the manifest, and `src` of every `content` in the NCX. | For each XHTML document whose `body` has an id: a link that resolves (by the rules of section 6d) to that document with that id as its fragment loses the fragment. The new value is the same address without `#` and what follows it. | Any other link, any id, the `body` itself. Section 6b named the links of the contents only; the edit covers every link, because the same link in a chapter is believed to be refused too. |
| A missing or malformed language tag | The package document's `metadata`. | No `dc:language`: insert `<P:language>xx</P:language>` before the end of `metadata`, with P the prefix that the document binds to the Dublin Core namespace, or with a declaration of that namespace on the element when it binds none. The first `dc:language` empty, or not shaped as a language tag (2 or 3 letters, then subtags of 1 to 8 letters or digits joined by hyphens, at most 35 characters): its text replaced. The value: the file's first well-formed `dc:language`; else the language of the book's file that Axis stored at import; else the matched edition's; else the first language of the book's profile; as an ISO 639-1 code. When Axis knows none, the book is not sent. | A well-formed tag is left as it is, even of a language that Amazon may not take (believed: Amazon takes some languages only). Axis does not give a book a language that it does not have. |
| An image element without a source | `img` in every XHTML document of the manifest. | An `img` with no `src`, or with one that is empty or only white space, is removed: from its `<` to the end of its end tag, or of its `/>`. | Any `img` with a source; any other element. |

What the repair never changes: the text of any document; any element or attribute but those edits; any entry's name, order or presence; the manifest, the spine, the package's unique identifier (to which font obfuscation is keyed) and every piece of metadata but the language; anything under `META-INF/`; images, fonts and styles; the filed file, which it opens read only and whose SHA-256 it checks before (and the tests after). It adds no entry and no script, and converts nothing.

**How the edits are made.** The documents are read by the bounded XML reader in the XHTML mode of section 6d, which also gives the byte span of each start tag, each attribute's value and each element's content. An edit replaces exactly such a span, and every other byte of the document is copied. A value that Axis writes has `&`, `<` and the quote of the attribute escaped.

**Bounds.** At most 10,000 entries (the reader's bound); each document it reads at most 8 MiB inflated and 16 MiB packed; at most 128 MiB inflated in all; at most 100,000 edits; a copy no larger than the original plus 1 MiB, and within the send's limit; 2 minutes in all, looked at between entries. Past a bound, the book is not sent: "Axis could not prepare the book for a Kindle: <which bound>."

**Its fuzz target**, `tests/fuzz/fuzz-book-kindle-fix.c`, asserts more than that nothing crashes: every input is either refused within the bounds, or gives a copy that the EPUB reader reads with the same title, authors and ISBNs, whose entries without edits are the original's bytes, whose edited documents differ from the original only inside the edits' spans, and that a second repair leaves as it is.

### The send

A send is a row of `book_send` and a job of the kind `books.send`, whose payload is `{"send": <id>}` and nothing else. Sends run one at a time in the daemon.

| State | Meaning |
|---|---|
| `queued` | Waiting for its job. |
| `preparing` | The copy is being made and repaired. |
| `sending` | The session is open; the end of the message is not yet sent. |
| `ending` | The end of the message (SMTP) or the request (Gmail) is being sent. |
| `sent` | The server took the message. |
| `not_known` | The connection was lost in `ending`: the server may or may not have taken the message. |
| `failed` | Not sent, with the reason. |

- **Tried again**, after 5 minutes, 30 minutes and 2 hours, then failed: a connection that could not be made, the outbound interface down, an answer that did not come in time, or a 4xx answer, each before `ending`; too little room for the copy.
- **Failed at once:** a certificate that does not check, TLS below 1.2, no TLS offered, a sign-in refused, a 5xx answer, a message above SIZE, a recipient refused, a copy that cannot be repaired, a file that changed, and a device or a person that no longer passes the checks.
- **Never tried again** once in `ending`. A daemon that stops in `preparing` or `sending` takes the send up again at its next start, the copy removed and made again; one that stops in `ending` records `not_known`.
- **"Sent"** means that the server answered 250 to the end of the message, or that the Gmail API answered 2xx with a message's id. It does not mean that the book reached the Kindle: Amazon may still drop or refuse it, for an address that is not on the approved list or a file that it cannot convert, and Axis cannot see that.

**What the book's page shows**, to the person who sent and to an administrator, for each of the last sends: the device's name, who sent it (to an administrator), when, by hand or because it arrived, the repairs made ("added a UTF-8 declaration to 3 chapters, set the language to en"), and the state in one sentence:

- Waiting to be sent; Preparing a copy for a Kindle; Sending.
- "Sent to Kitchen tablet at 14:02: the mail server took it. Amazon delivers it to the device when the address Axis sends from is on your approved list. If it has not arrived in about ten minutes, Amazon may have refused it, and says so by mail to the address Axis sends from."
- "Axis cannot tell whether the mail server took it: the connection was lost as it was sent. Look on the device before you send it again."
- Failed, with the reason, and a link to Sending books when the reason is the mail server's.

"Send again" is offered after a failed or not-known send. A second send of the same book to the same device within 24 hours asks to confirm first.

**The history** of the book has the kinds `sent`, `send_failed`, `send_not_known` and `not_sent` (a send when it arrives that could not be made), with the person's name, the device's name, by hand or because it arrived, the repairs and the reason; never the address.

**Notices**, under "Needs attention", for administrators:

- `books.send`: one for each book whose last send failed or is not known, "Worth a look", naming the book and linking to its page, where the reason is. It goes when the book is sent again or the notice is dismissed.
- `books.mail`: the mail server refused Axis's sign-in or its certificate, or the Gmail sign-in was lost: "Waiting for you", naming the mail server or the Gmail sign-in and linking to Sending books. This one notice names a server, not a book, because that is the one thing it is about and where it is put right.

A notice holds no address and no secret.

### Send when it arrives

Off by default. On a book's page, while the book has no file and is not handed over, a person who may take books ticks "Send to <device> when it arrives" for one of their own approved devices. The choice is a row of `book_send_wish` (the person, the device, the book), one for each person, device and book; the page lists the person's own, each with a way to take it back. From stages 4 and 5, the same choice on a followed series or author is a row with the follow instead of the book (tasks 6.4 and 7.3).

In the transaction that records a book's file in a folder Axis keeps, each wish of that book, and each wish of a follow that added it made before the file arrived, becomes a `book_send` row "because it arrived", and the wish of the book ends. The jobs are queued after the commit, so that a crash neither loses nor doubles a send. The checks of a send by hand are made when the job begins. A send that fails them is `not_sent`, and the book's history says why: "Not sent to Kitchen tablet when it arrived: the address waits for an administrator's approval." A book handed over, or of a format that is not sent, ends the wish unsent, with the reason. Sends because a book arrived count in the person's 24 hours; past the limit, they are not sent, with that reason, and the person can send the book by hand later. One person's choice never sends to another person's device.

### The outbound binding

- A traffic kind of its own, `AXIS_OUTBOUND_TRAFFIC_MAIL`, among the kinds that the scope "internet" binds (`axis_outbound_traffic_is_internet()`), for the SMTP connection and for the Gmail sign-in's and the Gmail API's HTTPS requests. Under "internet", a server at a public address is bound, and a relay on the local network is reached directly, as a Prowlarr on the same network is. Under "all", every one is bound.
- The SMTP connection is the daemon's first outbound connection that `src/core/axis-http.c` does not make. Its socket is made, the binding is asked (`axis_outbound_decide()`, with the address judged by `axis_http_address_is_public()`), the socket bound (`axis_outbound_bind_socket()`) or the connection refused, and then connected, by one helper, `axis_outbound_connect()` in `src/core/`, which stage 6b's IRC and DCC connections use too. Each of the server's addresses is tried in turn under the same rule.
- With the interface missing, down or without an address, no connection is made, the send waits as for any temporary failure, and the book's page and Sending books say that the outbound interface is down. Nothing leaves by another route.
- The Outbound network page lists "Mail for books" with whether it is bound.
- Believed: Google may question a sign-in to a Gmail account that comes from a VPN's address. The guide says so.

Nothing listens: the SMTP client and the HTTPS requests only connect out, and the Gmail sign-in's loopback redirect is never answered by Axis.

### What is stored

| Where | What |
|---|---|
| `book_device` | The person, the device's name, its address, its state (`waiting`, `approved`, `refused`, `revoked`), when it was added, and who decided and when. |
| `book_send` | The book, the book's file, the person, the device and its name as it was, why (`by_hand`, `arrived`), the way (`smtp`, `gmail`), the state, the reason (a code and a fixed sentence, with the server's code and bounded text when it gave one), the repairs (a count of each), the size sent, when it was queued and sent, the tries. |
| `book_send_wish` | The person, the device and the book (stages 4 and 5 add the follow). |
| `book_mail_signin` | The Gmail sign-in's state without its token, only if the sign-in is built. |
| `app_user.books_in_hand` | The switch "May read and send books" (question A4). |
| Settings | `books.mail_way`, `books.smtp_host`, `books.smtp_port`, `books.smtp_security`, `books.smtp_user`, `books.smtp_password` (secret), `books.mail_from`, `books.mail_max_bytes`, `books.device_domains`, `books.sends_per_person`, `books.sends_per_day`; with the Gmail sign-in, `books.gmail_client_id`, `books.gmail_client_secret` (secret) and `books.gmail_refresh_token` (secret, internal). |
| `book_event` | The four kinds above. |

Never stored: a message, a copy after its send, a transcript of a session, an answer to AUTH, an access token. All of it is in the migration `books_in_hand`.

**Secrets.** The SMTP password and the Gmail secrets are read with the settings' getter when a session begins, held in memory that is wiped when it is dropped (`axis_secret_free()`), and put only in the AUTH line inside TLS, or in the body of the token request. The AUTH line and its base64 are wiped once written. They are never in a page (a secret setting is write-only: "set", "not set", or "given by" the variable that gave it), a log line, a job's payload (the send's id only), a plugin's event (a send makes none), a notice, the history, an error's text (fixed sentences, and a server's text with them blanked), or a command line (no program is started; the deployment gives a secret by an environment variable or a file that one names, as for the other secrets).

### Pages and addresses

- **Sending books** (`/books/sending`, for administrators, in Books' third row after Format profiles): the way of sending; the SMTP settings with where to get them; Check the server; the Gmail sign-in, if built; the address Axis sends from, which each person adds at Amazon; the limits in force and the SIZE last seen; the last 24 hours' sends; and the device addresses by person, waiting first, with Approve, Refuse and Revoke.
- **Your devices** on the account page (`/account`), for a person who may take books: their addresses and states; add and remove; the address Axis sends from, or that sending is not set up yet; and where Amazon shows a Kindle's address and where its approved list is, written out: "On Amazon, open Manage Your Content and Devices, then Preferences, then Personal Document Settings. Each Kindle and Kindle app is listed there with its Send to Kindle e-mail address. Under Approved Personal Document E-mail List on the same page, add <the address Axis sends from>." Believed: the names of those pages, and that a Kindle also shows its address in its own settings.
- **A book's page:** Send to (a choice of the person's approved devices, and Send); Send again; Send to <device> when it arrives, while the book has no file; the sends (the person's own, or every send for an administrator); and, when there is no Send, why.

| Method and address | What |
|---|---|
| `POST /books/<id>/send` | Send to one of the person's devices (its id; `again` to confirm a second send within 24 hours). |
| `POST /books/<id>/arrival` | A wish on or off (the device's id). |
| `POST /account/devices`, `POST /account/devices/<n>/remove` | Add a device address; remove one. |
| `GET /books/sending`, `POST /books/sending` | The page; its settings. |
| `POST /books/sending/check` | Check the server. |
| `POST /books/sending/devices/<n>/approve`, `.../refuse`, `.../revoke` | An administrator's decision. |
| `POST /books/sending/gmail/start`, `.../finish`, `.../sign-out` | The Gmail sign-in, if built. |

Every form carries the session's token against forged requests, as every form of Axis does.

### Threats and how each is met

| Threat | How it is met |
|---|---|
| A password or token in a page, a log line, a job, an event, an error or a command line. | Secret settings, write-only; the job's payload is an id; no plugin event; fixed sentences, and a server's text with the secrets and their base64 blanked; no text of an answer to AUTH kept; nothing run as a program. Tested with every path forced (`/mail/secrets/nowhere`, `/mail/secrets/no-command-line`). |
| Credentials sent to a server that is not the one set, or in the clear. | TLS before AUTH, always; the certificate checked against the name set; no switch to skip it; no redirect followed for the Gmail requests. |
| STARTTLS taken away by someone in the path, or text injected before TLS. | STARTTLS required on a STARTTLS port; bytes after the answer to STARTTLS end the session; the capabilities read again after TLS. |
| A title or an author that adds a header or a recipient. | Headers written by Axis; a book gives only the file name, in forms that hold no quote, semicolon or line break; one recipient, from an approved device's id, never from text typed at send time. |
| Axis used to mail anyone, or to send spam through the household's account. | Addresses on an allowed domain only, approved by an administrator, the person's own; limits for each person and for the installation; one recipient; no form takes a free address at send time. |
| A person sending to another person's device. | The device's owner checked when asked and when the job begins; refused for everyone, administrators included. |
| A hostile EPUB passed on to the mail, or the filed book changed. | The copy is made within bounds, read again by the reader before it is sent, and never made from a locked file; the filed file is opened read only and its SHA-256 checked; the copy is written only in the work area, under a name of its own form, and removed after. |
| A book mailed twice. | `ending` recorded before the end of the message; never tried again after it; a confirmation for a second send within 24 hours; the job keyed by the send's id. |
| Mail leaving by another route while a VPN is down. | The mail traffic kind under the binding; refused while the interface is down; nothing falls back. |
| A hostile or broken mail server. | Its answers read by a bounded, fuzzed parser; their text cut, cleaned and escaped where shown; TLS checked, so a server that is not the one set cannot pass as it. |
| The Gmail sign-in finished by a forged address, or a code taken by someone else. | The attempt's state and PKCE verifier, one attempt at a time, for 10 minutes; the address exactly the loopback and port given; the code exchanged by Axis, once; the scope checked; for administrators only, by forms with the session's token. |
| A token that can do more than send. | `gmail.send`, with `openid` and `email` only; a grant with other scopes is refused and revoked. |
| An address changed after it was approved. | Addresses cannot be changed; a new one waits again; approvals are recorded. |
| A person's devices seen by others. | Shown to their owner, and to administrators on Sending books only; the history and the logs name the device, never its address. |
| Google dropping the oldest of 100 refresh tokens. | One sign-in at a time; signing out revokes the token. |

### Tests

Test programs: `tests/test-mail.c` (the SMTP client and the message, against a stand-in mail server with TLS from a test authority, no database), `tests/test-books-kindle.c` (the sends, the devices and the repaired copy, with a database), `tests/test-book-file.c` (the repair), `tests/test-web-books.c` (the pages), `tests/test-outbound.c` (the binding).

- `/books/devices/waits-for-approval`: An address that a user adds waits, no Send names it, and Sending books lists it.
- `/books/devices/domain-refused`: An address whose domain is not in `books.device_domains` is refused when added and cannot be approved.
- `/books/devices/own-only`: A send to another person's approved device is refused, an administrator's post included.
- `/books/devices/approved-by-admin`: An administrator's approval is recorded with who and when, and a send to the address is then queued.
- `/books/devices/revoked`: An address revoked after a send was queued is not sent to, and the send fails with the reason.
- `/web/books/rights`: Read, Send and Download for an administrator, a user with and without the switch, and a requester.
- `/mail/smtp/no-starttls`: A server on a STARTTLS port that offers no STARTTLS is left before AUTH or MAIL.
- `/mail/smtp/wrong-certificate`: A certificate of another name or authority ends the session before anything else is sent.
- `/mail/smtp/starttls-injection`: A byte after the answer to STARTTLS ends the session.
- `/mail/smtp/capabilities-again`: After STARTTLS, `EHLO` is sent again, and AUTH offered only before TLS is not used.
- `/mail/smtp/accepted`: A 250 to the end of the message makes the send `sent`, with the time.
- `/mail/smtp/lost-after-end`: The connection lost after the end of the message makes the send `not_known`, and no retry is made.
- `/mail/smtp/temporary`: A 4xx before the end of the message is tried again after 5 minutes, at most three times.
- `/mail/smtp/auth-refused`: A 535 fails the send at once, makes the notice of the mail server, and keeps no text of the answer.
- `/mail/smtp/size`: A message larger than the server's SIZE is not sent, and the page names the server's limit.
- `/mail/message/header-injection`: A title and an author with CR, LF, quotes, a semicolon, "Bcc:" and characters outside ASCII give the headers Axis writes, one recipient, and a file name in its two safe forms.
- `/mail/message/shape`: One recipient, the fixed subject, a text part and the attachment, base64 lines of 76 characters, no line over 998 bytes.
- `/mail/secrets/nowhere`: With the SMTP password and a Gmail refresh token set, no page, log line, job row, event, history entry, notice or error of a send (sent, refused, failed, each fault forced) holds either, or their base64.
- `/mail/secrets/no-command-line`: A send starts no program.
- `/books/kindle/limits-before-send`: A book above the smallest limit has no Send, and a posted send is refused naming the limit.
- `/books/kindle/per-person-day`: A person's send past `books.sends_per_person` in 24 hours is refused, sends when a book arrives counted.
- `/books/kindle/again`: A second send of one book to one device within 24 hours asks to confirm.
- `/books/kindle/one-at-a-time`: Two sends queued together run one after the other.
- `/books/kindle/pdf-as-it-is`: A PDF is sent as it is, with no repair, and a MOBI, an AZW3 and a KEPUB are not sent.
- `/book-file/kindle-fix/untouched`: Each entry without an edit is copied byte for byte, `mimetype` is first and stored, and a second repair finds nothing.
- `/book-file/kindle-fix/never-changes`: The unique identifier, the manifest, the spine, the text of every document and every image are the same in the copy.
- `/book-file/kindle-fix/not-utf8`: A chapter without a declaration that is not UTF-8 stops the send with the reason.
- `/book-file/kindle-fix/body-id-link`: A link to a body's id, in the NCX, the navigation document and a chapter, loses its fragment and nothing else.
- `/book-file/kindle-fix/language`: A missing, an empty and a malformed `dc:language` are set from the file, the import, the edition or the profile in that order; a well-formed tag is left; with no language known, nothing is sent.
- `/book-file/kindle-fix/filed-unchanged`: After a send that is sent, failed or not known, the filed file's SHA-256 is the same and the work area holds nothing of the send.
- `/books/kindle/gmail-paste`: A pasted address with another state, port, host or path is refused; one with the attempt's state signs in and stores the refresh token only as the internal secret. (If the sign-in is built.)
- `/books/kindle/gmail-scope`: A grant without `gmail.send`, or with other scopes, is refused and its token revoked. (If the sign-in is built.)
- `/web/books/send-state`: The book's page says "the mail server took it", "cannot tell" or why it failed, and that Amazon may still refuse it.
- `/web/books/notice-send`: A failed send makes one notice that names the book and links to its page; a refused sign-in makes one that names the mail server and links to Sending books.
- `/outbound/mail/interface-down`: With the interface down, no connection to a public mail server is made, and the send waits.
- `/outbound/mail/local-relay`: Under the scope "internet", a relay at a private address is reached directly.
- `/web/books/device-address-where`, `/web/books/mail-app-password-where`, `/web/books/gmail-client-where`: The steps for Amazon written out, the link to Google's App passwords page, and the steps and link for a Google client, none carrying anything of the installation.

### Left out

E-mail of any other kind (notices stay out, as `openspec/project.md` says); receiving mail; sending to an address that is not an approved device, or to several at once; a second attachment; converting, and asking Amazon to convert a PDF; SMTP without TLS, and a switch that skips the certificate's check; sign-ins to other mail services (such as Outlook) and OAuth over SMTP (restricted for Gmail); signing mail with DKIM; learning whether Amazon delivered a book (that needs reading a mailbox); the project's own Google client; links to Amazon's pages for each store (question A3); sending a KEPUB; a plugin event for a send; and notices for each person.

### Open questions for the owner

- **A1. Build the Gmail sign-in in 2b?** The owner chose both ways from the start on 2026-12-15. Recommended: no. Build SMTP, recommend an app password for Gmail, keep this design, and build the sign-in when app passwords stop working for the owner's account or the owner wants no password of the account stored. If yes: build it as (b), after SMTP, in its own pull request.
- **A2. If it is built, whose Google client?** Recommended: each administrator's own Desktop client, "In production" and unverified, finished by a pasted address. A client of the project's needs Google's verification for a sensitive scope before any installation can rely on it.
- **A3. Amazon's pages: steps only, or links?** Recommended: steps written out in 2b. Links for each Amazon store can come later, once a person has opened each store's address by hand and it is added to `NAMED_HOSTS`.
- **A4. Who may read and send?** Recommended: a switch for each person, "May read and send books", set by an administrator, off by default for users; always for administrators; never for requesters.
- **A5. Download for household members in 2b?** The plan gives it to them in stage 7. Recommended: let the switch of A4 give Download in 2b too. A person who may read the whole book in the browser and send it to their own Kindle holds it already, and the switch is the administrator's decision.
- **A6. The limits by default.** Recommended: 20 sends for each person and 100 for the installation in any 24 hours, and 25,000,000 bytes when an SMTP server announces no SIZE.
- **A7. The domains by default.** Recommended: Amazon's `@kindle.com` only; an administrator adds others to `books.device_domains`, such as a domain of another store of Amazon's or of another reader that takes books by mail.
- **A8. A private relay's certificate.** Recommended: trusted through the container's trust store only, with no setting that skips the check.
- **A9. Mail under the scope "internet".** Recommended: bound, as metadata is, so that mail fails closed with the rest when the VPN is down; the guide notes that Google may question a sign-in from a VPN's address.
- **A10. The notice of the mail server.** Each failed send is a notice that names its book and links to the book's page, as the owner's rule asks. A refused sign-in or certificate fails every send, so the design adds one notice that names the mail server and links to Sending books, as Hardcover's refused sign-in names the Book details page. Recommended: keep it. Without it, a password that stopped working shows only as one notice for each book that was asked for.

## 6d. The reader: design (stage 2b, task 10.2)

Written on 2026-12-16, before any code, for the review by someone who did not write it (task 10.3). It is the second design pass of section 10 of `tasks.md`, "the reader". The owner's constraints are the frame: no hand-written JavaScript, with no exception; server-rendered pages with links and forms, and htmx attributes of the shipped library only; the content security policy kept strict; and a book treated as hostile, so that nothing from inside a book may run, load from another host, or style the page outside its own content.

### What it does

A person who may read opens a book that Axis keeps in a folder of its own, as an EPUB or a KEPUB, and reads it in Axis's pages: a contents page, then one page of a chapter at a time, with links to the previous and the next page. Each page is made on the server for its request, from the filed file: the chapter is read by the bounded EPUB reader, rebuilt from an allow-list into elements that Axis makes, and placed in Axis's page. A book's images come through Axis after a check. Nothing of the book runs, loads from another host or styles anything, and nothing of it is unpacked to a disk.

### Decisions

| # | Decision | Reason |
|---|---|---|
| R1 | A chapter is rebuilt, never filtered: the page holds elements that Axis makes from a fixed table, the book's text, and attribute values and addresses that Axis writes. | A filter must know every danger; a rebuild lets through only what it names. |
| R2 | The book's CSS, fonts, scripts, forms, frames, objects, media, MathML and SVG (but one cover form) are dropped. | Owner's constraints. Reading CSS safely is a parser of its own. |
| R3 | The pages' content security policy is unchanged. The answers that carry a book's bytes (an image, the file) add a second, narrower policy that sandboxes them. | Owner's constraint. |
| R4 | The bounded XML reader gains an XHTML mode: one document type declaration with no internal subset, and the named references of XHTML 1.0 from a fixed table. | EPUB chapters begin with a document type declaration and may use named references; the reader of stage 1c refuses both. |
| R5 | A chapter is cut into pages by its amount of text, at the edges of its blocks, the same way every time. | A page's number is then a place; no script measures a screen. |
| R6 | A person's place is written when a page is opened. | It needs no script and no button. |
| R7 | EPUB and KEPUB are read. PDF and the MOBI family are offered for Download only. | Each would need a large new parser, or the browser's own viewer on Axis's origin. |
| R8 | Who may read is the switch of section 6c (question A4). | One decision for each person covers reading, sending and, by question A5, downloading. |

### Who may read

An administrator, and a user whose switch "May read and send books" is on (section 6c, question A4). Never a requester. The book must have a present file of the format EPUB or KEPUB in a Books folder that Axis keeps: a book handed over is read in the library application, and a book found only in a Calibre library waits for open question 6. Each person's place is their own.

### Routes

| Method and address | What it answers |
|---|---|
| `GET /books/<id>/read` | The contents page: the book's title and authors, Start or Continue reading, the table of contents, and a note for a book laid out page by page. |
| `GET /books/<id>/read/<n>` | The first page of the n-th item of the spine. With `?to=<fragment>`: 303 to the page that holds that id, with `#bk-N`. |
| `GET /books/<id>/read/<n>/<p>` | Page p of the n-th item of the spine. |
| `GET /books/<id>/read/image/<f>/<m>` | The m-th item of the manifest of the book's file f, when it is an image that passes the checks. |
| `GET /books/<id>/file` | The file, as an attachment (Download). |

Every address is GET: the reader has no form. Each answer checks, in order: the module is on; the person is signed in and may read (Download: may download); the book exists; it has a present file of a readable format in a folder Axis keeps; for an image, `f` is that file. A number in an address is ASCII digits only, 1 to 9 of them, with no leading zero. Anything that fails is the answer of an address that does not exist, except that a signed-in person who may not read gets 403 with one sentence.

### From the EPUB to a chapter

1. **The file** is opened through the volume guard, read only, as the import opens it, and read with `pread` on that descriptor.
2. **The container** is read by the code of the EPUB reader of stage 1c, split out of `axis-book-file.c` into `src/import/axis-book-epub.c` and shared with the import's reader and the repair of section 6c: the ZIP directory, the entries, `mimetype`, the marks of DRM, `container.xml` and the package document, within the bounds of `axis-book-file.h`. From the package document it also reads the manifest (each item's id, its address resolved to an entry's name, its media type and its properties; at most 10,000 items), the spine (each item and whether it is linear; at most 5,000), the navigation document (the item whose properties hold `nav`), the NCX (the spine's `toc`) and `rendition:layout`. A file that is locked, not an EPUB, or not readable within the bounds is not read at all. The import's reader reads what it read before, and its tests and fuzz seeds pass unchanged.
3. **The chapter's entry** is inflated within a chapter's bound: 8 MiB inflated and 16 MiB packed, beside the 1 MiB of the metadata. A spine item whose media type is not `application/xhtml+xml` is not shown ("a part of the book that Axis does not show"), and Next passes it.
4. **The XML** is read by the bounded reader of `src/indexer/axis-indexer-xml.h`, in an XHTML mode that the indexers do not use:
   - One document type declaration, before the root, of the forms `<!DOCTYPE name>`, `<!DOCTYPE name PUBLIC "id" "address">` or `<!DOCTYPE name SYSTEM "address">`, with no internal subset, is skipped and never acted on. Nothing is fetched: the reader does no I/O. A declaration with `[`, a second one, or one after the root is refused, and so is every other `<!` declaration, as today.
   - The five predefined entities, numeric references, and the 253 named references of XHTML 1.0 (its Latin-1, symbol and special sets) are read, from a fixed table in the code, each as one character. Any other name is refused. No document can define one.
   - UTF-8 only, as today. A declaration that names another encoding is refused ("written in an encoding that Axis does not read").
   - The limits of a chapter: 8 MiB, a nesting of 64, 32 attributes on an element, 100,000 elements, and names of 128 bytes.
   - For the repair of section 6c only: the byte spans of start tags, of attribute values and of contents.
   - Everything else as the reader does today: no DTD, no external reference, no character that XML forbids, no invalid UTF-8, no document cut short. Its fuzz target, `tests/fuzz/fuzz-indexer-xml.c`, gains seeds of the mode.
5. **The rebuild.** The reader's events go through the allow-list (below) into a tree of Axis's own: a node is a tag number from Axis's table, a few attributes with values that Axis wrote, text, and children. The ids and links are collected. GLib only, in the fuzz library: `src/import/axis-book-chapter.c`, with the fuzz target `tests/fuzz/fuzz-book-chapter.c`, which asserts that every element and attribute of the output is in the allow-list and every address is of a form that Axis makes.
6. **The pages** are cut (below).
7. **The page.** The nodes of page p become htmx-glib nodes, each made by `htmx_node_new()` with a tag name that is a constant of Axis's table, its text set as text (which htmx-glib escapes), and its attributes set from Axis's values. No string of a book's is ever placed in HTML as markup.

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

**Content rules**, so that the browser's HTML parser builds the tree that Axis made: a block element inside a `p` makes that `p` a `div`; an `a` inside an `a` is unwrapped; an `li` outside `ul` or `ol`, and a `dt` or `dd` outside `dl`, becomes a `div`; table parts out of place are unwrapped, and a `tr` directly in a `table` is put in a `tbody`; text directly in `table`, `thead`, `tbody`, `tfoot` or `tr` is dropped when it is white space and otherwise kept in a `p` after the table; elements nested deeper than 32 are unwrapped. The kept set has no element whose content HTML reads as raw text (such as `script`, `style`, `textarea`, `title` or `noembed`) and no foreign content (`svg`, `math`), and every text and value is escaped, so the browser's reading of the page can move text but never make an element.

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
| `td`, `th` | `colspan`, `rowspan` | Whole numbers from 1 to 100. |
| `th` | `scope` | `row`, `col`, `rowgroup` or `colgroup`. |
| `ol` | `start`, `reversed`, `type` | A whole number within a million either side of 0; present or not; `1`, `a`, `A`, `i` or `I`. |
| `li` | `value` | A whole number within a million either side of 0. |
| `abbr` | `title` | Text, at most 200 characters. |
| `bdo` | `dir` | `ltr` or `rtl`; a `bdo` without one is unwrapped. |

Among those dropped: `style`, `class`, `name`, every `on...` event attribute, every `hx-...` and `data-...` attribute (so `data-hx-...` too), `sse-...` and `ws-...`, `xml:base`, `epub:type`, `role` and `aria-...`, `srcset`, `usemap`, `ismap`, `target`, `rel`, `download`, `ping`, `cite`, `longdesc`, `background`, `poster` and every `xlink:` attribute.

**The container.** The content sits in `<article class="book-text" hx-disable lang="<the book's language>">`, with Axis's own Previous, Contents and Next outside it, above and below. htmx processes nothing under `hx-disable`. That is a second wall behind the allow-list, which matters because the page's `body` carries the session's token for htmx's requests (`hx-headers`): an htmx attribute of a book's, were one ever to pass, could otherwise send a request with that token.

**Ids.** An id is kept as `bk-N`, with N its number in the order of the chapter, from 1 to 10,000. Ids past that are dropped, and a second element with an id already seen gets none. No id that a book writes reaches the page, so a book cannot take an id that Axis's pages or htmx use, and with `name` dropped it cannot shadow a part of the page's document.

**Addresses.** Every address in a page is one that Axis makes, from numbers and a percent-encoded fragment. A book's `href` or `src` is read so:

1. It is split at its first `#`. A query (`?`), a scheme (letters, then `:`), or a start of `//` makes it an address outside the book. A path that starts with `/` is refused.
2. The path is percent-decoded (valid UTF-8 only), resolved against the folder of the document that holds it (`.` dropped; `..` takes off one folder and is refused above the top; an empty segment refused), at most 1,024 bytes, and looked up among the manifest's items by exact entry name.
3. **A link** to an item of the spine becomes `/books/<id>/read/<n>`, with `?to=` and the fragment percent-encoded when it has one. A link to an id of the same chapter becomes `/books/<id>/read/<n>/<p>#bk-N`, or `#bk-N` on the same page. A link to an item that is not in the spine, or to nothing, is no link, and its text stays.
4. **`?to=`:** the chapter's handler finds the page that holds that id and answers 303 there, with `#bk-N`. An id it does not find leads to the first page.
5. **An address outside the book**, `http` or `https`, is no link: its text stays, followed by the address as plain text in brackets, at most 200 characters, so that a person can copy it. Any other scheme (`javascript:`, `data:`, `vbscript:`, `file:`, `mailto:`, `blob:` and the rest) is no link, its text stays, and no address is shown.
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
| Images | 100 a page | Later images give their `alt` or the placeholder. |
| A page's text | 64 KiB, cut at the edges of blocks | The next page. |
| Pages of a chapter | 200 | The rest is not shown, and the last page says so. |
| Text kept from attributes | `alt` 500 characters, `title` 200 | Cut. |
| The contents | 2,000 entries, 6 levels, 300 characters a label | The rest is dropped; deeper entries are shown at the sixth level. |

### Pages of a chapter

The blocks of a chapter are the children of `body` in the rebuilt tree. While `body` holds one element only, a `div`, with no text beside it, that `div` is opened and its children are the blocks. A page ends after the block that brings its text to 64 KiB or more. A `div` whose own text is more than 64 KiB is opened too, and its children are taken as blocks in its place. A table, a list or another block of more than 256 KiB of text is cut at that amount, and the page says that the rest is in the book's file. The cut is the same for the same file every time, so a page's number is a place. An id's page is known once the chapter is cut, which is how `?to=` and the links within a chapter find it. Next goes to the next page of the chapter, then to the first page of the next linear item of the spine; Previous goes back the same way.

### Images

The image route reads item m of the manifest of the book's file f:

- Its entry is at most 10 MiB inflated and 16 MiB packed.
- Its first bytes must be those of JPEG (`FF D8 FF`), PNG (its eight-byte signature), GIF (`GIF87a` or `GIF89a`) or WebP (`RIFF`, then `WEBP` at byte 8). Anything else, SVG and HTML and a script named `.jpg` included, is the answer of an address that does not exist.
- Its width and height, read from its header, are at most 10,000 pixels a side and 40 million pixels in all: JPEG's frame header, found by walking its segments within 1 MiB and 200 segments; PNG's IHDR; GIF's screen descriptor; WebP's VP8, VP8L or VP8X header. A header that cannot be read is refused. This is a small reader of its own, `src/import/axis-book-image.c`, with the fuzz target `tests/fuzz/fuzz-book-image.c`; it keeps a picture made to exhaust a browser's decoder off the person's screen.
- The answer has the type that its first bytes show (never the manifest's), `X-Content-Type-Options: nosniff`, `Content-Disposition: inline`, the security headers of every answer, a second `Content-Security-Policy: default-src 'none'; sandbox`, and `Cache-Control: private, max-age=86400`, since the address names the file and so never changes.

No image is written to a disk, converted, resized or encoded again.

### Styles, fonts and embedded objects

- **Styles.** `style` elements, `link` elements, and `style` and `class` attributes are dropped, and the book's CSS entries are never read or served. The page is styled by `data/web/axis.css` and the themes: the content's width, line height and spacing; images no wider than the content; a table in a box that scrolls sideways; `pre` that wraps; long words that break. Nothing of a book styles the page, and nothing of the page's style changes for a book.
- **Fonts** are never served. `@font-face` is CSS, which is dropped, and the obfuscated fonts of `encryption.xml` stay in the file.
- **Embedded objects** (`iframe`, `frame`, `object`, `embed`, `applet`, `audio`, `video`, `canvas`, `math`, and `svg` but the cover form) are dropped with their content, and a placeholder is in their place. Forms and their fields go, and a form's labels and text stay.
- **Scripts** (`script`, `noscript`, `template`, and every event attribute) are dropped. EPUB 3's scripted content never runs.

### The table of contents

The contents page reads, in this order: the navigation document's `nav` whose `epub:type` is `toc`, with its nested `ol`, `li`, `a` and `span`; else the NCX's `navMap`, with its nested `navPoint`s, each with `navLabel/text` and `content src`; else the spine in order, each item named "Part N". Both are read by the XHTML mode of the reader, within the bounds of a chapter and of the contents. Each entry's target is resolved as a link is: an item of the spine gives `/books/<id>/read/<n>`, with `?to=` for a fragment, and anything else is shown as text with no link. A label is text only. The contents also say when the book is laid out page by page (`rendition:layout` is `pre-paginated`): "This book is laid out page by page, such as a picture book. Axis shows its text and pictures in one column, and it may read better downloaded." The fuzz target `tests/fuzz/fuzz-book-contents.c` reads both forms.

### The place kept

A row of `book_place` for each person and book: the person, the book, the book's file, the item of the spine (n) and the page (p), and when. Each chapter page that answers 200 writes it when it changed, so the place is kept with no script and no button; a `?to=` redirect writes nothing. The book's page offers "Continue reading" at that page, or "Start reading" at the first linear item of the spine when there is no place. A place in a file that is no longer the book's, or at a chapter or page that no longer exists, gives "Start reading", and the contents say that the place was in another file of the book. Only that person sees their place: no page lists another person's, administrators' included. Removing a person removes their places, and removing a book removes its places. It is in the migration `books_in_hand`.

### What a book that cannot be shown safely gives instead

- **PDF: Download only.** Showing it in a page would need either the browser's own PDF viewer, on a file served from Axis's origin, whose handling of a PDF's own scripts and forms differs from one browser to another, or a PDF renderer inside the daemon, which is a large parser of hostile input. Neither is in 2b. The book's page says: "This book is a PDF. Download it to read it."
- **MOBI, AZW and AZW3: Download only.** Their text is compressed in formats of their own (PalmDOC, and HUFF/CDIC), and AZW3 holds KF8's parts; reading them needs a new decoder of hostile input. The page says so in the same way.
- **An EPUB that is locked or cannot be read as a whole:** the read page says why in one sentence, and offers Download to a person who may download.
- **A chapter that cannot be read:** "Axis cannot show this chapter: <the reason>.", with Previous, Contents, Next and Download.
- **An element that is not shown:** its `alt` text, or its placeholder.
- **A book laid out page by page:** shown in one column, with the note.

**Download** (`GET /books/<id>/file`) goes through the file handler with byte ranges of the file preview (`src/web/axis-web-preview.c`): the file is streamed through the volume guard, with the type of its format (`application/epub+zip` for EPUB and KEPUB, `application/pdf`, and `application/x-mobipocket-ebook` for the MOBI family), `Content-Disposition: attachment` with the ASCII name and the UTF-8 name made as for a message (section 6c), `nosniff`, `Cache-Control: no-store`, and the second, sandboxing policy. A book's file is never served inline.

### The security headers

Every page of the reader carries the headers of every page, with `AXIS_WEB_CSP` (`default-src 'self'; media-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'`) unchanged: no inline script or style, and nothing from another host. The reader adds no exception, hash or nonce. The answers of the image route and of Download carry a second policy as well, `default-src 'none'; sandbox`, which only narrows the first: a browser applies both. Why: `default-src 'self'` lets a page load a script or a stylesheet from Axis's own origin, so an answer of Axis that served a book's bytes as a script, a stylesheet or a page would be a way in. No route does: a book's bytes leave Axis only as an image whose type its first bytes proved, or as the file, an attachment of a book's type; always with `nosniff`; and an answer opened by itself as a page is sandboxed.

### Load

Each page is made for its request, on a thread, as the pages' deferred answers are; at most two at once in the daemon. A third waits up to 10 seconds, then gets 503: "Axis is busy showing other pages. Try again in a moment." At most four images are read at once. Nothing is cached on a disk, and a chapter is read again for each of its pages. The SHA-256 of the file is not taken for each page, which would read the whole file each time; the file is read as hostile every time instead.

### Threats and how each is met

| Threat | How it is met |
|---|---|
| Script in a chapter: `script`, an event attribute, a `javascript:` link, script in SVG, `iframe srcdoc`, `object data`, `embed`, `base`, `meta` refresh, a form's `action`. | The rebuild keeps none of these: elements from Axis's table, attributes from its list, addresses that it makes. The policy forbids inline script, besides. |
| An htmx attribute that sends a request with the session's token, which the page's `body` carries. | No `hx-...`, `data-...` or `sse-...` attribute is kept, and the content sits under `hx-disable`. |
| A book's id taking an id of Axis's (which htmx swaps target), or a `name` shadowing part of the page's document. | Ids rewritten as `bk-N`; `name` dropped. |
| A book that looks like Axis's interface, covers it, or asks for a password. | No `style` or `class`, no forms or fields, no outside links that can be clicked; the content in a framed `article` with Axis's own navigation outside it. |
| Loading from another host: a tracking image, a font, a stylesheet. | Images rewritten to Axis's address or not shown; CSS and fonts dropped; `default-src 'self'` besides. |
| A book's bytes served from Axis's origin as a script, a stylesheet or a page. | Only checked images and attachments of a book's type, with `nosniff` and a sandbox policy; SVG never served. |
| A path out of the book: `..`, an absolute path, an encoded `%2e%2e`. | References resolved by Axis and refused above the top; looked up in the manifest only; ZIP names checked by the reader; the image route takes numbers, never a path. |
| An XML attack: an internal DTD, entity expansion, an external entity. | The XHTML mode takes a declaration with no internal subset only, and named references from a fixed table; the reader does no I/O. |
| A ZIP bomb, a huge or deep chapter, a chapter of countless elements. | The bounds of the container and of a chapter; a page made on a thread, two at once. |
| An image made to exhaust the browser. | Its size and its dimensions checked from its header. |
| The browser reading Axis's markup otherwise than Axis wrote it. | No raw-text or foreign elements kept; every text and value escaped; HTML's content rules enforced by the rebuild. |
| Another person's place, a book of another id, a book handed over, the module off. | Each route checks the module, the person's right, the book, its file and its folder; the place is keyed to the person. |
| Many pages asked at once. | Two renders at once, then a wait of 10 seconds, then 503. |
| What a person reads leaking to another host. | Nothing loads from another host; `Referrer-Policy: same-origin`. |
| A filed file replaced on disk by a hostile one. | Every page reads the file as hostile, with the same bounds and the same rebuild. |

### Tests

Test programs: `tests/test-book-read.c` (the container, the XHTML mode, the rebuild, the pages, the contents and the image header reader, no database), `tests/test-web-books.c` (the routes, the headers, the rights, the place), and the fuzz targets named above.

- `/book-read/chapter/script-and-style`: `script`, `style`, `noscript`, `template`, `on...` attributes, `style` and `class` leave nothing on the page but the book's text.
- `/book-read/chapter/addresses`: `javascript:`, `data:`, `vbscript:`, `file:`, `//` and `http` addresses make no link and no image; an outside link's address is shown as text.
- `/book-read/chapter/htmx-and-ids`: `hx-...`, `data-hx-...`, `sse-...` and `name` are gone, ids are `bk-N`, and the content is under `hx-disable`.
- `/book-read/chapter/doctype-entities`: A chapter with `<!DOCTYPE html>` or XHTML 1.1's declaration is shown, and its named references are read; one with an internal subset, or a name not in the table, is not shown and says why.
- `/book-read/chapter/objects`: `iframe`, `object`, `embed`, `audio`, `video`, `canvas`, `math`, a form and its fields give placeholders or their text; the SVG cover form gives its image.
- `/book-read/chapter/content-rules`: A block in a `p`, an `a` in an `a`, a stray `li`, and text in a `tr` give a tree that HTML reads as Axis wrote it.
- `/book-read/chapter/links-inside`: A link to another chapter, to an id on another page of this chapter, and to an id in another chapter reach the right page and place.
- `/book-read/chapter/bounds-and-pages`: A chapter past 8 MiB, 100,000 elements or a nesting of 64 is not shown, and one at the bounds is; a chapter of 300 KiB of text is cut into the same pages every time.
- `/book-read/image/checked`: An image is served only with JPEG, PNG, GIF or WebP first bytes, within its size and dimensions, with its proved type, `nosniff` and the sandbox policy; an SVG, a script named `.jpg`, an item not in the manifest, and the number of another file give 404.
- `/book-read/contents`: The navigation document, else the NCX, else the spine, within their bounds, with targets outside the spine as text.
- `/web/books/read-place`: The place is kept for each person, never shown to another, and starts again when the book's file changed.
- `/web/books/read-rights`: An administrator, a user with and without the switch, a requester, the module off, a book handed over, and the image route with another book's file number.
- `/web/books/read-not-epub`: A PDF, a MOBI and an AZW3 offer Download and no Read; a chapter that cannot be shown says why and offers Download.
- `/web/books/read-csp`: Every reader page carries `AXIS_WEB_CSP` unchanged; the image and file answers carry the sandbox policy too.
- `/web/books/read-busy`: A third render at once waits, and past 10 seconds answers 503.
- `/web/books/download`: Download is an attachment with the safe file names, the type of its format, `nosniff` and the sandbox policy, streamed through the volume guard.

### Left out

The book's own CSS, even read and limited to its content; its fonts; MathML and SVG drawings; sound and video; laying out a fixed-layout book as pages; reading a PDF or a MOBI-family file in the browser; highlights, notes and bookmarks beyond the one place; searching inside a book; a choice of type size or typeface beyond the themes; reading offline; OPDS; Kobo and KOReader sync; reading in the request portal; and pages cut to the size of a screen.

### Open questions for the owner

- **B1. The book's own CSS.** Recommended: dropped entirely, as designed. A later change could read a small, safe part of it (such as alignment and italics), served as a stylesheet of Axis's own; that is a CSS parser of hostile input, and is not in 2b.
- **B2. Who may read.** Recommended: the switch of question A4.
- **B3. The size of a page.** Recommended: 64 KiB of text. A chapter of ordinary length is then one page, read by scrolling, and only long chapters are cut.
- **B4. Keeping the place.** Recommended: written when a page is opened, with no button. The other way, a "Keep my place" button, would keep a place that a person only glanced at off the record, at the cost of a press on every page.
- **B5. Links outside the book.** Recommended: their text, with the address shown as text to copy, and no link.
- **B6. Images' dimensions.** Recommended: checked from their headers, with the small reader and its fuzz target, as designed.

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
| Sending books | `/books/sending` | Stage 2b: the way of sending books to devices and its settings, the device addresses that wait for approval and those decided, and the day's sends. For administrators (section 6c). |
| Book sources | `/books/sources` | Stage 6: the installed direct sources, with their terms, hosts, limits, use, quota and switch, and where to get a key; from stage 6b, the IRC source with its network, channel, nickname and the state of its connection. For administrators. |

Library folders of the kind Books get the hand-over choice on their page, under Library, with what each kind means (section 6, step 0). Stage 3 adds the third kind, a Calibre library that Axis only reads, and the field of an ingest folder that names its Calibre library.

Stage 2b adds a book's chapter pages (`/books/<id>/read`, with the page in the address) and its images (section 6d), its file (`/books/<id>/file`), Sending books, each person's device addresses on their account page, and "Send to <device> when it arrives" on a book's page and on a follow's (section 6c).

## 9. Notices

Each names its one book, folder or source and links to the page where it is acted on:

- A book that needs attention (nothing acceptable after its searches, an import blocked, a file locked by DRM): the book's page.
- A hand-over not taken within `books.handover_wait` (one hour): the book's page, which offers to take the file back.
- Hardcover not signed in while books need it, its sign-in refused, its answers not readable, or the day's budget spent: the Book details page.
- A direct source that answers with a browser challenge, refuses its key (Anna's Archive's 403), reached its daily limit or its quota, or whose host does not answer as the source does: the source's row on Book sources.
- The IRC source's connection down for an hour: its row on Book sources.
- A followed series or author whose refresh failed three times in a row: its page.
- Stage 2b: a book whose last send to a device failed or is not known: the book's page. The mail server that refused Axis's sign-in or its certificate, or the Gmail sign-in lost: Sending books (section 6c).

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
| 2b | `books_in_hand` | As the designs decide (sections 6c and 6d): `book_device` (each person's device addresses and their approval), `book_send`, `book_send_wish` (for a book; stages 4 and 5 add a follow), `book_place`, `app_user.books_in_hand` (question A4), the new kinds of `book_event`, and, only if the Gmail sign-in is built, `book_mail_signin`. |
| 3 | `books_identify` | The kind `book` where identification's tables check a kind; the third kind of Books folder (a Calibre library that Axis only reads) in `book_root` (since stage 2, a third value of `library_root.mode`), and the Calibre library that an ingest folder names. |
| 4 | `books_series` | `book_follow` (the series tables came in 1a). |
| 5 | None expected | The author mode is a column `book_follow` has from stage 4. |
| 6 | `books_sources` | `book_source` (with its host, its quota last read and when), `book_source_use`; the protocol `direct` in the checks of `download.protocol`, `import.protocol`, `book_grab` and `book_candidate`. |
| 6b | `books_irc` | Expected: the IRC source's requests (a search or a file, the bot asked, the name, the size expected, when asked, when offered, the bytes received, the tries). Its design pass decides. |
| 7 | `books_requests` | The kind `book` and `book_id` on `request`; the switch and the limit for books on `app_user`. |

Each is made with `make new-migration`, and each new foreign key gets its index.

## Stages

Each stage stands alone, ends in something the owner can use on their own system, and adds its guide page and its known limits. The rows are in the order of the work that the owner accepted on 2026-12-15: 1b, 1c, 2, 2b, 3, 4, 5, 6 (Library Genesis and the download for members first), 6b (IRC, with its own design pass), 7. Stage 1a is built. The "Review" column says which stages someone who did not write them reviews before they are merged: 1a, 1c, 2, 2b (design and code), 3, 6, 6b (design and code) and 7.

| Stage | What the owner can do at its end | Pull requests | Review |
|---|---|---|---|
| 1 | Add a book by search, have it found on Usenet or a torrent indexer, downloaded, checked and filed as Author/Title. | Three. 1a: the module, the kind `book`, the two providers and the Hardcover sign-in, the Add form, the book's page, the list and Wanted (nothing searched yet: a list of wanted books). 1b: the name reader, the book search at the indexers, the format profiles, the search, the grab and the follow-up. 1c: the file readers, the import, the notices, the events for plugins, the guide page. | 1a keeps a provider's token and 1c writes into a library: each is reviewed by someone who did not write it. |
| 2 | Have the book handed to Calibre-Web-Automated instead, with the folder's form saying which kind of folder it is. | One. | Writes into an ingest folder: reviewed. |
| 2b | Download a book, send it to a Kindle by SMTP or Gmail as a repaired copy, have it sent when it arrives, and read it in the browser. | Three: the design passes first (the mail client with the repair, the reader), then one for Download and Send to Kindle, and one for the reader. | Axis's first mail client and first reader: each design reviewed before code, and each pull request reviewed, by someone who did not write it. |
| 3 | See the books already in a Books folder, loose or filed, or in a Calibre library, and not download them again; see two files of one work on Duplicates. | One or two. | Reads another application's library and parses its files, and removes a duplicate at a person's word: reviewed. |
| 4 | Follow a series. | One. | |
| 5 | Follow an author. | One. | |
| 6 | Search and fetch from Library Genesis and through Anna's Archive's download for members, then from Project Gutenberg and Standard Ebooks. | Three: the definition format, its engine and the built-in client with made-up sources; then the Book sources page with Library Genesis and the download for members, after the one request with the owner's key; then Project Gutenberg and Standard Ebooks. | Fetches from the internet, holds a member's key and writes files: reviewed. |
| 6b | Search IRC and receive books from its bots. | Two: the design pass first, then the IRC source. | A new protocol, a standing connection and files from strangers: the design reviewed before code, and the pull request reviewed, by someone who did not write it. |
| 7 | Let others ask for a book, in Axis and in the portal. | One or two. | Touches the portal API: reviewed. |

The order is the recommendation of "Decisions for the owner", question 4, with stage 2b, which the owner added on 2026-12-15, right after stage 2, and stage 6b, which the owner added the same day, right after stage 6. Stage 2b needs stage 1c, which files books and reads EPUB files; its Download for household members comes with stage 7. Stages 4 and 5 need only stage 1; stage 6 needs only stage 1; stage 6b needs stage 6's built-in client and Book sources page; stage 3 needs stage 2 for its part on the library application. "Send when it arrives" comes for a book in stage 2b, and for a followed series or author in stages 4 and 5, which bring the follows.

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
- **Parsing hostile files in the daemon.** The book readers run inside `axisd`, as the DVD information reader does, not in a sandboxed helper as ffprobe does. A ZIP bomb, an entity in XML, a ZIP entry with `..` in its path, and a MOBI header that points outside the file must each fail within bounds. Each format has a fuzz target, and the review of stage 1 tries them. If the review finds the bounds not enough, the readers move into a helper run in the sandbox.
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

## Believed and not confirmed

- That Hardcover's device authorization grant works for an application with no address of its own to return to, and that its tokens can be refreshed by a daemon for six months, rotating on every use, as its documentation says.
- That Hardcover's terms allow a private installation to keep what it read for as long as it is used (they say nothing of caching), and that showing a book's details in the request portal to the people of a household is not a "public site".
- That Open Library gives covers by cover id without a limit, and keeps to its published rate for a User-Agent with a contact.
- That every cover Hardcover gives is on `assets.hardcover.app`, served whole and within 4 MiB (item 12 of `axis-meta-hardcover-assumed.h`), and that a search of `author_names` sorted by `users_count` lists an author's works most read first (item 9).
- For stage 2b: Amazon's limits for a personal document sent by mail (50 MB for an e-mail), which formats it takes by mail (EPUB is believed to be taken and converted by Amazon, PDF taken as it is, MOBI no longer, and AZW3 not), that mail from an address that is not on the approved-sender list is dropped and that the list is the only check on the sender, that a refusal is reported by mail to the address the document came from, that "convert" in a subject asks Amazon to convert a PDF, that a Kindle's address ends in `@kindle.com` (with other domains for some stores), and the names of its pages ("Manage Your Content and Devices", "Preferences", "Personal Document Settings", "Approved Personal Document E-mail List"). Amazon's help page could not be read on 2026-12-15, and the design pass of 2026-12-16 contacted no outside service. A person reads Amazon's help page in the build's pull request, and one send to a test Kindle address from an address that is not on the list settles the sender.
- For stage 2b: that the four faults named in section 6b are the ones for which Amazon refuses an EPUB, that a link to a body's id is refused in a chapter as in the contents, and that a copy repaired of them is taken. A made-up EPUB with each fault, sent to a test Kindle address as it is and repaired, settles it before code (section 6c).
- For stage 2b, about Google: that an app password needs 2-Step Verification on and is not offered under Advanced Protection or where a work or school administrator forbids it; the port of Gmail's SMTP server for each kind of TLS; that a consumer Gmail account sends at most about 500 messages a day and takes 25 MB of attachments, and the Gmail API's media upload 35 MB; that the out-of-band flow is retired; that a Desktop app client may redirect to `http://127.0.0.1` at any port and has a secret that Google does not treat as confidential; that a client "In production" and unverified gets refresh tokens that do not expire after 7 days, behind a warning screen and a cap of 100 users; that a Web application client needs an HTTPS redirect on a public domain; that `gmail.send` cannot read the account's address; that a password change revokes tokens with Gmail's scopes; that Google does not rotate its refresh tokens; that a 429 or a 503 with `Retry-After` means the message was not taken; that verification of a sensitive scope needs a privacy policy, a home page on a proved domain and a review; that a sign-in from a VPN's address may be questioned; and that OpenID Connect lets a client rely on TLS for an ID token from the token endpoint. A sign-in with a test Google account settles those the sign-in needs, before any code of it (section 6c).
- For stage 2b: that submission servers accept `EHLO [127.0.0.1]`.
- That indexers state `book-search` in their capabilities as Torznab 1.3 and Prowlarr write it; Newznab's own documentation does not list it.
- For stage 3: that Calibre-Web-Automated's way of adding a book writes its `metadata.opf` at once, and that the identifiers in it carry the ISBN when the book has one.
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

Stage 1 keeps a provider's token (1a) and writes into a library (1c), stages 2 and 6 write into an ingest folder or fetch files from the internet, stage 2b sends mail with a person's credentials, rewrites a copy of a book and shows a book's content in Axis's pages, stage 3 reads another application's library and removes a duplicate at a person's word, stage 6b takes files from strangers over a new protocol, and stage 7 changes the portal API, so each is reviewed by someone who did not write it before it is merged, and this section is updated with the reviewer and the findings. Stages 4 and 5 are not. The designs of stage 2b (section 6b) and of stage 6b (section 5) are also reviewed before their code is written. The review of 1a follows Hardcover's tokens from the sign-in to every request and every log line; the review of 1c tries the file readers with hostile files (a ZIP bomb, an entity in the package document, a path in a ZIP entry, a MOBI header that points outside the file); the review of stage 2 tries a crash at each step of the hand-over and an ingest folder that is a link; the review of stage 3 tries a `metadata.opf` with an entity or of 2 MiB, a library folder that is a link, and checks that no file named `metadata.db` is opened and nothing in the library changes; the review of stage 6 tries a definition that names another host, a redirect to a private address, a file larger than its limit, a source that answers with a challenge or as a parked host, and follows the member's key through every request and log line; the review of stage 6b tries an offer not asked for, from another nickname, of another size or after its window, a passive offer, an offer to a private address or a low port, a transfer longer than it said, a list that is a ZIP bomb, lines that are too long, a server that goes silent, a wrong certificate and the interface down.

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
