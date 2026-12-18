/*
 * axis-database-check.h - axisd --check-database: what the database and
 * the disks say of each other, read only
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The check looks for ten kinds of finding in five groups:
 *
 *   Orphaned jobs
 *     job-without-holder        a job running whose lease ran out long ago,
 *                               so that no daemon holds it
 *     job-for-nothing           a job queued or running that names a record
 *                               (an import, a file, a conversion, a movie...)
 *                               that is gone
 *   Files that no row records
 *     recycle-file-unrecorded   a file in a volume's recycle folder that no
 *                               record of a retired file names, so that
 *                               nothing will ever remove it
 *     partial-file-unrecorded   a temporary file (".axis-partial-N") in a
 *                               library folder that no open import, no
 *                               conversion being placed and no file being
 *                               moved by an import folder of Books records
 *   Rows that point at nothing
 *     recycle-row-without-file  a record of a retired file kept in the
 *                               recycle folder whose file is not there
 *     folder-without-parent     a folder of the library index whose parent
 *                               folder's row is gone
 *     unlink-without-title      a file unlinked by hand from a movie or a
 *                               series that no longer exists
 *   Volumes without a marker
 *     volume-without-marker     a volume added without a marker that still
 *                               has none, or whose directory has files and
 *                               no marker
 *     volume-marker-not-its-own a volume whose directory has a marker that
 *                               is not valid, or another volume's
 *   Steps left unfinished
 *     step-unfinished           a record of intent of a step on a disk made
 *                               by hand (a file renamed to match its link, a
 *                               removed duplicate put back) that is still
 *                               there long after the step: its record was
 *                               cut short, and the hourly clean-up has not
 *                               finished it yet (by-hand)
 *
 * It changes nothing, in the database or on a disk, and repairs nothing.
 * Every statement runs in a read-only transaction of its own, with a lock
 * timeout of AXIS_DATABASE_CHECK_LOCK_TIMEOUT_MS and a statement timeout of
 * AXIS_DATABASE_CHECK_STATEMENT_TIMEOUT_MS, so that it never holds a
 * snapshot for long nor waits behind a daemon's lock: it is safe to run
 * beside a daemon that serves.  A disk is looked at through descriptors
 * only (axis-storage-fs.h): no symbolic link is followed, no other
 * filesystem is entered, nothing is opened for writing, and each volume's
 * look runs on a helper thread with a deadline (axis-storage-probe.h), so
 * that a disk that stops answering costs that disk's part and no more.  A
 * volume's folders are walked only when the marker at its path is its own.
 *
 * What a daemon may be doing meanwhile is allowed for: the disks are read
 * first and the records after, and a file that no record names, or a record
 * whose file was not seen, is looked at once more on the disk, after the
 * records were read, before it is called a finding.
 *
 * Bounded: each kind lists at most @max_listed findings (and counts the
 * rest), a volume's look reads at most @max_entries directory entries and
 * ends at its deadline, and the report says when either stopped it.
 */

#ifndef AXIS_DATABASE_CHECK_H
#define AXIS_DATABASE_CHECK_H

#include <glib.h>

#include "db/axis-db-pool.h"

G_BEGIN_DECLS

#define AXIS_DATABASE_CHECK_LOCK_TIMEOUT_MS       2000
#define AXIS_DATABASE_CHECK_STATEMENT_TIMEOUT_MS  30000

/* Each kind lists this many findings at most. */
#define AXIS_DATABASE_CHECK_MAX_LISTED            100

/* A running job whose lease ran out this long ago has no holder: a daemon's
 * lease sweeper hands such a job back within seconds. */
#define AXIS_DATABASE_CHECK_LEASE_GRACE_S         600

/* A record of intent of a step made by hand (a rename to match a link, a
 * duplicate put back) this old is one the clean-up should have finished: it
 * finishes one after five minutes, every hour. */
#define AXIS_DATABASE_CHECK_STEP_GRACE_S          (2 * 3600)

/* What one volume's look may read and take. */
#define AXIS_DATABASE_CHECK_MAX_ENTRIES           2000000
#define AXIS_DATABASE_CHECK_VOLUME_TIMEOUT_MS     300000

/* Folders below a library folder, or the recycle folder, followed this
 * deep at most. */
#define AXIS_DATABASE_CHECK_MAX_DEPTH             64

/**
 * AxisDatabaseCheckKind:
 *
 * The kinds of finding, in the order of the report (see above).
 */
typedef enum
{
	AXIS_DATABASE_CHECK_JOB_WITHOUT_HOLDER,
	AXIS_DATABASE_CHECK_JOB_FOR_NOTHING,
	AXIS_DATABASE_CHECK_RECYCLE_FILE_UNRECORDED,
	AXIS_DATABASE_CHECK_PARTIAL_FILE_UNRECORDED,
	AXIS_DATABASE_CHECK_RECYCLE_ROW_WITHOUT_FILE,
	AXIS_DATABASE_CHECK_FOLDER_WITHOUT_PARENT,
	AXIS_DATABASE_CHECK_UNLINK_WITHOUT_TITLE,
	AXIS_DATABASE_CHECK_VOLUME_WITHOUT_MARKER,
	AXIS_DATABASE_CHECK_VOLUME_MARKER_NOT_ITS_OWN,
	AXIS_DATABASE_CHECK_STEP_UNFINISHED,
	AXIS_DATABASE_CHECK_N_KINDS
} AxisDatabaseCheckKind;

/**
 * AxisDatabaseCheckStatus:
 * @AXIS_DATABASE_CHECK_CLEAN: everything was looked at and nothing found
 *   (exit status 0)
 * @AXIS_DATABASE_CHECK_FINDINGS: something was found (exit status 1)
 * @AXIS_DATABASE_CHECK_NOT_CHECKED: the check could not be made, or a part
 *   of it could not, and nothing was found in the rest (exit status 2)
 */
typedef enum
{
	AXIS_DATABASE_CHECK_CLEAN = 0,
	AXIS_DATABASE_CHECK_FINDINGS = 1,
	AXIS_DATABASE_CHECK_NOT_CHECKED = 2
} AxisDatabaseCheckStatus;

/**
 * AxisDatabaseCheckOptions:
 * @max_listed: findings listed of each kind; 0: %AXIS_DATABASE_CHECK_MAX_LISTED
 * @lease_grace_s: as %AXIS_DATABASE_CHECK_LEASE_GRACE_S; 0: that
 * @max_entries: as %AXIS_DATABASE_CHECK_MAX_ENTRIES; 0: that
 * @volume_timeout_ms: as %AXIS_DATABASE_CHECK_VOLUME_TIMEOUT_MS; 0: that
 *
 * All zero: the defaults.  The others are for tests.
 */
typedef struct
{
	guint max_listed;
	guint lease_grace_s;
	guint max_entries;
	guint volume_timeout_ms;
} AxisDatabaseCheckOptions;

/**
 * AxisDatabaseCheckReport:
 * @listed: (element-type utf8): for each kind, a sentence for each finding
 *   listed (without a full stop), in a stable order
 * @found: for each kind, every finding, listed or not
 * @not_looked_at: (element-type utf8): a sentence for each part that could
 *   not be looked at, or not wholly: a volume offline or not answering, a
 *   look that stopped at its bound, a statement that failed
 * @not_run: (nullable): why the check could not be made at all (the
 *   database cannot be reached, or is at another schema version)
 * @volumes: the volumes looked at
 * @entries: the directory entries read
 * @ms: how long the check took, in milliseconds
 */
typedef struct
{
	GPtrArray *listed[AXIS_DATABASE_CHECK_N_KINDS];
	guint64    found[AXIS_DATABASE_CHECK_N_KINDS];
	GPtrArray *not_looked_at;
	gchar     *not_run;
	guint      volumes;
	guint64    entries;
	gdouble    ms;
} AxisDatabaseCheckReport;

void
axis_database_check_report_free(AxisDatabaseCheckReport *report);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AxisDatabaseCheckReport, axis_database_check_report_free)

/* Returns: (transfer none): the kind's name in the report
 *   ("job-without-holder") */
const gchar *
axis_database_check_kind_name(AxisDatabaseCheckKind kind);

/**
 * axis_database_check_run:
 * @pool: the database, at this build's schema (a pool of two connections is
 *   enough)
 * @options: (nullable): %NULL for the defaults
 *
 * Runs the check (above).  Blocks on the database and the disks: call it
 * from a thread that may wait minutes.
 *
 * Returns: (transfer full): the report, never %NULL
 */
AxisDatabaseCheckReport *
axis_database_check_run(
	AxisDbPool                     *pool,
	const AxisDatabaseCheckOptions *options
);

/* Returns: (transfer full): a report of a check that could not be made,
 *   for @why (a sentence without its full stop): the database cannot be
 *   reached */
AxisDatabaseCheckReport *
axis_database_check_report_not_run(const gchar *why);

/* Returns: what @report comes to, which is also the exit status */
AxisDatabaseCheckStatus
axis_database_check_report_status(const AxisDatabaseCheckReport *report);

/* Returns: (transfer full): @report as the command prints it: a line for
 *   each finding under the heading of its group, what was not looked at,
 *   and a summary line that names the exit status */
gchar *
axis_database_check_report_text(const AxisDatabaseCheckReport *report);

G_END_DECLS

#endif /* AXIS_DATABASE_CHECK_H */
