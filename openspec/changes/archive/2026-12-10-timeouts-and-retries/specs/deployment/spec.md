## ADDED Requirements

### Requirement: The metrics report the database pool's use
The metrics SHALL report, read from the pool without a question to the database, the connections in use and those open and idle, the most connections the pool holds, the callers waiting for a connection, and the waits for one that ran out since the daemon started.

#### Scenario: A pool in use
- **WHEN** one of a pool's three connections is held, the other two were open and given back, and one wait for a connection ran out, and the metrics are scraped
- **THEN** they report one connection in use, two idle, a maximum of three, nobody waiting and one wait that ran out
