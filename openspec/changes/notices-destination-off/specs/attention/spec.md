## ADDED Requirements

### Requirement: A destination of notices can be switched off without removing it
Each destination on the Notices page SHALL have an on and an off state, which an administrator SHALL change with the buttons **Switch off** and **Switch on** on its line, each a post with the session's token. Nobody else SHALL change it. While a destination is off, Axis SHALL send nothing to it and SHALL hold nothing back for it, and what the grouping held for it SHALL be dropped; when it is switched on again it SHALL get only what happens from then on, and the page SHALL say so. A test that names the destination SHALL still be sent, and its answer SHALL say that the destination is off; a test to every destination SHALL leave it out and say so. In place of what it last answered, its line SHALL say "Off since <time>, by <who>". Each switch SHALL write a line in the audit log. The destination's settings SHALL not change, and removing it, or adding one in its place, SHALL leave the place on.

#### Scenario: Off, one destination of two
- **WHEN** a destination is switched off, and an event that both choose happens
- **THEN** the other destination is sent it, the one that is off is sent nothing, and the event is done

#### Scenario: On again
- **WHEN** a destination that was off is switched on, after an event that it was not sent
- **THEN** it is not sent that event, and it is sent the next one

#### Scenario: A test to one that is off
- **WHEN** an administrator chooses **Send a test** on the line of a destination that is off
- **THEN** the test is sent, and the answer says that the destination is off

#### Scenario: Not an administrator, or no token
- **WHEN** a person who is not an administrator, or a post without the session's token, asks to switch a destination off or on
- **THEN** it is refused and nothing changes

#### Scenario: Removed while off
- **WHEN** a destination that is off is removed, and a new one is added in its place
- **THEN** the new one is on
