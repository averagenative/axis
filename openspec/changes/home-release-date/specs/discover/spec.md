## MODIFIED Requirements

### Requirement: Hide unreleased
The Discover movies and Discover TV filters SHALL include a tick box "Hide unreleased". With it ticked, a movie SHALL be left out when the Movies module would call it "Not available yet" by the default minimum availability: with "released", when it has no home release date on or before today and either its first release date, plus the wait the movies settings give for a movie that counts as released, is ahead, or it has no first release date and its status is not released; with "in cinemas" or "announced", when its first release date is ahead, or it has none and its status is not released. A series SHALL be left out when its first air date is ahead, or it has none and is neither continuing nor ended. The box SHALL apply to every list, including the recommendations, SHALL be applied in the statement that reads a page, so that pages stay full and the counts are of what remains, and SHALL be carried by the list tabs, the paging links and the way back after Add or Hide from Discover. It SHALL NOT be remembered between visits. When it empties Coming soon, the page SHALL say that Hide unreleased hides those titles.

#### Scenario: Unreleased movies are left out
- **WHEN** a list holds a movie whose release date is ahead and a movie with no date that is not released, and Hide unreleased is ticked
- **THEN** neither is shown, and the count is of the movies that remain

#### Scenario: A page stays full
- **WHEN** a list holds 25 movies of which five on its first page are unreleased, and Hide unreleased is ticked
- **THEN** the first page shows 20 movies and there is no second page

#### Scenario: Unreleased series are left out
- **WHEN** a series has a first air date ahead, or no date and is not yet airing, and Hide unreleased is ticked
- **THEN** it is not shown

#### Scenario: Add keeps the box
- **WHEN** a movie is added from a page with Hide unreleased ticked
- **THEN** the person comes back to the same place with the box still ticked

#### Scenario: Coming soon
- **WHEN** Hide unreleased is ticked on Coming soon and nothing is left
- **THEN** the empty state says that Hide unreleased hides the titles of this list

#### Scenario: Out to buy or stream before the wait is over
- **WHEN** a movie came out in cinemas ten days ago, its home release date was today, and Hide unreleased is ticked
- **THEN** it is shown
