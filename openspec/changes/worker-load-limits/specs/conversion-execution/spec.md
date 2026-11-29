## MODIFIED Requirements

### Requirement: A plan judged by what it was made from
When a worker takes the encode, the daemon SHALL record what the plan it gives was made from besides the file and the revision: the worker's measured encoders, the software preset, the threads and the encoder it chose. Check 3 SHALL make the plan again from those, trying the recorded encoder's family first, so that a setting (the order of encoder families among them) or a worker's measurement changed between the encode and the checks makes no difference. When the plan still cannot be made as it was given (Axis itself changed meanwhile), the converted file SHALL NOT be judged: the conversion SHALL end saying so, with no check failed, its output removed and the original unchanged; it SHALL count neither as a passed trial nor as a trial rejected by a check of the converted file, and asking for it again SHALL be allowed.

#### Scenario: A setting changed during a trial
- **WHEN** an administrator changes the software preset while a trial waits for its checks
- **THEN** the trial is judged against the plan it was made with, and passes

#### Scenario: The order of encoder families changed during a trial
- **WHEN** a trial was handed out with VA-API first and the order of encoder families is emptied while it waits for its checks
- **THEN** the plan made again for check 3 uses the VA-API encoder it was given, and is the plan the worker was given

#### Scenario: The worker's encoders measured again during a trial
- **WHEN** the worker's measured encoders change while a trial waits for its checks
- **THEN** the trial is judged against the plan it was made with, and passes

#### Scenario: Axis changed between the encode and the checks
- **WHEN** the plan made again from the conversion's records differs from the one the worker was given
- **THEN** the conversion ends "Not judged", saying it is not a rejection by a check; check 3 is recorded as not made; the output is removed and the original unchanged; the revision can still be proven by hand from its trials; and the file can be asked for again

#### Scenario: Handed out before the inputs were recorded
- **WHEN** a conversion handed out before the plan's inputs were recorded waits for its checks and a setting changes meanwhile
- **THEN** the plan is made from the settings and measured encoders of now, and a difference from the plan given ends the conversion "Not judged" as well, never as a rejection by check 3
