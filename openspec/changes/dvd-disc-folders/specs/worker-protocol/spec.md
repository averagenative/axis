## ADDED Requirements

### Requirement: DVD title work
A worker that proved a download's volume SHALL be able to assemble a DVD title for an import (the kind `disc.assemble`). The description SHALL name the volume, the download's place on it, the disc folder below it, the output's name in the volume's work area, and the plan (the title, its time, its cells' sectors, its title set's VOB parts with their stamps, its streams with their languages, its chapters and a time limit), each value checked by both sides, a part's name only a title VOB's. The worker SHALL prove the volume again and that it is mounted read-write, open the disc folder beneath it without following a link, take each part only with the stamp the daemon recorded, make the output exclusively in the work area, and report the output's name, its size and what it measured of it (how it was made, how ffmpeg's runs ended, the file's length, streams, languages and chapters, and its full decode); never a verdict. The daemon SHALL judge the checks itself. A failure of ffmpeg to assemble the title SHALL be reported as a measurement, and no crash of a tool on a disc folder SHALL pause the worker. An output that the daemon does not take SHALL be removed by the worker. The kind SHALL be added without a new protocol version: a worker that does not list it in its register is never given one.

#### Scenario: Assembled on a worker
- **WHEN** a worker that proved the download's disk claims a DVD title
- **THEN** it assembles and measures it, reports it, and the daemon judges the checks and imports the file when they pass

#### Scenario: A part that changed
- **WHEN** a VOB part's size, inode or time is not what the plan recorded
- **THEN** the worker assembles nothing and fails the job saying which part changed

#### Scenario: A worker that does not know the kind
- **WHEN** a worker of an earlier release registers
- **THEN** it is never given a DVD title, and the title waits for another worker or for a person to ask for it on this server
