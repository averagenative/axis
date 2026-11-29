## ADDED Requirements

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
