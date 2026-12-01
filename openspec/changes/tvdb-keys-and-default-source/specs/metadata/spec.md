# metadata Specification (delta)

## MODIFIED Requirements

### Requirement: Provider keys are secret and stay with their provider
A provider's key SHALL be a secret: stored as a secret setting, or given by the environment, a file the environment names or the configuration file. It SHALL be sent only to that provider's own address, and SHALL NOT appear in any page, log line, error message, stored job or the output of `axisd --check-database`. A key given outside the database SHALL win over one stored on the Settings page, which SHALL stay stored and unused; the pages SHALL name what gives the key in use, never the key, and SHALL offer no way to change a key given outside the database. A given key that the provider's own rule refuses SHALL stop the daemon at start with an error naming where it came from, without the key.

#### Scenario: Key stays put
- **WHEN** a provider is configured and used, including when requests fail or are redirected
- **THEN** its key reaches no other address and appears in no page or log

#### Scenario: A key from a file
- **WHEN** `AXIS_TVDB_KEY_FILE` names a file holding TheTVDB's key and the Settings page holds another
- **THEN** the key from the file is the one used, the Settings page says "Given by AXIS_TVDB_KEY_FILE" with no field for the key, the Movie and TV details page says what gives it, and neither page, the log nor `axisd --check-database` shows the key

#### Scenario: A key its provider refuses by its form
- **WHEN** `AXIS_TMDB_KEY` gives TMDb's short API key
- **THEN** the daemon stops at start with an error naming `AXIS_TMDB_KEY`, without the key

#### Scenario: A given key refused by its provider
- **WHEN** TheTVDB refuses the key `AXIS_TVDB_KEY_FILE` gives
- **THEN** the Movie and TV details page says to give another key there and restart Axis, and nothing more is sent to TheTVDB

### Requirement: TheTVDB's key is exchanged for a token held in memory
The daemon SHALL send TheTVDB's key, and its PIN when one is set, only in the body of a login request to TheTVDB's API address. The key and the PIN SHALL each be a secret setting or given outside the database, as a provider's key is; the pages SHALL name what gives a given PIN, never the PIN, and a refusal SHALL say which of the key and the PIN to change where. The token the login returns SHALL be kept in memory only, sent only as a bearer token in a request header to that address, renewed after 25 days, and SHALL NOT be stored, logged or shown. A request refused as unauthorised SHALL lead to one new login and one more try. A refused login SHALL mark the key refused and send nothing more to TheTVDB until the key or PIN changes.

#### Scenario: Nothing kept
- **WHEN** series are fetched from TheTVDB
- **THEN** neither the key nor the token appears in the database, a log line, a page, a stored job or any requested URL

#### Scenario: A PIN from a file
- **WHEN** `AXIS_TVDB_PIN_FILE` names a file holding a subscriber's PIN, and TheTVDB refuses the login
- **THEN** the Settings page says "Given by AXIS_TVDB_PIN_FILE" with no field for the PIN, the Movie and TV details page says to change the key in Settings or give another PIN there and restart Axis, and no page or log line holds the PIN

#### Scenario: Expired token
- **WHEN** a request is answered 401 with a token that worked before
- **THEN** Axis logs in once more and asks again once, and the answer is used

#### Scenario: Key refused
- **WHEN** the login is refused
- **THEN** the Metadata page shows TheTVDB's key as refused, and no request is sent to TheTVDB until the key or PIN is changed

#### Scenario: Testing the key
- **WHEN** an administrator uses "Test TheTVDB key" on the Metadata page
- **THEN** Axis logs in and asks for the list of episode orders, says what came back, and sends nothing about any title or the library

## ADDED Requirements

### Requirement: TheTVDB's answers are read as TheTVDB gives them
The TheTVDB provider SHALL read the answers in the shapes TheTVDB gave in the session of 2026-11-30, kept as recordings with made-up content: an order's episodes in `data.episodes` beside the series' own record, 500 to a page, followed while `links.next` is an address; the episode orders named by the record's seasons; the remote-id lookup by a TMDb number answered with films beside series, of which only the series count; and TheTVDB's placeholder picture for a series without a poster taken as no poster.

#### Scenario: Three pages of an order
- **WHEN** TheTVDB's recorded aired order of a long series is read, three pages with `links.next` null on the last
- **THEN** every episode of the three pages is read, with TheTVDB's absolute numbers, a special's included as given

#### Scenario: No poster
- **WHEN** a search's result names TheTVDB's placeholder picture as its image
- **THEN** the result has no poster

#### Scenario: A film beside the series
- **WHEN** the remote-id lookup by a TMDb number answers a film and a series
- **THEN** only the series is a result, and it carries that TMDb identifier
