# portal Specification (delta)

## ADDED Requirements

### Requirement: The portal API speaks of a book only to a caller that asks for books
The portal API SHALL keep its eleven operations. It SHALL name a book, the kind `book` or a limit for books only in an answer to a body that carries the member `books` set to true (`hello`, `whoami`, `title`, `requests`) or that names the kind `book` (`search`, `request`). Every other answer SHALL be to the byte as it is without books, but that `art` answers the cover of a book's number. `browse` SHALL refuse the kind `book`, and a `search` that names no kind SHALL be for movies and series alone. While the Books module is off, no answer SHALL speak of books, whatever the body says: a `search` of the kind `book` SHALL be refused and SHALL ask nobody, and a book's number SHALL be answered as a number never given.

#### Scenario: A portal from before
- **WHEN** a portal that does not know books asks for a person's requests, among which one is for a book
- **THEN** the answer lists the others and does not name the book

#### Scenario: A portal that knows books
- **WHEN** a portal sends `books` as true with `hello`, `whoami` and `requests` while the Books module is on
- **THEN** the kinds hold `book`, the person's limit for books is given, and the person's requests for books are listed

#### Scenario: The Books module is off
- **WHEN** a portal that knows books searches for a book, or asks for one by its number, while the module is off
- **THEN** the search is refused as a kind that is off, the number is answered as one never given, and no details provider is asked

### Requirement: The portal offers books while the daemon does
The portal SHALL show a tab Books beside Movies and TV only while `hello` lists the kind `book`. The tab SHALL be a search box with one sentence on what to type, and a search for books SHALL be made only when its form is sent. The portal SHALL say to the daemon that it knows books, and SHALL ask a daemon that refuses that word again without it, so that everything but books works with a daemon of before. A search that a limit refuses SHALL be answered with the search page, with what was typed and the time to wait in plain words.

#### Scenario: Asking for a book
- **WHEN** a person selects Books, searches for a title, opens a result and selects Request this book
- **THEN** the title's page says once what the daemon did, and My requests lists the book with its authors and its state

#### Scenario: A daemon of before
- **WHEN** the portal says that it knows books to a daemon that refuses the word
- **THEN** the same question is asked again without it, the page is what it was, and no page speaks of books

#### Scenario: Too many searches
- **WHEN** a person's share of look-ups of books is used up and they search again
- **THEN** nothing is sent to a details provider, and the search page comes back with status 429, the text that was typed, and "Try again in 20 seconds."

### Requirement: What the portal is told of a book is a fixed list
A book in an answer SHALL carry its number, kind, name, subtitle, authors, series, year, overview, whether it has a cover, its state, whether it holds several books or is a part of one, and the name of who asked as for a movie, each cut to a fixed length by the daemon. An answer SHALL NOT carry an identifier, an ISBN, an edition, a language, a provider, a format, a profile, a folder, a path, a file, a library application, a release, a source, a follow, or why a request waits. A cover SHALL be asked for by the title's number alone, SHALL come from the covers the daemon holds, and SHALL fetch nothing; a fetch that a search or a title starts SHALL go to the provider's own image host, SHALL follow no redirect and SHALL carry no key. A number that is not a book which can be asked for now SHALL be answered as a number never given.

#### Scenario: Every fact is stored
- **WHEN** the store holds editions, ISBNs, a file, a release and a profile of a book and the portal asks for its title
- **THEN** the answer's members are those of the list and no others

#### Scenario: A book asked for as a movie
- **WHEN** a body of `request` names the number of a book and the kind `movie`
- **THEN** the answer is the one for a number never given

### Requirement: One person cannot make the others wait
The portal API SHALL let at most two of its threads wait at once for a book's record from a provider. Beyond that, a request for a book's page SHALL ask with a wait of 0, SHALL answer with what the store holds, and SHALL NOT make another call wait. A title that the answer may not name SHALL be answered as a number never given before anything is fetched or waited for. A page of a book that a person who is not an administrator opens SHALL NOT mark the book as viewed. A search of books that the share of look-ups refuses SHALL NOT use up the portal's searches for movies and series, and SHALL still count in the person's operations a minute.

#### Scenario: The same page, four times at once
- **WHEN** one person opens the page of one book four times at once while its provider does not answer
- **THEN** two of the calls are answered at once with what the store holds, and the others wait for the provider and then are answered

#### Scenario: A book that is hidden
- **WHEN** a person asks for the title of a book marked as adult, or of a book without saying `books`, or while Books is off
- **THEN** the answer is the one for a number never given, and nobody is asked for its record or its cover

#### Scenario: Searches that the share refuses
- **WHEN** people whose share of look-ups is used up search for books many times, and one of them then searches for a movie
- **THEN** the search of the movie is answered

### Requirement: The portal gives out no book
No operation of the portal API SHALL read, send or give out a book's file, a part of it or a person's place in it, for any account, and the portal SHALL offer no Read, no Download and no Send.

#### Scenario: A person who may read books in Axis
- **WHEN** a person logs in to the portal and opens a book that is Available
- **THEN** the page says that it is in the library and offers nothing to open or to download
