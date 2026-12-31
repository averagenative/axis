## ADDED Requirements

### Requirement: Adding a movie or a series through the API
The API SHALL offer, in the scope act, add_movie and add_series. Each SHALL take the title's TMDb number, look it up with the details provider, and place it as an approval of a request places a title: the library folder and quality profile set for requested titles of its kind, monitored, and searched for, with the actor `<maker> via API (<token name>)`. A series SHALL be monitored for the seasons given, or every season but the specials when none are given. No request row SHALL be made.

#### Scenario: A movie added once
- **WHEN** add_movie is called twice with the TMDb number of a film Axis does not have, and the defaults for requested movies are set
- **THEN** the first call adds the film with those defaults, monitored, queues its search and answers `added` true, and the second adds nothing, queues no search and answers `added` false

### Requirement: Adding never narrows what Axis has
A title Axis has already SHALL keep its library folder, its quality profile and its monitoring when add_movie or add_series names it, and a series' seasons SHALL only be switched on, never off.

#### Scenario: Seasons widened, never narrowed
- **WHEN** add_series is called with seasons 2 and 3, and then with season 1
- **THEN** seasons 1, 2 and 3 are monitored, the specials are not, and the series is added once

#### Scenario: No defaults for requested titles
- **WHEN** add_movie is called for a film Axis does not have, and no library folder and quality profile are set for requested movies
- **THEN** it is refused with 409 `needs-placement`, and nothing is added

#### Scenario: A season the record does not have
- **WHEN** add_series is called with a season number the series' record does not have
- **THEN** it is refused with 400 `invalid` naming `seasons`, and nothing is added

#### Scenario: A number the provider does not have
- **WHEN** add_movie is called with a number the details provider has no film for
- **THEN** it is refused with 404 `not-found`, and nothing is added
