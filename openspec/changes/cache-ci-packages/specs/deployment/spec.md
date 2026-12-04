## ADDED Requirements

### Requirement: The checks on GitHub cache the packages they install
Each job of the checks on GitHub that installs Ubuntu packages SHALL take its list from one place, `tests/ci-packages.sh`, and SHALL keep the downloaded `.deb` files in a cache keyed by the runner image, the job, the hash of that file and the week, restoring the newest older cache when none has the key. Only runs of `main` SHALL save a cache. The installation SHALL retry a download, SHALL give up on a connection that stays silent, and SHALL be stopped after 10 minutes.

#### Scenario: A warm cache
- **WHEN** a job runs and a cache of its key exists
- **THEN** apt downloads no package

#### Scenario: A stalled mirror
- **WHEN** the mirror serves almost nothing
- **THEN** the step fails after at most 10 minutes, and the job can be run again
