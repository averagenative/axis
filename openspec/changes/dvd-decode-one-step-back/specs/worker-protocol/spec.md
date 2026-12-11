## MODIFIED Requirements

### Requirement: DVD title work
A worker that proved a download's volume SHALL be able to assemble a DVD title for an import (the kind `disc.assemble`). The description SHALL name the volume, the download's place on it, the disc folder below it, the output's name in the volume's work area (a name of its own each time the job is claimed again), and the plan (the title, its time, its cells' sectors, its title set's VOB parts with their stamps, the video manager's and the set's information files by name, size and SHA-256, its streams with their languages, what ffmpeg's DVD reader makes of its subtitles and chapters, its chapters and a time limit), each value checked by both sides, a part's name only a title VOB's, an information file's only the manager's or the set's. The worker SHALL prove the volume again and that it is mounted read-write, open the disc folder beneath it without following a link, take each part only with the stamp the daemon recorded, give ffmpeg's DVD reader only the information files whose SHA-256 is the plan's and the parts it opened (never the disc folder by name), make the output exclusively in the work area, and report the output's name, its size, its digests (samples, and the whole file's SHA-256) and what it measured of it (how it was made, how ffmpeg's runs ended, the file's length, streams, languages and chapters, and its full decode, with how many lines of what the decode said were the null muxer's about a timestamp equal to the one before or one step before it (`equal_dts`, both kinds in one count) and how many bytes the rest took, both only when there were such lines, which the daemon SHALL hold to what the bytes and the text can be); never a verdict. The daemon SHALL take none of it until it has bound the file it reads in the work area, by the name it gave, to those digests, SHALL measure the file itself, and SHALL judge the checks itself. A failure of ffmpeg to assemble the title SHALL be reported as a measurement, and no crash of a tool on a disc folder SHALL pause the worker. An output that the daemon does not take SHALL be removed by the worker. The kind SHALL be added without a new protocol version: a worker that does not list it in its claims is never given one, and the daemon SHALL write down the kinds of each worker's last claim so that an import counts only workers that would take it.

#### Scenario: Assembled on a worker
- **WHEN** a worker that proved the download's disk claims a DVD title
- **THEN** it assembles and measures it and reports it with its digests; the daemon binds the file to them, measures it, judges the checks, and imports the file when they pass

#### Scenario: Claimed again
- **WHEN** a worker died with a DVD title and the job is claimed again
- **THEN** the description names another output, so that the one left behind is not in the way

#### Scenario: A part that changed
- **WHEN** a VOB part's size, inode or time is not what the plan recorded
- **THEN** the worker assembles nothing and fails the job saying which part changed

#### Scenario: A count that does not fit
- **WHEN** a worker reports that its decode said 4 lines about equal timestamps in 384 bytes (shorter than such a line can be), or 2 (longer than such a line can be), or a count in standard error as long as Axis keeps, or a count with nothing else said whose text does not begin as such a line
- **THEN** the daemon refuses the result

#### Scenario: Lines one step back in the count
- **WHEN** a worker reports a decode that said three lines about a timestamp equal to the one before and one about a timestamp one step before it, with a count of 4 and nothing else
- **THEN** the daemon takes the count, and check 3 counts four such lines against its bound

#### Scenario: A daemon of an earlier release
- **WHEN** a worker reports a decode's count to a daemon of an earlier release, which refuses the result
- **THEN** the worker's log says that the daemon may be of an earlier release and is to be updated first, and the title fails at the daemon as an unreported job does

#### Scenario: A worker that does not know the kind
- **WHEN** a worker of an earlier release is the only one that proved the download's disk
- **THEN** it is never given a DVD title, and the import says at once which disk to mount (or offers this server) instead of waiting for it
