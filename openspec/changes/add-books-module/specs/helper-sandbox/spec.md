# helper-sandbox Specification (delta)

## ADDED Requirements

### Requirement: The book converter runs under the probe profile
Axis SHALL run the two helper programs of its book converter, `axis-book-convert`, which links libmobi, and `axis-book-normalise`, which rebuilds what the first wrote and does not link libmobi, only through the helpers' sandbox under the probe profile, in the daemon and never on a worker. Each SHALL be given its input as descriptor 3, opened read only, and the one file it writes as descriptor 4, which the daemon made; the normaliser SHALL also be given a pipe of Axis's own words as descriptor 5. Neither SHALL have a working directory to write, open a file by name to write, or make a socket. The run SHALL add the folder that holds the helpers to the profile's read list, so that the converter's library is found beside it, and SHALL take nothing else from that folder. Each run in production SHALL have a CPU limit, a wall-clock limit longer than it, an address-space limit, a limit on the size of a file it writes and a limit on what it writes to its standard output, and the minimal environment of every helper; each helper SHALL set the signals of its limits to their default action before anything else. With the sandbox set to enforce and a layer that the profile needs missing, neither helper SHALL be started. Helper programs SHALL list both with their versions, libmobi's version, their last self-test and what their profile lets them do. libmobi and the normaliser SHALL NOT be linked into `axisd` or `axis-worker`. The helpers that the tests and the image run SHALL be built without the sanitizers, from objects of their own, in every build. A build of both helpers with the sanitizers SHALL be run by a check of its own, which `make check` runs and `make test` does not, under the same profile over every seed, without an address-space limit, with its own library's folder in the read list and the sanitizers' options in its environment, so that a finding ends it with a signal; a sanitized helper that cannot start SHALL fail the check as one that could not start.

#### Scenario: What a helper may do
- **WHEN** either helper, under the sandbox, reads descriptor 3, writes descriptor 4, opens a file in the book's folder by name, writes a file by name, makes a socket, and writes past its size limit
- **THEN** reading descriptor 3 and writing descriptor 4 within the limit are allowed, and the rest are refused or end the run

#### Scenario: Not linked into the daemon
- **WHEN** the build's checks list the libraries and functions that `axisd` and `axis-worker` link
- **THEN** neither libmobi nor the normaliser is among them, and `axis-book-convert` is the only program that links libmobi

#### Scenario: Plain helpers in a sanitizer build
- **WHEN** `make check` builds the test programs with AddressSanitizer and UndefinedBehaviorSanitizer
- **THEN** the helpers that its tests run carry no sanitizer's runtime, and start under their production address-space limit

#### Scenario: Under the sanitizers
- **WHEN** `make check-book-convert-sanitizers` runs the helpers built with AddressSanitizer and UndefinedBehaviorSanitizer over the seeds
- **THEN** each first passes its self-test under the sandbox, a finding ends a run with SIGABRT and fails the test naming the seed, and a helper that cannot start fails the test as one that could not start

### Requirement: A helper's CPU limit ends it with its own signal, and a helper is ended before the daemon
Every run of a helper program through the helpers' sandbox SHALL have a hard CPU limit above its soft one, so that a run that spends its CPU time ends with SIGXCPU and is not read as a crash, and SHALL make the helper the first choice of the kernel's out-of-memory killer, so that a shortage of memory ends a helper and never `axisd`. A helper that cannot raise its own score SHALL still run.

#### Scenario: The CPU limit
- **WHEN** a helper loops past its CPU limit of 1 second
- **THEN** it ends by SIGXCPU, and Axis does not read it as a crash

#### Scenario: Short of memory
- **WHEN** a tool runs through the helpers' sandbox
- **THEN** its out-of-memory score is the highest there is, so that the kernel picks it before `axisd`
