## MODIFIED Requirements

### Requirement: Discover lists are kept and refreshed by a job
Discover SHALL keep, for movies and for series, a snapshot of each list the metadata provider offers (popular, trending this week, released, now, coming soon, top rated), up to `discover.pages` pages of 20 titles, and SHALL refresh a snapshot with the `discover.refresh` job only once it is older than `discover.refresh_after`. A snapshot SHALL be replaced only when every page asked for arrived; a failure SHALL keep the snapshot shown and record the problem and when it happened.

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

## ADDED Requirements

### Requirement: Released movies
Discover SHALL keep a list of movies named `released`: the movies that came out to buy, rent or stream (a digital or a physical release) in the TMDb region in the last 120 days up to the day it is fetched, the most popular first. It SHALL be kept as one snapshot, as every other list is, whatever the dates of the window it was fetched with. It SHALL NOT be offered for series. The Discover page for movies SHALL show it as the tab **Released**, after **Trending this week**, with the sentence "Movies that came out to buy, rent or stream in the last four months, in the TMDb region set in Settings, under Movie and TV details, the most popular first." The request portal SHALL offer it among the lists to browse, in the same order, named **Released**. Whether Axis searches for a movie on it SHALL stay decided by the Movies module's own availability rule.

#### Scenario: Released on the Discover page
- **WHEN** the lists have been fetched and someone opens the Discover page for movies
- **THEN** a tab **Released** follows **Trending this week**, and on it the page shows the list's movies with its one sentence

#### Scenario: One list whatever the day
- **WHEN** the released list is fetched again on a later day
- **THEN** the provider is asked with that day's window, and Discover still keeps one released list of movies

#### Scenario: Not for series
- **WHEN** the lists of series are fetched, or the released list of series is read
- **THEN** the provider is not asked for it, and the read is refused as a list that is not offered

#### Scenario: In the request portal
- **WHEN** the daemon offers the lists `popular`, `trending`, `released` and `top_rated`, and a requester opens the portal's first page
- **THEN** the tabs are Popular, Trending, Released and Top rated, and the Released tab browses the list `released`
