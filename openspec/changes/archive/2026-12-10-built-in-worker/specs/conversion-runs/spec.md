## MODIFIED Requirements

### Requirement: The run waits by itself
A running run SHALL ask for nothing and SHALL say why while conversion work is held after the daemon started, while storage is read-only, while no suitable worker is connected (heard from in the last minute, not paused, not revoked, of the daemon's protocol, with a volume proved), and outside its hours; it SHALL go on by itself when the condition clears. When it waits for a worker, it SHALL also say why this server's own worker is not taking work: off by `convert.on_this_server` (or by the deployment), off because `convert.checks_where` is `worker_only`, paused after an encoder crash, starting, waiting to start again, or unable to start and why. It SHALL never have this server convert or check in a worker's place other than through this server's own worker. The files of a run in flight SHALL be recorded as they end while it waits.

#### Scenario: No worker, no request
- **WHEN** no worker is connected, or the one connected is paused
- **THEN** the run asks for nothing and says that it waits for a worker, and asks once one is connected

#### Scenario: This server's own worker is off
- **WHEN** no worker is connected and `convert.on_this_server` is off
- **THEN** the run says that it waits for a worker and that this server's own worker is off by that setting

#### Scenario: This server's own worker is paused
- **WHEN** no other worker is connected and this server's own worker is paused after an encoder crash
- **THEN** the run says that this server's own worker is paused and that it is resumed on the Conversion workers page

#### Scenario: Read-only storage holds the run, by itself
- **WHEN** storage is read-only
- **THEN** the run waits and says so, and asks once it is not

#### Scenario: A restart holds the run
- **WHEN** the daemon starts again with a file of a running run in flight and conversion work held
- **THEN** the run asks for nothing and says why, records the file in flight when it ends, and goes on once a person resumes conversion work
