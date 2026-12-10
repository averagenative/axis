## MODIFIED Requirements

### Requirement: Liveness and readiness are separate
The daemon SHALL report that it is alive separately from whether it is ready to serve, and SHALL be ready only when its database is reachable and at the expected schema version, and the schema check at start found nothing missing or different (unless that check is set to warn). Neither report SHALL need a session or say more than a status word. A difference the schema check found SHALL make readiness say "not ready: schema check", and SHALL change neither liveness nor the database's health, so that an orchestrator does not restart the daemon for it.

#### Scenario: Database not up yet
- **WHEN** the daemon starts before its database
- **THEN** it is alive, not ready, serves no page, keeps trying with back-off, and becomes ready when the database is

#### Scenario: Schema of another build
- **WHEN** the database records a schema version other than the one the running build expects
- **THEN** the daemon is alive and not ready

#### Scenario: Bounded wait
- **WHEN** a maximum wait for the database is configured and the database does not answer within it
- **THEN** the daemon exits with a non-zero status, saying it gave up waiting and never having served a page

#### Scenario: A schema changed outside Axis
- **WHEN** the daemon starts on a database from which an index that a migration made was dropped
- **THEN** `/readyz` answers 503 with `{"status":"not ready: schema check"}`, `/livez` and `/healthz` answer 200, the pages are served, and an administrator sees a notice that leads to the page that lists the difference

#### Scenario: The check set to warn
- **WHEN** the same daemon starts with `AXIS_DATABASE_SCHEMA_CHECK=warn`
- **THEN** it logs the difference and `/readyz` answers 200
