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

### Requirement: Axis converts no book
Axis SHALL NOT convert a book from one format to another. A book SHALL be filed in the format in which it came, and the built-in format profiles SHALL put EPUB first. A book whose only file is a MOBI or an AZW3 SHALL be filed as it is, its page SHALL say that it cannot be sent to a Kindle by e-mail as it is, and it SHALL NOT be offered for Send to Kindle.

#### Scenario: A MOBI only
- **WHEN** the only file of "Copper Lanterns" by Bo Sample is a MOBI, filed in a folder that Axis keeps
- **THEN** its page offers Download, offers no Send to Kindle, and says that the book cannot be sent to a Kindle by e-mail as it is

### Requirement: A copy of a book is repaired before it is mailed to a Kindle
Before Axis mails an EPUB to a person's device address, it SHALL copy the file into the work area of its volume and repair on the copy the faults for which Amazon is known to refuse an EPUB: a document without its UTF-8 declaration, a link of the contents that points at a body element by its id, a missing or malformed language tag in the package document, and an image element without a source. The repair SHALL be Axis's own code, bounded in size, depth and time as the EPUB reader is, and SHALL have a fuzz target. The filed book SHALL NOT change. A copy that cannot be repaired within the bounds, or a document that is not valid UTF-8, SHALL NOT be sent, and the page SHALL say why. The copy SHALL be removed after the send, whatever its result.

#### Scenario: A repaired copy
- **WHEN** a person sends "The Saltmere Ledger" to their device "Kitchen tablet", and its EPUB's package document has no language tag and one chapter has an image element without a source
- **THEN** the mail carries a copy whose package document has the book's language and whose chapter has no such image element, and the filed file's SHA-256 is what it was before the send

#### Scenario: A copy that cannot be repaired
- **WHEN** a chapter of the EPUB would inflate past the bound
- **THEN** nothing is sent, the page says that Axis could not prepare the book for a Kindle and why, and the work area holds nothing of it

### Requirement: A book can be sent to a person's device when it arrives
A person SHALL be able to ask, on a book's page or on a followed series or author, that a book be sent to one of their own device addresses when it arrives. The choice SHALL be off by default and SHALL be each person's own: it SHALL send to that person's device only. When the book is filed in a folder that Axis keeps, Axis SHALL send it once, for that person, with the same repair, checks, limits and record as a send by hand. A book handed over to a library application, or one that cannot be sent as it is, SHALL NOT be sent, and the book's history SHALL say why.

#### Scenario: Sent when it arrives
- **WHEN** a person chose "Send to Kitchen tablet when it arrives" on the page of "The Saltmere Ledger", and the book is filed
- **THEN** one send of it to "Kitchen tablet" is recorded in the book's history, for that person, as sent because it arrived

#### Scenario: Off by default
- **WHEN** a book is filed and nobody chose to have it sent
- **THEN** nothing is sent

#### Scenario: From a followed series
- **WHEN** a person chose "Send to Kitchen tablet when it arrives" on the followed series "Saltmere Cycle", and the series' fourth book is filed
- **THEN** the fourth book is sent once to "Kitchen tablet", and the books filed before the choice are not sent

### Requirement: Books already on disk are known
Identification SHALL read each book file in a Books folder that Axis keeps as the import reads it, filed as `Author/Title` or loose (at the folder's top, or in a folder of any other name), and SHALL match it to a work by its ISBN first, then by its title and authors, then, for a filed file, by its folder's names. A match by an ISBN of an edition of the work, or by title and authors that only one work fits, SHALL be sure and linked; any other SHALL wait for a person with what the file says. A managed book with a linked file SHALL be In library and SHALL NOT be searched for. Identification SHALL change nothing on disk, and SHALL NOT move a loose file.

#### Scenario: Linked by ISBN
- **WHEN** a Books folder holds an EPUB whose package document gives the ISBN of an edition of "The Saltmere Ledger"
- **THEN** the file is linked to that work as sure, with the ISBN as the evidence

#### Scenario: Two works fit
- **WHEN** a file says only "The Lanternwright" by Ann Example, and the author has two works of that title
- **THEN** the file waits on the Identify page with both works and what tells them apart

#### Scenario: A loose file
- **WHEN** a Books folder holds `download-0042.epub` at its top, whose package document says "The Saltmere Ledger" by Ann Example with the ISBN of one of its editions
- **THEN** the file is linked to that work as sure, with the ISBN as the evidence, and it stays where it is under its name

### Requirement: A Calibre library is read from its folders and never written
An administrator SHALL be able to add a Books library folder of the kind "A Calibre library that Axis only reads", on a disk that may be read-only, and to name it as the library that an ingest folder's application fills. Axis SHALL read it at most once a day and when a person asks, within bounds of depth, number of folders and size, book folder by book folder (`Author/Title (id)/`, with the book's files, `cover.jpg` and `metadata.opf`). For each book it SHALL read the identifiers, the title and the authors of its `metadata.opf`, or of its book file when there is none, and SHALL match it to a work by an ISBN of an edition first, then by the other identifiers, then by title and authors, as identification matches a file. Axis SHALL NOT open Calibre's database, `metadata.db`, and SHALL NOT write, move, rename or delete anything in the folder. A managed book found there SHALL be In library with the evidence and SHALL NOT be searched for or handed over, and a hand-over taken for it SHALL be shown as imported.

#### Scenario: Already in the library
- **WHEN** a Calibre library holds `Ann Example/The Saltmere Ledger (12)/` whose `metadata.opf` gives the ISBN of an edition of "The Saltmere Ledger", and a person adds that book
- **THEN** the book is In library with "in the Calibre library, by ISBN" as the evidence, and nothing is searched or handed over

#### Scenario: A hand-over confirmed
- **WHEN** a hand-over of a book to an ingest folder was taken, and the next read of the Calibre library that the folder names finds the book
- **THEN** the book's page says that the library application imported it

#### Scenario: Its database is never opened
- **WHEN** Axis reads a Calibre library that holds `metadata.db` beside its book folders
- **THEN** no file named `metadata.db` is opened, and no file or folder in the library is changed, added or removed

### Requirement: Two files of one work are listed on Duplicates
Files of books SHALL be listed on the Duplicates page. Two files SHALL be listed as one work's when each gives an ISBN of an edition of the same work, or, when either gives none, when their titles, folded as the title key is folded and without a subtitle, and their first authors are the same. Each file SHALL be listed with its format, size, folder and what it says of itself, without a probe. Nothing SHALL be removed, moved or replaced without a person's word on that page, and a file in a Calibre library SHALL NOT be offered for removal.

#### Scenario: By ISBN
- **WHEN** a Books folder that Axis keeps holds an EPUB of "The Saltmere Ledger" and a Calibre library holds an AZW3 that gives the ISBN of another edition of the same work
- **THEN** Duplicates lists both as files of "The Saltmere Ledger", the EPUB with a choice to remove it and the AZW3 without one, and nothing is removed

#### Scenario: By title and first author
- **WHEN** two files give no ISBN, one says "The Saltmere Ledger" by Ann Example and the other "the saltmere ledger: a novel" by Ann Example and Bo Sample
- **THEN** Duplicates lists them as files of one work, and nothing is removed until a person chooses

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
A direct source SHALL be a definition that Axis reads as data, or the IRC source, which is built into Axis. A definition SHALL say its name, its kind, the address of its terms, whether its terms permit automated clients, its hosts or that its host is a setting, its limits, whether it takes a key, how it is searched, how a file is fetched and what its answers mean. Every direct source, those that the project ships included, SHALL be off until an administrator switches it on from a page that shows its terms and says that the terms and the law are theirs to answer for, and Axis SHALL record who switched it on and when. While a source is off, it SHALL NOT be asked or fetched from, and the IRC source SHALL hold no connection. A definition whose terms say that automated clients are not permitted SHALL be shown as such, and SHALL be switched on only after a second confirmation that names it.

#### Scenario: Installed and off
- **WHEN** an administrator installs the definition of a made-up source "Public Shelf"
- **THEN** it is listed on Book sources as off, with its terms and limits, and no search asks it

#### Scenario: Switched on
- **WHEN** an administrator switches "Public Shelf" on
- **THEN** Book sources shows who switched it on and when, and the next book search asks it

### Requirement: A direct source is asked and fetched only within its definition
Axis SHALL ask a direct source and fetch from it only over HTTPS, only at the hosts its definition lists, refusing a private or reserved address at connect time and any redirect to another host, and only within its limits (searches and fetches per minute and per day, counted from rows for the day). A fetched file SHALL be larger than 10 KiB and no larger than the profile's limit, of a content type and a first bytes that a book format has, and of the checksum that the source stated when it stated one; any other SHALL be discarded and the release put on the blocklist. An answer that is a browser challenge SHALL stop the source's use for an hour and be a notice. Axis SHALL NOT solve a challenge or a captcha, SHALL NOT automate, run or imitate a browser to pass one, SHALL bundle no browser, and SHALL call no challenge solver.

#### Scenario: Another host
- **WHEN** a source's fetch step leads to a host its definition does not list
- **THEN** nothing is fetched from that host, and the release is refused with the host named

#### Scenario: The daily limit
- **WHEN** a source's fetches for the day reached its limit
- **THEN** its releases are listed as waiting for the next day, and nothing is fetched from it until then

#### Scenario: A challenge
- **WHEN** a source answers a search with a browser challenge
- **THEN** it is not asked for an hour, no browser or solver is started, and "Needs attention" has a notice that names it and links to its row on Book sources

### Requirement: A source whose host moves takes it from a setting
The host of a source whose domains move SHALL be a setting with no default: the definitions of Library Genesis and of Anna's Archive's download for members leave their hosts so, and the project names no address of theirs. While that setting is empty, the source SHALL NOT be switched on, and its row on Book sources SHALL say to set the host. An answer that is not of the shape that the source's definition reads SHALL NOT be taken for "nothing found": the source SHALL rest for an hour, its row SHALL say that the host it names does not answer as the source does and may be parked or seized, and a notice SHALL link to the row. Axis SHALL NOT look for another host by itself.

#### Scenario: No host
- **WHEN** an administrator switches on Library Genesis while its host is not set
- **THEN** it stays off, and its row says to set its host first

#### Scenario: A parked host
- **WHEN** the host set for Library Genesis, `books-mirror.example`, answers a search with a page that has none of the parts that its definition reads
- **THEN** the search is not recorded as "nothing found", the source is not asked for an hour, and its row says that `books-mirror.example` does not answer as Library Genesis does and may be parked or seized

### Requirement: Library Genesis is searched by plain requests and lists each file's MD5
The definition of Library Genesis SHALL search it by plain HTTPS requests by title, author and ISBN, and SHALL read from each result the file's MD5, format, size, language, title and authors, and its ISBN where the result gives one. A result SHALL be a release of the book, judged by its profile as any release. When the definition of Anna's Archive's download for members is on and its quota has downloads left, the release SHALL be fetched through it by the MD5; otherwise from Library Genesis's own download pages. Either way the fetched file SHALL be checked against the MD5 that Library Genesis listed.

#### Scenario: Through the download for members
- **WHEN** Library Genesis lists an EPUB of "The Saltmere Ledger" by Ann Example with its MD5, and the download for members is on with downloads left
- **THEN** the release is fetched through the download for members by that MD5, and the file is kept only when its MD5 is the one listed

#### Scenario: From Library Genesis
- **WHEN** the same release is grabbed while the download for members is off
- **THEN** the file is fetched from Library Genesis's download pages, and checked against the listed MD5

### Requirement: Anna's Archive's download for members keeps to the member's quota
The definition of Anna's Archive's download for members SHALL ask its interface for members for a file by the file's MD5 and the member's key, and SHALL NOT search Anna's Archive. The key SHALL be a secret setting, sent only to the host set for the source, and SHALL NOT appear in a page, a log line, a job's payload or an error message. Axis SHALL read the quota from each answer (the downloads left, and a day) and show it on the source's row with when it was read. When none is left, Axis SHALL ask no more until the quota renews, and the source's releases SHALL wait. An answer that the key is not a member's SHALL stop the source. An answer that the file is unknown SHALL refuse that release only. The address that an answer gives SHALL be fetched over HTTPS only, at a public address, without a redirect, and with no key, cookie or header of Axis's but the User-Agent.

#### Scenario: The quota is shown
- **WHEN** a fetch through the download for members succeeds, and the answer says 23 downloads left of 25 a day
- **THEN** the source's row says 23 of 25 left today and when that was read, and no page, log line, job or error message holds the key

#### Scenario: None left
- **WHEN** the interface answers that no downloads are left
- **THEN** no more requests are sent to it until the quota renews, its releases are listed as waiting for the member's quota, and "Needs attention" has one notice that links to its row on Book sources

#### Scenario: Not a member
- **WHEN** the interface answers that the key is not a member's
- **THEN** the source stops, and "Needs attention" says that the key is not a member's key, linking to the source's row, which says that a paid membership is needed and links to the account page that shows the key

### Requirement: IRC is a source with one standing connection
While the IRC source is on, Axis SHALL keep one connection to its network and join its channel: by default IRCHighway and `#ebooks`, both settings, under a nickname that is a setting whose default is made up and names no person and no installation. The connection SHALL use TLS where the network offers it, with its certificate checked, and the source's row SHALL say when it does not. A lost connection SHALL be made again by itself after a pause that grows with each failure, and the source's row SHALL show the connection's state and since when. Only a connection that stays down for an hour SHALL be a notice. The source SHALL listen on no port.

#### Scenario: Connected with its defaults
- **WHEN** an administrator switches the IRC source on with its defaults
- **THEN** Axis holds one TLS connection to IRCHighway, joined to `#ebooks` under a made-up nickname, and the source's row says that it is connected and since when

#### Scenario: The connection drops
- **WHEN** the network closes the connection
- **THEN** Axis connects again by itself after a pause that grows with each failure, and no notice is made

#### Scenario: It stays down
- **WHEN** Axis cannot connect to the network for an hour
- **THEN** "Needs attention" has a notice that names the IRC source and links to its row on Book sources

### Requirement: IRC searches are queued and answered in the background
A search of the IRC source SHALL be queued, and no page SHALL wait for it. Searches SHALL be sent one at a time, spaced as the source's settings say, within the channel's rules. The search bot's list SHALL be received, unpacked and read within bounds in the background, each file's name read by the book name reader and matched to the wanted book by the rule for a book's release, and each match judged by the book's profile. The bot that holds a chosen file SHALL be asked for it once. The manual search on a book's page SHALL show the releases of the other sources at once, and IRC's beside them as they arrive, each with its verdict, without a script of the page's own.

#### Scenario: Spaced
- **WHEN** thirty books are queued for a search of the IRC source
- **THEN** their searches are sent one at a time, no two closer together than the setting says, and no page waits for them

#### Scenario: Results as they arrive
- **WHEN** an administrator searches by hand on the page of "The Saltmere Ledger"
- **THEN** the releases of the indexers and the HTTPS sources are shown at once, and IRC's releases join them on the same page when the search bot's list arrives, each with its verdict

### Requirement: A file is taken over DCC only as Axis asked for it
Axis SHALL take a DCC offer only for a file that it asked for: from the nickname it asked, of the name it asked for, of about the size expected and within the profile's largest size, and within a set time after the request. Any other offer SHALL be ignored: no answer, no connection, nothing written. Axis SHALL only connect outward to take a file: an offer that needs Axis to listen (passive DCC) SHALL be refused, and so SHALL an offer whose address is not public or whose port is below 1024. A transfer SHALL be ended when it goes beyond the offer's size or stalls, and the partial file removed. A transfer that breaks SHALL be tried again a bounded number of times, each by one new request, resumed from the bytes received when the bot offers the same file again, and the bot SHALL NOT be asked twice while it holds a request. The received file SHALL go through the checks of any direct download and the import's check from inside. A ZIP SHALL be unpacked within the bounds of the EPUB reader, and another kind of archive SHALL NOT be unpacked.

#### Scenario: An offer not asked for
- **WHEN** a nickname that Axis did not ask offers it a file, or the bot it asked offers a file of another name
- **THEN** Axis does not answer or connect, and nothing is written

#### Scenario: A passive offer
- **WHEN** the bot asked offers the file with passive DCC
- **THEN** Axis refuses it and listens on no port, and the source's row says that the bot offered passive DCC only

#### Scenario: An address that is not public
- **WHEN** an offer names a private or loopback address, or a port below 1024
- **THEN** Axis does not connect, and the release is refused with the reason

#### Scenario: Larger than it said
- **WHEN** a transfer goes on past the size that its offer stated
- **THEN** the transfer is ended, the partial file is removed, and the release is put on the blocklist

#### Scenario: A transfer that breaks
- **WHEN** a transfer stops halfway, and the bot offers the same file again after Axis asks once more
- **THEN** Axis resumes from the bytes it has when the bot accepts, starts over when it does not, and at no time holds two requests for the file at the bot

#### Scenario: An archive
- **WHEN** the file received is a ZIP that holds one EPUB, or a RAR
- **THEN** the EPUB is taken out within bounds and checked as any book, and the RAR is refused as an archive that Axis does not open

### Requirement: Book notices name one thing and link to it
Each notice of the Books module SHALL name its one book, folder or source and link to the page where it is acted on: a book that needs attention to the book's page, a hand-over not taken to the book's page, a direct source that refuses, whose key is refused, whose quota or daily limit is spent or whose host does not answer as the source does to its row on Book sources, the IRC source down for an hour to its row on Book sources, and a followed series or author whose refresh failed three times in a row to its page. A book added by a follow SHALL NOT be a notice.

#### Scenario: A blocked import
- **WHEN** a book's import is blocked
- **THEN** "Needs attention" has a notice that names the book and links to the book's page, not to the Books list

### Requirement: Acting on books is for administrators
Any logged-in user SHALL be able to see the managed books and their states. Adding, following, searching, grabbing, removing and switching a source SHALL be for administrators, and each SHALL be recorded in the book's history or the source's record.

#### Scenario: Viewer
- **WHEN** a user who is not an administrator opens the Books list and posts an add
- **THEN** the books are shown, no action is offered, and the post is refused
