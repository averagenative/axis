# Tasks: a Books module

The work is in ten stages (1 to 7; 2b, which the owner added on 2026-12-15 right after stage 2; 6b, IRC, which the owner added the same day right after stage 6; and 2c, the MOBI converter, which the owner added on 2026-12-17 right after stage 2b), with the task on the EPUB check between stages 2c and 3, and stage 1 in three pull requests. Each stage ends in something the owner can use on their own system, and is merged alone when its four gates pass on GitHub. Every scenario in the spec deltas has a task for its test. Where it can be done, see the test fail with its check switched off before the stage is merged.

**The order of the work** that the owner accepted on 2026-12-15, with stage 2c and the EPUB check placed on 2026-12-17, by section of this file, with the stages that someone who did not write them reviews before they are merged marked **(review)**:

| Order | Stage | Section | Review |
|---|---|---|---|
| Built | 1a | 1 | **(review)**: keeps a provider's token. Task 1.44 is open. |
| 1 | 1b | 2 | |
| 2 | 1c | 3 | **(review)** |
| 3 | 2 | 4 | **(review)** |
| 4 | 2b | 10 | **(review)** of its two designs before any code, and of its code. |
| 5 | 2c, the MOBI converter | 13 | **(review)** of its design before any code, and of its code. Can be built before the mail client of stage 2b. |
| 6 | The EPUB check, two strictnesses relaxed (a task, not a stage) | 14 | **(review)** |
| 7 | 3, with the import folder | 5 | **(review)** |
| 8 | 4 | 6 | |
| 9 | 5 | 7 | |
| 10 | 6, Library Genesis first | 8 | **(review)** |
| 11 | 6b, IRC | 11 | **(review)** of its design before any code, and of its code. |
| 12 | 7 | 9 | **(review)** of each of its two pull requests. |

Section 12, the adversarial check of the whole module, is not a stage: it is done before the release that carries Books and again after stages 6, 6b and 7.

The answers to "Decisions for the owner" (end of `design.md`) come first. Stage 1a needs questions 1 and 2; stage 2 needs question 4; stage 3 needs question 5; stage 5 needs question 6; stages 6 and 6b need question 3. A stage whose question is not answered waits. The owner answered all six on 2026-12-15, with the recommendations, and revisited questions 3 and 5 the same day: the tasks below follow the answers in force. On 2026-12-17 the owner decided questions 7 (a converter of the MOBI family to EPUB) and 8 (an import folder, books first and Movies and TV afterwards); the smaller questions of that revision (C1 to C8, D1 and D2, E1 to E6) have defaults that the tasks below follow, and the owner may change any of them before its stage is built.

Size says who can build a slice: **simple** is a slice a cheaper agent can build from this file and `design.md`; **hard** needs one that reads the code around it closely.

Test programs: `tests/test-books.c` (the module, with a database), `tests/test-books-unit.c` (state, profiles, matching, no database), `tests/test-web-books.c` (the pages), `tests/test-book-file.c` (the readers of EPUB, MOBI, AZW3 and PDF, and the repair of a copy for a Kindle), `tests/test-meta-hardcover.c` and `tests/test-meta-openlibrary.c` (the providers against stand-ins), `tests/test-books-handover.c` (stage 2), `tests/test-books-kindle.c` (stage 2b, the devices and the sends, with a database), `tests/test-mail.c` (stage 2b, the SMTP client and the message against a stand-in mail server with TLS from a test authority), `tests/test-book-read.c` (stage 2b, the reader's container, XHTML mode, rebuild, pages, contents and image headers), `tests/test-book-convert.c` and `tests/test-book-normalise.c` (stage 2c, the helper and the normaliser, no database), `tests/test-books-convert.c` (stage 2c, the conversions, with a database), `tests/test-identify-books.c` (stage 3), `tests/test-books-import-folder.c` (stage 3, the import folder, with a database), `tests/test-books-sources.c` and `tests/test-download-direct.c` (stage 6), `tests/test-books-irc.c` (stage 6b, against a stand-in IRC server and stand-in bots). Book names are tested in `tests/test-release.c`, indexers in `tests/test-indexer-newznab.c`, `tests/test-indexer-sites.c` and `tests/test-indexer-cardigann.c`, the binding in `tests/test-outbound.c`, requests in `tests/test-requests.c`, `tests/test-web-requests.c` and `tests/test-portal-api.c`.

Every stage also does these, which are not repeated below:

- **Made-up values.** Every title, author, series, ISBN, release name, host and key in a test, a fixture, a fuzz seed, a commit message or a document is made up: authors such as Ann Example and Bo Sample, titles such as "The Saltmere Ledger", hosts under `example.org`, and ISBNs made for the tests with a valid check digit, which `make check-made-up` cannot tell from real ones and which are read by eye as titles are. Recorded answers of Hardcover and Open Library keep their shape only, written whole by a script as TheTVDB's are (`tests/tools/make-tvdb-recordings.py`). Run `make check-made-up` and read `--titles` by eye before each commit. A stage that names a provider's or a source's host in code adds it to `NAMED_HOSTS` in `tests/tools/made_up.py`.
- **The other modules.** The tests of movies, TV, import, acquire, indexers, downloads, identification, requests and plugins pass unchanged, except where a stage changes a shared word on purpose and says so in its commit.
- **The guide and the limits.** A page of the user guide for what the stage lets a person do, with what can go wrong and its **Verified** note, and the stage's known limits in `openspec/project.md` (a part "Books" under "Known limits"), in the same pull request.
- **Migrations.** Made with `make new-migration`, committed with `data/schema-manifest.txt`; each new foreign key with its index.
- **Fuzz targets.** Every parser of outside input that the stage adds has a fuzz target with seeds of every form it reads.
- **Where to get it.** Every field that asks for a key, an account, an address or an approval of an outside service names where to get it and links straight to that page of the service, or writes out the steps when the service has no stable address for it (web-shell, "A page that asks for something of an outside service says where to get it"). Its test checks the link's address and that it carries nothing of the installation. A link's host is added to `NAMED_HOSTS` with the code that names it.

## 1. Stage 1a: the module, the providers and adding a book (hard)

Build:

- [x] 1.1 `AxisMetaKind` gains `book`; the provider's validation accepts a books provider (no `season`, `find_by_external` by ISBN, a cover for `image_path`) and a books part of the provider table (a work with credits, editions and series; an author's works; a series' works; an edition by ISBN); the branches on film or series in `src/meta/` answer for books; the header's search gains a Books tab. (Built for Open Library, and for Hardcover with 1.3, which brought a work's series. The provider table's parts for a series' works and an author's works wait for stages 4 and 5, which are the first to use them.)
- [x] 1.2 Migration `books_catalogue`: the kind `book` in the checks of `meta_title`, `meta_external_id` and `meta_search`; `meta_book_author`, `meta_book_credit`, `meta_book_edition`; `book`, `book_profile` (with "Ebook, EPUB first" and "Ebook, any format"), `book_event`.
- [x] 1.3 `src/meta/axis-meta-hardcover.c`: the GraphQL reader, strict and bounded; the device authorization grant on the Book details page; the refresh token as a secret setting, the access token in memory; 60 a minute with bursts of 10 and the day's budget; `Retry-After`. Its fuzz target `tests/fuzz/fuzz-meta-hardcover.c`. (Built on 2026-12-15 with the project's public client `AXIS_BOOKS_HARDCOVER_CLIENT_ID`, which the setting `books.hardcover_client_id` overrides, against a stand-in only: the reader in `axis-meta-hardcover-parse.c`, the sign-in and the rotating refresh token in `axis-meta-signin.c`, migration `books_hardcover`, and every assumption about Hardcover in `axis-meta-hardcover-assumed.h` for 1.5. The departures from this design are in `design.md` under "As built in task 1.3".)
- [x] 1.4 `src/meta/axis-meta-openlibrary.c`: lookup by ISBN, search, a work's editions, covers by cover id; the User-Agent with `books.contact`; 3 or 1 requests a second. Its fuzz target `tests/fuzz/fuzz-meta-openlibrary.c`.
- [ ] 1.5 The scripted session against the real Hardcover and Open Library with the owner's sign-in (needs the owner), its answers kept as recordings of their shape only in `tests/fixtures/hardcover/recorded/` and `tests/fixtures/openlibrary/recorded/`, and what each assumption came to in `src/meta/axis-meta-hardcover-assumed.h`. (Open: needs the owner.)
- [x] 1.6 `src/modules/books/`: the module (off by default, after TV, depending on meta, indexers, downloads and quality), its settings, add, edit, remove, the state worked out from facts, the Add form, the book's page, All, Wanted, History, Format profiles, the dashboard part and the checklist item "A library folder for Books".
- [x] 1.7 Registration in `src/axisd/main.c`; Books in Media's second row.
- [x] 1.8 The guide page "Find and add a book" (the sign-in, the Add form, what a book's page says), marked as not yet downloading. (`docs/29-find-and-add-a-book.md`, with the sign-in since 1.3; since stage 1c `docs/29-find-and-download-a-book.md`.)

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

Decided after stage 1a (2026-12-15), open:

- [ ] 1.44 Where to get it, for Hardcover: the Book details page, while Axis is signed in, links to the page of Hardcover's account settings where an authorised application is revoked (its address read in task 1.5), or writes out the steps when Hardcover has no stable address for it. Test `/web/books/details-revoke-link` (web-shell: Hardcover's authorised applications).

## 2. Stage 1b: book names, the book search and the grab (hard)

Build:

- [x] 2.1 `src/release/axis-release-book.c`: the book name reader (authors in either order, title, series and number, year, formats, language, retail, pack, summary, audio), sharing the title key's folding; the book extensions in `axis-release-tables.c`. Its fuzz target `tests/fuzz/fuzz-release-book.c`, with seeds of every form in `design.md`, section 4.
- [x] 2.2 `src/indexer/`: the query kind `book` with author and title; `book-search` and its `supportedParams` read from the capabilities; Migration `books_search` adds `book_categories` to each source (7000 and 7020 by default); Prowlarr's `book` type; the "not video" filters of the sites and the definition engine made the asking module's; a definition with only a book search usable for books.
- [x] 2.3 The acquire owner of books (`axis-books-search.c`, `-follow.c`, `-ask.c`): `prepare` builds the book query; `judge` decides by the format profile; the owner's reader and matcher of names in place of the film reader where acquire reads a name; an ISBN as a stated identifier; `book_search`, `book_candidate`, `book_grab`, `book_blocklist` (same migration); the scheduler and its pacing; Search now and the manual search with grab by hand and by force.
- [x] 2.4 Readiness: a Books folder and the books provider in `axis-acquire-ready.c`.
- [x] 2.5 The guide page gains "Why Axis chose a release" for books.

Tests, `books`:

- [x] 2.10 `/books/profile/epub-before-mobi`: EPUB before MOBI.
- [x] 2.11 `/books/profile/format-not-taken`: A format the profile does not take.
- [x] 2.12 `/books/profile/pack`: A pack.
- [x] 2.13 `/books/match/same-author-other-book`: Another book of the same author.
- [x] 2.14 `/books/match/other-author`: Another author.
- [x] 2.15 `/books/schedule/pacing`: Pacing.
- [x] 2.16 `/books/schedule/twenty-searches`: Twenty searches.
- [x] 2.17 `/books/state/nothing-acceptable`: Nothing acceptable.

Tests, `release-parsing`:

- [x] 2.20 `/release/book/author-title-year-format`: Author, title, year and format.
- [x] 2.21 `/release/book/series-number`: A series and its number.
- [x] 2.22 `/release/book/pack`: A pack.
- [x] 2.23 `/release/book/no-author-part`: No author part.
- [x] 2.24 `/release/book/summary`: A summary.
- [x] 2.25 `/release/book/too-long`: Too long.

Tests, `indexers`:

- [x] 2.30 `/indexer/sites/music-left-out`: Music in a feed (the existing test, unchanged). It is `/sites/parse/tpb` in `tests/test-indexer-sites.c`, whose `tpb-categories.json` has a result in The Pirate Bay's category 104 (music) that is left out and counted, and `/definitions/engine/not-video` for the definition engine; neither was renamed.
- [x] 2.31 `/indexer/sites/books-out-of-film-search`: Books in a film's search.
- [x] 2.32 `/indexer/sites/book-search-keeps-books`: A book's search.
- [x] 2.33 `/indexer/newznab/book-search-offered`: A book search offered.
- [x] 2.34 `/indexer/newznab/no-book-search`: No book search.
- [x] 2.35 `/indexer/newznab/book-categories-unread`: Categories that cannot be read.
- [x] 2.36 `/indexer/cardigann/books-only-definition`: A definition for books only.

## 3. Stage 1c: checking and filing a book (hard)

Build:

- [x] 3.1 `src/import/axis-book-file.c`: the bounded readers of EPUB (ZIP through GIO's raw deflate, `container.xml` and the package document through libxml2 without network or entities, the DRM marks), MOBI and AZW3 (PalmDB, MOBI header, EXTH, the encryption field) and PDF (header, trailer, `/Encrypt`). Fuzz targets `tests/fuzz/fuzz-book-epub.c`, `fuzz-book-mobi.c`, `fuzz-book-pdf.c`, with seeds of a ZIP bomb, an entity, a `..` entry and a header that points outside the file. (The XML through Axis's own bounded reader, not libxml2: `design.md`, "Stage 1c as built".)
- [x] 3.2 The import's third kind of run: the owner says which file kinds it takes, its folder kind, its names and its check; the about twelve places that filter on video ask it; no probe, no runtime and no sample rule for a book. Migration `books_import`: `book_file`; `book` in the checks of `import_file.kind` and `import_file.role` and of the library's file kind (`epub`, `kepub`, `azw3`, `azw`, `mobi`, `pdf` index as books).
- [x] 3.3 The import owner of books (`axis-books-import.c`): the file chosen by the profile's order, the check, the names `<Author>/<Title>/<Title> - <Author>.<ext>`, "Import anyway" for a contradiction and never for DRM, the blocklist and a new search for a file locked by DRM.
- [x] 3.4 The notices of books (a book that needs attention, a blocked import) and their links; the words "a wanted movie or episode" made to include books where a book can be. (One kind, `books.attention`; the words on Downloads and Imports. The setup guide and a disk's page still count Movies and TV folders only.)
- [x] 3.5 History's retention, plugin triggers on `book_grab` and `book_file`, the title kind `book` with its authors in the events, so that notices outside Axis tell of a book.
- [x] 3.6 The guide page "Find and download a book" replaces stage 1a's, with its **Verified** note; the review of the import by someone who did not write it, with its findings fixed and tested. (The guide page is written, `docs/29-find-and-download-a-book.md`, which replaces `29-find-and-add-a-book.md`; the review is not done yet.)

Tests, `books`:

- [x] 3.10 `/books/import/right-book`: The right book.
- [x] 3.11 `/books/import/another-book`: Another book.
- [x] 3.12 `/books/import/drm`: Locked by DRM.
- [x] 3.13 `/book-file/hostile`: A hostile file (and each fuzz seed). The import's side is `/books/import/hostile`.
- [x] 3.14 `/books/import/filed`: Filed.
- [x] 3.15 `/books/import/name-taken`: A name that is taken.
- [x] 3.16 `/books/schedule/mobi-not-searched`: A MOBI file.
- [x] 3.17 `/web/books/notice-blocked-import`: A blocked import.

## 4. Stage 2: the hand-over to Calibre-Web-Automated (hard)

Build:

- [x] 4.1 Migration `books_handover`: `book_handover`, `book_root`. (`book_handover`, `import_handover`, and the folder's kind as `library_root.mode` instead of `book_root`: `design.md`, "Stage 2 as built".)
- [x] 4.2 A Books folder's mode on its page, refused at the volume's top; the scanner leaves an ingest folder out.
- [x] 4.3 The hand-over: the work area, the copy across volumes with verification, the rename into the folder's top under a name not taken, mode 0644, the record; a run taken up after a crash finishes it or removes the work file.
- [x] 4.4 The watch: a job that looks for each open hand-over by name, size and inode, once a minute for an hour, hourly after; Handed over; the notice after `books.handover_wait`; "Take it back" into the recycle folder, under the folder's guard, giving up when the file is gone.
- [x] 4.5 The guide page "Hand books to Calibre-Web-Automated": the folder shared by both containers, its owner and mode, the poll mode on a network share, and what "Handed over" does and does not say. The review by someone who did not write it. (The guide page is written, `docs/30-hand-books-to-calibre-web-automated.md`; the review is not done yet.)
- [x] 4.6 The form of a Books library folder (added under Storage, changed on the folder's page) says plainly which of two kinds the folder is, a folder Axis keeps itself (Author/Title) or an ingest folder that a library application watches, and under each what follows from it (`design.md`, section 6, step 0). Its test checks both texts and that a folder's kind is shown on its page.

Tests, `books`:

- [x] 4.10 `/books/handover/handed-over`: Handed over (the folder never holds the file under another name, read by a watcher in the test).
- [x] 4.11 `/books/handover/crash-before-rename`: A crash before the rename.
- [x] 4.12 `/web/books/handover-volume-top`: The volume's top.
- [x] 4.13 `/books/handover/taken`: Taken.
- [x] 4.14 `/books/handover/not-taken`: Not taken. (The notice and "Take it back" on the pages: `/web/books/handover-not-taken`. And `/books/handover/crash-after-rename`, `folder-problems`, `second` and `other-filesystem`.)

## 10. Stage 2b: a book in a person's hands (hard, after stage 1c)

Numbered 10 so that the tasks of the later stages keep their numbers. This stage brings Axis's first mail client and its first reader (`design.md`, section 6b). Nothing is built before its design pass is written and reviewed. The designs are `design.md`, sections 6c (the mail client) and 6d (the reader), revised after their review of 2026-12-16; the tasks below follow them, and the defaults taken in their "Decisions for the owner" (A1 to A13 and B1 to B6), which the owner may change. Section 6c was revised again after the second reading of its state table and data model (task 10.92). By the default of question A1, the Gmail sign-in is designed and not built in this stage: task 10.12 and its tests wait for the owner's word. Each rule of the designs has a named test below, and each test a rule.

Design, before any code:

- [x] 10.1 The design pass of the mail client: SMTP (TLS required, the password a secret setting) and the Gmail sign-in (Google's OAuth with `gmail.send`, sent through the Gmail API; the grant, since Google's device grant does not allow Gmail's scopes; the project's client registered with Google and its verification for a sensitive scope; the refresh token a secret setting), with SMTP and a Gmail app password recommended as the simple route and both kept by the owner's choice; the outbound binding for mail; the size limits of the mail service and of Amazon (50 MB believed), the formats Amazon takes by mail (EPUB believed, converted by Amazon) and its approved list, read on Amazon's page; the repaired copy (the four faults confirmed where Amazon names them, the ZIP writer, the bounds); "send when it arrives"; each person's device addresses; the approved-sender note; where to get each thing at Amazon and Google, and whether Amazon's links are made for a country store or written out as steps; the record and the daily limit of sends; the spec requirements and scenarios that the decisions of 2026-12-15 did not already write. (Written on 2026-12-16: `design.md`, section 6c. Nobody contacted Amazon or Google for it, so what it says of them is marked believed, and Amazon's page is read by a person in the build's pull request. It decides that an administrator approves every device address and decides for each person who may read and send; that SMTP is built first, and asks the owner again whether to build the Gmail sign-in in 2b, recommending not to (question A1), and, if built, with each administrator's own client (A2); that Amazon's pages are written out as steps (A3); and that a PDF is sent as it is. Revised the same day after its review: see 10.3.)
- [x] 10.2 The design pass of the reader: the chapter pages from the EPUB reader of stage 1c, the allowlist of elements and attributes, the rewriting of links and images, the image serving, the size of a page, each person's place, the content security policy unchanged, and the spec requirements and scenarios. (Written on 2026-12-16: `design.md`, section 6d. Revised the same day after its review: see 10.3.)
- [ ] 10.3 Both designs reviewed by someone who did not write them, and the findings answered in the designs, before 10.4 starts. Also before code, each by a person and on the owner's word: Amazon's help page for documents sent by mail read, and a made-up EPUB with each of the four faults sent to a test Kindle address as it is and repaired (section 6c, "The four faults"); one send through an app password of a test Gmail account (section 6c, "Believed and not confirmed"); and, only if the owner has the Gmail sign-in built (task 10.12), a sign-in with a test Google account to settle what the sign-in believes of Google. (Reviewed on 2026-12-16; the six findings that had to change before code, the seventeen to change and the notes are answered in sections 6c and 6d, each of which ends with where. Task 10.92 is done. Open until the checks by a person above are done.) (2026-12-24, by the owner: nine made-up EPUBs sent through Gmail, `smtp.gmail.com` port 587 with STARTTLS and a sign-in with an app password, to a Kindle address whose approved-sender list holds the Gmail address: a control, and for each of the four faults one file as it is and one repaired. Gmail answered 250 to `MAIL FROM`, `RCPT TO` and the end of each; all nine arrived on the Kindle and open, the four faulty ones too, and no refusal was reported. So the app password route works as the design believed, and Amazon took each fault in its plain form that day: the repaired copy is not built, `design.md` section 6c, "What a person's test settled". Open only for Amazon's help page for documents sent by mail, which nobody reported reading.)

Build:

- [x] 10.4 Download: `GET /books/<id>/file`, an attachment streamed with byte ranges through the file preview's handler and the volume guard, with the type of its format, `Content-Disposition: attachment; filename="<ascii>"; filename*=UTF-8''<percent-encoded>` (HTTP's form, no continuations), `nosniff`, `Cache-Control: no-store`, and the sandboxing policy appended after `axis_web_replace_security_headers()` in the preview's `answer()` for the 200, the 206 and the HEAD answer; sharing the preview's 8 streams; for administrators, and for users with the switch of 10.13 (question A5, default taken). A film's and an episode's preview unchanged (`design.md`, section 6d).
- [x] 10.5 Send to Kindle by SMTP: `src/mail/` (the SMTP client of section 6c: TLS always, STARTTLS required and its answer checked, the certificate against the DNS name set, TLS 1.2 or later, AUTH PLAIN or LOGIN inside TLS only and the codes kept of an answer to AUTH, SIZE as RFC 1870 counts it with `SIZE 0` and `SIZE` alone taken as no limit, one recipient, the time limits, every answer to the final line; the bounded parser of answers with its fuzz target `tests/fuzz/fuzz-mail-smtp-reply.c`; the message of section 6c); every line ending before the final line CRLF; the settings of the session read once for each try; the job `books.send` on its own queue `books.mail` with a concurrency of 1, whose payload is the send's id, keyed `books.send:<id>`, 4 attempts with the queue's back-off, registered with `job_retry_elsewhere` so that the Jobs page refuses its Retry and points to Send again; a getter of the run's lease token on the job context (`axis_job_context_get_lease_token()`); `book_send` and its states exactly as the state table of "The send" says, each change made by one of its four statements (the take, a change under the lease, the end's record, the not-known of another writer); `ending` written in the transaction that checks "At send time" again on the send's own row with the person, the device, the file and the two settings read `FOR SHARE`, and committed before the final line; once the end is begun, the final line's write and the answer's read on the session's own cancellable, and every answer to it classified as step 8 says, a 4xx `failed` and never tried again (question A12); "The end not begun"; a stop request before and after the end; the last try from the job's attempts; the Message-ID's token kept for every try; a restart in each state; `books.send-check` for sends left behind, and for the sends of an import's savepoint that failed; the limits before a send, counted as "What counts" says under the lock `AXIS_BOOKS_SEND_LOCK` and again in the job; the Sending books page with Check the server; the sends card that asks for itself while a send runs; the history's four kinds, which name neither person nor device; the one notice `books.mail` from `book_mail_status`; `books.send` not a remote kind; its review by someone who did not write it. (Built: `src/mail/`, `src/modules/books/axis-books-mail.c` and `axis-books-mail-page.c`, `design.md`, "Stage 2b as built: Send to Kindle"; the file is sent as it is, read once into memory. Its review by someone who did not write it is still to come.)
- [x] 10.6 Reading in the browser: the routes, `/read/<n>/last` among them; the rebuild from the allow-list (`src/import/axis-book-chapter.c`) with the content model of section 6d; the page built of htmx-glib nodes whose text runs are `HtmxFragment`s with their text set and whose void elements are marked void; the check `make check-book-markup` (`tests/tools/check-book-markup.py`, among the checks `make check` runs first) that refuses raw markup calls in the reader's files; the pages of a chapter, cut by text and by nodes; the contents; the images through Axis with the header reader `src/import/axis-book-image.c` (dimensions and frames), a pixel budget for each page, `loading="lazy"` and `decoding="async"`, `no-store`, and the second policy appended with `htmx_response_append_header()`; the container kept in memory for the last 4 files, keyed by the file's identity; `hx-history="false"` on every reader page; the place kept for each person, written only for `Sec-Fetch-Site` `same-origin` or `none`, and "Continue reading"; two renders at once and 8 waiting, four images at once and 16 waiting; the fuzz targets `tests/fuzz/fuzz-book-chapter.c` (seeds of every hostile form in `design.md`, sections 6b and 6d, and a checker of the content model of its own), `fuzz-book-contents.c` and `fuzz-book-image.c`; the reader's rules in `data/web/axis.css`; its review by someone who did not write it. Built (the reader, its tests and fuzz targets, `docs/31-read-or-download-a-book.md`; `design.md`, "Stage 2b as built"); open for the review by someone who did not write it.
- [x] 10.7 The guide page "Read a book, or send it to a Kindle", with its **Verified** note, and the stage's known limits (among them: "sent" means the mail server took it; after a mail server's 4xx or 5xx answer to the end of the message, or a send that Axis cannot tell, pressing Send again can deliver a second copy if the server had in fact taken the first, since Axis takes a refusal as true and never sends a message again by itself (question A12); two persons who hold one address each send on their own (question A13); Amazon's limits and pages are believed; a document that Axis cannot read is sent as it is and Amazon may refuse it; some long KEPUB chapters pass the reader's bound of elements; the book's own CSS and PDF are not shown in the browser, and the MOBI family is shown and sent only through the EPUB copy of stage 2c, section 13). The guide recommends a Gmail account made only for Axis's sending, with an app password given to the deployment from a file, and says why: an app password opens the whole mailbox (believed), and a secret setting is in the database's backups. The Verified note records the content model's pages compared with a browser's tree by a person (section 6d). (The page is `docs/31-read-or-download-a-book.md`, grown with Send to Kindle under the name "Read a book, or send it to a Kindle"; the reader's content model compared with a browser's tree by a person is still not recorded.)
- [ ] 10.8 The repaired copy, exactly as `design.md` (section 6c, "The repaired copy") says: the room for the copies; the filed file read once into `.axis-kindle-<send id>-<run token>-copy`, hashed from the same bytes, its size and SHA-256 checked, and a file with no SHA-256 sent without the check, said, and its SHA-256 recorded (question A11, default taken); the repair reading only that copy; the four faults repaired by byte spans, an `img` with content keeping its content; a document that the reader refuses copied as stored, never edited, counted and said; Axis's first ZIP writer (`mimetype` first and stored, the entries without an edit copied as stored, the edited ones through GIO's `GZlibCompressor` with a CRC-32 of Axis's, bit 11 kept, bit 3 cleared); the copies' names `.axis-kindle-<send id>-<run token>-copy` and `-repaired`, with the run's lease token, known to the volume write layer (`axis_volume_write_kindle_name_valid()`) and not to its temporary names; the work area's tidy leaving the copies whose token is the lease of a send that is not final, and removing the others after its grace time by the name and the send's row, never by an inode alone; the copy read again; each run removing only the copies it made, a run that lost its send included; the filed book unchanged. Fuzz target `tests/fuzz/fuzz-book-kindle-fix.c`, with seeds of each fault, a ZIP bomb, an entry with `..`, a document that is not UTF-8, a document in `windows-1252`, one in UTF-16 and one with an internal subset, asserting what section 6c says. In the review of 10.5. (Not built, by the owner's test of 2026-12-24: Amazon took each of the four faults in its plain form, so files are sent as they are. Kept as the plan for the day Amazon refuses such a file; the tests 10.20, 10.21, 10.25 to 10.29, 10.40, 10.117, 10.119, 10.121, 10.122 and 10.152 wait with it.)
- [x] 10.9 The formats of a send: a book whose only file is a KEPUB says on its page that it cannot be sent to a Kindle by e-mail as it is, and offers no Send to Kindle; a PDF is sent as it is; a MOBI, an AZW or an AZW3 is never sent as it is, and, once stage 2c is built, is sent as its ready EPUB copy (task 13.9; until then, or while its copy is not ready, its page says so and offers no Send). (Was "No converter", changed by the owner's decision of 2026-12-17.)
- [x] 10.10 "Send to <device> when it arrives" on a book's page, each person's own, for their approved devices, off by default (`book_send_wish`); the send made, with its job, in the transaction that records a file filed by an import (a file linked by identification or by hand fulfils no wish), after a savepoint, by an insert with `ON CONFLICT ... DO NOTHING` on the open-send index and one row for each person and address, with `book_send_device_owner` set `IMMEDIATE` there, and `send_not_made` for a wish that makes no send; when the savepoint fails, the file's record committed and the sends made by `books.send-check`; the checks, the format, the limits and the way of sending made when its job begins, and `not_sent` with the reason on the book's page and no notice when one fails; the history's `send_not_made` when a book is handed over or of a format that is not sent. (For a follow: tasks 6.4 and 7.3.) (Built, for a book and for a follow; a book of the MOBI family waits on the job's own tries for its copy, task 13.52.)
- [ ] 10.11 Where to get it: the device address form (the steps to where Amazon shows a Kindle's address and to its approved senders list, written out, with the address Axis sends from), and the SMTP password (the steps of a Gmail app password on an account made only for sending, and a link to the App passwords page of the Google Account). The links' hosts, and Amazon's domain (the one in `@kindle.com`) as the default of `books.device_domains`, in `NAMED_HOSTS` with the code, each link opened by a person first; the tests use `kindle.example`. (Built: the steps written out; `kindle.com` and `myaccount.google.com` in `NAMED_HOSTS`. Open until a person opens the App passwords link from a running Axis.)
- [ ] 10.12 The Gmail sign-in. **Deferred: not built in stage 2b** (question A1, default taken); built only on the owner's word, after stage 2b, as section 6c, "The Gmail sign-in: designed and deferred" says: each administrator's own Desktop app client; the authorization code with PKCE and the loopback address pasted back, never listened on; the scopes `openid`, `email` and `gmail.send`, checked, with the long name of `email` (ending in `/auth/userinfo.email`) taken as `email`; the ID token's `aud`, `iss` and `email_verified` checked and its `email` passing the rule of a device address; the refresh token an internal secret setting and `book_mail_signin` in a migration of its own; a refresh whose answer was lost tried again with the same token, and `invalid_grant` losing the sign-in with the notice of the mail server; the send through the Gmail API under the mail traffic kind, `ending` before the request, and a 429 or a 503 after it `not_known`; the steps and the link for a Google client (with its `NAMED_HOSTS`); its spec requirements and scenarios. Its own pull request, reviewed by someone who did not write it, with the tests 10.65, 10.66, 10.32 and 10.140 to 10.142.
- [x] 10.13 Who may: the switch "May read and send books" on a person's page under Users (`app_user.books_in_hand`, off by default; question A4), shown only while the Books module is on; device addresses on each person's account page, with the rule of a device address (`axis_book_device_address_check()`, no `%`), names without bidirectional controls, `books.device_domains` and its warning; the approval list on Sending books with Approve, Refuse and Revoke, each recorded, and "also a device of" for an address that two persons hold; the addresses that an administrator approved for themselves back to waiting when they are made a user. The switch is built (a row action on the Users page, `design.md`, "Stage 2b as built"); the device addresses and the approval list come with the mail client. (Devices, approvals and the demotion built with the mail client.)
- [x] 10.14 The container code of the EPUB reader split out of `src/import/axis-book-file.c` into `src/import/axis-book-epub.c`, adding the manifest, the spine, the navigation document, the NCX and `rendition:layout`; the import's reader reads what it read before, and its tests and fuzz seeds pass unchanged.
- [x] 10.15 The XHTML mode of the bounded XML reader (`src/indexer/axis-indexer-xml.c`): one document type declaration without an internal subset, the 253 named references of XHTML 1.0 from a fixed table, the byte spans for the repair; off for the indexers, whose tests pass unchanged; seeds of the mode in `tests/fuzz/fuzz-indexer-xml.c`.
- [x] 10.16 The mail traffic kind in `src/core/axis-outbound.h`, of the kinds the scope "internet" binds; the SMTP connection through `axis_outbound_connect()` (built by task 11.3), with TLS begun on an open connection for STARTTLS, which it does not do yet; "Mail for books" on the Outbound network page; the other kinds unchanged. (`axis_outbound_start_tls()` begins TLS on an open connection.)
- [x] 10.17 Migration `books_in_hand`, with the columns, keys, unique constraints, CHECK constraints, delete rules and indexes of `design.md`, section 6c, "What is stored" (among them, after the second reading: `UNIQUE (id, user_id)` on `book_device`; the keys `(device_id, user_id)` of `book_send_wish`, CASCADE, and of `book_send`, `book_send_device_owner`, deferred; `address_key` and `message_token`; the open-send index on the file, the person and the address; `tries` with no upper bound; `server_code` from 200 to 559; `ending_at` one way; `lease` set in `preparing`, `sending` and `ending`): `book_device`, `book_send`, `book_send_wish`, `book_place`, `book_mail_status`, `app_user.books_in_hand`, and `book_event_kind` replaced with `sent_to_device`, `send_failed`, `send_not_known` and `send_not_made`. `book_mail_signin` is 10.12's own migration. Split (`design.md`, "Stage 2b as built"): `20261217025830_books_in_hand.sql` holds `app_user.books_in_hand` and `book_place`; the mail client's tables come in a migration of their own. (The mail client's tables: `20261224020458_books_mail.sql`, with `book_send.conversion_id`.)

Tests, `books` (the mail client, `design.md` section 6c):

- [ ] 10.20 `/book-file/kindle-fix/repaired-copy`: A repaired copy.
- [ ] 10.21 `/book-file/kindle-fix/hostile`: A copy that cannot be repaired (and each fuzz seed).
- [x] 10.22 `/web/books/mobi-not-sent`: A MOBI whose EPUB copy is not ready, or could not be made, offers Download and no Send, and says why (with a ready copy, task 13.51).
- [x] 10.23 `/books/kindle/send-when-it-arrives`: Sent when it arrives (one send, made in the import's transaction).
- [x] 10.24 `/books/kindle/send-when-it-arrives-off`: Off by default.
- [ ] 10.25 `/book-file/kindle-fix/untouched`: Entries copied as they are.
- [ ] 10.26 `/book-file/kindle-fix/never-changes`: The unique identifier, the manifest, the spine, the text of every document and every image are the same in the copy.
- [ ] 10.27 `/book-file/kindle-fix/not-utf8`: A chapter without a declaration that is not UTF-8 stops the send with the reason.
- [ ] 10.28 `/book-file/kindle-fix/body-id-link`: A link to a body's id, in the NCX, the navigation document and a chapter, loses its fragment and nothing else.
- [ ] 10.29 `/book-file/kindle-fix/language`: A missing, an empty and a malformed language tag are set in the order the design gives; a three-letter code with no two-letter form is written as it is; a well-formed tag is left; with no language known, nothing is sent.
- [ ] 10.40 `/book-file/kindle-fix/filed-unchanged`: After a send that is sent, failed or not known, the filed file's SHA-256 is the same and the work area holds nothing of the send.
- [x] 10.41 `/books/devices/waits-for-approval`: An address waits.
- [x] 10.42 `/books/devices/domain-refused`: Another domain (and the warning when a domain is added).
- [x] 10.43 `/books/devices/own-only`: Another person's device.
- [x] 10.44 `/books/devices/approved-by-admin`: An administrator's approval is recorded with who and when, and a send to the address is then queued.
- [x] 10.45 `/books/devices/revoked`: An address revoked after a send was queued is not sent to, and the send fails with the reason.
- [x] 10.46 `/web/books/rights`: A user without the switch (and Read, Send and Download for an administrator, a user with the switch and a requester). The reading and Download part is in `/web/books/read-rights` and `/web/books/download`; Send comes with the mail client.
- [x] 10.47 `/mail/smtp/no-starttls`: No STARTTLS.
- [x] 10.48 `/mail/smtp/wrong-certificate`: A wrong certificate.
- [x] 10.49 `/mail/smtp/starttls-injection`: A byte after the answer to STARTTLS ends the session.
- [x] 10.50 `/mail/smtp/capabilities-again`: After STARTTLS, `EHLO` is sent again, and AUTH offered only before TLS is not used.
- [x] 10.51 `/mail/smtp/accepted`: Taken by the server.
- [x] 10.52 `/mail/smtp/lost-after-end`: Lost after the end of the message.
- [x] 10.53 `/mail/smtp/temporary`: A 4xx before the end of the message, an answer that does not come in time, or one that cannot be read before the end, is tried again on the queue's back-off, at most three times, then fails.
- [x] 10.54 `/mail/smtp/auth-refused`: A sign-in refused (and `534 5.7.9` keeps both codes and says that an app password is needed).
- [x] 10.55 `/mail/smtp/size`: A message larger than the server's SIZE is not sent, and the page names the server's limit; `SIZE 0` and `SIZE` alone fall back to `books.mail_max_bytes`; the encoded size is compared and sent with `MAIL FROM`.
- [x] 10.56 `/mail/message/header-injection`: A title made to add a header.
- [x] 10.57 `/mail/message/shape`: One recipient, the fixed subject, a text part and the attachment, base64 lines of 76 characters, no line over 998 bytes.
- [x] 10.58 `/mail/secrets/nowhere`: Every path, at the debug log level. (The send refused at its recipient, with the password said back by the server, at every log level the tests record; not each fault forced.)
- [x] 10.59 `/mail/secrets/no-command-line`: A send starts no program.
- [x] 10.60 `/books/kindle/limits-before-send`: Too large.
- [x] 10.61 `/books/kindle/per-person-day`: The day's sends (the counted states, a send tried three times counted once, 1,000 posts at once making 20 sends, and a send when it arrived past the limit `not_sent`). (36 posts at once, of six books, with a limit of four, make four sends; one after another, five.)
- [x] 10.62 `/books/kindle/again`: A second send of one book to one device within 24 hours asks to confirm.
- [x] 10.63 `/books/kindle/one-at-a-time`: Two sends queued together run one after the other (on `books.mail`; `axis-worker` cannot claim one).
- [x] 10.64 `/books/kindle/pdf-as-it-is`: A PDF is sent as it is, with no repair; a KEPUB is not sent; and a MOBI and an AZW3 are never sent as they are, only as their EPUB copy (task 13.51).
- [x] 10.67 `/web/books/send-state`: The book's page says "the mail server took it", "cannot tell" or why it failed, that Amazon may still refuse it, and the documents copied unchecked; the card asks for itself again only while a send runs; the warning beside Send again after a send whose end was begun, and none after a failure before it.
- [x] 10.68 `/web/books/notice-mail-server`: A sign-in refused makes one notice that names the mail server and links to Sending books, and a check that passes ends it; a person's failed, not-known or not-sent send makes no notice.
- [x] 10.100 `/books/devices/address-form`: An address made to add a recipient (each form of section 6c's test refused as a device address and as `books.mail_from`, stored in lower case, refused by the list of domains, and refused from a row altered in the database).
- [x] 10.101 `/books/devices/name-form`: A device name with a bidirectional control is stored without it; a name that differs only in case is refused.
- [x] 10.102 `/books/devices/shared-address`: An address that another person holds is taken and marked "also a device of" that person.
- [x] 10.103 `/books/devices/demoted`: An administrator made a user: their own approvals wait again.
- [x] 10.104 `/web/books/device-ids-of-others`: Another person's device id in a wish, a send or a removal is answered as one that does not exist.
- [x] 10.105 `/web/books/mail-off`: Sending off: no Send, a posted send refused, an arrival `not_sent` with the reason.
- [ ] 10.106 `/mail/smtp/tls-version`: A server that agrees only TLS 1.1 is left before AUTH or MAIL. (Not tested: the system's TLS library refuses TLS 1.1 before Axis's own check of the version.)
- [x] 10.107 `/mail/smtp/no-auth-mechanism`: Neither AUTH PLAIN nor AUTH LOGIN while a user is set: the session is left and the send fails with the reason.
- [x] 10.108 `/mail/smtp/host-name`: An IP address as `books.smtp_host` is refused.
- [x] 10.109 `/mail/smtp/final-answer`: The answer to the end of the message (2xx sent; 4xx and 5xx failed with the code, never tried again, and the warning beside Send again; 3xx, each code the parser refuses, an unreadable answer, no answer and a lost connection not known; every code recorded passing the CHECK; exactly one end of data each).
- [ ] 10.110 `/books/kindle/ending-fenced`: A run that lost its lease, or whose send is no longer `sending`, does not send the final line (and removes only its own copies). (Not tested on its own: the take and the change under the lease fence it, `/books/kindle/restart-in-each-state`.)
- [x] 10.111 `/books/kindle/restart-in-each-state`: A restart while the end is being sent (and a restart in `queued`, `preparing` and `sending` giving exactly one message; a 250 that reaches the run that wrote `ending` after another writer recorded `not_known` recorded as `sent`). (In `ending` and in `sending`.)
- [x] 10.112 `/books/kindle/revoked-during-session`: A device revoked while the message is written (and a switch turned off, a device removed, sending turned off). (A revocation; the switch, a removal and sending off are checked by the same transaction, not each tested.)
- [ ] 10.113 `/books/kindle/removed-during-send`: The book, its file, the device and the person removed while a send is `queued`, `sending` and `ending`. (Only the device removed while the send is queued is tested.)
- [x] 10.114 `/books/kindle/left-behind`: A send left in `ending` with no job becomes `not_known`, and one left in `preparing` becomes `failed` ("interrupted", or "cancelled" when its job was cancelled), also by the person's next post of the same send. (By `books.send-check`; by the next post, not tested.)
- [x] 10.115 `/books/kindle/schema`: The unique constraints and CHECKs of the migration refuse what section 6c says (and, after the second reading: no lease in `preparing`, `sending` or `ending`, no `ending_at` in `ending`, a `server_code` of 600 or 260, an `address_key` not of 32 bytes; a `failed` send with `ending_at` taken).
- [x] 10.116 `/books/kindle/per-installation-day`: `books.sends_per_day`.
- [ ] 10.117 `/books/kindle/no-room`: Too little room is tried again on the schedule, uses a try, and fails with the reason.
- [x] 10.118 `/books/kindle/hash-check`: The file changed after it was filed (and the file read once, a file replaced after the copy never read again, and a file with no SHA-256 sent, said and recorded).
- [ ] 10.119 `/books/kindle/copy-tidy`: The tidy leaves the copies of a running send whose token is its lease, removes those of a final send and of an earlier run, and handles `.axis-partial-` files on Movies and TV volumes as before.
- [x] 10.120 `/web/books/history-private`: A send in History names neither person nor device; the sends card shows a send to its person and to administrators only.
- [ ] 10.121 `/book-file/kindle-fix/zip-flags`: Bit 11 kept and bit 3 cleared; an `img` without a source that holds text keeps the text.
- [ ] 10.122 `/book-file/kindle-fix/unreadable-document`: A chapter in another encoding.
- [x] 10.123 `/books/kindle/arrival-not-sent`: Not sent when it arrived (a device that waits or was revoked, a switch off, the limit reached: `not_sent`, nothing sent, no notice).
- [x] 10.124 `/books/kindle/arrival-only-import`: A file linked by identification or by hand fulfils no wish.
- [x] 10.137 `/web/books/check-server`: Check the server says what it found, sends no message, and runs at most once a minute.
- [x] 10.125 `/web/users/books-switch-unchanged`: The switch shows only while Books is on, and a change of role or of the switch leaves every other column of the person as it was.

Tests, `books`, from the second reading of section 6c (task 10.92):

- [ ] 10.143 `/books/kindle/stop-while-ending`: A Cancel, a shutdown and a lost lock while the end is answered: the run waits on the session's own cancellable; sent, failed on the server's refusal, or not known, never anything else; one end of data (M1). (A Cancel while the end is answered is tested; a shutdown and a lost lock are not.)
- [ ] 10.144 `/books/kindle/cancel-before-ending`: A Cancel in `preparing` and in `sending` makes the send `failed` ("cancelled") at once and frees the open-send index; a Cancel of a job no run holds is ended by `books.send-check` or the next post (M1). (Not tested in full.)
- [x] 10.145 `/web/jobs/send-retry-elsewhere`: The Jobs page refuses Retry of a `books.send` job, points to Send again, and leaves its attempts as they were; `books.send-check` is retried as itself (M1, S8). (The kind is registered with its sentence; the Jobs page's refusal is the shell's, tested there.)
- [x] 10.146 `/mail/smtp/reply-codes`: The parser reads codes from 200 to 559 with a second digit from 0 to 5, refuses the rest as unreadable, and its fuzz target has a seed of each (M3).
- [ ] 10.147 `/books/kindle/arrival-never-fails-import`: The second reading's sequence records the file and sends the new file; two wishes of one person and one device make one send; an open send of the same file, address and person makes none and adds `send_not_made`; a failed savepoint leaves the file recorded and `books.send-check` makes the send (M4). (A savepoint that fails, the check that then makes the send, and two wishes that make one send are tested; the open send of a removed file is not.)
- [ ] 10.148 `/books/kindle/take-and-records`: The four statements: the take only with the job held and never from `ending`; a change under a lost lease finds no row; `not_known` by another writer keeps the lease; the end's record from `ending` and `not_known` with no job's clause (M5). (Only through the restarts.)
- [x] 10.149 `/books/kindle/end-not-begun`: A commit of `ending` that returns an error after it committed: no final line, the send back to `queued` with a try used and `ending_at` null, or `failed` on the last attempt (S1).
- [ ] 10.150 `/books/kindle/at-send-time-locked`: A revocation, a demotion, the switch and the domains changed just before the transaction that writes `ending` reads its rows stop the final line; one made while it holds them waits for its commit; a person's removal waits and does not deadlock (S2). (Not tested: the transaction reads its rows FOR SHARE in a removal's order.)
- [x] 10.151 `/mail/message/line-endings`: Only CRLF pairs before the final line, and a stand-in that also ends data at a bare LF finds the end only at the final line (S3).
- [ ] 10.152 `/books/kindle/copies-by-token`: Two runs of one send: each run's copies hold its token, the run that lost the send removes only its own, and neither removes the other's (S4).
- [x] 10.153 `/books/kindle/message-id-kept`: One Message-ID for every try of a send; a new one for Send again (S5). (Four tries of one send carry one Message-ID; a new send has a new token by the column's default.)
- [x] 10.154 `/books/kindle/device-owner-tied`: A send or a wish whose device is another person's is refused by the database; removing a device or a person leaves no device number on a send, in either order of the keys' actions (S6).
- [x] 10.155 `/books/kindle/same-address`: A device removed and added again opens no second send of the book and is asked to confirm; two persons with one address each send (S7, question A13).
- [ ] 10.156 `/books/kindle/tries-from-attempts`: A graceful stop uses no try and a kill uses one; the last try is the job's fourth attempt; `tries` past 10 is stored (S8). (The last try is the fourth attempt, tested by `/mail/smtp/temporary/send`; a graceful stop and a kill are not.)
- [ ] 10.157 `/mail/smtp/settings-per-try`: Settings changed during a session apply from the next try (S10). (Not tested: the settings are read once when a try begins.)

Deferred with 10.12 (not in stage 2b):

- [ ] 10.65 `/books/kindle/gmail-paste`: A pasted address with another state, port, host or path is refused, and one with the attempt's state signs in and keeps the refresh token only as the internal secret.
- [ ] 10.66 `/books/kindle/gmail-scope`: A grant without `gmail.send`, or with a scope outside the four named, is refused and its token revoked.
- [ ] 10.140 `/books/kindle/gmail-id-token`: An ID token of another `aud`, without `email_verified`, or whose `email` fails the address rule ends the sign-in.
- [ ] 10.141 `/books/kindle/gmail-renew`: A refresh whose answer was lost is tried again with the same token; `invalid_grant` loses the sign-in with the notice.
- [ ] 10.142 `/books/kindle/gmail-after-request`: A 429 or a 503 after the request went out is `not_known`; a request never sent is tried again.

Tests, `books` (the reader, `design.md` section 6d):

- [x] 10.70 `/book-read/chapter/script-and-style`: A chapter with script.
- [x] 10.138 `/book-read/chapter/attributes`: Only the allow-list's attributes, each within its range, and Axis's own `loading` and `decoding` on every `img`.
- [x] 10.71 `/book-read/chapter/addresses`: An image on another host (and `javascript:`, `data:`, `vbscript:`, `file:`, `//` and `http` addresses make no link and no image; an outside link's address is shown as text, without bidirectional controls).
- [x] 10.72 `/book-read/chapter/htmx-and-ids`: `hx-...`, `data-hx-...`, `sse-...` and `name` are gone, ids are `bk-N`, and the content is under `hx-disable`.
- [x] 10.73 `/book-read/chapter/doctype-entities`: A document type with an internal subset (and a chapter with `<!DOCTYPE html>` or XHTML 1.1's declaration is shown with its named references read).
- [x] 10.74 `/book-read/chapter/objects`: Frames, objects, sound, video, canvas, MathML, forms and their fields give placeholders or their text; the SVG cover form gives its image.
- [x] 10.75 `/book-read/chapter/content-model`: Each row of the content model gives the exact HTML Axis must write.
- [x] 10.76 `/book-read/chapter/links-inside`: A link to another chapter, to an id on another page of the chapter, and to an id in another chapter reach the right page and place; Next passes a spine item that is not XHTML.
- [x] 10.77 `/book-read/chapter/bounds-and-pages`: A chapter past each bound is not shown, one at the bounds is, and a chapter of 300 KiB of text, and one of 99,000 empty `br` elements, are cut into the same pages every time.
- [x] 10.78 `/book-read/image/checked`: Not an image (and only checked images are served, with their proved type, `nosniff`, `no-store` and both policies; an item not in the manifest and another file's number give 404).
- [x] 10.79 `/book-read/contents`: The navigation document, else the NCX, else the spine, within their bounds, with targets outside the spine as text, and the note for a book laid out page by page.
- [x] 10.80 `/web/books/read-place`: Continue reading, and a link from another site (a place starts again when the book's file changed; `?to=` and `/last` write nothing; a page asked `cross-site` writes nothing; places go with their person and their book).
- [x] 10.81 `/web/books/read-rights`: An administrator, a user with and without the switch, a requester, the module off, a book handed over, and the image route with another book's file number.
- [x] 10.82 `/web/books/read-not-epub`: A PDF (and a MOBI and an AZW3; a locked EPUB and a chapter that cannot be shown say why and offer Download). (Stage 2c keeps its case of a MOBI and an AZW3 whose copy is not ready, and adds a ready copy, task 13.49.)
- [x] 10.83 `/web/books/read-csp`: Every reader page carries `AXIS_WEB_CSP` unchanged and alone; the image answers and the file's 200, 206 and HEAD answers carry the sandbox policy as a second policy.
- [x] 10.84 `/web/books/read-busy`: A third render at once waits and past 10 seconds answers 503; a request beyond the eight waiting answers 503 at once; a fifth image waits, and past its sixteen answers 503.
- [x] 10.85 `/web/books/download`: Download is an attachment with `filename` and one `filename*=UTF-8''`, the type of its format, `nosniff` and the sandbox policy, streamed through the volume guard; a ninth stream answers 503.
- [x] 10.126 `/book-read/chapter/text-runs`: Text that looks like markup (mixed content in its order, text escaped, void elements void, and `make check-book-markup` refusing a raw markup call in the reader's files).
- [x] 10.127 `/book-read/chapter/xhtml-mode`: A chapter that declares another encoding, one in UTF-16, and one with a second document type declaration are not shown, and say why.
- [x] 10.128 `/indexer-xml/xhtml-mode-off`: With the mode off, a document type declaration and a named reference are refused as before.
- [x] 10.129 `/book-read/image/animated`: Too many frames, or too many pixels across its frames, give 404.
- [x] 10.130 `/book-read/image/budget`: Past 100 images or 200 million pixels on a page, later images are their `alt`; every `img` is lazy and decoded asynchronously.
- [x] 10.131 `/book-read/container-cache`: A second image of a file does not read its directory again; a file replaced or changed is read again.
- [x] 10.132 `/web/books/read-numbers`: A number with a leading zero, `0` or 10 digits answers as an address that does not exist; a `?to=` too long or not UTF-8 leads to the first page.
- [x] 10.133 `/web/books/read-previous-last`: Previous on an item's first page links to the previous item's `/last`, which reaches its last page, or says why it cannot be read.
- [x] 10.134 `/web/books/read-no-history`: Leaving a chapter through the search box (every reader page has `hx-history="false"` outside the `hx-disable` container, and `no-store`).
- [x] 10.135 `/web/preview/unchanged`: A film's and an episode's preview carry the headers they carried before.

Tests, `outbound-binding`:

- [x] 10.90 `/outbound/mail/interface-down`: Mail while the interface is down. (In a network namespace, by the server's name and by its address, with TLS and with STARTTLS: the binding's error at once, nothing sent by any interface; added for the review's N7.)
- [ ] 10.91 `/outbound/mail/local-relay`: A relay on the local network.
- [ ] 10.136 `/outbound/kinds-unchanged`: The kinds that existed before bind as before, and the Outbound network page lists "Mail for books".

Tests, `web-shell`:

- [ ] 10.30 `/web/books/device-address-where`: A Kindle's address.
- [ ] 10.31 `/web/books/mail-app-password-where`: An app password (with the steps for an account made only for sending).
- [ ] 10.32 `/web/books/gmail-client-where`: A Google client. (Deferred with 10.12.)

A second reading, before the mail client's code:

- [x] 10.92 A second reading of the revised designs' state table (`design.md`, section 6c, "The send") and data model (section 6c, "What is stored", with "A send when what it names is removed", and section 6d, "The place kept") by someone who wrote neither the designs nor their revision, before any code of 10.5, 10.8, 10.10 or 10.17; its findings answered in the design. (Read on 2026-12-16 against the job queue's code. Its five findings to change before code (M1 to M5) and ten to change (S1 to S10) are resolved in this revision of section 6c, each with a named test (10.143 to 10.157, and 10.109, 10.111, 10.114, 10.115, 10.119 changed), and "The second reading's findings, and where each is answered" says where. Default of question A12 changed to (b), no retry after a 4xx to the end of the message; question A13 added. Nothing in section 6d changed.)

The review of the code, after the mail client was built:

- [x] 10.158 The code of the mail client and the sends (tasks 10.5, 10.9, 10.10, 10.13, 10.16 and 10.17) reviewed on 2026-12-23 by an automated reviewer, an AI agent session that wrote none of it (no person), against section 6c; its findings fixed, each with a test seen to fail without its fix (`design.md`, "Stage 2b as built: Send to Kindle", "The review of Send to Kindle's code"). **(review)**
- [x] 10.159 `/mail/secrets/kept-before-the-cut` and `/mail/secrets/nowhere/across-the-cut` (in `test-mail` and in `test-books-kindle`), and the seeds `secret-across-the-cut`, `secret-at-the-cut`, `secret-part` and `secret-in-auth` of `fuzz-mail-smtp-reply`, whose property now covers what is kept: the password and the AUTH lines' base64, whole and in parts of 8 bytes or more, and the password in capitals among the mechanisms of AUTH, blanked out before any cut (M1, N8).
- [x] 10.160 `/books/kindle/follow-after-retention`: an arrival's send is made up for only within 2 days of the file's record, never after the history's clean-up removed its send (S1).
- [x] 10.161 `/mail/smtp/time/answer-in-all`, `end-in-all`, `quit-in-all`, `session-in-all`, `handshake-in-time`, `message-in-session`, and `/books/kindle/check-in-time`: one deadline for each whole answer, the STARTTLS handshake, `QUIT`, and the whole session with the message; Check the server 30 seconds in all, which its page says (S2).
- [x] 10.162 `/mail/smtp/early-answer`, `/mail/smtp/drop-in-the-message` and `/books/kindle/before-the-end`: an answer or a close before the end of the message is never the end's answer, and the send is tried again, never not known (N1).
- [x] 10.163 `/books/kindle/size-seen-forgotten`: a SIZE seen is named in the refusal with Check the server, and forgotten after a day (N2; `book_mail_status.size_seen_at`).
- [x] 10.164 `/web/jobs/send-retry-elsewhere`: the Jobs page says its refusal of Retry once (N3).
- [x] 10.165 `/books/kindle/wish-refused`, `/web/books/mail-off/page` and `/books/kindle/send-when-it-arrives-series/choice`: no wish "when it arrives" while sending is off, and a follow that does not exist is not found (N4, N5).
- [ ] 10.166 One send at a time only by the queue's default (N6): a concurrency of `books.mail` above 1 runs more. Left as a known limit (`openspec/project.md`).

Out of scope for now: an OPDS catalogue served by Axis (offered and not chosen; it may come later), Kobo and KOReader sync, shelves, any converter but stage 2c's (section 13), the Gmail sign-in until the owner asks for it (10.12), and what sections 6c and 6d leave out.

## 13. Stage 2c: the MOBI converter (hard, after the reader of stage 2b; before or after its mail client)

Decided by the owner on 2026-12-17 ("yes to build it"). `design.md`, section 6e, is the design: a helper of Axis's own that links libmobi and a second that rebuilds what it writes into a clean EPUB, both run only in the helpers' sandbox; the daemon reads only the finished EPUB, with its reader as it is; a derived copy in `.axis-converted`, never a file of the book. Axis converts nothing else, nothing to MOBI or AZW3, takes no `.prc` file, and never removes DRM. It needs stage 1c and the reader and Download of stage 2b, which are built, and not the mail client (task 10.3 waits on the owner), so it can be built first; Send to Kindle takes the copy when both are built (13.51).

Before code:

- [x] 13.1 The owner's questions C1 to C9 (section 6e) are read; each default is built unless the owner changed it.
- [x] 13.2 The design of section 6e reviewed by someone who did not write it, before any code: the helper's run and its profile, the normaliser's rules and its mending mode, the copy's place and state table, libmobi in the image and its licence, and the threats; its findings answered in the design, each with a named test. **(review)** (Read on 2026-12-17 against the code of the readers, the sandbox, the job queue, the storage layer and libmobi v0.12. Its six findings to change before code (M1 to M6) and eighteen to change (S1 to S18) are resolved in this revision of sections 6e and 6f, each with a named test (13.58 to 13.91, 14.20 to 14.22, and 13.20 to 13.57 and 14.12 changed); "The review's findings, and where each is answered", at the end of section 6e, says where. Question C9 added; C1 to C8, D1 and D2 say what the review adds.)
- [x] 13.14 A second reading of the revised sections 6e and 6f by someone who wrote neither the design nor its revision, before any code of 13.5 to 13.7, limited to three parts: the text check ("The checks of the result"), the outcome table ("The outcome of a run", with the self-test), and the build ("libmobi in the build and the image", with "Fuzzed and run under sanitizers"); its findings answered in the design, each with a named test. **(review)** (Read on 2026-12-17, with measurements: the fixed list of libmobi's sources builds, links and converts the trial's 360 files byte for byte as libmobi's own build does, and refuses libmobi's own locked sample, which that build converts; an approximation of the text check passes 360 of 360. Its findings, nine to change before code (O1 to O6, B1, B2, T1) and thirteen more (O7 to O10, B3 to B5, T2 to T7), are resolved in this revision of section 6e: "The outcome of a run" rewritten as five rules and a complete table, the helpers' reads and limits, the build's three folders and flags, the made-up check, the mending mode's readings of HTML, and the text check; each is in the table at the end of section 6e with its test (13.92 to 13.107, and 13.20, 13.24 to 13.29, 13.39, 13.43, 13.59, 13.65 to 13.69, 13.71, 13.72 and 13.86 changed). Questions C10 and C11 added. No third reading: task 13.12 attacks the outcome table, the text check and the path of a locked file.)

Build:

- [x] 13.3 libmobi in the build and the image, by Axis's own make rules: the submodule `deps/libmobi` at the commit of its tag v0.12; `LIBMOBI_SOURCES`, the thirteen sources of section 6e, without `encryption.c`, `randombytes.c`, `sha1.c` and `miniz.c`; `deps/libmobi-config/config.h`, `deps/libmobi-config/no-drm.c` and `deps/libmobi-config/NOTICE`; `deps/libmobi.pin` (the line `tag`, the line `commit`, the SHA-256 of each source, header and `COPYING` that the build reads, and after the line `test` libmobi's `tests/samples/sample-drm-v1.mobi`, checked and never compiled or installed), checked by `sha256sum --check` before anything of libmobi is compiled; the message for an empty `deps/libmobi` in the host's build and in the `container` target; `deps/patches/libmobi/`, in the plain form of `diff -u`, applied with `patch -p1` to a copy in the build's folder, with `0001-cp1252-to-utf8.patch`; the flags and the link of section 6e (`-fPIC`, `-fvisibility=hidden`, the hardening flags in a release build, never `$(CSTD)` or `$(WARNINGS)`, `-std=gnu99` last, `libmobi.so.0` with full RELRO, `-z defs` and `-lz`); three builds from the one list: the plain helpers and library in `$(OUTDIR)/helpers/` from `$(OUTDIR)/helpers-obj/`, never with `$(CFLAGS_SAN)` or `$(LDFLAGS_SAN)`, the normaliser's Axis sources compiled again there; the sanitized ones in `$(OUTDIR)/helpers-sanitized/` only when `ASAN=1` or `UBSAN=1`, built and run by `make check-book-convert-sanitizers`, which `make check` (with no shard) and `make check-without-tests` run after the test programs and `make test` never does; and the fuzz build with `LIBMOBI_FUZZ_CFLAGS`; the helpers linked with RUNPATH `$ORIGIN`; `make install` into `$(PREFIX)/lib/axis/helpers/` and `$(PREFIX)/share/doc/axis/third-party/libmobi/` (`COPYING`, `deps/libmobi-config/GPL-3.0.txt`, `NOTICE`, the header, the patches, the pin and the pinned sources, not the test file); `tests/check-release.sh` (`make check-release`) on both helpers and the library. The repository's check of made-up values lets the real values in and nothing else: `tests/tools/made_up.py` gains libmobi's author's domain in `NAMED_HOSTS` with its comment, and `tests/tools/check-made-up.py` gains `PIN_FILES` and `PIN_COMMIT` (the pin's `commit` line, in the pin only) and three cases in its `--self-test` (section 6e, "The repository's check of made-up values"). The Containerfile's build stage and `tests/ci-packages.sh` gain `zlib1g-dev` and `patch`; the runtime stage copies `/usr/lib/axis/helpers/` and `/usr/share/doc/axis/third-party/` and runs both helpers' `--version` and `--self-test`; `COPYRIGHT` names libmobi. The pull request says what the owner's local deploy script needs (section 6e, "The local deploy"). **(hard)**
- [x] 13.15 The helpers' sandbox, for every run of `axis_probe_run()` (`src/probe/axis-probe-run.c`, question C11): `RLIMIT_CPU`'s hard limit the soft one plus 5 seconds, so that the CPU limit ends a run with SIGXCPU; `1000` written to `/proc/self/oom_score_adj` in the child before the sandbox, a failed write ignored; the comment of `axis_probe_run_crashed()` and `tests/test-probe-run.c` kept true. **(hard)** (Built for the MOBI converter's two helpers only, through the run's fields `cpu_grace` and `oom_first`, which every other caller leaves at today's behaviour; question C11 stays open: "Stage 2c as built".)
- [x] 13.4 The ZIP writer, `src/import/axis-book-zip-write.c`, shared with the repair of task 10.8 (built here when 10.8 is not built yet, and used by it): `mimetype` first and stored, entries deflated through GIO's `GZlibCompressor` with a CRC-32 of Axis's, fixed times, no ZIP64, bounds on entries and sizes; written to a descriptor. Both helpers link it.
- [x] 13.5 The converter, `clients/book-convert/` (`axis-book-convert`, with `axis_book_convert_run()` in `axis-book-convert-run.c` for the fuzz target): SIGXFSZ, SIGXCPU and SIGPIPE set to their default action first, and `EFBIG` ended with `raise(SIGXFSZ)`; the file read from descriptor 3 only, whole, with `read(2)`, at most 256 MiB (more exits 13), every read checked and any error exit 14 before libmobi sees a byte, then given to libmobi through `fmemopen()`; a KFX container's first bytes and a print replica exit 11; the encryption field of the first record 0 and of a hybrid file's KF8 record 0, any value but 0, and `MOBI_FILE_ENCRYPTED`, exit 10, with the test hook that only the tests set; the import's `read_mobi()` reads a hybrid file's KF8 record 0 too, found through its EXTH record 121, and refuses it as locked; no function of libmobi's for DRM named; `mobi_parse_rawml_opt()` with `parse_toc` and `reconstruct` and without `parse_dict`; the raw EPUB in the layout of libmobi's tool's `-e` to descriptor 4, within 10,000 entries; exit codes 0 and 10 to 14 (`MOBI_MALLOC_FAILED` and a large buffer that `g_try_malloc()` cannot get exit 13; any `errno` of reading descriptor 3 or of writing, flushing or closing descriptor 4 exits 14); `--version` with Axis's version and commit, `AXIS_BOOK_CONVERTER_VERSION`, and libmobi's version, commit and patches; nothing written to standard output but `--version`'s line; `--self-test` on its built-in made-up files; standard error at most 4 KiB, at the debug level only, with control characters taken out. **(hard)**
- [x] 13.6 The mending mode of `src/indexer/axis-indexer-xml.c`: the XHTML mode with the three readings of HTML of section 6e (the names of elements and attributes without a prefix lowered to ASCII lower case; the void elements ended at once and their end tags skipped, neither counted as a mend; a numeric reference to 128 to 159 read as windows-1252's character in `decode()`, the five undefined values as U+FFFD, and a count of the references that gave a C1 control, for the text check) and the three mends of section 6e (an XML declaration after the start; an end tag that matches nothing; an end tag that ends the elements above its own), each end that a mend makes marked in the events, and their count, at most 10,000 in a document; processing instructions skipped as before and not counted; a flag that only the normaliser sets; the indexers', the reader's and the repair's tests unchanged. **(hard)**
- [x] 13.7 The normaliser, `src/import/axis-book-normalise.c` (`axis_book_normalise_run()`, in the fuzz library), and its helper `clients/book-normalise/` (`axis-book-normalise`): SIGXFSZ, SIGXCPU and SIGPIPE set to their default action first, and `EFBIG` ended with `raise(SIGXFSZ)`; the raw EPUB from descriptor 3 through a source of its own that records every failed read (one failed read: exit 14, whatever the reader said), the package's words from descriptor 5, the new EPUB to descriptor 4; its bounds (64 MiB and 1,000,000 elements a part, 256 MiB in all, 2,000,000 elements a pass, 100,000 targets, 10,000 mends a part, 5,000 parts); two passes, one raw part's tree at a time; large buffers by `g_try_malloc()` (exit 24 when one cannot be had); the converter's rules in the rebuild of section 6d behind a flag that only the normaliser sets (no namespace read as XHTML; other namespaces unwrapped, `mbp:pagebreak` a split mark, `svg:` and `math:` placeholders; a U+0020 at each end of an unknown element unwrapped that held text; the `alt` of an `img` whose `src` names no entry written as a note; content in a table outside its cells put into a cell where it stands; ids only for targets, `bk-N` in each part; links made by Axis; notes in `book-note` and `book-address`); the split of section 6e (marks, recursive opening, wrappers, the cut, size, no block cut, joining, 5,000 parts); images through `axis-book-image.c`; the contents; the package document (one `dc:creator` for each author), the navigation document and the NCX; the XHTML that Axis writes; the same bytes for the same input; the text check (the bound of 256 a part, the exception of a `title` ended at its `head`'s own end tag, and no reference that gives a C1 control) and "shown whole" before exit 0; exit codes 0, 14 and 20 to 24; `--version` and `--self-test`, which writes its EPUB to descriptor 4 for the daemon's check; `AXIS_BOOK_NORMALISER_VERSION`. **(hard)**
- [x] 13.8 The conversion. Migration `books_convert` (`book_conversion` with its checks and unique indexes, the stage, the reason, rule and wait columns with `io_error` and `wait_detail`, `strikes`, the four versions, the SHA-256 as text; the trigger `book_file_conversion_source`, whose one statement sets exactly the state, the reason, `lease`, `wait_reason`, `retry_at` and `ended_at`; `book_place.conversion_id`; the kinds `converted` and `convert_failed`). The job `books.convert` on its own queue at a concurrency of 1, never a remote kind, `max_attempts` 10, with the keys `books.convert:<id>` and `books.convert-now:<id>` and the priorities 0, 5 and 10; the take with its lease token, `takes` and `interrupted`; no transaction held across a run; the room before each helper from the step's limits; the book's file read once into the run's copy with its SHA-256 checked against `book_file.sha256` (a file with none converted and its SHA-256 recorded); the run's work names `.axis-convert-<id>-<token>-source`, `-raw` and `-epub` (`axis_volume_write_book_convert_name_valid()`, taken by `axis_volume_write_work_name_valid()`), the source removed after the converter and the raw file after the normaliser; both helpers through `axis_probe_run()` with the profile, descriptors and limits of section 6e, the helpers' folder in the read list, found in `books.converter_dir`, never in `PATH`; every result mapped by the five rules of "The outcome of a run": a result of the book only by the helper's own exit after a self-test of the same build within the last 10 minutes; every input or output error of a helper or of the daemon, the database's included, a wait (`read_only`, `no_room` or `io_error` chosen by the daemon), with the tokens of runs that ended unrecorded kept in memory; strikes for every signal and limit, each after a self-test run after it, final at the third with its reason; the stage and the four versions on every row and the one rule of retries; the helpers' `--version` compared with the daemon's own build, and the normaliser's self-test EPUB checked by the daemon; the job's own outcome (succeeded for every outcome on the row, handed back on a cancel, failed only when the row cannot be written); the daemon's check of the finished EPUB, flushed first, with the unchanged reader through a source that records every failed read; the place under the lease with the source's SHA-256 checked, an entry at the final name dealt with as rule 5 says, by `renameat2(RENAME_NOREPLACE)` or the write layer's fallback into `.axis-converted/<book_file id>-<conversion id>.epub` (`axis_volume_write_converted_name_valid()`), with `.axis-converted/` flushed after the rename and before `ready`, and a failure after `placing` leaving it `placing` with its wait; the states and the restart in each, by names and SHA-256, never by an inode alone, `placing` taken up under its own lease and only on a volume proven online; the conversion queued in the transaction that records a file of the MOBI family, after a savepoint, only when it has none open or ready, never failing that record; `books.convert-check` at start and every 10 minutes (as section 6e, "When, and in what order"); the uses' rules ("A copy is used only when", the identity and the SHA-256, a copy gone made again, Axis's own renames recording the identity); `.axis-` refused as a library folder of any kind (`axis_storage_root_mode_refusal()`) and as a library file's name (`library_name_valid()`); the disk's page counting `.axis-converted` apart; the tidy in `axis-conversion-tidy.c` (`.axis-converted`, the work area's names in `accounted()`, the rows kept and deleted), only on a volume proven online. The helpers' runs, from the review of the helpers (13.12): the words on descriptor 5 are cut to `AXIS_BOOK_HELPER_WORDS_MAX` here, and descriptor 5 is always passed to the normaliser (it exits 14 for a run with no descriptor 5 or with more words than the bound, which would read as a wait and retry for ever); descriptor 4's file is discarded on any exit but 0 (the converter writes its raw EPUB as it goes, so a failure partway leaves bytes there), never taken as finished; and any non-zero exit of a self-test is a failed self-test, never passed to `axis_book_helper_outcome()` as the book's code. **(hard)** (As built: see design.md, "Stage 2c as built: the conversion"; the disk's page counting `.axis-converted` apart and listing its leftovers is left, as task 13.108.)
- [x] 13.9 The uses: the reader through the ready copy, opened beneath the volume's `.axis-converted` with `O_NOFOLLOW` as a regular file of the recorded size (`BOOK_FILE_SQL`, `readable_format()`), its container keyed by the conversion, its image route's file segment `c<conversion id>` and its chapter and page addresses with `?copy=<conversion id>`, an old conversion's address answered as section 6e says; the book's page with the copy's state and each wait's reason, Read and Send once it is ready, the two Download buttons (`GET /books/<id>/file/epub`, with Download's headers and the name `<Title> - <Author>.epub`), the tags mended and the parts made, a locked file after import, a book's file missing, Try again and, with `books.convert` off, "Make an EPUB copy" for administrators; when the mail client is built, the send of the copy through the steps of the repaired copy, checked against the conversion's SHA-256, `book_send.conversion_id` in the mail client's migration, and a send when the book arrives queuing the conversion as one waited on and waiting at most an hour for the copy; the hand-over unchanged. The notices `books.convert` (for a book at its third strike: crashed, too slow, past its file size limit, killed, interrupted; more than five as one) and `books.converter` (one for the converter, for its faults, its input and output errors and helpers of another build, linking to Helper programs). Helper programs: both helpers, their versions, libmobi's commit, the last self-test, the profile, and libmobi's copyright notice. Settings `books.convert` (on), `books.converter_dir`, `books.convert_remakes_per_hour` (20). (As built: the send of the copy and a send that waits for it come with the mail client, tasks 13.51 and 13.52; the book's page keeps a place for Send.)
- [x] 13.10 Fuzz targets `tests/fuzz/fuzz-book-convert.c` (the converter's function, linked with libmobi's objects of the fuzz build, compiled with `LIBMOBI_FUZZ_CFLAGS`) and `tests/fuzz/fuzz-book-normalise.c` (asserting the checks of the result, the daemon's check, and only the allow-list's elements and attributes and addresses that Axis made), with seeds written by `tests/tools/make-mobi-seeds.py` (made-up files of each header version and a hybrid, the hostile forms of section 6e, and the patch's seeds) and raw EPUBs of each construct of the trial and their hostile forms; the run of both helpers under the sanitizers, `make check-book-convert-sanitizers` with its test program `tests/sanitized/test-book-convert-sanitizers.c` (section 6e); `make check-book-convert` (the library's objects, no function for DRM, libmobi linked by the converter alone, the normaliser and the mending mode in no program but the normaliser's helper), `make check-libmobi-pin` and `make check-book-convert-image`. **(hard)**
- [x] 13.11 The guide page "Read or download a book" (`docs/31-read-or-download-a-book.md`) says what the EPUB copy is, where it lives, that the book's own file stays as it arrived, what the copy drops (the book's CSS and fonts), that a locked file is never converted, and that a Mobipocket file named `.prc` can be renamed `.mobi`; the stage's known limits in `openspec/project.md` (KFX, PRC and print replicas not converted; a disk that Axis cannot write gets no copy; formatting carried only in CSS is lost; a book with more than 10,000 tags in the wrong order in a part, a block of more than 256 KiB of text, more than 100,000 targets, text in an element that the allow-list drops, or that would need more than 5,000 parts, cannot be converted; Amazon's taking of the copy is believed).
- [ ] 13.12 The review of the code by someone who did not write it, as section 6e's "Review" says. Besides the rest of that list it must attack the three parts that the readings of the design found weakest: the outcome table (every row and every rule of "The outcome of a run": nothing final for a cause that is not the book's, nothing of the book tried forever, no strike without a passing self-test after it, no retry by a version that the row's stage does not depend on, never one of a locked file, and the place and its final name), the text check (names in capitals, void elements, references to 128 to 159, unknown elements between words, a `title` ended by a mend, text in `head` at the bound of 256), and the path of a locked file (the import's check of every record 0, the converter's own check, libmobi's refusal of its own locked sample with that check off, and the build's proof that no code that decrypts is linked). Its findings fixed, each with a test. There is no third reading of the design. **(review)**
- [x] 13.13 The owner confirms the project's reading of libmobi's licence (section 6e, "The licence, as the project reads it") before the first image that carries libmobi is published; the release notes of that release say that the image carries libmobi under the LGPL-3.0-or-later and where its source is. Confirmed by the owner on 2026-12-17.

Tests, `books`, `helper-sandbox` and storage:

- [x] 13.20 `/book-convert/helper/run-spec`: Both helpers' profile, descriptors, limits by their formulas (the CPU limit's soft and hard values, the wall clock at three times it, `output_cap` 4 KiB) and read list; SIGXFSZ, SIGXCPU and SIGPIPE at their default action in each helper; found in `books.converter_dir`, never in `PATH`; not on a worker. (As built: the run's part in `tests/test-book-convert.c`; "not on a worker" in `/books/convert/whole-run`, `tests/test-books-convert.c`: the kind is in-process, never remote.)
- [x] 13.21 `/book-convert/helper/locked`: Locked (the first record 0's encryption field at 1, 2, 3 and 0xFFFF, and a hybrid file's KF8 record 0 alone (EXTH 121 of four bytes, of three bytes, and two records of it, as libmobi reads it), exit 10 and write nothing, and the import refuses the hybrid as locked; a locked file at import makes no conversion). (As built: "a locked file at import makes no conversion" is `/books/convert/locked-at-import` in `tests/test-books.c`.)
- [x] 13.22 `/book-convert/helper/no-drm-code`: The library's objects, no `mobi_drm_decrypt` or `mobi_drm_encrypt`, no `mobi_drm_` symbol named by the helper, and `no-drm.c` stopping a build with encryption (`make check-book-convert`).
- [x] 13.23 `/book-convert/helper/not-convertible`: A made-up print replica and a KFX container's first bytes.
- [x] 13.24 `/book-convert/helper/crashed`: A stand-in in either helper's place dies of SIGSEGV: a strike, and `crashed` at the third.
- [x] 13.25 `/book-convert/helper/too-slow`: A stand-in spends its CPU limit (SIGXCPU), and one sleeps past its wall clock: each a strike, and `too_slow` at the third. (As built: the row's part by a stand-in that sends itself SIGXCPU, in `/book-convert/outcome/strikes`; the CPU limit and the wall clock spent in `/book-convert/helper/strikes`, `tests/test-book-convert.c`.)
- [x] 13.26 `/book-convert/helper/too-large`: A stand-in writes past its file size limit: a strike, and `too_large` at the third; a made-up MOBI with more than 10,000 resources exits 13, `too_large` at once.
- [x] 13.27 `/book-convert/helper/not-epub`: A stand-in converter writes a ZIP bomb, a name with `..` and a part with an entity, which the normaliser refuses, final at once.
- [x] 13.28 `/book-convert/helper/no-sandbox`: Not a sandbox to be had: neither helper starts, and the conversion waits.
- [x] 13.29 `/book-convert/seeds-under-sanitizers` (`make check-book-convert-sanitizers`, in `tests/sanitized/test-book-convert-sanitizers.c`, never in `make test`): Both helpers under AddressSanitizer and UndefinedBehaviorSanitizer, from `$(OUTDIR)/helpers-sanitized/`, under the sandbox, with no address-space limit, their library's folder readable and the options in their environment; their self-tests first; every seed with no signal, no kill at a limit and no exit code not their own; a start that fails is a failure of the test; the plain helpers of a sanitizer build carry no sanitizer's runtime.
- [x] 13.30 `/sandbox/book-convert`: What each helper may do (in `tests/test-sandbox.c`).
- [x] 13.31 `/book-convert/not-in-daemon`: libmobi, the normaliser and the mending mode in no program of the daemon's (`make check-book-convert`).
- [x] 13.32 `/book-normalise/no-namespace`: The constructs of old Mobipocket output.
- [x] 13.33 `/book-normalise/mend`: Tags in the wrong order; the XML declaration counted and a processing instruction not; 10,001 mends; a document cut short and a bare `&` refused.
- [x] 13.34 `/book-normalise/mending-mode-only-here`: The other modes refuse what the mending mode mends.
- [x] 13.35 `/book-normalise/text-kept`: Over every seed; a run dropped, added or swapped through a test hook is refused.
- [x] 13.36 `/book-normalise/split-contents`: One long part.
- [x] 13.37 `/book-normalise/split-pagebreaks`, `/book-normalise/split-headings` and `/book-normalise/split-size`: The other ways to split, the same every time, and 5,001 parts refused.
- [x] 13.38 `/book-normalise/kf8-parts-kept`: A made-up KF8 book keeps its parts; a made-up hybrid file is read through its KF8 part.
- [x] 13.39 `/book-normalise/images`: Images copied or dropped with their `alt` as a note; an `img` whose `src` names no entry, its `alt` a note and the text check passing; and the cover.
- [x] 13.40 `/book-normalise/output`: The output read by the EPUB reader; the four faults of the repair absent by construction; `mimetype` first and stored; the same bytes twice.
- [x] 13.41 `/book-normalise/package`: The package document from descriptor 5's words, one `dc:creator` for each author, and the identifier.
- [x] 13.42 `/books/convert/after-import`: Imported at once (and the conversion's insert made to fail; no second conversion of a file with one ready). (As built: in `tests/test-books.c`, `/books/schedule/mobi-not-searched` and `/books/convert/after-import`; no second conversion in `/books/convert/check-and-priority`.)
- [x] 13.43 `/books/convert/restart-in-each-state`: A restart while placing (and in `queued` and `running`); `placing` on a volume offline waits; a wrong file at the final name removed and the work file placed, or `queued` again with no strike.
- [x] 13.44 `/books/convert/never-a-book-file`: Never a book's file.
- [x] 13.45 `/books/convert/original-unchanged`: The book's file's SHA-256, size and times unchanged after a conversion and after each failure.
- [x] 13.46 `/books/convert/original-removed`: The copy removed by the tidy; a name of another form left and listed.
- [x] 13.47 `/books/convert/original-replaced`: The file replaced by hand (and a SHA-256 at the run's read that is not the recorded one).
- [x] 13.48 `/books/convert/upgraded`: A newer normaliser remakes copies at its pace; a reading place starts again.
- [x] 13.49 `/web/books/converted-read`: A MOBI only (Read through the copy).
- [x] 13.50 `/web/books/converted-download-both`: Two downloads.
- [ ] 13.51 `/books/kindle/converted-sent`: Sent as an EPUB. With the mail client, after stage 2c. (Built: a ready copy is read once and checked against `book_conversion.sha256`; not tested with a ready copy.)
- [ ] 13.52 `/books/kindle/converted-when-it-arrives`: A send when a MOBI arrives queues its conversion as one waited on, with `books.convert` on or off, waits for its copy, and is not sent when the copy fails or an hour passes. (Not built: an arrival of the MOBI family waits on the job's own tries, about four minutes, and the conversion is not queued as waited on.)
- [x] 13.53 `/books/handover/original-not-converted`: Handed over as it arrived. (In `tests/test-books.c`.)
- [x] 13.54 `/books/convert/only-mobi-family`: Nothing else is converted.
- [x] 13.55 `/books/convert/no-room`: Too little room before either helper, exit 14, and `ENOSPC` at the daemon's write wait and say why.
- [x] 13.56 `/web/books/convert-state`: Each state and each wait's reason on the book's page; A MOBI whose copy could not be made; Try again for administrators only.
- [x] 13.57 `/books/convert/notice`: One notice for a crash, naming the book and linking to its page, six as one, ended by a later ready copy.
- [x] 13.58 `/book-normalise/text-check-mended-head`: A `head` that a mend ends after the body: `cannot_normalise`, never an empty copy.
- [x] 13.59 `/book-normalise/text-check-rules`: White space, references, CDATA, comments, what is left out on each side (also in capitals), the bound of 256 (257 fails), and a `title` ended at its `head`'s own end tag passing while one that holds the body fails.
- [x] 13.60 `/book-normalise/table-cells-in-place`: Content in a table outside its cells kept where it stands; the reader's content model unchanged.
- [x] 13.61 `/book-normalise/other-namespaces`: Unknown prefixes and other namespaces unwrapped with their text; no `idx:` element in the converter's output.
- [x] 13.62 `/book-normalise/ids-and-links`: Ids for targets in each part, 10,001 in a part, 100,001 in a book, a target on a `span`, a fragment that names no id, and the contents that cannot be resolved.
- [x] 13.63 `/book-normalise/split-recursive`: Wrappers opened as far down as the marks, their chain copied, an empty `a` that begins a part, a block too large refused and never cut.
- [x] 13.64 `/book-normalise/shown-whole`: Each output part shown whole by the reader's rebuild; a stand-in's part that the reader cuts refused by the daemon's check.
- [x] 13.65 `/book-normalise/bounds`: The normaliser's bounds, each `past_bound` without a crash; a large buffer that `g_try_malloc()` cannot get gives exit 24.
- [x] 13.66 `/book-convert/outcome/book`: Each result of the book at once (the helpers' own exits and the daemon's check refusing) `failed` with its reason, its stage and its four versions.
- [x] 13.67 `/book-convert/outcome/wait`: Every exit code not the helper's own, exit 14 (by the volume: `io_error`, `no_room`, `read_only`), unkillable, not started, and a book's file out of reach a wait with its reason and back-off, never `failed` and never a strike; a stop of the daemon hands back.
- [x] 13.68 `/book-convert/outcome/self-test`: A converter whose self-test fails marks no book; the self-test's times, and one after every strike.
- [x] 13.69 `/book-convert/helper/libmobi-refuses-v1`: libmobi's own locked sample `tests/samples/sample-drm-v1.mobi`, checked against the pin's SHA-256 and for its encryption field of 1, is refused by libmobi with `MOBI_FILE_ENCRYPTED` and no text, with the helper's header check off.
- [x] 13.70 `/book-convert/helper/cp1252`: The patch: U+FFFD for an undefined byte, exit 12 for a NUL inside the text, NULs at the end as its end.
- [x] 13.71 `check-libmobi-pin` (make): A changed or missing pinned file (the test file too), no `.git`, an empty submodule, a patch that does not apply.
- [x] 13.72 `check-book-convert-image` (make): The helpers and the library in the image, RUNPATH, `--version` and `--self-test` with production's limits, `tests/check-release.sh`, and the third-party folder with its source and without the test file.
- [x] 13.73 `/web/helpers/book-converter`: Helper programs lists both helpers, their versions, the last self-test and libmobi's notice.
- [x] 13.74 `/books/convert/record-changed`: A change of a file's set SHA-256, its book or its format supersedes its copy, by the trigger, and queues another; a SHA-256 set where there was none does not.
- [x] 13.75 `/books/convert/place-checks-source`: A SHA-256 changed before the place; a run superseded under it.
- [x] 13.76 `/books/convert/copy-gone`: A copy removed, replaced by a link, or of another size is made again.
- [x] 13.77 `/web/books/converted-file-missing`: A book's file missing or its disk offline: the copy not served, and the page says why.
- [x] 13.78 `/books/convert/identity`: An unchanged identity used as it is; a new identity with the same SHA-256; Axis's own rename.
- [x] 13.79 `/storage/root/axis-folder-refused`: A library folder of each kind in an `.axis-` folder refused (in `tests/test-storage-unit.c`).
- [x] 13.80 `/storage/write/library-name-axis`: No library file named `.axis-` anything (in `tests/test-volume-write.c`).
- [x] 13.81 `/books/convert/tidy`: The run's names, the lease, the grace time, an offline volume, and the rows kept and deleted.
- [x] 13.82 `/books/convert/room-and-limits`: The room before each helper, and the work files removed after each.
- [x] 13.83 `/books/convert/read-only`: A read-only disk waits, and the conversion runs once it is writable.
- [x] 13.84 `/books/convert/priority`: A conversion that a person waits on runs first; the first start's backlog; the remakes' pace.
- [x] 13.85 `/web/books/converted-routes`: The reader's addresses name the copy; an old copy's addresses; a link in `.axis-converted` not followed.
- [x] 13.86 `/books/convert/interrupted`: Three runs ended by the daemon's death, each start's self-tests passing, make `interrupted` at the third strike; a failing self-test at a start counts nothing; a clean stop counts nothing.
- [x] 13.87 `/books/convert/converter-notice`: One notice for the converter, not one for each book, ended by a result of the book.
- [x] 13.88 `/web/books/locked-after-import`: A locked file found after import: In library, Download, no Read or Send.
- [x] 13.89 `/books/convert/prc-not-taken`: There is no format PRC (since 20.6 a `.prc` file is a MOBI or no book's file).
- [ ] 13.90 `/book-file/kindle-fix/converted-copy-clean`: The repair finds no fault in a converted copy. With task 10.8.
- [x] 13.91 `/books/convert/no-transaction-held`: No lock held while the helpers run.
- [x] 13.92 `/probe-run/cpu-limit-signal` (in `tests/test-probe-run.c`): A busy loop at a CPU limit of 1 second ends by SIGXCPU, and one that ignores it by SIGKILL 5 seconds later; neither SIGXCPU nor SIGXFSZ is a crash.
- [x] 13.93 `/probe-run/oom-score` (in `tests/test-probe-run.c`): Every tool run by `axis_probe_run()` has `oom_score_adj` 1000; a failed write does not stop the run. (As built: every run whose spec sets `oom_first`, the two helpers of the converter; a run that does not keeps its score.)
- [x] 13.94 `/book-convert/outcome/strikes`: Kills from outside (SIGKILL, SIGTERM, SIGPIPE), SIGABRT, the CPU limit, the wall clock and output past 4 KiB are strikes, each counted only after a passing self-test run after it; `queued` again after the first and second with 10 and 20 minutes; `failed` at the third with its reason and the book's notice; a failing self-test counts nothing; waits between strikes change nothing; a strike and then a success gives `ready` and no notice.
- [x] 13.95 `/book-convert/outcome/io-errors`: `EIO` at each read, write and flush of the daemon's steps, `EACCES` making `.axis-converted/`, `ENOMEM`, `EMFILE`, a read error of the daemon's check, and a database error in each step's transaction: each a wait, never `failed`, never `cannot_normalise`, never a strike in the daemon's life; an unwritable wait fails the job and its retry takes the conversion with no strike.
- [x] 13.96 `/book-convert/helper/input-output-errors`: A descriptor 3 that cannot be read and a descriptor 4 that cannot be written exit 14 in each helper; reads that fail partway through make the normaliser exit 14, not 20 or 21; more than 256 MiB and `MOBI_MALLOC_FAILED` exit 13; `EFBIG` with SIGXFSZ ignored by the parent still ends by SIGXFSZ.
- [x] 13.97 `/book-convert/outcome/versions`: One retry rule: a failed row of each stage and reason with each version differing in turn, and a rollback; `locked` and `not_convertible` never; a row of the running versions always stops it; the latest failed row only.
- [x] 13.98 `/book-convert/outcome/same-build`: Helpers of another commit of Axis run nothing and every conversion waits as `not_started` with the converter's notice; a normaliser whose self-test EPUB the daemon's check refuses fails its self-test.
- [x] 13.99 `/books/convert/place-final-name`: A file, a link and a folder at the final name before the rename; the new file flushed before the rename and `.axis-converted/` after, before `ready`; a failed flush after `placing` leaves it `placing` with its wait, then `ready`.
- [x] 13.100 `/books/convert/relink-in-each-state`: A file linked again with another SHA-256 while its conversion is `queued`, `running`, `placing` and `ready`: the import commits, the trigger's columns are set exactly, and a new conversion is queued.
- [ ] 13.101 `/books/convert/job-outcome`: The job succeeds for every outcome on the row; a cancel hands it back; no job-failure notice for a result of a conversion; `max_attempts` 10.
- [x] 13.102 `/book-normalise/c1-references`: `&#146;` and `&#x93;` give U+2019 and U+201C in text and in an `alt`, `&#129;` gives U+FFFD, the XHTML mode is unchanged, and with the rule turned off the check fails as `text_changed`.
- [x] 13.103 `/book-normalise/names-case`: `<SCRIPT>`, `<P>` paragraphs, `<P>para</p>` seventy times, `<IMG SRC>` and `<A HREF>`, a repeated attribute after lowering refused, a prefixed name left as it is.
- [x] 13.104 `/book-normalise/void-elements`: `<p>Line one<br>Line two</p>`, an unclosed `img` and `hr` keep their text; `<br></br>` and `<img></img>` count no mend; 10,001 `<br>` in a part pass.
- [x] 13.105 `/book-normalise/unwrap-space`: An unknown element and an undeclared prefix between two words give a space at each end; `span` and `font` inside a word give none.
- [x] 13.106 `check-made-up` (make): The pin and `deps/libmobi-config/NOTICE` pass; the checker's self-test passes libmobi's copyright host and the pin's `commit` line in the pin only, and refuses that line elsewhere.
- [x] 13.107 `fuzz-build` (make, in `make check`): libmobi's thirteen sources compile with `LIBMOBI_FUZZ_CFLAGS`, `-std=gnu99` last, never with `$(CSTD)`.
- [ ] 13.108 The disk's page under Storage counts `.axis-converted` apart, as "EPUB copies made by Axis", and lists its leftovers (`book_converted_leftover`, which `books.convert-check` writes), as section 6e says; left from task 13.8.

### Send to Kindle: four small fixes from its first use

- [x] 10.160 A person renames a device of their own on Your devices (the edit first in its row, Remove last in the warning look); the address and the state stay, a name follows the rule of a name, and the names kept on past sends are history.
- [x] 10.161 The device's name and address fields, and the mail server's host, user name and from-address fields, ask a phone for no autocorrect, capital or spell check; the address fields ask for the keyboard of a mail address.
- [x] 10.162 "Address Axis sends from" may be left empty: Axis then sends from the mail user name when that is a mail address, or refuses to save with sending on and says to fill the field in; every reader of the address (the message, the envelope, the steps for Amazon, Sending books) takes the one resolved value, `axis_books_mail_from_resolve()`.
- [x] 10.163 The Send to Kindle card names what is sent: the EPUB file, the PDF file, or the EPUB copy that Axis made for a file of the MOBI family.
- [x] 10.164 Tests, each seen to fail with its change taken out: `/books/devices/rename` and `/web/books/device-rename`; `/web/books/no-autocorrect`; `/books/kindle/from-is-the-user` and `/web/books/from-empty`; `/books/kindle/card-says-what-is-sent` and `/web/books/card-says-what-is-sent`. No migration.

### Send to Kindle: several devices with one Send (the owner's request of 2026-12-27)

- [x] 10.167 The Send to Kindle card of a person with two approved devices or more has a box for each, by its name, and one Send, the card's one filled button; the boxes wrap on a phone. Ticked when the card is drawn: the person's default device (task 10.172). One device: the card as it was.
- [x] 10.168 `POST /books/:id/send` takes `device-<id>=yes` for each box ticked, as the follow's review takes its ticked books, and still `device=<id>`; none ticked shows the card again with "Tick at least one device." and sends nothing. `axis_books_send_ask_several()` checks each device as one alone (`axis_books_send_ask()` is it with one device), counts each as one send of the limits, and makes one send and one job for each in one transaction, or none; a limit with room for fewer says how many were asked for and how many it allows.
- [x] 10.169 One "Send it again?" page when the book went to one of the devices within 24 hours: each device with what becomes of it ("sent on <day> at <time>; it is sent again", "not sent yet; it is sent now"), "Send to these N devices" (or "Send it again" for one), and Back to the book; nothing is sent before its button.
- [x] 10.170 Your devices says that a device can be anyone's Kindle, such as a family member's, added under one's own account, and that its owner then does the steps for Amazon on their own account; the guide's page 31 has the procedure, the several devices and their troubleshooting.
- [x] 10.171 Tests: `/books/kindle/several/sent`, `limit`, `revoked`, `others` and `again`; `/web/books/send-several/card`, `default-ticks`, `post`, `others` and `again`. Seen to fail: one transaction for each device (`/books/kindle/several/limit`, `revoked` and `others` find sends made), and the check that a device is the person's taken out of the two statements that hold it (`/books/kindle/several/others`, `/web/books/send-several/others`). No migration.

### Send to Kindle: a default device (the owner's request of 2026-12-29)

- [x] 10.172 Each person has one default device: the one they chose with "Make default" on Your devices (`POST /account/devices/:n/default`, migration `books_default_device`), else the one added first. The card of several devices ticks it alone, in place of the devices of the last Send; when it is not offered, the offered device added first. Another person's device is answered as one that does not exist. Tests: `/web/books/default-device/make`, `removed` and `others`, and `/web/books/send-several/default-ticks`, each seen to fail before the code.

## 14. The EPUB check: two strictnesses relaxed (simple, after stage 2c and before stage 3)

`design.md`, section 6f. Of 144 real EPUB files, 2 were refused for these alone. What makes the check safe stays. Revised on 2026-12-17 for the review of section 6e (S17, and its notes on decoding).

Build:

- [x] 14.1 The owner's questions D1 and D2 (section 6f) are read; each default is built unless the owner changed it.
- [x] 14.2 `mimetype` at any place in the directory, stored or deflated, the only entry of its name, its content, with the white space at its end taken off as today, exactly `application/epub+zip`, and at most 64 bytes inflated; a ZIP without one still not an EPUB; byte 0 still a local file header, and the directory naming an entry at offset 0 (`src/import/axis-book-epub.c`).
- [x] 14.3 `META-INF/container.xml` and the package document declared ISO-8859-1 (`iso-8859-1`, `iso_8859-1`, `latin1`, `l1`) or windows-1252 (`windows-1252`, `cp1252`), case ignored, decoded into UTF-8 by a fixed table before the XML reader reads them, the bound of 1 MiB applied before decoding; the bytes 0x81, 0x8D, 0x8F, 0x90 and 0x9D refused in windows-1252; a UTF-8 byte order mark with such a declaration refused; an all-ASCII document read as it is; any other encoding refused, naming it. Chapters unchanged: UTF-8 only.
- [ ] 14.4 (Open: built with task 10.8 and with stage 6, which are not built yet. The reader gives `axis_book_epub_get_package_decoded()` for them.) The repair of a send (task 10.8, when it is built) copies a decoded package document as stored and never edits it; a needed language edit then stops the send with the reason. The first-bytes check of a direct download (stage 6) takes a ZIP's local header for an EPUB, not `mimetype` at byte 30.
- [ ] 14.5 (Built: the fuzz seeds, one fuzz run and the known limits in `openspec/project.md` and the guide page; open: the review.) The fuzz seeds of `tests/fuzz/fuzz-book-epub.c` gain each relaxed form and its hostile twin; the known limits in `openspec/project.md` say what is accepted; the review by someone who did not write it tries each form with its hostile twin. **(review)**

Tests, `books`:

- [x] 14.10 `/book-file/epub/mimetype-not-first`: `mimetype` not first.
- [x] 14.11 `/book-file/epub/mimetype-deflated`: A deflated `mimetype` with the right content.
- [x] 14.12 `/book-file/epub/mimetype-content`: A line feed or spaces after the type accepted, as today; still refused: a wrong content, 65 bytes, two entries.
- [x] 14.13 `/book-file/epub/no-mimetype`: A ZIP without `mimetype` is not an EPUB.
- [x] 14.14 `/book-file/epub/package-latin1`: A package document in ISO-8859-1 (all ASCII, and with the byte 0xE9).
- [x] 14.15 `/book-file/epub/package-windows-1252`: The byte 0x93 read, the byte 0x81 refused.
- [x] 14.16 `/book-file/epub/package-other-encoding`: Shift_JIS and UTF-16 refused, naming the encoding.
- [x] 14.17 `/book-file/epub/strict-unchanged`: Every hostile seed of stage 1c refused as before.
- [ ] 14.18 (Open: built with task 10.8.) `/book-file/kindle-fix/latin1-package`: A decoded package document copied as stored, and a missing language stopping the send (with the mail client).
- [ ] 14.19 (Open: built with stage 6.) `/book-file/download-first-bytes`: A direct download of an EPUB whose `mimetype` is not first passes the first-bytes check (with stage 6).
- [x] 14.20 `/book-file/epub/first-entry-at-zero`: Bytes before the first local header, and a directory that names no entry at offset 0, refused; the entry at offset 0 is checked against its own local header too (`/book-file/epub/prefix-stub`: a stub before the first header, and a directory entry at 0 whose header names another file, refused; a joined ZIP whose directory lists its first entry at 0 read).
- [x] 14.21 `/book-file/epub/package-bom-and-declaration`: A UTF-8 byte order mark with an ISO-8859-1 or windows-1252 declaration refused.
- [x] 14.22 `/book-file/epub/package-decoded-size`: A package document of 1 MiB in windows-1252 decoded to 3 MiB and read; one of 1 MiB and one byte refused before decoding.

## 5. Stage 3: books already there, and the import folder (hard)

Build:

- [x] 5.1 Identification learns books: an owner of the kind `book`, Books folders, the file kind `book`, evidence from inside the file and its ISBN, filed files and loose ones (a loose file without the folder's names, never moved), the run's statements asked of the owner (Migration `books_identify` where a check names the kinds). (2026-12-19: built; design.md, section 7, "Books already on disk as built".)
- [x] 5.2 Duplicates of books on the Duplicates page, without a probe: one work's files by an ISBN of the same work first, then by the folded title without its subtitle and the first author; each with its format, size, folder and what it says of itself; removal only at a person's word, and never offered for a file in a Calibre library. (2026-12-19: built as a part of the Duplicates page; a kept file links to its own deletion page. After the review of pull request 140: two different subtitles are two books, and a kept file is deleted only while another file of its book stays.)
- [x] 5.3 A Calibre library, by question 5's revisited answer: the third kind of Books folder (as built the fourth, after the import folder), "A Calibre library that Axis only reads", with what follows from it on the folder's form; the field of an ingest folder that names its Calibre library; the read of `Author/Title (id)/` folders within bounds (two levels, 100,000 book folders), at most daily and when a person asks; the reader of `metadata.opf` (libxml2 without network or entities, at most 1 MiB) with its fuzz target `tests/fuzz/fuzz-book-opf.c`, and the book file when there is none; the match by ISBN, the other identifiers, then title and authors; the evidence; never opening `metadata.db`; nothing written. Migration `books_identify`. (2026-12-19: built; the ingest folder's library is chosen on the Calibre library page, `/books/calibre`.)
- [ ] 5.4 The guide page "Recognize the books you already have": a Books folder, loose files, and a Calibre library mounted read-only; the review by someone who did not write it. (2026-12-19: the page is `docs/34-recognize-the-books-you-already-have.md`; the review waits.)

The import folder (owner, 2026-12-17: "an 'import' directory that we can dump folders/files into that will just process them and bring them into axis", and "do books first then the rest afterwards"); `design.md`, section 7, "The import folder". Movies and TV get one afterwards, in a change of their own.

- [x] 5.5 The owner's questions E1 to E6 (section 7) are read; each default is built unless the owner changed it. (2026-12-18: every default built, none changed.)
- [x] 5.6 The fourth kind of Books folder (as built the third, before the Calibre library): `library_root.mode = 'import'`, with its destination (a Books folder Axis keeps itself, required), its format profile ("Ebook, any format" by default) and "Add books that Books does not have yet" (on); the form's words, and the words for a destination on another disk; refused at a volume's top, at or under `.axis-work`, `.axis-recycle` or `.axis-converted`, above or below another library folder, and for a folder whose files Axis keeps (`axis_storage_set_root_mode()`); the scanner leaving it out. Migration `books_import_folder` (the value in the check, the settings in `book_import_folder`, `book_import_item`, and `import_folder` in the checks of `book_file.came` and `book.added_how`); `books_identify` stays the migration of 5.1 and 5.3 only. As built, the settings are on the Import folder page, which the form names (design.md, section 7, "The import folder as built").
- [x] 5.7 The shared watch, `src/import/axis-import-folder.c` (as built `src/import/axis-import-watch.c`, the state table and the move Books' own in this stage), which knows nothing of books, with a module's hooks (the names and sizes it takes, the checks, the identification, the filed name, the record): the job `books.import-folder` every minute, sooner on an inotify event taken as a hint only; the five values of each regular file, to the nanosecond; settled after two looks at least `books.import_settle` (2 minutes) apart and that long after its change time; the read lease where the kernel gives one; the names passed by; the five values again on the descriptor after the read; a file cut short looked at again after the settle time; symbolic links and other kinds passed by and listed; four levels of folders; 10,000 entries a look, 1,000 waiting; the state table and the restart in each state, by names and SHA-256, never by an inode alone; the claim's work name `.axis-import-<item id>-<run token>` known to the volume write layer, and the work area's tidy leaving a claimed name whose item is `placing` and listing, never removing, any other. **(hard)**
- [x] 5.8 Books' hooks: the checks of a download (section 6, step 2, with section 6f's check); identification from inside the file (an ISBN, then the title and the authors at the provider, then the folder's names; one work only, never a guess; a provider that cannot be reached tried again on its back-off); the book added, monitored, into the destination with the folder's profile, its history saying so, never twice for one item; the move (the claim, the check of the same file, the place by `place_film()` with `name_taken`, a destination on another disk as a verified copy and then the removal of the claimed name after a last comparison, and the claim named back when the file changed); the record (`book_file` with `came = 'import_folder'`, the import's record, the conversion of stage 2c for the MOBI family); a second file of a book left in place and listed on Duplicates (as built, listed on the Import folder page as a second file of its book; the Duplicates listing comes with 5.2); nothing else moved or deleted, and no folder removed. **(hard)**
- [ ] 5.9 The Import folder page (`/books/import-folder`, administrators, in Books' row while an import folder exists): the rows that need a person, with the reason, Choose the book (a search as Add a book's), the candidates when more than one book fits, Try again and Dismiss; the files moved in the last hour; the count settling and of other files left. The notice `books.import_folder`, "Waiting for you", one for each file that needs a person (not an archive; a file waiting on the provider only after a day), naming the file and linking to `/books/import-folder#item-<id>`, ended when its row leaves the page. The guide page "Put books into an import folder", and the known limits (no archives; a folder on a network file system is judged by its looks alone; folders are never removed, which the owner changed on 2026-12-20, tasks 5.80 to 5.90). The review by someone who did not write it, as section 7 says. **(review)** (2026-12-18: built, with the guide page `docs/33-put-books-into-an-import-folder.md`; reviewed on pull request 137, and its findings fixed with tests 5.43 to 5.54, design.md, section 7, "The import folder as built". Built after the review: a notice for each file only when a look finds three or fewer, one notice for more; held files; a run's time budget of 60 seconds.)

Tests, `books`, in `tests/test-identify-books.c`:

- [x] 5.10 `/identify/books/linked-by-isbn`: Linked by ISBN.
- [x] 5.11 `/identify/books/two-works-fit`: Two works fit.
- [x] 5.12 `/books/library-app/already-there`: Already in the library.
- [x] 5.13 `/books/library-app/handover-confirmed`: A hand-over confirmed.
- [x] 5.14 `/identify/books/loose-file`: A loose file.
- [x] 5.15 `/books/library-app/metadata-db-untouched`: Its database is never opened (the test's library holds a `metadata.db` that the test watches, and compares the library's files before and after).
- [x] 5.16 `/books/duplicates/by-isbn`: By ISBN.
- [x] 5.17 `/books/duplicates/by-title-author`: By title and first author.

Tests of the import folder, `books`, in `tests/test-books-import-folder.c` and `tests/test-web-books.c`:

- [x] 5.20 `/books/import-folder/filed`: Filed from the import folder.
- [x] 5.21 `/books/import-folder/still-being-copied`: Still being copied.
- [x] 5.22 `/books/import-folder/change-time`: A file copied in with its modification time in the past waits for its change time.
- [x] 5.23 `/books/import-folder/write-lease`: A file that another process holds open for writing is not taken where a lease can be asked for.
- [x] 5.24 `/books/import-folder/names-passed-by`: A leading dot and each ending of a file being written are passed by and not listed.
- [x] 5.25 `/books/import-folder/changed-after-read`: A file whose values change during its read settles again, and nothing of the read is recorded.
- [x] 5.26 `/books/import-folder/cut-short`: A file cut short that grows again settles again; one that stays as it is is refused as broken.
- [x] 5.27 `/books/import-folder/mobi`: A MOBI.
- [x] 5.28 `/books/import-folder/second-file`: A second file of a book.
- [x] 5.29 `/books/import-folder/locked-or-broken`: Locked or broken.
- [x] 5.30 `/books/import-folder/folders-stay`: Folders stay.
- [x] 5.31 `/books/import-folder/replaced-during-move`: Replaced during the move.
- [x] 5.32 `/books/import-folder/links-not-followed`: A symbolic link to a book outside the folder is not followed, read or moved.
- [x] 5.33 `/books/import-folder/archive-left`: A ZIP and a RAR are listed as archives and left; an EPUB is not taken for one.
- [x] 5.34 `/books/import-folder/other-disk`: A destination on another disk gets a verified copy before the file is removed; a copy that differs removes nothing in the import folder.
- [x] 5.35 `/books/import-folder/provider-down`: A provider that cannot be reached leaves the file identifying, tried again, never matched by a guess, with no notice until a day.
- [x] 5.36 `/books/import-folder/add-books-off`: With "Add books that Books does not have yet" off, a file of an unknown book waits.
- [x] 5.37 `/web/books/import-folder/no-book-found`: No book found.
- [x] 5.38 `/web/books/import-folder/chosen-by-hand`: Chosen by hand.
- [x] 5.39 `/web/books/import-folder/dismissed`: A dismissed file is not looked at again while unchanged; a change makes it a new item.
- [x] 5.40 `/books/import-folder/restart-in-each-state`: A restart after the claim, and in each state of the table; a book never added twice.
- [x] 5.41 `/books/import-folder/bounds`: Four levels, 10,000 entries a look, 1,000 waiting.
- [x] 5.42 `/storage/import-folder/kind-refused`: The kind refused at a volume's top, under `.axis-*`, over or under another library folder; the scanner leaves an import folder out.

The review of pull request 137 (design.md, section 7, "The import folder as built", the review's list):

- [x] 5.43 `/books/import-folder/review/folder-names-differ`: A file whose own title is not found, in folders that name another book, waits with both candidates and is not filed by its folders; Choose the book that does not apply adds no book; a file with no title of its own is filed by its folders.
- [x] 5.44 `/books/import-folder/review/isbn-differs`: An ISBN whose work does not fit the file's own title and authors is not trusted: the file waits with the ISBN's work and its title's work as candidates.
- [x] 5.45 `/books/import-folder/review/cannot-move`: A claim refused for permission or another mount makes the file wait with why, said once, instead of settling again; Try again files it once the folder is fixed.
- [x] 5.46 `/books/import-folder/review/claim-held`: A claimed file that cannot be named back is held with where it is, its claim never cleared or overwritten; a new file at its old name is a new item; the folder cannot be removed or change its kind while it is held.
- [x] 5.47 `/books/import-folder/review/cursor-order`: A look cut short goes on at the right name when the names' bytes and their stored form sort differently.
- [x] 5.48 `/books/import-folder/review/one-fails`: A path too long, an entry whose row cannot be written, an item that fails and a folder that fails each leave the rest to go on.
- [x] 5.49 `/books/import-folder/review/budget`: A run stops working files at its time budget, and looks at every folder.
- [x] 5.50 `/books/import-folder/review/dismissed-meanwhile`: A file dismissed while the run identifies it is not moved.
- [x] 5.51 `/books/import-folder/review/copy-kept`: A copy to another disk whose folder was not flushed keeps the claimed file, and a filed item whose claimed file changed is kept once, not warned about each minute.
- [x] 5.52 `/books/import-folder/review/partial-copy`: No partial copy of Axis's is left at the destination when an item ends lost.
- [x] 5.53 `/books/import-folder/review/notice-groups`: Three new files make three notices; more make one, with the count and the first three, ended when none waits.
- [x] 5.54 `/web/books/import-folder/held-and-grouped`: A held file is listed with where it is and no button; the group notice links to the rows that wait.
- [x] 5.55 `/books/import-folder/review2/choose-during-identify` and `choose-provider-down`: A person's Choose while a run identifies the file is not overwritten by the run's find, and a provider that does not answer does not push the chosen file back.
- [x] 5.56 `/books/import-folder/review2/remove-volume-refused`: A disk with a held or a placing file of an import folder is not removed.
- [x] 5.57 `/books/import-folder/review2/held-text-kept`: A link at a held file's old path leaves its explanation as it was.
- [x] 5.58 `/books/import-folder/review2/whole-copy-kept`: A whole verified copy whose claimed file is gone and whose name is taken is held, kept, shown and never removed; let go once a person moves it.
- [x] 5.59 `/books/import-folder/review2/old-destination-partial`: A destination changed while a move is stopped leaves no partial copy in the old Books folder.
- [x] 5.60 `/books/import-folder/review2/same-bytes-other-file`: A file of the same bytes that is not the moved file at the destination name does not take the claimed file's place; it is given back.
- [x] 5.61 `/books/import-folder/review2/not-flushed-saved`: The not-flushed fact is saved with the record, and a restart that cannot flush the folders keeps the claimed file.
- [x] 5.62 `/db/check/partial-file-unrecorded`: The copies of an import folder's moves, in progress or held, are not reported.

The review of pull request 140 (design.md, section 7, "Books already on disk as built"):

- [x] 5.63 `/books/library-app/kind`: A Calibre library stays one (no other kind for it, the way out said); a folder that holds `metadata.db` at its top is added or changed to no kind but a Calibre library, for any media type.
- [x] 5.64 `/books/library-app/read-incomplete`: An author folder that does not open, and a library that lists no book folder while Axis knew some, leave the read unfinished and remove nothing, the book In library; a top folder of more than 10,000 entries is said to be cut, and nothing is removed.
- [x] 5.65 `/books/library-app/match-kept`: A matched book folder whose files change keeps its match while the provider does not answer, the book In library; matched again once it does.
- [x] 5.66 `/books/library-app/choose`: A book folder Axis did not match is matched again on Read now and when a book of its title is added; Choose the book matches it, the book In library and its history saying a person chose; a choice made already, or of no work, is refused; a person's choice stands when the folder's files change.
- [x] 5.67 `/books/library-app/handover-older-copy`: An older copy of the work whose `metadata.opf` is edited confirms no hand-over; the application's new book folder does.
- [x] 5.68 `/books/match/title-fits`, `/identify/books/article-and-last-first` and `/books/duplicates/siblings`: Two different subtitles never fit, and a missing one does; a leading article on one side and "Last, First" are no matter, in identification and in Duplicates, where two books of a series are not one.
- [x] 5.69 `/identify/books/provider-silent`: A file whose lookup the provider does not answer waits with its own back-off, and the run links the others.
- [x] 5.70 `/identify/books/loose-file`: A file in `Author - Title/`, or deeper than `Author/Title/`, is not matched by its folders' names.
- [x] 5.71 `/books/duplicates/delete-keeps-a-file`, in `tests/test-books.c`: A kept file is deleted from its page only while another file of the book stays, which the page names; the last file is not, nor by two pages that each delete one of the last two copies.
- [x] 5.72 `/books/import/names-windows-can-show`, in `tests/test-books.c`: A book filed now has none of `< > " | ? *` in its folders' names, and no name ending in a dot or a space.
- [x] 5.73 `/web/books/calibre/choose`, in `tests/test-web-books.c`: The Calibre library page lists a book folder Axis did not match with what that means and Choose the book; the choice is made and said; a Calibre library's folder page offers no kind, and a post of one is refused.
- [x] 5.74 `/books/match/title-fits`, in `tests/test-identify-books.c`: A publisher's label as a subtitle ("A Novel", "A Novella", "A Thriller", "A Memoir", "A Mystery", "A Romance", after folding) counts as no subtitle, so "The Lanternwright: A Novel" fits "The Lanternwright" and "The Lanternwright: Embers", while "The Lanternwright: Ashes" still does not fit "The Lanternwright: Embers" (2026-12-19: built)
- [x] 5.75 `/books/match/title-fits`: Names joined by `;` or ` & ` are several authors and the first is the author; leading and trailing `;`, `,`, `&` and white space are cut from a name ("Ann Example;" is "Ann Example") (2026-12-19: built)
- [x] 5.76 `/books/match/title-fits`: Up to three trailing bracketed groups that name a series (Series, Trilogy, Duology, Cycle, Saga, Chronicles, Sequence, Quartet), a name with a position ("Saltmere 3", "Saltmere #3", "Saltmere Bk 3"), or a year alone ("2019") are dropped from a title for matching and for the keys that Duplicates compares; "Grey (Director's Cut)" keeps its group, and so does a position alone ("Part 2", "Vol 1", "Book 3", "#2"), which tells one volume of a title from another; the provider is asked for the cleaned title (2026-12-19: built)
- [x] 5.77 `/books/match/title-fits`: A title that begins with one of the book's own authors ("Example, Ann - " or "Ann Example - ") loses that prefix for matching; "Ann Example - Notes" by another author keeps it (2026-12-19: built)
- [x] 5.78 `/books/match/title-fits`: Authors' names are compared with hyphens ignored, and a hyphen written as a space is no matter ("Bo Se-ri", "Bo Seri", "Bo Se ri") (2026-12-19: built)
- [x] 5.79 `/books/match/title-fits`: The title that the provider is asked for leaves out a last subtitle that is only a publisher's label ("The Lanternwright: A Novel" is asked as "The Lanternwright"), since a provider's search can find nothing for the whole; a title that is only a label stays as it is (2026-12-19: built, after the first read of a real Calibre library with the rule of 5.74)

Clean up after filing (the owner, 2026-12-20: "Clean up the files when we import them" and "I don't want to just leave hanging files in the import"; question E6 changed; design.md, section 7, "Cleaning up after filing"; migration `books_import_cleanup`), in `tests/test-books-import-folder.c` unless named:

- [x] 5.80 `/books/import-folder/cleanup/best-format`: Of a MOBI and an EPUB of one book in one drop, met MOBI first, the EPUB is filed; the MOBI, the cover and the `.opf` go to the recycle folder under their paths, recorded and due in two days; the folder is removed, the import folder stays; the book's history says "A second copy, MOBI, was removed from the import folder ..." (2026-12-20: built)
- [x] 5.81 `/books/import-folder/cleanup/later-copy-never-replaces`: A MOBI filed first stays the book's file; an EPUB dropped later, a better format, waits for a person with "A better format than the file Axis has" and Delete, a day on too, and its folder keeps its cover; a MOBI dropped later goes to the recycle folder as a second copy (2026-12-20: built; changed by the review of pull request 145, S4)
- [x] 5.82 `/books/import-folder/cleanup/leftovers-and-parents`: Covers, `Thumbs.db`, a `.nfo` and an image in a folder below go once the book is filed, and each folder Axis emptied is removed at once, up to the import folder, never it; a `.DS_Store` and an image in a folder above the book's, and a file at the import folder's top, stay, a day on too (2026-12-20: built; changed by the review of pull request 145, S1 and S5)
- [x] 5.83 `/books/import-folder/cleanup/waiting-keeps-folder`: A folder with a book file that is refused keeps its cover, a day on too; once a person deletes that file, the cover and the folder go (2026-12-20: built)
- [x] 5.84 `/books/import-folder/cleanup/unknown-and-archive-stay`: A file Axis does not know, an image over 20 MiB, a `.txt` over 64 KiB and a link stay and keep their folder (a cover and a small `.txt` beside them go); an archive keeps its folder and the cover beside it; an empty folder that never held a file the look listed stays (2026-12-20: built; changed by the review of pull request 145, S1 and d)
- [x] 5.85 `/books/import-folder/cleanup/changed-copy-left`: A second copy that changed after it was judged is not removed but read again, and is removed once judged again (2026-12-20: built)
- [x] 5.86 `/books/import-folder/cleanup/replaced-while-removed`: A file replaced at its name between the check and the move is not moved; its record of intent is forgotten, and it is read again (2026-12-20: built)
- [x] 5.87 `/books/import-folder/cleanup/restart`: A stop after the removal is recorded and before the move, and one after the move and before its record is finished: the next run settles each by where the inode is, with one file in the recycle folder, one record and one event (2026-12-20: built)
- [x] 5.88 `/books/import-folder/cleanup/recycled-emptied`: What the clean-up moved is deleted from the recycle folder by `import.cleanup` once due, and not before (2026-12-20: built)
- [x] 5.89 `/books/import-folder/cleanup/off`: With "Clean up after filing" off, the best format is still filed, and the second copy, the cover, the folder and an empty folder stay, two days on too; a person's delete moves only that file (2026-12-20: built)
- [x] 5.90 `/books/import-folder/cleanup/delete-refused`, and `/web/books/import-folder/delete` and `/web/books/import-folder/cleanup-setting` in `tests/test-web-books.c`: Delete this file and the delete of the files of one reason ask first on a page that lists the files, says that they go to the recycle folder of the disk for two days and that nothing in the library changes; refused without the CSRF token, to a viewer, for a file of another import folder, for a filed file and a link, and on a read-only disk; a file changed since the page showed it is left and read again; the setting is on for a new folder and is saved off and on (2026-12-20: built)

The review of pull request 145 (design.md, section 7, "Cleaning up after filing: the review of pull request 145"), in `tests/test-books-import-folder.c` unless named; each test failed before its fix where a test can show it:

- [x] 5.91 `/books/import-folder/cleanup-review/delete-what-was-shown`, and `/web/books/import-folder/delete` in `tests/test-web-books.c`: A delete posts each file as the page showed it (its five values); once another file has the name, the delete is refused with why and nothing moves; as the page shows it then, it is deleted; a post of ids alone is refused, and of two files one no longer shown is left while the other goes (2026-12-20: built, S2)
- [x] 5.92 `/books/import-folder/cleanup-review/being-written-holds`: A folder that holds an rsync temporary name (`.name.XXXXXX`), a qBittorrent `.!qB` name, or a file changed within the settle time keeps its small files; they go once that is over (2026-12-20: built, S3)
- [x] 5.93 `/books/import-folder/cleanup-review/best-format-waits-for-settling`: A MOBI that settled waits while an EPUB beside it still settles; the EPUB is filed and the MOBI is a second copy (2026-12-20: built, S4)
- [x] 5.94 `/books/import-folder/cleanup-review/best-format-waits-for-stop`: While the EPUB of a drop waits for a person (its name taken in the Books folder), the MOBI beside it waits too, runs on; after Try again the EPUB is filed and the MOBI is a second copy (2026-12-20: built, S4)
- [x] 5.95 `/books/import-folder/cleanup-review/apple-double`: A Mac's `._saltmere.epub` and `._cover.jpg` are small files that go with the book, never book files (2026-12-20: built, S6)
- [x] 5.96 `/books/import-folder/cleanup-review/empty-folders`: A folder emptied by hand of a book file the look listed is removed a day on; an empty folder that never held one (a mount point whose disk is away) stays, three days on too (2026-12-20: built, d)
- [x] 5.97 `/books/import-folder/cleanup-review/waiting-removed-by-hand`: Once a person removes by hand a file that waited for them, the cover left with it and its folder go (2026-12-20: built, f)
- [x] 5.98 `/books/import-folder/cleanup-review/book-copied-in-meanwhile`: A book file copied into a folder between its survey and the moves of its small files stops the moves; once that book is filed, the rest goes (2026-12-20: built, g)
- [x] 5.99 `/books/import-folder/cleanup-review/delete-while-removed`: A person's Delete of a second copy while the clean-up removes it waits for the row, finds it changed and is refused; one removal, recorded once (2026-12-20: built, a)
- [x] 5.100 `/books/import-folder/cleanup-review/choose-kept`: A person's Choose of a second copy made while the clean-up removes another is kept, not read again, and the copy is judged by it on the next run (2026-12-20: built, b)
- [x] 5.101 `/books/import-folder/cleanup-review/removal-records-kept`: While a removal is under way the import folder is not removed and keeps its kind; a second copy with another name elsewhere (a download client's hard link), stopped after its move, is recorded in the recycle folder and deleted from there by `import.cleanup`, its other name kept; a removal whose own row went meanwhile is recorded all the same (2026-12-20: built, c)
- [x] 5.102 `/books/import-folder/cleanup-review/old-copy-judged-again`: A second copy judged while the clean-up was off (or before migration `books_import_cleanup`) is identified again before anything moves, and removed once judged again (2026-12-20: built, e)

## 6. Stage 4: series (simple, after stage 1)

Build:

- [x] 6.1 Migration `books_series`: `meta_book_series`, `meta_book_series_member`, `book_follow`. (2026-12-19: built; the two series tables came with stage 1's metadata, so `books_series` adds `book_follow`, `book_follow_work` (what each follow met, took or left out, and why), `book.follow_id` and the history's kinds `followed` and `unfollowed`; design.md, "Stage 4 and 5 as built".)
- [x] 6.2 Follow and unfollow a series; the refresh of follows within `books.provider_budget`; "Only main books"; the Series page. (2026-12-19: built; followed from a book's page or the Series page, the job `books.refresh-follows` every hour for the follows that are due (`books.refresh_follows`, a day), the notice after three failed reads in a row; design.md, "Stage 4 and 5 as built".)
- [x] 6.3 The guide page "Follow a book series". (2026-12-19: built; `docs/35-follow-a-book-series.md`.)
- [x] 6.4 "Send to <device> when it arrives" on a followed series, each person's own, off by default, for the books filed after the choice (stage 2b, task 10.10). (Built with the mail client: on the follow's own page.)

Tests, `books`, in `tests/test-web-books.c`:

- [x] 6.10 `/books/series/four`: A series of four.
- [x] 6.11 `/books/series/published-later`: A book published later.
- [x] 6.12 `/books/kindle/send-when-it-arrives-series`: From a followed series. (The send from a follow's wish, in `/books/kindle/arrival-never-fails-import`, and the choice on the follow's page, `test-web-books-kindle.c`.)

Tests, `metadata`:

- [x] 6.20 `/meta/hardcover/refresh-share-spent`: The refresh's share is spent. (In `tests/test-meta-hardcover.c`.)

The review of pull request 143 (design.md, "Stage 4 and 5 as built", the review's list):

- [x] 6.21 `/books/follow/end-keeps`, in `tests/test-web-books.c`: Stop following with "Also remove the books it added that have no file" keeps a book with a search queued and a book that another follow met, and removes a book only when nothing of it is anywhere, checked and removed in one transaction under the claim's lock; another follow's list says of a book a person removed that it was removed, and why.
- [x] 6.22 `/books/follow/start-cut-short`, in `tests/test-web-books.c`: A start of "All books" whose first add fails keeps the follow with the person's choice and says so; the refresh then adds exactly the ticked books without asking Hardcover again.
- [x] 6.23 `/books/follow/failed-reads`, in `tests/test-web-books.c`: A series answer with no book Axis keeps, and an author's list with no work while the follow met some, are failed reads that mark nothing gone and say that Hardcover may have merged it; the fuzz seed `series-no-book` holds the answer that made the fuzz check abort.
- [x] 6.24 `/books/follow/failed-reads`: Three runs while Axis is signed out of Hardcover are no notice of any follow; a failure that is the follow's own is counted.
- [x] 6.25 `/books/follow/weighed-again`, in `tests/test-web-books.c`: A novella skipped at 2.5 is added once Hardcover gives it a whole place.
- [x] 6.26 `/books/follow/weighed-again`: A new book of the author's listed with no date when the follow begins waits for its date, and is added once it is dated after the follow began.
- [x] 6.27 `/books/follow/not-again`, in `tests/test-web-books.c`: A book a person removed is not added by a follow begun anew, which says why.
- [x] 6.28 `/books/follow/not-again`: A work Hardcover lists under a new key that is the same book as one Axis manages is not added a second time, and its reason names that book.
- [x] 6.29 `/meta/hardcover/author-list-cut`, in `tests/test-meta-hardcover.c`: An author's list of one full page is whole; one still full at the tenth page, or a page answered twice, is cut.
- [x] 6.30 `/books/follow/not-again`: An add for a follow that has ended adds nothing (the add locks the follow, which a refresh racing Stop following meets).
- [x] 6.31 `/meta/hardcover/refresh-share-waits`, in `tests/test-meta-hardcover.c`: A follow that needs more of the share than is left waits for the next UTC day, and the follows behind it are read when there is share again.
- [x] 6.32 `/web/books/follow-run-and-pages`, in `tests/test-web-books.c`: A run of the refresh keeps to its time and leaves the rest to the next run; past 200 follows, the Series page lists the others by name, each linking to its own page; a form's answer for a follow that is gone links to the page of its kind.
- [x] 6.33 The help of `books.provider_budget` and the Series and Authors pages say that the share caps the refresh only; the notice and the follow's problem say that Hardcover may have merged a series or an author, and that following that one and stopping this one is the way out (in 6.23 and `/books/series/published-later`).

## 7. Stage 5: authors (simple, after stage 4)

Build:

- [x] 7.1 Follow an author, "only new books" or "all books" with the review list; the Authors page. (2026-12-19: built; the review is a page that a form post answers, and its own form adds what is left ticked; design.md, "Stage 4 and 5 as built".)
- [x] 7.2 The guide page "Follow an author". (2026-12-19: built; `docs/36-follow-an-author.md`.)
- [x] 7.3 "Send to <device> when it arrives" on a followed author, as for a series (task 6.4), with its test in `/books/kindle/send-when-it-arrives-series`. (Built with the mail client, as 6.4.)

Tests, `books`, in `tests/test-web-books.c`:

- [x] 7.10 `/books/author/only-new`: Only new books.
- [x] 7.11 `/web/books/author-all-reviewed`: All books, reviewed.

## 8. Stage 6: direct sources (hard)

Library Genesis comes first, then Project Gutenberg and Standard Ebooks (question 3, revisited). Anna's Archive shut down on 2026-12-16, so its download for members is dropped: its tasks below are closed as dropped (`design.md`, section 5, "Anna's Archive for members: dropped"). IRC is stage 6b, section 11. Axis passes no browser challenge in any way: no task here or later bundles, runs, automates or imitates a browser, or calls a challenge solver.

Build, first pull request:

- [x] 8.1 The definition format of a direct source, read by the definition engine within its bounds, with the fetch steps, a host left to a setting with no default, the meanings of answers (a key refused, a quota spent, a file unknown), a quota read from an answer, and a step that takes a file's MD5 from another source's result; a fuzz target `tests/fuzz/fuzz-book-source.c`.
- [x] 8.2 The protocol `direct` (Migration `books_sources`: `book_source` with its host and its quota last read, `book_source_use`, and the protocol in the checks of `download.protocol`, `import.protocol`, `book_grab` and `book_candidate`); a second built-in kind; a built-in kind's own folder as a property of the kind, not a YouTube branch; `axis_acquire_read_clients()` counting a built-in client apart.
- [x] 8.3 The fetch: HTTPS only, listed hosts only, no private address, no redirect to another host, the limits from rows, the temporary name, the checks, the challenge rest; an answer not of the definition's shape reported as a host that may be parked or seized, never as "nothing found". What was built differently from the design is in `design.md`, "Stage 6 as built, first part".
- [x] 8.4 The preferred kind of source as an ordered list of three.
- [x] 8.8 The book sources' traffic kind in `src/core/axis-outbound.h`, bound as an indexer's under the scope "internet", and listed on the Outbound network page.

Before the second pull request (needs the owner):

- [x] 8.30 One request to Anna's Archive's interface for members with the owner's key, on the owner's word. Made on 2026-12-22: its host answered 404 with a page, and its front page is a farewell (the site shut down on 2026-12-16). So the download for members is dropped.

Build, second pull request:

- [x] 8.5 The Book sources page: install from a file, the terms, the switch with its confirmation, who and when, the host when the definition leaves it to a setting, the limits, the use, the quota, the last refusal. Install refuses an id that begins with `axis.`, which is the IRC source's. What was built differently is in `design.md`, "Stage 6 as built, second part".
- [x] 8.6 The definitions of question 3's revisited answer, each off: Library Genesis (8.31) first, then Project Gutenberg (`data/definitions/books/axis-project-gutenberg.yml`) and Standard Ebooks (`axis-standard-ebooks.yml`), in a third pull request, with the contact address that Project Gutenberg asks for (8.100 to 8.106). What was built differently is in `design.md`, "Stage 6 as built, third part".
- [x] 8.9 The notices of a direct source, each naming it and linking to its row on Book sources: a browser challenge, a host that does not answer as the source does, a key refused, and, while a book waits for it, a quota or a daily limit spent.
- [x] 8.7 The guide page "Get books from a direct source" (`docs/37-get-books-from-a-direct-source.md`, written), and the review by someone who did not write it (pull request 153; its findings fixed with tests 8.80 to 8.99, and recorded in `design.md`, "Stage 6 as built, second part").
- [x] 8.31 The definition of Library Genesis (`data/definitions/books/axis-library-genesis.yml`): its search by plain requests by title, author and ISBN; each result's MD5, format, size, language, title, authors and ISBN; its download pages; the file checked against the listed MD5; the host a setting with no default.
- [x] 8.32 Dropped on 2026-12-22: the definition of Anna's Archive's download for members.
- [x] 8.33 Dropped on 2026-12-22: where to get a member's key, on Book sources.

Tests, `books`:

- [x] 8.10 `/books/sources/installed-off`: Installed and off.
- [x] 8.11 `/web/books/sources-switched-on`: Switched on (`tests/test-web-books-sources.c`).
- [x] 8.12 `/books/sources/another-host`: Another host.
- [x] 8.13 `/books/sources/daily-limit`: The daily limit.
- [x] 8.14 `/books/sources/challenge`, and `/web/books/sources-notice` for the page and the link: A challenge, with its notice.
- [x] 8.15 `/books/sources/no-host`, and `/web/books/sources-library-genesis` for the page: No host.
- [x] 8.16 `/books/sources/parked-host`: A parked host, with a made-up source; the words are tested where the row will read them.
- [x] 8.17 Dropped on 2026-12-22: `/books/sources/libgen-through-members`.
- [x] 8.18 `/books/sources/libgen-own-pages`: From Library Genesis, with pages of its shape made up (`tests/fixtures/sources`).
- [x] 8.19 Dropped on 2026-12-22: `/books/sources/members-quota`.
- [x] 8.40 Dropped on 2026-12-22: `/books/sources/members-none-left`.
- [x] 8.41 Dropped on 2026-12-22: `/books/sources/members-not-a-member`.

Tests, `downloaders`:

- [x] 8.20 `/download/direct/fetched-checked`: Fetched and checked.
- [x] 8.21 `/download/direct/checksum-differs`: A checksum that differs.
- [x] 8.22 `/web/downloads/direct-not-configured`: Not a configured client.
- [x] 8.23 `/acquire/clients/direct-not-torrent`: A torrent client is not a direct client.
- [x] 8.25 `/download/direct/source-fault/...`: The source is at fault (a challenge, an answer that is not its own, a failure, a refusal, a wait it asks for, no answer), and how long the release waits after each.
- [x] 8.26 `/download/direct/third-failure/...`: A file that fails again and again.
- [x] 8.27 `/download/direct/here/...`: Axis is at fault (a disk that takes no file, the outbound interface down).
- [x] 8.28 `/books/sources/by-md5/once`: Two ways to a file, in `tests/test-books-sources.c`.

Tests, `outbound-binding`:

- [x] 8.24 `/outbound/book-sources/direct-interface-down`: A direct source while the interface is down (in `tests/test-books-sources.c`; that the connection itself is refused is `/outbound/namespace/book-source-down` in `tests/test-outbound.c`).

The review of pull request 150 (design.md, "Stage 6 as built, first part", the review's list), in `tests/test-download-direct.c` for `/download/direct/` and in `tests/test-books-sources.c` for the rest:

- [x] 8.50 `/download/direct/third-failure/...` and `/download/direct/next-best`: A failure that concerns the file counts, with bytes or without: the release waits a day, the next best is taken, a person can still grab it, and the third in seven days is its fault.
- [x] 8.51 `/books/sources/by-md5/once`, `/both-fail` and `/one-rests`: Each way's verdict is kept with its source; one that failed by the release's fault is not asked again, the release waits for the other, and the blocklist takes it only when both say so.
- [x] 8.52 `/download/direct/here/disk` and `/interface`: Axis's own failure is held against no release and no source, and has every direct release wait an hour or until a file is fetched.
- [x] 8.53 `/books/sources/lasting-name`, `/definition/refused` and `/definition/search`: A release is named by a checksum that the source states or by its `id`; a definition with neither is refused, and a result with neither is left out.
- [x] 8.54 `/download/direct/changed-meanwhile/...` and `/books/sources/search-meanwhile/off`: A source switched off, removed or changed is asked nothing more, and a file that was coming gets no name.
- [x] 8.55 `/books/sources/patience/...`, `/books/sources/clock` and `/definition/bounds`: A search waits at most half a minute for its turn, a definition at most 60 seconds in all, and a clock that was ahead holds nothing up.
- [x] 8.56 `/download/direct/page-in-place/...`: A page in place of the file is read for what the definition says, then for a challenge, and else counts as an answer that is not the source's.
- [x] 8.57 `/books/sources/new-revision/...` and `/books/sources/search-meanwhile/definition`: What an old host or definition found is deleted, and a fetch made for it fails without counting.
- [x] 8.58 `/books/sources/longest-rest` and `/longest-rest/quota`: A shorter rest never replaces a longer one, and none replaces one without an end.
- [x] 8.59 `/books/sources/definition/bounds`: More than 32 fields are refused.
- [x] 8.60 `/download/direct/type-ignored/...`: The type refuses nothing.
- [x] 8.61 `/books/sources/definition/refused`: Request headers and the row filter `andmatch` are refused.
- [x] 8.62 `/books/sources/key/other-hosts` and `/definition/refused`: The key goes when the definition's hosts differ, and may be in no row, no field and no address that leads anywhere.

The second pull request (design.md, "Stage 6 as built, second part"):

- [x] 8.70 `/books/sources/definition/redirect`, `/definition/refused` and `/download/direct/redirect/...`: A step that expects a redirect: where it may lead, what never gets the key, and what is wrong with one; fuzzed with the other steps.
- [x] 8.71 `/books/sources/parked-host/not-found`: A search that a host answers with 404 is a host that does not answer as the source does.
- [x] 8.72 `/books/sources/own-ids`: Install refuses an id that begins with `axis.`.
- [x] 8.73 `/books/sources/switch-needs`: A source whose terms do not say whether automated clients are permitted is switched on only when it is confirmed by its name, as one whose terms do not permit them is.
- [x] 8.74 `/books/sources/daily-limit` and `/daily-limit/searches`, `/key/quota-spent`: What is used up is a notice only while a book waits for it.
- [x] 8.75 `/books/sources/libgen-search` and `/books/sources/shipped`: What the definition of Library Genesis asks and reads, what it takes for "nothing found", and that it names no address.
- [x] 8.76 `/download/direct/too-large/page`: A page on the way to a file that is too large is not the source's, and says nothing of the file's size.
- [x] 8.77 `/web/books/sources-from-file`, `/sources-key`, `/sources-limits`, `/sources-newer` and `/sources-viewer`: The rest of the page.

The review of pull request 153 (design.md, "Stage 6 as built, second part"):

- [x] 8.80 `/books/sources/libgen-own-pages/no-such-file`: A download page that says that the site has no such file is the release's own: the release goes on the blocklist at once, and the source does not rest and has no notice.
- [x] 8.81 `/download/direct/redirect/not-https` and `/books/sources/libgen-own-pages/sent-on`: An address that the source's redirect gave and that cannot be used, and a file server that sends Axis on, are the source's fault and count, and put nothing on the blocklist at once.
- [x] 8.82 `/books/sources/shipped-ids` and `/web/books/sources-from-file`: An id that begins with `axis-`, in any case, is refused from a file unless its text is the shipped one; the shipped text installs and updates as before.
- [x] 8.83 `/books/sources/stale-form` and `/web/books/sources-stale-forms`: The host, the key and the limits are saved only for the revision that the person looked at.
- [x] 8.84 `/books/sources/daily-limit`, `/challenge` and `/web/attention/reason`: What is used up has the kind `books.source_used`, with its line in the catalogue of reasons.
- [x] 8.85 `/books/sources/parked-host`: The same host saved again keeps a rest and the last refusal.
- [x] 8.86 `/download/direct/redirect/private-address`: A failure at the file server that the source named says where Axis was sent, and does not tell a person to set another host.
- [x] 8.87 `/books/sources/libgen-isbns`: The ISBN that was asked for is kept when several are listed beside a title.
- [x] 8.88 `/books/sources/deadlines`: A search's page has 30 seconds, a page on the way to a file 120, and a page the whole of its time to begin.
- [x] 8.89 `/books/sources/definition/redirect`: The key is not part of a host name, in any case of letters.
- [x] 8.90 `/books/sources/definition-marks` and `/web/books/sources-markup`: Direction marks and markup in a definition's texts.
- [x] 8.91 `/web/books/sources-unreadable`: A definition that cannot be read has no kind and no terms on its card.
- [x] 8.92 `/web/books/sources-library-genesis`: A search of two requests is said to be two requests.
- [x] 8.93 `/web/books/sources-library-genesis` and `/web/books/sources-from-file`: A pasted address is accepted, the saved name is shown, and a name that is none stays in the field with what is wrong.
- [x] 8.94 `/books/sources/daily-limit`: "its 1 file of the day".
- [x] 8.95 `/builtin/check-book-source`: `axisd --check-definition` reads a file with `source: books`.
- [x] 8.96 `/web/books/sources-fetching-count`: The files being fetched are counted on the card.
- [x] 8.97 `/web/books/sources-forms-need-a-token`: Every form is refused without its token.

The owner's wish of 2026-12-23, a link to a page that shows which addresses answer (`host-status`):

- [x] 8.98 `/books/sources/definition/read`: A definition's `host-status` is an HTTPS address with a sentence, and any other address keeps the definition from use.
- [x] 8.99 `/web/books/sources-library-genesis`: The card links to it beside the host, for a source installed from an earlier version of the definition too.

The third pull request (design.md, "Stage 6 as built, third part"):

- [x] 8.100 `/books/sources/definition/contact`: A definition names those of its own hosts that ask for a contact address, and no other; one whose host is a setting names none. Fuzzed with the rest of the form.
- [x] 8.101 `/books/sources/contact/needed`, `/contact/taken-away/search`, `/fetch` and `/request`: Without a contact address the source is not switched on, and one that is on is asked nothing, a request about to be made included, which is held against neither the release nor the source.
- [x] 8.102 `/books/sources/contact/told/...` and `/contact/sent-on`: The address goes to the hosts that ask, and not to another listed host, an address that an answer gave (at the host that asks too), a host that a redirect names, or a source that does not ask; and it is in no row of the source's.
- [x] 8.103 `/books/sources/gutenberg-search`, `/books/sources/gutenberg`, `/gutenberg/another-language` and `/gutenberg/no-such-file`: What the definition of Project Gutenberg asks and reads, the entries that are no books, the empty search, the file from the mirror, a file in a language that the profile does not take, and a 404 of the mirror, with a list of its shape made up (`tests/fixtures/sources`).
- [x] 8.104 `/books/sources/standard-ebooks-search`, `/books/sources/standard-ebooks` and `/standard-ebooks/no-such-file`: The same of Standard Ebooks: two requests and no more, and a path that leads out of its books is none.
- [x] 8.105 `/books/sources/shipped/public-domain` and `/builtin/check-book-source`: What the two definitions say of themselves: their hosts, terms and limits, and who gets the address.
- [x] 8.106 `/web/books/sources-public-domain`: Their cards: the contact address that is asked for, where it is set, who gets it said before the switch, and why nothing is asked once it is taken away.
- [ ] 8.107 A first search and a first file of each by an administrator of a real installation, which settles what was not seen (design.md, "Believed and not confirmed").

Tests, `web-shell`:

- [x] 8.42 Dropped on 2026-12-22: `/web/books/sources-members-key-where`.

## 9. Stage 7: requests (hard, after stages 1 and 3)

`design.md`, section 10. Two pull requests, each reviewed by someone who did not write it. Part 2 is built by the rules P1 to P20, which are written so that each can be broken by a test.

Part 1, the requests and Axis's own pages. Build:

- [x] 9.1 Migration `books_requests`: the kind `book` on `request` and `request_closed_title`; `book_id` and `book_profile_id` with their indexes; the seven reasons to wait; one open request for each book; the switch and the limit on `app_user`; the two triggers that learn a book.
- [x] 9.2 The kinds as a table in `src/requests/`: every branch on movie or series has its third answer, and a kind that is not known fails the read.
- [x] 9.3 The Books module gives the facts of works, the works it has without managing them, the works that look like the same book, and an add inside the caller's transaction.
- [x] 9.4 Asking, following, the quota, approving with the add in one transaction, declining, closing, withdrawing, an account that goes, and the books that always wait.
- [x] 9.5 The Books module off or absent: nothing asked for, nothing shown to requesters, rows kept, a decline taken and an approval refused.
- [x] 9.6 The share of look-ups of books for people who are not administrators, in the metadata layer; pictures give way to questions; no background search of books for the other tabs.
- [x] 9.7 The pages: Request on the search results, on a book's title page and own page, and beside each book of a followed series or author; the Requests page, My requests and a request's own page; the defaults; People who ask and the new accounts' switches; the title page of a book says that it is a book.
- [x] 9.8 The notices: one for each waiting request for a book, the missing defaults, the User accounts page.
- [x] 9.9 The portal and its API refuse a book and leave requests for books out.
- [x] 9.10 The guide page [Let other people ask for titles](../../../docs/20-let-other-people-ask-for-titles.md) covers books, with its Verified note, and every shared page that speaks of requests.
- [x] 9.11 From the review of part 1: pictures wait in threads of their own and take their turn after 8 seconds; no automatic approval without the work's whole record; works without an author compared by their titles; the whole record read after a request, and by an administrator's look; an approval that looks again for the same book and names it before it adds; the share's three searches at once; an ask that runs again after a deadlock; no automatic approval that undoes a stop; an approval that meets a removal; closed titles among the works compared; a managed book's own folder and profile on the form; each title folded once.
- [ ] 9.12 A work that a search lists and whose provider then answers "not found": the refresh job writes `detail_fetched_at` for it (`mark_checked()`), so that it is not asked for at each run, and the request then takes its brief record for a whole one. Such a work can be approved automatically although a translation of it is in Books. It needs a mark of its own for "asked for and not there".

Part 1, tests:

- [x] 9.20 `/requests/book/*` (`tests/test-requests-books.c`): asked for, followed, the limit apart from the others, available in each of its ways, managed, stopped, approved with the add in one transaction, an add refused that decides nothing, a folder of another kind, declined and closed, withdrawn and handed over, two at the same moment, a book removed, two records merged, an unknown kind.
- [x] 9.21 `/requests/book/waits/*`: each of the reasons, the same book through two works managed, requested, had, removed and closed to requests, a work without an author, a translation by an edition's title, two automatic approvals at the same moment.
- [x] 9.22 `/requests/book/off/*`: the module off and absent.
- [x] 9.23 `/web/requests/book/*` (`tests/test-web-requests.c`): the cards, the title page, the lists, the defaults kept while Books is off, the people, the notices.
- [x] 9.24 `/web/requests/book/asked` and `/web/requests/book/follows` (`tests/test-web-requests.c`, whose fixture has both modules): a book's own page, and the books of a series and an author, for a person, for an administrator and for a person whose limit is none.
- [x] 9.25 `/meta-unit/share/*`, `/meta-unit/limit/spare` and `/meta-unit/limit/patience` (`tests/test-meta-unit.c`): the share of one person, of all, of the day, the picture that waits, and the one that has waited long enough; `/web/requests/book/share` (`tests/test-web-requests.c`): what is sent and what costs nothing.
- [x] 9.26 `/portal/api/fields/no-books` (`tests/test-portal-api.c`): the kind refused, a book's number as a movie, a person's requests without the book, a book's request not withdrawn. (Part 2 replaced it: what a portal of before is told is held by `/portal/api/books/p2-portal-of-before`.)
- [x] 9.27 `/requests/book/record/*`, `/requests/book/meets/*` and `/requests/book/keeps-its-own` (`tests/test-requests-books.c`, the first with a stand-in for Hardcover): the whole record read, not answered and beyond the share, read after a request and by an administrator's look, a few at a time; an approval that looks again; an ask or an approval that meets a stop, a removal and a deadlock; a managed book's folder and profile. `/requests/follow/deadlock` (`tests/test-requests.c`): the same for a series. `/web/requests/book/rows` and `/web/requests/book/read` (`tests/test-web-requests.c`).
- [x] 9.28 `/meta/limit/pictures-and-questions` and `/meta/limit/pictures-stopped` (`tests/test-meta.c`): searches answered and posters fetched while a job runs, and a stop while pictures wait. `/meta/hardcover/share-at-once` (`tests/test-meta-hardcover.c`): an administrator's search after a person's six.

Part 2, the portal and its API. Build:

- [x] 9.40 The API: the member `books`, the kind `book` of `search` and `request`, the members of a book, its state, covers by the number of the title (P1 to P17).
- [x] 9.41 The limits: the share of 9.6 with the person of the proof, the portal's own, the quota for books in `whoami` (P18, P19).
- [x] 9.42 The portal: the Books tab, a book's page, books in My requests, its reader of the new members, and a daemon that does not know `books`.
- [x] 9.43 The guide page and the portal's deployment guide.

Part 2, tests:

- [x] 9.50 One test for each of the rules P1 to P20, named by its number, in `tests/test-portal-api.c` and `tests/test-portal.c`.
- [x] 9.51 Seeds of the two fuzz targets for each new member.

Part 2, the review (an automated reviewer that wrote none of the code; the API and the portal, by reading and by tests of its own; not fuzzing, a container, clang or a real browser):

- [x] 9.52 At most two threads of the API wait for a book's record (`/portal/api/books/review-threads-that-wait`).
- [x] 9.53 A page of a book that a person who is not an administrator opens is not a view (`/portal/api/books/review-not-viewed`).
- [x] 9.54 A title that the answer may not name is a 404 before anything is fetched, for movies and TV too (`/portal/api/books/review-hidden-fetches-nothing`).
- [x] 9.55 A search of books that the share refuses gives back its entry in the portal's searches (`/portal/api/books/review-refused-search-not-counted`).
- [x] 9.56 A refusal of a session that waits keeps what was typed (`/portal/books/waiting-search-keeps-text`, `tests/test-portal.c`).
- [x] 9.57 The design says beside P5 that the portal may give out a cover for up to 10 minutes after Books is off.
- [x] 9.58 These fixes read by another session than the one that wrote them.

## 11. Stage 6b: IRC (hard, after stage 6)

Numbered 11 so that the tasks of the other stages keep their numbers. IRC is a direct source built into Axis (`design.md`, section 5b). Nothing is built before its design is reviewed. Nobody connects to an IRC network for this stage before the code is reviewed; the tests use a stand-in server and stand-in bots. The code comes in two pull requests: first what reads the lines, the offers and the lists of strangers, which changes nothing that Axis does and is reviewed as readers of hostile input; then the source, reviewed for who is asked, how often, and who is blamed.

Design, before any code:

- [x] 11.1 The design pass of the IRC source, in `design.md`, section 5b.
- [x] 11.2 The design reviewed by someone who did not write it, and the findings answered in the design, before 11.3 starts. Done on 2026-12-22. The owner decided three questions the same day: the channel's operators are not asked first (F1), a server whose certificate does not verify is accepted only when an administrator has trusted that certificate (F4), and the day has 45 searches and 45 requests for files (F5). The other questions keep their defaults.

Build, first pull request (readers and the connection helper):

- [x] 11.3 `axis_outbound_connect()` in `src/core/axis-outbound-connect.c`, unless task 10.16 built it before: a TCP connection that the HTTP client does not make, for a host name or an address, asynchronous (`axis_outbound_connect_async()`) and with a blocking form for the mail client; the binding asked on the socket before it connects; public addresses only when asked so; TLS 1.2 or later; a certificate that does not verify refused, unless the caller's own decision on its SHA-256 takes it, with what the server was given back after a refusal too; addresses to try before the name's; no proxy; `axis_outbound_connect_set_testing()`.
- [x] 11.4 `src/irc/axis-irc-line.[ch]`: a line's sender, command and parameters, a CTCP request, a DCC offer read from its end, the writer of a line. Fuzz targets `tests/fuzz/fuzz-irc-line.c` and `tests/fuzz/fuzz-irc-dcc.c`, with a seed of every form in `design.md`, of lines that are too long, and of offers with quoted names, names with spaces, port 0, IPv6 and numbers past their range.
- [x] 11.5 `src/import/axis-book-zip.[ch]`: the ZIP reader moved out of `axis-book-epub.c`, with the EPUB reader's bounds, tests and fuzz seeds unchanged. `src/modules/books/axis-books-irc-list.[ch]`: the list's ZIP or text, its lines by the grammar, the releases they make. Fuzz target `tests/fuzz/fuzz-irc-list.c`, with a seed of every form of line and of a ZIP that breaks each bound.

Build, second pull request (the source; after task 8.5, whose page it joins):

- [x] 11.6 Migration `books_irc`, as `design.md` gives it, and every place of the engine that must know the kind `irc` (the list is in `design.md`, "What is stored", with the cause `arrived`'s places in the shared layer, and the order that puts IRC last); the settings, the certificates that an administrator trusts (16 at most, forgotten with the network), the revision, the limits, the rests, the tidy. In the pull request of task 8.5: Install refuses an id that begins with `axis.`.
- [x] 11.7 The visit: the job `books.irc` on its queue, the connection to the servers that are trusted first and the stop before `NICK` at one that is not known, the session, what Axis answers and what it never answers, the pauses, the stop until a person acts, a person's stop of the job, Try the connection, settle (rows left in hand, fetches and open searches, whatever the state of the source), and what a restart does at each step. Its readers of what strangers send are made here, with a fuzz target of their own (`fuzz-irc-visit`): the colours taken out of a notice, and the nicknames of a NAMES reply with their marks (`@`, `+` and the rest).
- [x] 11.8 The searches: when the scheduler may ask, the question and its key, one question for several books, the pace, the offer of a list and the List bot, the words of the bots without the quoted question, the kept lists, the releases made of them (their name, title and authors cut to their columns), `AxisIndexerSearchPart.later`, the cause `arrived`. Its reader of the question that a bot's notice quotes is made here, compared with the file's name as the line writes it (`AxisBooksIrcFile.listed`) and not with its name with colons put back, and has a fuzz target of its own (`fuzz-irc-notice`).
- [x] 11.9 The files: which bot is asked, the request, the offer, the transfer through the direct client's steps (split out of `fetch_file()`), the file read once by the reader of its format, which bot's fault a failure is (never the release's), the next bot, and the volume's guard let go while the fetch waits and taken again when the offer comes.
- [x] 11.40 The row on Book sources, IRC's part of the manual search, the download's line and the notices, with the words of `design.md`; no script on a page.
- [x] 11.41 The guide page "Get books from IRC" with its **Verified** note, the pages of the guide that list what Books does, the upgrade note on `database.pool_size`, and the known limits in `openspec/project.md` (among them that not every outbound connection is made by the HTTP client, and that a book in an archive is not taken from IRC). The network's host in `NAMED_HOSTS`.
- [x] 11.42 Each pull request reviewed by someone who did not write it, with its findings fixed and tested. The second, pull request 160, had two reviews on 2026-12-23, one of the network's side and one of Axis's: every finding is accepted, and `design.md`, "Stage 6b as built, second part", says what became of them.

After the review, with the owner:

- [x] 11.43 Dropped on 2026-12-22, by the owner's decision on question F1: the channel's operators told about Axis by a person.
- [x] 11.44 The live test of `design.md`, section 5b, after the review of the second pull request's code: at most seven messages, the owner's present tool stopped meanwhile, stopped at the first refusal; what it settled written into "Believed and not confirmed", as shapes with made-up values. (2026-12-23: the first step, a visit without a message, is made and written down. The channel's topic asks people not to test scripts there, so the test stopped; it goes on only on the owner's word.) Done on 2026-12-23: five messages, three searches and two requests for a file, and nobody objected. The question as Axis sends it was accepted; the search bot answers with a line and then offers a `.txt.zip` list by DCC; a request by the whole line works; the offer is active DCC with a CRC in its words; the file arrives whole. Written into "Believed and not confirmed"; the two faults of the matching rule that it showed are 12.2.3 and 12.2.4.

Tests of the readers, in `tests/test-irc.c`:

- [x] 11.10 `/irc/line/...`: Every form of a line that Axis reads; one past 512 bytes is dropped up to its end; what is written has no control character, whatever it is given.
- [x] 11.11 `/irc/offer/...`: A name in quotation marks, with spaces, with `_` for spaces; a number of 32 bits and past it; an IPv6 address, which is a bad offer; a passive offer; a size of 0 and one that is missing.
- [x] 11.12 `/irc/list/lines`: The six forms of line in `design.md`, a file name's `- ` and `_ ` for a colon, a size in each unit; and what is dropped: an archive, audio, no format, not UTF-8, a control character, 351 bytes, and a sentence after `::INFO::` or `::HASH::`.
- [x] 11.13 `/irc/list/bounds`: 17 entries, 16 MiB inflated, 20,001 lines, 2,001 kept lines, a ZIP cut short, a ZIP without a text file, a plain text file.
- [x] 11.14 `/irc/list/releases`: Several bots with one file are one release, a bot is in it once, and its name and key are the same from another list; letters with accents are left out of the key and not changed.

Tests of the connection helper, in `tests/test-outbound.c`, in the first pull request:

- [x] 11.45 `/outbound/connect/...`: A connection is bound before it connects, and refused while the interface is down; an address that is not public is refused after a name was looked up; the next address of a name is tried; a certificate that does not verify is refused, taken when its SHA-256 is trusted (one that has ended too), and another one at the same name refused, with no byte of the caller's at a server that was refused; the addresses to try first; no proxy is taken from the environment.

Tests of the visit, in `tests/test-books-irc.c`:

- [x] 11.15 `/books/irc/visit`: Connected for a search. `PING` before the welcome, the join, the wait before the first message, `QUIT` after the quiet time; no connection while nothing waits.
- [x] 11.16 `/books/irc/answers`: `VERSION` is answered with Axis's name, to one nickname once a minute, also to a server by its name and without its closing mark (`answers-forms`); `TIME`, a person's message, an invitation and `DCC CHAT` are not answered, and are in no log; what the search bot says to the channel, and a kick, a part or a kill of somebody else, mean nothing for Axis.
- [x] 11.17 `/books/irc/nickname/...`: In use, in use three times, refused, changed by the network.
- [x] 11.18 `/books/irc/refused/...`: A kick, a ban from the channel, a ban from the network, an `ERROR` with the words of a kill or a ban before the welcome and after it, a forward to another channel, any other `ERROR` before the welcome three times in a row (30 minutes apart), and a second "cannot speak": nothing is sent after it until a person acts. `/books/irc/not-let-in/...`: a refusal that Axis does not know, an hour apart, and the third stops the source. `/books/irc/put-out/...`: the stop is in the database before `QUIT`; it holds with another channel or network since, with a database that was away, and when it comes while Axis leaves; and Try the connection alone ends it.
- [x] 11.19 `/books/irc/reconnect`: The connection drops. The pauses grow, and a rest that a person must end is not ended by them.
- [x] 11.20 `/books/irc/not-reached-for-an-hour`: It stays down. A notice while something waits, and none while nothing does. While the source rests, no job is queued a minute; a person's stop of the job rests the source for an hour, and Try the connection ends the rest.
- [x] 11.21 `/books/irc/restart/...`: Axis stops at each step of the table in `design.md`: nothing is asked twice in a visit, a list is there with its search or not at all, and a lost request is nobody's fault. A daemon that starts again and again connects once a minute (`again-and-again`).
- [x] 11.22 `/books/irc/switched-off/...`: Off, or with another channel, while a search is in hand, while a file comes, and right before a message: nothing more is sent, and a file that was coming gets no name.
- [x] 11.23 `/books/irc/certificate/...`: A server whose certificate is not known: the connection is closed before `NICK`, nothing is sent, the source rests until a person acts, and its row says the address, the name, the end date and the SHA-256. Trusted, the next visit connects, at the trusted address first. Another certificate at the same name stops the source again. One that was met after the page was drawn is not trusted by its button. A 17th is refused, Remove has Axis ask again, and another network forgets them all.

Tests of the searches, in `tests/test-books-irc.c`:

- [x] 11.24 `/books/irc/pace/...`: Spaced. Thirty books: a minute between any two messages, the scheduler asking only while fewer than half of the day's searches are used (at most 22 of 45), room left for a person's up to the 45th and none after it, 45 requests for files and no more, a second line after a 404 counted, a clock that was ahead holds nothing up, one that is put back frees neither the minute nor the day, and a question does not wait behind a `NAMES`.
- [x] 11.25 `/books/irc/not-asked-twice`: A kept list, and a kept "nothing", answer for 30 days; two clicks are one search; two books of one author with one question have a row each, and the second uses the answer of the first without a message; after three searches the scheduler asks no more, and a person can.
- [x] 11.26 `/books/irc/scheduler`: Not asked when another source has an acceptable release, nor when no source answered; asked when they found nothing.
- [x] 11.27 `/books/irc/list-offer/...`: A list that answers an earlier question, one from a stranger with a mark and one without, one from the List bot, one too large, "nothing found", and "denied" and its second try; a title with "Sorry", "Too Many" or "Denied" in a notice that quotes it; a list that does not come in 10 minutes, and the search sent again an hour later, three times, then failed.
- [x] 11.28 `/books/irc/list-arrives`: The list's releases are judged as any, the best is grabbed when nothing else was, and not when the book has a grab by then; a list that arrives while the same book's search runs is judged by the next try; a line of 350 bytes makes a release whose row passes the database's checks; `arrived` brings a book's next search forward and never back.
- [x] 11.29 `/books/irc/nobody-answers`: Three searches in a row to which the search bot says nothing have the source rest for a day; silent file bots do not.

Tests of the settle pass, in `tests/test-books-irc.c`:

- [x] 11.46 `/books/irc/settle/...`: A fetch waits and no visit runs, and the source is switched off, changed, refused, rests, or its interface goes down: the fetch fails with the right fault and nothing is on the blocklist. A row left `asked` or in hand by a crash, with the source off, is settled. A search whose book is gone, has a file, a hand-over or an open grab, or is not monitored ends without a message.

Tests of the files, in `tests/test-books-irc.c`:

- [x] 11.30 (in `tests/test-outbound.c`) `/outbound/book-sources/irc-interface-down`: IRC while the interface is down: neither the network nor a bot is connected to, and no release is blamed.
- [x] 11.31 `/books/irc/file`: The line is sent as listed, the file is received, counted, checked, named from its title and authors, imported, and nothing is sent on the DCC connection.
- [x] 11.32 `/books/irc/offer-not-asked/...`: An offer not asked for: from another nickname, of another name, after its time: no answer, no connection, nothing written.
- [x] 11.33 `/books/irc/bad-offer/...`: A passive offer; an address that is not public or is not a number of 32 bits; a low port: no connection, and the next bot is asked.
- [x] 11.34 `/books/irc/larger-than-said`: Larger than it said: nothing past the offered size is read, and an EPUB that is cut short is found before the import.
- [x] 11.35 `/books/irc/broken-transfer/...`: A transfer that breaks, stalls or takes too long: the same bot once more, from the start, then the next.
- [x] 11.36 `/books/irc/blame/...`: Every row of the two tables of faults in `design.md`: nothing from IRC is ever on the blocklist, whether every bot gave a bad file (DRM included), silent bots, a mute or a failing disk.
- [x] 11.37 `/books/irc/bot-rests/...`: A bot whose last request failed is not asked for a day, for any file, and the others are; a bot with no mark, and one that says "sorry" or "denied", are not waited for; one bot has one request in hand, four bots four; a bot is asked for one file three times in 30 days.

Tests, `web-shell`, in `tests/test-web-books-sources.c`, with the card's forms (`/web/books/irc-forms`) and the notices of 11.18, 11.20 and 11.23 (`/web/books/irc-notice`):

- [x] 11.38 `/web/books/irc-results-arrive`: Results as they arrive: the others at once, IRC's part asks for itself while a list is awaited, each of its sentences, and the list with IRC's releases when it came.
- [x] 11.39 `/web/books/irc-where`: An IRC network: the row without a nickname, with each state (a nickname that offered a list and was not taken among them), with what everyone in the channel sees, the link to the network's rules, the topic, a server that is not known with Trust this server, and the trusted ones with Remove; only for administrators; the notices and where they link.

## 12. The adversarial check of the whole module (hard, before the release that carries Books, and again after stages 6, 6b and 7)

The owner asked for this on 2026-12-16, as one part of the review of the whole repository (`openspec/changes/adversarial-review-of-axis`), whose rules hold here too. A stage's review reads that stage's change. This check attacks the module as it stands, across its stages, as someone who wants it to do harm would. It is done by someone who wrote none of the code under attack, on a copy of the code and a test installation with made-up books, never on a person's library. A finding counts when an input or a sequence of events that produces it is written down, and it is closed by a test that fails before its fix.

What is attacked:

- [ ] 12.1 A hostile book file, in every format a profile can take: a file made to crash, hang or exhaust a reader, an archive that expands without end, an entry name that leaves the archive, a file whose stated title, authors, ISBN or language are made to be refused by the database, to break a path or to pass as another book, and a file that is locked but does not say so where Axis looks. (Open after the check of 2026-12-23: the readers of MOBI, AZW3 and KFX were not attacked beyond their fuzz corpora, nor locks other than the PDF's; `design.md`, "The adversarial check".)
  - [x] 12.10 Part A, finding 5: a PDF whose trailer is the dictionary of a cross-reference stream with `/Encrypt`, more than 64 KiB from either end (a PDF of many objects), passed as readable. The 64 KiB from where its last `startxref` points are read too, and it is locked. `/book-file/pdf-xref-stream`; the seed `locked-xref-stream` of `fuzz-book-pdf`, read by `/book-file/hostile`.
  - [x] 12.11 Part A, finding 7: two made-up titles of 1,000 bytes of "a and a and ..." took seconds a pair in the reading of two books (`axis_books_title_pair()`). A title of more than 400 bytes is never read as two books. `/books/match/pair-bounded`.
- [ ] 12.2 A hostile answer of a provider, an indexer, a download client and (from stage 6) a direct source or an IRC bot: a title or an author's name made to become a path outside the library folder or the name of another book's file, text made to be read as markup in a page or a notice, an answer without end, a redirect or an address that points into the local network, and a cover's address on another host. (Open after the check of 2026-12-23: IRC's transfers and lists and a ZIP list made to expand were read and not run against a stand-in network, and a DNS answer that changes was not tried.)
  - [x] 12.2.1 Found by the attack on the pages and secrets (2026-12-23, finding 4): a cover of Open Library behind its redirect to the Internet Archive was asked there with the contact address in the User-Agent. A hop off the origin now gets plain `Axis/<version>` (`AxisHttpConfig.offsite_user_agent`, set by `axis_meta_fetch_config()`); `/http/image-hosts/no-contact`.
  - [x] 12.2.2 Found by the same attack (finding 2): an IRC network's words of a ban (`Closing Link: nick[~user@address]`) were kept and shown whole, to people who are not administrators and in the notice. The words are kept with Axis's nickname as "Axis" and the address blanked (`axis_books_irc_words_kept()`), Axis's own sentences name no nickname, and only the card on Book sources shows the words: a book's page, its manual search, the searches that failed, the fetches and the notice say Axis's own sentence (`axis_books_irc_refusal_plain()`); `/books/irc/refused/glined-address`, `/books/irc/refused/kick-names-axis` and every `/books/irc/refused/...` case.
  - [x] 12.2.3 Found by the live test of IRC (11.44), not by an attack: a release or a list line that writes the title's article after it, after a comma ("Saltmere Ledger, The - Ann Example"), was refused as another of the author's works. The search's key of a title puts "The", "A" or "An" back in front first, for every source (`axis_books_match_key()`); the import folder's matcher and the rule of a second copy left out such an article already and are unchanged (`design.md`, section 4, "After a live search"). `/books/match/article-at-the-end`.
  - [x] 12.2.4 Found by the same live test: when the provider lists two works of one title by one author, every release of the title was "it could be more than one book", a fixed rule, and a manual search offered no grab, so the book could not be had. No search takes such a release by itself; a manual search lists it with Grab this one, as the module's own rejection `two_works`, and its row and its confirmation say that Axis cannot tell which of the two works it is and name the other (`AxisAcquireHandPreview.caution`). A release ruled out as another book stays ruled out. `/books/match/two-works-one-title`, `/web/books/two-works-grab-this-one`.
- [ ] 12.3 A person's files: every sequence that could replace, delete, move or orphan a file in a library or a download, with two imports of one book at once, a daemon stopped at each step between the check and the record of the file, a disk that fills, a library folder that goes away and comes back, and a name that differs from one on disk only by case or by Unicode form. (Open after the check of 2026-12-23: no kill of a running `axisd` nor a power loss, kills during a helper's run, a direct fetch, an IRC transfer, Take it back, Delete this file or the Duplicates page, the MOBI converter beside an import or a Force import, titles in other Unicode forms on a disk that ignores case, a network file system, real vfat or exFAT disks, two real disks, and a Calibre library changed while it is read; and 12.23 and 12.24.)
  - [x] 12.12 Part A, finding 1a: a sequel, a part, a companion, a translation or a sample by the same author, which the provider does not list, was matched to the book and recycled as its second copy. A second copy goes by itself only when it has the SHA-256 of a file of its book that is seen on its disk, or gives a title and an author of its own, inside it, with an author of the book's, the title of the book's file whole (or the book's title with its own subtitle), no other language and a length that is not more than a quarter greater (`design.md`, section 7, "Which second copy goes by itself"); otherwise it waits with the rule that did not hold. `/books/import-folder/copy/not-a-copy`, `/books/import-folder/copy/goes/...` (mobi, article, label, record-subtitle, book-two, authors, shorter, same-bytes), `/books/import-folder/copy/waits/longer`, `/books/import-folder/copy/waits/pdf`, `/books/match/copy-of`.
  - [x] 12.13 Part A, findings 1b and 1c: a PDF beside a book (a map, errata, a guide) was taken for the book by its folders' names, and of a map and the book in one folder the map was filed and the book recycled. A file that says nothing of itself and whose own name says it is something else than its folders' book is not taken for it; two files of one folder that say nothing and fit one book alike both wait (`folder_alike`); one alone is filed as before. `/books/import-folder/says-nothing/beside`, `/books/import-folder/says-nothing/map`, `/books/import-folder/says-nothing/parts`, `/books/import-folder/says-nothing/alone`, `/web/books/import-folder/try-again`.
  - [x] 12.14 Part A, finding 2: a copy was recycled while the library's index listed a book file that was not on its disk (deleted by hand, moved into the import folder, its library folder renamed, its disk dead), so the only copy was deleted two days later. Before a second copy moves, the book's files are looked at on their disks under the read guard; none seen, the copy waits, its card names the file and says to scan the library, and it is taken up again once a file of the book changes in the index (then filed as the book's file) or an hour on. `/books/import-folder/copy/unseen/removed`, `/books/import-folder/copy/unseen/moved-in`, `/books/import-folder/copy/unseen/folder-away`, `/books/import-folder/copy/unseen/disk-dead`. The other places in Books that removed something because the index said another file was there, treated the same: "Delete this file" on the Duplicates page (12.16), and the folder of a direct or IRC fetch with `import.take_files` "hardlink", `/books/sources/gutenberg/folder-kept`.
  - [x] 12.15 Part A, finding 3: two works of one provider that share an ISBN (an omnibus whose editions name the novel's ISBN) became one record, and the second book's file was recycled. A title that the answering provider holds an id of its own for is never taken for another of its works by an ISBN. `/books/import-folder/shared-isbn`.
  - [x] 12.16 Part A, finding 4: "Delete this file" deleted a book's last file while its page said that another stayed, which was gone from its disk since the last scan. The page and the deletion count only the files seen on their disks now. `/books/duplicates/delete-keeps-a-seen-file`.
  - [x] 12.17 Part A, finding 6 (and 12.8 for the matcher): the fuzz target `fuzz-books-copy` for the rule of a second copy and the matcher's reading of titles, with the property that what may go by itself fits the book and has the same title, no other part and no other language; seeds from the attack's table, each of which stops a rule like the clean-up's old one. Its first find fixed: a publisher's label left out must be the label word for word (`/books/match/copy-of`).
  - [x] 12.18 Part A, finding 8: after a person chooses one file of a blocked pack, the download's other books go with it once the import is done. Said on the import's page and in the guide (`docs/29-find-and-download-a-book.md`, "Which file is the book"). No test of its own.
  - [x] 12.19 Part A, finding 9: the comment of the released migration `books_identify` promises that a Calibre book folder whose work the store let go is matched again by the next read, which passes an unchanged folder by. The correction is in `design.md` (section 7, "Books already on disk as built"); the migration is not changed.
  - [ ] 12.20 Part A, worth adding: a notice for each clean-up that moved second copies ("Axis moved 12 second copies to the recycle folder; they are deleted on ..."). Not now.
  - [x] 12.21 Part C, finding 1: a file of the import folder whose book's name was taken in the Books folder (a file put there by hand since the last scan, or one in other letters on a disk that ignores case), or whose Books folder could not be written, was claimed, named back, taken for a changed file and claimed again every few minutes for ever, its reason on the page a third of the time. A taken name now moves nothing, and a file given back for any reason that waits for a person keeps the change time of its give-back (`keep_values()`). `/books/import-folder/waits-as-it-is/name-taken`, `/books/import-folder/waits-as-it-is/folder-unwritable`.
  - [x] 12.22 Part C, finding 2: on a disk that ignores case, a book filed into a folder that was there in other letters was recorded under the letters that Axis asked for, so the scan took the file for a new one and the book's own row for gone, and the book was searched for again; the import of a download did the same, for movies and series too. A folder that was there already is recorded by the name its parent lists for it (`axis_volume_write_listed_name()`, `axis_volume_write_mkdir_listed()`), in the import folder and the shared import. `/storage/write/listed-name`, `/books/import-folder/folder-in-other-letters`, `/import/folder-in-other-letters`; run once by hand on a tmpfs with casefolding.
  - [ ] 12.23 Part C, minor 7: a bind mount of the Books folder inside the import folder. The clean-up judges the library's own file (the same inode) a second copy; only the write layer's mount check stops the move, and the row settles again each run with a log line. Nothing is lost. The smallest fix, to pass by an entry whose inode is a book file's, would also pass by a hard link of a book's file that a person put into the import folder, which is recycled today as a copy of the same bytes: a decision first.
  - [ ] 12.24 Left by 12.22: the YouTube fetch records the folders that it asked for, not the names that a disk that ignores case lists for folders that were there; and a Force import onto such a disk into a folder of other letters is refused as a taken name. Nothing is replaced either way.
- [x] 12.4 The pages and forms of the module: each state-changing form without its token, from an account that is not an administrator and for a book of another kind, an identifier of a film or a series where a book's is expected, and the module switched off between the page and the form. Done on 2026-12-23 by part B, and by part C for the forms whose identifier part B could not judge (with storage writable: Delete this file, Force import, Choose, the import folder's settings and the follow of an author into the films' folder; IRC's settings take no identifier but their revision).
  - [x] 12.4.1 The import folder's Choose took the id of a film or a series and added it as a book, monitored and searched for (finding 3). `book_of_work()` refuses a title whose kind is not `book`, for every way in; `/books/import-folder/review/folder-names-differ`.
- [ ] 12.5 Secrets: that no provider's token, indexer's key, member's key, mail password or sign-in to a mail service is in a page, a log line, a job's payload, a plugin's event, an audit line or an error's text, with each fault path forced. (Open after the check of 2026-12-23: indexers' keys, download clients' passwords and Hardcover's refresh token and device code were read with their faults, not run with each forced; plugins were not switched on; mail's password was tried by the review of Send to Kindle's code, whose part given back across a cut is fixed (task 10.159); and 12.5.4.)
  - [x] 12.5.1 Hardcover's access token, given back in the error of an answer of 200, was kept whole in the log, a follow's last error, the pages (one for people who are not administrators) and the notice (finding 1). Each of Axis's tokens, the refresh token too, whole and each part of 12 bytes or more, is blanked out of the message before its cut at 200 characters, and a code that holds one is dropped (`axis_meta_json_graphql_answered()`). The same gap, a secret blanked only after the cut, was in `axis_http_scrub()` and the HTTP client's messages, which indexers' keys, download clients' passwords and media servers' tokens go through: they blank before the cut now. `/meta/hardcover/parse/graphql-secrets`, `/meta/hardcover/token-given-back/schema` and `/other`, `/http/scrub-before-the-cut`, `/http/blank-secret`.
  - [x] 12.5.2 A direct source's key, given back by the source as the host of the file's address (which Axis writes small) or in a listed title, was in the log and in six tables (finding 5). It is blanked out of every fault's text, what is stored of it and the debug lines, in any case of letters, and a listed row that holds it is left out; `/books/sources/key/given-back/host`, `/redirect` and `/title`.
- [ ] 12.6 From stage 2b: a book's file given to a browser (its type, its file name, a book made to run script in the reader's pages under the content security policy), and mail (an address or a title made to add a header or a recipient, a book sent to an address that no administrator approved). (Open after the check of 2026-12-23: no real browser was used. Mail was tried by the review of Send to Kindle's code of the same day: addresses made to add a recipient, file names made to add a header and a send to an address that no administrator approved were refused; `design.md`, "The review of Send to Kindle's code".)
  - [x] 12.6.1 A heading inside the `br` of a heading ended the first heading early in a browser, and the two writers wrote it differently (finding 6). What a file puts inside a void element is placed after it, as its siblings; the seed `heading-in-br` is in the corpora of `fuzz-book-chapter` and `fuzz-book-chapter-served`, each run two minutes; `/book-read/chapter/content-model`, `/book-read/views-write-the-same-on-seeds`.
- [ ] 12.7 From stage 7: a requester who asks beyond the quota, for a book that a rule refuses, or through the portal for what only an administrator may do. (Open after the check of 2026-12-23: a request for a book that a rule refuses, the portal's limits for a day and the share of look-ups against a clock were not tried.)
- [x] 12.5.3 Newznab's error description is cut to 200 characters when it is parsed, before the indexer's key is blanked (`src/indexer/axis-indexer-newznab-parse.c`), so a key that the cut ends stays in part; and only Hardcover's tokens are blanked in part. Found by the fix pass of 12.5. Done on 2026-12-23: the description is read with room for a key past the cut (`AXIS_NEWZNAB_ERROR_READ_CHARS`) and cut once the key is blanked out; and, for part C's minor 6, a secret given back with a control character, a line break or a space inside it is blanked out of the cleaned text all the same (`axis_http_blank_spaced()`, in the HTTP layer's messages and `axis_http_scrub()`). `/newznab/key-given-back-in-an-error`, `/http/scrub-spaced`. A secret given back in part is 12.5.4.
  - [ ] 12.5.4 A secret given back in part, or in two halves, is blanked out only for Hardcover's tokens (parts of 12 bytes or more): an indexer's key, a download client's password and a provider's key are blanked whole only. Only the service that holds the key can give it back. A known limit unless the owner wants the rule of parts for them too.
- [ ] 12.8 The fuzz targets of the module: that each one reaches the code it names, asserts what the database and the file system need of the result and not only that nothing crashes, and has seeds for each finding above. (Open after the check of 2026-12-23 for the search's matching rule, `own_read()` in `axis-books-search.c`, which 12.2.3 and 12.2.4 changed and which has unit tests and no fuzz target. Part C read the 20 other targets of the module against the code that they name, and each replayed its corpus.)
  - [x] 12.8.1 Part C, minors 3 to 5. `fuzz-book-source` passed by every input that held the key and reached neither the module's blanking nor what it stores: the blanking and `axis_books_source_take_result()` are in `axis-books-source-take.c`, which the target links, and it judges answers that give the key back, in any case of letters, and asserts the checks of `book_source_release`; seeds `key-given-back` and `key-given-back-redirect`. `fuzz-irc-notice` asserts that an address standing alone and Axis's nickname are left out of the words kept; seed `kept-nick-words`. `fuzz-books-copy` has the seeds `slow-and-titles`, `waits-sample` and `waits-excerpt`. Each changed target ran two minutes; each new seed but the last two stops the code without its fix.

How it ends:

- [x] 12.9 A report among the documents of this repository, with made-up values only: what was attacked and how, each finding with its input, what was not attacked, and the fix and the test of each finding. No release carries Books while a finding that touches a person's files or a secret is open. Done on 2026-12-23: `design.md`, "The adversarial check (section 12 of the tasks)". Open there, for a fix or the owner's agreement as known limits: 12.20, 12.23, 12.24 and 12.5.4.

## 15. Reading Hardcover's answers, and a title's note of its edition (simple, after stages 4 and 5)

`design.md`, "Reading Hardcover's answers" and "A note of the edition". On 2026-12-20 a running installation showed "Hardcover's answers cannot be read" for two days: one ebook's search answer was refused whole, the reason was never logged, the import folder said "Hardcover did not answer" and tried again 13 times, each time raising the notice again, and the file's ISBN, which named the right work, was refused because the title kept its bracketed bonus story. No migration.

Build:

- [x] 15.1 The reader leaves out an entry of a list that is not of the shape Axis reads, or that Axis does not keep (a book of a search, a place and an edition of a work, a place of a series, a book and an edition of an author's books, an id of a search, an edition of an ISBN), with its reason and its Hardcover id, and uses the rest; only an answer whose frame cannot be read, or a list none of whose entries can be read, fails. A work is read with all its people or not at all. A list of works with one left out is not whole: a series' list is cut and an author's list is not complete, so nothing is marked gone. A book's `compilation` may be null (assumption 10) (`src/meta/axis-meta-hardcover-parse.c`).
- [x] 15.2 A GraphQL error: the first error's message (cleaned, at most 200 characters) and `extensions.code`. A code that says the question no longer fits the schema (`validation-failed`, `parse-failed` and the like) is an answer that cannot be read, "Axis's question no longer fits Hardcover: ..."; any other is no answer, `AXIS_META_ERROR_UNAVAILABLE`, a failure for the back-off (`src/meta/axis-meta-json.c`, `src/meta/axis-meta-signin.c`).
- [x] 15.3 One log line for each answer: a warning for one that cannot be read, with the question's kind and why; a line of information for one read with entries left out, with how many, why the first was and its Hardcover id. No token in either (`src/meta/axis-meta-hardcover.c`).
- [x] 15.4 The provider keeps, in memory, the reason of its last answer that could not be read, how many such answers came in a row, and when its last readable answer came; `AxisMetaProviderStatus` gives them, and a search's answer gives the reason when the provider answered but its answer could not be read (`src/meta/axis-meta-fetch.c`, `src/meta/axis-meta.c`).
- [x] 15.5 The notice "Hardcover's answers cannot be read" only after three such answers in a row, with the reason in short; "a newer version of Axis may be needed" only when the question no longer fits. The **Hardcover** card of Book details says when Hardcover last gave an answer Axis could read, and when and why the last answer could not be read (`src/modules/books/axis-books-web.c`).
- [x] 15.6 A trailing bracket that is only a note of the edition is left out when titles are matched and when the provider is asked, as a series is; an omnibus, a box set and a volume stay (`src/modules/books/axis-books-match.c`).
- [x] 15.7 The import folder's reason for an answer that could not be read: "Hardcover's answer about this file could not be read: ...; Axis tries again later", on the same back-off (`src/modules/books/axis-books-import-folder.c`).
- [x] 15.8 The fuzz target allows the new error and checks what is left out; seeds for a book, a place and an edition of another shape and for both kinds of GraphQL error; the stand-in Hardcover's fixtures and modes; the guide pages.

Tests, `metadata` and `books`:

- [x] 15.10 `/meta/hardcover/parse/left-out`: Entries of another shape left out of each list, with their reasons; a list none of whose entries can be read fails.
- [x] 15.11 `/meta/hardcover/parse/graphql-errors`: A question that no longer fits is unreadable; a database error, a timeout and an error without a code are no answer; a long message with a control character is cut and cleaned.
- [x] 15.12 `/meta/hardcover/other-shape`: One and two answers in a row that cannot be read are no notice, and the card says so; the third is; an answer read ends it.
- [x] 15.13 `/meta/hardcover/question-old`: Three "validation-failed" answers make the notice with "a newer version of Axis may be needed"; a "postgres-error" answer is a failure for the back-off and leaves the count as it was.
- [x] 15.14 `/meta/hardcover/book-left-out`: A search's books with one of another shape read with the two others, logged once, Hardcover still readable, and a file that fits one identified; a file whose title carries a note of its edition identified by its ISBN.
- [x] 15.15 `/books/match/title-fits`: Notes of the edition fit; an omnibus, a box set and a volume do not.
- [x] 15.16 `/books/import-folder/provider-unreadable`: The reason of a file whose answer could not be read, and its back-off.

The review of pull request 146 (2026-12-21) found one thing to fix before merge and eight more; these tasks fix them. Two findings stay as they are, as known limits in `design.md` and `openspec/project.md`: a bracket before a subtitle that reads as a series is left out of the title before the subtitle, and title keys stored before change only when their file is read again. No migration.

Build:

- [x] 15.17 A work whose answer left out one of its places in a series keeps the places stored before: storing it adds and updates places and takes none away (`AxisMetaBook.series_partial`, `src/meta/axis-meta-store.c`). A refresh of a followed series whose answer is cut marks nothing gone, even for a work that the store no longer lists in the series (`axis_meta_fetch_series_works()` says whether the list is whole, `src/modules/books/axis-books-follows.c`). Changes 15.1.
- [x] 15.18 A search's or an ISBN's answer read with books left out is partly read (`AxisMetaSearchAnswer.partly`, `left_out`, `left_out_why`): it is stored with `fetched_at` at the epoch, so a page shows it and the next ask goes to Hardcover again. Identification uses a partly read answer in which a book fits; one in which none fits is no answer, and the import folder's reason is "Hardcover's answer about this file left out N books it could not read: ...; Axis tries again later" (`src/meta/axis-meta-fetch.c`, `src/meta/axis-meta.c`, `src/modules/books/axis-books-match.c`, `src/modules/books/axis-books-import-folder.c`).
- [x] 15.19 A note of the edition is no matter on the file's side only: the file's title is matched and asked for as written first, and without its notes (`axis_books_bare_title()`) only when no work fits; a provider's title is never cut. "Sample", "excerpt" and "preview" are no words of a note. A bracket with a mark of a position or a word that starts with a digit stays, but for a year alone and an ordinal before "anniversary"; one that starts with "with", "plus", "featuring", "includes" or "including" is a note only with a word of what comes with a book. "No" and "number" mark a position in the series rule too. Duplicates compares a file's title without its notes (`src/modules/books/axis-books-match.c`, `axis-books-identify.c`, `axis-books-calibre.c`). Changes 15.6.
- [x] 15.20 A series' answer whose entries left out leave no book Axis keeps cannot be read, never one that lists no book (`src/meta/axis-meta-hardcover-parse.c`); the fuzz target checks that a series that fails leaves nothing out, with a seed.
- [x] 15.21 A GraphQL error with Hasura's codes of a refused sign-in (`invalid-jwt`, `access-denied`, `invalid-headers`) is Hardcover's HTTP 401: renewed and asked once more, then the same error and sign-in path as a 401. Any other GraphQL error that is not about the schema fails that question with `AXIS_META_ERROR_UNAVAILABLE` and never marks answers unreadable, but the answer counts as answered for the limiter: only a failure of HTTP backs off (`AxisMetaGraphqlRefusal`, `src/meta/axis-meta-json.c`, `src/meta/axis-meta-signin.c`). The stand-in Hardcover answers a refused token as Hasura does on request, with a fixture and a fuzz seed. Changes 15.2.

Tests:

- [x] 15.22 `/web/books/follow-place-left-out`: A work in two series whose place in the followed one is of another shape keeps that place after its work is fetched, and the follow marks nothing gone; a refresh whose series answer leaves the work out marks nothing gone while the store lacks the member; read whole again, the work is a member again.
- [x] 15.23 `/meta/hardcover/partly-no-fit` and `/meta/hardcover/book-left-out`: A partly read answer that no book fits is no answer, with the reason, stored at the epoch and asked again; once read whole, the file is identified. A partly read search is shown, fresh, with how many books were left out and why, and a file that fits one of its books is identified.
- [x] 15.24 `/meta/hardcover/edition-note-works`: With "Grey" and "Grey (Movie Tie-in Edition)" by the same author, a file "Grey" fits "Grey" only, a file "Grey (Movie Tie-in Edition)" fits that work only, a file "Grey (with bonus short story The Copperfen Gate)" fits "Grey", and "Grey (Sample)" and "Grey (Deluxe Edition, Book Two)" fit neither.
- [x] 15.25 `/books/match/title-fits`: A note fits on the file's side only; "(Sample)", "(Deluxe Edition, Book Two)", "(Illustrated, Part II)", "(Unabridged, Volume Three)", "(Deluxe Edition 2)" and "(With Love)" stay; "(25th Anniversary Edition)", "(2019 Edition)" and "(with bonus short story ...)" go.
- [x] 15.26 `/meta/hardcover/parse/left-out`: A work with a place of another shape is read with its places not whole; read as it is, whole.
- [x] 15.27 `/meta/hardcover/parse/left-out`: A series whose entries left out leave no book cannot be read; one with no book kept and nothing left out lists none.
- [x] 15.28 `/meta/hardcover/parse/graphql-errors` and `/meta/hardcover/signin-in-errors`: The codes of a refused sign-in are told from the schema's and Hardcover's own trouble; with the stand-in answering a refused token with "invalid-jwt", an expired token is renewed once with no back-off, a token refused just after its renewal fails the question with no back-off, and a refused renewal loses the sign-in.
- [x] 15.29 `/meta/hardcover/question-old`: A "postgres-error" answer fails its question, is not stored, starts no back-off, and the next question is asked at once.

## 16. A clean candidate among several, and a file read otherwise (simple, after section 15)

`design.md`, "A clean candidate among several, and a file read otherwise". On 2026-12-21 the owner saw 113 files waiting in the import folder, most of them with the right book first among those offered.

Build:

- [x] 16.1 A title's article written last ("Quiet Orchard, The"), a position joined to its series ("(Saltmere3)"), "(Complete & Uncut)" and a bracket that names a file's form ("[html]") are no matter (`src/modules/books/axis-books-match.c`).
- [x] 16.2 `axis_books_title_ends_with()` and `axis_books_title_after_series()`: a title after its series; never a volume alone or a book of an omnibus.
- [x] 16.3 `axis_books_no_author()`, `axis_books_name_author()` and `axis_books_swapped_author()`: a file with no author, and one whose title and author are swapped.
- [x] 16.4 `axis_books_query_author()`: initials written together in what a provider is asked.
- [x] 16.5 Of several works the one with exactly the file's title and author; of two, the one Books manages, else the first where the provider gives the most read first (`AxisMetaProviderInfo.most_read_first`). A comic, a play or a guide alone is offered, never taken.
- [x] 16.6 The ISBN's work also by a title after its series and by an author the file's name gives; an ISBN of another book set aside when the title, the author and the file's name agree on one work.
- [x] 16.7 `AXIS_BOOKS_MATCH_RULES` and `book_import_item.match_rules` (migration `books_match_rules`): a file that waits by older rules is matched once more by the next run.
- [x] 16.8 The guides 29 and 33.

Tests, `books` and `metadata`:

- [x] 16.9 `/books/match/title-fits` and `/books/match/title-around`: The rules of 16.1 to 16.4, each with what it must not take.
- [x] 16.10 `/meta/hardcover/match-twins`: Of a book listed twice and its volume, the first with exactly the title; one whose subtitle only notes the edition ("30th anniversary edition") counts, one whose subtitle is a volume does not; a volume by its own title; a comic alone is not taken for the book.
- [x] 16.11 `/meta/hardcover/match-otherwise`: A series before the title with and without an ISBN, an author misspelt inside the file, a title and an author swapped, and no author; each without its witness waits.
- [x] 16.12 `/meta/hardcover/match-otherwise`: The ISBN of another book is set aside only when the file's name says what the file does.
- [x] 16.13 `/books/import-folder/newer-rules`: A file stopped by older rules is matched once more, one by the rules of now is not, and one dismissed is left alone.
- [x] 16.14 `/books/match/cut-text`: A text kept for a Calibre library or a book file (`axis_books_cut_text()`) is cut to its bound, and one shorter than the bound is read no further than its end (`src/modules/books/axis-books-calibre.c`, `axis-books-identify.c`).

## 19. The name of the file, and what comes close (simple, after section 16)

`design.md`, "The name of the file, and what comes close". On 2026-12-22 a second large batch left files waiting whose names, or a second look, told what they were. No migration.

Build:

- [x] 19.1 `axis_books_read_name()`: the title, the author and the series that the name of a file gives, by the reader of releases' names.
- [x] 19.2 What in a name may tell another book than its title (a volume, a sample, a comic, a range, a year outside brackets): such a name only offers.
- [x] 19.3 `search_name()`: the name after the file's own words and before the folders' names; taken only for a file with no title, or with only the series and the number that the name gives; at most two more lookups for a file (`MORE_LOOKUPS`).
- [x] 19.4 `other_form()` knows notes, companions and guides, and reads the work's subtitle; an ISBN's work of another form is never the file's, and the novel is offered first.
- [x] 19.5 `axis_books_title_slip()`: a slip of one or two letters is offered, from the answers there are or from the author's books.
- [x] 19.6 `axis_books_title_pair()`: two books in one title; "First / Second" asked for when the ISBN is that of the first alone.
- [x] 19.7 `axis_books_no_person()` and "23. Title by Author" in `axis_books_folder_names()`.
- [x] 19.8 `axis_books_other_number()`: a title that is a number, in comparing and in asking.
- [x] 19.9 `AXIS_BOOKS_FOUND_NEAR` with its text in the import folder and its reason in identification; `AXIS_BOOKS_MATCH_RULES` is 4, so the files that wait are matched once more; the guides 29, 33 and 34.
- [x] 19.21 The name as Axis writes it, `Title - Subtitle - Author` in `Author/Title - Subtitle`, gives that author and that title, by the file's own author or by the folder above; `Author - Kind - 1999 - Title` gives the title after the year; a number is no author (found by reading the names of a real library, before the merge).

Tests, `metadata` and `books`, each with the words that Hardcover was asked for:

- [x] 19.10 `/meta/hardcover/match-name`: A file that says nothing, by every form of name; another author, a part, a range and a summary are only offered or not found.
- [x] 19.11 `/meta/hardcover/match-name`: A title that is only a series and a number, with and without an ISBN; another volume, series or author, and a title of its own, are only offered.
- [x] 19.12 `/meta/hardcover/match-folder`: The folders' book with no more lookups than before; a pack's folder; a name that gives another book or volume than its folder.
- [x] 19.13 `/meta/hardcover/match-number`: Both ways of writing a number, asked for only when needed; another number, and a title that merely holds one.
- [x] 19.14 `/meta/hardcover/match-guide`: The novel first and the guide or comic last, neither taken; a guide that says it is one, and a novel whose subtitle reads like a guide's, by the ISBN.
- [x] 19.15 `/meta/hardcover/match-pair`: The collection offered first and not taken; a file of the first novel with the ISBN of both.
- [x] 19.16 `/meta/hardcover/match-slip`: The work offered from the file's own search, from the author's books and from the name; not for another author, another volume or a short title.
- [x] 19.17 `/books/match/read-name`, `/books/match/number-titles` and `/books/match/near-titles`: The rules of 19.1, 19.2 and 19.5 to 19.8, each with what it must not take.
- [x] 19.18 `/books/import-folder/named-by-file`: Two files filed by their names, one of them stopped by the rules before these; two offered with their text; one whose name names nothing.
- [x] 19.19 `/identify/books/loose-file-by-name`: A loose file of a Books folder offered by its name, and one by its title with a slip; neither linked.
- [x] 19.20 `/meta/hardcover/match-unanswered`: A search by the name that is not answered is asked again later; one for a slip is let go.

## 17. A book's names keep its subtitle (simple, after section 16)

The owner's decision of 2026-12-22, which changes decision 1 of `design.md` ("Decisions for the owner"): without the subtitle, the books of a series that share a title differed only by a year, or not at all.

- [x] 17.1 A book's folder and file are named with its subtitle, but for a last one that is only a publisher's label; a name that is cut ends after a word; two books of one author have their year only when their titles make the same name (`name_parts()` in `src/modules/books/axis-books-import.c`, used by the import and by the import folder). A file filed before keeps its name.
- [x] 17.2 The guide 29, `design.md` and the spec.

Tests, `books`:

- [x] 17.3 `/books/import/names-keep-the-subtitle`: Two books of one title with two subtitles, a publisher's label, a long title, and two titles that make one name.

## 18. Force import: a second copy in place of the book's file (risky, after section 17)

The owner's words of 2026-12-22, `design.md`, section 7, "Force import"; migration `books_force_import`.

Build:

- [x] 18.1 `book_import_replace` and the trigger `book_import_item_word`; `axis_books_import_item_force_review()` and `axis_books_import_item_force()`; the run's part (`olds_check()`, `swap_in()`, `resume_filed()`, `old_retire()`, `replaced_run()`) in `src/modules/books/axis-books-import-folder.c`; `axis_volume_write_import_stage()` and `_unstage()`.
- [x] 18.2 The page that asks, Force import on the row of a second copy, and what became of the replaced files in "Moved in the last hour".
- [x] 18.3 Each button names what it tries: "Try the import again" (only where it can end another way), "Try the EPUB copy again", "Try adding it again" and "Try the plugin again".
- [x] 18.4 The guide pages 33, 07, 20, 24 and 31.
- [x] 18.5 The review by someone who did not write it. **(review)** (2026-12-22, 14 findings: the fixes are 18.13 to 18.17, and what was left is under "Known".)

Tests, `books`, in `tests/test-books-import-folder.c` unless named:

- [x] 18.6 `/books/import-folder/force/other-name`, `other-disk`, `same-name`, `same-name-copy`: The file waits a week with nothing replaced; once forced it is the book's one file, and the old one is whole in the recycle folder of its disk, recorded for two days with the book's name and the person; at each step the old file or the new one is whole at its place, the book has a file in the library, and nothing is searched for.
- [x] 18.7 `/books/import-folder/force/stop-*` (the same four, and two files of the same bytes): A stop at each step, and the next run finishes the import once.
- [x] 18.8 `/books/import-folder/force/changed-*` (the same four): A stop before the new file is in its place, and the book's file changed before the next run: what was begun is undone, both files are where they were, and the row says why.
- [x] 18.9 `/books/import-folder/force/outdated` and `word-ends`: A file, a file of the book or a destination that is not what the page showed; a dismiss; read-only storage, before and after the word; the clean-up switched on.
- [x] 18.10 `/books/import-folder/force/old-later`, `old-changed-stays`, `new-gone-old-stays`, `moved-then-new-gone`, `no-second-name`, `no-second-name-copy` and `emptied-meanwhile`: An old file that cannot go yet, one that changed, one whose new file is gone, and a second name taken out of the recycle folder before and after the exchange.
- [x] 18.11 `/books/import-folder/force/several-files`, `linked-elsewhere`, `linked-elsewhere-same-name`, `put-back`, `put-back-same-name`, `plugin-denies`, `plugin-cannot-say`, `what-hangs-on-it`, `what-hangs-on-the-name`, `with-cleanup`, `worse-and-none`, `retention` and `retention-same-name`; `/storage/write/import-stage` in `tests/test-volume-write.c`.
- [x] 18.12 `/web/books/import-folder/force` and `/web/books/import-folder/try-again` in `tests/test-web-books.c`: The link offered and not offered, the page's words, names that hold markup, an outdated form, a viewer and a post without the token refused, and the reasons whose import can be tried again.

From the review of 2026-12-22:

- [x] 18.13 A Force import that a stop left between its two files waits, and says for what, in place of being forgotten: `/books/import-folder/force/folder-unreadable`, `folder-renamed`, `unseen` and `neither-has-the-name` (these four also with `-copy`, for another disk), `folder-refuses`, `place-away`, `given-back` and `old-gone`.
- [x] 18.14 Nothing is recorded while the temporary name leads to the old file, and no name of the old file goes before the new one is on the disk: `temporary-stays`, `flush-same-name` (both also with `-copy`), `flush-other-name`, `emptied-with-another-link` and `emptied-in-the-run`; `axis_volume_write_flush_file()` in `/storage/write/import-stage`.
- [x] 18.15 The Books folder and the book are not removed while a file is on its way: `nothing-removed`, `nothing-removed-other-name`, and `/books/import-folder/review2/whole-copy-kept` for a copy that Axis keeps.
- [x] 18.16 The page that asks names the other files that wait for the book, and says of each what becomes of it: `others-go`, `others-stay`, and `/web/books/import-folder/force-others`, which also covers the card of a file that waits, a refused removal of its book, and the pages' words with a retention of 0.
- [x] 18.17 A test for each check that could be taken out unnoticed, seen to fail without it: `book-changed`, `book-changed-other-name`, `edited-during-copy`, `before-the-claim`, `new-unlinked`, `database-fails`, `waits-for-no-better`, `waits-for-none-beside`, `other-in-recycle`, `second-name-left` and `own-file`. (Two have none: `drop_partial()` meets no temporary name of an old file any more, and keeps its check, for it may be the one name of a person's file; the look at a taken name beside a file of the same name was taken out, since the exchange itself looks.)

Known, and left as it is:

- A disk that goes read-only, or goes away, while a copy to it waits to be exchanged or published keeps that copy in the Books folder as `.axis-partial-<number>`. The file it was copied from stays Axis's or goes back to the person, so nothing is lost; `axisd --check-database` lists the copy.
- A disk that goes read-only right after the new file was claimed leaves that file in `.axis-work` (`held`), where its row says that a person has to move it. Waiting, as after a stop, would be kinder.
- A disk that is away altogether, not only read-only, when a Force import is undone keeps the old file's second name in the recycle folder with no row: `import.cleanup` finds the file at its place later, and forgets the name. The book's file is not touched; the space of that file is freed only once that name is deleted by hand.
- A second name left so, when the same file is later replaced by one of its own name and a stop falls between the two steps: the recycle folder's row may name the older of the two second names, and the newer one stays. Both are names of the replaced file.
- A file that is filed without Force import, on one disk, and stops right after it got its place, still ends as "lost" when its folder cannot be opened on the next run. The file is in the library folder under its name, and the next scan finds it. This is as it was before Force import.
- A Books folder can be given another kind while a file is on its way into it, when the import folder files elsewhere by then and the folder holds no file that Axis lists. Its removal is refused; the change of its kind is not.

## 20. The card of a file in the import folder (simple, after sections 18 and 19)

`design.md`, section 7, "What the card of a file tells". The owner could not tell from two cards which books their files were: several novels in one, under the name of one of them. Migration `books_import_cards`.

Build:

- [x] 20.1 The card's order: what the file says it is or its name, one line of facts, the reason, the contents, the books offered, the path; what the buttons do once above the cards.
- [x] 20.2 `axis_book_file_inside()`: the length from the stated sizes, within bounds, and of an EPUB no more than its counted text makes; "That is long for one novel" from 1,500 pages on.
- [x] 20.3 The first 12 top entries of an EPUB's contents, closed under "What is in it"; `look_inside()` for the files that waited before.
- [x] 20.4 `axis_books_why_offered()` and what the store knows of each book offered; the ISBN's text says it once.
- [x] 20.5 `axis_book_file_blank_fd()`: a refused file with blank parts says that its download did not finish.
- [x] 20.6 A `.prc` file that is a MOBI inside is taken as one, in the import folder, in its clean-up and in downloads; any other is passed by.
- [x] 20.7 `axis_books_search_words()`: Choose the book opens with the search for the title done.
- [x] 20.8 "Try the import again" for a file that says nothing asks whether its name or its folders name a book (done before this section, by the pull request of section 19).
- [x] 20.9 The guides 29, 31 and 33, `design.md` and the spec.

Tests, each guard seen to fail a test when it is taken out:

- [x] 20.10 `/book-file/inside/pages`, `markup`, `impossible-sizes`, `mobi`, `contents` and `seeds`: Rounding and the bounds; entries that are not text; a directory and a header that state what cannot be; the navigation document, the NCX, one entry over the others, markup and marks of direction, twelve of twenty, a document past its bound.
- [x] 20.11 `/book-file/blank` and `/book-file/prc`: A tenth and just under it, a last part of a block, no file; `.prc` by its first bytes, and one that cannot be read.
- [x] 20.12 The fuzz targets of EPUB and MOBI look inside too, with three seeds (`ok-contents-nav`, `ok-contents-ncx`, `ok-long`).
- [x] 20.13 `/books/match/why-offered` and `/books/match/search-words`.
- [x] 20.14 `/books/import-folder/card/length-and-contents`: Kept with the row; not read by a look for a file that waited before, only when it is looked for again; nothing of a file that was replaced or changed.
- [x] 20.15 `/books/import-folder/card/blank-parts`: Broken and not its format; few blank blocks; nothing said before it is refused.
- [x] 20.16 `/books/import-folder/prc/filed-or-passed-by` and `beside-a-book`: Filed as a MOBI; passed by once, with no notice, also when it is small; changed into a book; the covers beside each.
- [x] 20.17 `/books/import/prc-mobi`, `/books/import/prc-other` and `/books/import/fake-release-prc`.
- [x] 20.18 `/web/books/import-folder/cards`: The three cards in their order, markup as text, no request to the provider, and Choose the book with its search done.

Open:

- [ ] 20.19 The contents of a MOBI: old Mobipocket files have them as a page of links in the text and KF8 ones as an index, and both need the text unpacked, which only the converter's helper does, in its sandbox.
- [ ] 20.20 The pages of an edition beside a book that is offered: neither provider's reader takes them, and the store has no place for them.

## 21. A cover for every book without one (simple, after section 20)

- [x] 21.1 One way of asking Open Library for a cover, by at most three ISBNs (`axis-books-covers.c`), for an add and for the job `books.covers`; the migration `books_cover_ask`; the cover of an edition for a work that has none.
- [x] 21.2 `/books/covers/ways`, `on-disk` and `in-calibre`, and `/books/import-folder/cover`: The cover comes to a book added by hand, by a follow, by a request and by an import folder, found on disk and in a Calibre library.
- [x] 21.3 `/books/covers/bound`, `isbns`, `other-work`, `not-answered`, `never-answered` and `unreadable`: Whom the job leaves alone, five books a run, three ISBNs a round, no question again before its time, a cover of another book not taken, and a provider that fails.

Open:

- [ ] 21.4 The cover inside a book's own EPUB, for a book with no ISBN.
