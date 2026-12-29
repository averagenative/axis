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
