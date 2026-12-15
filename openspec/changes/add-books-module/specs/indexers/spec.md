# indexers Specification (delta)

## MODIFIED Requirements

### Requirement: Results that are not video are left out
A result whose site category maps only to software, music, books or games SHALL be left out of every search for a film or an episode. A search for a book SHALL keep a result whose site category maps to books (7000 and its children, without magazines and comics) and SHALL leave out every other result whose category is known.

#### Scenario: Music in a feed
- **WHEN** a site's answer lists a result in its Music category
- **THEN** that result is not among the releases

#### Scenario: Books in a film's search
- **WHEN** a site answers a film's search with a result in its E-books category
- **THEN** that result is not among the releases

#### Scenario: A book's search
- **WHEN** a site answers a book's search with one result in its E-books category and one in its Movies category
- **THEN** only the E-books result is among the releases

## ADDED Requirements

### Requirement: Indexers are asked for a book by author and title
Each Newznab, Torznab and Prowlarr source SHALL have book categories beside its movie and TV categories: the children of 7000 that its capabilities list, without 7010 (magazines) and 7030 (comics), or 7000 and 7020 when its capabilities cannot be read. A book's search SHALL ask a source with `t=book`, `author` and `title` when its capabilities list a book search that takes both; otherwise with `t=search` and the words of the author and the title, and once more with the title first when that finds nothing; and Prowlarr with its `book` type. Every book search SHALL be limited to the source's book categories. A site definition whose only search mode is a book search SHALL be usable for books and SHALL NOT be refused as having nothing to search for.

#### Scenario: A book search offered
- **WHEN** a Torznab indexer's capabilities list `book-search` with `q,title,author` and a book by Ann Example is searched
- **THEN** the indexer is asked with `t=book`, `author=Ann Example` and the title, in its book categories

#### Scenario: No book search
- **WHEN** a Newznab indexer's capabilities list no book search
- **THEN** it is asked with `t=search` and "Ann Example The Saltmere Ledger" in its book categories, and with the title first when that finds nothing

#### Scenario: Categories that cannot be read
- **WHEN** an indexer's capabilities cannot be read
- **THEN** a book search asks it in 7000 and 7020

#### Scenario: A definition for books only
- **WHEN** an administrator installs a definition whose only search mode is a book search
- **THEN** it is listed as usable for books, and no search for a film or an episode asks it
