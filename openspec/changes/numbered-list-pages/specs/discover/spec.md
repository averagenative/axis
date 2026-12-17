## MODIFIED Requirements

### Requirement: Filters and paging over the snapshot
A Discover page SHALL filter the stored entries of the chosen list by genre, a year range, a minimum rating, and "Hide what I have or want", and SHALL show 20 titles a page with a count of those that match that names what they are, the snapshot's size stated, and a pager of numbered pages (First, Previous, the numbers, Next, Last) when there is more than one page.

#### Scenario: By genre and rating
- **WHEN** a list is filtered by a genre and a rating of 7 and up
- **THEN** only stored entries with that genre number and a rating of at least 7.0 are shown, in the list's order

#### Scenario: Hiding what you have
- **WHEN** "Hide what I have or want" is ticked
- **THEN** no title that a module refers to is shown

#### Scenario: Adding with the hide ticked
- **WHEN** a card's Add is pressed while "Hide what I have or want" is ticked
- **THEN** the page comes back at the next card (the block of the cards when it was the last), and the notice there names the title added instead of pointing at its card

#### Scenario: Paging
- **WHEN** a list of movies holds 45 matching titles
- **THEN** the page shows 20, says "Showing 1 to 20 of 45 movies.", and has a pager of three pages with links to page 2, Next and Last
