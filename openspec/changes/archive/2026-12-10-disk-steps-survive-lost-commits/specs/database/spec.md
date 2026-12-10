## ADDED Requirements

### Requirement: A record whose answer was lost is read before it is made again
The database layer SHALL make the record of a step already taken outside the database (a file settled, renamed, moved or removed) in a transaction, run again after a deadlock, a serialization failure or a lock not had in time. When the answer to it was lost (the connection lost, or no answer in time), the layer SHALL NOT take it for failed: it SHALL read, on another connection, what became of the record's transaction. Committed, and the record found, it SHALL take it for made; aborted, or lost before its COMMIT was sent, it SHALL make it once more; still in progress once the answer grace has passed, or not known, it SHALL neither take it for made nor make it again. Such a record SHALL be the same made twice as made once. When it is still not made, or cannot be known, the layer SHALL report the failure, and the step's own recovery SHALL finish it later.

#### Scenario: A COMMIT answered and the answer lost
- **WHEN** the server commits a record and its connection is lost before the answer is read
- **THEN** the record is read on another connection, taken for made, and not made again

#### Scenario: The connection lost before the COMMIT
- **WHEN** the connection under a record is lost before its COMMIT is sent
- **THEN** its transaction is found not committed, and the record is made once more and is there once

#### Scenario: A COMMIT given up while the server holds it
- **WHEN** the client gives up a record's COMMIT at its deadline and the server has not ended the transaction
- **THEN** once the answer grace has passed, the record is neither taken for made nor made again, and the failure is reported as a timeout

#### Scenario: Committed while it is looked at
- **WHEN** the server commits a record whose COMMIT the client gave up, while its transaction is looked at
- **THEN** the record is taken for made, and not made again

#### Scenario: A deadlock
- **WHEN** a record is ended by the server as a deadlock
- **THEN** it is made again, and nothing is read

#### Scenario: Lost each time
- **WHEN** the connection is lost before the COMMIT of a record and again before the COMMIT of its second making
- **THEN** the record is not there, and the failure is reported as a lost connection

### Requirement: A session lock never stays with a pooled connection
A session-level lock (one that outlives its transaction) taken on a pooled connection SHALL be let go of before the connection goes back to the pool. When letting go of it fails for any reason (the unlock refused, its answer lost, or the session holding no such lock), the connection SHALL be closed instead of going back to the pool, so that the lock ends with its session. A connection released while it still holds a lock noted as taken SHALL be closed too, with a warning. This SHALL hold for every session-level lock the daemon takes on a pooled connection: the scan's volume lock, exclusive and shared, the probe's volume lock, the claim on a step of "Delete this download" and the lock on placing an approved request.

#### Scenario: Let go of
- **WHEN** a session lock taken on a pooled connection is let go of
- **THEN** the connection goes back to the pool, and is the next one handed out

#### Scenario: The unlock refused
- **WHEN** the unlock of a session lock fails while its connection stays open
- **THEN** the connection is closed on release, no session holds the lock afterwards, and the next connection handed out is a new one

#### Scenario: The unlock's answer lost
- **WHEN** the connection under the unlock of a session lock is lost
- **THEN** no session holds the lock afterwards

#### Scenario: Released holding a lock
- **WHEN** a connection is released while a session lock noted on it was never let go of
- **THEN** it is closed, a warning says so, and no session holds the lock afterwards

#### Scenario: A scan whose unlock fails
- **WHEN** a scan of a volume ends and the unlock of its volume lock is refused
- **THEN** no session holds the volume's lock afterwards, and the next scan of the volume runs

#### Scenario: A placing whose COMMIT is refused
- **WHEN** the transaction that takes the lock on placing a title fails at its COMMIT after the lock was taken, its connection still open
- **THEN** the lock is let go of before the connection goes back to the pool
