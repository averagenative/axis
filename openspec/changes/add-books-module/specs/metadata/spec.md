# metadata Specification (delta)

## ADDED Requirements

### Requirement: Hardcover provider
When the Books module is on, the daemon SHALL provide Hardcover as the primary provider of books: search by title, author or ISBN, a work's full record with its authors by role, its editions and its series with positions, a series with its works, and an author's works, read through Hardcover's GraphQL API at its own address. It SHALL be asked only for books. Its answers SHALL be read strictly. An entry of a list (a book, an edition, a place in a series, an id) that does not have the shape Axis reads, or that Axis does not keep, SHALL be left out with its reason, and the rest of the answer SHALL be used; a list of works with an entry left out SHALL count as not whole, so that nothing stored is taken as gone from it, and a work whose places in series left one out SHALL keep the places stored before. A search's or an ISBN's answer with a book left out SHALL be partly read: shown, but not stored as fresh, so that the next ask goes to Hardcover again. An answer whose frame cannot be read (not JSON, no data, a list missing where one must be, or a list none of whose entries can be read) SHALL fail and leave the stored records unchanged. A GraphQL error whose code says that Axis's question no longer fits Hardcover's schema SHALL be such an answer; one whose code says that Axis's sign-in was refused SHALL be handled as Hardcover's HTTP 401; any other GraphQL error SHALL fail that question, to be tried again later. An answer that came with a 2xx SHALL count as an answer for the back-off whatever its errors say; only a failure of HTTP SHALL back off every question. Each answer that cannot be read SHALL be logged once, at warning, with the question's kind and the reason; each answer read with entries left out SHALL be logged once with how many, the first reason and its Hardcover id; neither SHALL hold a token. The provider's status SHALL keep the reason of the last answer that could not be read, how many such answers came in a row, and when the last answer that could be read came. Only three answers in a row that cannot be read, with none read between, SHALL be a notice that Hardcover's answers cannot be read; it SHALL give the reason in short, and say that a newer version of Axis may be needed only when the question no longer fits. An answer read SHALL end it.

#### Scenario: A work with its series
- **WHEN** the work "The Copperfen Gate" by Ann Example is fetched and Hardcover gives it at position 3 of "Saltmere Cycle"
- **THEN** the work, its authors, its editions with their ISBNs and its place in the series are stored, and its page shows "Saltmere Cycle, book 3"

#### Scenario: An answer of another shape
- **WHEN** Hardcover answers a work's request with a field of the work of another type than Axis reads
- **THEN** the request fails, the stored work is shown with its age, and the Book details page says when Hardcover last gave an answer Axis could read and when and why the last one could not be read, and that one such answer is not a notice yet
- **WHEN** two more answers in a row cannot be read
- **THEN** "Needs attention" says that Hardcover's answers cannot be read and why, linking to the Book details page, and does not say that a newer version of Axis may be needed; the next answer read ends it

#### Scenario: A book of another shape in a list
- **WHEN** Hardcover answers a search with three books, one of which has its "compilation" as text
- **THEN** that book is left out and logged with its reason and id, the search is read with the two others, Hardcover's answers stay readable, and a file that fits one of the two is identified

#### Scenario: A question that no longer fits, and an error of Hardcover's own
- **WHEN** Hardcover answers three questions in a row with a "validation-failed" error
- **THEN** each answer cannot be read, and the notice says that Axis's question no longer fits Hardcover and that a newer version of Axis may be needed
- **WHEN** Hardcover then answers with a "postgres-error" error
- **THEN** the question is not answered and is tried again later, the next question is asked at once with no back-off, and the answers are not marked as unreadable

#### Scenario: A sign-in refused in an error
- **WHEN** Hardcover answers a question with a 200 whose error is "invalid-jwt"
- **THEN** Axis renews the sign-in once and asks again, with no back-off; refused again with the token just given, the question fails and is asked later; and when the renewal is refused too, the sign-in is lost, as for an HTTP 401

#### Scenario: A series place left out of a work
- **WHEN** Hardcover's answer for a work in two series has its place in one of them of another shape
- **THEN** the work keeps the place stored before, and a follow of that series marks nothing gone
- **WHEN** the series' answer then leaves the work out
- **THEN** the follow marks nothing gone, even when the store no longer lists the work in the series

#### Scenario: A search answer with a book left out
- **WHEN** Hardcover answers a search with a book of another shape
- **THEN** the other books are shown, and the next search asks Hardcover again rather than the stored lookup

### Requirement: A cover from Hardcover is fetched by Axis from Hardcover's image host only
While Axis is signed in to Hardcover, the daemon SHALL read a work's cover from the address Hardcover gives for its image only when that address is HTTPS on Hardcover's image host (`assets.hardcover.app`), with no user, port, query or fragment, and with a plain path. Any other address SHALL be ignored, and Open Library's cover SHALL then be the work's cover, as before. Axis SHALL fetch the image itself into its artwork cache, without Hardcover's token and without following a redirect, and SHALL show it only from its own copy, on pages for people signed in to Axis. A cover of Open Library's already stored for a work SHALL NOT be replaced by Hardcover's. While Axis is not signed in to Hardcover, no cover SHALL be fetched from Hardcover.

#### Scenario: A cover from Hardcover
- **WHEN** Axis is signed in to Hardcover and the page of "The Copperfen Gate" shows its cover, whose address Hardcover gives on its image host
- **THEN** Axis fetches the image without the Authorization header, keeps it, and the page shows Axis's own copy

#### Scenario: A cover on another host
- **WHEN** Hardcover gives a work's cover at an address on another host, over HTTP, with a port or a query, or with ".." in its path
- **THEN** the address is not kept, and nothing is fetched from it

#### Scenario: An Open Library cover stays
- **WHEN** a work with a cover from Open Library is fetched again from Hardcover, which gives a cover of its own
- **THEN** the work keeps Open Library's cover

### Requirement: A book whose record has no cover gets Open Library's, whatever way it came
When a work that Axis manages, that identification found on disk or that a Calibre library holds has a record of another provider than Open Library, no cover and an edition with an ISBN, the daemon SHALL look its cover up at Open Library by its ISBNs, one after the other until one gives a cover and at most three in a round. An add by a person from a search SHALL ask at once, within the add's wait; every other work SHALL be looked up by a scheduled job, at most five works a run, so that no import, read or follow waits for Open Library. The cover of a work that Axis stores apart SHALL be taken only when the two works have the same title. What was asked SHALL be stored: a work whose round gave no cover SHALL NOT be asked for again for 30 days, and one whose question was not answered SHALL wait an hour, then twice as long each time; an ISBN not answered five times in a row SHALL be passed over. While Open Library is paused or backs off, nothing SHALL be asked. A work with no ISBN SHALL be left alone.

#### Scenario: A book from an import folder
- **WHEN** an import folder files "The Saltmere Ledger", whose record is Hardcover's and has no cover, and the job next runs
- **THEN** Open Library is asked for one of its ISBNs, and the book shows Open Library's cover

#### Scenario: No cover to be had
- **WHEN** Open Library knows none of a book's four ISBNs
- **THEN** three are asked for, and none again for 30 days

#### Scenario: Open Library does not answer
- **WHEN** Open Library fails while the job looks for a book's cover
- **THEN** the book stays as it was, the run ends, and the book is not asked for again within the hour

### Requirement: A search for books by words finds an author's works, page by page
A search of books by words SHALL ask the provider for works that match the words and, when no year is given, for works whose authors' names match them, most read first. A page of results SHALL show first a work whose title is the words, then the works of an author whose name holds every word, most read first, then the other works, each work once. Results SHALL come 20 to a provider's page, with how many the provider counts when it says, and a link to the next page while the provider has more, up to its hundredth page. A page SHALL cost at most three questions of Hardcover's day, or two requests to Open Library. A page after the first SHALL be asked of the provider that answered the first.

#### Scenario: A search by an author's name
- **WHEN** an administrator searches for "gus mockname", the name of a made-up author with 25 works, on the Add page
- **THEN** the first page shows the book titled "Gus Mockname", then 20 of his works most read first, then the other books with those words, and says how many books the provider found; the second page shows his 5 other works and no link to a third

### Requirement: Axis is signed in to Hardcover by a person, and the token stays with Hardcover
An administrator SHALL sign Axis in to Hardcover on the Book details page by the device authorization grant: Axis shows the code and Hardcover's address, the administrator approves Axis at Hardcover, and Axis receives a refresh token and an access token. Axis SHALL NOT offer a field for a personal token. The refresh token SHALL be a secret setting; the access token SHALL be kept in memory only; both SHALL be sent only to Hardcover's own address and SHALL NOT appear in a page, a log line, an error message, a stored job or the output of `axisd --check-database`. A refresh token that Hardcover refuses SHALL stop every request to Hardcover and be a notice that links to the Book details page, where the administrator signs in again.

#### Scenario: Signed in
- **WHEN** an administrator starts the sign-in and approves Axis at Hardcover
- **THEN** the Book details page says that Axis is signed in to Hardcover and since when, and no page, log line or stored job holds either token

#### Scenario: Refused
- **WHEN** Hardcover refuses the refresh token
- **THEN** nothing more is sent to Hardcover, Open Library answers the searches, and "Needs attention" says to sign in to Hardcover again, linking to the Book details page

### Requirement: Hardcover's limits are kept
Requests to Hardcover SHALL keep to 60 a minute with bursts of at most 10, and to the daily budget of the account (5,000 by default). The refresh of followed series and authors SHALL use at most `books.provider_budget` (2,000) of the day; the cap holds the refresh only, and a person's searches, adds and follows are not held to it. A `Retry-After` answer SHALL be obeyed as for any provider.

#### Scenario: The refresh's share is spent
- **WHEN** the refresh of follows has used 2,000 requests today
- **THEN** the follows not yet refreshed wait for the next day, and a person's search is still answered

### Requirement: Open Library provider
When the Books module is on, the daemon SHALL provide Open Library as the second provider of books, with no key: a lookup by ISBN-10 or ISBN-13, a search by title or author, a work's editions and covers by cover id. It SHALL be asked for a lookup by ISBN, and for a search when Hardcover is not signed in, refuses or does not answer. Its requests SHALL carry a User-Agent that names Axis and, when `books.contact` is set, that address (which a direct source that asks for one gets too, and nobody else), and SHALL keep to 3 requests a second with a contact and 1 without. A cover SHALL be fetched by its cover id, never by an ISBN.

#### Scenario: An ISBN
- **WHEN** an administrator types an ISBN in the Add form
- **THEN** Open Library is asked for that edition, and the result names the work it belongs to

#### Scenario: Without a contact
- **WHEN** `books.contact` is not set and many lookups are asked at once
- **THEN** no more than one request a second is sent to Open Library

### Requirement: A book's record keeps both providers' keys and its ISBNs
A stored author, work, edition or series SHALL keep the key of each provider that has given it, and an edition its ISBNs. A record found again through the other provider, by a key Hardcover maps or by an ISBN, SHALL be the same record. The Book details page SHALL say which provider is the primary for books.

#### Scenario: Found twice
- **WHEN** a work stored from Hardcover is found again through Open Library by an ISBN of one of its editions
- **THEN** one stored work exists, holding both providers' keys

### Requirement: Book details are attributed
Every page that shows a book's details SHALL say which provider gave them, with Hardcover and Open Library named as each asks, and SHALL NOT show figures aggregated from Hardcover's readers without crediting Hardcover.

#### Scenario: A book's page
- **WHEN** a book's page shows details from Hardcover and a cover from Open Library
- **THEN** the page names both
