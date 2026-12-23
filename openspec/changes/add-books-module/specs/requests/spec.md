# requests Specification (delta)

## ADDED Requirements

### Requirement: A person may ask for a book
When the Books module is on, a person who may make requests SHALL be able to ask for a single book (a work), and SHALL NOT be able to ask for a series, an author, an edition, a format or a file. A page that lists the books of a series or of an author SHALL offer a Request for each book and none for the list. At most one request for a work SHALL be open, and a second person who asks SHALL follow it. Requests for books SHALL have a limit for each person over the existing window (`requests.books_per_window`, 5 by default) and a limit of the person's own, apart from movies and seasons, and a limit of 0 SHALL mean that the person cannot ask for books.

#### Scenario: A book asked for and approved
- **WHEN** a person asks for "The Saltmere Ledger" by Ann Example and an administrator approves it
- **THEN** the book is in Books with the folder and the format profile of the approval, added by a request, and the person's list shows it as Approved

#### Scenario: A series is not offered
- **WHEN** a person who is not an administrator opens the page of a followed series
- **THEN** each book of it that they can ask for has its own Request, and the series has none

#### Scenario: Beyond the limit
- **WHEN** a person who has used their limit for books asks for another
- **THEN** the request is refused, the refusal says until when, and their limits for movies and seasons are as they were

### Requirement: A request for a book reads as the book's own state
A request's state after its decision SHALL be worked out from the records of the Books module and SHALL NOT be stored. A work SHALL be Available when it is In library or Handed over, when identification found a file of it in a Books folder, or when a Calibre library that Axis reads holds it, and asking for such a work SHALL make no request. A work that Books manages, has no file of and looks for SHALL be approved at once. A work that Books manages and does not look for, because an administrator stopped it or it has no library folder, SHALL wait, and its approval SHALL let Books look for it again. A book's history SHALL NOT name the person who asked. A row whose kind Axis does not know SHALL fail the read and SHALL NOT be shown as a movie or a series.

#### Scenario: Handed over
- **WHEN** the file of a requested book was handed to an ingest folder and taken
- **THEN** the request reads Available

#### Scenario: In a Calibre library
- **WHEN** a person asks for a work that a Calibre library holds and that Books does not manage
- **THEN** nothing is requested, and the answer says that it is in the library already

#### Scenario: Stopped by an administrator
- **WHEN** a person asks for a book that Books manages and that an administrator stopped
- **THEN** the request waits for an administrator, and the book stays stopped until it is approved

### Requirement: A book is added and its request is approved in one step
An approval of a request for a book SHALL add the work through the Books module's own add, recorded as added by a request, in the transaction that records the decision. When the add is refused, the request SHALL still wait, nothing SHALL be added, and the administrator SHALL be told why. An approval that would add a work that looks like the same book as another SHALL add nothing when the page that it came from did not name that other work, and SHALL show the request again with it named; an approval from there SHALL add the work. A book that Books manages already SHALL keep its library folder and its format profile, and the approval SHALL NOT ask for them. The folder SHALL be a Books folder that Axis keeps or hands over from. The defaults for requested books SHALL be a Books folder and a format profile (`requests.books_root`, `requests.books_profile`), and while one is missing an approval SHALL ask for it.

#### Scenario: The folder went away
- **WHEN** an administrator approves a request with a library folder that was removed a moment before
- **THEN** the request still waits, no book is added, and the page says that there is no such folder

#### Scenario: An import folder
- **WHEN** an approval names an import folder
- **THEN** it is refused and nothing is decided

#### Scenario: A translation found at the approval
- **WHEN** an administrator approves a request whose row named no other work, and the work's whole record, read meanwhile, has an edition with the title of a book that Books manages
- **THEN** no book is added, the page of the request names that book, and a second approval from that page adds the work

#### Scenario: Removed at that moment
- **WHEN** an administrator approves a request for a stopped book while another removes the book from Books
- **THEN** the request still waits, and the page says that the book was removed

### Requirement: Some books always wait for an administrator
Automatic approval of books SHALL be a switch for each person, off by default. Whatever the switch or a plugin says, a request SHALL wait for an administrator when its work is marked a compilation or a part of a book, has no author, was removed from Books by a person, was stopped by an administrator, or looks like the same book as another work that Books manages, has or had, that has an open request, or that is closed to requests; and when the work's whole record could not be read, without which a translation is not found. Two works SHALL look like the same book when they share an author's family name and their titles fit, or when the title of one is the title of an edition of the other; where one of the two names no author, the titles alone SHALL decide. After a request that waits, the work's whole record SHALL be read in the background, within the person's share of look-ups, and when that has no room an administrator's look at the request SHALL start the read. An automatic approval SHALL NOT change a book that Books manages. The administrator SHALL be shown why, with the other work named. The person who asked SHALL be told only that the request waits.

#### Scenario: The same book twice
- **WHEN** a person whose books are approved automatically asks for "The Saltmere Ledger" and then for a second work of the same title by the same author
- **THEN** the first is approved, the second waits, and the administrator's row names the first

#### Scenario: A translation listed as a work of its own
- **WHEN** the title of the work asked for is the title of an edition of a book that Books manages, by the same author
- **THEN** the request waits, and the administrator's row names that book

#### Scenario: The details cannot be read
- **WHEN** a person whose books are approved automatically asks for a work that only a search has stored, and the provider does not answer or the person's share of look-ups is used up
- **THEN** the request waits, and the administrator reads that Axis could not read the details and cannot tell whether Books has the book already

#### Scenario: Another record of a closed title
- **WHEN** a title is closed to requests, and a person whose books are approved automatically asks for a second work of that title by the same author
- **THEN** the request waits, and the administrator's row names the first and says that it was closed to requests

#### Scenario: An omnibus
- **WHEN** a person whose books are approved automatically asks for a compilation
- **THEN** the request waits, and the administrator reads that it holds several books in one

### Requirement: Requests for books rest while the Books module is off
While the Books module is off, no request for a book SHALL be made, and a person who is not an administrator SHALL be shown no Request for a book, no limit for books and no request for a book. Open requests SHALL be kept, SHALL be shown to administrators with their state, and SHALL be decided when the module is on again. An administrator SHALL be able to decline one meanwhile, and an approval SHALL be refused and change nothing. No notice SHALL be made of a request for a book while the module is off.

#### Scenario: The module is off
- **WHEN** the Books module is switched off and a request for a book is posted
- **THEN** it is refused and nothing is stored

#### Scenario: On again
- **WHEN** the module is switched off while a request for a book waits, and then on
- **THEN** the request waits as before, and its person sees it again

#### Scenario: Declined meanwhile
- **WHEN** an administrator declines a waiting request for a book while the module is off
- **THEN** it is declined, and its person reads the reason when the module is on again

### Requirement: People's look-ups of books keep to a share of the provider's budget
The questions about books that people who are not administrators cause SHALL be held to a share, counted where a question is about to be sent: at most 9 questions at once and then 18 a minute for one person, 9 at once and then 30 a minute for all of them together, and 500 for one person and 1,500 for all in a UTC day. A search SHALL count three questions and any other look-up one. An answer that the store holds fresh and a question already on its way SHALL count nothing. Beyond the share nothing SHALL be sent, no other provider SHALL be asked in its place, and the page SHALL show what is stored and say when to try again. A picture SHALL take a request of a provider only while more than half of the provider's burst is free, until it has waited 8 seconds, and a picture that waits SHALL NOT hold up a question.

#### Scenario: One person searches without pause
- **WHEN** a person who is not an administrator makes a fourth different search of books within a few seconds
- **THEN** the provider is not asked, the page says that Axis cannot look up more books for them right now and when to try again, and an administrator's search is answered within the 4 seconds that a page waits

#### Scenario: Posters while a job runs
- **WHEN** a page asks for 20 posters while a job keeps the provider's budget low, and a person then searches
- **THEN** the search is answered within the 4 seconds that a page waits, and the posters come

#### Scenario: Movies are not held up
- **WHEN** a person is beyond their share of look-ups of books and searches for a title in movies, TV and books
- **THEN** the movies and the series are found as before

### Requirement: Each waiting request for a book is a notice that names it
While the Books module is on, a request for a book that waits SHALL be a notice for administrators that names the book, its author and the person who asked, and that links to the page of that request. More than five SHALL be one notice with their number that links to the Requests page.

#### Scenario: One book waits
- **WHEN** robin asks for "The Saltmere Ledger" by Ann Example
- **THEN** a notice under "Waiting for you" names the book, Ann Example and robin, and its link opens the request, where it can be approved or declined
