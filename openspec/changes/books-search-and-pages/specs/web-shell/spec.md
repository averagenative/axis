## ADDED Requirements

### Requirement: What a person has comes first in the search
In the search results, each kind's titles that have a file in the library SHALL come first, under the heading "In your library", and the others SHALL follow under a heading of their own, each part in the provider's order. In Music, the albums that have a file SHALL come before the artists. A kind of which the person has nothing in the results SHALL have neither heading. The counts of the tabs SHALL NOT change for it, and no provider SHALL be asked for it: which titles these are SHALL be read from the modules' own tables. A title in the library that the provider lists after the first page of cards SHALL be moved to the front too.

#### Scenario: What a person has comes first
- **WHEN** a search finds three books and the second is in the library
- **THEN** the second is shown first, under "In your library", and the other two follow under "Other books"

#### Scenario: Nothing in the library
- **WHEN** a search finds three books and none has a file
- **THEN** the results are in the provider's order, with neither heading

### Requirement: A result that Axis manages opens its own page
The search card of a book or an album that Axis manages SHALL open its page in Books or Music, and that of a series that Axis manages, or lists because its episodes are on disk, SHALL open its page in TV; each such page SHALL have a link back to the results, at that card. Any other card, including every movie's, since a movie has no page but its title page, SHALL open the title page. The state on the card SHALL be a label. The title page of such a book, album or series SHALL have one filled button to its page, on a line apart from the states: "Open in your library" when it has a file, and otherwise "Open in" with the module's name. No state on that page SHALL be a link.

#### Scenario: An owned book
- **WHEN** a person selects the card of a book that is in the library
- **THEN** the book's page in Books opens, with "Back to the search results", which leads to the card

#### Scenario: An owned album
- **WHEN** a search in Music finds an album with 10 of its 12 songs in the library
- **THEN** it is under "In your library", and its card opens the album's page in Music

#### Scenario: An owned series
- **WHEN** a person selects the card of a series with an episode in the library
- **THEN** the series' page in TV opens, with "Back to the search results", which leads to the card

#### Scenario: A series that Axis does not have
- **WHEN** a person selects the card of a series that Axis neither manages nor has on disk
- **THEN** the title page opens

#### Scenario: The title page of a book without a file
- **WHEN** a person opens the title page of a book that Axis manages and has no file of
- **THEN** the button is "Open in Books", beside the label "Wanted"

### Requirement: A book's description is the first part of its card
On a book's title page and on its page in Books, the provider's description SHALL be the first part of the card below the header, and SHALL NOT be in the header. It SHALL be no wider than text reads well. A long description SHALL be cut after about six lines, with a control "Show all" that needs no script. Markdown's marks of bold and of emphasis, with asterisks or underscores, SHALL be shown as bold and emphasis; a mark without a partner SHALL be printed as it is, and nothing else of Markdown SHALL be read. Everything a provider wrote SHALL reach the page as text and never as markup. The subtitle SHALL have a line of its own only when the heading does not end with it, compared without case and without the punctuation around it.

#### Scenario: Marks of emphasis
- **WHEN** a description starts with "**A tide that has not come.**"
- **THEN** the words are bold and no asterisk is shown

#### Scenario: A hostile description
- **WHEN** a description holds tags, entities, marks in marks, or a run of 100,000 asterisks
- **THEN** the page shows them as text, and no element of the provider's is in it

#### Scenario: A long description
- **WHEN** a description is longer than about six lines
- **THEN** its first lines and "Show all" are shown, and selecting it shows the rest, also in a browser without scripts

#### Scenario: A subtitle in the heading
- **WHEN** a book's title is "The Saltmere Ledger: A Novel" and its subtitle is "A Novel"
- **THEN** the subtitle has no line of its own
