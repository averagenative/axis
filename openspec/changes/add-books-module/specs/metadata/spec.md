# metadata Specification (delta)

## ADDED Requirements

### Requirement: Hardcover provider
When the Books module is on, the daemon SHALL provide Hardcover as the primary provider of books: search by title, author or ISBN, a work's full record with its authors by role, its editions and its series with positions, a series with its works, and an author's works, read through Hardcover's GraphQL API at its own address. It SHALL be asked only for books. Its answers SHALL be read strictly: an answer that does not have the shape Axis reads SHALL fail, leave the stored records unchanged, and be a notice that Hardcover's answers cannot be read.

#### Scenario: A work with its series
- **WHEN** the work "The Copperfen Gate" by Ann Example is fetched and Hardcover gives it at position 3 of "Saltmere Cycle"
- **THEN** the work, its authors, its editions with their ISBNs and its place in the series are stored, and its page shows "Saltmere Cycle, book 3"

#### Scenario: An answer of another shape
- **WHEN** Hardcover answers a work's request with a field of another type than Axis reads
- **THEN** the request fails, the stored work is shown with its age, and "Needs attention" says that Hardcover's answers cannot be read, linking to the Book details page

### Requirement: Axis is signed in to Hardcover by a person, and the token stays with Hardcover
An administrator SHALL sign Axis in to Hardcover on the Book details page by the device authorization grant: Axis shows the code and Hardcover's address, the administrator approves Axis at Hardcover, and Axis receives a refresh token and an access token. Axis SHALL NOT offer a field for a personal token. The refresh token SHALL be a secret setting; the access token SHALL be kept in memory only; both SHALL be sent only to Hardcover's own address and SHALL NOT appear in a page, a log line, an error message, a stored job or the output of `axisd --check-database`. A refresh token that Hardcover refuses SHALL stop every request to Hardcover and be a notice that links to the Book details page, where the administrator signs in again.

#### Scenario: Signed in
- **WHEN** an administrator starts the sign-in and approves Axis at Hardcover
- **THEN** the Book details page says that Axis is signed in to Hardcover and since when, and no page, log line or stored job holds either token

#### Scenario: Refused
- **WHEN** Hardcover refuses the refresh token
- **THEN** nothing more is sent to Hardcover, Open Library answers the searches, and "Needs attention" says to sign in to Hardcover again, linking to the Book details page

### Requirement: Hardcover's limits are kept
Requests to Hardcover SHALL keep to 60 a minute with bursts of at most 10, and to the daily budget of the account (5,000 by default). The refresh of followed series and authors SHALL use at most `books.provider_budget` (2,000) of the day, leaving the rest to a person's searches and adds. A `Retry-After` answer SHALL be obeyed as for any provider.

#### Scenario: The refresh's share is spent
- **WHEN** the refresh of follows has used 2,000 requests today
- **THEN** the follows not yet refreshed wait for the next day, and a person's search is still answered

### Requirement: Open Library provider
When the Books module is on, the daemon SHALL provide Open Library as the second provider of books, with no key: a lookup by ISBN-10 or ISBN-13, a search by title or author, a work's editions and covers by cover id. It SHALL be asked for a lookup by ISBN, and for a search when Hardcover is not signed in, refuses or does not answer. Its requests SHALL carry a User-Agent that names Axis and, when `books.contact` is set, that address, and SHALL keep to 3 requests a second with a contact and 1 without. A cover SHALL be fetched by its cover id, never by an ISBN.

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
