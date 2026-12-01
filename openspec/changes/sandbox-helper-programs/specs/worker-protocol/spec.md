## ADDED Requirements

### Requirement: A worker's sandbox is reported
A worker's register (protocol 4) SHALL say its sandbox of ffmpeg and ffprobe: its mode, its machine's Landlock version (0 to 255) and the layers each of its helpers gets, each by its word at most once. The daemon SHALL refuse a register without it, with an unknown mode or layer, a layer named twice, a version out of range, or a layer while the mode is off, SHALL keep what an accepted register says, and SHALL show it on the Workers page: the mode, the Landlock version, the layers applied and those missing, saying which missing ones are required.

#### Scenario: Reported and shown
- **WHEN** a worker registers with the sandbox enforced, Landlock 5, and the required layers, the TCP port rules and the device control rules
- **THEN** the Workers page says so, and names the signal and abstract socket, local socket and UDP port rules as missing

#### Scenario: A required layer missing on a worker
- **WHEN** a worker registers with best effort and no Landlock
- **THEN** the Workers page says that the file system rules are missing and that they are required

#### Scenario: A sandbox that is not one
- **WHEN** a register names an unknown layer, a layer twice, or a layer while the sandbox is off
- **THEN** it is refused as malformed and nothing of it is kept

#### Scenario: Not reported
- **WHEN** a worker has not registered since the server was upgraded
- **THEN** the Workers page says that its sandbox is not reported

## MODIFIED Requirements

### Requirement: Protocol 3
The check job's kind, description and result made the worker protocol version 3, and register's sandbox SHALL make it version 4. A daemon of protocol 4 SHALL refuse a request of protocol 3, 2 or 1 before reading it, in that version, with the word `malformed` and a sentence naming both versions and what to do, and the Workers page SHALL say so; a worker of protocol 4 SHALL read a refusal of a daemon of protocol 2 or 3 and log that the two speak different versions. Neither side SHALL run or give work across versions.

#### Scenario: A worker of protocol 2
- **WHEN** a worker of protocol 2 registers with a daemon of protocol 4
- **THEN** it is refused with a protocol 2 answer saying "this daemon speaks worker protocol 4 and this axis-worker 2", and it is given no work

#### Scenario: A daemon of protocol 2
- **WHEN** a worker of protocol 4 is pointed at a daemon of protocol 2
- **THEN** it logs that the daemon speaks protocol 2 and it speaks 4, takes no work and keeps trying
