## ADDED Requirements

### Requirement: The result of an encode that would not have been smaller
A worker SHALL report an encode it stopped because its output would not have been smaller than the file as its own result, `{"output": name, "not_smaller": {"read": n, "written": n}}`, with what it had read of the source and written, and SHALL remove the output. The form SHALL be written only for such an encode, so that every other result reads as before. The daemon SHALL refuse it as malformed when what was written is 0 or more than the file's size, when what was read is negative or more than what was written, when a member is missing or not its own, or when the output is below the file's size and the early rule does not hold.

#### Scenario: Written and read back
- **WHEN** a worker reports such a result
- **THEN** the daemon reads what was read and written, and an ordinary result says nothing of it

#### Scenario: Not of the right form
- **WHEN** such a result says more read than written, nothing written, a size beside it, a member it does not have, no output, or a plain true
- **THEN** it is refused

### Requirement: Not smaller with an earlier daemon
A worker whose result of an encode stopped as not smaller is refused as malformed by the daemon SHALL report the failure that workers of earlier releases reported for it instead, once, so that the conversion fails as it did then and does not wait for its lease. A worker of an earlier release with this daemon SHALL be served as before.

#### Scenario: An earlier daemon
- **WHEN** the daemon refuses the not-smaller result
- **THEN** the worker reports the failure "the encoder was stopped: its output would have been larger than the source", the conversion fails with it after one attempt, and the file is not remembered
