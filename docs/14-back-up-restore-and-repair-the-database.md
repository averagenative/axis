# Back up, restore, and repair the database

> **Note.** The backup, checksum, and restore sections are tested (see [Verified](#verified)), and so are the Database page and the database check. The sections on finding out what is wrong, repairing, and running one Axis per database come from a review of how Axis behaves when its database fails. Where a step says **Not run**, treat it as untested.

Axis keeps everything that it cannot fetch again in its PostgreSQL database: accounts, settings, the passwords and keys of your indexers and download clients, your movie, series and book lists, the reviews and trials you confirmed, and the history of your downloads, imports, and conversions. This page shows you how to back up that database, check a backup, restore it, choose how long Axis keeps its history, start again from an empty database, find out what is wrong when the database is the problem, see how the database is doing, and check that the database and your disks agree. Allow about 15 minutes for a backup and a restore of a small library.

The commands use the names of [the Compose example](../deploy/examples/compose/README.md): the services `postgres` and `axis`, and the database user and database `axis`. If you run PostgreSQL yourself, run the same programs (`pg_dump`, `pg_restore`, `dropdb`, `createdb`, and `psql`) against your server.

## Before you begin

You need:

- A running Axis and its PostgreSQL ([Install Axis](01-install-and-look-read-only.md)).
- A place for the backup on another machine or disk.
- Access to the logs of both containers: `docker compose logs axis` and `docker compose logs postgres`.

> **Caution:** A backup holds every secret Axis knows in readable form: indexer keys, download client passwords, and the hashes of account passwords. Axis stores them that way on purpose, because the database password sits beside them anyway. Store and send the backup file the way you store those secrets.

## What a backup protects

The following table says what you lose without a backup, and what Axis can rebuild by itself:

| What | Rebuilt without a backup? |
| --- | --- |
| Accounts, sessions, and settings | No. You create them again. |
| Indexers, download clients, the direct sources of books with their hosts, the nickname at IRC and the servers trusted there, path maps, and workers | No. You add them again, with their keys and passwords. |
| Movies, series, books and albums you added, the book series and authors you follow, quality profiles and format profiles, and blocklists | No. The files stay on your disks. |
| Identification reviews, conversion profiles, and the trials that proved them | No. |
| Which plugins are on and approved, their settings, and what they kept | No. The plugins' files and your scripts are in their own folder, and a database backup does not hold them. A backup holds the events of the last 24 hours that were delivered to plugins, with the titles, paths, names and login addresses they carry, and the last 7 days of scripts' runs with what they wrote. |
| The history of downloads, imports, and conversions, and the files marked as not worth converting | No. |
| Your disks | Partly. A disk that carries an Axis marker can be added again; you add its library folders again. |
| The file index, what is inside each file, and the analysis | Yes. Axis scans and probes again. |
| Titles, posters, and media server evidence | Yes. Axis fetches them again. |

The data directory, `/var/lib/axis`, holds artwork that Axis can fetch again and copies of plugins that it makes again, so it needs no backup. After you restore a backup, a plugin whose file is not the one you approved is off until you approve it.

## Back up the database

1. Run `pg_dump` while Axis runs. A dump reads one consistent snapshot, so you don't need to stop Axis:

   ```sh
   docker compose exec -T postgres pg_dump --username axis --format custom axis > axis-2026-11-17.dump
   ```

2. Check that the file is a whole backup. `pg_restore --list` reads the file without a database:

   ```sh
   docker compose exec -T postgres pg_restore --list < axis-2026-11-17.dump | grep -c "TABLE DATA"
   ```

   The count is the number of tables in the backup. To read the number to expect from the running instance, count its tables:

   ```sh
   docker compose exec -T postgres psql --username axis --dbname axis --tuples-only --command "SELECT count(*) FROM pg_tables WHERE schemaname = 'public'"
   ```

   The two numbers match. The schema version that the backup holds is the one that the **Database** page shows under **System**, **Health**: the number or the UTC time of the newest migration, such as `0101` or `20261203162159`. The listing starts with `; Archive created at` and the time of the backup. With Podman, use `podman compose` in place of `docker compose`.

3. Copy the file off the machine. A named volume is not a backup: `docker compose down -v` deletes it.
4. Take a backup before every upgrade, and keep it until the upgrade has proved itself. An older Axis refuses a database that a newer one has migrated, so going back means restoring that backup with the older image. Migration 0057, which keeps seasons and episodes per source of numbering, is one-way: to go back past it, restore the backup you took before the upgrade.

**Run:** steps 1 and 2 run in `make check-examples` against the Compose example, through `podman compose`, with Axis running.

## Check for data checksums

PostgreSQL can keep a checksum of every page it writes, so that it notices a page that the disk damaged. A dump does not notice a damaged page, so checksums protect your backups too. The examples create new databases with checksums on (`POSTGRES_INITDB_ARGS=--data-checksums`). The setting applies only when the database is first created. A database that you created with an older version of the examples keeps what it has.

1. Ask the database:

   ```sh
   docker compose exec postgres psql --username axis --dbname axis --command "SHOW data_checksums"
   ```

   A database created by the current examples answers `on`. An older one answers `off`.

2. If the answer is `off`, choose one of two ways to turn checksums on:

   - Dump and restore into a new database. Back up as in [Back up the database](#back-up-the-database). Then stop Axis and PostgreSQL, remove the database volume, add `POSTGRES_INITDB_ARGS: --data-checksums` to the `postgres` service, start PostgreSQL, and restore as in [Restore a backup](#restore-a-backup), skipping the drop and create. The new volume is initialized with checksums.
   - Stop PostgreSQL and run `pg_checksums --enable` on its data directory, for example with `docker run` and the `postgres:17` image on the stopped volume. It rewrites every page, so allow time in proportion to the database size.

3. Checksums find a damaged page when PostgreSQL reads it. They do not replace a backup. PostgreSQL can also archive its write-ahead log for point-in-time recovery; the examples do not set that up, and PostgreSQL's documentation describes it.

**Run:** step 1 runs in `make check-examples` and expects `on`. **Not run:** step 2, both ways, and step 3.

## Restore a backup

> **Warning:** Restore only into a database that you have just created empty. Don't restore with `pg_restore --clean` into the database Axis has used. If a newer Axis migrated that database after the backup, `pg_restore` cannot drop the tables that newer tables refer to. It ignores those errors and leaves the later data in them, and the older Axis then starts on a mixture of the backup and the later data. The review showed this. [The deployment notes](../deploy/README.md#backing-up-the-database) give the same restore as this page.

1. Back up the database as it is now, as in [Back up the database](#back-up-the-database). If the backup you restore is not what you expect, this one lets you go back.
2. Stop Axis:

   ```sh
   docker compose stop axis
   ```

3. Drop the database and create it again, empty:

   ```sh
   docker compose exec postgres dropdb --username axis --force axis
   docker compose exec postgres createdb --username axis --owner axis axis
   ```

4. Restore the backup. `--exit-on-error` makes `pg_restore` stop at the first error instead of going on:

   ```sh
   docker compose exec -T postgres pg_restore --username axis --dbname axis --exit-on-error < axis-2026-11-17.dump
   ```

   No output means it worked.

5. If the backup is older than your disks, switch on read-only storage before Axis starts, so that nothing is imported or converted until you have looked. Axis reads its settings when it starts:

   ```sh
   docker compose exec postgres psql --username axis --dbname axis --command "INSERT INTO setting (key, value) VALUES ('storage.read_only', 'true') ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value"
   ```

6. Start Axis with the image whose version made the backup, or a newer one:

   ```sh
   docker compose start axis
   ```

7. Watch the log for `database schema is up to date at version` (or `database schema migrated from version`), and then `listening on`:

   ```sh
   docker compose logs --follow axis
   ```

8. Check that Axis is ready. The answer is `{"status":"ready"}`:

   ```sh
   curl http://127.0.0.1:7800/readyz
   ```

**Run:** steps 2, 3, 4, 6, and 8 run in `make check-examples` against the Compose example: after the restore, a table made after the backup is gone, Axis is ready, and the administrator of the backup logs in. The review also ran steps 2 to 4 and 6 to 8 with `podman exec` against `postgres:17`. **Not run:** step 5 with `true` (the same statement with `false` ran, and Axis read the value without a warning), and step 7.

### After restoring an older backup

If your disks changed after the backup, expect the following, and scan every library folder before you switch read-only storage off:

- Axis never deletes or converts a file because of the older records: it compares each file on disk with what it recorded before it changes anything.
- A download that waited to be imported when the backup was taken is gone, so Axis wants its title again and downloads it again. The new import then stops with a name that is taken, because the file is already in the library and the backup does not know it.
- Files that Axis moved to `.axis-recycle` or left as `.axis-partial-` files after the backup are not removed: Axis removes only what it recorded. `axisd --check-database` lists them ([Check the database](#check-the-database)).
- A book that Axis filed after the backup is in its folder, and Axis does not know it: a new import of that book stops with a name that is taken, as for a movie.
- A disk that you removed from Axis after the backup is back, because its marker stays on the disk.
- Everything you decided after the backup is gone: accounts, settings, reviews, trials, and conversion runs.

These come from reading the code; the review did not run them.

## Choose how long Axis keeps history

Axis records what happens to each movie, series and book, each release it grabs, each download, and each import. By default, Axis keeps these records for a year. The job **Deleting old history of movies, series, downloads and imports** runs every hour and deletes the records that ended longer ago than the time you set. To keep a kind of record forever, set its time to `0`.

To choose how long Axis keeps history:

1. Open **System**, then **General**, then **Settings**, and find the **History settings** card.
2. To use the same time for every kind of record, select one of the buttons in the **Keep history for** row: **1 month**, **3 months**, **6 months**, **1 year**, or **Forever**. Axis saves all four settings at once, and the button that matches them is marked. If the four times differ, the row says **Custom**.
3. To use a different time for each kind of record, change the durations, then select **Save History settings**.

The following table describes the settings:

| Setting | Default | What it keeps |
| --- | --- | --- |
| **Keep the history of what happened to movies and series for** | `365d` (a year) | The events on a movie's, a series' or a book's page and on the **History** pages, counted from when each happened. |
| **Keep the record of each release grabbed for** | `365d` (a year) | The record of each grab, counted from when the grab ended. |
| **Keep finished downloads on the Downloads page for** | `365d` (a year) | The downloads that finished, failed, or were removed, counted from when each ended. |
| **Keep finished imports on the Imports page for** | `365d` (a year) | The imports that were imported or dismissed, with their files and decisions, counted from when each ended. |

The buttons set each setting to `30d`, `90d`, `180d`, `365d`, or `0`. Each setting takes a duration from `30d` to `3650d`. Enter `0` to keep that kind of record forever. A change applies at the next hourly run, and you don't need to restart Axis.

Axis never deletes a record that something still needs, however old the record is:

- Anything that is still in progress: a grab that is open, a download that is still at its client, and an import that waits, runs, is blocked, or is partly imported.
- The 30 latest events of each movie and series, so that a title's page shows what it showed before. Axis also keeps the events that say when a title was added or removed, and every event of something that a person did.
- The 5 latest grabs of each movie and series, a grab whose release is on a blocklist, and a series' grab whose import left episodes without a file. Axis reads that last kind of grab so that it does not grab the same release again.
- The import that each file in your library came by, an import that moved a file to the recycle folder, the latest import of each movie and series, and an import with work left at the download client, such as a torrent that you left seeding.
- A grab, a download, or an import that another kept record still names. Axis deletes a download only after the grabs and the imports that name it are gone.

Each run deletes a limited number of records at a time, in short steps, so that pages and imports do not wait for it. After an upgrade, a large backlog of old history goes over several runs: each hourly run deletes at most 50,000 events of series, 50,000 events of movies, 50,000 grabs of series, 50,000 grabs of movies, 12,500 imports, and 50,000 downloads, and the rest waits for the next run.

**Run:** each rule above and each button of the **Keep history for** row run in `tests/test-history-retention.c`, and the runs on a generated database of 3,000,000 events run in `tests/test-db-scale.c`. **Not run:** the hourly job on a real server.

### Choose how long Axis keeps searches

Each search for a movie or an episode keeps every release it found and why Axis took or left each one: the list you see when you open what a search found. These records are the largest, so Axis keeps them for a week by default. The follow-up of movies and of series deletes older ones once an hour, at most 10,000 for each a time, and the log says how many went.

This setting is for movies and series. Axis doesn't delete the searches of books. Axis doesn't search for albums yet.

To change the time, set **Keep the searches of movies and series, with every release they considered, for** on the **History settings** card, then select **Save History settings**. It takes `1d` to `365d`, or `0` to keep searches forever, which a large library pays for in space. The **Keep history for** buttons don't change it.

Axis keeps these searches whatever their age:

- The 5 latest automatic searches and the 5 latest manual searches of each movie and series.
- A search whose release is still being downloaded: an open grab names it, or names one of the releases it found.
- The latest automatic search of each episode when it grabbed nothing. An episode's state, such as **Nothing found** or a release that only a person can grab, is read from it.

When a search goes, a closed grab that came from it stays, and the grab no longer links to the search.

**Run:** each rule in `tests/test-movies.c` and `tests/test-tv.c`. **Not run:** on a real server.

## Start again from an empty database

If you lost the database and have no backup, Axis starts on an empty one and builds its schema.

1. Stop Axis, then drop and create the database as in steps 2 and 3 of [Restore a backup](#restore-a-backup). If PostgreSQL itself is gone, remove its volume instead and start it again.
2. Start Axis. The log says `database schema migrated from version 0000 to` the current version, and then `no account exists yet` with a one-time setup token.
3. Open `/setup`, enter the token, and create the first administrator.
4. Add each disk again on **Disks and library folders** ([Add disks and library folders](02-add-disks-and-library-folders.md)). A disk that already carries an Axis marker shows its identifier in **Marker**, and **Add the volume** takes that marker over.
5. Add the library folders, and scan them.
6. Add your indexers, download clients, workers, and accounts again, and add the movies and series you want.

**Run:** steps 1 and 2 ran. **Not run:** steps 3 to 6 for this page. Step 4 comes from reading the code.

## Find out what is wrong

Start with **System**, then **Health**, then **Database** ([See how the database is doing](#see-how-the-database-is-doing)): its **Health** card says in one word whether the database answers, refuses, does not answer, or has a full disk. The following table lists what you see when the database is the problem, what it means, and what to do:

| What you see | What it means | What to do |
| --- | --- | --- |
| The **Database** page says **Refused**, with "The database turned the connection away" | PostgreSQL is stopped or restarting, is starting up or shutting down, refuses Axis's password, or has no connection free. The page quotes what the connection attempt said. | Read `docker compose logs postgres`. Axis connects again by itself when PostgreSQL is back. |
| The **Database** page says **No answer**, with "Nothing came back from the database within" | PostgreSQL is paused or too busy to answer, or its host or the network is down. If the page also says that every connection of the pool was in use, Axis's own connections are all taken. | Find out why the server does not answer. Look at **Longest open transaction** once it answers again. |
| The **Database** page says **Disk full**, with "The database could not write, its disk being full" | PostgreSQL refused a write of Axis's because its disk is full, in the last 15 minutes. It may still answer reads, and it stops when it cannot write its log. | Give the database's volume more room, then start PostgreSQL if it stopped. |
| Every page answers `503` with "Axis is starting: it is waiting for its database." | Axis has not reached its database since it started. It tries again, forever by default. | Read `docker compose logs postgres`. A PostgreSQL older than 15 stops Axis at once. |
| `/healthz` answers `503` and `{"status":"degraded"}` (with a session or the metrics token, also `"database":"unreachable"`) and the log has "job notifications: lost the connection" and "cannot claim jobs: ... Connection refused" | PostgreSQL stopped or restarted. | Start PostgreSQL. Axis reconnects by itself; in the review it was back within about 3 seconds of the server. |
| As in the preceding row, and PostgreSQL's log has "No space left on device" | The database's disk is full. PostgreSQL cannot start again until it has room. | Give the database volume more room, then start PostgreSQL. The **Database** page says **Disk full** when PostgreSQL refused one of Axis's writes for it in the last 15 minutes. If PostgreSQL stopped before it refused one, the page can say only **Refused**. |
| Warnings such as "database connection 4 is no longer usable (closed by the server?); reconnecting" and "no answer within 10010 ms" | PostgreSQL stopped answering without closing its connections: a paused container, a host that froze, or a lost network. | Find out why the server does not answer. Axis recovers by itself when it answers again. |
| Axis does not start, and its log says "the database records migration ..., which this build of Axis does not have" | The database was migrated by a newer Axis. | Run that newer image, or restore a backup taken before it. |
| Axis does not start, and its log says "the database records migration ..., which this build of Axis has, with the same contents, as ..." | A migration was renamed after this database applied it, because it had been released out of order. Axis applied nothing. | Move the record of the migration, as [A migration renamed after it was applied](#a-migration-renamed-after-it-was-applied) says. |
| Axis does not start, and its log says "migration ... is not applied, but ..., which sorts after it, is" | The image was built with a migration out of order. Axis applied nothing. | Run the image you ran before. A later release gives the migration a later name and starts on this database. |
| Axis does not start, and its log says a migration "has been changed since it was applied" | The image was built from edited migrations. | Run a released image. |
| `/readyz` answers `{"status":"not ready: schema check"}`, the log has lines that begin with "schema check:", and **Needs attention** has the notice "The database differs from what Axis's migrations make" | The database was changed outside Axis: at start, Axis found an object of its schema missing or different. Each log line names one. Axis serves and works, and `/healthz` still says `ok`. | Open **Database schema** from the notice. Restore a backup, or make each object again as its migration makes it, then restart Axis. If you changed the schema on purpose, see [The schema check](../deploy/README.md#the-schema-check). |
| A page fails with "relation ... does not exist" or names a missing column | The database was changed outside Axis after it started: the schema check runs only at start. | Restart Axis to see what the check finds, then restore a backup. |
| "the settings table holds ..., which no module declares" or "the stored value of setting ... is not valid; using the default" | A setting row was changed outside Axis. | Set the setting again on **Settings**, or remove the row. |
| Pages and jobs wait a long time, then fail with "no database connection became free" | Every database connection is in use. | Look at the database's sessions (see the query after this table). |
| `/readyz` answers `{"status":"held by another daemon"}`, and the log says "the database is in use by another Axis daemon" | Another Axis daemon holds this database, and this one waits as a standby. | See [Run one Axis per database](#run-one-axis-per-database). |
| The log says "the lock's connection did not answer within 5 s" and then "the server confirms on another connection that this daemon still holds the lock" | PostgreSQL is slow to answer, for example under heavy disk load. Axis still holds its lock and goes on working. | Nothing, unless it happens often. Then find out why the server is slow. |
| `/readyz` answers `{"status":"database lock lost"}`, and the log says "lost the database lock" | The connection that holds the daemon's lock ended (PostgreSQL restarted, or someone ended the session), or the server hasn't confirmed the lock for 20 seconds. Axis runs no job until it holds the lock again. | Wait. Axis takes the lock again by itself. If the log then says "another session took the database lock", the daemon stops and your container runtime starts it again as a standby. |
| Axis exits with status 3, and the log says "a job handler did not stop within 25 s after the database lock was lost" | A job could not stop after the lock was lost, so Axis ended its own process to keep the job from running beside another daemon. | Find out why the job could not stop, for example a network mount that stopped responding. Your container runtime starts Axis again. |
| A job stays **Running** after Axis restarted | Axis takes back the jobs of its previous run about 50 seconds after it starts, and a job whose lease ran out at the next sweep. | Wait a minute. |
| Axis does not start, and its log says "the database pool has ... connections, but the job queue needs ..." | You set `pool_size` or `AXIS_DATABASE_POOL_SIZE`, and it is smaller than the job queue needs: the queues' concurrency added up, plus 2. A pool set for an earlier version can be too small after an upgrade that added a queue. Axis stopped before it changed anything in the database. | Set it to at least the number the message names; 4 more is recommended, for the pages and the health checks. Or remove the setting, and Axis sizes the pool itself. |
| The log warns "schedule ... was next due in ... s, more than its interval of ... s ahead (the database's clock went back?)" | The database server's clock was set back, for example when the host corrected it after a start with the wrong time. Axis brought that schedule back to one interval from now, so it runs again. | Nothing. Check that the clock of the database's host is kept right. |
| The log says "schedule ... is disabled: no module of this build declares it any more" | The version you upgraded to no longer runs that task on a schedule. Axis keeps the schedule, disabled, and enables it again if a later version runs it again. | Nothing. |
| The log says "schedule ... stays disabled: it was switched off, not by a build" | Someone switched that schedule off in the database. Axis leaves it off at every start. | Nothing, if that was meant. Axis has no page to switch schedules on or off yet. |
| A job is **Failed** with "this build of Axis has no handler for its kind" | It was queued by an earlier version for a kind of work this version no longer has. Axis failed it when it started, so that it holds up nothing, and kept it. | Nothing. A version that has the kind can retry it. |

To see what each database session is doing, and since when:

```sh
docker compose exec postgres psql --username axis --dbname axis --command "SELECT pid, state, wait_event_type, now() - xact_start AS in_transaction, left(query, 60) AS query FROM pg_stat_activity WHERE datname = 'axis' ORDER BY xact_start NULLS LAST"
```

To see which daemons ran jobs (each start of a daemon has a name of its own, `axisd:HOST:PID:INSTANCE`):

```sh
docker compose exec postgres psql --username axis --dbname axis --command "SELECT split_part(worker_id, '/', 1) AS daemon, count(*) FROM job WHERE worker_id IS NOT NULL GROUP BY 1"
```

**Run:** the messages in the table are quoted from the review's runs (a restart, a full disk, a paused server, and a dropped table), except the two "does not start" rows, which come from the code, and "no database connection became free", which the review did not cause. The three rows about the database lock are quoted from the runs of `tests/test-daemon-lock.c`. The rows about the clock, the schedules and a job without a handler are quoted from the runs of `tests/test-job-queue.c`; the pool message is quoted from `tests/test-daemon.c`. The query of the daemons ran. **Not run:** the query of the sessions.

## See how the database is doing

The **Database** page shows how Axis's PostgreSQL database is doing when you open it. It needs no change to your setup, and it answers within about 5 seconds whatever the database does.

1. Open **System**, then **Health**, then **Database**. Only an administrator can open it.
2. Read the **Health** card. It shows one of five words:

   | Word | What it means |
   | --- | --- |
   | **Answering** | The database answered, and gives the time it took. |
   | **Refused** | The database turned the connection away. The card quotes why. |
   | **No answer** | Nothing came back within the page's 5 seconds. |
   | **Disk full** | PostgreSQL refused a write because its disk is full, in the last 15 minutes. The card quotes what it said and when. |
   | **Failed** | The database answered with another error, which the card quotes. |

   [Find out what is wrong](#find-out-what-is-wrong) says what to do for each.

3. Read the other cards:

   - **Server**: the PostgreSQL version, the database's name and size, whether data checksums are on and whether they found a damaged page, the schema version, and what the schema check found when Axis started. **Open Database schema** leads to the list of differences ([The schema check](../deploy/README.md#the-schema-check)).
   - **Axis's connections**: the size of Axis's pool of connections, how many are in use, idle, and waited for now, how many waits ran out since Axis started, and the timeouts. Axis reads these without the database, so they show even when the database does not answer.
   - **Longest open transaction**: the session of this database whose transaction has been open longest, the program that opened it, how long it has been open, and what it waits on. The page never shows its statement. A transaction open for hours holds back PostgreSQL's cleanup of old rows for the whole database. PostgreSQL shows the times of another database user's sessions only to a user that may read every statistic (`pg_read_all_stats`), so the card normally shows Axis's own sessions only.

To read the page again, reload it.

**Run:** each word but **Failed**, and each card, in `tests/test-web-settings.c`, against `postgres:17-alpine`: a full disk by a refusal with SQLSTATE 53100, a refusal by a database address where nothing listens, and no answer by connections that stop answering. **Not run:** a real full disk.

## Check the database

`axisd --check-database` checks that the database and your disks agree. It runs beside the Axis daemon while the daemon serves, and it changes nothing: not a row, not a file. It reads with short read-only transactions that never wait long for a lock, and it reads a disk only when the disk's marker shows that it is the disk Axis knows. It repairs nothing; repairs come in later versions, one at a time.

1. Run the check in Axis's container, so that it uses the same settings and sees your disks at the same paths:

   ```sh
   docker compose exec axis axisd --check-database
   ```

   [Checking the database](../deploy/README.md#checking-the-database) gives the Kubernetes and Quadlet forms. It takes seconds on a small library, and up to 5 minutes for each disk that holds millions of files.

2. Read the report. It lists each finding under one of five headings, with its kind first, and then what it could not look at:

   ```text
   Rows that point at nothing: 1 finding
     folder-without-parent: the folder "Lost/Made-up Title (2001)" of library folder "Films" (row 3) names as its parent the row 987654, which is gone, so the Library pages cannot reach it from the folder above.
   ```

3. Check the exit status. `0` means that the check looked at everything and found nothing. `1` means that it found something. `2` means that it could not check: the database could not be reached or is at another schema version, or a part could not be looked at, such as a disk that is not mounted, and the rest held nothing.

The following table describes each kind of finding and what you can do about it now:

| Kind | What it means | What to do |
| --- | --- | --- |
| `job-without-holder` | A job is **Running**, but its lease ran out more than 10 minutes ago, so no daemon holds it. A running daemon hands such a job back within seconds. | If no daemon runs, start one. If one runs, read its log: its job queue is not working. |
| `job-for-nothing` | A queued or running job names an import, a file, a disk, a library folder, a conversion, a movie, a series, or a YouTube video that is gone. | Nothing. The job fails when it runs, with the reason. |
| `recycle-file-unrecorded` | A file in a disk's `.axis-recycle` folder that no record of Axis's names, so Axis never removes it. | Look at the file. If you don't need it, delete it yourself. |
| `partial-file-unrecorded` | A temporary file, `.axis-partial-` and a number, in a library folder that no open import and no conversion records, so Axis never removes it. The line says which import or conversion named it, if one did. | Check that the folder's real file is there and plays, then delete the temporary file yourself. If the line says **Do not remove it**, the file has a temporary name of Fix tags, and it can be the only copy of your song: compare it with the song in that folder first, and keep it if you are not sure. If the line says that it has a temporary name of Rename albums, it is the song itself: move it to the path that the line gives, and scan the library folder. |
| `recycle-row-without-file` | A record of a file kept in the recycle folder, whose place holds nothing, or another file. | Nothing. The file was removed or replaced outside Axis; the recycle cleanup records it when its time comes. |
| `folder-without-parent` | A folder of the library index names a parent folder that is no longer recorded. | Scan the library folder with **Scan now**: a complete scan sets each folder's parent again. |
| `unlink-without-title` | A file that you unlinked by hand from a movie or a series that no longer exists. Identification leaves the file alone. | Nothing yet. A later version repairs it. |
| `volume-without-marker` | A disk whose directory has files and no `.axis-volume` marker, or a disk you added without a marker from a read-only mount that still has none. | Mount the right disk at the path, or restore the marker on **Disks and library folders**. For a read-only disk, mount it read-write: Axis then writes the marker. |
| `volume-marker-not-its-own` | A disk whose directory has a marker that is not valid, or another disk's marker. The line names the other disk. | Mount the right disk at the path. If you copied a disk, its copy carries the original's marker. |
| `step-unfinished` | A file renamed to match its link, or a removed duplicate being put back, whose record was never finished, more than 2 hours after it was begun. The line names the file and where it is. | Nothing, if a daemon runs: the hourly job **Removing old replaced files and download leftovers after imports** finishes the record from where the file is, or forgets it when the file never moved. If the finding stays, read the daemon's log for that job. |

Each kind lists at most 100 findings and counts the rest. The check reads at most 2,000,000 directory entries and spends at most 5 minutes on one disk, and says so when it stops at either. It does not read download folders.

**Run:** each kind, the bounds, a disk that is away, a database at another schema version, a table another session holds locked, and the run beside a serving daemon, in `tests/test-db-check.c` and `tests/test-daemon.c` against `postgres:17-alpine`. **Not run:** the `docker compose exec` form and a real library. The suggestion for `folder-without-parent` comes from reading the code.

## Repair the database

Axis has no repair command. When the database is damaged or was changed outside Axis, restore a backup into an empty database. Don't change tables by hand, apart from the read-only storage step of [Restore a backup](#restore-a-backup) and the step of [A migration renamed after it was applied](#a-migration-renamed-after-it-was-applied). The schema check at each start says what differs in the schema ([The schema check](../deploy/README.md#the-schema-check)), and `axisd --check-database` says where the rows and the disks disagree ([Check the database](#check-the-database)).

### A migration renamed after it was applied

Axis applies its migrations in the order of their names. If a migration is released out of that order, a later release renames it, with the same contents, so that every installation applies the migrations in one order. An installation that applied the migration under its first name then needs its record of that migration moved to the new name.

Only an installation that Axis refuses in this way needs the step. Axis doesn't start, applies nothing, and its log says, for example:

```text
the database records migration 20261202000000_made_up_early, which this build of Axis has, with the same contents, as 20261204000000_made_up_early: [...] move the record in one transaction: BEGIN; UPDATE axis_schema_migration SET version = 20261204000000, name = 'made_up_early' WHERE version = 20261202000000; COMMIT; [...]
```

If the log says "which this build of Axis does not have" instead, don't change the record: see the table in [Find out what is wrong](#find-out-what-is-wrong).

Axis gives the statement only when the migration's contents are the same, byte for byte, under both names, and when the record, once moved, holds every migration of the image up to that one. The statement changes the record of which migrations were applied, and nothing else: the database already has the migration's changes.

1. Back up the database ([Back up the database](#back-up-the-database)).
2. Stop every Axis that uses the database.
3. Run the statement from the log, as written, with `psql`. For the Compose example, with the statement of the example above:

   ```sh
   docker compose exec postgres psql --username axis --dbname axis --command "BEGIN; UPDATE axis_schema_migration SET version = 20261204000000, name = 'made_up_early' WHERE version = 20261202000000; COMMIT;"
   ```

   `psql` prints `UPDATE 1` between `BEGIN` and `COMMIT`. If it prints `UPDATE 0`, nothing was moved: check that you copied the statement whole.
4. Start Axis. It applies the migrations that the image has after that one.

**Run:** the refusal, the statement as the log gives it, and the start after it, in `tests/test-db-migrate.c` (`/db/migrate/renamed-after-applied`). **Not run:** the `docker compose exec` form of the statement.

## Run one Axis per database

Only one Axis daemon uses a database at a time. The first `axisd` to start takes a lock in the database and holds it until it stops. Another `axisd` that you point at the same database waits as a standby: it serves only the probes, runs no job, changes nothing, and logs which daemon holds the database. When the first one stops, the standby takes over within a few seconds. For the details, including what happens when a daemon loses its lock, see [One daemon per database](../deploy/README.md#one-daemon-per-database) in the deployment notes.

A second daemon starts by mistake in these cases:

- You run `docker compose up --scale axis=2`, or start the quick start's container while the Compose stack runs.
- A test instance on another machine points at the same database.
- A Kubernetes deployment has more than one replica, or uses the `RollingUpdate` strategy. The example uses one replica and the `Recreate` strategy.

To find the daemon that holds the database, ask PostgreSQL which session holds the lock. The name tells you the daemon's instance, version, process ID, and host:

```sh
docker compose exec postgres psql --username axis --dbname axis --command "SELECT a.pid, a.application_name, a.client_addr, a.backend_start FROM pg_locks l JOIN pg_stat_activity a ON a.pid = l.pid WHERE l.locktype = 'advisory' AND l.granted AND l.classid = 1635281267 AND l.objid = 1600417134 AND l.objsubid = 1"
```

Stop the daemon that should not run. If that is the one that holds the database, the standby takes over.

Axis needs a direct connection to PostgreSQL, or a pooler in session mode. A pooler in transaction mode, such as PgBouncer with `pool_mode = transaction`, isn't supported.

**Run:** two daemons on one database, the takeover when the first stops, a standby that does not wait (`AXIS_DATABASE_WAIT=0`), a lost lock taken again, a lock taken by another session, and a job that does not stop, in `tests/test-daemon-lock.c` against `postgres:17-alpine`. The lock condition of the query is the one those tests use. **Not run:** the `docker compose exec` form of the query, and Kubernetes.

## Verified

- `make check-examples` runs the Compose example for real, with Podman and `podman compose` only, and in it: the data checksums check, the backup, the listing of the backup, a change after the backup, the restore into a newly created empty database, and the start of Axis on it. It checks that the change is gone, that `/readyz` is ready, and that the administrator logs in. Docker was not used.
- The review also showed that a `pg_restore --clean` over a database that a newer migration had changed leaves later data in it, and ran a restart of PostgreSQL, a full database disk, and a paused PostgreSQL under a running Axis, and two daemons on one database.
- The deletion of old history ran in the tests only: each rule of what it keeps in `tests/test-history-retention.c`, and its runs on a generated database of 3,000,000 events, 257,000 grabs, 242,000 downloads, and 292,000 imports in `tests/test-db-scale.c`. It has not run on a real server.
- `axisd --check-database` ran in the tests beside a daemon that served, against a database the tests migrated, and on scratch directories with an Axis marker. It has not run on a real library.
- Nothing ran the Quadlet, Kubernetes, or `docker run` forms of the commands, a restore of a large library, a restore after a newer Axis migrated the database in the same check, `pg_checksums`, or the adoption of a disk into an empty database.
