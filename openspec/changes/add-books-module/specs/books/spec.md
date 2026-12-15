# books Specification (delta)

## ADDED Requirements

### Requirement: The Books module is off until an administrator switches it on
The Books module SHALL be registered after the TV module and SHALL be off by default. While it is off, its pages SHALL answer 404, Books SHALL NOT be among the media types, no book SHALL be searched, grabbed or imported, and no books provider SHALL be asked. Switching it off SHALL remove nothing.

#### Scenario: A fresh installation
- **WHEN** Axis starts for the first time
- **THEN** the Modules page lists Books as off, and Media's second row does not name Books

#### Scenario: Switched off with books
- **WHEN** an administrator switches the module off while it manages books with files
- **THEN** the books, their files and their history stay, and nothing of them is searched until it is switched on again

### Requirement: A book is a work, and editions are evidence
A managed book SHALL be one work of the details provider, managed at most once. Its editions (each with its ISBNs, language and format family) SHALL be stored as evidence for matching and identification, and SHALL NOT be followed, searched for or chosen. Adding by an ISBN SHALL add the work of that edition.

#### Scenario: Added by ISBN
- **WHEN** an administrator types the ISBN of the paperback of "The Saltmere Ledger" by Ann Example in the Add form and adds the result
- **THEN** the work "The Saltmere Ledger" is managed, and the paperback is among its editions

#### Scenario: Twice
- **WHEN** a work that is already managed is added again, by its title or by the ISBN of another of its editions
- **THEN** it is refused, and the form links to the book's page

### Requirement: A book's state is shown and explained
Each managed book SHALL show one state worked out from the facts: Not out yet, Wanted, Searching, Downloading, To import, In library, Handed over, Needs attention or Not monitored. A book that needs attention SHALL say why and link to what resolves it. A book whose first publication is in the future SHALL NOT be searched for.

#### Scenario: Not out yet
- **WHEN** a book is added whose first publication date is next month
- **THEN** its state is Not out yet with the date, and no indexer is asked for it

#### Scenario: Nothing acceptable
- **WHEN** a book's search finds releases and its profile refuses them all
- **THEN** its state is Wanted, and its page lists each release with the reason it was refused

### Requirement: A format profile decides which release is acceptable and which is best
A book SHALL be judged by its format profile: the accepted formats in order, the accepted languages, the largest size, whether a retail release is preferred within a place, and whether a release that names no format is acceptable. A release SHALL be refused when its name states a format or a language the profile does not accept, when it is larger than the limit or smaller than 10 KiB, or when it is a pack, a summary, a study guide or an audio release. Accepted releases SHALL be ranked by the place of their format, then retail first when the profile prefers it, then by the preferred kind of source, then by seeders, then by age. Two profiles SHALL be built in: "Ebook, EPUB first" (EPUB, AZW3, MOBI) and "Ebook, any format" (EPUB, AZW3, MOBI, PDF, and releases that name no format).

#### Scenario: EPUB before MOBI
- **WHEN** a search finds `Ann Example - The Saltmere Ledger (2021) (retail) (mobi)` and `Ann Example - The Saltmere Ledger (2021) (epub)` under "Ebook, EPUB first"
- **THEN** the EPUB release is ranked first, and the MOBI release second

#### Scenario: A format the profile does not take
- **WHEN** a release states `pdf` and the book's profile is "Ebook, EPUB first"
- **THEN** it is refused with the reason that the profile does not take PDF

#### Scenario: A pack
- **WHEN** a release is named `Ann Example - Saltmere Cycle Books 1-4 (epub)`
- **THEN** it is refused as a pack of several books

### Requirement: A book with a file is not searched again
Once a book has a file in a Books folder, or a hand-over that was taken, Axis SHALL NOT search for, grab or import another release of it by itself, whatever its format and its profile. A person SHALL still be able to replace it from a manual search.

#### Scenario: A MOBI file
- **WHEN** a book's file is a MOBI and its profile puts EPUB first
- **THEN** the book is In library and the scheduler does not search for it

### Requirement: A release is matched to the work by title and author
A release SHALL be a match for a book only when its title, folded, is the work's title, its title without its subtitle, or the title of one of its editions in a language of the profile; when the family name of one of the work's authors is in the release's author part (or anywhere in the name when it has no author part); and when no other work of those authors, or of the provider's answers for that title, fits as well. An ISBN that the indexer states SHALL settle the match when it is an edition of the work and rule the release out when it is an edition of another work.

#### Scenario: Another book of the same author
- **WHEN** a search for "The Lanternwright" by Ann Example finds `Ann Example - The Lanternwright's Daughter (2019) (epub)`
- **THEN** the release is refused as another of the author's works

#### Scenario: Another author
- **WHEN** a search for "The Saltmere Ledger" by Ann Example finds `Bo Sample - The Saltmere Ledger (2020) (epub)`
- **THEN** the release is refused because no author of the book is named

### Requirement: Wanted books are searched for without hammering indexers
Wanted books SHALL be searched on a schedule, at most `books.searches_per_run` (5) in each run, least recently searched first, the time between two searches of one book growing from 6 hours to 7 days while nothing acceptable is found. A book searched 20 times without an acceptable release SHALL need attention, and SHALL be searched weekly from then on. A book with a grab in flight SHALL NOT be searched automatically.

#### Scenario: Pacing
- **WHEN** 40 books are wanted and the scheduler runs
- **THEN** at most 5 searches are queued, for the books searched least recently

#### Scenario: Twenty searches
- **WHEN** a book's twentieth search finds nothing acceptable
- **THEN** the book needs attention with the reason, and its next search is a week later

### Requirement: A finished book is checked from inside before it is placed
The import of a book SHALL open its file, bounded in size, depth and time, and read what it says of itself: an EPUB's package document (title, creators, language, identifiers), a MOBI's or AZW3's EXTH records (author, title, ISBN, language), and a PDF's trailer. The file SHALL be of the format its name states. A title and authors that do not fit the book, a language the profile does not accept, or an ISBN of another work SHALL block the import with what the file says and what the book is; a person MAY import it anyway. A file locked by DRM (an EPUB with `META-INF/rights.xml`, `META-INF/license.lcpl` or an encryption other than font obfuscation; a MOBI or AZW3 whose encryption field is not 0; a PDF with an `/Encrypt` dictionary) SHALL be blocked and SHALL NOT be imported anyway. A file that is not what its name says, or that cannot be read within the bounds, SHALL be blocked.

#### Scenario: The right book
- **WHEN** an EPUB whose package document says "The Saltmere Ledger" by Ann Example in English is imported for that book
- **THEN** the check passes, and the import's page shows what the file said

#### Scenario: Another book
- **WHEN** the file of a release for "The Saltmere Ledger" says "Copper Lanterns" by Bo Sample
- **THEN** the import is blocked, its page says what the file says and what the book is, and the book's page links to the import

#### Scenario: Locked by DRM
- **WHEN** a downloaded EPUB holds `META-INF/rights.xml`
- **THEN** the import is blocked as locked by DRM, the release is put on the blocklist, the book is searched again, and "Import anyway" is not offered

#### Scenario: A hostile file
- **WHEN** a downloaded EPUB is a ZIP whose entry would inflate past the bound, or whose package document declares an entity
- **THEN** the import is blocked as a file Axis cannot read, and nothing is written to the library

### Requirement: A book kept by Axis is filed as Author/Title
In a Books folder whose hand-over is "Keep the book here", a book's file SHALL be placed through the volume write layer at `<Author>/<Title>/<Title> - <Author>.<ext>`: the first author's name, the title without its subtitle, each made safe for a file name. Two managed works of one author with the same title SHALL each have their first year after the title. A file SHALL never be placed over another file.

#### Scenario: Filed
- **WHEN** the EPUB of "The Saltmere Ledger: A Novel" by Ann Example is imported into the folder `/books`
- **THEN** it is at `/books/Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub`, and the book is In library

#### Scenario: A name that is taken
- **WHEN** a file of another name already holds that path
- **THEN** the import does not replace it, is blocked with the path, and nothing is written

### Requirement: A book is handed to an ingest folder in one step
In a Books folder whose hand-over is "Hand it to Calibre-Web-Automated", the folder SHALL be an ingest folder: it SHALL be on a known volume, SHALL NOT be the volume's top, and SHALL NOT be scanned into the library. The import SHALL write the checked file into the work area of the ingest folder's volume, flush and verify it there, and rename it into the top of the ingest folder, never into a subfolder, under `<Title> - <Author>.<ext>` without replacing a name, so that the folder never holds a partly written file. The file SHALL be readable by others. The hand-over SHALL be recorded with the name, the size, the inode and the SHA-256. A book SHALL NOT be handed over again while a hand-over of it was taken, unless a person asks. Axis SHALL NOT read, change or delete anything else in the ingest folder.

#### Scenario: Handed over
- **WHEN** a checked EPUB of "The Saltmere Ledger" is imported into an ingest folder
- **THEN** the file appears in the folder under its final name in one rename, and the hand-over is recorded

#### Scenario: A crash before the rename
- **WHEN** the daemon stops after the file was written to the work area and before the rename
- **THEN** the ingest folder holds nothing of it, and the next run of the import finishes the hand-over or removes the work file

#### Scenario: The volume's top
- **WHEN** an administrator sets the hand-over of a Books folder that is the top of its volume
- **THEN** it is refused, saying that the ingest folder must be a folder inside the disk

### Requirement: A hand-over is watched until it is taken
After a hand-over, Axis SHALL look at the ingest folder for the file it wrote, by its name, size and inode, at most once a minute for an hour and hourly after that. A file no longer there SHALL make the hand-over taken and the book Handed over. A file still there after `books.handover_wait` (one hour) SHALL be a notice that names the book and links to its page, which offers to take the file back into the recycle folder. A file at that name that is not the one Axis wrote SHALL NOT be touched.

#### Scenario: Taken
- **WHEN** Calibre-Web-Automated takes the file within ten minutes
- **THEN** the book is Handed over, and its history says when

#### Scenario: Not taken
- **WHEN** the file is still in the ingest folder after an hour
- **THEN** "Needs attention" has a notice that names the book and links to its page, where "Take it back" is offered

### Requirement: Books already on disk are known
Identification SHALL read each book file in a Books folder that Axis keeps as the import reads it, and SHALL match it to a work by its ISBN first, then by its title and authors, then by its folder's names. A match by an ISBN of an edition of the work, or by title and authors that only one work fits, SHALL be sure and linked; any other SHALL wait for a person with what the file says. A managed book with a linked file SHALL be In library and SHALL NOT be searched for. Identification SHALL change nothing on disk.

#### Scenario: Linked by ISBN
- **WHEN** a Books folder holds an EPUB whose package document gives the ISBN of an edition of "The Saltmere Ledger"
- **THEN** the file is linked to that work as sure, with the ISBN as the evidence

#### Scenario: Two works fit
- **WHEN** a file says only "The Lanternwright" by Ann Example, and the author has two works of that title
- **THEN** the file waits on the Identify page with both works and what tells them apart

### Requirement: What the library application holds is read and never written
When an administrator connects a Books ingest folder to the library application's catalogue, Axis SHALL read the catalogue, at most once a day and when a person asks, with an account that the person made for it, and SHALL match each of its books to a work as identification matches a file. A managed book found there SHALL be In library with the evidence and SHALL NOT be searched for or handed over, and a hand-over taken for it SHALL be shown as imported. Axis SHALL write nothing to the library application, its library or its database. The account's password SHALL be a secret setting, sent only to the application's own address.

#### Scenario: Already in the library
- **WHEN** the library application's catalogue holds "The Saltmere Ledger" by Ann Example and a person adds that book
- **THEN** the book is In library with the catalogue as the evidence, and nothing is searched or handed over

#### Scenario: A hand-over confirmed
- **WHEN** a hand-over of a book was taken, and the next read of the catalogue finds the book
- **THEN** the book's page says that the library application imported it

### Requirement: A followed series adds its books, now and later
A person SHALL be able to follow a series with a format profile and a library folder. Following SHALL add each main book of the series (a whole-number position, not a compilation) that is not managed, and a refresh of followed series (`books.refresh_follows`, daily) SHALL add a main book that the provider lists later. With "Only main books" switched off, every member SHALL be added. A book that the provider no longer lists in the series SHALL stay managed, and its page SHALL say so. Removing a follow SHALL remove no book unless the person ticks "Also remove the books it added that have no file".

#### Scenario: A series of four
- **WHEN** a person follows the series "Saltmere Cycle" whose members are at positions 1, 2, 2.5 and 3
- **THEN** the books at 1, 2 and 3 are added, and the novella at 2.5 is listed on the series' page as not taken, with the reason

#### Scenario: A book published later
- **WHEN** the provider lists a fourth book of a followed series
- **THEN** the next refresh adds it, as Not out yet when its date is in the future, and its history says that the series' follow added it

### Requirement: A followed author adds all books after a review, or only new ones
A person SHALL be able to follow an author with "only new books" or "all books". "Only new books" SHALL add nothing at once and SHALL add each work of the author first published after the follow's date, in a language of the profile, as the refresh finds it. "All books" SHALL first list the author's works with the ones Axis would leave out unticked and the reason beside each (a compilation, a language the profile does not take, already managed, already in the library, a summary or a guide), and SHALL add what the person leaves ticked; after that it SHALL behave as "only new books".

#### Scenario: Only new books
- **WHEN** a person follows Ann Example with "only new books" and the provider later lists a new work of hers
- **THEN** nothing is added at once, and the refresh after the listing adds the new work

#### Scenario: All books, reviewed
- **WHEN** a person follows Ann Example with "all books"
- **THEN** a list of her works is shown first, with a German translation and a box set unticked and each reason shown, and nothing is added until the person confirms

### Requirement: A direct source is off until an administrator switches it on
A direct source SHALL be a definition that Axis reads as data: its name, its kind, the address of its terms, whether its terms permit automated clients, its hosts, its limits, whether it takes a key, how it is searched and how a file is fetched. Every installed direct source SHALL be off until an administrator switches it on from a page that shows its terms and says that the terms and the law are theirs to answer for, and Axis SHALL record who switched it on and when. While a source is off, it SHALL NOT be asked or fetched from. A definition whose terms say that automated clients are not permitted SHALL be shown as such, and SHALL be switched on only after a second confirmation that names it.

#### Scenario: Installed and off
- **WHEN** an administrator installs the definition of a made-up source "Public Shelf"
- **THEN** it is listed on Book sources as off, with its terms and limits, and no search asks it

#### Scenario: Switched on
- **WHEN** an administrator switches "Public Shelf" on
- **THEN** Book sources shows who switched it on and when, and the next book search asks it

### Requirement: A direct source is asked and fetched only within its definition
Axis SHALL ask a direct source and fetch from it only over HTTPS, only at the hosts its definition lists, refusing a private or reserved address at connect time and any redirect to another host, and only within its limits (searches and fetches per minute and per day, counted from rows for the day). A fetched file SHALL be larger than 10 KiB and no larger than the profile's limit, of a content type and a first bytes that a book format has, and of the checksum that the source stated when it stated one; any other SHALL be discarded and the release put on the blocklist. An answer that is a browser challenge SHALL stop the source's use for an hour and be a notice; Axis SHALL NOT solve a challenge or a captcha.

#### Scenario: Another host
- **WHEN** a source's fetch step leads to a host its definition does not list
- **THEN** nothing is fetched from that host, and the release is refused with the host named

#### Scenario: The daily limit
- **WHEN** a source's fetches for the day reached its limit
- **THEN** its releases are listed as waiting for the next day, and nothing is fetched from it until then

#### Scenario: A challenge
- **WHEN** a source answers a search with a browser challenge
- **THEN** it is not asked for an hour, and "Needs attention" has a notice that names it and links to its row on Book sources

### Requirement: Book notices name one thing and link to it
Each notice of the Books module SHALL name its one book, folder or source and link to the page where it is acted on: a book that needs attention to the book's page, a hand-over not taken to the book's page, a direct source that refuses to its row on Book sources, and a followed series or author whose refresh failed three times in a row to its page. A book added by a follow SHALL NOT be a notice.

#### Scenario: A blocked import
- **WHEN** a book's import is blocked
- **THEN** "Needs attention" has a notice that names the book and links to the book's page, not to the Books list

### Requirement: Acting on books is for administrators
Any logged-in user SHALL be able to see the managed books and their states. Adding, following, searching, grabbing, removing and switching a source SHALL be for administrators, and each SHALL be recorded in the book's history or the source's record.

#### Scenario: Viewer
- **WHEN** a user who is not an administrator opens the Books list and posts an add
- **THEN** the books are shown, no action is offered, and the post is refused
