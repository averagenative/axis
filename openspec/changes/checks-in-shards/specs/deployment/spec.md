## ADDED Requirements

### Requirement: make check runs in shards on GitHub
`make check TEST_SHARD=K/N` SHALL build and run the test programs of shard K of N only, and `make check-without-tests` SHALL run everything else that `make check` runs. The Makefile SHALL make the split, the same every time, with every test program in exactly one shard and a new program in one without being named anywhere; `make check` SHALL check that the shards together run every program once. Without `TEST_SHARD`, `make check` SHALL run every test program. On GitHub, each shard and the rest SHALL run in jobs of their own that do not stop each other, and the job named `make check` SHALL pass only when all of them passed: it SHALL run whatever happened to them, and SHALL fail when one of them failed, was cancelled or did not run.

#### Scenario: One shard fails
- **WHEN** a test program of shard 2 fails on GitHub
- **THEN** the other shards and the rest run to their end, the job named `make check` fails, and the failed program's log is in the log of the job of shard 2

#### Scenario: A run is cancelled
- **WHEN** a run is cancelled while the shards run
- **THEN** the job named `make check` fails, and is not skipped

#### Scenario: A new test program
- **WHEN** a test program is added and not named in `tests/test-times.txt`
- **THEN** it runs in exactly one shard, and `make check-shards` passes

#### Scenario: The same shard on a developer's machine
- **WHEN** a developer runs `make check TEST_SHARD=3/4`
- **THEN** exactly the test programs of the job **check 3/4** run
