# helper-sandbox Specification (delta)

## ADDED Requirements

### Requirement: The book converter runs under the probe profile
Axis SHALL run its book converter, `axis-book-convert`, which links libmobi, only through the helpers' sandbox under the probe profile, in the daemon and never on a worker: the copy of the book's file to convert given as descriptor 3, opened read only; the one file it writes given as descriptor 4, which the daemon made; no working directory to write, no file opened by name to write, and no socket. Each run SHALL have a wall-clock limit, a CPU limit, an address-space limit and a limit on the size of a file it writes, and the minimal environment of every helper. With the sandbox set to enforce and a layer that the profile needs missing, the converter SHALL NOT be started. Helper programs SHALL list it with its version, libmobi's version and what its profile lets it do. libmobi SHALL NOT be linked into `axisd` or `axis-worker`.

#### Scenario: What the converter may do
- **WHEN** the converter, under the sandbox, reads descriptor 3, writes descriptor 4, opens a file in the book's folder by name, writes a file by name, makes a socket, and writes past its size limit
- **THEN** reading descriptor 3 and writing descriptor 4 within the limit are allowed, and the rest are refused or end the run

#### Scenario: Not linked into the daemon
- **WHEN** the build's checks list the libraries that `axisd` and `axis-worker` link
- **THEN** libmobi is not among them, and `axis-book-convert` is the only program that links it
