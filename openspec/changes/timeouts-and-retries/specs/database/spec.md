## ADDED Requirements

### Requirement: Statement and lock timeouts
Every session of the connection pool SHALL run with a statement timeout and a lock timeout shorter than it, 60 and 15 seconds unless the administrator sets others (`[database] statement_timeout` and `lock_timeout`, or `AXIS_DATABASE_STATEMENT_TIMEOUT` and `AXIS_DATABASE_LOCK_TIMEOUT`, in seconds, 0 for none). The daemon SHALL refuse to start when both are set and the lock timeout is not the shorter. The migration runner SHALL run with neither.

#### Scenario: A lock held too long
- **WHEN** a pooled session waits for a row that another transaction holds for longer than the lock timeout
- **THEN** its statement fails as a lock wait that ran out, after about the lock timeout and long before the statement timeout, and its connection stays usable

#### Scenario: Timeouts set by the administrator
- **WHEN** the daemon is configured with a statement timeout of 120 s and a lock timeout of 20 s
- **THEN** every pooled session runs with those, and a lock timeout of 120 s or more with that statement timeout stops the daemon at start with a message naming both settings

#### Scenario: A migration waits for a backup
- **WHEN** a migration's statement waits for a lock that a running backup holds
- **THEN** it waits, with neither timeout, until the backup lets go

### Requirement: Errors worth running again
The database layer SHALL report a deadlock (SQLSTATE 40P01), a serialization failure (40001) and a lock not had in time (55P03) each with an error of its own, distinct from any other failed statement, and SHALL say that these three, and no other failure, are worth running again.

#### Scenario: A deadlock
- **WHEN** two transactions lock two rows in opposite orders and the server ends one of them
- **THEN** the one ended fails with the deadlock error, which is worth running again

#### Scenario: A serialization failure
- **WHEN** a repeatable-read transaction changes a row that a concurrent transaction changed and committed after it began
- **THEN** it fails with the serialization error, which is worth running again

#### Scenario: Not worth running again
- **WHEN** a statement fails because its connection was lost, because it ran past the statement timeout, or for any other reason
- **THEN** the error is not one worth running again

### Requirement: A bounded retry of work that can meet other work
The database layer SHALL run a piece of work that is safe to run again (changes in the database only, and nothing else) in a transaction, and SHALL run it again in a new transaction when it fails with an error worth running again: at most three times in all, after a short wait drawn at random, and never starting later than 30 seconds after the first attempt. Each new attempt SHALL be logged at debug level; when the attempts run out, one warning SHALL name the operation, at most once a minute for each operation. The daemon SHALL use it for the record of a worker's result and the end of a job a worker holds, the record of an in-process job's result, the cancel of a conversion and of a conversion run, a conversion given back to its run, the record of an import, the decisions on requests, and the deletes of old searches, history and jobs.

#### Scenario: Two transactions meet in a deadlock
- **WHEN** two such pieces of work lock two rows in opposite orders at the same moment
- **THEN** the one the server ends is run again from the start, and both commit, each once

#### Scenario: A lock that stays taken
- **WHEN** a piece of work waits each time for a row that another transaction holds throughout
- **THEN** it is tried three times, it fails with the lock wait error, one warning names the operation, and the same failure again within the minute logs no second warning

#### Scenario: Any other failure
- **WHEN** a piece of work fails with an error not worth running again, such as a unique violation
- **THEN** it is not run again, and its caller gets that error

### Requirement: A server that stops answering
Every pooled connection SHALL ask for TCP keep-alives (the first probe after 30 seconds without traffic, then one every 10 seconds, the connection given up after 3 unanswered) and a TCP user timeout of 60 seconds, unless the database URL sets its own, which it SHALL keep. A statement for which the caller set no deadline SHALL fail with a timeout, and its connection SHALL be closed, once the statement timeout it runs under and 30 seconds more have passed without an answer. The statement timeout followed SHALL be the pool's, or the one the statement's transaction set for itself; a session whose statement timeout is off, or was changed otherwise, SHALL have no such bound.

#### Scenario: The server goes silent
- **WHEN** the connection under a statement passes nothing either way and stays open
- **THEN** the statement fails with a timeout once the statement timeout and the grace have passed, and the next acquire opens a new connection

#### Scenario: A transaction with a longer statement timeout of its own
- **WHEN** a transaction sets its own statement timeout and its server then goes silent
- **THEN** its statement waits for that timeout and the grace, not the pool's

#### Scenario: Keep-alives
- **WHEN** a pooled connection is made over TCP
- **THEN** its socket has keep-alives and the user timeout with the values above, and with a URL that sets its own idle time or user timeout, those
