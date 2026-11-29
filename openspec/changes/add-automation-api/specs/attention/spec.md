# attention Specification (delta)

## ADDED Requirements

### Requirement: Notices about API tokens
"Needs attention" SHALL show four notices about API tokens, each linking to the page "API access": a token that ends within seven days (warning), naming it and the day; a token revoked because it was sent in an address (serious), naming it, when and from what address; a token that reached one of its ceilings in the last 24 hours (warning), naming it and the ceiling; and an address that reached the throttle for wrong API tokens (warning), with the last such address and how many wrong tokens were counted. The last is kept in memory and is empty after a restart. No notice SHALL be made for a token that is used after a long idle time, or for a valid token whose calls fail.

#### Scenario: A token ends soon
- **WHEN** the token `home-agent` ends in five days
- **THEN** "Needs attention" has a warning that names `home-agent` and the day it ends, and it goes when the token is revoked or ends

#### Scenario: Seen in an address
- **WHEN** a token is sent in a query string and revoked for it
- **THEN** "Needs attention" has a serious notice that names the token, when, and the address it came from

#### Scenario: A ceiling reached
- **WHEN** a token is refused an add because it reached `api.adds_a_day`
- **THEN** "Needs attention" has a warning that names the token and the ceiling, which goes 24 hours after the last refusal

#### Scenario: Wrong tokens
- **WHEN** an address reaches the throttle for wrong API tokens
- **THEN** "Needs attention" has a warning with that address and the count

#### Scenario: No notice for a weekly script
- **WHEN** a token that was idle for a month is used
- **THEN** no notice is made
