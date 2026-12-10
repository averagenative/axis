## MODIFIED Requirements

### Requirement: Metadata page
The daemon SHALL provide a page for administrators, in System's group Sources and named "Movie and TV details", showing each details provider, whether its key or token is set, its state and limit, the size of stored data and artwork, and a test lookup.

#### Scenario: Non-administrator refused
- **WHEN** a non-administrator requests the page
- **THEN** the response is 403

#### Scenario: The page's name
- **WHEN** an administrator opens System, then Sources
- **THEN** its row lists the page as "Movie and TV details", and the page has that heading and browser title
