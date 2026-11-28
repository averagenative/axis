## MODIFIED Requirements

### Requirement: The run pauses itself for a person
A running run SHALL pause itself, saying why, when the encoder of a worker crashed on one of its files (the worker paused itself), when the player check stops letting a replacement through for a library (the verdict is no longer safe, or no longer unknown with an administrator's acceptance in force) or the revision cannot replace any more, and, with trials, when the revision was proven meanwhile; the file it was asking for SHALL stay in the list. A run paused for the verdict SHALL say where the verdict and its acceptance are (Player compatibility, Playback verdicts).

#### Scenario: An encoder crash pauses the run
- **WHEN** a worker paused itself after its encoder crashed on a file of the run
- **THEN** the run pauses, naming the worker, the file and what the worker said, and asks for nothing more

#### Scenario: The player check stops saying safe
- **WHEN** a run replacing originals asks for a file of a library whose verdict is no longer safe
- **THEN** the request is refused by that gate, the run pauses with the gate's words, and the file waits in the list

#### Scenario: Replacing while the unknown verdict is accepted
- **WHEN** a run replacing originals asks for a file of a library whose verdict is unknown and accepted
- **THEN** the replacement is asked for and records who accepted the verdict

#### Scenario: The acceptance is withdrawn, or the verdict turns risky
- **WHEN** the acceptance is withdrawn, or the verdict becomes risky with the acceptance still stored, while a run replaces originals
- **THEN** its next request is refused by that gate, the run pauses with the gate's words and a link to Player compatibility, Playback verdicts, and the file waits in the list
