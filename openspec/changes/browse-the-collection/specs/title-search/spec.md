## ADDED Requirements

### Requirement: Only the library
The results of a search SHALL offer a switch, "In your library only", that works without a script, is off unless the address has it, and is kept by the links to tabs and further results and by the search box of that page. With it on, the results SHALL be the titles of every kind that the library holds a file of, and the artists of the albums among them; the page SHALL say that it shows only the library. For such a search the server SHALL send no request to any provider or image host, whoever asks, and SHALL NOT need one to be configured. When more titles match than are listed, the page SHALL say so and link to the kind's list with the same words. When none matches, it SHALL say so and offer the same search everywhere.

#### Scenario: A provider is down
- **WHEN** the provider of movies answers every request with 503 and a search is made with the switch on
- **THEN** the movies of the library that match are shown, without a warning, and the provider has received no request

#### Scenario: Followed, with no file
- **WHEN** a movie that matches is in the list of movies and has no file
- **THEN** it is not among the results with the switch on

#### Scenario: Through the tabs
- **WHEN** the switch is on and the tab of another kind is opened
- **THEN** that tab too shows only the library

#### Scenario: Nothing of that name
- **WHEN** nothing in the library matches
- **THEN** the page says so and links to the same search with the switch off
