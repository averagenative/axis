## ADDED Requirements

### Requirement: Which kinds of title can be added now
The API SHALL offer list_request_kinds, in the scope read, with one entry for each kind, `movie`, `series`, `book` and `album`, in that order. Each entry SHALL say whether search_titles answers for the kind now, whether an add of a title Axis does not have would work now, and otherwise why: `module-off`, `requests-off`, `needs-placement` or `needs-provider-key`, an open list. No provider SHALL be asked.

#### Scenario: No defaults for a kind
- **WHEN** list_request_kinds is called and no library folder and profile are set for requested movies
- **THEN** the movie's entry is searchable, not ready, with the reason `needs-placement`

#### Scenario: A module that is not there
- **WHEN** list_request_kinds is called and the Music module is not given or is switched off
- **THEN** the album's entry is neither searchable nor ready, with the reason `module-off` and no provider

### Requirement: Searching for titles by name
The API SHALL offer search_titles, in the scope read, taking one `kind`, a `query` of 1 to 100 characters, an optional `year` and a `page` of 1 or 2, and answering at most 20 titles with `more` and `stale`. A movie or a series SHALL be asked of the provider that add_movie and add_series use, a book of the first books provider that can answer, and an album of the store and of MusicBrainz behind the call.

#### Scenario: A movie found and added
- **WHEN** search_titles finds a film Axis does not have, add_movie is called with its `tmdb_id`, and search_titles is called again
- **THEN** the first answer has the film with the state `absent` and no page, and the second has it `wanted` with its page

#### Scenario: An album MusicBrainz has not answered for yet
- **WHEN** search_titles is called for albums and MusicBrainz has not answered within the call's wait
- **THEN** the answer has `stale` true and what the store holds, and a later call joins the same ask and has its albums

#### Scenario: A provider that does not answer
- **WHEN** search_titles is called, the details provider does not answer, and Axis holds nothing for that search
- **THEN** the answer is 200 with no titles and `stale` true

#### Scenario: Nothing to look for
- **WHEN** search_titles is called with a query that holds nothing to look for
- **THEN** it is refused with 400 `invalid` naming `query`, and no provider is asked

### Requirement: Title searches have a budget of a minute
search_titles SHALL be held to the budget of title searches that ask the details provider: in any 60 seconds at most 30 for a token and 60 for all tokens together, kept in memory. A call beyond it SHALL be refused with 429 `token-limit` and `wait`, SHALL ask no provider, and SHALL give back what it took of the token's calls. A search answered from what Axis holds, and one that joins an ask under way, SHALL be given back when it ends. What an album search asks MusicBrainz SHALL go after everything else that Axis asks it, the Music module's own work in the background included. At most two album searches SHALL wait for MusicBrainz at once, each for at most 1.5 seconds, and any other SHALL be answered with `stale` true at once.

#### Scenario: The thirty-first search of a minute
- **WHEN** a token has made 30 searches that asked the provider in the last 60 seconds and calls search_titles again
- **THEN** it is refused with 429 `token-limit` and `wait`, and no provider is asked

#### Scenario: A search answered from what Axis holds
- **WHEN** a token repeats a search that Axis asked a minute ago
- **THEN** it is answered from what was saved, and does not count in the budget

#### Scenario: Music works in the background
- **WHEN** a look-up of the Music module waits for its turn at MusicBrainz and a client searches for an album
- **THEN** the look-up of the Music module is sent first

#### Scenario: Album searches wait for MusicBrainz
- **WHEN** four album searches are made while MusicBrainz does not answer, and another token calls list_request_kinds
- **THEN** two of the searches are answered with `stale` true at once, and list_request_kinds is answered without waiting for them

### Requirement: What a title found says
Each title that search_titles or get_title answers SHALL have its stored number, kind, provider and that provider's number, for a movie or a series its TMDb number, its name, year, an overview of at most 300 characters, a poster address at the provider's own image host or null, its state (an open list: `absent`, `closed`, `declined`, `requested`, `wanted`, `downloading`, `partly_available`, `available`), for a book its authors, for an album its artist credit, and its page when Axis has it.

#### Scenario: A book's authors
- **WHEN** search_titles is called for books
- **THEN** each book has its authors as one text, and no TMDb number

#### Scenario: A cover of Hardcover's
- **WHEN** a book's cover is Hardcover's
- **THEN** its `poster` is null

### Requirement: Titles marked as adult are never answered
search_titles SHALL leave out every film, series and book marked as adult, or whose mark is not known, and get_title SHALL answer such a title 404 `not-found`, as a number that no title has. An album has no such mark. A search of books SHALL be held to the share of book look-ups of the token's maker, and beyond it refused with 429 `books-limit` and `wait`.

#### Scenario: A title marked as adult
- **WHEN** get_title is called for a stored film its provider marks as adult
- **THEN** it is answered 404 `not-found`, as for a number no title has

### Requirement: Reading one title and a series' seasons
The API SHALL offer get_title, in the scope read, answering the stored title as search_titles does, and for a series its seasons in the numbering it follows in Axis, each with its episodes and state, and its highest season number but the specials as `latest_season`. A series whose full record the store does not hold, or holds from longer ago than its page accepts, SHALL be read from its provider first; a provider that does not answer SHALL leave what the store holds, with `stale` true. A series that only its full record marks as adult SHALL be answered 404.

#### Scenario: A season that is new at the provider
- **WHEN** get_title is called for a series whose record was read a year ago, and its provider lists a new season since
- **THEN** `latest_season` is the new season

#### Scenario: Marked as adult in the full record only
- **WHEN** get_title is called for a series found by a search that did not mark it, and its full record marks it as adult
- **THEN** it is answered 404 `not-found` the first time

#### Scenario: The latest season alone
- **WHEN** get_title is called for a series, and add_series is called with its `latest_season` alone
- **THEN** that season alone is monitored

### Requirement: Adding a book through the API
The API SHALL offer add_book, in the scope add, taking the stored title's number. The book SHALL be placed as an approval of a request for it places one: its whole record read first, then in one transaction under the title's lock, with the defaults for requested books, monitored and searched for. A book Books has SHALL be left as it is and answered with `added` false.

#### Scenario: A book added once
- **WHEN** add_book is called twice for a book Books does not have, and the defaults for requested books are set
- **THEN** the first call adds it monitored and answers `added` true, and the second answers `added` false and adds nothing

### Requirement: A book that looks like another is refused
add_book SHALL refuse a book that looks like the same book as another that Books has, or that is asked for or closed to requests, with 409 `looks-alike` and the other's stored title in `id`, and add nothing. Of two such books added at the same moment one SHALL be refused. Only a person decides that, on Axis's pages.

#### Scenario: A book that looks like another
- **WHEN** add_book is called for a book that looks like the same book as one Books has
- **THEN** it is refused with 409 `looks-alike` and `id` that book's stored title, and nothing is added

### Requirement: Adding an album through the API
The API SHALL offer add_album, in the scope add, taking the stored title's number. The album SHALL be added to Music with the Music folder and format profile set for albums added through the API (two settings of the Requests module), with Get this album on. Only a Music folder that Axis keeps SHALL be taken as that folder: an import folder SHALL NOT be offered or saved, and one that became an import folder since SHALL count as not set, for list_request_kinds too. An album Music has SHALL be left as it is and answered with `added` false.

#### Scenario: An album without its defaults
- **WHEN** add_album is called and no Music folder and format profile are set for albums added through the API
- **THEN** it is refused with 409 `needs-placement`, and nothing is added

#### Scenario: The folder became an import folder
- **WHEN** the Music folder set for albums added through the API is an import folder, and list_request_kinds and add_album are called
- **THEN** the album's entry is not ready, with the reason `needs-placement`, and add_album is refused with 409 `needs-placement`

#### Scenario: An album added once
- **WHEN** add_album is called twice for an album Music does not have, with the defaults set
- **THEN** the first call adds it with Get this album on, and the second answers `added` false and adds nothing

### Requirement: What the adds of books and albums refuse
add_book and add_album SHALL each count one title and one search against the token's ceilings. A title that Axis has SHALL count nothing and SHALL be answered with `added` false also when a ceiling is reached. A title of another kind SHALL be refused with 409 `not-a-book` or `not-an-album`, a book closed to requests with 409 `closed` (an album cannot be closed), a module that is off with 409 `module-off`, and missing defaults with 409 `needs-placement`, each with nothing added.

#### Scenario: A title of another kind
- **WHEN** add_book is called with a film's stored title
- **THEN** it is refused with 409 `not-a-book`, and nothing is added

### Requirement: Who a title is added for
add_movie, add_series, add_book and add_album SHALL take an optional `for`, of 1 to 100 characters without control characters or characters that change the direction of text, and SHALL add it to the actor as `<maker> via API (<token name>) for <for>`. That text SHALL be at most 200 bytes: a longer one SHALL be cut on a character at the end of `for`, and never in the maker or the token's name. It SHALL go where the actor goes and nowhere else: the title's history, who added the title (and an album's artist, when it is new), the `title.added` event that plugins take, and for an album Axis's log. It SHALL NOT be in the audit log and SHALL NOT make a request row.

#### Scenario: The history names whom the client asked for
- **WHEN** add_movie is called with `for` set to a chat account
- **THEN** the film's history names the actor with "for" and that account

#### Scenario: A control character
- **WHEN** add_movie is called with a `for` that holds a control character
- **THEN** it is refused with 400 `invalid`, and nothing is added

#### Scenario: A character that turns the text around
- **WHEN** add_movie is called with a `for` that holds a right-to-left override
- **THEN** it is refused with 400 `invalid` naming `for`, and nothing is added

#### Scenario: A long text
- **WHEN** add_album is called with a `for` of 70 characters of three bytes each
- **THEN** the album is added, and its history and who added it name the maker and the token, with the beginning of `for`
