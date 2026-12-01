## ADDED Requirements

### Requirement: This server's own worker cannot run
While this server's own worker should run and cannot (its program is not installed beside the daemon or cannot be run, the daemon's listener cannot be reached over loopback, or it exited 3 times in a row without registering), a notice under "Worth a look" SHALL say so with the reason and link to the Conversion workers page. It SHALL end when the worker registers, or when it should no longer run. The notice that a worker was not heard from SHALL NOT count this server's own worker.

#### Scenario: The program is missing
- **WHEN** `axis-worker` is not beside `axisd` and `convert.on_this_server` is on
- **THEN** a notice says that this server's own worker cannot run because the program is missing, and links to the Conversion workers page

#### Scenario: Turned off
- **WHEN** that setting is then turned off
- **THEN** the notice ends, and no notice says that a worker was not heard from
