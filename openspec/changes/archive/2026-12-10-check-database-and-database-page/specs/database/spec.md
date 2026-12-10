## ADDED Requirements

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
