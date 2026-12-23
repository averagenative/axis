# portal Specification (delta)

## ADDED Requirements

### Requirement: The portal API speaks of a book only to a caller that asks for books
The portal API SHALL keep its eleven operations. It SHALL name a book, the kind `book` or a limit for books only in an answer to a body that carries the member `books` set to true (`hello`, `whoami`, `title`, `requests`) or that names the kind `book` (`search`, `request`). Every other answer SHALL be as it is without books. `browse` SHALL refuse the kind `book`. Until the portal and its API learn books (part 2 of stage 7), they SHALL refuse the kind `book` as a kind they do not know and SHALL leave requests for books out of a person's requests.

#### Scenario: A portal from before
- **WHEN** a portal that does not know books asks for a person's requests, among which one is for a book
- **THEN** the answer lists the others and does not name the book

#### Scenario: Before part 2
- **WHEN** a body of `request` names the kind `book`
- **THEN** it is refused as a body that is not the operation's, and nothing is requested

### Requirement: What the portal is told of a book is a fixed list
A book in an answer SHALL carry its number, kind, name, subtitle, authors, series, year, overview, whether it has a cover, its state, whether it holds several books or is a part of one, and the name of who asked as for a movie, each cut to a fixed length by the daemon. An answer SHALL NOT carry an identifier, an ISBN, an edition, a language, a provider, a format, a profile, a folder, a path, a file, a library application, a release, a source, a follow, or why a request waits. A cover SHALL be asked for by the title's number alone, SHALL come from the covers the daemon holds, and SHALL fetch nothing. A number that is not a book which can be asked for now SHALL be answered as a number never given.

#### Scenario: Every fact is stored
- **WHEN** the store holds editions, ISBNs, a file, a release and a profile of a book and the portal asks for its title
- **THEN** the answer's members are those of the list and no others

#### Scenario: A book asked for as a movie
- **WHEN** a body of `request` names the number of a book and the kind `movie`
- **THEN** the answer is the one for a number never given

### Requirement: The portal gives out no book
No operation of the portal API SHALL read, send or give out a book's file, a part of it or a person's place in it, for any account, and the portal SHALL offer no Read, no Download and no Send.

#### Scenario: A person who may read books in Axis
- **WHEN** a person logs in to the portal and opens a book that is Available
- **THEN** the page says that it is in the library and offers nothing to open or to download
