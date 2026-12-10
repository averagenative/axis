# database Specification

## Purpose
How Axis reaches PostgreSQL: the connection pool, query safety, recovery from dropped connections, and the rules for schema migrations.
## Requirements
### Requirement: Connection pool
The database layer SHALL provide a pool with a fixed number of connections, and a caller that requests a connection when none is free SHALL wait until one is released or a timeout expires.

#### Scenario: Connections are reused
- **WHEN** a caller acquires a connection, releases it, and acquires again
- **THEN** no new server connection is opened for the second acquire

#### Scenario: Waiter is served on release
- **WHEN** all connections are in use and another caller is waiting
- **THEN** the waiting caller receives a connection as soon as one is released

#### Scenario: Acquire times out
- **WHEN** all connections remain in use for longer than the acquire timeout
- **THEN** the waiting caller receives an error and no connection

#### Scenario: Unreachable database is reported
- **WHEN** the pool is created with a URL for a server that is not accepting connections
- **THEN** creation fails with an error that does not contain the password

### Requirement: Parameterised queries
The database layer SHALL send query parameters separately from the SQL text, so that a parameter value can never change the structure of a statement.

#### Scenario: Hostile parameter is stored verbatim
- **WHEN** a value containing quotes, semicolons and SQL keywords is passed as a parameter to an insert
- **THEN** the stored value equals the input exactly and no other statement runs

#### Scenario: NULL parameters and results
- **WHEN** a NULL parameter is inserted and read back
- **THEN** the result reports the field as NULL, distinct from an empty string

### Requirement: Transactions
The database layer SHALL provide transactions that either commit all their statements or none.

#### Scenario: Rollback discards changes
- **WHEN** a transaction inserts a row and is rolled back
- **THEN** the row is not present afterwards

#### Scenario: Released connection never carries an open transaction
- **WHEN** a connection is released while a transaction is open
- **THEN** the transaction is rolled back before the connection can be acquired again

### Requirement: Recovery from a dropped connection
The database layer SHALL recover when the server closes a pooled connection, without restarting the daemon.

#### Scenario: Connection killed while idle
- **WHEN** the server terminates an idle pooled connection and a caller then acquires it
- **THEN** the caller's query succeeds on a re-established connection

#### Scenario: Connection killed mid-query
- **WHEN** the server terminates a connection while a query is running on it
- **THEN** that query returns an error, and the next acquire yields a working connection

### Requirement: Ordered, atomic migrations
The migration runner SHALL apply pending migrations in ascending version order, each atomically together with its bookkeeping record.

#### Scenario: Empty database is brought up to date
- **WHEN** the runner runs against an empty database
- **THEN** every compiled-in migration is applied in order and recorded with its version, name and checksum

#### Scenario: Running again changes nothing
- **WHEN** the runner runs against an up-to-date database
- **THEN** no migration is applied and it reports success

#### Scenario: Failing migration leaves no trace
- **WHEN** a migration fails part-way through
- **THEN** none of its statements take effect, it is not recorded, earlier migrations remain applied, and the runner reports an error naming the migration

### Requirement: Concurrent migration safety
The migration runner SHALL ensure that when two processes start against the same database, each migration is applied exactly once.

#### Scenario: Two runners at once
- **WHEN** two runners start at the same time against an empty database
- **THEN** both report success and each migration is recorded exactly once

### Requirement: Schema history is verified
The migration runner SHALL refuse to proceed when the database's recorded history is inconsistent with the migrations compiled into the binary.

#### Scenario: Applied migration was edited
- **WHEN** a recorded migration's checksum differs from the compiled-in migration of the same version
- **THEN** the runner applies nothing and reports an error naming that migration

#### Scenario: Database is newer than the binary
- **WHEN** the database records a migration version the binary does not contain
- **THEN** the runner applies nothing and reports that the database was written by a newer version

### Requirement: Minimum server version
The database layer SHALL refuse to use a PostgreSQL server older than version 15.

#### Scenario: Old server
- **WHEN** the server reports a version below 15
- **THEN** pool creation fails with an error stating the found and required versions

### Requirement: One daemon per database
Only one daemon SHALL serve a database at a time. A daemon SHALL hold the database with a session advisory lock on a connection of its own, taken after connecting and before applying any migration, and held for its life; the lock's session SHALL carry a name that says which daemon holds it (instance, version, process and host). A daemon that finds the lock held SHALL serve only the probes, SHALL answer `/readyz` and `/healthz` with 503 and the status `held by another daemon` and every other path with 503, SHALL apply no migration and run no job, SHALL log who holds the lock (the holding session's name, address and connection time, where the server gives them), and SHALL take the database once the lock is free, within `database.wait`. With `database.wait` 0 it SHALL exit at once with a non-zero status and a message naming the holder.

#### Scenario: A second daemon starts
- **WHEN** a daemon starts against a database that another running daemon holds
- **THEN** it is alive, `/readyz` answers 503 with `{"status":"held by another daemon"}`, every other path answers 503, its log names the running daemon's process, and it applies no migration and claims no job

#### Scenario: The first daemon stops
- **WHEN** the daemon that holds the database stops while a second one waits
- **THEN** the second takes the lock within a few seconds, serves, becomes ready and runs jobs

#### Scenario: No wait
- **WHEN** a second daemon starts with `database.wait` 0
- **THEN** it exits at once with a non-zero status and a message naming the daemon that holds the database

### Requirement: A daemon that loses its lock stops working
A daemon SHALL watch its lock's connection and send a check every 5 seconds, counted from the previous check's sending, asking whether the session behind the connection (by its process id and start) still holds the lock. A check that is not answered SHALL NOT by itself count as a loss: the connection SHALL stay open, and the daemon SHALL ask on another connection. The daemon SHALL count the lock as lost when the session ends, when a question is answered no, or when no question sent in the last 20 seconds has been answered yes. A daemon whose lock is lost SHALL at once stop starting work: every path but the probes and the metrics SHALL answer 503, `/readyz` SHALL answer 503 with the status `database lock lost`, no job SHALL be claimed, no lease renewed and no schedule fired, and every running job handler SHALL be told to stop as for a shutdown, so that a handler that stops hands its job back. A handler that has not returned 25 seconds after the loss SHALL get the process ended at once with status 3. The daemon SHALL then take the lock again: held again, it SHALL resume without a restart; held by another session, it SHALL stop with status 1; held by an earlier session of its own, it SHALL try again.

#### Scenario: The lock's connection is lost
- **WHEN** the session holding a running daemon's lock is ended, and new connections are refused for a while
- **THEN** the daemon answers `/readyz` with `{"status":"database lock lost"}`, serves no page and claims no job, and once it holds the lock again it is ready and runs jobs, without a restart

#### Scenario: The lock is taken by another while it is lost
- **WHEN** another session takes the lock between the loss and the daemon's attempt to take it again
- **THEN** the daemon stops with status 1, saying which session took it, and a daemon that was waiting takes over once that session lets go

#### Scenario: A handler that does not stop
- **WHEN** a job handler is still running 25 seconds after the daemon's lock was lost
- **THEN** the process ends with status 3, and the lock is not taken again by it

#### Scenario: A slow server
- **WHEN** the lock's connection does not answer for several seconds, and another connection confirms that the lock's session still holds the lock
- **THEN** the lock is not counted as lost, and the daemon goes on serving and running jobs

#### Scenario: Silence that lasts
- **WHEN** neither the lock's connection nor any new connection gets an answer
- **THEN** the lock is counted as lost no later than 20 seconds after the last question that was answered yes was sent, and taken again once the server answers

#### Scenario: An earlier session of its own
- **WHEN** the daemon takes its lock again and a session of its own name still holds it after the earlier one was ended
- **THEN** the daemon tries again later and does not stop as if another daemon held the lock

### Requirement: The database check reports a step made by hand left unfinished
`axisd --check-database` SHALL also report, as `step-unfinished`, each record of intent of a file renamed to match its link, and each removed duplicate marked as being put back, begun more than two hours before and never finished, naming the file and where it is. A file in the recycle folder of a duplicate being put back SHALL be accounted for by its row, not reported as a file that no record names.

#### Scenario: A rename and a put back left unfinished
- **WHEN** a record of intent of a rename is a day old, another a moment old, and a duplicate has been marked as being put back for a day, its file still in the recycle folder
- **THEN** the day-old rename and the put back are `step-unfinished` findings, the one a moment old is not, and the file in the recycle folder is not reported

### Requirement: The database and the disks are checked on request, read only
`axisd --check-database` SHALL read the database the configuration names, and the disks of its volumes, and SHALL report, one sentence each: a job running whose lease ran out more than 10 minutes ago (`job-without-holder`); a job queued or running whose payload names a record that is gone (`job-for-nothing`); a file in a volume's recycle folder that no record of a retired file being moved or kept names with its inode (`recycle-file-unrecorded`); a temporary file (`.axis-partial-N`) in a library folder that no open import and no conversion being placed records (`partial-file-unrecorded`); a record of a retired file kept in the recycle folder whose place holds nothing or another file (`recycle-row-without-file`); a folder of the library index whose parent row is gone (`folder-without-parent`); a file unlinked by hand from a movie or a series that no longer exists (`unlink-without-title`); a volume added without a marker that still has none, or whose directory has files and no marker (`volume-without-marker`); and a volume whose directory has a marker that is not valid, or another volume's (`volume-marker-not-its-own`). It SHALL change nothing in the database or on a disk and SHALL repair nothing. Every statement SHALL run in a read-only transaction of its own with a lock timeout of 2 s and a statement timeout of 30 s; it SHALL take no lock of the daemon's, listen on nothing and apply no migration, so that it runs beside a daemon that serves. A disk SHALL be read through descriptors only, without following a symbolic link, without entering another filesystem, and only when the marker at the volume's path is its own; downloads folders SHALL NOT be walked. The disks SHALL be read before the records, and a file no record names, or a record whose file was not seen, SHALL be looked at again on the disk after the records were read and reported only when it is still so. Each kind SHALL list at most 100 findings and count the rest; one volume's look SHALL read at most 2,000,000 directory entries and end within 5 minutes, a disk that does not answer costing that disk alone; the report SHALL say what was not looked at, or not wholly, and why. The report SHALL go to standard output. The exit status SHALL be 0 when everything was looked at and nothing found, 1 when something was found, and 2 when the check could not be made (no database, a server that cannot be reached, a schema at another version than this build's, which is not judged) or a part of it could not and nothing was found in the rest.

#### Scenario: Records and disks that agree
- **WHEN** a volume carries its marker, its recycle folder holds one file that a kept record names with its inode, a library folder holds the temporary file of a running import's file, a downloads folder holds a name like a temporary file, and a running job's lease ran out a minute ago
- **THEN** nothing is found, the exit status is 0, no statement but reads in read-only transactions was sent, and nothing on the disk changed

#### Scenario: A job nobody holds
- **WHEN** a job has been running for four hours and its lease ran out three hours ago
- **THEN** `job-without-holder` names the job, its kind, how long ago its lease ran out and the daemon that last held it, and the exit status is 1

#### Scenario: A job for a record that is gone
- **WHEN** a queued import job names an import that does not exist, a queued YouTube job names a video that is not listed, and a finished job names an import that does not exist
- **THEN** `job-for-nothing` names the two queued jobs and what each names, and not the finished one

#### Scenario: A file in the recycle folder that no record names
- **WHEN** the recycle folder holds a file no record names, and a file whose place a kept record names with another inode
- **THEN** `recycle-file-unrecorded` names both, with their size, and says of the second what the record says; `recycle-row-without-file` names the record, whose place holds another file

#### Scenario: A temporary file nothing will remove
- **WHEN** a library folder holds `.axis-partial-77`, which nothing names, and the temporary file of an import that is imported, and a folder `.axis-work` below the library folder holds a temporary name
- **THEN** `partial-file-unrecorded` names the first two, the second with the import that named it, and the folder of Axis's is not walked

#### Scenario: A kept record whose file is gone
- **WHEN** a kept record names a place in the recycle folder that holds nothing, and a removed record names another
- **THEN** `recycle-row-without-file` names the kept record with the time it is kept until, and not the removed one

#### Scenario: Rows that point at nothing
- **WHEN** a folder of the index names a parent row that is gone, and a file was unlinked by hand from a movie and another from a series, neither of which exists
- **THEN** `folder-without-parent` names the folder and the row it names, and `unlink-without-title` names both files and their titles' ids

#### Scenario: Volumes without their marker
- **WHEN** one volume's directory has files and no marker, one was added without a marker from a disk mounted read-only, one's directory carries another volume's marker, and one's marker was edited
- **THEN** the first two are `volume-without-marker` (the second with what the last attempt to write its marker said), the other two `volume-marker-not-its-own` (with the other volume's name), and no folder of theirs is walked

#### Scenario: Disks that are away
- **WHEN** one volume's path does not exist and another's is an empty directory
- **THEN** both are said not looked at, nothing is found, and the exit status is 2

#### Scenario: Bounds
- **WHEN** five folders of the index name parents that are gone and the check lists three of a kind, or a volume's look meets its bound of entries
- **THEN** three are listed and "and 2 more of this kind, not listed" is said, or the look says it stopped at its bound and the exit status is 2 when nothing was found

#### Scenario: Beside a session that holds a lock
- **WHEN** another session holds an ACCESS EXCLUSIVE lock on the job table while the check runs
- **THEN** each reading of the jobs gives up after about 2 s and is said not read, and the rest is checked

#### Scenario: Another schema version
- **WHEN** the database records a migration this build does not have, or none
- **THEN** the check says it could not be made and why, judges nothing, and the exit status is 2

### Requirement: The Database page says how the database is doing
An administrator's page **Database** (`/admin/database`), listed under System, SHALL read when it is opened, in one statement bounded on the client side at 5 s in all, and SHALL show: the database's health as "Answering", "Refused" (the server turned the connection away or ended it), "No answer" (nothing came back in time), "Disk full" (a statement or a connection was refused because the server's disk is full, within the last 15 minutes, whatever the server answers now) or "Failed" (another error), each with what the server said and what to do; the server's version, the database's name and size, whether data checksums are on and the damaged pages they found, the schema version against this build's, and what the schema check at start found, with a link to **Database schema**; the pool's size, the connections in use, idle and waited for, the waits that ran out, and its timeouts, read without the database; and the database's longest open transaction of another session: its session, its program, how long it has been open, its state and what it waits on, never the text of its statement. The page SHALL answer within its bound whatever the database does, and SHALL be refused to anyone who is not an administrator.

#### Scenario: A database that answers
- **WHEN** an administrator opens the page while another connection of Axis's has a transaction open
- **THEN** the health is "Answering", the server, the schema version "as this version of Axis expects" and the schema check's outcome with its link are shown, the pool's figures are shown, and the open transaction is shown as Axis's

#### Scenario: A full disk
- **WHEN** the server refused a statement with SQLSTATE 53100 and still answers the page's statement
- **THEN** the health is "Disk full", with what the server said, when, how many such refusals there were since Axis started, that it still answers reads, and to give the database's volume more room

#### Scenario: A server that refuses
- **WHEN** nothing listens at the database's address any more
- **THEN** the health is "Refused" with the reason, the server and the transaction are "Not read", the pool's figures are shown, and no password is in the page

#### Scenario: A server that says nothing
- **WHEN** every connection to the database goes silent
- **THEN** the page answers within its bound, and the health is "No answer"

#### Scenario: Not an administrator
- **WHEN** a user who is not an administrator opens the page, or looks at the navigation
- **THEN** the page is refused with 403 and the navigation does not list it

### Requirement: A database's trouble is told as refused, no answer or disk full
The database layer SHALL tell, of an error it gives, whether the server turned the connection away or ended it, nothing came back in time, the server's disk is full (SQLSTATE 53100, or "No space left on device" in what the server or the system said), or it is another error; and the pool SHALL count the statements and the connections the server refused because its disk is full, and keep the time and the message, without the password, of the last of them.

#### Scenario: The kinds of error
- **WHEN** a connection is refused, a connection attempt runs out of time, a statement passes the client deadline, a connection is given up by the system, a statement is refused with SQLSTATE 53100, a connection is refused for want of room, or a statement names a table that does not exist
- **THEN** each is told as refused, no answer, no answer, no answer, disk full, disk full and another error, in that order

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

### Requirement: The schema is checked at start
After the migrations, the daemon SHALL compare its database's schema with what the migrations make, and SHALL log, at warning level, one line for each object of Axis's that is missing or differs, saying what is missing or how it differs, and one line that counts them. The comparison SHALL cover tables; columns (type, whether NULL is allowed, default, identity, generation expression, collation); primary key, unique, check, exclusion and foreign key constraints (columns, what a foreign key references, its ON UPDATE and ON DELETE actions, whether it is valid); indexes (columns, uniqueness, condition, whether valid); triggers (when they fire, on what, the function, whether enabled); functions (arguments, result, language, body); views (their columns and the columns they read); enumerated types; sequences; and extensions. What the migrations make SHALL be known from a manifest generated from the migrations by the statement the check runs, and a test SHALL fail when the manifest in the tree is not that reading. The check SHALL read only the schema the daemon works in, SHALL compare facts that read the same on every supported PostgreSQL major version, SHALL run in one read-only statement, and SHALL give up after a short lock wait rather than wait behind another session's lock; a check that cannot be made SHALL be logged and SHALL hold nothing back. While a difference is found and the check is strict (the default), the daemon SHALL serve and run its jobs and SHALL NOT report ready (see the deployment capability). `[database] schema_check = warn` (or `AXIS_DATABASE_SCHEMA_CHECK=warn`) SHALL make the differences warnings only.

An object Axis does not make SHALL be logged at info level and left alone when it cannot refuse or change what Axis writes: a table, a view, a function, a type, a sequence or an extension of the administrator's, a non-unique index, or a column on a table of Axis's that allows NULL or has a default; what is on a table Axis does not make SHALL be said with that table. A unique index, a constraint or a trigger added to a table of Axis's, and a NOT NULL column without a default added there, SHALL count as differences.

#### Scenario: A database as the migrations make it
- **WHEN** the daemon starts on a database that the migrations made and nobody changed
- **THEN** the check finds no difference, logs one line saying so with the number of objects checked and the time it took, and the daemon becomes ready

#### Scenario: An index dropped
- **WHEN** an index that a migration made was dropped outside Axis
- **THEN** the log has the line "schema check: the index movie_search_movie of table movie_search is missing" and the summary line, and the daemon does not report ready

#### Scenario: A column, a key, a trigger or a check changed
- **WHEN** a column's type was changed, a NOT NULL dropped, a default dropped, a foreign key's ON DELETE changed, a trigger dropped or disabled, a check constraint altered, a function's body replaced, a table or a column dropped, a value added to an enumerated type, a unique constraint made to treat NULLs alike, a view made to read other columns, or an index left invalid
- **THEN** exactly one difference is reported, which names the object and, for a change, each property that differs with what the migrations make and what the database has

#### Scenario: The administrator's own objects
- **WHEN** the administrator added a table with its own key, index and trigger, a plain index and a nullable column to a table of Axis's, a view, a function, and a schema of their own with a table of the same name as one of Axis's
- **THEN** no difference is reported, each addition but the other schema's is noted once at info level, and the daemon reports ready

#### Scenario: What can refuse Axis's writes
- **WHEN** the administrator added a unique index, a check constraint, a trigger and a NOT NULL column without a default to a table of Axis's
- **THEN** each is a difference, and the daemon does not report ready

#### Scenario: Set to warn
- **WHEN** an index was dropped and the check is set to warn
- **THEN** the difference is logged, the summary line says the daemon reports ready all the same, and it does

#### Scenario: Another session holds a lock
- **WHEN** another session holds an ACCESS EXCLUSIVE lock on a table of Axis's while the check runs
- **THEN** the check gives up after about two seconds, logs that it was not made, and holds nothing back

#### Scenario: The manifest is stale
- **WHEN** a migration is added and the manifest is not generated again
- **THEN** the manifest's test fails, says what differs, and names `make schema-manifest`

### Requirement: Foreign keys that deletes follow have an index
Every foreign key whose parent rows are deleted, or whose referencing table grows with the library or its history, SHALL have an index whose leading columns are the key's (a partial index whose only condition is that one of them is not NULL serves). A test SHALL fail when a foreign key has no such index and is not on its list of exemptions, each entry of which gives its reason (the parent's rows are never deleted, the referencing table stays small, or another index's leading columns serve the look-up), and when an entry of the list names a key that is gone or has an index.

#### Scenario: A new key without an index
- **WHEN** a migration adds a foreign key with ON DELETE CASCADE and no index on its column
- **THEN** the test fails and names the key

#### Scenario: A partial index
- **WHEN** the key's column has an index whose condition is that the column is not NULL
- **THEN** the key counts as served; with an index on any other condition it does not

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

