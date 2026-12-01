# deployment Specification (delta)

## MODIFIED Requirements

### Requirement: The published tree holds made-up values only
The repository SHALL hold, in its tests, fixtures, fuzz seeds, documents and code, made-up titles, identifiers, hosts and addresses only, and nothing of any person's own setup (the host names and domains of their machines, a home directory, a LAN address, an account, a service's answer as it came), as the worked examples already use placeholders. `make check-made-up`, run first by `make check` and needing no network, SHALL fail, naming the file and line, on a tracked file that holds an info-hash, an IMDb identifier, a TMDb or TheTVDB identifier (also in TheTVDB's own path forms), a host name, an e-mail address, a private address of a host, a home directory or a word of the private list that is not of a made-up form, and SHALL keep the private list's words hashed. A recorded answer of a real service SHALL keep its shape only: every value SHALL be made up or generic, and where a test needs a relation between values (an order, a date to come) the values SHALL be generated to have it, never moved from the real ones by an offset; its README SHALL say how it was made. TheTVDB's recordings SHALL be written by a committed generator, and `make check-made-up` SHALL fail when a file differs from what it writes. The one real title the code needs (the token check asks the real metadata service) SHALL be named in one place only.

#### Scenario: A real value in a fixture
- **WHEN** a tracked fixture holds an info-hash that is not a repeated pattern, or a host name that is neither reserved for examples nor one the code must name
- **THEN** `make check-made-up` fails and names the file, the line and the kind of value

#### Scenario: Made-up values pass
- **WHEN** the tree holds only made-up forms (`e1e2e3e4...` hashes, `tt0600001`, `{tmdb-6001}`, `api.newsowl.example`, documentation addresses)
- **THEN** `make check-made-up` passes, and `make check` goes on to build and test

#### Scenario: The private words are not listed
- **WHEN** a person reads the check's rules
- **THEN** the host names of the machines Axis was built and run on do not appear in them, only their salted hashes

#### Scenario: Titles are left to a person
- **WHEN** `tests/tools/check-made-up.py --titles` runs
- **THEN** it lists every title-like string with its count and first place, and does not fail

#### Scenario: A recording changed by hand
- **WHEN** a file of `tests/fixtures/tvdb/recorded/` is not what `tests/tools/make-tvdb-recordings.py` writes
- **THEN** `make check-made-up` fails and names the file

#### Scenario: A TheTVDB identifier in TheTVDB's own path
- **WHEN** a tracked file holds `/banners/episodes/N/`, `/v4/series/N` or `"series-N"` with N outside the made-up range
- **THEN** `make check-made-up` fails and names the file and the line

### Requirement: Secrets can be supplied as files
Every secret bootstrap value (the database URL, the first administrator's password, the metrics token, TMDb's key, TheTVDB's key and TheTVDB's PIN) SHALL be acceptable as the path of a file holding it, named by the value's variable with `_FILE` added, as an alternative to the value itself; setting both SHALL stop the daemon at start with an error naming both, and no message SHALL contain a secret or a file's content. A secret's file SHALL hold text: a file with a NUL byte or with bytes that are not UTF-8 SHALL stop the daemon at start with an error naming the variable and the reason. A message about the configuration file SHALL name the file, the line, the group and the key and the reason, and SHALL NOT quote a line or a value of it. A file SHALL be read once, at start. `axisd --check-database` SHALL neither read nor check the providers' keys and PIN, which it does not use. The examples for Compose and Kubernetes SHALL show the providers' keys as optional secrets.

#### Scenario: Secret file
- **WHEN** the database address is given as a file path
- **THEN** the daemon reads the address from that file and starts

#### Scenario: Both forms set
- **WHEN** a secret and its `_FILE` form are both set
- **THEN** the daemon exits with a non-zero status and an error naming both variables, without the value

#### Scenario: A provider's key from a file
- **WHEN** `AXIS_TVDB_KEY_FILE` names a file holding TheTVDB's key and `AXIS_TMDB_KEY` gives TMDb's
- **THEN** the daemon starts, uses both keys, and its log names the two variables and holds neither key

#### Scenario: A secret's file that is not text
- **WHEN** `AXIS_TVDB_KEY_FILE` (or any other secret's `_FILE` variable) names a file that holds a NUL byte, as a key saved as UTF-16 does, or bytes that are not UTF-8
- **THEN** the daemon stops at start with an error naming the variable and the reason, and without the file's content

#### Scenario: A key that wrapped in the configuration file
- **WHEN** the configuration file holds `tvdb_key` with its value wrapped onto a second line, or a value that is not UTF-8
- **THEN** the daemon stops at start with an error that names the file, the line and the group, and quotes no part of the key

#### Scenario: The check of the database uses no key
- **WHEN** `axisd --check-database` runs with `AXIS_TVDB_KEY_FILE` naming a file it cannot read and `AXIS_TMDB_KEY` holding a key with a space
- **THEN** the check runs and reports as it would without them
