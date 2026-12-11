## ADDED Requirements

### Requirement: A person's dismissal
A failed or cancelled job SHALL be dismissed by a person at most once: the job keeps its state, its key, its earlier runs and when it is removed, and gains who dismissed it and when, in one statement that announces it as a dismissal and not as a change of state. A job that is queued, running or succeeded SHALL NOT be dismissed. The database SHALL refuse who without when, when without who, and a dismissal on a job that is not failed or cancelled, so that a job never leaves those states dismissed; a person's retry SHALL clear the dismissal in the statement that queues the job again.

#### Scenario: Dismissed as it is
- **WHEN** a failed job with a key, a priority and an error is dismissed by "root"
- **THEN** it records "root" and the time, everything else of it is as it was, and one notification of type `dismissed` with its state `failed` is sent

#### Scenario: Once
- **WHEN** the same job is dismissed again by another person
- **THEN** nothing changes and nothing is announced

#### Scenario: Not a failed or cancelled job
- **WHEN** a job that is queued, running or succeeded is to be dismissed
- **THEN** nothing changes

#### Scenario: Retried
- **WHEN** a dismissed job is retried
- **THEN** it is queued again as itself with no dismissal

#### Scenario: The table holds the rule
- **WHEN** a statement would mark a succeeded job dismissed, queue a dismissed job again without clearing it, or clear only who dismissed it
- **THEN** the database refuses it
