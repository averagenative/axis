/*
 * axis-conversion-run-private.h - shared by the files of the conversion runs
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

#ifndef AXIS_CONVERSION_RUN_PRIVATE_H
#define AXIS_CONVERSION_RUN_PRIVATE_H

#include "transcode/axis-conversion-run.h"
#include "transcode/axis-conversion-private.h"

G_BEGIN_DECLS

struct _AxisConversionRuns
{
	gint             refs;	/* atomic */
	AxisConversions *conversions;
	GMutex           lock;
	gint64           now_us;	/* (lock) tests; 0: the clock */
};

/* Now, real time (the tests' clock when set). */
gint64
axis_conversion_run_now(AxisConversionRuns *self);

/* The last unit within the caps of @run_id (-1: every unit), worked out
 * from its units (not removed) in order; in the caller's connection. */
gboolean
axis_conversion_run_cap_unit(
	AxisDbConn  *conn,
	gint64       run_id,
	gint64       cap_files,
	gint64       cap_bytes,
	gint        *cap_unit,
	GError     **error
);

/* The text of a run's revision for a sentence ("Space saver, revision 2"). */
gchar *
axis_conversion_run_profile_text(
	const gchar *name,
	gint         number
);

/*
 * The files of a revision a run settled ($1: the revision), each file once,
 * by its latest outcome: the newest of its entries in any run of the
 * revision that is done, failed, a check-9 skip (the file was not smaller by
 * the minimum), a skip because its output would not have been smaller than
 * the file (not_smaller: its result_size is the file's own size), or has a
 * trial's result (trial_size: kept when a run is switched to replacing).  A
 * file is the library file; an entry whose file is gone (file_id NULL) is
 * the file at its root and path.  The results and the "saved nothing" share
 * are both read from these, so they count the same files.  Columns: state,
 * kind, prior_mid, result_size, trial_size, reason_code.
 */
#define AXIS_CONVERSION_RUN_LATEST_SQL_FOR(revision) \
	"SELECT DISTINCT ON (coalesce(e.file_id::text, e.root_id::text || '/' || e.rel_path, '#' || e.id::text))" \
	" e.state, e.kind, e.prior_mid, e.result_size, e.trial_size, e.reason_code" \
	" FROM conversion_run r JOIN conversion_run_entry e ON e.run_id = r.id" \
	" WHERE r.revision_id = " revision \
	" AND (e.state IN ('done', 'failed') OR (e.state = 'skipped' AND e.reason_code IN ('check_9', 'not_smaller'))" \
	"  OR e.trial_size IS NOT NULL)" \
	" ORDER BY coalesce(e.file_id::text, e.root_id::text || '/' || e.rel_path, '#' || e.id::text)," \
	"  coalesce(e.settled_at, e.trial_settled_at) DESC NULLS LAST, e.id DESC"

/*
 * The results a run's estimates are corrected from ($1: the revision): for
 * each kind, the files whose latest outcome is a real size after with an
 * uncalibrated figure (a trial's or a replacement's: the same output; or the
 * file's own size, when its output would not have been smaller), how many,
 * the sum of their uncalibrated middles and of their real sizes.
 * Entries listed before the kinds were kept have none and are not results.
 * Rows for axis_conversion_run_results_table().  _OF_RUN: the same, $1 a run
 * (its revision's results).
 */
#define AXIS_CONVERSION_RUN_RESULTS_SQL_FOR(revision) \
	"SELECT k.kind, count(*), sum(k.prior_mid)::bigint, sum(coalesce(k.result_size, k.trial_size))::bigint FROM (" \
	AXIS_CONVERSION_RUN_LATEST_SQL_FOR(revision) ") k" \
	" WHERE k.kind IS NOT NULL AND k.prior_mid > 0 AND coalesce(k.result_size, k.trial_size) IS NOT NULL" \
	"  AND (k.state = 'done' OR k.trial_size IS NOT NULL OR k.reason_code = 'not_smaller')" \
	" GROUP BY k.kind"
/* The files a revision settled, and how many saved nothing (the share's
 * numbers): count(*), count(*) FILTER (WHERE ...). */
#define AXIS_CONVERSION_RUN_SETTLED_SQL_FOR(revision) \
	"SELECT count(*), count(*) FILTER (WHERE k.state <> 'done' AND k.trial_size IS NULL) FROM (" \
	AXIS_CONVERSION_RUN_LATEST_SQL_FOR(revision) ") k"
#define AXIS_CONVERSION_RUN_RESULTS_SQL AXIS_CONVERSION_RUN_RESULTS_SQL_FOR("$1::bigint")
#define AXIS_CONVERSION_RUN_RESULTS_SQL_OF_RUN \
	AXIS_CONVERSION_RUN_RESULTS_SQL_FOR("(SELECT x.revision_id FROM conversion_run x WHERE x.id = $1::bigint)")
#define AXIS_CONVERSION_RUN_SETTLED_SQL_OF_RUN \
	AXIS_CONVERSION_RUN_SETTLED_SQL_FOR("(SELECT x.revision_id FROM conversion_run x WHERE x.id = $1::bigint)")

/* The rows of AXIS_CONVERSION_RUN_RESULTS_SQL as a table of the kind to its
 * AxisConversionRunResults (owned by the table). */
GHashTable *
axis_conversion_run_results_table(AxisDbResult *result);

/* The minutes after local midnight of @us. */
gint
axis_conversion_run_minute_of_day(gint64 us);

/* Whether @minute is inside the window [@start, @end) (it may wrap past
 * midnight); always when @start is -1. */
gboolean
axis_conversion_run_in_window(
	gint start,
	gint end,
	gint minute
);

G_END_DECLS

#endif /* AXIS_CONVERSION_RUN_PRIVATE_H */
