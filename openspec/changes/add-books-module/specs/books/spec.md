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

#### Scenario: The article written after the title
- **WHEN** a search for "The Saltmere Ledger" by Ann Example finds `Saltmere Ledger, The - Ann Example (2021) (epub)`, from any source
- **THEN** the release's title is the book's, and it is taken as any match is

#### Scenario: Two works of one title and author
- **WHEN** the provider lists another work "The Lanternwright" by Ann Example beside the book "The Lanternwright", and a search finds `Ann Example - The Lanternwright (2018) (epub)`
- **THEN** no search takes the release by itself, a manual search lists it with Grab this one and the reason that names the other work, and the confirmation of Grab this one says that Axis cannot tell which of the two works it is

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

### Requirement: The check of an EPUB takes two forms that real collections use
The check of an EPUB SHALL take its `mimetype` entry at any place in the ZIP's directory, stored or deflated, when it is the only entry of that name and its content, at most 64 bytes inflated, is exactly `application/epub+zip` once the white space at its end is taken off; a ZIP with no such entry SHALL NOT be an EPUB. The archive SHALL begin with a local file header at byte 0, and its directory SHALL name an entry that begins there. Its `META-INF/container.xml` and its package document SHALL be read as UTF-8, or, when either declares ISO-8859-1 or windows-1252, decoded into UTF-8 by a fixed table before the XML reader reads it, its bound applied before it is decoded; a byte that windows-1252 does not define, a UTF-8 byte order mark with such a declaration, and any other declared encoding, SHALL make the file one that Axis cannot read. Every other bound and refusal of the check SHALL stay: the directory's and the entries' bounds, no ZIP64, no encrypted entry, no name with `..` or a leading `/`, the marks of DRM, no document type declaration and no entity, and chapters in UTF-8 only. Every EPUB that Axis writes SHALL have `mimetype` first and stored.

#### Scenario: `mimetype` not first
- **WHEN** a downloaded EPUB of "The Saltmere Ledger" has its `mimetype` entry third, deflated, with the content `application/epub+zip`
- **THEN** the check reads its package document and passes

#### Scenario: A package document in ISO-8859-1
- **WHEN** the package document of an EPUB declares `encoding="iso-8859-1"` and holds the byte 0xE9 in its title
- **THEN** the check reads the title with that letter in UTF-8, and the file is not refused for its encoding

#### Scenario: Still refused
- **WHEN** an EPUB has two `mimetype` entries, or a `mimetype` of `application/zip`, or other bytes before its first entry, or a package document declared Shift_JIS, or a package document declared windows-1252 that holds the byte 0x81
- **THEN** the import is blocked as a file Axis cannot read, with the reason

### Requirement: A book kept by Axis is filed as Author/Title
In a Books folder whose hand-over is "Keep the book here", a book's file SHALL be placed through the volume write layer at `<Author>/<Title>/<Title> - <Author>.<ext>`: the first author's name, the title with its subtitle, each made safe for a file name. A subtitle that is only a publisher's label, such as "A Novel", SHALL be left out. Two managed works of one author whose titles make the same name SHALL each have their first year after the title. A file SHALL never be placed over another file.

#### Scenario: Filed
- **WHEN** the EPUB of "The Saltmere Ledger: A Novel" by Ann Example is imported into the folder `/books`
- **THEN** it is at `/books/Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub`, and the book is In library

#### Scenario: Two books of one title with two subtitles
- **WHEN** "Saltmere: Ashes" and "Saltmere: Embers" by Ann Example, both of 2021, are imported into the folder `/books`
- **THEN** their folders are `/books/Ann Example/Saltmere - Ashes` and `/books/Ann Example/Saltmere - Embers`, with no year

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

### Requirement: Axis converts only the MOBI family, and only to an EPUB copy
Axis SHALL convert a book's file only when it is of the MOBI family (Mobipocket, AZW, and AZW3 or KF8), only to EPUB, and only into a derived copy in Axis's own folder `.axis-converted` on the book's volume; the conversion SHALL NOT change the book's own file. A file named `.prc` SHALL NOT be taken as a book's file, and SHALL NOT be converted. Axis SHALL NOT convert a PDF, SHALL NOT convert an EPUB, a KEPUB or a PDF into another format, SHALL NOT convert anything into MOBI, AZW3 or KFX, and SHALL NOT remove DRM in any way: a file locked by DRM SHALL be blocked at import as before and SHALL NOT be converted; the import and the converter SHALL read the encryption field of every record 0 that they find (the first, and a hybrid file's KF8 part's), and a file with any value there but 0 SHALL be refused at import and SHALL NOT be converted; and libmobi SHALL be compiled without its sources for DRM, which the build SHALL check. A book whose file the converter finds locked after its import SHALL stay In library with its file, and its page SHALL say that the file is locked by DRM and that Axis does not convert it, and SHALL offer Download of the file and no Read or Send. A book SHALL be filed in the format in which it came, and the built-in format profiles SHALL put EPUB first. A book handed over to an ingest folder SHALL NOT be converted. A KEPUB SHALL NOT be offered for Send to Kindle, and its page SHALL say that it cannot be sent to a Kindle by e-mail as it is.

#### Scenario: A MOBI only
- **WHEN** the only file of "Copper Lanterns" by Bo Sample is a MOBI, filed in a folder that Axis keeps
- **THEN** an EPUB copy of it is made in the background, the MOBI stays as it was filed, and once the copy is ready the book's page offers Read, Send to Kindle and Download of both files

#### Scenario: Nothing else is converted
- **WHEN** the only file of a book is a PDF, an EPUB or a KEPUB
- **THEN** no conversion is made, and no "Make an EPUB copy" is offered

#### Scenario: Locked
- **WHEN** a downloaded AZW3 of "Copper Lanterns" has its encryption field set
- **THEN** the import is blocked as locked by DRM, and no conversion is made

#### Scenario: Locked, found after the import
- **WHEN** the converter finds the encryption field set in the KF8 part of a hybrid file of "Copper Lanterns", filed before the import read that part
- **THEN** no copy is made, the book stays In library, and its page says that the file is locked by DRM and that Axis does not convert it, and offers Download of the file and no Read or Send

#### Scenario: A PRC file
- **WHEN** a download of "Copper Lanterns" holds only a file named `copper-lanterns.prc`, which is a Mobipocket book inside
- **THEN** it is filed as a MOBI, named `.mobi`, and its EPUB copy is made

#### Scenario: A PRC file that is no Mobipocket book
- **WHEN** a download of "Copper Lanterns" holds only a file named `copper-lanterns.prc`, which does not begin as a Mobipocket book does
- **THEN** it gives no book's file, and nothing is converted

### Requirement: The converter runs only in the helpers' sandbox
A conversion SHALL be made by two helper programs of Axis's own, each started only through the helpers' sandbox under the probe profile: `axis-book-convert`, which links libmobi, and `axis-book-normalise`, which rebuilds what the first wrote and never links libmobi. Each SHALL be given its input as a descriptor opened read only and one descriptor to write, and SHALL open no file by name to write, make no socket, have the minimal environment, and have limits of wall-clock time, CPU time, memory and the size of what it writes. libmobi and the normaliser SHALL NOT be linked into `axisd` or `axis-worker`. A conversion SHALL run in the daemon, one at a time. A result SHALL be the book's only when the helper ended by its own exit with a status that it chose for the book (a file that is locked, of a kind not converted, unreadable, past a bound, or not rebuilt with its text kept), after a passing self-test of that helper of the same build of Axis as the daemon, or when the daemon's own check refuses the finished file; such a result SHALL fail the conversion with its reason, final for that file and the versions that its stage depends on. Every error of input or output, a helper's or the daemon's, on a read or a write, a full or read-only disk, a permission refused, memory refused or an error of the database, and every other fault of the install (another exit code, a helper that cannot be started or loaded, a helper of another build), SHALL make the conversion wait and be tried again later, SHALL NOT be counted against the file, and SHALL NOT make it failed. A run ended by a signal that Axis did not send, at its CPU, wall-clock, file size or output limit, or by a stop of the daemon SHALL be a strike, counted only when a self-test run after it passes; the third strike SHALL fail the conversion with the reason of the third, and the first two SHALL make it be tried again later. Every failed conversion SHALL record the stage it failed in and the versions of Axis, the converter, libmobi and the normaliser, and Axis SHALL convert the file again by itself only when the reason is one that is retried and a version that its stage depends on differs; a file found locked SHALL NOT be converted again because a version changed. The new copy SHALL be flushed before it is renamed into place and its folder after, and an entry at the copy's final name SHALL never stop a later run. After any result, nothing of the run SHALL be placed unless it is ready, its work files SHALL be removed, the book's file SHALL be unchanged, and its page SHALL say why and offer Download. A conversion that fails at its third strike SHALL make one notice for administrators that names the book and links to its page; a converter that cannot run, or that meets errors of input or output, SHALL make one notice for the converter, linking to Helper programs, and none for each book.

#### Scenario: The converter crashes
- **WHEN** the converter dies of SIGSEGV on each of three runs on "Copper Lanterns", and its self-test passes after each
- **THEN** after the first two the conversion is tried again later, and after the third it fails as crashed, nothing is placed, the MOBI's SHA-256 is unchanged, the book's page offers Download and says that the converter stopped on this file, and "Worth a look" has one notice that names the book and links to its page

#### Scenario: The converter hangs
- **WHEN** the converter spends its CPU limit on three runs on the same book, with a passing self-test after each
- **THEN** each run ends by its CPU limit's signal, and the third makes the conversion fail as too slow with the same notice

#### Scenario: Killed by the system once
- **WHEN** the system's memory limit ends the converter once while it converts "Copper Lanterns", and the next run succeeds
- **THEN** the book gets its copy, and nothing of the kill is said on its page once the copy is ready

#### Scenario: A disk error
- **WHEN** the book's volume gives an input or output error while the converter reads its input, and again while the daemon reads the finished copy
- **THEN** the conversion waits each time and is tried again later, is never failed, and "Worth a look" has one notice for the converter

#### Scenario: Locked, and a new converter
- **WHEN** a conversion of "Copper Lanterns" failed as locked, and Axis starts with a newer libmobi and a newer normaliser
- **THEN** Axis does not convert the file again

#### Scenario: The converter cannot be loaded
- **WHEN** the converter exits 127 on every book because its library cannot be loaded
- **THEN** no book is marked as one that cannot be converted, every conversion waits and is tried again later, and "Worth a look" has one notice for the converter that links to Helper programs

#### Scenario: Not a sandbox to be had
- **WHEN** the sandbox is set to enforce and a layer that the probe profile needs is missing
- **THEN** neither helper is started, the conversion waits with the sandbox's reason, and nothing of the book is read by libmobi in the daemon

### Requirement: The converted copy is rebuilt by Axis and keeps the text
The normaliser SHALL NOT use the converter's output as it is. It SHALL read it with the bounded EPUB and XML readers and write a new EPUB of its own: each part rebuilt into the allow-list of the reader (`design.md`, section 6d) and written as XHTML; images kept only when they pass the reader's checks of an image; no stylesheet, font or script; a package document, a navigation document and an NCX that Axis writes; `mimetype` first and stored; the same bytes for the same input and versions. Elements that end in the wrong order SHALL be mended only by ending, in order, the elements that are open above the element an end tag names, skipping an end tag that matches no open element, and skipping an XML declaration after the start, at most 10,000 times in a part. The converter's output SHALL be read as HTML in three ways more: the names of elements and attributes without a prefix without regard to case, a void element of HTML ended at its start tag, and a numeric reference to 128 to 159 as the character of windows-1252 at that byte. The mends and these readings SHALL NOT be available to the reader, the repair of a send or the indexers. Content in a table outside its cells SHALL stay where it stands, in a cell of its own. A book that comes as one part SHALL be split at its contents' targets, else at its page breaks, else at its headings, then by size, opening its wrappers as far down as the marks are, into at most 5,000 parts, and a block that cannot be opened SHALL never be cut. Each conversion SHALL check that the text is kept: the characters other than XML's four white-space characters of the converter's parts, read as written, outside `style` and `script` and at most 256 such characters a part of `head`, `title` and `template` that each ended by its own end tag, SHALL be, in the same order, those of the new parts, read as the reader reads them, outside what Axis writes in place of what it drops; and no numeric reference SHALL give a control character of 128 to 159. The daemon SHALL read only the finished EPUB, with the reader as it is, and SHALL accept it only when the reader shows each part whole, with its text. Past a bound, or when a check fails, the book SHALL NOT be converted, and its page SHALL say why.

#### Scenario: Tags in the wrong order
- **WHEN** the converter's output for "Copper Lanterns" holds `<font><div>The ferry left at dawn.</font></div>` in a part without a namespace
- **THEN** the copy holds the sentence in a block of Axis's allow-list, its text unchanged, and the book's page says how many tags were mended

#### Scenario: One long part
- **WHEN** the converter's output is one part, wrapped in a `div` that holds the twelve targets that the contents name
- **THEN** the copy has a part for each target's block onward, each in a copy of the wrapper, the contents lead to each, and the text of the parts joined is the text of the one part

#### Scenario: Apostrophes written as references
- **WHEN** the converter's output for "Copper Lanterns" writes its apostrophes as `&#146;`
- **THEN** the copy shows a right single quotation mark in each place

#### Scenario: Text that a mend would lose
- **WHEN** a part of the converter's output leaves its `head` open, so that a mend would put the book's text inside it
- **THEN** the conversion fails as one that cannot be made, its page says why, and nothing is placed

### Requirement: The converted copy is kept apart and is never a file of the book
The EPUB copy SHALL be kept in `.axis-converted` at the top of the volume that holds the book's file, under a name that holds the file's and the conversion's numbers, written through the volume write layer and renamed into place without replacing a name. It SHALL NOT be a file of the book: the scanner, the library, identification, Duplicates, Leftovers, the import and the import folder SHALL leave it out, and the book's state and file SHALL be what they were without it. No library folder of any kind SHALL be chosen at a path inside a folder whose name begins with `.axis-`, and no library file SHALL be given such a name. A book's file SHALL have at most one copy ready. The copy SHALL be opened only beneath its volume's `.axis-converted`, as a regular file of its recorded size, not through a link, and SHALL be used only while the book's file is present and opens, while the file's recorded SHA-256 is the one the copy was made from, and while the file's identity is the one recorded or, when it is not, its SHA-256 read again is. A change of the file's recorded SHA-256, of its book or of its format SHALL set its copy aside. A copy that is gone SHALL be made again. The copy SHALL be removed when the book's file is removed. A newer normaliser SHALL remake older copies in the background, the old copy served until the new one is ready. A conversion stopped by a restart SHALL be finished or begun again by its names and the SHA-256 recorded, never by an inode alone, and the tidy SHALL remove only names of the copy's form that no conversion names, on a volume proven online.

#### Scenario: Never a book's file
- **WHEN** "Copper Lanterns" has a MOBI and a ready EPUB copy, and the scanner, identification and Duplicates run
- **THEN** none of them lists the copy, the book has one file, and Duplicates lists nothing for it

#### Scenario: The file replaced by hand
- **WHEN** a person replaces the MOBI of "Copper Lanterns" with another file of the same name
- **THEN** the old copy is no longer read, sent or downloaded, and the book's page says that the book's file changed since Axis filed it

#### Scenario: A library folder in Axis's own folder
- **WHEN** an administrator chooses `/srv/books/.axis-converted/incoming` as an ingest folder, or as a folder Axis keeps
- **THEN** it is refused, saying that Axis keeps its own files in folders whose names begin with `.axis-`

#### Scenario: A restart while placing
- **WHEN** the daemon stops after the copy was recorded as placing and before it was renamed into place
- **THEN** at its next start, with the volume online, the copy is found by its work name and SHA-256 and placed, or made again, and one copy is ready

#### Scenario: A half-written copy at the final name
- **WHEN** a power loss leaves a file of the wrong content at the copy's final name of "Copper Lanterns" while it was placing
- **THEN** at the next start that file is removed, never taken as the copy, and the copy is placed from its work file or made again

### Requirement: A conversion never holds up an import
A conversion SHALL be a job of its own, queued in the transaction that records a file of the MOBI family in a folder that Axis keeps, without failing that record when it cannot be queued, and made later when it was not. An import SHALL NOT wait for a conversion or fail because of one. A conversion that a person or a send waits on SHALL run before those in the background, and a send when the book arrives SHALL queue its conversion. While a copy is being made, the book's page SHALL say so, offer Download, and offer no Read or Send.

#### Scenario: Imported at once
- **WHEN** a MOBI of "Copper Lanterns" is imported
- **THEN** the book is In library as soon as the file is filed, and its page says that Axis is making an EPUB copy for reading and sending

### Requirement: The converted copy serves the reader, Send to Kindle and Download
A book of the MOBI family whose copy is ready SHALL be read in the browser through the copy, SHALL be sent to a Kindle as the copy, read once and checked against the copy's SHA-256, and SHALL offer two downloads: the file as it was filed, and the EPUB that Axis made. Every address that the reader writes for a copy SHALL name that copy, and an address that names a copy that is no longer the book's ready copy SHALL NOT be answered from another copy. A file of the MOBI family SHALL NOT be sent as it is. A hand-over to an ingest folder SHALL give the file as it arrived.

#### Scenario: Sent as an EPUB
- **WHEN** a person sends "Copper Lanterns", whose only file is an AZW3 with a ready copy, to "Kitchen tablet"
- **THEN** the attachment is the copy, named `Copper Lanterns - Bo Sample.epub`, and the send records the conversion

#### Scenario: Two downloads
- **WHEN** a person who may download opens the page of "Copper Lanterns"
- **THEN** it offers "Download the file", which gives the AZW3, and "Download as EPUB (made by Axis)", which gives the copy

#### Scenario: A copy made again while a page is open
- **WHEN** a person reads a page of the copy of "Copper Lanterns", and the copy is made again before they follow Next
- **THEN** Next leads to the contents, which say that the copy was made again, and the page's images are not answered from the new copy

#### Scenario: Handed over as it arrived
- **WHEN** a MOBI of "Copper Lanterns" is imported into an ingest folder
- **THEN** the MOBI is handed over as it arrived, and no conversion is made

### Requirement: A book is read once and mailed as it is filed
Before Axis mails a book to a person's device address, it SHALL read the filed file once, whole, through the volume guard, taking its SHA-256 from the same bytes, and SHALL NOT read the filed file again for that send: the message SHALL be made from those bytes. When a SHA-256 was recorded when the file was filed, the bytes' SHA-256 and size SHALL be the recorded ones, or the book SHALL NOT be sent and the page SHALL say that the book's file changed since Axis filed it; when none was recorded, the send SHALL go on without the check, the book's page SHALL say so, and the SHA-256 taken SHALL be recorded. The book SHALL be sent as it is filed: Axis SHALL NOT repair or change it (`design.md`, section 6c, keeps the repaired copy as the plan for the day Amazon refuses such a file). The filed book SHALL NOT change.

#### Scenario: Sent as it is filed
- **WHEN** a person sends "The Saltmere Ledger", an EPUB whose package document has no language tag, to their device "Kitchen tablet"
- **THEN** the attachment is the filed file byte for byte, and the filed file's SHA-256 is what it was before the send

#### Scenario: The file changed after it was filed
- **WHEN** the file of "The Saltmere Ledger" on disk no longer has the SHA-256 recorded when it was filed
- **THEN** nothing is sent, and the page says that the book's file changed since Axis filed it

#### Scenario: No checksum recorded
- **WHEN** the file of "The Saltmere Ledger" was linked with no SHA-256 recorded, and a person sends it
- **THEN** it is sent, the book's page says that Axis had no checksum of the file to compare, and the SHA-256 that the send took is recorded

### Requirement: A device address is approved by an administrator before a book is mailed to it
A person who may read and send books SHALL keep their own device addresses on their account page, each with a name of their own, unique for that person with case ignored and without bidirectional control characters. An address SHALL pass one rule, given in `design.md` (section 6c): ASCII, at most 254 bytes, one `@`, a local part of letters, digits, `.`, `_`, `+` and `-` only, and a domain of DNS labels; it SHALL be stored in lower case, and the same rule SHALL check the address Axis sends from. An address's domain SHALL be one of `books.device_domains`, matched whole, by default only Amazon's, so that only addresses that end in `@kindle.com` are taken. The rule SHALL be checked when an address is added, when a send's job begins and before the end of the message is sent. An address that a person who is not an administrator adds SHALL wait until an administrator approves it on Sending books; an address that an administrator adds for themselves SHALL be approved by that act, and SHALL wait again if that person is made a user. An address SHALL NOT be changed once added; a person MAY rename their own device, by the rule of a name, and the names kept on past sends SHALL NOT change. Two persons MAY hold the same address, and Sending books SHALL show the administrator that they do. Axis SHALL mail a book only to an approved address of the person who sends it. Each approval, refusal and revocation SHALL be recorded with who and when. An administrator SHALL see another person's addresses on Sending books only, and SHALL NOT send to them.

#### Scenario: An address waits
- **WHEN** a user adds the device "Kitchen tablet" with an address that ends in `@kindle.com`
- **THEN** it is listed as waiting for an administrator, no Send names it, and Sending books lists it for approval

#### Scenario: Another domain
- **WHEN** a person adds a device address that ends in `@mail.example`
- **THEN** it is refused, and the page names the domains that are taken

#### Scenario: An address made to add a recipient
- **WHEN** a person types a device address that holds a second `@`, a comma, a quote, a `%`, or a line break followed by `RCPT TO:`
- **THEN** it is refused with the rule, and nothing of it is stored

#### Scenario: Another person's device
- **WHEN** a post asks to send a book to an approved device of another person, an administrator's post included
- **THEN** nothing is sent, and the post is refused

#### Scenario: A device is renamed
- **WHEN** a person renames their device "Kitchen tablet" to "Bedroom reader", and another person posts a rename of that device
- **THEN** the first keeps the address and the state and the new name, the past sends keep "Kitchen tablet", and the second post finds no device and changes nothing

#### Scenario: The address Axis sends from is left empty
- **WHEN** "Address Axis sends from" is empty and the mail user name is a mail address
- **THEN** the message's From, the envelope sender, the address shown for Amazon's approved list and Sending books all say that address, and Sending books says it is the mail user name; and when the user name is no address, saving with sending on is refused with a sentence that says to fill the field in

#### Scenario: The card names what is sent
- **WHEN** a person opens the page of a book whose file is an EPUB, a PDF, or one of the MOBI family with a ready EPUB copy
- **THEN** the Send to Kindle card says "Sends the EPUB file", "Sends the PDF file" or "Sends the EPUB copy that Axis made", with the size of what is sent

### Requirement: An administrator decides who may read and send books
Administrators SHALL be able to read books in the browser, send them to their own approved devices, and download them. A user SHALL be able to read, send and download books only while an administrator has switched on "May read and send books" for that user under Users, which SHALL be off by default and SHALL show only while the Books module is on. A requester SHALL NOT read, send or download a book.

#### Scenario: A user without the switch
- **WHEN** a user whose switch is off opens the page of "The Saltmere Ledger", which Axis keeps as an EPUB
- **THEN** the page shows the book and its state, offers no Read, Send or Download, and a GET of its read pages or its file, or a post of a send, is refused

### Requirement: Mail leaves only over TLS, through the server an administrator set
Mail SHALL be sent only to the one SMTP server set on Sending books, named by a DNS name, over implicit TLS or STARTTLS, with the server's certificate checked against that name and TLS 1.2 or later, and only while the way of sending that an administrator chose is SMTP; the way SHALL be off by default. No setting SHALL turn TLS or the check off. A STARTTLS port without STARTTLS, a certificate that does not check, a protocol below TLS 1.2, or any byte that follows the server's answer to STARTTLS SHALL end the session before a sign-in or a message is sent. Axis SHALL sign in only inside TLS, with PLAIN or LOGIN, and SHALL leave a server that offers neither while a user is set. A server's `SIZE` with no number or of 0 SHALL be taken as no limit, and `books.mail_max_bytes` SHALL apply. Each message SHALL have one recipient. The mail client SHALL run inside the daemon and SHALL start no program.

#### Scenario: No STARTTLS
- **WHEN** the SMTP server set on port 587 does not offer STARTTLS
- **THEN** Axis leaves before it signs in or sends anything, and the send fails saying that the mail server does not offer TLS

#### Scenario: A wrong certificate
- **WHEN** the server set as `mail.example.org` presents a certificate for another name
- **THEN** the session ends before anything else is sent, and the send fails with the reason

### Requirement: A message carries nothing of a book in its headers
Axis SHALL write every header of a message itself: the address set as the sender, the approved device address as the one recipient, a fixed subject, a text part of fixed words, and the book's file as the only attachment. Nothing taken from a book SHALL be in a header except the attachment's file name, written once as ASCII with every other character replaced and once as UTF-8 percent-encoded as RFC 2231 says, so that neither can hold a quote, a semicolon or a line break. A device's name SHALL NOT be in the message.

#### Scenario: A title made to add a header
- **WHEN** a book's title holds a line break followed by `Bcc: someone@mail.example`, and quotes and a semicolon
- **THEN** the message has the headers Axis writes and no other, one recipient, and the title only in the two forms of the file name

### Requirement: A send's message is ended at most once, and "sent" means that a server took it
Each send SHALL be a job whose payload is the send's id only, and sends SHALL run one at a time, in the daemon only. A send's states and each change between them SHALL be as the state table of `design.md` (section 6c, "The send") says, each change made by one of the statements that section names: the take, a change under the run's lease, the record of the end by the run that sent it, and the record of "not known" by another writer. Before the end of the message is sent, Axis SHALL record the send as `ending` in a transaction that checks again, on what the send's own row names and with the rows it checks locked until it commits, that the device, the person, the book and its file and the way of sending still pass, and SHALL send the end of the message only after that transaction committed and changed the send, and only once. Every line ending that Axis writes before the end of the message SHALL be CRLF. Once Axis has begun to send the end of the message, the send SHALL leave `ending` only as sent, on a 2xx answer; as failed, on a 4xx or a 5xx answer, with the server's code; or as not known, for anything else, a 3xx answer, an answer that cannot be read, no answer, a lost connection, a cancel, a shutdown and a lost lock included. Axis SHALL NOT send a send's message again after it began to send its end, whatever the answer. The book's page SHALL say, beside Send again after such a failed send and after a send not known, that Send again can deliver a second copy if the mail server took the first. Axis SHALL record a send as sent only when the mail server answered the end of the message with 2xx, and the book's page SHALL say that Amazon may still refuse it. A send SHALL be tried again after a failure that may pass before the end of the message was begun, a 4xx answer before it included, on the job's attempts, at most three times. An answer of the server, or a close of the connection, that comes after the message and before its end SHALL NOT be taken as the answer to the end: Axis SHALL NOT send the end then, and SHALL try the send again as after a failure that may pass. Each answer of the server SHALL have one time for the whole of it, however its bytes come, and the session up to the end of the message SHALL have one time for the whole of it, the message's writing included; Check the server SHALL end within 30 seconds, and its page SHALL say so. A cancel before the end of the message was begun SHALL end the send as failed at once. The Jobs page SHALL NOT retry a send's job, and SHALL point to Send again on the book's page. A second send of a book to the same address by the same person within 24 hours SHALL ask to confirm, and no second send of a file to an address by the same person SHALL be made while one is not ended. Each send SHALL be an event of the book whose text names neither the person nor the device nor the address; who sent it and to which named device SHALL be shown on the book's page only to that person and to administrators. No notice SHALL be made about a person's send. A mail server that refuses Axis's sign-in, its certificate or its sender, or offers no TLS, SHALL be one notice that names it and links to Sending books.

#### Scenario: Taken by the server
- **WHEN** the SMTP server answers 250 to the end of the message for "The Saltmere Ledger" sent to "Kitchen tablet"
- **THEN** the send is recorded as sent with the time, and the book's page says that the mail server took it and that Amazon may still refuse it

#### Scenario: Lost after the end of the message
- **WHEN** the connection is lost after the end of the message was sent and before the server answered
- **THEN** the send is shown as not known on the book's page, it is not tried again, and no notice is made

#### Scenario: A 4xx answer to the end of the message
- **WHEN** the SMTP server answers `451 4.3.0` to the end of the message for "The Saltmere Ledger" sent to "Kitchen tablet"
- **THEN** the send fails, it is not tried again, and the book's page says that the mail server said it did not take it, with the code, and, beside Send again, that sending again can deliver a second copy if the server took it anyway

#### Scenario: Cancelled while the end of the message is answered
- **WHEN** an administrator cancels the job of a send of "The Saltmere Ledger" after Axis sent the end of its message and before the server answered
- **THEN** Axis waits for the answer and records the send as sent on a 250, as failed on a refusal, and as not known otherwise, and never as waiting to be sent again

#### Scenario: A restart while the end is being sent
- **WHEN** the daemon stops while a send of "The Saltmere Ledger" is recorded as `ending`, and starts again
- **THEN** the send is shown as not known, and Axis sends nothing more for it

#### Scenario: A device revoked during the session
- **WHEN** an administrator revokes "Kitchen tablet" while the message for it is being written
- **THEN** the end of the message is not sent, and the send fails saying that the device was revoked

#### Scenario: An answer before the end of the message
- **WHEN** the SMTP server answers 250 after the message of "The Saltmere Ledger" and before Axis sent its end
- **THEN** Axis does not send the end, the send is tried again in a new session, and it is never recorded as sent or not known on that answer

#### Scenario: An answer a byte at a time
- **WHEN** the SMTP server writes its answer to `MAIL FROM` one byte at a time, each byte well within the time of an answer
- **THEN** the session ends when the time of the whole answer is over, as a try that may pass

#### Scenario: A sign-in refused
- **WHEN** the SMTP server answers 535 to Axis's sign-in
- **THEN** the send fails without a retry, no text of the answer is kept, and "Needs attention" has one notice that names the mail server and links to Sending books

### Requirement: The secrets of mail are never shown or passed on
The SMTP password SHALL be a secret setting. Neither it nor its base64 SHALL be in a page, a log line at any level, a job's payload, a plugin's event, a notice, the history, an error's text or a command line. The text of a server's answer to a sign-in SHALL NOT be kept, and any other answer's text SHALL be kept only cleaned, with the password and the base64 of the sign-in, whole and in each part of 8 bytes or more, and the user name blanked out of its whole text, and only then cut to 200 characters.

#### Scenario: Every path
- **WHEN** a send with the SMTP password set and the log level at debug is sent, refused at its sign-in, refused for its size and cut off at each step
- **THEN** no page, log line, job row, event, history entry, notice or error holds the password or its base64, and no program was started

#### Scenario: The password given back across the cut
- **WHEN** the SMTP server answers `MAIL FROM` with `550 5.1.0`, 193 letters, the SMTP password and " rejected"
- **THEN** the send fails, and the text kept of the answer is the letters and "***", with nothing of the password

### Requirement: A send is checked against its limits before it is made
When a send is asked for, and again when its job begins, Axis SHALL check the file's format (an EPUB, sent as it is; a file of the MOBI family, sent only as its ready EPUB copy and never as it is; or a PDF, sent as it is; a KEPUB SHALL NOT be sent), its size against the smallest limit that applies (Amazon's for an e-mail, believed to be 50 MB; and the size that the SMTP server announced in a session of the last 24 hours, or `books.mail_max_bytes` when it announced none, against the size of the encoded message), and the sends of the person and of the installation in the last 24 hours (`books.sends_per_person`, 20, and `books.sends_per_day`, 100). The sends counted SHALL be those queued, being prepared or sent, sent and not known, sends when a book arrives included, each once however often it was tried; failed and not-sent sends SHALL NOT count. The count when a send is asked for SHALL be made under a lock, so that sends asked for at once cannot pass the limit together. A send past a limit SHALL NOT be made, and the page SHALL name the limit; a send refused by the size that the server announced SHALL say that the server said so when Axis last connected, and that an administrator can use Check the server.

#### Scenario: Too large
- **WHEN** the EPUB of "Copper Lanterns" is larger than the smallest limit that applies
- **THEN** its page offers no Send and names the limit, and a posted send is refused with the same words

#### Scenario: The day's sends
- **WHEN** a person has sent 20 books in the last 24 hours and asks for another
- **THEN** it is not sent, and the page says when the person can send again

### Requirement: A person has one default device
Each person with a device SHALL have exactly one default device among their own: the one they chose, or, when they chose none, the one they added first (by the time it was added, then by its id). Your devices SHALL mark it with the word "Default", and SHALL offer the button "Make default" on each of the person's other devices and on none when the person has one device. "Make default" SHALL change nothing for a device that is not the person's, an administrator's post included, and SHALL be answered as for a device that does not exist. When the default device is removed, the default SHALL be the device added first of those that remain.

#### Scenario: Another device is made the default
- **WHEN** a person with "Kitchen tablet", added first, and "Hall reader" clicks "Make default" on "Hall reader"
- **THEN** "Hall reader" is marked "Default", and it alone is ticked on the card of a book

#### Scenario: The default device is removed
- **WHEN** a person removes their default device
- **THEN** the device added first of those that remain is the default

#### Scenario: Another person's device
- **WHEN** a post makes another person's device the default
- **THEN** it is answered as for a device that does not exist, and neither person's default changes

### Requirement: A book is sent to several of a person's devices in one press
A person with two or more approved device addresses SHALL be able to send a book to several of them with one Send: the Send to Kindle card SHALL offer a box for each approved device, labelled with its name, and one Send, the card's one filled button; a person with one approved device SHALL see the card as before, without boxes. When the card is drawn, only the box of the person's default device SHALL be ticked, or, when that device is not offered, the box of the offered device that the person added first. A Send with no box ticked SHALL send nothing and SHALL show the card again saying to tick at least one device. The form SHALL still take the one device field of a page drawn before the boxes. Each device ticked SHALL be checked as a device alone is, and SHALL count as one send of the limits of the last 24 hours. Axis SHALL make one send and its job for each device ticked in one transaction, or none: when one device cannot be sent to, when one is not the person's, when a send of the book to one of them is already on its way, or when the limits leave room for fewer sends than devices ticked, no send SHALL be made, and the page SHALL say why, naming the device, or saying how many sends were asked for and how many the limit still allows. When the person sent the book to one of the devices within 24 hours, Axis SHALL make no send until the person confirms on one page that lists each device ticked with what becomes of it. After the sends are made, the card SHALL show each send as a row of its own that names its device. A device MAY be anyone's Kindle, such as a family member's, kept under the account of the person who sends to it, and Your devices SHALL say so, with the step that its owner takes on their own Amazon account.

#### Scenario: Two devices with one Send
- **WHEN** a person ticks "Kitchen tablet" and "Hall reader" on the page of "The Saltmere Ledger" and clicks Send
- **THEN** two sends are made together, each with its job, each message goes to its own device's address alone, and the card shows a row for each

#### Scenario: The box ticked when the card is drawn
- **WHEN** a person who chose no default, with the devices "Kitchen tablet", "Hall reader" and "Den paperwhite", sends a book to the last two
- **THEN** the card of every book has only "Kitchen tablet", the device added first, ticked, before that send and after it

#### Scenario: One device
- **WHEN** a person has one approved device
- **THEN** the card offers it as before, without boxes

#### Scenario: No box ticked
- **WHEN** a person clicks Send with no box ticked
- **THEN** nothing is sent, and the card says "Tick at least one device."

#### Scenario: Room for fewer sends than devices
- **WHEN** the person's limit of the last 24 hours leaves room for one send, and the person ticks two devices
- **THEN** nothing is sent, and the page says that 2 sends were asked for and that the limit allows 1 more

#### Scenario: A device that cannot be sent to, among those ticked
- **WHEN** an administrator revoked "Hall reader", and the person ticks it and "Kitchen tablet"
- **THEN** nothing is sent, and the page names "Hall reader" and why

#### Scenario: Another person's device among those ticked
- **WHEN** a post names one of the person's devices and an approved device of another person
- **THEN** nothing is sent, and the post is refused as a post of another person's device alone is

#### Scenario: Sent again to one device, and for the first time to another
- **WHEN** "Kitchen tablet" got "The Saltmere Ledger" an hour ago, and the person ticks it and "Hall reader"
- **THEN** one page lists "Kitchen tablet: sent on" its day and time, "it is sent again", and "Hall reader: not sent yet; it is sent now.", and nothing is sent until the person clicks "Send to these 2 devices"

#### Scenario: A family member's Kindle
- **WHEN** a person opens Your devices
- **THEN** the page says that a device can be anyone's Kindle, such as a family member's, added under the person's own account with a name of their choosing, and that its owner puts the address Axis sends from on the approved list of their own Amazon account

### Requirement: A book can be sent to a person's device when it arrives
A person SHALL be able to ask, on a book's page or on a followed series or author, that a book be sent to one of their own approved device addresses when it arrives. The choice SHALL be off by default and SHALL be each person's own: it SHALL send to that person's device only. It SHALL NOT be taken while sending books is off or the mail server is not set. When an import files the book in a folder that Axis keeps, Axis SHALL make the send and its job in the transaction that records the file, and SHALL send it once, for that person, with the same checks, limits and record as a send by hand, made when its job begins. A send SHALL NOT fail an import or roll back its record of the file: an open send of that file to that address by that person SHALL give no new send, two choices of one person that name one device SHALL give one send, both without an error, and sends that cannot be made with the file's record SHALL be made later, within 2 days of it, and never for a file whose send the history's clean-up removed. A file that Axis links by identification or by hand SHALL NOT fulfil the choice. A file of the MOBI family SHALL be sent once its EPUB copy is ready: while the copy is not ready, the send's job SHALL try again on its attempts, and the book SHALL NOT be sent when the copy failed or was not ready by the last. A book handed over to a library application, one that cannot be sent as it is, or one whose send fails those checks SHALL NOT be sent, the book's page SHALL say why to that person, and no notice SHALL be made.

#### Scenario: Sent when it arrives
- **WHEN** a person chose "Send to Kitchen tablet when it arrives" on the page of "The Saltmere Ledger", and the book is filed
- **THEN** one send of it to "Kitchen tablet" is made for that person, because it arrived, and the book's page shows it to that person

#### Scenario: Off by default
- **WHEN** a book is filed and nobody chose to have it sent
- **THEN** nothing is sent

#### Scenario: From a followed series
- **WHEN** a person chose "Send to Kitchen tablet when it arrives" on the followed series "Saltmere Cycle", and the series' fourth book is filed
- **THEN** the fourth book is sent once to "Kitchen tablet", and the books filed before the choice are not sent

#### Scenario: An earlier send still open when it arrives
- **WHEN** a send of "The Saltmere Ledger" to "Kitchen tablet" waits for its next try after its file was removed, the person chose to have the book sent when it arrives, and an import files a new file of it
- **THEN** the import records the file, one send of the new file to "Kitchen tablet" is made, and the earlier send fails saying that the book's file was removed

#### Scenario: After the history's clean-up
- **WHEN** a person follows the author "Ann Example" with "Send to Kitchen tablet when it arrives", "The Gull Road" was filed and sent a year ago, and the history's clean-up removed that send
- **THEN** the hourly check sends nothing, and "The Gull Road" is not mailed again

#### Scenario: Not sent when it arrived
- **WHEN** a person chose "Send to Kitchen tablet when it arrives", the address of "Kitchen tablet" still waits for an administrator, and the book is filed
- **THEN** nothing is sent, the book's page says to that person that the address waits for approval, and no notice is made

### Requirement: A book is read in pages that Axis rebuilds from an allow-list
A person who may read SHALL be able to read a book that Axis keeps in a folder of its own as an EPUB or a KEPUB, at `/books/<id>/read`: a contents page, then one page of a chapter at a time. Axis SHALL make each page on the server from the filed file, reading the chapter through the bounded EPUB reader and the XML reader's XHTML mode, which SHALL take one document type declaration without an internal subset and the named references of XHTML 1.0 only. It SHALL rebuild the chapter into elements and attributes of Axis's own allow-list (`design.md`, section 6d): no script, style, `class`, event attribute, htmx attribute, form, frame, object, embed, sound, video, MathML or SVG of the book (except an SVG that only wraps one image of the book), and no id or address that the book wrote, SHALL reach the page; every address in the page SHALL be one that Axis made; the book's text SHALL be placed only as escaped text, never as markup; the tree SHALL keep HTML's content model, so that the browser builds the tree Axis wrote; and the content SHALL sit under `hx-disable`. A page SHALL be cut by its text and by its number of nodes. Nothing of the book SHALL be loaded from another host, written to a disk, or kept in the browser: reader pages SHALL be `no-store` and SHALL carry `hx-history="false"`. Every reader page SHALL carry the content security policy of every page, unchanged. A chapter that cannot be read within the bounds SHALL say why, and SHALL offer the book's file to a person who may download it.

#### Scenario: A chapter with script
- **WHEN** a chapter of "The Saltmere Ledger" holds a `script` element, an `onload` attribute, a link to `javascript:`, a `style` element, a `class`, and an `hx-post` attribute with `hx-trigger="load"`
- **THEN** its page shows the chapter's text with none of them, and its answer carries the same content security policy as every page

#### Scenario: Text that looks like markup
- **WHEN** a paragraph of a chapter holds `a <em>b</em> c &lt;i&gt;d&lt;/i&gt;`
- **THEN** the page shows "a", "b" emphasized and "c" in that order, followed by `<i>d</i>` as text, never as an element

#### Scenario: An image on another host
- **WHEN** a chapter holds an image whose source is an address on `pictures.example.net`
- **THEN** nothing is asked of that host, and the image's alternative text is shown in its place

#### Scenario: A document type with an internal subset
- **WHEN** a chapter begins with a document type declaration that defines an entity
- **THEN** that chapter is not shown, its page says that Axis cannot show it and why, with Previous, Contents and Next, and the other chapters are shown

#### Scenario: Leaving a chapter through the search box
- **WHEN** a person reading a chapter of "The Saltmere Ledger" searches from the header's search box
- **THEN** htmx keeps no copy of the chapter's page in the browser's storage

### Requirement: A book's images are served by Axis after a check
Axis SHALL serve an image of a book only at `/books/<id>/read/image/<file>/<item>`, where `<file>` is the book's present file, or `c<conversion id>` for a book read through its ready EPUB copy, for an item of the manifest of that file or copy, to a person who may read the book, and only when its first bytes are those of JPEG, PNG, GIF or WebP and its size, its dimensions and its frames, read from its header, are within the bounds of `design.md` (section 6d). A page's images SHALL share a budget of pixels, and SHALL be loaded lazily. The answer SHALL have the type its first bytes show, `X-Content-Type-Options: nosniff`, `Cache-Control: no-store`, and a second content security policy that sandboxes it, sent beside the policy of every page. SVG SHALL NOT be served. No image SHALL be converted, resized or written to a disk.

#### Scenario: Not an image
- **WHEN** an item of the manifest declared `image/jpeg` holds an SVG drawing, or a script
- **THEN** its address answers as an address that does not exist, and the chapter shows the image's alternative text

### Requirement: Each person's place in a book is kept
Axis SHALL keep, for each person and book, the last page that person opened, written when the page is opened by the person's own navigation and not when the page is reached from another site, and the book's page SHALL offer "Continue reading" there. No other person SHALL see it. A place in a file that is no longer the book's, or at a page that no longer exists, SHALL lead to the start, and the contents SHALL say so. A person's places SHALL be removed with the person, and a book's with the book.

#### Scenario: Continue reading
- **WHEN** a person opened the third page of the fifth chapter of "The Saltmere Ledger" and comes back to the book's page
- **THEN** "Continue reading" leads to that page, and another person's page of the book offers "Start reading"

#### Scenario: A link from another site
- **WHEN** a page of another site links to the seventh chapter of "The Saltmere Ledger", and a person who reads it follows the link
- **THEN** the chapter is shown, and the person's place stays where it was

### Requirement: A book that cannot be read in the browser offers its file
A PDF SHALL NOT be read in the browser, and a file of the MOBI family SHALL be read only through its ready EPUB copy, never as it is. A page of a book that cannot be read, a book of the MOBI family whose copy is not ready or could not be made included, SHALL say so and offer Download to a person who may download. Download SHALL send the file as an attachment, never inline, named in HTTP's form (one `filename` in ASCII and one `filename*` in UTF-8, with no continuations), with the type of its format, `nosniff` and the sandboxing policy beside the policy of every page, on whole and partial answers alike, streamed through the volume guard.

#### Scenario: A PDF
- **WHEN** the only file of "Copper Lanterns" is a PDF in a folder that Axis keeps
- **THEN** its page offers Download and no Read, and says that a PDF is read once downloaded

#### Scenario: A MOBI whose copy could not be made
- **WHEN** the only file of "Copper Lanterns" is a MOBI whose conversion failed
- **THEN** its page offers Download of the MOBI and no Read, and says why the copy could not be made

### Requirement: Books already on disk are known
Identification SHALL read each book file in a Books folder that Axis keeps as the import reads it, filed as `Author/Title` or loose (at the folder's top, or in a folder of any other name), and SHALL match it to a work by its ISBN first, then by its title and authors, then, for a file filed as `Author/Title/` at the folder's top, by its folders' names. Two titles SHALL fit when they are the same folded, or when only one of them has a subtitle; two different subtitles SHALL NOT fit; a leading article on one side, and an author written "Last, First", SHALL be no matter; nor SHALL a trailing bracket that names a series, which SHALL also be left out of what the provider is asked. A trailing bracket of the file's own title that is only a note of the edition (it holds a word such as "bonus", "edition", "unabridged", "tie-in", "illustrated", "anniversary" or "deluxe", or starts with "with", "includes", "including", "plus" or "featuring" and names what comes with the book) SHALL be left out only when no work fits the title as the file writes it; a provider's title SHALL NOT be cut. A bracket that names a sample, an excerpt, a preview, an omnibus, a box set, a volume or a number other than a year or an anniversary SHALL stay. A file whose lookup the provider does not answer, or answers in a shape Axis cannot read, or answers with books left out of which none fits, SHALL wait with its own back-off while the other files are identified, its reason saying which. A match by an ISBN of an edition of the work, or by title and authors that only one work fits, SHALL be sure and linked. Of several works that fit, the one with exactly the file's title and one of its authors SHALL be taken; of two or more of those, the one that Books manages, else the first, and only from a provider that gives the most read first. A comic, a play or a guide of a book SHALL NOT be taken for the book. Only when no work fits SHALL the title be read without the series that starts it, and then the file's title and author swapped, for exactly that title and that name. A title that is a number SHALL be the same title in digits and in words, and SHALL be asked for both ways when no one work has it as the file writes it. When nothing fits what the file says, its own name SHALL be read for a title, an author and a series, before its folders' names; the work with exactly that title and that author SHALL be taken only when the file names no other author and gives no title, or gives as its title only the series and the number that its name gives too, and in a Books folder it SHALL wait to be confirmed. A folder whose name is no person's SHALL NOT be an author. A work found by the name otherwise, a work by the same author whose title of eight letters or more differs by one or two letters and not in its numbers, and a work that names the same two books as the file's title SHALL be offered and SHALL NOT be taken. When the file's ISBN is that of a comic, a play or a guide of the book that the file says it is, the book SHALL be looked for and offered first, and neither SHALL be taken. A file that is not found SHALL cost the provider at most two lookups more than one that is. Any other file SHALL wait for a person with what it says, and a file of the import folder that waits for its book SHALL be matched once more by newer rules of matching. A managed book with a linked file SHALL be In library and SHALL NOT be searched for. Identification SHALL change nothing on disk, and SHALL NOT move a loose file.

#### Scenario: Linked by ISBN
- **WHEN** a Books folder holds an EPUB whose package document gives the ISBN of an edition of "The Saltmere Ledger"
- **THEN** the file is linked to that work as sure, with the ISBN as the evidence

#### Scenario: Two works fit
- **WHEN** a file says only "The Lanternwright" by Ann Example, and the author has two works of that title
- **THEN** the file waits on the Identify page with both works and what tells them apart

#### Scenario: A loose file
- **WHEN** a Books folder holds `download-0042.epub` at its top, whose package document says "The Saltmere Ledger" by Ann Example with the ISBN of one of its editions
- **THEN** the file is linked to that work as sure, with the ISBN as the evidence, and it stays where it is under its name

#### Scenario: A title with a note of its edition
- **WHEN** a file says "The Copperfen Gate (with bonus short story The Saltmere Ledger): A Novel" by "Example, Ann" with the ISBN of an edition of the work "The Copperfen Gate"
- **THEN** the file is matched to that work by its ISBN, the note of the edition being no part of the title

#### Scenario: A note of the edition on the file's side only
- **WHEN** the provider lists "Grey" and "Grey (Movie Tie-in Edition)" by the same author
- **THEN** a file titled "Grey" fits "Grey" only, one titled "Grey (Movie Tie-in Edition)" fits that work only, one titled "Grey (with bonus short story The Copperfen Gate)" fits "Grey", and one titled "Grey (Sample)" or "Grey (Deluxe Edition, Book Two)" fits neither

#### Scenario: A book listed twice and in volumes
- **WHEN** a provider that gives the most read first lists "Grey Harbor" twice and "Grey Harbor: Volume 1", all by Ann Example, and a file says "Grey Harbor" by Ann Example
- **THEN** the file is matched to the first "Grey Harbor"

#### Scenario: A title and an author swapped
- **WHEN** a file says "Ann Example" by "The Copperfen Gate", and the provider lists "The Copperfen Gate" by Ann Example
- **THEN** the file is matched to that work, and a file that says "Bo Example" by "The Copperfen Gate" waits for a person

#### Scenario: A file named after its book
- **WHEN** a file of the import folder named `Ann Example - [SALTMERE, THE 06] - Grey Harbor (v5.0).mobi` says it is "Saltmere VI, The" by Ann Example, and the provider lists "Grey Harbor" by Ann Example
- **THEN** the file is filed as "Grey Harbor"; one that says "Saltmere VII, The", or "Tidewater", waits for a person with "Grey Harbor" offered

#### Scenario: The ISBN of a study guide
- **WHEN** a file says "Nineteen Thirty-One" by Ann Example with the ISBN of "Made-up Notes on Nineteen Thirty-One", and the provider lists the novel as "1931"
- **THEN** the file waits for a person, with "1931" offered first and the study guide last

#### Scenario: A slip of the pen
- **WHEN** a file says "Soulf of the Tide" by Ann Example, and the provider lists "Soul of the Tide" by Ann Example
- **THEN** the file waits for a person with that work offered; for a file that says "Saltmere 3", "Saltmere 2" is not offered

#### Scenario: An answer with a book left out that no book fits
- **WHEN** the provider's answer for a file of the import folder left out a book it could not read, and none of the others fits the file
- **THEN** the file waits on its back-off with the reason "Hardcover's answer about this file left out 1 book it could not read: ...; Axis tries again later", and is identified once the book is read

### Requirement: A Calibre library is read from its folders and never written
An administrator SHALL be able to add a Books library folder of the kind "A Calibre library that Axis only reads", on a disk that may be read-only, and to name it as the library that an ingest folder's application fills. Axis SHALL read it at most once a day and when a person asks, within bounds of depth, number of folders and size, book folder by book folder (`Author/Title (id)/`, with the book's files, `cover.jpg` and `metadata.opf`). For each book it SHALL read the identifiers, the title and the authors of its `metadata.opf`, or of its book file when there is none, and SHALL match it to a work by an ISBN of an edition first, then by the other identifiers, then by title and authors, as identification matches a file. Axis SHALL NOT open Calibre's database, `metadata.db`, and SHALL NOT write, move, rename or delete anything in the folder. A managed book found there SHALL be In library with the evidence and SHALL NOT be searched for or handed over, and a hand-over taken for it SHALL be shown as imported once a book folder of the book appeared, or gained a book file, after the hand-over. A book folder SHALL be forgotten only by a read that saw the whole library: a folder that could not be read, a library that lists no book folder while Axis knew some, or a folder cut at its bound SHALL leave every book folder known, and the Calibre library page SHALL say why. A matched book folder whose files change SHALL keep its match until it is matched again; a book folder that Axis did not match SHALL be matched again when a person asks for a read and when a book of its title is added, and an administrator SHALL be able to choose its work. A Calibre library SHALL stay one, and a folder that holds `metadata.db` at its top SHALL be no other kind of library folder.

#### Scenario: Already in the library
- **WHEN** a Calibre library holds `Ann Example/The Saltmere Ledger (12)/` whose `metadata.opf` gives the ISBN of an edition of "The Saltmere Ledger", and a person adds that book
- **THEN** the book is In library with "in the Calibre library, by ISBN" as the evidence, and nothing is searched or handed over

#### Scenario: A hand-over confirmed
- **WHEN** a hand-over of a book to an ingest folder was taken, and the next read of the Calibre library that the folder names finds the book
- **THEN** the book's page says that the library application imported it

#### Scenario: Its database is never opened
- **WHEN** Axis reads a Calibre library that holds `metadata.db` beside its book folders
- **THEN** no file named `metadata.db` is opened, and no file or folder in the library is changed, added or removed

#### Scenario: A read that did not see everything
- **WHEN** an author folder of the Calibre library cannot be opened during a read
- **THEN** no book folder is forgotten, the managed books found before stay In library, and the Calibre library page says that the read did not finish and why

### Requirement: Two files of one work are listed on Duplicates
Files of books SHALL be listed on the Duplicates page. Two files SHALL be listed as one work's when each gives an ISBN of an edition of the same work, or, when either gives none, when their titles, folded as the title key is folded, and their first authors are the same, a subtitle that only one of them has being no matter and two different subtitles never being the same. Each file SHALL be listed with its format, size, folder and what it says of itself, without a probe. Nothing SHALL be removed, moved or replaced without a person's word on that page, a file in a Calibre library SHALL NOT be offered for removal, and a file in a Books folder that Axis keeps SHALL be removed only while another file of its book stays there.

#### Scenario: By ISBN
- **WHEN** a Books folder that Axis keeps holds an EPUB of "The Saltmere Ledger" and a Calibre library holds an AZW3 that gives the ISBN of another edition of the same work
- **THEN** Duplicates lists both as files of "The Saltmere Ledger", the EPUB with a choice to remove it and the AZW3 without one, and nothing is removed

#### Scenario: By title and first author
- **WHEN** two files give no ISBN, one says "The Saltmere Ledger" by Ann Example and the other "the saltmere ledger: a novel" by Ann Example and Bo Sample
- **THEN** Duplicates lists them as files of one work, and nothing is removed until a person chooses

#### Scenario: Two books of a series
- **WHEN** two files give no ISBN, one says "Ember Road: Book One" and the other "Ember Road: Book Two", both by Hal Example
- **THEN** Duplicates does not list them as one work's files

#### Scenario: The last file
- **WHEN** a person opens Delete this file for the only file of "The Saltmere Ledger" that Axis keeps
- **THEN** the page says that it is the book's last file and offers no deletion, and nothing is removed

### Requirement: An import folder files the books put into it
An administrator SHALL be able to make a Books library folder of the kind "An import folder", with a destination that is a Books folder Axis keeps itself, a format profile, and whether it adds books that Books does not have (on by default). The scanner SHALL NOT read an import folder as a library. Axis SHALL take a regular file in it, to four levels of folders below its top, only once the file has stopped changing: two looks at least `books.import_settle` (two minutes) apart that find the same device, inode, size, modification time and change time, the last at least that long after its change time; no write open on it where the kernel can say so by a read lease; a name that is not one of a file being written (a leading dot, or an ending of `~`, `.part`, `.partial`, `.crdownload`, `.download`, `.tmp` or `.temp`); and the same five values on its descriptor after it was read. Each file SHALL get the checks that a downloaded book gets. Its book SHALL be found from inside the file: an ISBN first, then its title and authors at the provider, then its folder's names, with a match only when one work fits; a work that Books does not have SHALL be added when the folder adds books. A file that is checked and matched to a book with no file SHALL be moved into the destination as `<Author>/<Title>/<Title> - <Author>.<ext>` and recorded as the book's file. Putting a file into an import folder SHALL be the person's permission to move it, and the folder's form SHALL say so.

#### Scenario: Filed from the import folder
- **WHEN** a person copies `saltmere.epub`, whose package document gives the ISBN of an edition of "The Saltmere Ledger" by Ann Example, into the import folder, and the book is not in Books
- **THEN** once the file has been unchanged for two looks two minutes apart, the book is added, the file is moved to `Ann Example/The Saltmere Ledger/The Saltmere Ledger - Ann Example.epub` under the destination, and the import folder no longer holds it

#### Scenario: Still being copied
- **WHEN** a file in the import folder grows between two looks
- **THEN** it is not read, checked or moved until two later looks find it unchanged

#### Scenario: A MOBI
- **WHEN** a MOBI of "Copper Lanterns" is filed from the import folder
- **THEN** it is filed as it is, and its EPUB copy is made afterwards without holding the move up

### Requirement: An import folder moves nothing but what it filed
Axis SHALL NOT move, rename, change or delete in an import folder a file that cannot be matched, a file of a book that already has a file, a file that its checks refuse (a file locked by DRM, broken, too large or too small, or of a format the profile does not take), a file that changed while Axis read or moved it, an archive, anything that is not a regular file, or a folder, even one that Axis emptied. A file of a book that already has a file SHALL NOT replace that file unless a person asks for it for that one file (the requirement "A second copy replaces its book's file only when a person forces it"), and SHALL be listed on Duplicates beside it. A symbolic link SHALL NOT be followed. A move SHALL first rename the file into its volume's work area under a name that holds the item and the run, compare its device, inode, size and SHA-256 with what was checked, and give it back under its first name when they differ; a move to another disk SHALL be a copy whose SHA-256 is checked before the file in the import folder is removed.

#### Scenario: A second file of a book
- **WHEN** a person puts an AZW3 of "The Saltmere Ledger" into the import folder, and the book already has an EPUB
- **THEN** the AZW3 stays where it is, the EPUB is unchanged, the Import folder page says that the book already has a file, and Duplicates lists both

#### Scenario: Locked or broken
- **WHEN** the import folder holds an EPUB with `META-INF/rights.xml`, and a ZIP named `.epub` that is cut short
- **THEN** both stay where they are, and the Import folder page lists each with its reason

#### Scenario: Folders stay
- **WHEN** Axis has moved every book out of the folder `Ann Example/` in the import folder
- **THEN** the folder `Ann Example/` is still there, with any other file it held

#### Scenario: Replaced during the move
- **WHEN** a file is replaced by another of the same name after its check and before its move
- **THEN** the replacement is not moved, and the Import folder page says that the file changed while Axis moved it

### Requirement: A second copy goes by itself only when Axis knows it is one
With "Clean up after filing" on, Axis SHALL move a second copy in an import folder to the recycle folder of its disk by itself only when a file of its book is seen on its disk at that moment, looked at under the disk's read guard without following a link, and the copy is known to be a copy of it: the same SHA-256 as that file, or a title and an author given inside the copy, an author who is one of the book's, the title that the book's file gives of itself, whole (or the book's title with the book's own subtitle while the book's file gives the title without it), a language that is not another one than the book's file gives, and a length not more than a quarter greater when both lengths are counted in the same way, as `design.md` (section 7, "Which second copy goes by itself") says. A leading article and a publisher's label, word for word, MAY differ; no bracket, number, series with a position, part, volume or subtitle that only one side has SHALL be left out to make two titles one. Any other second copy SHALL wait for a person, with the rule that did not hold and with Force import, Delete this file and Dismiss. A second copy whose book's file is not seen SHALL wait with a sentence that names that file and says to scan the library, SHALL NOT be judged again by itself before a file of its book changes in the library's index or an hour passes, and SHALL be filed as the book's file once a scan finds the book's file gone. Two or more files of one folder that give no title and no ISBN of their own and that fit one book SHALL NOT be filed by Axis, and each SHALL say why; a file that gives none and whose own name says that it is something else than the book that its folders name (a map, errata, a guide) SHALL NOT be taken for that book.

#### Scenario: A sequel is no second copy
- **WHEN** "The Saltmere Ledger" by Ann Example has a file, and an EPUB that gives "The Saltmere Ledger: Embers" by Ann Example is put into the import folder and matched to the book
- **THEN** it stays in the import folder, nothing goes to the recycle folder, and its card says that its title is not the one of the file that Axis has

#### Scenario: A copy goes
- **WHEN** "The Saltmere Ledger" by Ann Example has an EPUB, and a MOBI that gives "The Saltmere Ledger" by Ann Example is put into the import folder
- **THEN** the MOBI is moved to the recycle folder of its disk

#### Scenario: The book's file is not on its disk
- **WHEN** the book's file was deleted by hand since the last scan, and a copy of the book is put into the import folder
- **THEN** the copy stays, its card names the book's file and says to scan the library, and once a scan finds the book's file gone, the copy is filed as the book's file

#### Scenario: Two files that say nothing
- **WHEN** the folder `Ann Example/The Saltmere Ledger/` of the import folder holds `The Saltmere Ledger, part 1.pdf` and `The Saltmere Ledger, part 2.pdf`, and nothing else
- **THEN** neither is filed, and each says that Axis cannot tell which of them is the book, with the book offered

### Requirement: A second copy replaces its book's file only when a person forces it
For a file in an import folder whose book already has a file in a Books folder that Axis keeps, an administrator SHALL be able to have Axis file it in place of the book's files ("Force import"), after a page that names the file, each file of the book that it replaces (every one that Axis lists as present), where those go and for how long, and what goes with them. Axis SHALL do it only for that file and for the files as the page showed them: a file, a file of the book or a destination that is not what the page showed any more SHALL be refused with a sentence, with nothing moved, both when the person confirms and when Axis begins. The word SHALL end with a change of any of these files, a dismiss, or a failure that leaves the file waiting, which the page SHALL say. At every moment, a stop included, the book's place SHALL hold its old file or the new one, whole; the old file SHALL go to the recycle folder of its own disk only once the new one is filed and recorded, or, when both have the same name, have its name in the recycle folder before the two names are exchanged at once. The book SHALL never be without a file in the library meanwhile, so that nothing is searched for, and its history SHALL say what was replaced by what, from where and by whom. When a stop left the two files in the middle and Axis cannot tell which of them has the book's name, it SHALL forget neither: it SHALL wait, say on the file's row what it waits for and what a person can do, and go on by itself once it can. Axis SHALL NOT say that the book keeps its file when that file is not at its place. While a file is on its way to a book, or a replaced one to the recycle folder, Axis SHALL refuse to remove the book, and the Books folder, and say what to wait for. The page that asks SHALL also name each other file that waits for the book and goes to the recycle folder because of this one, and for how long it is kept there, and SHALL say of those that stay that they do. Axis SHALL NOT replace a book's file from an import folder in any other way.

#### Scenario: An EPUB in place of a MOBI
- **WHEN** "The Saltmere Ledger" has a MOBI, an EPUB of it waits in the import folder, and a person selects Force import and confirms
- **THEN** the EPUB is filed as the book's file, then the MOBI is moved to the recycle folder of its disk and deleted from there after `import.recycle_retention`, no search is queued, and the book's history names both files and the person

#### Scenario: The same name
- **WHEN** the book's file is an EPUB, and a person forces another EPUB that gets the same name
- **THEN** the two are exchanged at once, the old one is in the recycle folder of its disk, and no other name of either is left

#### Scenario: Something changed after the page was shown
- **WHEN** the book's file changes on its disk after the page showed it, and the person confirms
- **THEN** the page says that it is out of date, and neither file is moved

#### Scenario: A stop in the middle
- **WHEN** the daemon stops at any step of a forced import
- **THEN** the book has its old file or the new one at its place, whole and listed in the library, and the next run finishes the import, or undoes what was begun when the book's file changed meanwhile

#### Scenario: The book's folder is away after a stop
- **WHEN** the daemon stops while two files of one name are being exchanged, and the book's folder is renamed, or cannot be opened, before the next run
- **THEN** the file's row says that Axis waits for that folder and what to do, both files stay where they are, neither the book nor the Books folder can be removed, and the import ends within a minute of the folder being back

#### Scenario: Another file that waits for the book
- **WHEN** two EPUBs wait for "The Saltmere Ledger", which has a MOBI, "Clean up after filing" is on, and a person opens Force import for one of them
- **THEN** the page names the other one and says that it goes to the recycle folder once the new file is filed, and for how long it is kept there; with the setting off, the page says that it stays

#### Scenario: Never by itself
- **WHEN** a better format of a book that has a file waits in the import folder and no person acts
- **THEN** the book keeps its file, however long the other one waits

### Requirement: What an import folder cannot file waits for a person
The Import folder page (`/books/import-folder`, for administrators) SHALL list each file in an import folder that needs a person, so that a person who has never seen the file can tell which book it is: headed by what the file says it is, or by its name when it gives no title, with its format, its size, about how many pages its text makes when the sizes that it states can be so, its ISBN, the reason, the first entries of an EPUB's contents, and its whole path. Each book that is offered for a file SHALL be shown with why it is offered and with what Axis has stored of its year, its series and the files that Books has of it; no provider SHALL be asked to show the page. What a file says SHALL be shown as text. For a file that cannot be matched, a person SHALL be able to choose its book by search, after which it SHALL be moved as a matched file, or to dismiss it, after which Axis SHALL leave it where it is and not look at it again while it stays unchanged. Trying the import of the same file again SHALL be offered only for a reason that can end another way without a change of the file. A provider that cannot be reached SHALL make a file wait and be tried again, never matched by a guess. Each file that needs a person, except an archive, SHALL be one notice that names the file and links to its row on that page.

#### Scenario: No book found
- **WHEN** the import folder holds `notes-17.epub`, whose package document gives no ISBN and the title "Untitled"
- **THEN** the Import folder page lists it, says that Axis found no book for it, offers to choose the book, with the search for its title done, or to dismiss it, and "Waiting for you" has one notice that names `notes-17.epub` and links to its row

#### Scenario: Several novels in one file
- **WHEN** an EPUB named `Harbor One.epub` says that it is "Harbor Nights" by Ann Example, gives the ISBN of "The Saltmere Ledger", holds the text of about 1,800 pages, and lists three novels in its contents
- **THEN** its card is headed "Harbor Nights" by Ann Example, says that it has about 1,800 pages and may hold several books, lists the three novels under "What is in it", and offers "The Saltmere Ledger" with "The ISBN in the file is this book's"

#### Scenario: Sizes that cannot be so
- **WHEN** the directory of an EPUB states that an entry of 2,000 packed bytes unpacks to 40 MB
- **THEN** the card tells no length, and nothing was unpacked to find that out

#### Scenario: A download that did not finish
- **WHEN** a file that its checks refuse as broken holds only zero bytes in a tenth or more of its blocks of 4 KiB
- **THEN** its reason says that parts of the file are blank, as in a download that did not finish, and to get it again

#### Scenario: A PRC file that is no book
- **WHEN** the import folder holds a `.prc` file that does not begin as a Mobipocket book does
- **THEN** the page lists it as passed by, it makes no notice, and it stays where it is

#### Scenario: Nothing to try again
- **WHEN** a file waits because it is locked by DRM, or because its book has a file
- **THEN** its row does not offer to try the import again, and the second offers Force import

#### Scenario: Chosen by hand
- **WHEN** a person chooses "The Saltmere Ledger" for `notes-17.epub`
- **THEN** the file is moved into the destination as that book's file, and its row and notice end

### Requirement: An import folder finishes or starts again after a restart
Each file that an import folder sees SHALL have a row with its state (settling, checking, identifying, waiting, duplicate, refused, placing, done, dismissed, gone), its five values and, once read, its SHA-256. A state before placing SHALL be taken again from its start, with nothing changed on disk. A restart in placing SHALL be decided by the file's names (its first name, its work name and its name in the destination) and its SHA-256, never by an inode alone: a file at the destination with the SHA-256 recorded SHALL be recorded as the book's file, a file at the work name or the first name with the recorded values and SHA-256 SHALL be placed, and anything else SHALL be left where it is, said, and listed. A book that the import folder added SHALL NOT be added twice.

#### Scenario: A restart after the claim
- **WHEN** the daemon stops after a file was renamed into the work area and before it was placed
- **THEN** at its next start the file is found by its work name, its SHA-256 is compared with the recorded one, and it is placed and recorded once

### Requirement: A followed series adds its books, now and later
A person SHALL be able to follow a series with a format profile and a library folder. Following SHALL add each main book of the series (a whole-number position, not a compilation) that is not managed, and a refresh of followed series (`books.refresh_follows`, daily) SHALL add a main book that the provider lists later. With "Only main books" switched off, every member SHALL be added. A book that the provider no longer lists in the series SHALL stay managed, and its page SHALL say so. No follow SHALL add a work that a person removed from Books, nor a second book of one work that the provider lists under two keys. A read that fails, or that lists no book where the follow met some, SHALL change nothing that the follow recorded. Removing a follow SHALL remove no book unless the person ticks "Also remove the books it added that have no file", and then only a book that it added, that has nothing of it anywhere (no file in any state, no hand-over, no download, search or import under way) and that no other follow met.

#### Scenario: A series of four
- **WHEN** a person follows the series "Saltmere Cycle" whose members are at positions 1, 2, 2.5 and 3
- **THEN** the books at 1, 2 and 3 are added, and the novella at 2.5 is listed on the series' page as not taken, with the reason

#### Scenario: A book published later
- **WHEN** the provider lists a fourth book of a followed series
- **THEN** the next refresh adds it, as Not out yet when its date is in the future, and its history says that the series' follow added it

### Requirement: A followed author adds all books after a review, or only new ones
A person SHALL be able to follow an author with "only new books" or "all books". "Only new books" SHALL add nothing at once and SHALL add each work of the author first published on or after the follow's date, in a language of the profile, as the refresh finds it; a work whose date does not yet say SHALL wait for it. "All books" SHALL first list the author's works with the ones Axis would leave out unticked and the reason beside each (a compilation, a language the profile does not take, already managed, already in the library, a summary or a guide), and SHALL add what the person leaves ticked; after that it SHALL behave as "only new books".

#### Scenario: Only new books
- **WHEN** a person follows Ann Example with "only new books" and the provider later lists a new work of hers
- **THEN** nothing is added at once, and the refresh after the listing adds the new work

#### Scenario: All books, reviewed
- **WHEN** a person follows Ann Example with "all books"
- **THEN** a list of her works is shown first, with a German translation and a box set unticked and each reason shown, and nothing is added until the person confirms

### Requirement: A direct source is off until an administrator switches it on
A direct source SHALL be a definition that Axis reads as data, or the IRC source, which is built into Axis. A definition SHALL say its name, its kind, the address of its terms, whether its terms permit automated clients, its hosts or that its host is a setting, its limits, whether it takes a key, how it is searched, how a file is fetched and what its answers mean. Every direct source, those that the project ships included, SHALL be off until an administrator switches it on from a page that shows its terms and says that the terms and the law are theirs to answer for, and Axis SHALL record who switched it on and when. While a source is off, it SHALL NOT be asked or fetched from, and the IRC source SHALL hold no connection. A definition whose terms say that automated clients are not permitted, or do not say whether they are, SHALL be shown as such, and SHALL be switched on only after a second confirmation that names it. A definition that the project ships SHALL be listed as not installed until an administrator installs it, and installing one SHALL refuse an id that begins with `axis.`, which is kept for the sources built into Axis.

#### Scenario: Installed and off
- **WHEN** an administrator installs the definition of a made-up source "Public Shelf"
- **THEN** it is listed on Book sources as off, with its terms and limits, and no search asks it

#### Scenario: Switched on
- **WHEN** an administrator switches "Public Shelf" on
- **THEN** Book sources shows who switched it on and when, and the next book search asks it

#### Scenario: Terms that do not say
- **WHEN** an administrator switches on a source whose terms do not say whether automated clients are permitted, without the confirmation that names it
- **THEN** it stays off, and the page says that its terms do not say so and that it is confirmed by its name

### Requirement: A direct source is asked and fetched only within its definition
Axis SHALL ask a direct source and fetch from it only over HTTPS, only at the hosts its definition lists (or, for a last step that the definition marks so, at the address that the source's answer gave), refusing a private or reserved address at connect time and any redirect to another host, and only within its limits (searches and fetches per minute and per day, counted from rows for the day). A definition MAY say that the step before the last is answered with a redirect: Axis SHALL NOT follow it, SHALL take its address as the last step's under the rules of an address that an answer gave, SHALL send there no key, cookie, Referer or other header than the User-Agent, and SHALL follow no further redirect; an answer to that step that is no redirect SHALL be an answer that is not the source's. A fetched file SHALL be larger than 10 KiB and no larger than the profile's limit, of first bytes that a book format has, whatever type the source says it is, and of the checksum that the source stated when it stated one; any other SHALL be discarded and the release put on the blocklist. A page or a message that comes in place of the file (HTML, XML or JSON) SHALL be read for what the definition says of such an answer and for a browser challenge, and SHALL otherwise be an answer that is not the source's. A source that is switched off, removed, or given another host or definition SHALL be asked nothing more, by a search or a fetch in hand too, and what it found before SHALL NOT be used. A book's search SHALL NOT wait longer than 30 seconds for its turn at a source: it SHALL pass the source over with the reason and the time. An answer that is a browser challenge SHALL stop the source's use for an hour and be a notice. Axis SHALL NOT solve a challenge or a captcha, SHALL NOT automate, run or imitate a browser to pass one, SHALL bundle no browser, and SHALL call no challenge solver.

#### Scenario: Another host
- **WHEN** a source's fetch step leads to a host its definition does not list
- **THEN** nothing is fetched from that host, and the release is refused with the host named

#### Scenario: A redirect that the definition expects
- **WHEN** a definition says that its file link answers with a redirect, and the link leads to a file server that the definition does not list, over HTTPS and at a public address
- **THEN** the file is fetched from there with nothing of Axis's sent but the User-Agent, and a redirect that the file server answers in turn is refused

#### Scenario: The daily limit
- **WHEN** a source's fetches for the day reached its limit
- **THEN** its releases are listed as waiting for the next day, and nothing is fetched from it until then

#### Scenario: A challenge
- **WHEN** a source answers a search with a browser challenge
- **THEN** it is not asked for an hour, no browser or solver is started, and "Needs attention" has a notice that names it and links to its row on Book sources

#### Scenario: Switched off during a fetch
- **WHEN** an administrator switches "Public Shelf" off between two steps of a fetch
- **THEN** the next step is not asked, the fetch fails saying that the source was switched off or removed meanwhile, and the release is not on the blocklist

#### Scenario: Another host after a search
- **WHEN** a search found a release at the host set for a source, and an administrator then sets another host
- **THEN** the release cannot be grabbed any more, and the next search asks the new host

#### Scenario: A turn that comes too late
- **WHEN** a source's searches for the minute are used up for another 50 seconds, and a book is searched for
- **THEN** the source is passed over, the search says from when it is asked again, and the searches that wait behind it go on

### Requirement: A source whose host moves takes it from a setting
The host of a source whose domains move SHALL be a setting with no default: the definition of Library Genesis leaves its host so, and the project names no address of it. While that setting is empty, the source SHALL NOT be switched on, and its row on Book sources SHALL say to set the host. An answer that is not of the shape that the source's definition reads, an empty one and a 404 to a search included, SHALL NOT be taken for "nothing found": the source SHALL rest for an hour, its row SHALL say that the host it names does not answer as the source does and may be parked or seized, and a notice SHALL link to the row. Axis SHALL NOT look for another host by itself. A definition MAY name a page of somebody else that shows which of the source's hosts answer, at an HTTPS address: the row SHALL link to it beside the host, and Axis SHALL NOT ask that page anything.

#### Scenario: Which addresses answer
- **WHEN** an administrator looks at the card of Library Genesis, installed from this version of its definition or an earlier one
- **THEN** a link beside the host opens a page of somebody else that shows which addresses answer, in a new tab, and Axis has sent that page no request

#### Scenario: No host
- **WHEN** an administrator switches on Library Genesis while its host is not set
- **THEN** it stays off, and its row says to set its host first

#### Scenario: A parked host
- **WHEN** the host set for Library Genesis, `books-mirror.example`, answers a search with a page that has none of the parts that its definition reads
- **THEN** the search is not recorded as "nothing found", the source is not asked for an hour, and its row says that `books-mirror.example` does not answer as Library Genesis does and may be parked or seized

### Requirement: A direct source gets a contact address only when it asks for one
A definition MAY name those of its listed hosts that ask programs for a contact address; one that names a host outside its list, or whose host is a setting, SHALL NOT be usable with it. Such a source SHALL be asked with a User-Agent that names Axis, its version and the address in `books.contact`, and only at the hosts so named: no other host of the source, no address that an answer gave, whatever its host, and no source whose definition does not ask SHALL be sent the address. While no valid address is set, the source SHALL NOT be switched on, and one that is on SHALL be asked nothing at any of its hosts, a request about to be made included; its row on Book sources SHALL say why and link to the setting. The row SHALL say before the switch which address goes to which host, and the setting SHALL name who gets it. Axis SHALL have no address of its own to send instead.

#### Scenario: A contact address that is asked for
- **WHEN** an administrator installs Project Gutenberg while `books.contact` is not set
- **THEN** it cannot be switched on, and its row says that it asks programs for a contact address and links to the setting; once the address is set, the row says that it goes to `www.gutenberg.org` before it offers the switch

#### Scenario: The contact address is taken away
- **WHEN** Project Gutenberg is on, a release of it was grabbed, and the administrator empties `books.contact`
- **THEN** no request is made to any of its hosts, the fetch fails without blame on the release or the source, and the row says why nothing is asked

#### Scenario: Who is not told
- **WHEN** a contact address is set, and Axis asks Standard Ebooks, the mirror of Project Gutenberg, or a file server that a source's answer named
- **THEN** the User-Agent says "Axis" and no address

### Requirement: Project Gutenberg and Standard Ebooks are asked as a person would
The definition of Project Gutenberg SHALL ask its catalog feed for one page of results for each search, by the words of the first author and the title, and SHALL fetch the EPUB from a mirror. The definition of Standard Ebooks SHALL ask its public search page once for each search, by the title, and SHALL fetch the recommended EPUB. Neither SHALL ask any other address, and no link of a page SHALL be followed. Each SHALL be limited to at most 3 searches a minute and 100 a day, 1 file a minute and 20 a day, and 2 seconds between two requests, and its row SHALL say that its books may still be under copyright outside the United States. An entry of Project Gutenberg's list that is no book SHALL be left out. What a list does not state SHALL NOT be stated by Axis: a release of Project Gutenberg has no language, a profile takes it as any release that states none, and the import SHALL compare the language in the file with the profile.

#### Scenario: From Project Gutenberg
- **WHEN** its list has "The Saltmere Ledger" by Ann Example among authors, subjects and other books, and the book's profile takes English alone
- **THEN** that release alone is accepted, its EPUB is fetched from the mirror by the book's number, and the file is imported when it says that it is in English

#### Scenario: A book in another language
- **WHEN** the file that came from Project Gutenberg says that it is in French, and the book's profile takes English alone
- **THEN** its import is blocked and says so, and no file is filed

#### Scenario: From Standard Ebooks
- **WHEN** its search lists "The Saltmere Ledger" by Ann Example, and the release is grabbed
- **THEN** exactly two requests are made, the search and the EPUB, and the hidden link on its pages is not asked

#### Scenario: A file that is not there
- **WHEN** the mirror, or Standard Ebooks, answers 404 for the file of a book that the source lists
- **THEN** the release goes on the book's blocklist, and the source does not rest

### Requirement: Library Genesis is searched by plain requests and lists each file's MD5
The definition of Library Genesis SHALL search it by plain HTTPS requests by title, author and ISBN, and SHALL read from each result the file's MD5, format, size, language, title and authors, and its ISBN where the result gives one. A result SHALL be a release of the book, judged by its profile as any release. The release SHALL be fetched from Library Genesis's own download pages, and the fetched file SHALL be checked against the MD5 that Library Genesis listed.

#### Scenario: From Library Genesis
- **WHEN** Library Genesis lists an EPUB of "The Saltmere Ledger" by Ann Example with its MD5, and the release is grabbed
- **THEN** the file is fetched from Library Genesis's download pages, and kept only when its MD5 is the one listed

### Requirement: The IRC source is in its channel only while it has something to do
While the IRC source is on, Axis SHALL connect to its network and join its channel only when a search or a file waits for it, or when an administrator tries the connection, and SHALL leave when nothing has been in hand or waiting for 10 minutes. The network and the channel SHALL be settings, by default IRCHighway and `#ebooks`. The nickname SHALL be a setting without a default: the source SHALL NOT be switched on without one, and Axis SHALL keep it from one connection to the next. The connection SHALL use TLS, and Axis SHALL send nothing to a server unless its certificate verifies in the usual way or the SHA-256 of that certificate is one that an administrator has trusted. No setting SHALL turn that check off. At any other certificate Axis SHALL close the connection, and the source SHALL rest until a person acts and SHALL show the server's address and the certificate's name, end date and SHA-256, with a button that trusts it and words that say that Axis cannot tell whether it is genuine. At most 16 certificates SHALL be trusted, each shown with its address, when and by whom it was trusted, and a way to remove it; another network SHALL forget them. Axis SHALL connect to the addresses of the trusted ones first. A connection that fails or is lost SHALL be made again after a pause that grows with each failure, while something waits, no connection SHALL be made within a minute of the last one, whatever ended that one and whoever asks for it, and only when the network was not reached for an hour while something waits SHALL that be a notice. The source SHALL listen on no port, and one connection to the network SHALL be the most it has.

#### Scenario: Connected for a search
- **WHEN** the IRC source is on with a nickname, and an administrator searches by hand for a book
- **THEN** Axis makes one TLS connection to the network, joins the channel under that nickname, asks for the book, and leaves once nothing has waited for 10 minutes

#### Scenario: Without a nickname
- **WHEN** an administrator switches the IRC source on without a nickname
- **THEN** it stays off, and its row on Book sources says to choose one

#### Scenario: The connection drops
- **WHEN** the network closes the connection while a search waits
- **THEN** Axis connects again by itself after a pause that grows with each failure, and no notice is made

#### Scenario: Axis starts again and again
- **WHEN** the daemon starts six times within a minute while a book waits for IRC
- **THEN** one connection is made to the network in that minute, and an administrator who tries the connection is told when it will be

#### Scenario: It stays down
- **WHEN** Axis cannot connect to the network for an hour while a book waits for it
- **THEN** "Needs attention" has a notice that names the IRC source and links to its row on Book sources

#### Scenario: A server that is not known
- **WHEN** the network's host name leads to a server whose certificate does not verify and was not trusted
- **THEN** Axis closes the connection before it says its nickname, asks for nothing more, and the source's row shows the server with the button Trust this server

#### Scenario: Axis stops in the middle
- **WHEN** the daemon stops after a bot was asked for a file, and starts again
- **THEN** the request is held against neither the bot nor the release, and the bot is asked once more

#### Scenario: Switched off while a file waits
- **WHEN** an administrator switches the IRC source off while the download of one of its files waits for a bot, and no visit runs
- **THEN** the download fails within a minute as the source's fault, and the release is not on the blocklist

### Requirement: The IRC source says what it is and stops when it is refused
Axis SHALL answer a request for its version with its own name and version, at a bounded rate, and SHALL offer no setting that changes the answer. It SHALL answer the network's `PING` and nothing else: no person, no service, no invitation, no other request about the client. It SHALL NOT log or store what others say in the channel. When it is kicked from the channel, killed, banned from the channel or the network (also when only the words say so with which the server closes the connection), sent to another channel, or refused the right to speak or to join, the source SHALL stop, send nothing more but its goodbye, show the reason, and be a notice, until an administrator tries the connection. Nothing else SHALL end that stop: no other network, channel, search bot or nickname, no switching off and on, no restart. The stop SHALL be stored before Axis says goodbye, whatever the source's settings are by then; one that cannot be stored SHALL be stored before anything else is done, and no connection SHALL be made before. A refusal of the channel that Axis does not know SHALL be shown in the server's words and SHALL have the source rest for an hour, and the third in a row SHALL stop it so. Axis SHALL NOT come back by itself, and SHALL NOT change its nickname or its answer to come back.

#### Scenario: Asked for its version
- **WHEN** a member of the channel asks Axis's client for its version, its time and its owner's name
- **THEN** the answer to the first is Axis and its version, and the other two are not answered

#### Scenario: Removed from the channel
- **WHEN** an operator removes Axis from the channel with the reason "no scripts please"
- **THEN** Axis leaves the network and sends nothing more, the source's row shows the reason, and "Needs attention" has a notice that links to the row

#### Scenario: Another network after a kick
- **WHEN** Axis was removed from the channel, and an administrator sets another network, another channel and another nickname
- **THEN** the source is still stopped, and says that Try the connection alone ends the stop

#### Scenario: Removed while the database is away
- **WHEN** Axis is removed from the channel while its database takes no connection, and the database comes back
- **THEN** the stop is stored first, and Axis does not connect to the network again

### Requirement: IRC searches are queued and answered in the background
A search of the IRC source SHALL be queued, and no page SHALL wait for it. The search bot's list SHALL be received, unpacked and read within bounds in the background, each file's name read by the book name reader and matched to the wanted book by the rule for a book's release, and each match judged by the book's profile. Files of one name and format that several bots hold SHALL be one release. The manual search on a book's page SHALL show the releases of the other sources at once, and IRC's beside them as they arrive, each with its verdict, without a script of the page's own. A list SHALL be taken only from the search bot and from one other nickname that an administrator names, and a fitting offer from anyone else SHALL NOT be taken. A list that arrives for a wanted book SHALL have the book searched for once more, also when a search of that book runs as it arrives, so that its best release is grabbed when nothing else was.

#### Scenario: Results as they arrive
- **WHEN** an administrator searches by hand on the page of "The Saltmere Ledger"
- **THEN** the releases of the indexers and the HTTPS sources are shown at once, and IRC's releases join them on the same page when the search bot's list arrives, each with its verdict

#### Scenario: A list from a stranger
- **WHEN** a member of the channel who is neither the search bot nor the named nickname offers a list that fits the question
- **THEN** Axis does not take it, and the source's row says who offered it

#### Scenario: Several bots with one file
- **WHEN** the list has "Ann Example - The Saltmere Ledger.epub" at three bots
- **THEN** the search lists one release of IRC, held by three bots

### Requirement: The IRC source keeps to the channel's pace
Axis SHALL send at most one message a minute to the channel, at most 45 searches and 45 requests for a file a UTC day, and the scheduler SHALL ask only while fewer than half of the day's searches, rounded down, are used. An administrator SHALL be able to lower the daily numbers and not to raise them. A list, and an answer that nothing was found, SHALL be kept for 30 days and SHALL answer every search of the book in that time; a person may ask the channel again from a day after. A clock that is put back SHALL free neither the minute nor the day's numbers. An answer that was kept SHALL NOT count as an answer of the day when every other source failed: such a search SHALL be one that could not be made, as without IRC. The scheduler SHALL ask the channel only for a book for which the other sources answered with nothing acceptable, and SHALL ask no more for a book after three searches of it.

#### Scenario: Spaced
- **WHEN** thirty books are queued for a search of the IRC source
- **THEN** no two messages are sent to the channel less than a minute apart, the scheduler's searches past half of the day's number wait for the next day, and no page waits for them

#### Scenario: Not asked twice
- **WHEN** a book whose list came a week ago is searched for again, by the scheduler or by hand
- **THEN** the kept list answers, and nothing is sent to the channel

#### Scenario: A book that the channel does not have
- **WHEN** three searches of the scheduler for one book were answered
- **THEN** the scheduler does not ask the channel for that book again, and an administrator still can

#### Scenario: Another source has it
- **WHEN** an indexer has an acceptable release of a wanted book
- **THEN** the scheduler's search takes it, and the channel is not asked

### Requirement: A file is taken over DCC only as Axis asked for it
Axis SHALL take a DCC offer only for a file that it asked for: from the nickname it asked, of the name it asked for, between half and twice the size listed when one was, within the profile's largest size, and within a set time after the request. Any other offer SHALL be ignored: no answer, no connection, nothing written. Axis SHALL only connect outward to take a file: an offer that needs Axis to listen (passive DCC) SHALL be refused, and so SHALL an offer whose address is not public or whose port is below 1024. Axis SHALL read no more than the size offered, SHALL send nothing on the connection, and SHALL end a transfer that stalls. A bot SHALL NOT be asked twice while it holds a request. A transfer that breaks SHALL be asked for once more at the same bot, from its start, and then at another bot that lists the file. The received file SHALL go through the checks of any direct download and the import's check from inside, and SHALL be read once by the reader of its format before it is handed to the import, a file that a DRM locks being a bad file. A file that a list names as an archive SHALL NOT be a release.

#### Scenario: An offer not asked for
- **WHEN** a nickname that Axis did not ask offers it a file, or the bot it asked offers a file of another name
- **THEN** Axis does not answer or connect, and nothing is written

#### Scenario: A passive offer
- **WHEN** the bot asked offers the file with passive DCC
- **THEN** Axis refuses it and listens on no port, the source's row says that the bot offered passive DCC, and another bot that lists the file is asked

#### Scenario: An address that is not public
- **WHEN** an offer names a private or loopback address, an IPv6 address, or a port below 1024
- **THEN** Axis does not connect, and another bot that lists the file is asked

#### Scenario: Larger than it said
- **WHEN** a bot goes on sending past the size that its offer stated
- **THEN** nothing past that size is read or written, and an EPUB that is then not whole is not handed to the import

#### Scenario: A transfer that breaks
- **WHEN** a transfer stops halfway
- **THEN** the partial file is removed, the same bot is asked once more, and at no time does it hold two requests

#### Scenario: An archive
- **WHEN** a list names "Ann Example - The Saltmere Ledger (epub).rar" and the same name as a ZIP
- **THEN** neither is listed as a release

### Requirement: A bot's failure is not held against a release
A bot that does not answer, offers what Axis refuses, gives a file that is no book, or breaks off SHALL be held responsible for that alone: it SHALL not be asked for a while, and the other bots SHALL be. A fetch from the IRC source SHALL NOT end as the release's fault, and the source SHALL write nothing to the blocklist. When no bot is left to ask, the release SHALL wait, and the next best release SHALL be taken. A failure of Axis's own, and a source that is refused or not reached, SHALL be held against no bot and no release. When the search bot says nothing to three searches in a row, the source SHALL rest for a day.

#### Scenario: A silent bot
- **WHEN** the bot that was asked says nothing for 10 minutes, and another bot lists the same file
- **THEN** the other bot is asked, the silent one is not asked for anything for a day, and the release is not on the blocklist

#### Scenario: No book at any bot
- **WHEN** the two bots that list a file each gave one that is not a book's, or one locked by DRM
- **THEN** each bot is not asked for that file for 30 days, the release waits, and nothing is on the book's blocklist

#### Scenario: Nobody answers
- **WHEN** the search bot says nothing to three searches in a row
- **THEN** the source rests for a day, its row says that the search bot does not answer, and nothing is on the blocklist

### Requirement: Book notices name one thing and link to it
Each notice of the Books module SHALL name its one book, folder or source and link to the page where it is acted on: a book that needs attention to the book's page, a hand-over not taken to the book's page, a direct source that answers with a browser challenge, whose key is refused, whose quota or daily limit is spent while a book waits for it, or whose host does not answer as the source does to its row on Book sources, the IRC source that was not reached for an hour while something waits for it, or that was refused, to its row on Book sources, a followed series or author whose refresh failed three times in a row to its page, a conversion that crashed, took too long or wrote too much to the book's page, and a file in an import folder that needs a person to its row on the Import folder page. A book added by a follow SHALL NOT be a notice.

#### Scenario: A blocked import
- **WHEN** a book's import is blocked
- **THEN** "Needs attention" has a notice that names the book and links to the book's page, not to the Books list

#### Scenario: A daily limit that nobody waits for
- **WHEN** a direct source gave its files of the day, and no wanted book has an acceptable release there alone
- **THEN** its row on Book sources says so, and "Needs attention" has no notice of it

### Requirement: Acting on books is for administrators
Any logged-in user SHALL be able to see the managed books and their states. Adding, following, searching, grabbing, removing and switching a source SHALL be for administrators, and each SHALL be recorded in the book's history or the source's record.

#### Scenario: Viewer
- **WHEN** a user who is not an administrator opens the Books list and posts an add
- **THEN** the books are shown, no action is offered, and the post is refused
