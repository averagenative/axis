# helper-sandbox Specification (delta)

## ADDED Requirements

### Requirement: The music tag writer runs under the probe profile
Axis SHALL run its tag writer, `axis-music-tag`, which links TagLib, only through the helpers' sandbox under the probe profile, in the daemon and never on a worker. It SHALL be given the copy to tag as descriptor 3, opened read only, the file it writes as descriptor 4, which the daemon made in the volume's work area, the fields on its standard input in a bounded line format of at most 64 KiB, and the picture, when there is one, as descriptor 5, of at most 2 MB. Its limits SHALL be 60 seconds, 512 MiB of memory, and an output at most 8 MiB larger than its input. Neither `axisd` nor `axis-worker` SHALL link TagLib. The helper SHALL pass a self-test under the sandbox before its results are trusted.

#### Scenario: What the helper may do
- **WHEN** the helper, under the sandbox, reads descriptor 3, writes descriptor 4, opens a file of the library by name, writes a file by name, makes a socket, and writes past its size limit
- **THEN** reading descriptor 3 and writing descriptor 4 within the limit are allowed, and the rest are refused or end the run

#### Scenario: Not linked into the daemon
- **WHEN** the build's checks list the libraries that `axisd` and `axis-worker` link
- **THEN** TagLib is not among them, and `axis-music-tag` is the only program that links it

#### Scenario: A hostile file
- **WHEN** the helper is given a file built to make TagLib loop
- **THEN** it ends at its CPU or time limit, nothing is placed, and the file is filed as it came with its tags pending

#### Scenario: Under the sanitizers
- **WHEN** `make check-music-tag-sanitizers` runs the helper built with AddressSanitizer and UndefinedBehaviorSanitizer over the seeds of its fuzz target
- **THEN** it first passes its self-test under the sandbox, and a finding ends a run with SIGABRT and fails the test naming the seed
