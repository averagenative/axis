# web-shell Specification (delta)

## ADDED Requirements

### Requirement: Music is a media type under Media
When the Music module is on, Media's second row SHALL name Music after Movies, TV and Books, and Music's third row SHALL list its pages in this order: All, Artists, Wanted, Missing songs (from the stage that recognizes music on disk), History, and for administrators Format profiles, Music settings, Music on disk, Import folder (while a Music import folder exists) and Tag plans (from the stage of Fix tags). Wherever the interface names the type (navigation, headings, the search's kind and its results' tabs, the dashboard and its checklist, form labels), it SHALL say "Music", and an album's page and an artist's page SHALL be the module's own.

#### Scenario: Four media types
- **WHEN** the movies, TV, Books and Music modules are on and an album's page is open
- **THEN** Media's second row reads Movies, TV, Books, Music with Music marked, and the third row lists Music's pages

#### Scenario: A checklist item
- **WHEN** an album is added and no Music library folder exists
- **THEN** the dashboard's card "Still needed before Axis can download" has the item "A library folder for Music", which links to where one is added

### Requirement: Music's rows of actions are buttons
Every action that can be pressed in a row of actions on Music's pages SHALL be a button, with a label that is a verb and is never cut off, of one of the three looks, with a destructive action last and set apart.

#### Scenario: An album's actions
- **WHEN** a person opens the page of an album with songs and its switch on
- **THEN** its row of actions holds the buttons Search now, Search by hand, Stop looking, Album settings and Remove, with Remove last and of the danger look
