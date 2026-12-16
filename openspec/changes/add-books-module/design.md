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

Non-goals: audiobooks, comics and magazines; converting a book's format; editing a file's metadata; writing to a Calibre library except through its ingest folder; IRC, Soulseek and any protocol but HTTPS for direct sources; Discover lists for books; requests for a series or an author.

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
| 10 | A direct source is a definition read as data, with its terms, its limits, the hosts it may reach and whether it permits automated clients. Each is off until an administrator switches it on, and Axis fetches through a built-in client like the YouTube kind. | Owner's decision 2b, the precedent of site definitions and of the YouTube downloader, and the terms of the sites (see "Direct sources"). |
| 11 | Following a series adds its main books (whole-number positions) by default; following an author with "all books" shows a list to review before anything is added. | Readarr took a whole bibliography when one book or one author was added, and monitored again what a person had stopped (see "What Readarr teaches"). Owner's question 6. |
| 12 | One file of a book is the norm. A second format is kept only by a person's choice, and the Duplicates page lists it. | The project's rule of one copy. |
| 13 | No conversion by Axis. | The project's rule of safe-only conversions; Calibre-Web-Automated converts after the hand-over when it is set to. |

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
| Downloads | The protocol is Usenet, torrent or YouTube (`src/download/axis-download-model.h`); a built-in kind must be YouTube (`axis_downloads_add_kind()`), and an address is sent only for YouTube (`axis-download-send.c`); the checks of `download.protocol`, `import.protocol`, `movie_grab` and `series_grab` list those protocols (`0072`, `0024`, `0092`); YouTube's own folder is special in the follow-up and the import (`axis-acquire-follow.c`, `axis-import-run.c`). The category at a client is one for Axis, not one per module (`0019_downloads.sql`); a download already records the module that asked. | The protocol `direct` and a second built-in kind; a built-in kind's own folder as a property of the kind, not a YouTube branch. No category of its own is needed. | 6 |
| Import | An import is a film's when its owner gives no `match` (`film_run()`, `axis-import-run.c`), and its folder must be of the kind Movies or TV; only files of the kind video become candidates (about twelve places, such as `axis-import-decide.c`, `axis-import-walk.c`, `axis-import-assign.c`); a file is probed, its runtime judged, a small one taken for a sample; `import_file.kind` and `import_file.role` are checked to video kinds (`0024_import.sql`); names are `Title (Year) {tmdb-N}`; Duplicates needs a probe and a running time (`axis-import-duplicates.c`). | The owner says which file kinds it takes, its folder kind, its names and its own check of a file (the book reader); no probe, no runtime, no sample rule; `book` in the kind and role checks; duplicates of a work by format, without a probe. | 1c, 2, 3 |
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
| `book_source` | Stage 6: an installed direct source: its definition, on or off, who switched it on and when, its settings (a member key when the definition takes one), its limits as set, its last refusal and why. |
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

**What Axis does with that.** IRC is not HTTPS and is out of scope. Lending gives files with DRM, which the import refuses. What is left is a definition, read as data, that says for one source:

- its name, its kind (public domain, members' API, other), the address of its terms and what they say of automated clients (permitted, permitted by a stated route, not stated, not permitted);
- the hosts it may reach, HTTPS only;
- whether it takes a key, which is then a secret setting of the source, sent only to its hosts;
- how it is searched: a request template with the title, the author and the ISBN, and the reading of the answer (JSON, OPDS or HTML, with the selectors of the site definitions' engine), each result giving a title, authors, a year, a language, a format, a size and, where the source gives one, a checksum;
- how a file is fetched: one or more requests, each to a listed host, the last answering the file;
- its limits: searches and fetches a minute and a day, the wait between two requests.

The engine of site definitions (`src/indexer/def/`) already reads YAML within bounds, selects in HTML and JSON, refuses a host outside its site and tells a browser challenge by what only a challenge has. A direct source reuses it for the search, and adds the fetch steps.

**The built-in client.** A release of a direct source has the protocol `direct`, and its fetch is a download of a second built-in client kind, as the YouTube kind is today: no address and no secret of its own, one client that Axis makes, the file written into the work area of the downloads folder's volume under a temporary name, checked (size, first bytes, the stated checksum), and then handed to the import as a completed download. Every request goes through `src/core/axis-http.c` under the outbound binding.

**Off until switched on.** Every source is off until an administrator switches it on on Book sources, which shows its terms and what they say of automated clients, and says that the terms and the law are theirs to answer for, as the YouTube downloader does. A source whose terms do not permit automated clients needs a second confirmation that names it. Axis never solves a browser challenge or a captcha and never embeds a browser: a source that answers with a challenge rests for an hour and is a notice. With that rule, of the shadow libraries above only Anna's Archive's members' API could be used.

**Which definitions the project ships** is owner's question 3. Until it is answered, the design assumes that the repository holds the definition format, its engine and its tests with made-up sources, and no definition that names a real site's address.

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

- **Device addresses for each person.** On their own account page, each person keeps the addresses of their devices, each with a name ("Kitchen tablet"). A person sends only to their own addresses; an administrator does not see another person's.
- **Both ways of sending from the start**, chosen by an administrator under Books settings:
  - **An SMTP server**: server, port, user, and a password kept as a secret setting (never on a page, in a log line or in a job). TLS is required (implicit TLS or STARTTLS) and its certificate checked; a server that offers no TLS is refused.
  - **A Gmail sign-in**: Google's OAuth for sending mail, with the refresh token a secret setting, the access token in memory only, and the client set up as the Hardcover one was: the project registers one client with Google and ships its id, and a setting overrides it.
- **What was read about Gmail on 2026-12-15**, for the design pass. Google's device authorization grant, the one the Hardcover sign-in uses, allows only the sign-in, Drive and YouTube scopes, not Gmail's. So the Gmail sign-in needs another grant, and the design pass chooses it. The scope `gmail.send` is "sensitive", and Google gives a client in "Testing" publishing status refresh tokens that expire after 7 days, so the project's client needs Google's verification before administrators can rely on it. Gmail's scope for full access to the mailbox, which SMTP with OAuth would need, is "restricted", so the plan is to send through the Gmail API with `gmail.send`, not through Gmail's SMTP. Google keeps at most 100 refresh tokens for each account and client, and drops the oldest without a warning.
- **Limits.** Before a send, Axis checks the file against the smaller of the two limits: the mail service's and Amazon's for a personal document. A file over it is not sent, and the page says why. Axis converts nothing: a book only in a format that Amazon does not take by mail is not offered for sending. Amazon's limits and formats are believed and not confirmed, and the design pass confirms them.
- **The approved sender.** Amazon delivers mail only from an address on the person's "Approved Personal Document E-mail List". The page where a person adds a device address shows the address Axis sends from, and says to add it at Amazon first.
- **Recorded.** Each send is an event of the book: who sent it, when, to which named device (not the address), and the result. Sends are limited for each person and day.

**Reading in the browser.**

- **Plain chapter pages**, made on the server from an EPUB that Axis keeps, through the bounded EPUB reader of stage 1c: its spine gives the chapters, and a long chapter is split into pages of a bounded size.
- **Sanitized to a strict allowlist.** Each chapter's XHTML is read with libxml2, without network access or entity expansion, and rebuilt from an allowlist of elements (paragraphs, headings, emphasis, lists, quotations, simple tables, line breaks, images and links within the book) and of attributes (a link's target and an image's source, both rewritten, and an image's alternative text). Everything else goes, its text kept where it has some: script, style, the book's own CSS, forms, frames, objects, SVG, event attributes, and links out of the book. The page is styled by Axis's own stylesheet and themes.
- **Images through Axis.** An image of the book is served by Axis from the EPUB, at an address under the book's page, for signed-in people only, after a check of its type (JPEG, PNG, GIF or WebP) and its size. Nothing of the book is served as it is.
- **The place kept for each person.** Axis keeps the last page each person opened, and the book's page offers "Continue reading".
- **No script and the content security policy unchanged.** Links between pages do the work, and htmx attributes of the library already shipped are allowed. The policy is not loosened for the reader.
- EPUB only. A MOBI, AZW3 or PDF file is offered for Download and not read in the browser.

**Out of scope for now: OPDS.** An OPDS catalogue served by Axis, for reading applications to browse and download from, was offered with this stage and not chosen. (Stage 3 reads Calibre-Web's OPDS catalogue; that is a different thing.)

**Why the design passes and the reviews.** The mail client holds a person's mail credentials, or a Google sign-in with a sensitive scope, and sends traffic that is not HTTP, which must keep to the outbound binding as HTTP does. The reader puts a book's own content, which can be hostile, inside Axis's pages under Axis's own origin: its allowlist is a security boundary. The review of the mail client follows the password and the refresh token through every request and log line, and tries a server that offers no TLS or a wrong certificate. The review of the reader tries a book with script, event attributes, `javascript:` and data addresses, CSS, SVG, external images, entities, a path with `..` in it, and a chapter that is too large.

## 7. Books already on disk (stage 3)

Identification learns books. In a Books folder that Axis keeps, each book file is read from inside as the import reads it, and matched to a work by its ISBN first (an edition the provider knows), then by its title and authors, then by its folder's names (`Author/Title`). A match by ISBN, or by title and authors that only one work fits, is sure and linked; the rest wait for a person on the Identify page, with what the file says. Nothing on disk is changed.

**What the library application holds.** When books are handed over, they live in Calibre's library, which Calibre-Web-Automated keeps, and Axis must not hand over a book that is already there (its default for a duplicate is a new record). Three ways are open, and owner's question 5 chooses:

- **Calibre-Web's OPDS catalogue** (recommended): Calibre-Web, which Calibre-Web-Automated is built on, serves its library as an OPDS feed behind its login. Axis would read it with an account the person makes for it, which can only read, page by page within a bound, and match each entry by its identifiers, title and authors as identification does. Axis writes nothing there. That the feed gives identifiers such as ISBNs is believed, not confirmed.
- **The library's `metadata.opf` files**: Calibre writes one beside each book, with its identifiers and its series. Axis would read them from the library's folder, mounted read-only. Whether Calibre-Web-Automated's way of adding books writes them at once is not confirmed.
- **Calibre's database**, `metadata.db`: SQLite, written by another process while Axis reads it, and a library that Axis does not link today. Not recommended.

A work found there is In library with the evidence, is not searched for, and a hand-over taken for it is confirmed as imported.

## 8. Pages

Named plainly, under Media, Books:

| Page | Address | What it shows |
|---|---|---|
| All | `/books` | Every managed book, with its cover, author, series and position, and state; filters for state, author and series; three views as the other lists. |
| Wanted | `/books/wanted` | Wanted books and books that need attention, each with why. |
| Series | `/books/series` | Followed series, each with its books in order and their states (stage 4). |
| Authors | `/books/authors` | Followed authors, with their mode and their books (stage 5). |
| History | `/books/history` | What Axis did for books: added, searched, grabbed, imported, handed over, blocked. |
| A book | `/books/<id>` | The cover, the authors, each series with the position, the state and why, the file or the hand-over, the editions that matched, the last search's releases with their verdicts, Search now, Search by hand, and the settings card (profile, folder, monitored). |
| Add a book | `/books/add` | Search by title, author or ISBN, and the results; also reached from the search box in the header, whose results get a Books tab. |
| Format profiles | `/books/profiles` | The format profiles, for administrators. |
| Book sources | `/books/sources` | Stage 6: the installed direct sources, with their terms, limits, use and switch, for administrators. |

Library folders of the kind Books get the hand-over choice on their page, under Library, with what each kind means (section 6, step 0).

Stage 2b adds a book's chapter pages (`/books/<id>/read`, with the page in the address), its file (`/books/<id>/file`), and each person's device addresses on their account page.

## 9. Notices

Each names its one book, folder or source and links to the page where it is acted on:

- A book that needs attention (nothing acceptable after its searches, an import blocked, a file locked by DRM): the book's page.
- A hand-over not taken within `books.handover_wait` (one hour): the book's page, which offers to take the file back.
- Hardcover not signed in while books need it, its sign-in refused, its answers not readable, or the day's budget spent: the Book details page.
- A direct source that answers with a browser challenge, refuses its key, or reached its daily limit: the source's row on Book sources.
- A followed series or author whose refresh failed three times in a row: its page.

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
| 2 | `books_handover` | `book_handover`; `book_root` (a Books folder's mode, keyed by the folder). |
| 2b | `books_in_hand` | Expected: each person's device addresses, the sends, and each person's place in a book. Its design pass decides. |
| 3 | `books_identify` | The kind `book` where identification's tables check a kind; the connection to the library application's catalogue for question 5. |
| 4 | `books_series` | `book_follow` (the series tables came in 1a). |
| 5 | None expected | The author mode is a column `book_follow` has from stage 4. |
| 6 | `books_sources` | `book_source`, `book_source_use`; the protocol `direct` in the checks of `download.protocol`, `import.protocol`, `book_grab` and `book_candidate`. |
| 7 | `books_requests` | The kind `book` and `book_id` on `request`; the switch and the limit for books on `app_user`. |

Each is made with `make new-migration`, and each new foreign key gets its index.

## Stages

Each stage stands alone, ends in something the owner can use on their own system, and adds its guide page and its known limits.

| Stage | What the owner can do at its end | Pull requests | Review |
|---|---|---|---|
| 1 | Add a book by search, have it found on Usenet or a torrent indexer, downloaded, checked and filed as Author/Title. | Three. 1a: the module, the kind `book`, the two providers and the Hardcover sign-in, the Add form, the book's page, the list and Wanted (nothing searched yet: a list of wanted books). 1b: the name reader, the book search at the indexers, the format profiles, the search, the grab and the follow-up. 1c: the file readers, the import, the notices, the events for plugins, the guide page. | 1a keeps a provider's token and 1c writes into a library: each is reviewed by someone who did not write it. |
| 2 | Have the book handed to Calibre-Web-Automated instead, with the folder's form saying which kind of folder it is. | One. | Writes into an ingest folder: reviewed. |
| 2b | Download a book, send it to a Kindle by SMTP or Gmail, and read it in the browser. | Three: the design passes first (the mail client, the reader), then one for Download and Send to Kindle, and one for the reader. | Axis's first mail client and first reader: each design reviewed before code, and each pull request reviewed, by someone who did not write it. |
| 3 | See the books already in a Books folder or in Calibre-Web-Automated's library, and not download them again. | One or two. | Reads only, but holds an account of another application: reviewed with question 5's answer. |
| 4 | Follow a series. | One. | |
| 5 | Follow an author. | One. | |
| 6 | Search and fetch from the direct sources the owner chose. | Two: the definition format, its engine and the built-in client with made-up sources; then the Book sources page and the definitions of question 3. | Fetches from the internet and writes files: reviewed. |
| 7 | Let others ask for a book, in Axis and in the portal. | One or two. | Touches the portal API: reviewed. |

The order is the recommendation of "Decisions for the owner", question 4, with stage 2b, which the owner added on 2026-12-15, right after stage 2. Stage 2b needs stage 1c, which files books and reads EPUB files; its Download for household members comes with stage 7. Stages 4 and 5 need only stage 1; stage 6 needs only stage 1; stage 3 needs stage 2 for its part on the library application.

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
- **Direct sources move.** Their addresses change, and imitations of such sites exist. Axis never looks for a new address, as for the built-in torrent sites, and a definition names its hosts.

## Believed and not confirmed

- That Hardcover's device authorization grant works for an application with no address of its own to return to, and that its tokens can be refreshed by a daemon for six months, rotating on every use, as its documentation says.
- That Hardcover's terms allow a private installation to keep what it read for as long as it is used (they say nothing of caching), and that showing a book's details in the request portal to the people of a household is not a "public site".
- That Open Library gives covers by cover id without a limit, and keeps to its published rate for a User-Agent with a contact.
- That every cover Hardcover gives is on `assets.hardcover.app`, served whole and within 4 MiB (item 12 of `axis-meta-hardcover-assumed.h`), and that a search of `author_names` sorted by `users_count` lists an author's works most read first (item 9).
- For stage 2b: Amazon's limits for a personal document sent by mail, which formats it takes by mail (EPUB is believed to be taken, and MOBI no longer), and that its approved-sender list is the only check on the sender. Amazon's help page could not be read on 2026-12-15; the design pass reads it.
- That indexers state `book-search` in their capabilities as Torznab 1.3 and Prowlarr write it; Newznab's own documentation does not list it.
- That Calibre-Web's OPDS feed is served by Calibre-Web-Automated with identifiers in its entries (stage 3).
- That Calibre-Web-Automated never takes a file whose name it has not seen moved in or closed after a write, so that a rename from the work area is seen as one whole file; its watcher reacts to `moved_to`, and its README warns only against downloading into the folder.
- That EPUB files with DRM carry `META-INF/rights.xml`, `META-INF/license.lcpl`, `META-INF/sinf.xml` or a non-font encryption in `META-INF/encryption.xml`, and that a MOBI's encryption field tells every locked MOBI and AZW3.
- The figures of the direct sources above, which change, and which for Library Genesis and Z-Library come partly from secondary pages.

## Sources

Every address read for this design is listed in the description of the pull request that proposed it, with what was read there. The repository's check of made-up values (`make check-made-up`) accepts only the hosts that Axis's code and documents must name, so the addresses are not repeated here; each stage that names a provider's or a source's host in code adds it to that check's list (`tests/tools/made_up.py`, `NAMED_HOSTS`). The documents read were: Hardcover's API documentation (Getting started, OAuth, the schemas of books and editions, the guides to a series' books and an author's books); Open Library's developer pages (API, search, books, authors, covers, licensing, dumps) and its issues on series; Google Books' API documentation and terms; Wikidata's licensing, WikiProject Books and its query service manual; BookBrainz's pages; ISBNdb's plans; Readarr's repository (its model, its metadata client, its parser and its tests) and the Servarr wiki's pages on Readarr; rreading-glasses' repository; the Newznab API documentation; the Torznab 1.3 specification; Prowlarr's categories and capabilities; nZEDb's categoriser; LazyLibrarian's matcher and filters; the openbooks project; Anna's Archive's FAQ, members' API and donation page; the Wikipedia articles on Anna's Archive, Library Genesis, Z-Library, Project Gutenberg and Feedbooks; Project Gutenberg's robot access policy, terms of use and offline catalogues; Standard Ebooks' feeds and bulk downloads; the Internet Archive's lending help and its post on Hachette v. Internet Archive; Shelfmark's README, configuration and environment variables; and Calibre-Web-Automated's README, schema, ingest processor, ingest service, wiki and web functions.

## Independent review

Stage 1 keeps a provider's token (1a) and writes into a library (1c), stages 2 and 6 write into an ingest folder or fetch files from the internet, stage 2b sends mail with a person's credentials and shows a book's content in Axis's pages, and stage 7 changes the portal API, so each is reviewed by someone who did not write it before it is merged, and this section is updated with the reviewer and the findings. Stage 2b's two designs are also reviewed before their code is written (section 6b). The review of 1a follows Hardcover's tokens from the sign-in to every request and every log line; the review of 1c tries the file readers with hostile files (a ZIP bomb, an entity in the package document, a path in a ZIP entry, a MOBI header that points outside the file); the review of stage 2 tries a crash at each step of the hand-over and an ingest folder that is a link; the review of stage 6 tries a definition that names another host, a redirect to a private address, a file larger than its limit and a source that answers with a challenge.

## Open questions

The questions that change the design are "Decisions for the owner" below. Smaller ones, with what is assumed:

1. **The name of a book's folder.** Assumed: `Author/Title/Title - Author.ext`, the first author only, the title without its subtitle. A series and its number are not in the name.
2. **Positions such as `2.5`.** Assumed: not a main book, so a series follow leaves it unless "Only main books" is off.
3. **A book with two authors.** Assumed: filed under the first, as the provider orders them.
4. **PDF.** Assumed: accepted only by "Ebook, any format".
5. **What "Handed over" counts as.** Assumed: as had, for searches, Wanted and requests.

## Decisions for the owner

Each answer changes the design. The recommendation is what this design and the specifications assume.

Answered by the owner on 2026-12-15: every recommendation was chosen. Each question below ends with its answer. For stage 1a this means that the Hardcover client id comes from one place, the build-time constant `AXIS_BOOKS_HARDCOVER_CLIENT_ID`, which the setting `books.hardcover_client_id` overrides. A build may blank the constant; with no client id, the Book details page says that Hardcover sign-in is not available, and everything in stage 1a works with Open Library alone.

The project registered its Hardcover client on 2026-12-15, and the constant holds its id. What is known of the client, for task 1.3:

- It is a public client (Hardcover's type "Mobile, desktop, or CLI"), with no secret and the device authorization grant switched on. Its id belongs in the source as the default; it is not a key.
- Axis asks for the scope `read:catalog` only (`AXIS_BOOKS_HARDCOVER_SCOPE`). The client is also allowed `read:lists`, which Axis does not use.
- Access tokens last one week. Refresh tokens last six months and rotate on every use, and a refresh token used twice revokes the whole chain. So Axis stores the newest refresh token before it uses the new access token, and never retries a refresh with an old refresh token: a refresh whose answer is lost ends in a sign-in again, not in a second try.
- The address that the administrator opens is `hardcover.app/link`, and the code is shaped like `ABCD-1234`.
- Task 1.5, the first session against the real Hardcover, needs the owner's sign-in.

1. **Which provider leads?** Recommended: Hardcover first, for works, authors, series and new books, and Open Library second, for ISBN lookups, covers and a search when Hardcover is not signed in. The other choice is Open Library alone: no account and no budget, but it has had series only since 2026 (4,334 works with one on 2026-12-15) and few books not yet out, so following a series or an author's new books would miss much. Cost of the recommendation: a Hardcover account for each installation, a budget of 5,000 requests a day, and an API that Hardcover calls beta. **Answer (2026-12-15):** Hardcover first, Open Library second, as recommended.
2. **How does Axis sign in to Hardcover?** Hardcover's documentation forbids asking a person to paste a personal token into an application. Recommended: the project registers one public client with Hardcover and ships its id (an id, not a secret), and each administrator signs in with the device authorization grant on the Book details page. The other choice is that each administrator registers an application of their own at Hardcover and types its id into Axis. Cost of the recommendation: the project holds an account at Hardcover and answers for its client; Axis's rule "no key is shipped" holds, since a public client id is not a key, but the project becomes known to Hardcover. **Answer (2026-12-15):** the project registers one public client with Hardcover, and administrators sign in with the device authorization grant, as recommended.
3. **Which direct sources does the project ship?** (a) None: the definition format and its engine only, and an administrator installs a definition from a file, as for Jackett's definitions. (b) The format, and definitions for Project Gutenberg (its catalogue and its mirror or harvest address, as its robot policy permits) and Standard Ebooks (its open feed, and its other feeds with a Patrons Circle key), each off. (c) As (b), and definitions for shadow libraries, each off. Recommended: (b). The repository then names no shadow library's address, as the games plan names no game site: their terms grant programs nothing beyond Anna's Archive's members' API, their addresses move, they are under court orders and blocks in several countries, and imitations of such sites exist. A definition that an administrator installs from a file is read as data, is off until switched on with its terms shown, and what it fetches is theirs to answer for. Cost: out of the box, direct sources give public-domain books only; and with Axis's rule of no browser and no challenge solving, a site that answers with a browser check cannot be used whoever writes its definition. **Answer (2026-12-15):** (b), the definition format and definitions for Project Gutenberg and Standard Ebooks, each off, as recommended.
4. **Which stage comes second?** Recommended: the hand-over to Calibre-Web-Automated (stage 2), the first connector the owner chose, because a person who runs it reads books there and not in a folder; then books already there (3), series (4), authors (5), direct sources (6) and requests (7). The other choice is direct sources second, since other book downloaders lead with them. Cost: direct sources wait for four smaller stages; in exchange, Axis knows what the library holds before it fetches from a site with a daily limit, and the duplicates that the application's default would make are avoided from the start. **Answer (2026-12-15):** the stage order as recommended.
5. **How does Axis learn what Calibre-Web-Automated already holds?** Its default for a duplicate is a new record, so a hand-over of a book it has makes a second copy. Recommended: read Calibre-Web's OPDS catalogue with an account made for Axis that can only read. The other choices: read the library's `metadata.opf` files from a read-only mount, or nothing (Axis knows only what it handed over). Cost: an account in Calibre-Web-Automated and a read of the whole catalogue once a day; that the feed carries ISBNs is not confirmed until stage 3 is built. **Answer (2026-12-15):** Calibre-Web's OPDS catalogue with an account that can only read, as recommended.
6. **What does "follow an author, all books" do?** Recommended: show the author's works first, with compilations, other languages, books already there and summaries unticked and the reason beside each, and add what the person leaves ticked. The other choice is to add them all at once, as Readarr did. Cost: one more step for the person; in exchange, no bibliography of hundreds of works arrives unasked. **Answer (2026-12-15):** show the works first as a ticked list, as recommended.
