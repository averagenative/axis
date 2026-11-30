/*
 * axis-conversion-run-estimate.c - a conversion run's estimates corrected
 * from the results of files of the same kind already converted, and the
 * share of files expected to save nothing
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Pure: no clock, no file, no database (tests/test-conversion-run-estimate.c
 * runs it on made-up numbers).  The reasoning is design.md of
 * run-projection-orderings-estimates:
 *
 *  - The reference is the model's uncalibrated middle (its priors), never
 *    the calibrated estimate: the model is calibrated from every verified
 *    conversion's picture (estimate_sample), so a ratio measured against a
 *    calibrated estimate made earlier would correct the same error a second
 *    time once the calibration caught up.  The priors do not move (a change
 *    to them is a new model version, which is part of a file's kind).
 *  - The ratio is of sums (real sizes after over uncalibrated middles), so
 *    that a large file weighs as much as its bytes do, and one odd small
 *    file does not swing it.
 *  - Below the floor the estimate stays the model's, whole.
 *  - What is corrected is the size after; the saving follows from it.  A
 *    corrected size is never below 0 nor above the size now: a conversion
 *    that is not smaller is discarded, so a file never ends larger.
 */

#include "transcode/axis-conversion-run.h"

#include <math.h>

gboolean
axis_conversion_run_results_correct(const AxisConversionRunResults *results)
{
	return results != NULL && results->files >= AXIS_CONVERSION_RUN_CORRECTION_FLOOR && results->prior > 0 &&
		results->actual >= 0;
}

/* @value rounded to a whole number within 0 and @top. */
static gint64
whole(
	gdouble value,
	gint64  top
){
	if (!isfinite(value) || value <= 0)
		return 0;
	if (value >= (gdouble)top)
		return top;
	return MIN((gint64)llround(value), top);
}

gboolean
axis_conversion_run_correct(
	gint64                          size,
	gint64                          prior_mid,
	const AxisConversionRunResults *results,
	gint64                         *corrected
){
	gdouble ratio;

	g_return_val_if_fail(corrected != NULL, FALSE);

	if (!axis_conversion_run_results_correct(results) || prior_mid < 0 || size < 0)
		return FALSE;
	ratio = (gdouble)results->actual / (gdouble)results->prior;
	if (!isfinite(ratio) || ratio < 0)
		return FALSE;
	*corrected = whole((gdouble)prior_mid * ratio, size);
	return TRUE;
}

void
axis_conversion_run_correct_range(
	gint64  size,
	gint64  low,
	gint64  mid,
	gint64  high,
	gint64  corrected,
	gint64 *out_low,
	gint64 *out_high
){
	gint64 top = MAX(size, corrected);
	gdouble ratio;

	g_return_if_fail(out_low != NULL && out_high != NULL);

	corrected = MAX(corrected, 0);
	if (mid <= 0) {
		*out_low = corrected;
		*out_high = corrected;
		return;
	}
	ratio = (gdouble)corrected / (gdouble)mid;
	*out_low = MIN(whole((gdouble)MAX(low, 0) * ratio, top), corrected);
	*out_high = MAX(whole((gdouble)MAX(high, 0) * ratio, top), corrected);
}

gdouble
axis_conversion_run_nothing_share(
	gint64 settled,
	gint64 nothing
){
	if (settled < AXIS_CONVERSION_RUN_CORRECTION_FLOOR || nothing <= 0)
		return 0.0;
	return (gdouble)MIN(nothing, settled) / (gdouble)settled;
}

gint64
axis_conversion_run_expected(
	gint64  saving,
	gdouble share
){
	gdouble kept;

	if (!isfinite(share) || share <= 0)
		return saving;
	if (share >= 1)
		return 0;
	kept = (gdouble)saving * (1.0 - share);
	return isfinite(kept) ? (gint64)llround(kept) : saving;
}
