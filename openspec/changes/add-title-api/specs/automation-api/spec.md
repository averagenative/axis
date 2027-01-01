## ADDED Requirements

### Requirement: Adding a movie or a series through the API
The API SHALL offer add_movie and add_series. Each SHALL take the title's TMDb number, look it up with the details provider, and place it as an approval of a request places a title: the library folder and quality profile set for requested titles of its kind, monitored, and searched for, with the actor `<maker> via API (<token name>)`. A series that Axis does not have SHALL be monitored for the seasons given, 1 to 100 of them, or for every season but the specials when none are given. No request row SHALL be made. Both SHALL be refused with 409 `module-off` while the Requests module, or the module of the title's kind, is switched off.

#### Scenario: A movie added once
- **WHEN** add_movie is called twice with the TMDb number of a film Axis does not have, and the defaults for requested movies are set
- **THEN** the first call adds the film with those defaults, monitored, queues its search and answers `added` true, and the second answers 200 with `added` false, adds nothing and queues no search

#### Scenario: No defaults for requested titles
- **WHEN** add_movie is called for a film Axis does not have, and no library folder and quality profile are set for requested movies
- **THEN** it is refused with 409 `needs-placement`, and nothing is added

#### Scenario: A number the provider does not have
- **WHEN** add_movie is called with a number the details provider has no film for
- **THEN** it is refused with 404 `not-found`, and nothing is added

#### Scenario: The provider does not answer
- **WHEN** add_movie is called for a film Axis has no record of while the details provider fails
- **THEN** it is refused with 503 `busy`, `wait` and `Retry-After`, nothing is added, and the record of the call names the TMDb number

#### Scenario: The provider of the numbering does not answer
- **WHEN** add_series is called for a new series that is to follow TheTVDB's numbering while TheTVDB does not answer
- **THEN** it is refused with 503 `busy`, `wait` and `Retry-After`, and nothing is added

#### Scenario: The numbering cannot be had
- **WHEN** add_series is called for a new series that is to follow TheTVDB's numbering, and TheTVDB refuses its key or lists no episode of the series
- **THEN** it is refused with 409 `refused` without a `wait`, and nothing is added

#### Scenario: The provider has no key
- **WHEN** add_movie is called for a film Axis has no record of and no key is set for the details provider
- **THEN** it is refused with 409 `needs-provider-key` without a `wait`, and nothing is added

#### Scenario: An empty list of seasons
- **WHEN** add_series is called with `seasons` an empty list
- **THEN** it is refused with 400 `invalid` naming `seasons`, and nothing is added

#### Scenario: The Requests module is off
- **WHEN** add_movie is called while the Requests module is switched off
- **THEN** it is refused with 409 `module-off`, and nothing is added

### Requirement: Adding titles needs a scope of its own
A token SHALL have one of four scopes: read, act, replace, or add ("Read and add titles"). add_movie and add_series SHALL be in the scope add and no other operation SHALL be. A token of the scope add SHALL be allowed every `GET` operation and these two, and SHALL be refused every other operation with 403 `scope`. A token of the scope read, act or replace SHALL be refused add_movie and add_series with 403 `scope`. No token that exists SHALL gain the scope.

#### Scenario: A Read and act token does not add
- **WHEN** add_movie is called by a token of the scope act, or of the scope replace
- **THEN** it is refused with 403 `scope`, and nothing is added

#### Scenario: A token that adds does nothing else
- **WHEN** a token of the scope add calls an operation of the scope act
- **THEN** it is refused with 403 `scope`, and nothing is done

### Requirement: Adding never narrows what Axis has, and a repeat changes nothing
A title Axis has already SHALL keep its library folder and its quality profile, and its monitoring SHALL never be switched off. add_series SHALL switch on a season that is off only when no earlier call named that season of that series. A season that is on SHALL be left as it is, with each of its episodes, and SHALL NOT be searched for because of the call. When `seasons` is left out for a series Axis has, nothing SHALL be switched on. The answer's `seasons` SHALL hold the seasons that the call switched on.

#### Scenario: Seasons widened, never narrowed
- **WHEN** add_series is called with seasons 2 and 3, and then with season 1
- **THEN** seasons 1, 2 and 3 are monitored, the specials are not, and the series is added once

#### Scenario: The same call again
- **WHEN** add_series is called again with the same seasons after their searches ran
- **THEN** it answers 200 with `added` false and no `seasons`, queues no search and adds no line to the series' history

#### Scenario: What a person switched off stays off
- **WHEN** a person switches off an episode of one season and the whole of another after add_series named both, and the call is sent again
- **THEN** the episode and the season stay off

#### Scenario: Seasons left out for a series Axis has
- **WHEN** add_series is called without `seasons` for a series of which a person keeps one season monitored
- **THEN** only that season is monitored afterwards

### Requirement: A series is added whole or not at all
add_series SHALL check the seasons given against the numbering that the series follows in Axis now; a season that only an earlier numbering of the series had SHALL NOT count as one it has. When a series Axis has seems to lack a season given, its seasons SHALL first be read again from the details provider's record as the call stored it, and from TheTVDB when the series follows its numbering; a provider that does not answer then SHALL be answered 503 `busy` with `wait`. The series, its seasons switched on and their searches SHALL be one transaction: when a season is not one the series has, or anything fails, nothing of the call SHALL remain.

#### Scenario: A season the series does not have
- **WHEN** add_series is called with one season the series has and one it does not have, for a series that Axis has or for one that it does not have
- **THEN** it is refused with 400 `invalid` naming `seasons`, no season is switched on, no search is queued, and no series is added

#### Scenario: A season that is new at the provider
- **WHEN** add_series is called with a season of a series Axis has, which the record read by the call lists and Axis's list of its seasons does not yet
- **THEN** the season is switched on and searched for, and the answer's `seasons` holds it

#### Scenario: A season of an earlier numbering
- **WHEN** the numbering of a series was changed, and add_series is called with a season that only the one before had
- **THEN** it is refused with 400 `invalid` naming `seasons`, and no search is queued

### Requirement: A title closed to requests is not added
add_movie and add_series SHALL be refused with 409 `closed` for a title that an administrator closed to requests, and nothing SHALL be added or switched on.

#### Scenario: A closed film
- **WHEN** add_movie is called for a film that is closed to requests
- **THEN** it is refused with 409 `closed`, and nothing is added

### Requirement: Ceilings for titles added and searches started
Each token SHALL have two ceilings over a rolling 24 hours, counted from stored rows so that a restart does not reset them: titles added (`api.adds_a_day`, 100) and searches started (`api.searches_a_day`, 400), both changed on the Settings page, and 0 allowing none. A call that would pass one SHALL be refused with 429 `daily-limit`, `wait` and `Retry-After`, with a message that names the setting, and nothing SHALL be added. When waiting does not help, because the setting is 0 or the call alone asks for more than it allows, the answer SHALL be the same with `wait` null and no `Retry-After`. The searches SHALL be counted in the numbering that the series follows in Axis. What a call may add SHALL be counted before it is kept, and corrected to what it added afterwards, so that calls at once cannot pass a ceiling together. A call that adds and searches for nothing SHALL NOT count and SHALL NOT be refused by a ceiling.

#### Scenario: The ceiling of titles
- **WHEN** a token added 100 titles in the last 24 hours and calls add_movie for another
- **THEN** it is refused with 429 `daily-limit` and the seconds until the oldest add drops off, and nothing is added

#### Scenario: A repeat at the ceiling
- **WHEN** a token that reached the ceiling calls add_movie for a film Axis has
- **THEN** it is answered 200 with `added` false

#### Scenario: The ceiling of searches
- **WHEN** a token may start 2 more searches and calls add_series with 3 seasons
- **THEN** it is refused with 429 `daily-limit`, and no series is added

#### Scenario: The numbering has more seasons than the details provider
- **WHEN** a token may start 5 more searches and calls add_series without `seasons` for a new series that follows TheTVDB's numbering, where the details provider lists 1 season and TheTVDB 6
- **THEN** it is refused with 429 `daily-limit`, no series is added and no search is queued

#### Scenario: A ceiling that waiting does not help
- **WHEN** `api.adds_a_day` is 0 and a token calls add_movie
- **THEN** it is refused with 429 `daily-limit`, with `wait` null and no `Retry-After`

#### Scenario: Two calls at once
- **WHEN** a token may add 1 more title and sends two calls for two titles at once
- **THEN** one title is added, and the other call is refused with 429 `daily-limit`

### Requirement: The record of a token's calls ends
The record of an acting call SHALL be deleted once the call is more than 90 days old, also when its token was revoked or calls no more.

#### Scenario: A revoked token
- **WHEN** a token that was revoked called an operation 91 days ago and another 89 days ago, and the clean-up of history runs
- **THEN** the first call's record is deleted and the second's is kept
