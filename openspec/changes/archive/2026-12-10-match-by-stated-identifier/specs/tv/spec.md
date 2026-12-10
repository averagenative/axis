## MODIFIED Requirements

### Requirement: The manual search page lists everything, grouped
The page of a level's manual search SHALL list every release the search found, in four groups in this order, each with its count: acceptable under the profile, rejected by the profile, not what this search asked for (single episodes on a season search, a pack on an episode search, an episode not wanted now, a release numbered beyond the series' data), ruled out (another series, no episode identifiable, a sample, on the blocklist). Each row SHALL keep its reasons in words and say which episodes it holds. The list SHALL be sorted by size, age, quality, indexer or seeders, and filtered by indexer or by kind, through links that reload the page; a sort and a filter SHALL apply within every group, the ruled out group included. The ruled out group SHALL be a disclosure, closed while it holds more than 20 releases and another group lists a release, and open when it is short, when it is all the page lists, when the list is filtered, when the page was sorted from one of its headings, and when the page comes back to one of its rows. While the search is queued or running the page SHALL say so and follow it (htmx), and SHALL have a plain reload link; once it has finished the list SHALL be shown without polling.

#### Scenario: A season search that found single episodes
- **WHEN** a season's manual search found one release of each of its two episodes and no season pack
- **THEN** both are listed under "Not what this search asked for", each with "A season search takes the whole season", and an administrator has "Grab this one" on each

#### Scenario: Sorted and filtered
- **WHEN** the page is opened with `sort=size` and `indexer=NewsOwl`
- **THEN** only that indexer's releases are listed, the largest first in each group, and the page says how many the filter hides

#### Scenario: Everything ruled out
- **WHEN** every one of 21 releases found is ruled out, and the page is opened with `sort=indexer`
- **THEN** the ruled out group is open, its releases in the order of their indexers

#### Scenario: Filtered to Usenet
- **WHEN** 21 releases are ruled out, another group lists a release, and the page is opened with `protocol=usenet`
- **THEN** the ruled out group is open, with the Usenet releases among them
