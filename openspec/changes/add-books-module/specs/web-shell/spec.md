# web-shell Specification (delta)

## ADDED Requirements

### Requirement: Books is a media type under Media
When the Books module is on, Media's second row SHALL name Books after Movies and TV, and Books' third row SHALL list its pages in this order: All, Wanted, Series, Authors, History, and for administrators Format profiles and Book sources. Wherever the interface names the type (navigation, headings, the search's kind and its results' tabs, the dashboard and its checklist, form labels) it SHALL call it Books; running sentences SHALL use plain nouns such as "book", "author" and "series". The header's search SHALL give a Books tab of results while the module is on.

#### Scenario: Three media types
- **WHEN** the movies, TV and Books modules are on and a book's page is open
- **THEN** Media's second row reads Movies, TV, Books with Books marked, and the third row lists Books' pages

#### Scenario: A checklist item
- **WHEN** a book is added and no Books library folder exists
- **THEN** the dashboard's card "Still needed before Axis can download" has the item "A library folder for Books"

### Requirement: A page of a module that is switched off says so to an administrator
A page of a module that is switched off SHALL answer 404 to everyone. When a signed-in administrator opens such a page with GET, the answer SHALL say which module is switched off and link to Modules (`/admin/modules`), where it is switched on. Anyone else, and any other method, SHALL get the answer of an address that does not exist, word for word, so that a person who is not an administrator learns nothing of which modules exist.

#### Scenario: A page of a module that is switched off
- **WHEN** the Books module is switched off and an administrator follows a link to `/books/details`
- **THEN** the answer is 404, it says "The Books module is switched off.", and it links to Modules

#### Scenario: Someone who is not an administrator
- **WHEN** the Books module is switched off and a user who is not an administrator, or nobody logged in, opens `/books/details`
- **THEN** the answer is what an address that does not exist answers, word for word, and it names no module
