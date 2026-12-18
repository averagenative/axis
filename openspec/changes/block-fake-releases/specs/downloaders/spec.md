## ADDED Requirements

### Requirement: The Downloads page says that a download was a fake release
A download under "Finished lately" whose latest import ended as a fake release (its download held a program) SHALL show that import's words in place of where the download was or why it ended, for every reader, read with the rest of the list in one statement. A later import of the download that ended otherwise SHALL show what it would show without one.

#### Scenario: Removed as a fake
- **WHEN** a viewer opens Downloads after Axis removed a download of Marrowfield Lanterns (2011) whose import found `Codec/Install.Player.exe` in it
- **THEN** its line reads "Fake release: the download held a program (Codec/Install.Player.exe)." and not "Removed from the client by Axis."

#### Scenario: Not a fake
- **WHEN** the download's latest import ended otherwise
- **THEN** its line says what it said before
