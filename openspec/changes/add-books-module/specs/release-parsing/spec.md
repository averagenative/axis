# release-parsing Specification (delta)

## ADDED Requirements

### Requirement: A book's release name is read into its own fields
The daemon SHALL read a release name found for a book with a reader of its own, not the reader of film and episode names, into: the authors, the title, a series and a number in it, a year, the formats (`epub`, `kepub`, `azw3`, `azw`, `mobi`, `pdf`), a language, the mark `retail`, and the marks of a pack (several books in one release), of a summary or a study guide, and of an audio release. It SHALL read the forms `Author - Title`, `Author - Title (Year)`, `Author - Series 03 - Title`, `Title by Author`, `Author - [Series 03] - Title`, and the format and other marks in brackets or after a dot at the end. Reading SHALL never fail: a part that cannot be read SHALL be reported as not found, and a name with no author part SHALL be reported so. Nothing SHALL be inferred: a format SHALL be reported only when the name states it.

#### Scenario: Author, title, year and format
- **WHEN** `Ann Example - The Saltmere Ledger (2021) (retail) (epub)` is read
- **THEN** the author is "Ann Example", the title "The Saltmere Ledger", the year 2021, the format EPUB, and it is marked retail

#### Scenario: A series and its number
- **WHEN** `Ann Example - Saltmere Cycle 03 - The Copperfen Gate [epub]` is read
- **THEN** the author is "Ann Example", the series "Saltmere Cycle" with the number 3, the title "The Copperfen Gate", and the format EPUB

#### Scenario: A pack
- **WHEN** `Ann Example - Saltmere Cycle Books 1-4 (epub)` or `Ann Example - Collected Works (mobi)` is read
- **THEN** it is marked as a pack

#### Scenario: No author part
- **WHEN** `The.Saltmere.Ledger.2021.EPUB` is read
- **THEN** the title is "The Saltmere Ledger", the year 2021, the format EPUB, and the name is reported as having no author part

#### Scenario: A summary
- **WHEN** `Summary of The Saltmere Ledger by Ann Example (epub)` is read
- **THEN** it is marked as a summary

### Requirement: Reading a book's name is bounded and fuzzed
The book name reader SHALL take at most 512 bytes of valid UTF-8, SHALL refuse longer or invalid input as the film reader does, and SHALL have a fuzz target with seeds of every form it reads.

#### Scenario: Too long
- **WHEN** a book's release name of 600 bytes is read
- **THEN** it is refused as too long, and no field is reported
