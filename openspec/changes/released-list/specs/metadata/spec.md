## MODIFIED Requirements

### Requirement: TMDb lists
The TMDb provider SHALL offer, for movies, `/3/movie/popular`, `/3/trending/movie/week`, released movies, `/3/movie/now_playing`, `/3/movie/upcoming`, `/3/movie/top_rated` and `/3/movie/{id}/recommendations`, and for series `/3/tv/popular`, `/3/trending/tv/week`, `/3/tv/on_the_air`, `/3/tv/top_rated` and `/3/tv/{id}/recommendations`, with the language setting and the page, and the region setting on the movie lists other than trending and recommendations; and genre names from `/3/genre/movie/list` and `/3/genre/tv/list`. Released movies SHALL be asked of `/3/discover/movie` with, after the language, the page and the region, `with_release_type=4|5` (digital or physical, the `|` sent as `%7C`), `release_date.gte` 120 days before the current date in UTC, `release_date.lte` the current date, `primary_release_date.gte` two years before the current date, `sort_by=popularity.desc` and `include_adult=false`. Adult titles SHALL be dropped unless the adult setting is on; an entry of the other kind (a trending answer's `media_type`) SHALL be dropped.

#### Scenario: Coming soon in the region
- **WHEN** the Coming soon list of movies is asked for with the region GB
- **THEN** the request is `/3/movie/upcoming` with `region=GB`, the language and the page

#### Scenario: Released in the region
- **WHEN** the released list of movies is asked for with the region GB on 2026-12-12 (UTC)
- **THEN** the request is `/3/discover/movie` with the language, the page, `region=GB`, `with_release_type=4%7C5`, `release_date.gte=2026-08-14`, `release_date.lte=2026-12-12`, `primary_release_date.gte=2024-12-12`, `sort_by=popularity.desc` and `include_adult=false`

#### Scenario: No vote, no rating
- **WHEN** an entry has a vote count of 0
- **THEN** it has no rating
