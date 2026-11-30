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
 * The results a run's estimates are corrected from ($1: the revision): for
 * each kind, the files done by a run of the revision with an uncalibrated
 * figure and a real size after (a trial's or a replacement's: the same
 * output), each file once (its newest), how many, the sum of their
 * uncalibrated middles and of their real sizes.  Entries listed before the
 * kinds were kept have none and are not results.  Rows for
 * axis_conversion_run_results_table().  _OF_RUN: the same, $1 a run (its
 * revision's results).
 */
#define AXIS_CONVERSION_RUN_RESULTS_SQL_FOR(revision) \
	"SELECT k.kind, count(*), sum(k.prior_mid)::bigint, sum(k.result_size)::bigint FROM (" \
	" SELECT DISTINCT ON (coalesce(e.file_id, -e.id)) e.kind, e.prior_mid, e.result_size" \
	" FROM conversion_run r JOIN conversion_run_entry e ON e.run_id = r.id" \
	" WHERE r.revision_id = " revision " AND e.state = 'done' AND e.kind IS NOT NULL AND e.prior_mid > 0" \
	"  AND e.result_size IS NOT NULL" \
	" ORDER BY coalesce(e.file_id, -e.id), e.settled_at DESC NULLS LAST, e.id DESC) k" \
	" GROUP BY k.kind"
#define AXIS_CONVERSION_RUN_RESULTS_SQL AXIS_CONVERSION_RUN_RESULTS_SQL_FOR("$1::bigint")
#define AXIS_CONVERSION_RUN_RESULTS_SQL_OF_RUN \
	AXIS_CONVERSION_RUN_RESULTS_SQL_FOR("(SELECT x.revision_id FROM conversion_run x WHERE x.id = $1::bigint)")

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
