## ADDED Requirements

### Requirement: One lock order
A transaction that locks a job's row and a row of a module's own SHALL lock the job's row first. A module that knows the job only from its own row SHALL read the job's id without a lock, lock the job, then lock its own row, and SHALL run the work again when the job named there changed meanwhile.

#### Scenario: A cancel during a worker's report
- **WHEN** a worker's report has locked its job and a person cancels the job's conversion at that moment
- **THEN** the cancel waits for the job before it locks the conversion, the report records its result and commits, and the cancel then finds the conversion past encoding and is refused, with no deadlock
