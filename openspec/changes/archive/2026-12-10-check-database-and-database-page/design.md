# Design

## 1. `axisd --check-database`

### What it looks for, and what it leaves to others

The roadmap names four groups: orphaned jobs, recycle and partial files that no row records, rows that point at nothing, and volumes without a marker. Each group was read against the code that makes and removes what it names, and a kind was kept only where the daemon itself does not set it right by its next ordinary run. Nine kinds came of it:

| Kind | What | Why nothing else finds it |
| --- | --- | --- |
| `job-without-holder` | a job `running` whose lease ran out more than 10 minutes ago | a daemon's lease sweeper hands such a job back within its 10 s interval; one left 10 minutes means no daemon sweeps (none runs, or its queue is stuck) |
| `job-for-nothing` | a job `queued` or `running` whose payload names an import, a file of the index, a volume, a library folder, a conversion, a conversion run, a movie, a series or a YouTube video that is gone | the handler refuses it only when it runs; a restored or edited database can hold many |
| `recycle-file-unrecorded` | a file in `.axis-recycle` of a volume that no record of a retired file being moved or kept names with its inode (`import_recycle` and `conversion`) | the recycle cleanup removes only what a record names, so such a file stays for ever |
| `partial-file-unrecorded` | an `.axis-partial-N` in a library folder that no open import (`waiting`, `running`, `blocked`) and no conversion being placed records under that name on that volume | an import's or a conversion's next run handles only its own temporary names |
| `recycle-row-without-file` | a record of a retired file `kept` whose place holds nothing, or another inode | the cleanup notices only when the file's time comes, days later |
| `folder-without-parent` | a row of `library_dir` whose `parent_id` names no row | the column has no foreign key, by design (0008); the Library pages cannot reach such a folder from above until a complete scan of its library folder sets the parent links again |
| `unlink-without-title` | a file unlinked by hand from a movie or a series that no longer exists | removing a title deletes its unlinks; one left keeps identification off the file |
| `volume-without-marker` | a volume added without a marker that still has none, or whose directory has files and no marker | the storage check makes the second offline, and says nothing of the first while the disk is read-only |
| `volume-marker-not-its-own` | a marker that is not valid at a volume's path, or another volume's | the storage check makes it a mismatch; the check says whose marker it is |

Left out, each because the daemon already sets it right or says so:

- A conversion `queued` or `encoding` whose job ended or is gone, or `verifying` or `placing` with no finish job: the tidy job reconciles both every 15 minutes.
- A conversion run `listing` whose list job ended: the run's step settles it every minute.
- A library scan `running` whose job ended: the next scan of the volume marks it interrupted, and the pages already read such a scan as not running.
- A job of a kind this build has no handler for: the job queue fails it at every start and logs it.
- An open import whose title is gone: its run blocks it with "There is no such title".
- A file of the work area (`.axis-work`) that no conversion accounts for: the tidy job lists it on the Conversions page and removes it after its grace time.
- Soft references kept as history (the grab and search of an event, the indexer of a candidate, a schedule's last job): pruning their targets is allowed.

### Read only, on both sides

Every statement runs in a transaction of its own, `SET TRANSACTION READ ONLY`, with `SET LOCAL lock_timeout = 2000` and `SET LOCAL statement_timeout = 30000`, and is rolled back. A short transaction holds no snapshot for long, so the check never holds back vacuum while it walks a disk, and a table that another session holds in `ACCESS EXCLUSIVE` costs that reading 2 s and a line under "Not looked at", not a wait. `/db/check/beside-a-lock` holds such a lock on `job` and sees both readings of the jobs given up and the rest checked; `/db/check/clean` records every statement the check sends (the pool's statement observer) and fails on anything but `BEGIN`, `SET TRANSACTION READ ONLY`, `SET LOCAL`, `SELECT`, `WITH` and `ROLLBACK`.

A disk is read with the storage layer's descriptor functions, which are in the worker's core library too and write nothing: the volume's path opened one component at a time without following a link (`axis_storage_fs_open_path()`), its marker read (`axis_volume_marker_read()`), a library folder opened beneath it (`axis_storage_fs_open_beneath()`), and each folder below opened with `O_NOFOLLOW` and `O_NOATIME` where the kernel allows it. A folder on another device is not entered, a symbolic link is not followed, and nothing is opened for writing. Only a volume whose marker is its own is walked: what is at the path of a volume that is away, empty or another disk is not judged. `/db/check/clean` compares a digest of the whole scratch tree (names, kinds, sizes, modes, modification times, contents) before and after.

`AxisStorage` was not used: opening it loads every volume and, when a disk added without a marker is found writable, writes the marker. The check reads a volume's row and its path's marker itself.

### Beside a daemon that serves

The daemon may be making and removing these very files while the check reads. Two rules keep that from becoming a finding:

- **The disk first, the records after.** A recycle record is written before its file is moved there (`moving`), and an import's or a conversion's temporary name is recorded before the file is made. So a file the walk saw has its record by the time the records are read, unless it is not Axis's.
- **A second look.** Whatever the records do not account for (a file no record names, a kept record whose file was not seen) is looked at again on the disk, after the records were read, by its path from the volume's top, and is a finding only when it is still so: the same inode for a file, nothing or another inode for a record. A removal by the cleanup (the file, then its record) or the end of an import (the temporary name renamed, then the import recorded) that happened between the walk and the records is seen as gone.

What is left: a cleanup that records a removal before it removes the file, in the instant between the second look and its own removal, would make one false finding. The cleanup removes the file first.

### Bounds

| Bound | Value | When it is reached |
| --- | --- | --- |
| Findings listed of each kind | 100 | the rest are counted ("and 1,234 more of this kind, not listed") |
| Directory entries read on one volume | 2,000,000 | the walk stops, and "the look stopped after 2000000 entries, its bound" is said; what it found is judged |
| Time of one volume's look | 5 minutes | the walk stops itself at 90 % of it; a disk that does not answer is given up at the whole of it ("did not answer within 300 s") and its helper thread is abandoned (`axis-storage-probe.h`), so one hung disk costs that disk alone |
| Depth below a library folder or the recycle folder | 64 | the deeper folders are not read, and the volume is said not wholly looked at |

The walk reads directory entries (`readdir`, with the type the filesystem gives) and calls `fstatat()` only for an entry whose type is unknown and for the files it reports, so a library is read at the cost of listing its folders. Downloads folders (`media_type = 'downloads'`) are not walked: an import writes its temporary names only into library folders. A recycle record's missing file is judged only when the recycle folder was read whole.

Not measured on a real library. The tests' volumes have a few dozen entries.

### The report and the exit status

One line a finding, under the heading of its group, `kind: sentence.`; then what was not looked at, or not wholly (a volume away, empty, not a directory, unreadable, not answering, stopped at a bound; a reading of the database that failed); then a line with the volumes looked at, the entries read and the time, and the exit status in words. Paths are shown as `axis_library_name_display()` shows them, never as raw bytes.

| Status | When |
| --- | --- |
| 0 | everything was looked at, and nothing found |
| 1 | at least one finding, whatever else |
| 2 | the check could not be made (no database URL, the server cannot be reached, the schema is not at this build's version), or a part of it could not and nothing was found in the rest |

A part not looked at makes 2, not 0, so that a script never takes "a disk was away" for "clean". A volume added without a marker is a finding (1): it is one of the four groups the roadmap names. While a disk is mounted read-only for good, the check therefore never exits 0; the line says why.

A database at another schema version is not judged at all: its rows may follow other rules. The version is asked as `/readyz` asks it (`axis_db_migrate_check_current()`).

### Where it lives

`src/check/`, a directory of its own, in `libaxis.a` with the daemon's code, so that the tests link it. It reads tables of several capabilities (jobs, imports, conversions, the library, storage) and their constants, and belongs to none. `main.c` only reads the configuration (the database URL is needed, as for the daemon), makes a pool of two connections with the configured timeouts, runs it, prints the report and returns its status.

## 2. The Database page

### What it reads

One statement, by `axis_db_pool_query_bounded()` with a bound of 5 s in all (a connection waited for or made, and the answer), on a thread of its own; the page is built on the main loop when it returns:

```sql
SELECT current_setting('server_version'), current_database(), pg_database_size(current_database()),
 current_setting('data_checksums'),
 (SELECT checksum_failures FROM pg_stat_database WHERE datname = current_database()),
 (SELECT coalesce(max(version), 0) FROM axis_schema_migration),
 a.pid, a.application_name, a.state, extract(epoch FROM now() - a.xact_start)::bigint, a.wait
FROM (SELECT 1) one LEFT JOIN LATERAL (... FROM pg_stat_activity WHERE datname = current_database()
  AND xact_start IS NOT NULL AND pid <> pg_backend_pid() ORDER BY xact_start LIMIT 1) a ON true
```

The pool's figures (`axis_db_pool_get_usage()`) and the last refusal for a full disk are read without the database, after the statement, so that what the statement went through counts. The schema check's report is the one kept from the start. The page runs no statement besides, and at most four readings run at once; a fifth page is told to try again.

The longest open transaction is shown by its session, its program ("Axis" for the pool's `application_name`), its state, how long it has been open and what it waits on. Its statement is not shown: it may hold a password (`ALTER ROLE ... PASSWORD`) or a person's data. PostgreSQL shows another role's sessions without their times unless the role may read every statistic (`pg_read_all_stats`), so Axis sees only its own role's transactions; the documentation says so.

### Five words

| Word | When | What the page says to do |
| --- | --- | --- |
| Answering | the statement was answered, and no refusal for a full disk came in the last 15 minutes | nothing |
| Refused | the connection was turned away or ended by the server (`AXIS_DB_TROUBLE_REFUSED`) | PostgreSQL is stopped or restarting, starting up or shutting down, refuses the password, or has no connection free: its log says which; if its log says "No space left on device", give its volume room |
| No answer | nothing came back within the bound (`AXIS_DB_TROUBLE_NO_ANSWER`); when every connection of the pool was in use, that too | the server is paused or too busy, or its host or the network is down |
| Disk full | the statement was refused for a full disk, or such a refusal came in the last 15 minutes, whatever the statement did now | give the database's volume room; PostgreSQL stops when it cannot write its log and cannot start again until it has room |
| Failed | any other error | the error |

`axis_db_error_trouble()` reads the code of an error of the database layer, and for two codes its message: `AXIS_DB_ERROR_CONNECT` is no answer when the pool's own deadline ("no answer within") or libpq's ("timeout expired") ended it, and a refusal otherwise; `AXIS_DB_ERROR_CONNECTION_LOST` is no answer when the system gave the connection up ("timed out"), and a refusal otherwise; `AXIS_DB_ERROR_TIMEOUT` is no answer. Any error whose message carries `[SQLSTATE 53100]` or "No space left on device" is a full disk. The messages matched are the layer's own (`AXIS_DB_NO_ANSWER_WITHIN` in `axis-db-private.h`) and the system's; new error codes were considered and not made, because callers already test `AXIS_DB_ERROR_CONNECT` and `AXIS_DB_ERROR_TIMEOUT` (the session store, the start, `axis_db_error_is_unknown_outcome()`), and a code of its own for a connect that ran out of time would change what they do.

### Telling a full disk from a refusal

When PostgreSQL's disk fills, a write that must extend a file fails with SQLSTATE 53100 ("could not extend file ...: No space left on device") while the server goes on answering reads; when it cannot write its log, it stops, and it cannot start again: from then on every connection is refused, and the refusal says nothing of why. So the pool remembers: every statement refused with 53100 (or "No space left on device" in what the server said), and every connection refused so, is counted, and the last one's time and message (scrubbed of the password) are kept (`axis_db_pool_note_disk_full()`, from `conn_set_result_error()` and the connect). The page says "Disk full" for 15 minutes after the last of them whatever the server answers now, with that message and time, and how many there were since Axis started; after that it says what the server does now. A full disk that stopped PostgreSQL before any statement of Axis's was refused remains a refusal, and the page's text for "Refused" names the case.

`/web-settings/database/disk-full` makes the server refuse a statement with SQLSTATE 53100 (`axis_db_test_fault()`) and sees "Disk full" while the page's own statement is answered.

### The deadline

The bound (5 s) is below every other wait a page can meet: the client deadline of a statement (its timeout and 30 s), the pool's acquire timeout (30 s), a browser's. `/web-settings/database/no-answer` stalls every connection of a pool through a relay, sets the bound to 1.5 s, and sees the page answer "No answer" in less than 6 s; `/web-settings/database/refused` closes the relay and sees "Refused" at once. Both pages still show the pool, which needs no database.

### In the navigation

The shell's own System entries (`axis-web-page.c`) get **Database**, after **Outbound network**. **Database schema** stays out of the navigation, as before; the Database page's Server card says what the schema check at start found and links to it. The page is registered by the daemon (`axis_web_database_register()`), which has the pool, and is stopped with the other pages: its readings in flight are waited for and their pages delivered before the pool goes.

## What a reviewer should check

- The check sends nothing but reads, each in a read-only transaction with the lock timeout; no lock of the daemon's is taken.
- A disk is walked only when its marker is its own; nothing follows a link or crosses a filesystem; downloads folders are not walked.
- The second look: a file seen once and gone, or a record's file seen at the second look, is not a finding.
- The table of jobs and the member of their payload that names a record (`job_references` in `axis-database-check.c`) must follow a change to any of those payloads.
- The partial file's owner is found by the number in its name: an import's file id, or a conversion's id above `AXIS_CONVERSION_TEMP_BASE`.
- The page's statement shows no statement text of another session.
- "Disk full" for 15 minutes after the last refusal, whatever the server answers now.
