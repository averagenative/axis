## MODIFIED Requirements

### Requirement: Discover lists are kept and refreshed by a job
Discover SHALL keep, for movies and for series, a snapshot of each list the metadata provider offers (popular, trending this week, released, now, coming soon, top rated), up to `discover.pages` pages of 20 titles, five pages unless an administrator set another number, and SHALL refresh a snapshot with the `discover.refresh` job only once it is older than `discover.refresh_after`. A snapshot SHALL be replaced only when every page asked for arrived; a failure SHALL keep the snapshot shown and record the problem and when it happened.

#### Scenario: A list is fetched once
- **WHEN** the job runs twice within `discover.refresh_after`
- **THEN** the provider is asked for each list's pages at the first run only

#### Scenario: A stale list is fetched again
- **WHEN** the job runs after a snapshot has become older than `discover.refresh_after`
- **THEN** that list's pages are asked for again and the snapshot replaced

#### Scenario: Fetching now
- **WHEN** an administrator chooses "Fetch the lists now"
- **THEN** a refresh is queued that asks for every list again, however recently it was fetched

#### Scenario: A failure keeps what was there
- **WHEN** the provider answers a list's second page with an error
- **THEN** the list keeps its earlier snapshot, records the problem and the time, and the page shows both

#### Scenario: A provider that stops answering
- **WHEN** the provider is unavailable or rate limited during a run
- **THEN** the run asks it nothing more and leaves the rest for the next run

#### Scenario: Five pages by default
- **WHEN** no administrator has set `discover.pages`
- **THEN** each list is kept up to five pages, and an installation that set another number keeps it

### Requirement: Filters and paging over the snapshot
A Discover page SHALL filter the stored entries of the chosen list by genre, a year range, a minimum rating, "Hide what I have or want" and the original language, and SHALL show 20 titles a page with a count of those that match that names what they are, the snapshot's size stated. A list of the provider (not Recommended) SHALL by default keep the titles whose original language is one of the languages that the viewer's browser asks for in its Accept-Language header (the primary parts, in order of the header's weights, at most five), and the titles whose original language is not known. A header that is missing or has no usable language SHALL give no filter. The language SHALL be applied in the statement that reads a page, so that pages stay full and the counts are of what is shown. The filter SHALL NOT apply to Recommended, to search, or to a title's own page.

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
- **THEN** the page shows 20, says "Showing 1 to 20 of 45 movies.", and links to the next page with "Next page"

#### Scenario: The viewer's language
- **WHEN** a browser that asks for `en-US,en;q=0.9` opens a list that holds six English titles, one French title and one title with no language known
- **THEN** the page shows the seven that are English or have no language known, says "Showing 1 to 7 of 7 movies.", and the box "Original language" reads "English (your browser's)"

#### Scenario: Paging with the language
- **WHEN** the filter leaves 22 titles of 25 on a list
- **THEN** the first page shows 20 and says "Showing 1 to 20 of 22 movies.", the second shows two, and the links keep the choice when it was made

#### Scenario: No usable header
- **WHEN** the header is missing, or is `*`, or holds only entries of weight 0 or that are not language tags
- **THEN** no title is left out for its language, and the box offers "Every language" first and no "your browser's"

#### Scenario: Every language, or one
- **WHEN** a person chooses "Every language" or a language by its name from the box, and applies the filters
- **THEN** the address has `language=all` or `language=` and the code, the list tabs, the paging links and the way back after Add or Hide from Discover keep it, and the next visit starts again at the browser's languages

#### Scenario: The language leaves nothing
- **WHEN** the language filter leaves a list empty
- **THEN** the page says which language it filtered by and offers "Show every language", which keeps the other filters

### Requirement: The language of a list is read from the header with limits
Discover and the request portal SHALL read the languages a browser asks for from its Accept-Language header with one reader, which keeps nothing but at most five codes of two or three lower-case letters. It SHALL read no more than 512 bytes, and nothing at all of a header with a control character other than a tab or a byte that is not ASCII; no more than 32 entries; a tag of letters and digits in groups of one to eight, separated by single hyphens, whose first group is of two or three letters; a weight of 0 to 1 with at most three decimals, passing over an entry whose weight is 0 or is not one, and an entry that is `*`; and SHALL order the codes by weight and then by the header's order, each once, `nb` and `nn` as `no`. Nothing of the header SHALL be logged or stored.

#### Scenario: Region and script are dropped
- **WHEN** the header is `zh-Hant-TW,zh;q=0.9,en-US;q=0.5`
- **THEN** the languages are `zh` and `en`

#### Scenario: Hostile headers
- **WHEN** the header is longer than 512 bytes, holds a control character, has a weight that is not one, is `*`, or lists a hundred tags
- **THEN** the reader gives nothing for the first three kinds, passes over the entry for the weight and the star, and looks at the first 32 entries of the last

## ADDED Requirements

### Requirement: Original languages the list has
Discover SHALL offer, in the box "Original language" of a list of the provider, the browser's own languages (named, as the default), "Every language", and each other original language that the stored list holds, by its English name or, when Axis has none, by its code. It SHALL be the query parameter `language`, a code or `all`, and a value that is neither SHALL be no choice.

#### Scenario: The box
- **WHEN** a browser that asks for English opens a list whose titles are English, French and Japanese
- **THEN** the box offers "English (your browser's)", "Every language", "French" and "Japanese", in that order
