## ADDED Requirements

### Requirement: The collection pages have the same orders
The lists of all movies, series, books and albums SHALL each offer the orders Title (the default), Recently added, Release date, Oldest release and Size, the albums also Artist, and the books also Author, as links in the row of the views that work without a script. Recently added SHALL go by when a title's files came into the library and not by when it was followed, with the titles that have no file last. Release date SHALL go by the full stored date (a series: its first air date), newest first, and Oldest release by the same oldest first; a title with only a year SHALL count as released on the first day of it, and one with neither SHALL be last in both. The order SHALL be carried in the address by the links to tabs, pages, views and letters and by the name filter, and an account's last choice for each list SHALL be remembered. An order that a list does not offer SHALL be answered as the default, and SHALL NOT be remembered.

#### Scenario: Followed today, with no file
- **WHEN** a movie with no file was added to the list today and another movie's file came yesterday, and the list is in the order Recently added
- **THEN** the movie whose file came yesterday stands before the one with no file

#### Scenario: Going through the list
- **WHEN** Recently added is chosen and a tab, the next page or another view is opened from there
- **THEN** the list is still in that order

#### Scenario: Two of one year
- **WHEN** one movie came out in March and another in October of the same year, and the list is in the order Release date
- **THEN** the one of October stands before the one of March

#### Scenario: The order of before
- **WHEN** an address or an account's kept choice names the order `year`
- **THEN** the list is in the order Release date

#### Scenario: Next time
- **WHEN** an account that chose Recently added opens the list again without an order in the address
- **THEN** the list is in that order for that account, and in the default order for another

#### Scenario: An unknown order
- **WHEN** the address names an order the list does not have
- **THEN** the list is shown by title, without an error

### Requirement: Letters of a list
A collection page in order of title, artist or author SHALL have a row of the letters A to Z and "#", for everything that begins otherwise, above the list. A letter that something in the shown list begins with SHALL be a link to the page of its first entry, worked out by the server for the tab and the name filter in use; any other letter SHALL be shown and not be a link. The row SHALL take one line on a narrow screen.

#### Scenario: A letter on a later page
- **WHEN** the first title with T is the sixty-fifth of the list and T is pressed
- **THEN** the second page opens, and holds that title

#### Scenario: Within a tab and a filter
- **WHEN** a tab and a name filter are in use
- **THEN** only the letters of the titles that both leave are links, and they keep the tab and the filter

#### Scenario: An order without letters
- **WHEN** the list is in the order Recently added, Release date, Oldest release or Size
- **THEN** the page has no row of letters

### Requirement: Filters of a list
The list of all movies, series, books and albums SHALL each be able to be narrowed to a decade, the movies and series also to a genre, the books also to an author and a series, and the albums also to an artist, by facts that are stored, with a form that works without a script. Filters SHALL be parameters of the address, SHALL apply together with each other, the name, the state, the order and the letters, and SHALL be kept by every link of the page that shows the list otherwise. The counts of the states SHALL be of what the filters leave. An author, a series and an artist SHALL be found by a part of the name, typed, with no character of it read as a wildcard. The page SHALL say what the list is filtered by and have one link that clears the filters and keeps the state, the order and the view. A value that cannot be a decade SHALL be ignored, and one that nothing has SHALL give an empty list, never an error.

#### Scenario: Two filters and an order
- **WHEN** a genre and a decade are chosen and the list is in the order Release date
- **THEN** only the titles of that genre and that decade are listed, the last released first, and the tabs count those alone

#### Scenario: A letter of a filtered list
- **WHEN** a decade is chosen and the list is in order of title
- **THEN** only the letters of the titles of that decade are links, and they keep the decade

#### Scenario: A bookmark
- **WHEN** the address of a filtered list is opened again later
- **THEN** the same filters are set in the form and applied

#### Scenario: Nothing fits
- **WHEN** no title fits the filters
- **THEN** the page says so, names the filters and offers to clear them
