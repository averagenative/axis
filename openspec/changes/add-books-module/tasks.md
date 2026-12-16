# Tasks: a Books module

The work is in eight stages (1 to 7, and 2b, which the owner added on 2026-12-15 right after stage 2), and stage 1 in three pull requests. Each stage ends in something the owner can use on their own system, and is merged alone when its four gates pass on GitHub. Every scenario in the spec deltas has a task for its test. Where it can be done, see the test fail with its check switched off before the stage is merged.

The answers to "Decisions for the owner" (end of `design.md`) come first. Stage 1a needs questions 1 and 2; stage 2 needs question 4; stage 3 needs question 5; stage 5 needs question 6; stage 6 needs question 3. A stage whose question is not answered waits. The owner answered all six on 2026-12-15, with the recommendations.

Size says who can build a slice: **simple** is a slice a cheaper agent can build from this file and `design.md`; **hard** needs one that reads the code around it closely.

Test programs: `tests/test-books.c` (the module, with a database), `tests/test-books-unit.c` (state, profiles, matching, no database), `tests/test-web-books.c` (the pages), `tests/test-book-file.c` (the readers of EPUB, MOBI, AZW3 and PDF), `tests/test-meta-hardcover.c` and `tests/test-meta-openlibrary.c` (the providers against stand-ins), `tests/test-books-handover.c` (stage 2), `tests/test-identify-books.c` (stage 3), `tests/test-books-sources.c` and `tests/test-download-direct.c` (stage 6). Book names are tested in `tests/test-release.c`, indexers in `tests/test-indexer-newznab.c`, `tests/test-indexer-sites.c` and `tests/test-indexer-cardigann.c`, requests in `tests/test-requests.c`, `tests/test-web-requests.c` and `tests/test-portal-api.c`.

Every stage also does these, which are not repeated below:

- **Made-up values.** Every title, author, series, ISBN, release name, host and key in a test, a fixture, a fuzz seed, a commit message or a document is made up: authors such as Ann Example and Bo Sample, titles such as "The Saltmere Ledger", hosts under `example.org`, and ISBNs made for the tests with a valid check digit, which `make check-made-up` cannot tell from real ones and which are read by eye as titles are. Recorded answers of Hardcover and Open Library keep their shape only, written whole by a script as TheTVDB's are (`tests/tools/make-tvdb-recordings.py`). Run `make check-made-up` and read `--titles` by eye before each commit. A stage that names a provider's or a source's host in code adds it to `NAMED_HOSTS` in `tests/tools/made_up.py`.
- **The other modules.** The tests of movies, TV, import, acquire, indexers, downloads, identification, requests and plugins pass unchanged, except where a stage changes a shared word on purpose and says so in its commit.
- **The guide and the limits.** A page of the user guide for what the stage lets a person do, with what can go wrong and its **Verified** note, and the stage's known limits in `openspec/project.md` (a part "Books" under "Known limits"), in the same pull request.
- **Migrations.** Made with `make new-migration`, committed with `data/schema-manifest.txt`; each new foreign key with its index.
- **Fuzz targets.** Every parser of outside input that the stage adds has a fuzz target with seeds of every form it reads.

## 1. Stage 1a: the module, the providers and adding a book (hard)

Build:

- [x] 1.1 `AxisMetaKind` gains `book`; the provider's validation accepts a books provider (no `season`, `find_by_external` by ISBN, a cover for `image_path`) and a books part of the provider table (a work with credits, editions and series; an author's works; a series' works; an edition by ISBN); the branches on film or series in `src/meta/` answer for books; the header's search gains a Books tab. (Built for Open Library, and for Hardcover with 1.3, which brought a work's series. The provider table's parts for a series' works and an author's works wait for stages 4 and 5, which are the first to use them.)
- [x] 1.2 Migration `books_catalogue`: the kind `book` in the checks of `meta_title`, `meta_external_id` and `meta_search`; `meta_book_author`, `meta_book_credit`, `meta_book_edition`; `book`, `book_profile` (with "Ebook, EPUB first" and "Ebook, any format"), `book_event`.
- [x] 1.3 `src/meta/axis-meta-hardcover.c`: the GraphQL reader, strict and bounded; the device authorization grant on the Book details page; the refresh token as a secret setting, the access token in memory; 60 a minute with bursts of 10 and the day's budget; `Retry-After`. Its fuzz target `tests/fuzz/fuzz-meta-hardcover.c`. (Built on 2026-12-15 with the project's public client `AXIS_BOOKS_HARDCOVER_CLIENT_ID`, which the setting `books.hardcover_client_id` overrides, against a stand-in only: the reader in `axis-meta-hardcover-parse.c`, the sign-in and the rotating refresh token in `axis-meta-signin.c`, migration `books_hardcover`, and every assumption about Hardcover in `axis-meta-hardcover-assumed.h` for 1.5. The departures from this design are in `design.md` under "As built in task 1.3".)
- [x] 1.4 `src/meta/axis-meta-openlibrary.c`: lookup by ISBN, search, a work's editions, covers by cover id; the User-Agent with `books.contact`; 3 or 1 requests a second. Its fuzz target `tests/fuzz/fuzz-meta-openlibrary.c`.
- [ ] 1.5 The scripted session against the real Hardcover and Open Library with the owner's sign-in (needs the owner), its answers kept as recordings of their shape only in `tests/fixtures/hardcover/recorded/` and `tests/fixtures/openlibrary/recorded/`, and what each assumption came to in `src/meta/axis-meta-hardcover-assumed.h`. (Open: needs the owner.)
- [x] 1.6 `src/modules/books/`: the module (off by default, after TV, depending on meta, indexers, downloads and quality), its settings, add, edit, remove, the state worked out from facts, the Add form, the book's page, All, Wanted, History, Format profiles, the dashboard part and the checklist item "A library folder for Books".
- [x] 1.7 Registration in `src/axisd/main.c`; Books in Media's second row.
- [x] 1.8 The guide page "Find and add a book" (the sign-in, the Add form, what a book's page says), marked as not yet downloading. (`docs/29-find-and-add-a-book.md`, with the sign-in since 1.3.)

Tests, `books`:

- [x] 1.10 `/books/module/off-by-default`: A fresh installation.
- [x] 1.11 `/books/module/switched-off-keeps`: Switched off with books.
- [x] 1.12 `/books/add/by-isbn`: Added by ISBN.
- [x] 1.13 `/books/add/twice`: Twice.
- [x] 1.14 `/books/state/not-out-yet`: Not out yet.
- [x] 1.15 `/web/books/viewer`: Viewer.

Tests, `metadata`:

- [x] 1.20 `/meta/hardcover/work-with-series`: A work with its series.
- [x] 1.21 `/meta/hardcover/other-shape`: An answer of another shape.
- [x] 1.22 `/meta/hardcover/signed-in`: Signed in (the tokens in no page, log line, stored job or `axisd --check-database` output).
- [x] 1.23 `/meta/hardcover/refused`: Refused.
- [x] 1.24 `/meta/openlibrary/isbn`: An ISBN.
- [x] 1.25 `/meta/openlibrary/without-contact`: Without a contact.
- [x] 1.26 `/meta/books/found-twice`: Found twice.
- [x] 1.27 `/web/books/attribution`: A book's page. (Both halves: Open Library's details and cover; Hardcover's details with Open Library's cover.)

Tests, `web-shell`:

- [x] 1.30 `/web/books/three-media-types`: Three media types.
- [x] 1.31 `/web/books/checklist-item`: A checklist item.

Found when the owner first used stage 1a on their own installation (2026-12-15), fixed in one pull request:

- [x] 1.40 A page of a module that is switched off tells a signed-in administrator, on a GET, which module is off and links to Modules; everyone else gets the page of an unknown address, word for word. Test `/web/errors/module-off` (`tests/test-web.c`): A page of a module that is switched off; Someone who is not an administrator.
- [x] 1.41 Every Books place that says a library folder for Books is missing links an administrator to where one is added, the address of the dashboard's checklist item "Add a library folder for Books" (`axis_ready_item_href`): the folder select's help line (the Add form and a book's Settings) says to open a disk under Storage and add a library folder whose "What it holds" is Books, and a book's "Library folder" fact links to Storage, or to the page's Settings when a folder exists. Someone who is not an administrator sees the words and no link. Tests `/web/books/viewer`, `/web/books/attribution`, `/web/books/checklist-item`.
- [x] 1.42 Covers from Hardcover: a book's `image { url }` is read in a search's briefs and in a work's record, and kept only when it is HTTPS on `assets.hardcover.app` with a plain path (no user, port, query, fragment, or `.` or `..` segment); the artwork cache fetches it without a token or a redirect, only while Axis is signed in; a cover of Open Library's already stored is never replaced. Decision and what was read in `design.md` ("Changed after the owner first used stage 1a"); item 12 of `axis-meta-hardcover-assumed.h` rewritten. Tests `/meta/hardcover/parse/image`, `/meta/hardcover/parse/work`, `/meta/hardcover/parse/search`, `/meta/hardcover/info`, `/meta/hardcover/work-with-series` (A cover from Hardcover; An Open Library cover stays), `/meta/hardcover/refused` (no cover asked for after a refusal). Scenario A cover on another host: `/meta/hardcover/parse/image`.
- [x] 1.43 A search by words also searches the authors' names, most read first, at Hardcover (`author_names`, sorted by `users_count`) and at Open Library (`author=`, sorted by `readinglog`), and a page shows a book whose title is the words, then the works of an author whose name has every word, then the other books, each once; the Add page pages ("Next page", "Previous page", and "First page" from the third) to the provider's last page or the hundredth, says how many books the provider found, and keeps a page after the first with the provider that answered it. Three questions of Hardcover's day a page, two requests to Open Library. Migration `books_search_pages` (`meta_search.total` and `.more`, the lookups `search2` to `search100`). Tests `/meta/hardcover/author-pages` (A search by an author's name, with the made-up Gus Mockname's 25 works over two pages, at both providers), `/meta/hardcover/merge`, `/meta/hardcover/words`, `/meta/hardcover/budget`, `/meta/openlibrary/parse/search`, `/meta/openlibrary/without-contact`.

## 2. Stage 1b: book names, the book search and the grab (hard)

Build:

- [ ] 2.1 `src/release/axis-release-book.c`: the book name reader (authors in either order, title, series and number, year, formats, language, retail, pack, summary, audio), sharing the title key's folding; the book extensions in `axis-release-tables.c`. Its fuzz target `tests/fuzz/fuzz-release-book.c`, with seeds of every form in `design.md`, section 4.
- [ ] 2.2 `src/indexer/`: the query kind `book` with author and title; `book-search` and its `supportedParams` read from the capabilities; Migration `books_search` adds `book_categories` to each source (7000 and 7020 by default); Prowlarr's `book` type; the "not video" filters of the sites and the definition engine made the asking module's; a definition with only a book search usable for books.
- [ ] 2.3 The acquire owner of books (`axis-books-search.c`, `-follow.c`, `-ask.c`): `prepare` builds the book query; `judge` decides by the format profile; the owner's reader and matcher of names in place of the film reader where acquire reads a name; an ISBN as a stated identifier; `book_search`, `book_candidate`, `book_grab`, `book_blocklist` (same migration); the scheduler and its pacing; Search now and the manual search with grab by hand and by force.
- [ ] 2.4 Readiness: a Books folder and the books provider in `axis-acquire-ready.c`.
- [ ] 2.5 The guide page gains "Why Axis chose a release" for books.

Tests, `books`:

- [ ] 2.10 `/books/profile/epub-before-mobi`: EPUB before MOBI.
- [ ] 2.11 `/books/profile/format-not-taken`: A format the profile does not take.
- [ ] 2.12 `/books/profile/pack`: A pack.
- [ ] 2.13 `/books/match/same-author-other-book`: Another book of the same author.
- [ ] 2.14 `/books/match/other-author`: Another author.
- [ ] 2.15 `/books/schedule/pacing`: Pacing.
- [ ] 2.16 `/books/schedule/twenty-searches`: Twenty searches.
- [ ] 2.17 `/books/state/nothing-acceptable`: Nothing acceptable.

Tests, `release-parsing`:

- [ ] 2.20 `/release/book/author-title-year-format`: Author, title, year and format.
- [ ] 2.21 `/release/book/series-number`: A series and its number.
- [ ] 2.22 `/release/book/pack`: A pack.
- [ ] 2.23 `/release/book/no-author-part`: No author part.
- [ ] 2.24 `/release/book/summary`: A summary.
- [ ] 2.25 `/release/book/too-long`: Too long.

Tests, `indexers`:

- [ ] 2.30 `/indexer/sites/music-left-out`: Music in a feed (the existing test, unchanged).
- [ ] 2.31 `/indexer/sites/books-out-of-film-search`: Books in a film's search.
- [ ] 2.32 `/indexer/sites/book-search-keeps-books`: A book's search.
- [ ] 2.33 `/indexer/newznab/book-search-offered`: A book search offered.
- [ ] 2.34 `/indexer/newznab/no-book-search`: No book search.
- [ ] 2.35 `/indexer/newznab/book-categories-unread`: Categories that cannot be read.
- [ ] 2.36 `/indexer/cardigann/books-only-definition`: A definition for books only.

## 3. Stage 1c: checking and filing a book (hard)

Build:

- [ ] 3.1 `src/import/axis-book-file.c`: the bounded readers of EPUB (ZIP through GIO's raw deflate, `container.xml` and the package document through libxml2 without network or entities, the DRM marks), MOBI and AZW3 (PalmDB, MOBI header, EXTH, the encryption field) and PDF (header, trailer, `/Encrypt`). Fuzz targets `tests/fuzz/fuzz-book-epub.c`, `fuzz-book-mobi.c`, `fuzz-book-pdf.c`, with seeds of a ZIP bomb, an entity, a `..` entry and a header that points outside the file.
- [ ] 3.2 The import's third kind of run: the owner says which file kinds it takes, its folder kind, its names and its check; the about twelve places that filter on video ask it; no probe, no runtime and no sample rule for a book. Migration `books_import`: `book_file`; `book` in the checks of `import_file.kind` and `import_file.role` and of the library's file kind (`epub`, `kepub`, `azw3`, `azw`, `mobi`, `pdf` index as books).
- [ ] 3.3 The import owner of books (`axis-books-import.c`): the file chosen by the profile's order, the check, the names `<Author>/<Title>/<Title> - <Author>.<ext>`, "Import anyway" for a contradiction and never for DRM, the blocklist and a new search for a file locked by DRM.
- [ ] 3.4 The notices of books (a book that needs attention, a blocked import) and their links; the words "a wanted movie or episode" made to include books where a book can be.
- [ ] 3.5 History's retention, plugin triggers on `book_grab` and `book_file`, the title kind `book` with its authors in the events, so that notices outside Axis tell of a book.
- [ ] 3.6 The guide page "Find and download a book" replaces stage 1a's, with its **Verified** note; the review of the import by someone who did not write it, with its findings fixed and tested.

Tests, `books`:

- [ ] 3.10 `/books/import/right-book`: The right book.
- [ ] 3.11 `/books/import/another-book`: Another book.
- [ ] 3.12 `/books/import/drm`: Locked by DRM.
- [ ] 3.13 `/book-file/hostile`: A hostile file (and each fuzz seed).
- [ ] 3.14 `/books/import/filed`: Filed.
- [ ] 3.15 `/books/import/name-taken`: A name that is taken.
- [ ] 3.16 `/books/schedule/mobi-not-searched`: A MOBI file.
- [ ] 3.17 `/web/books/notice-blocked-import`: A blocked import.

## 4. Stage 2: the hand-over to Calibre-Web-Automated (hard)

Build:

- [ ] 4.1 Migration `books_handover`: `book_handover`, `book_root`.
- [ ] 4.2 A Books folder's mode on its page, refused at the volume's top; the scanner leaves an ingest folder out.
- [ ] 4.3 The hand-over: the work area, the copy across volumes with verification, the rename into the folder's top under a name not taken, mode 0644, the record; a run taken up after a crash finishes it or removes the work file.
- [ ] 4.4 The watch: a job that looks for each open hand-over by name, size and inode, once a minute for an hour, hourly after; Handed over; the notice after `books.handover_wait`; "Take it back" into the recycle folder, under the folder's guard, giving up when the file is gone.
- [ ] 4.5 The guide page "Hand books to Calibre-Web-Automated": the folder shared by both containers, its owner and mode, the poll mode on a network share, and what "Handed over" does and does not say. The review by someone who did not write it.
- [ ] 4.6 The form of a Books library folder (added under Storage, changed on the folder's page) says plainly which of two kinds the folder is, a folder Axis keeps itself (Author/Title) or an ingest folder that a library application watches, and under each what follows from it (`design.md`, section 6, step 0). Its test checks both texts and that a folder's kind is shown on its page.

Tests, `books`:

- [ ] 4.10 `/books/handover/handed-over`: Handed over (the folder never holds the file under another name, read by a watcher in the test).
- [ ] 4.11 `/books/handover/crash-before-rename`: A crash before the rename.
- [ ] 4.12 `/web/books/handover-volume-top`: The volume's top.
- [ ] 4.13 `/books/handover/taken`: Taken.
- [ ] 4.14 `/books/handover/not-taken`: Not taken.

## 10. Stage 2b: a book in a person's hands (hard, after stage 1c)

Numbered 10 so that the tasks of the later stages keep their numbers. This stage brings Axis's first mail client and its first reader (`design.md`, section 6b). Nothing is built before its design pass is written and reviewed.

Design, before any code:

- [ ] 10.1 The design pass of the mail client: SMTP (TLS required, the password a secret setting) and the Gmail sign-in (Google's OAuth with `gmail.send`, sent through the Gmail API; the grant, since Google's device grant does not allow Gmail's scopes; the project's client registered with Google and its verification for a sensitive scope; the refresh token a secret setting); the outbound binding for mail; the size limits of the mail service and of Amazon, and the formats Amazon takes by mail, read in their documents; each person's device addresses; the approved-sender note; the record and the daily limit of sends; the spec requirements and scenarios.
- [ ] 10.2 The design pass of the reader: the chapter pages from the EPUB reader of stage 1c, the allowlist of elements and attributes, the rewriting of links and images, the image serving, the size of a page, each person's place, the content security policy unchanged, and the spec requirements and scenarios.
- [ ] 10.3 Both designs reviewed by someone who did not write them, and the findings answered in the designs, before 10.4 starts.

Build:

- [ ] 10.4 Download: a book's file for administrators, and the switch for household members who may make requests, which stage 7 turns on.
- [ ] 10.5 Send to Kindle: device addresses on each person's account page, the two ways of sending and their settings, the limits checked before a send, the approved-sender note, the record; its review by someone who did not write it.
- [ ] 10.6 Reading in the browser: the chapter pages, the images through Axis, the place kept for each person, "Continue reading"; a fuzz target for the sanitizer with seeds of every hostile form in `design.md`, section 6b; its review by someone who did not write it.
- [ ] 10.7 The guide page "Read a book, or send it to a Kindle", with its **Verified** note, and the stage's known limits.

Out of scope for now: an OPDS catalogue served by Axis (offered and not chosen).

## 5. Stage 3: books already there (hard)

Build:

- [ ] 5.1 Identification learns books: an owner of the kind `book`, Books folders, the file kind `book`, evidence from inside the file and its ISBN, the run's statements asked of the owner (Migration `books_identify` where a check names the kinds).
- [ ] 5.2 Duplicates of a work by format, without a probe.
- [ ] 5.3 The library application's catalogue, by the answer to question 5: its reader with bounds and a fuzz target (`tests/fuzz/fuzz-book-opds.c` for OPDS), its account as a secret setting, the daily read, the match, the evidence.
- [ ] 5.4 The guide page "Recognize the books you already have".

Tests, `books`:

- [ ] 5.10 `/identify/books/linked-by-isbn`: Linked by ISBN.
- [ ] 5.11 `/identify/books/two-works-fit`: Two works fit.
- [ ] 5.12 `/books/library-app/already-there`: Already in the library.
- [ ] 5.13 `/books/library-app/handover-confirmed`: A hand-over confirmed.

## 6. Stage 4: series (simple, after stage 1)

Build:

- [ ] 6.1 Migration `books_series`: `meta_book_series`, `meta_book_series_member`, `book_follow`.
- [ ] 6.2 Follow and unfollow a series; the refresh of follows within `books.provider_budget`; "Only main books"; the Series page.
- [ ] 6.3 The guide page "Follow a book series".

Tests, `books`:

- [ ] 6.10 `/books/series/four`: A series of four.
- [ ] 6.11 `/books/series/published-later`: A book published later.

Tests, `metadata`:

- [ ] 6.20 `/meta/hardcover/refresh-share-spent`: The refresh's share is spent.

## 7. Stage 5: authors (simple, after stage 4)

Build:

- [ ] 7.1 Follow an author, "only new books" or "all books" with the review list; the Authors page.
- [ ] 7.2 The guide page "Follow an author".

Tests, `books`:

- [ ] 7.10 `/books/author/only-new`: Only new books.
- [ ] 7.11 `/web/books/author-all-reviewed`: All books, reviewed.

## 8. Stage 6: direct sources (hard)

Build, first pull request:

- [ ] 8.1 The definition format of a direct source, read by the definition engine within its bounds, with the fetch steps; a fuzz target `tests/fuzz/fuzz-book-source.c`.
- [ ] 8.2 The protocol `direct` (Migration `books_sources`: `book_source`, `book_source_use`, and the protocol in the checks of `download.protocol`, `import.protocol`, `book_grab` and `book_candidate`); a second built-in kind; a built-in kind's own folder as a property of the kind, not a YouTube branch; `axis_acquire_read_clients()` counting a built-in client apart.
- [ ] 8.3 The fetch: HTTPS only, listed hosts only, no private address, no redirect to another host, the limits from rows, the temporary name, the checks, the challenge rest.
- [ ] 8.4 The preferred kind of source as an ordered list of three.

Build, second pull request:

- [ ] 8.5 The Book sources page: install from a file, the terms, the switch with its confirmation, who and when, the limits, the use, the last refusal.
- [ ] 8.6 The definitions of question 3's answer, each off.
- [ ] 8.7 The guide page "Get books from a direct source", and the review by someone who did not write it.

Tests, `books`:

- [ ] 8.10 `/books/sources/installed-off`: Installed and off.
- [ ] 8.11 `/web/books/sources-switched-on`: Switched on.
- [ ] 8.12 `/books/sources/another-host`: Another host.
- [ ] 8.13 `/books/sources/daily-limit`: The daily limit.
- [ ] 8.14 `/books/sources/challenge`: A challenge.

Tests, `downloaders`:

- [ ] 8.20 `/download/direct/fetched-checked`: Fetched and checked.
- [ ] 8.21 `/download/direct/checksum-differs`: A checksum that differs.
- [ ] 8.22 `/web/downloads/direct-not-configured`: Not a configured client.
- [ ] 8.23 `/acquire/clients/direct-not-torrent`: A torrent client is not a direct client.

## 9. Stage 7: requests for books (hard)

Build:

- [ ] 9.1 Migration `books_requests`: the kind `book`, `book_id`, the switch and the limit on `app_user`.
- [ ] 9.2 `src/requests/`: the kind, the quota, the defaults for requested books, the approval through the module's add, the derived state; `axis_requests_new()` takes the module.
- [ ] 9.3 The portal API's operations take `book`; the portal's Books tab, its search and its book page.
- [ ] 9.4 The guide page "Let other people ask for titles" gains books; the review by someone who did not write it.

Tests, `requests`:

- [ ] 9.10 `/requests/decide/book-approved`: A book asked for and approved.
- [ ] 9.11 `/portal/books/series-not-offered`: A series is not offered.
- [ ] 9.12 `/requests/model/books-module-off`: The module is off.
