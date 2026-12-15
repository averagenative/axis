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
