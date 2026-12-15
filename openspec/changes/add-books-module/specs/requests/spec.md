# requests Specification (delta)

## ADDED Requirements

### Requirement: A person may ask for a book
When the Books module is on, a person who may make requests SHALL be able to ask for a single book (a work), in Axis's pages and in the request portal, and SHALL NOT be able to ask for a series or an author. Requests for books SHALL have a switch for automatic approval and a limit for each person over the window of their own (`requests.books_per_window`), apart from films and seasons. The defaults for placement SHALL gain a Books library folder and a format profile for requested books, and an approval SHALL add the book through the Books module's own add, as a film's approval adds the film. A request for a book SHALL be Available when the book is In library or Handed over. While the Books module is off, no request for a book SHALL be made, and the portal SHALL show no Books tab.

#### Scenario: A book asked for and approved
- **WHEN** a person asks for "The Saltmere Ledger" by Ann Example and an administrator approves it
- **THEN** the book is added with the defaults for requested books and searched, and the person's list shows it as Approved

#### Scenario: A series is not offered
- **WHEN** a person opens a series of books in the portal
- **THEN** each book of it has its own Request, and the series has none

#### Scenario: The module is off
- **WHEN** the Books module is switched off
- **THEN** the portal shows no Books tab, and a posted request for a book is refused
