/*
 * axis-verify-judge.c - the plan and the evidence of checks 5 to 8, and the
 * checks decided from them
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Pure: the figures in, a verdict and the check's sentence out.  Only the
 * daemon calls the judges (a worker reports figures, never a verdict), on
 * figures it measured itself or a worker's that it bound to the files first.
 * The sentences are the ones the checks always wrote.
 */

#include "transcode/axis-verify.h"

#include <math.h>
#include <signal.h>
#include <string.h>

/* ── The plan ───────────────────────────────────────────────────── */

AxisVerifyPlan *
axis_verify_plan_new(void)
{
	return g_new0(AxisVerifyPlan, 1);
}

void
axis_verify_plan_free(AxisVerifyPlan *plan)
{
	if (plan == NULL)
		return;
	g_free(plan->tracks);
	g_free(plan);
}

AxisVerifyPlan *
axis_verify_plan_copy(const AxisVerifyPlan *plan)
{
	AxisVerifyPlan *copy;

	g_return_val_if_fail(plan != NULL, NULL);

	copy = g_new0(AxisVerifyPlan, 1);
	*copy = *plan;
	copy->tracks = plan->n_tracks > 0 ? g_memdup2(plan->tracks, sizeof(AxisVerifyTrack) * plan->n_tracks) : NULL;
	return copy;
}

void
axis_verify_plan_add_track(
	AxisVerifyPlan *plan,
	gint            source,
	guint           output,
	gboolean        aac
){
	g_return_if_fail(plan != NULL);

	plan->tracks = g_renew(AxisVerifyTrack, plan->tracks, plan->n_tracks + 1);
	plan->tracks[plan->n_tracks].source = source;
	plan->tracks[plan->n_tracks].output = output;
	plan->tracks[plan->n_tracks].aac = aac;
	plan->n_tracks++;
}

AxisVerifyPlan *
axis_verify_plan_make(
	const AxisConvertPlan *plan,
	gint64                 duration_ms,
	guint                  points,
	guint                  timeout_ms
){
	g_autoptr(AxisVerifyPlan) out = NULL;
	const AxisConvertStream *picture;
	guint i;

	g_return_val_if_fail(plan != NULL, NULL);

	if (plan->streams == NULL || plan->streams->len == 0)
		return NULL;
	out = axis_verify_plan_new();
	picture = g_ptr_array_index(plan->streams, 0);
	out->picture_source = picture->source;
	out->picture_output = picture->position;
	out->timeout_ms = timeout_ms;
	for (i = 0; i < plan->streams->len; i++) {
		const AxisConvertStream *s = g_ptr_array_index(plan->streams, i);

		/* Copied as packets: an attachment is held in the container's
		 * header and compared by the daemon from it. */
		if (s->action != AXIS_CONVERT_COPY || s->kind == AXIS_STREAM_ATTACHMENT)
			continue;
		axis_verify_plan_add_track(out, s->source, s->position, g_strcmp0(s->codec, "aac") == 0);
	}
	if (points == 0)
		points = 5;
	points = MIN(points, (guint)AXIS_VERIFY_MAX_POINTS);
	if (duration_ms > 0) {
		/* At the instants check 8 always used: a window of at most a
		 * second, centred on k + 0.5 parts of the movie. */
		gdouble seconds = (gdouble)duration_ms / 1000.0;
		gdouble length = MIN(1.0, seconds / (points * 2.0));
		guint k;

		for (k = 0; k < points; k++) {
			gdouble at = MAX(seconds * (k + 0.5) / points - length / 2.0, 0.0);

			out->points[k].start_ms = (gint64)llround(at * 1000.0);
			out->points[k].length_ms = MAX((gint64)llround(length * 1000.0), 1);
		}
		out->n_points = points;
	}
	return g_steal_pointer(&out);
}

static gboolean
refuse(
	gchar       **problem,
	const gchar  *text
){
	if (problem != NULL && *problem == NULL)
		*problem = g_strdup(text);
	return FALSE;
}

gboolean
axis_verify_plan_check(
	const AxisVerifyPlan  *plan,
	gchar                **problem
){
	guint i;

	if (plan == NULL)
		return refuse(problem, "there is no plan of the checks");
	if (plan->picture_source < 0 || plan->picture_source >= AXIS_VERIFY_MAX_TRACKS ||
	    plan->picture_output >= AXIS_VERIFY_MAX_TRACKS)
		return refuse(problem, "the picture's indices are out of range");
	if (plan->n_tracks > AXIS_VERIFY_MAX_TRACKS || (plan->n_tracks > 0 && plan->tracks == NULL))
		return refuse(problem, "there are too many copied tracks");
	for (i = 0; i < plan->n_tracks; i++) {
		guint j;

		if (plan->tracks[i].source < 0 || plan->tracks[i].source >= AXIS_VERIFY_MAX_TRACKS ||
		    plan->tracks[i].output >= AXIS_VERIFY_MAX_TRACKS)
			return refuse(problem, "a copied track's indices are out of range");
		for (j = 0; j < i; j++) {
			if (plan->tracks[j].output == plan->tracks[i].output)
				return refuse(problem, "two copied tracks have the same place in the converted file");
		}
	}
	if (plan->n_points > AXIS_VERIFY_MAX_POINTS)
		return refuse(problem, "there are too many points");
	for (i = 0; i < plan->n_points; i++) {
		if (plan->points[i].start_ms < 0 || plan->points[i].start_ms > AXIS_VERIFY_MAX_START_MS ||
		    plan->points[i].length_ms < 1 || plan->points[i].length_ms > 60000)
			return refuse(problem, "a point is out of range");
	}
	if (plan->timeout_ms < AXIS_VERIFY_MIN_TIMEOUT_MS || plan->timeout_ms > AXIS_VERIFY_MAX_TIMEOUT_MS)
		return refuse(problem, "the time limit is out of range");
	return TRUE;
}

/* ── The evidence ───────────────────────────────────────────────── */

AxisVerifyEvidence *
axis_verify_evidence_new(void)
{
	return g_new0(AxisVerifyEvidence, 1);
}

void
axis_verify_run_clear(AxisVerifyRun *run)
{
	if (run == NULL)
		return;
	g_clear_pointer(&run->said, g_free);
	memset(run, 0, sizeof(*run));
}

void
axis_verify_alone_clear(AxisVerifyAlone *alone)
{
	if (alone == NULL)
		return;
	axis_verify_run_clear(&alone->run);
	g_clear_pointer(&alone->signature, g_free);
	g_clear_pointer(&alone->content, g_free);
	memset(alone, 0, sizeof(*alone));
}

void
axis_verify_evidence_drop_copied(AxisVerifyEvidence *evidence)
{
	guint k;

	g_return_if_fail(evidence != NULL);

	for (k = 0; k < evidence->n_alone; k++) {
		if (evidence->output_alone != NULL)
			axis_verify_alone_clear(&evidence->output_alone[k]);
		if (evidence->source_alone != NULL)
			axis_verify_alone_clear(&evidence->source_alone[k]);
		if (evidence->output_first != NULL)
			axis_verify_alone_clear(&evidence->output_first[k]);
	}
	g_clear_pointer(&evidence->output_alone, g_free);
	g_clear_pointer(&evidence->source_alone, g_free);
	g_clear_pointer(&evidence->output_first, g_free);
	g_clear_pointer(&evidence->times, g_free);
	evidence->n_alone = 0;
	axis_verify_run_clear(&evidence->rest);
	/* The converted file's hashes come from a clean full decode only, as
	 * before the second look. */
	if (evidence->copied && (evidence->decode.status != AXIS_PROBE_RUN_OK || evidence->decode.error_bytes != 0))
		g_clear_pointer(&evidence->output_hashes, g_strfreev);
	evidence->copied = FALSE;
}

void
axis_verify_evidence_drop_spans(AxisVerifyEvidence *evidence)
{
	g_return_if_fail(evidence != NULL);

	g_clear_pointer(&evidence->source_spans, g_free);
	g_clear_pointer(&evidence->output_spans, g_free);
	evidence->n_source_spans = 0;
	evidence->n_output_spans = 0;
	evidence->spanned = FALSE;
}

const AxisVerifySpan *
axis_verify_span_find(
	const AxisVerifySpan *spans,
	guint                 n,
	guint                 index
){
	guint i;

	for (i = 0; spans != NULL && i < n; i++) {
		if (spans[i].index == index)
			return &spans[i];
	}
	return NULL;
}

void
axis_verify_evidence_free(AxisVerifyEvidence *evidence)
{
	guint k;

	if (evidence == NULL)
		return;
	axis_verify_evidence_drop_copied(evidence);
	g_free(evidence->output_digest);
	g_free(evidence->output_sample);
	g_free(evidence->source_sample);
	axis_verify_run_clear(&evidence->decode);
	g_strfreev(evidence->output_hashes);
	/* Measured with the decode, so kept when the second look is dropped
	 * (axis_verify_measure_copied() drops it first); written with it only. */
	g_free(evidence->decode_signature);
	axis_verify_run_clear(&evidence->source_packets.run);
	axis_verify_run_clear(&evidence->output_packets.run);
	axis_verify_evidence_drop_spans(evidence);
	axis_verify_run_clear(&evidence->tracks);
	g_strfreev(evidence->source_hashes);
	for (k = 0; k < AXIS_VERIFY_MAX_POINTS; k++)
		axis_verify_run_clear(&evidence->points[k].run);
	g_free(evidence);
}

/* As axis_probe_run_crashed() says of the runner's result: a signal other
 * than the two the runner's own limits send. */
gboolean
axis_verify_run_crashed(const AxisVerifyRun *run)
{
	g_return_val_if_fail(run != NULL, FALSE);

	return run->status == AXIS_PROBE_RUN_SIGNALLED && run->code != SIGXFSZ && run->code != SIGXCPU;
}

gboolean
axis_verify_run_reportable(const AxisVerifyRun *run)
{
	g_return_val_if_fail(run != NULL, FALSE);

	switch (run->status) {
	case AXIS_PROBE_RUN_OK:
	case AXIS_PROBE_RUN_EXITED:
	case AXIS_PROBE_RUN_TIMEOUT:
	case AXIS_PROBE_RUN_TOO_MUCH:
		return TRUE;
	case AXIS_PROBE_RUN_SIGNALLED:
		return !axis_verify_run_crashed(run);
	default:
		return FALSE;
	}
}

gboolean
axis_verify_evidence_complete(
	const AxisVerifyEvidence *evidence,
	const AxisVerifyPlan     *plan
){
	guint k;

	g_return_val_if_fail(evidence != NULL && plan != NULL, FALSE);

	if (!evidence->decoded || !evidence->counted || !evidence->hashed || evidence->n_points != plan->n_points)
		return FALSE;
	if (!axis_verify_run_reportable(&evidence->decode) || !axis_verify_run_reportable(&evidence->tracks) ||
	    !axis_verify_run_reportable(&evidence->source_packets.run) ||
	    !axis_verify_run_reportable(&evidence->output_packets.run))
		return FALSE;
	for (k = 0; k < evidence->n_points; k++) {
		if (!axis_verify_run_reportable(&evidence->points[k].run))
			return FALSE;
	}
	if (evidence->spanned &&
	    (!evidence->source_packets.read || !evidence->output_packets.read ||
	     evidence->n_source_spans > AXIS_VERIFY_MAX_TRACKS || evidence->n_output_spans > AXIS_VERIFY_MAX_TRACKS ||
	     (evidence->n_source_spans > 0 && evidence->source_spans == NULL) ||
	     (evidence->n_output_spans > 0 && evidence->output_spans == NULL)))
		return FALSE;
	if (evidence->copied) {
		if (!axis_verify_run_reportable(&evidence->rest) || evidence->n_alone != plan->n_tracks ||
		    (evidence->n_alone > 0 && (evidence->output_alone == NULL || evidence->source_alone == NULL ||
		                               evidence->output_first == NULL || evidence->times == NULL)))
			return FALSE;
		for (k = 0; k < evidence->n_alone; k++) {
			if ((evidence->output_alone[k].measured && !axis_verify_run_reportable(&evidence->output_alone[k].run)) ||
			    (evidence->source_alone[k].measured && !axis_verify_run_reportable(&evidence->source_alone[k].run)) ||
			    (evidence->output_first[k].measured && !axis_verify_run_reportable(&evidence->output_first[k].run)))
				return FALSE;
		}
	}
	return TRUE;
}

/* Whether a track decoded alone agrees with itself: @whole, a decode to its
 * end (its standard error kept up to the alone cap, its packets listed);
 * otherwise the decode that stops at its first error (kept up to the
 * decode's cap, nothing listed). */
static gboolean
alone_fits(
	const AxisVerifyAlone  *alone,
	gboolean                whole,
	gchar                 **problem
){
	guint64 cap = whole ? AXIS_VERIFY_ALONE_ERROR_CAP : AXIS_VERIFY_ERROR_CAP;

	if (!alone->measured) {
		if (alone->run.status != AXIS_PROBE_RUN_OK || alone->run.error_bytes != 0 || alone->run.said != NULL ||
		    alone->dts != 0 || alone->other_bytes != 0 || alone->signature != NULL || alone->listed ||
		    alone->packets != 0 || alone->time_base_num != 0 || alone->time_base_den != 0 || alone->content != NULL)
			return refuse(problem, "a track not decoded alone has figures of a decode");
		return TRUE;
	}
	/* A signature only of what was said, whole; lines counted only then. */
	if ((alone->signature == NULL && alone->dts != 0) ||
	    (alone->signature != NULL && (alone->run.error_bytes == 0 || alone->run.error_bytes >= cap)) ||
	    alone->other_bytes > alone->run.error_bytes ||
	    (guint64)alone->dts * AXIS_VERIFY_EQUAL_DTS_LINE_MIN > alone->run.error_bytes)
		return refuse(problem, "a track decoded alone has figures that do not agree");
	/* A list only of a decode to the end that ended well, and whole. */
	if (alone->listed) {
		if (!whole || alone->run.status != AXIS_PROBE_RUN_OK || alone->packets == 0 ||
		    alone->packets > (guint64)AXIS_VERIFY_MAX_COUNT || alone->time_base_num <= 0 || alone->time_base_den <= 0 ||
		    alone->content == NULL || strlen(alone->content) != 64)
			return refuse(problem, "a track's packet list has figures that do not agree");
	} else if (alone->packets != 0 || alone->time_base_num != 0 || alone->time_base_den != 0 || alone->content != NULL) {
		return refuse(problem, "a track's packet list has figures that do not agree");
	}
	return TRUE;
}

static gboolean
clean_run(const AxisVerifyRun *run)
{
	return run->status == AXIS_PROBE_RUN_OK && run->error_bytes == 0;
}

/* Whether the copied part of @evidence agrees with itself and @plan. */
static gboolean
copied_fits(
	const AxisVerifyEvidence  *evidence,
	const AxisVerifyPlan      *plan,
	gchar                    **problem
){
	gboolean rest_clean = clean_run(&evidence->rest);
	gboolean any = FALSE;
	guint k;

	if (!evidence->copied)
		return TRUE;
	if (plan->n_tracks == 0 || clean_run(&evidence->decode))
		return refuse(problem, "there is a second look at the decode where it was not to be made");
	if (evidence->n_alone != plan->n_tracks)
		return refuse(problem, "the second look at the decode has another number of tracks than the plan copies");
	for (k = 0; k < evidence->n_alone; k++) {
		const AxisVerifyAlone *out = &evidence->output_alone[k];
		const AxisVerifyAlone *src = &evidence->source_alone[k];
		const AxisVerifyAlone *first = &evidence->output_first[k];
		const AxisVerifyTimes *times = &evidence->times[k];
		gboolean failed = out->measured && !clean_run(&out->run);

		if (!alone_fits(out, TRUE, problem) || !alone_fits(src, TRUE, problem) || !alone_fits(first, FALSE, problem))
			return FALSE;
		/* Alone only after a clean decode without the copied tracks; the
		 * original, and the converted file's track to its first error, only
		 * where the converted file's track was not clean; the original's
		 * before the other. */
		if ((out->measured && !rest_clean) || (src->measured && !failed) || (first->measured && !src->measured))
			return refuse(problem, "a track was decoded alone where it was not to be");
		/* Times compared only of two lists. */
		if (times->compared ? (!out->listed || !src->listed || times->largest_ns > (guint64)AXIS_VERIFY_MAX_COUNT ||
		                       times->unmatched / 3 > src->packets) :
		    (times->largest_ns != 0 || times->unmatched != 0))
			return refuse(problem, "a track's packet times were compared where they could not be");
		any = any || src->measured;
	}
	if (any && !evidence->hashed)
		return refuse(problem, "the original's tracks were not hashed for the comparison");
	/* The full decode's words signed only of what it said, whole. */
	if (evidence->decode_signature != NULL &&
	    (evidence->decode.error_bytes == 0 || evidence->decode.error_bytes >= AXIS_VERIFY_ERROR_CAP ||
	     strlen(evidence->decode_signature) != 64))
		return refuse(problem, "the decode's signature does not agree with what it said");
	return TRUE;
}

/* Whether one file's spans fit what a listing gives and its picture's count,
 * read in the same listing: each stream once, its counts, its clock, its
 * figures within their bounds and, without a timed packet, none.  How its
 * times lie against each other is judged with the streams check 6 measures
 * (axis_verify_judge_spans()), within the rounding of each figure: a stream
 * the conversion does not keep is not judged, so its times refuse nothing. */
static gboolean
spans_fit(
	const AxisVerifySpan   *spans,
	guint                   n,
	gint                    picture,
	const AxisVerifyCount  *count,
	gchar                 **problem
){
	gboolean picture_seen = FALSE;
	guint i;
	guint j;

	for (i = 0; i < n; i++) {
		const AxisVerifySpan *s = &spans[i];
		gboolean clock = s->time_base_num > 0 && s->time_base_den > 0;

		for (j = 0; j < i; j++) {
			if (spans[j].index == s->index)
				return refuse(problem, "a stream's packets are measured twice");
		}
		if (s->index > AXIS_VERIFY_MAX_STREAM_INDEX || s->packets > (guint64)AXIS_VERIFY_MAX_COUNT ||
		    s->timed > s->packets || (!clock && (s->time_base_num != 0 || s->time_base_den != 0)) ||
		    (s->timed > 0 && !clock))
			return refuse(problem, "a stream's packet figures do not agree");
		if (s->timed == 0) {
			if (s->start_ns != 0 || s->latest_ns != 0 || s->end_ns != 0 || s->last_ns != 0 || s->common_ns != 0 ||
			    s->largest_ns != 0)
				return refuse(problem, "a stream's packet figures do not agree");
		} else if (s->last_ns < 0 || s->common_ns < 0 || s->largest_ns > (gint64)AXIS_VERIFY_MAX_COUNT ||
		           s->start_ns < -(gint64)AXIS_VERIFY_MAX_COUNT || s->latest_ns < -(gint64)AXIS_VERIFY_MAX_COUNT ||
		           s->latest_ns > (gint64)AXIS_VERIFY_MAX_COUNT || s->end_ns < -(gint64)AXIS_VERIFY_MAX_COUNT ||
		           s->end_ns > (gint64)AXIS_VERIFY_MAX_COUNT) {
			return refuse(problem, "a stream's packet figures do not agree");
		}
		if (picture >= 0 && s->index == (guint)picture) {
			picture_seen = TRUE;
			if (s->packets != count->count)
				return refuse(problem, "the picture's packets are counted otherwise in the same listing");
		}
	}
	if (!picture_seen && count->count != 0)
		return refuse(problem, "the picture's packets are counted otherwise in the same listing");
	return TRUE;
}

static gboolean
hashes_fit(
	gchar      **hashes,
	guint        n,
	gchar      **problem
){
	guint i;

	if (hashes == NULL)
		return TRUE;
	if (g_strv_length(hashes) != n)
		return refuse(problem, "the number of track hashes is not the number of copied tracks");
	for (i = 0; i < n; i++) {
		const gchar *h = hashes[i];
		guint j;

		for (j = 0; h[j] != '\0'; j++) {
			if (!g_ascii_isxdigit(h[j]) || g_ascii_isupper(h[j]))
				return refuse(problem, "a track hash is not a SHA-256 in hexadecimal");
		}
		if (j != 64)
			return refuse(problem, "a track hash is not a SHA-256 in hexadecimal");
	}
	return TRUE;
}

gboolean
axis_verify_evidence_fits(
	const AxisVerifyEvidence  *evidence,
	const AxisVerifyPlan      *plan,
	gint64                     output_size,
	gint64                     source_size,
	gchar                    **problem
){
	guint k;

	if (evidence == NULL || plan == NULL)
		return refuse(problem, "there are no measurements");
	if (!axis_verify_evidence_complete(evidence, plan))
		return refuse(problem, "the measurements are not all there, or one did not end in a way a measurement may");
	if (!hashes_fit(evidence->output_hashes, plan->n_tracks, problem) ||
	    !hashes_fit(evidence->source_hashes, plan->n_tracks, problem))
		return FALSE;
	/* Hashes come only from a run that ended cleanly (one that did not gives
	 * none), and only for a plan that copies tracks. */
	if (plan->n_tracks == 0 && (evidence->output_hashes != NULL || evidence->source_hashes != NULL))
		return refuse(problem, "there are track hashes where the plan copies no track");
	/* The converted file's hashes come from a clean full decode, or from a
	 * clean decode without its copied tracks (check 5's second look). */
	if (evidence->output_hashes != NULL &&
	    (evidence->decode.status != AXIS_PROBE_RUN_OK || evidence->decode.error_bytes != 0) &&
	    (!evidence->copied || evidence->rest.status != AXIS_PROBE_RUN_OK || evidence->rest.error_bytes != 0))
		return refuse(problem, "the decode's hashes are there without a clean decode");
	if (!copied_fits(evidence, plan, problem))
		return FALSE;
	if (evidence->source_hashes != NULL &&
	    (evidence->tracks.status != AXIS_PROBE_RUN_OK || evidence->tracks.error_bytes != 0))
		return refuse(problem, "the original's hashes are there without a clean run");
	/* A packet's data is in the file: no more bytes than the file has. */
	if (evidence->source_packets.read && (evidence->source_packets.run.status != AXIS_PROBE_RUN_OK ||
	                                      evidence->source_packets.bytes > (guint64)MAX(source_size, 0)))
		return refuse(problem, "the original's packet count is not plausible");
	if (evidence->output_packets.read && (evidence->output_packets.run.status != AXIS_PROBE_RUN_OK ||
	                                      evidence->output_packets.bytes > (guint64)MAX(output_size, 0)))
		return refuse(problem, "the converted file's packet count is not plausible");
	if (evidence->spanned &&
	    (!spans_fit(evidence->source_spans, evidence->n_source_spans, plan->picture_source, &evidence->source_packets,
	                problem) ||
	     !spans_fit(evidence->output_spans, evidence->n_output_spans, (gint)plan->picture_output,
	                &evidence->output_packets, problem)))
		return FALSE;
	for (k = 0; k < evidence->n_points; k++) {
		const AxisVerifyPicture *p = &evidence->points[k];

		if (p->read && (p->run.status != AXIS_PROBE_RUN_OK || p->frames == 0 || !isfinite(p->lowest) ||
		                p->lowest < -1.0 || p->lowest > 1.0))
			return refuse(problem, "a point's similarity is not plausible");
	}
	return TRUE;
}

/* ── Words ──────────────────────────────────────────────────────── */

static const struct
{
	AxisProbeRunStatus  status;
	const gchar        *word;
} status_words[] = {
	{ AXIS_PROBE_RUN_OK, "ok" },
	{ AXIS_PROBE_RUN_EXITED, "exited" },
	{ AXIS_PROBE_RUN_SIGNALLED, "signalled" },
	{ AXIS_PROBE_RUN_TIMEOUT, "timeout" },
	{ AXIS_PROBE_RUN_TOO_MUCH, "too-much" },
	{ AXIS_PROBE_RUN_CANCELLED, "cancelled" },
	{ AXIS_PROBE_RUN_SPAWN_FAILED, "spawn-failed" },
	{ AXIS_PROBE_RUN_UNKILLABLE, "unkillable" }
};

const gchar *
axis_verify_status_to_string(AxisProbeRunStatus status)
{
	guint i;

	for (i = 0; i < G_N_ELEMENTS(status_words); i++) {
		if (status_words[i].status == status)
			return status_words[i].word;
	}
	return "spawn-failed";
}

gboolean
axis_verify_status_from_string(
	const gchar        *text,
	AxisProbeRunStatus *status
){
	guint i;

	for (i = 0; text != NULL && i < G_N_ELEMENTS(status_words); i++) {
		if (strcmp(status_words[i].word, text) == 0) {
			*status = status_words[i].status;
			return TRUE;
		}
	}
	return FALSE;
}

/* ── The null muxer's equal timestamps (or one step back) ───────── */

#define EQUAL_DTS_START  "[null @ 0x"
#define EQUAL_DTS_MIDDLE "] Application provided invalid, non monotonically increasing dts to muxer in stream "

/* The shortest such line: one hex digit, stream 0, "0 >= 0" (or "1 >= 0"),
 * a newline.  The longest: sixteen hex digits, the highest stream there is,
 * and two numbers of the most characters a 64-bit one is written in (a step
 * back, "-9223372036854775807 >= -9223372036854775808", is no longer). */
G_STATIC_ASSERT(AXIS_VERIFY_EQUAL_DTS_LINE_MIN ==
	sizeof(EQUAL_DTS_START) - 1 + 1 + sizeof(EQUAL_DTS_MIDDLE) - 1 + sizeof("0: 0 >= 0\n") - 1);
G_STATIC_ASSERT(AXIS_VERIFY_MAX_TRACKS <= 1000);
G_STATIC_ASSERT(AXIS_VERIFY_EQUAL_DTS_LINE_MAX ==
	sizeof(EQUAL_DTS_START) - 1 + 16 + sizeof(EQUAL_DTS_MIDDLE) - 1 +
	sizeof("511: -9223372036854775808 >= -9223372036854775808\n") - 1);

/* Takes @word at *@at. */
static gboolean
take(
	const gchar **at,
	const gchar  *end,
	const gchar  *word
){
	gsize n = strlen(word);

	if ((gsize)(end - *at) < n || memcmp(*at, word, n) != 0)
		return FALSE;
	*at += n;
	return TRUE;
}

/* Takes a whole number as ffmpeg writes one ("%" PRId64): an optional minus,
 * then 0 alone or digits that do not start with 0, within 64 bits. */
static gboolean
take_number(
	const gchar **at,
	const gchar  *end,
	gboolean      sign,
	gint64       *value
){
	const gchar *p = *at;
	gboolean minus = FALSE;
	guint64 v = 0;
	guint digits = 0;

	if (sign && p < end && *p == '-') {
		minus = TRUE;
		p++;
	}
	if (p >= end || !g_ascii_isdigit(*p))
		return FALSE;
	if (*p == '0') {
		/* 0 alone, and never "-0". */
		p++;
		if (minus || (p < end && g_ascii_isdigit(*p)))
			return FALSE;
		*at = p;
		*value = 0;
		return TRUE;
	}
	for (; p < end && g_ascii_isdigit(*p); p++) {
		if (++digits > 19)
			return FALSE;
		v = v * 10 + (guint64)(*p - '0');
	}
	if (v > (guint64)G_MAXINT64 + (minus ? 1u : 0u))
		return FALSE;
	*value = minus ? (gint64)(0 - v) : (gint64)v;
	*at = p;
	return TRUE;
}

/* The null muxer's line about a timestamp that did not increase, whole:
 * its two timestamps. */
static gboolean
dts_line_parse(
	const gchar *line,
	gsize        length,
	gint64      *previous,
	gint64      *current
){
	const gchar *at = line;
	const gchar *end = line + length;
	gint64 stream = 0;
	guint hex = 0;

	if (line == NULL || !take(&at, end, EQUAL_DTS_START))
		return FALSE;
	/* The context's address, as glibc writes %p. */
	for (; at < end && (g_ascii_isdigit(*at) || (*at >= 'a' && *at <= 'f')); at++) {
		if (++hex > 16)
			return FALSE;
	}
	if (hex == 0 || !take(&at, end, EQUAL_DTS_MIDDLE) ||
	    !take_number(&at, end, FALSE, &stream) || stream >= AXIS_VERIFY_MAX_TRACKS || !take(&at, end, ": ") ||
	    !take_number(&at, end, TRUE, previous) || !take(&at, end, " >= ") ||
	    !take_number(&at, end, TRUE, current))
		return FALSE;
	return at == end;
}

gboolean
axis_verify_equal_dts_line(
	const gchar *line,
	gsize        length
){
	gint64 previous = 0;
	gint64 current = 0;

	if (!dts_line_parse(line, length, &previous, &current))
		return FALSE;
	/* The same timestamp, or one step before it: previous is current + 1,
	 * written so that nothing overflows (previous > current, so previous is
	 * above G_MININT64 and previous - 1 is a number). */
	return previous == current || (previous > current && previous - 1 == current);
}

gboolean
axis_verify_dts_line(
	const gchar *line,
	gsize        length
){
	gint64 previous = 0;
	gint64 current = 0;

	return dts_line_parse(line, length, &previous, &current) && previous >= current;
}

gboolean
axis_verify_said_equal_dts(const gchar *said)
{
	const gchar *at = said;
	guint hex = 0;

	if (said == NULL || !g_str_has_prefix(said, EQUAL_DTS_START))
		return FALSE;
	at += strlen(EQUAL_DTS_START);
	for (; g_ascii_isdigit(*at) || (*at >= 'a' && *at <= 'f'); at++) {
		if (++hex > 16)
			return FALSE;
	}
	return hex > 0 && g_str_has_prefix(at, EQUAL_DTS_MIDDLE);
}

void
axis_verify_errors_classify(
	const guint8  *data,
	gsize          length,
	gsize          cap,
	guint         *equal_dts,
	guint64       *other_bytes,
	gchar        **others
){
	GString *rest = NULL;
	gsize at = 0;

	g_return_if_fail(equal_dts != NULL && other_bytes != NULL);

	*equal_dts = 0;
	*other_bytes = data != NULL ? length : 0;
	if (others != NULL)
		*others = NULL;
	if (data == NULL || length == 0 || length >= cap)
		return;
	*other_bytes = 0;
	while (at < length) {
		const guint8 *newline = memchr(data + at, '\n', length - at);
		gsize line = newline != NULL ? (gsize)(newline - (data + at)) : length - at;
		gsize taken = newline != NULL ? line + 1 : line;

		/* A last line without its newline was not finished. */
		if (newline != NULL && axis_verify_equal_dts_line((const gchar *)data + at, line)) {
			(*equal_dts)++;
		} else {
			*other_bytes += taken;
			if (others != NULL) {
				if (rest == NULL)
					rest = g_string_new(NULL);
				g_string_append_len(rest, (const gchar *)data + at, (gssize)taken);
			}
		}
		at += taken;
	}
	if (others != NULL && rest != NULL)
		*others = g_string_free(rest, FALSE);
}

/* ── Judging ────────────────────────────────────────────────────── */

/* What a run said: its standard error, cleaned, or how it ended. */
static const gchar *
said(const AxisVerifyRun *run)
{
	return run->said != NULL ? run->said : axis_probe_run_status_describe(run->status);
}

static gboolean
clean(const AxisVerifyRun *run)
{
	return run->status == AXIS_PROBE_RUN_OK && run->error_bytes == 0;
}

/* What a line axis_verify_equal_dts_line() takes says, in the check's
 * sentences. */
#define EQUAL_DTS_SAID "a decoded frame's timestamp is the same as the one before it or one step earlier"

/* "once", "3 times". */
static gchar *
times_text(guint n)
{
	return n == 1 ? g_strdup("once") : g_strdup_printf("%u times", n);
}

/* 5 */
gboolean
axis_verify_judge_whole(
	const AxisVerifyEvidence  *evidence,
	gchar                    **detail
){
	return axis_verify_judge_decode(evidence, 0, detail);
}

gboolean
axis_verify_judge_decode(
	const AxisVerifyEvidence  *evidence,
	guint                      equal_dts_max,
	gchar                    **detail
){
	const AxisVerifyRun *run;
	g_autofree gchar *times = NULL;

	g_return_val_if_fail(evidence != NULL && detail != NULL, FALSE);

	run = &evidence->decode;
	if (!evidence->decoded) {
		*detail = g_strdup("A complete decode of the picture and the sound did not end cleanly: it was not made.");
		return FALSE;
	}
	if (clean(run)) {
		*detail = g_strdup("The picture and every sound track decode from start to end without an error.");
		return TRUE;
	}
	/* A conversion allows nothing; a run that did not end well is not
	 * excused by anything it said. */
	if (equal_dts_max == 0 || run->status != AXIS_PROBE_RUN_OK) {
		*detail = g_strdup_printf("A complete decode of the picture and the sound did not end cleanly: %s", said(run));
		return FALSE;
	}
	times = times_text(run->equal_dts);
	/* Cut: what came after the cap could have been anything. */
	if (run->error_bytes >= AXIS_VERIFY_ERROR_CAP) {
		*detail = g_strdup_printf("A complete decode of the picture and the sound did not end cleanly: ffmpeg wrote "
			"more on its standard error than the %u KiB Axis keeps, so not all of what it said could be read: %s",
			AXIS_VERIFY_ERROR_CAP / 1024, said(run));
		return FALSE;
	}
	if (run->equal_dts == 0 || run->other_bytes > 0) {
		if (run->equal_dts == 0)
			*detail = g_strdup_printf("A complete decode of the picture and the sound did not end cleanly: %s",
				said(run));
		else
			*detail = g_strdup_printf("A complete decode of the picture and the sound did not end cleanly: %s (It "
				"also said %s that " EQUAL_DTS_SAID ", which alone is allowed up to %u times.)", said(run), times,
				equal_dts_max);
		return FALSE;
	}
	if (run->equal_dts > equal_dts_max) {
		*detail = g_strdup_printf("A complete decode of the picture and the sound did not end cleanly: it said %s that "
			EQUAL_DTS_SAID ", more than the %u times allowed (%s)", times, equal_dts_max, said(run));
		return FALSE;
	}
	*detail = g_strdup_printf("The picture and every sound track decode from start to end without an error. ffmpeg "
		"said %s that " EQUAL_DTS_SAID ", which happens where two pieces of a title are joined; up to %u times are "
		"allowed.", times, equal_dts_max);
	return TRUE;
}

/* 5, a conversion's: its second look at copied tracks */

/* A sound codec as a person reads it ("E-AC-3"); others in capitals. */
static gchar *
codec_word(const gchar *codec)
{
	static const gchar *const words[][2] = {
		{ "eac3", "E-AC-3" }, { "ac3", "AC-3" }, { "aac", "AAC" }, { "dts", "DTS" }, { "truehd", "TrueHD" },
		{ "mlp", "MLP" }, { "mp3", "MP3" }, { "mp2", "MP2" }, { "flac", "FLAC" }, { "opus", "Opus" },
		{ "vorbis", "Vorbis" }, { "alac", "ALAC" }, { "mjpeg", "JPEG" }, { "png", "PNG" }, { NULL, NULL }
	};
	guint i;

	if (codec == NULL || codec[0] == '\0')
		return g_strdup("of an unknown kind");
	if (g_str_has_prefix(codec, "pcm_"))
		return g_strdup("PCM");
	for (i = 0; words[i][0] != NULL; i++) {
		if (strcmp(words[i][0], codec) == 0)
			return g_strdup(words[i][1]);
	}
	return g_ascii_strup(codec, -1);
}

gboolean
axis_verify_said_names_picture(
	const AxisVerifyRun *run,
	guint                picture_output
){
	g_autofree gchar *mark = NULL;

	g_return_val_if_fail(run != NULL, FALSE);

	mark = g_strdup_printf("[vist#0:%u/", picture_output);
	return run->said != NULL && strstr(run->said, mark) != NULL;
}

/* The plan's stream at @output of the converted file, or NULL. */
static const AxisConvertStream *
stream_at(
	const AxisConvertPlan *plan,
	guint                  output
){
	const AxisConvertStream *s = NULL;
	guint i;

	for (i = 0; plan != NULL && plan->streams != NULL && i < plan->streams->len; i++) {
		const AxisConvertStream *x = g_ptr_array_index(plan->streams, i);

		if (x->position == output)
			s = x;
	}
	return s;
}

/* "Sound track 2 (E-AC-3)": the plan's stream at @output of the converted
 * file, by its number in the original counted from 1 (as the Matroska
 * tools number tracks). */
static gchar *
track_name(
	const AxisConvertPlan *plan,
	const AxisVerifyTrack *track
){
	const AxisConvertStream *s = stream_at(plan, track->output);
	g_autofree gchar *codec = NULL;
	const gchar *kind;

	codec = codec_word(s != NULL ? s->codec : NULL);
	kind = s == NULL ? "Track" : s->kind == AXIS_STREAM_AUDIO ? "Sound track" : s->kind == AXIS_STREAM_VIDEO ?
		"Picture track" : s->kind == AXIS_STREAM_SUBTITLE ? "Subtitle track" : "Track";
	return g_strdup_printf("%s %d (%s)", kind, track->source + 1, codec);
}

/* What a run said, at most @chars characters of it. */
static gchar *
said_short(
	const AxisVerifyRun *run,
	guint                chars
){
	g_autofree gchar *text = g_strchomp(g_strdup(said(run)));

	if (g_utf8_strlen(text, -1) <= (glong)chars)
		return g_steal_pointer(&text);
	{
		g_autofree gchar *cut = g_utf8_substring(text, 0, chars);

		return g_strdup_printf("%s...", g_strchomp(cut));
	}
}

/* Whether @out (a copied track alone in the converted file) fails as @src
 * (the same track alone in the original) does: both ended by themselves in
 * the same way, neither said more than Axis keeps, and they said the same
 * once addresses, stream numbers and timestamps are taken out (the same
 * decode errors of the same data), or both said nothing but that timestamps
 * did not increase, the converted file no more often than the original
 * (whose times the caller compares as well: they must be the original's). */
static gboolean
same_fault(
	const AxisVerifyAlone *out,
	const AxisVerifyAlone *src
){
	if (!out->measured || !src->measured || clean(&src->run) || clean(&out->run))
		return FALSE;
	if (out->run.status != src->run.status || out->run.code != src->run.code ||
	    (out->run.status != AXIS_PROBE_RUN_OK && out->run.status != AXIS_PROBE_RUN_EXITED))
		return FALSE;
	if (out->signature == NULL || src->signature == NULL)
		return FALSE;
	if (g_ascii_strcasecmp(out->signature, src->signature) == 0)
		return TRUE;
	return out->other_bytes == 0 && src->other_bytes == 0 && out->dts > 0 && out->dts <= src->dts;
}

/* A run that ended by itself, well or not: not stopped by a limit. */
static gboolean
ended(const AxisVerifyRun *run)
{
	return run->status == AXIS_PROBE_RUN_OK || run->status == AXIS_PROBE_RUN_EXITED;
}

/* One tick of a clock, in nanoseconds. */
static gdouble
tick_ns(
	gint num,
	gint den
){
	return den > 0 ? (gdouble)num * 1e9 / (gdouble)den : G_MAXDOUBLE;
}

/* Nanoseconds as the sentences write them, in milliseconds to the
 * nanosecond: "1", "0.020834", "3000". */
static gchar *
ms_text(gdouble ns)
{
	gchar buffer[G_ASCII_DTOSTR_BUF_SIZE];
	gchar *text = g_strdup(g_ascii_formatd(buffer, sizeof(buffer), "%.6f", ns / 1e6));
	gsize n = strlen(text);

	while (n > 0 && text[n - 1] == '0')
		text[--n] = '\0';
	if (n > 0 && text[n - 1] == '.')
		text[--n] = '\0';
	return text;
}

/*
 * Why the packets of copied track @k, failing in both files the same way,
 * are not shown to be the original's, or %NULL when they are: as many in
 * both lists, with the same sizes and CRCs in order, the same data by its
 * SHA-256 (check 7's), and the same times.  The times are compared
 * relative to each track's first packet, so that a remux that moves the
 * whole track (the start of a file made 0) changes nothing, and within one
 * tick of the coarser of the two clocks: a remux puts every timestamp on
 * its container's clock, and so moves it by up to half a tick (an MP4's
 * AAC at 1/48000 in Matroska's milliseconds: 42.667 ms is 43), and a
 * duration by up to a tick (Matroska's 34.83 ms is 34 ms); a timestamp a
 * conversion moves part-way, or packets put on one timestamp, are seconds
 * apart.  A clock coarser than AXIS_VERIFY_TICK_MAX_NS is not compared.
 */
static gchar *
packets_differ(
	const AxisVerifyEvidence *evidence,
	const AxisVerifyPlan     *checks,
	guint                     k
){
	const AxisVerifyAlone *out = &evidence->output_alone[k];
	const AxisVerifyAlone *src = &evidence->source_alone[k];
	const AxisVerifyTimes *times = evidence->times != NULL ? &evidence->times[k] : NULL;
	gdouble tick;

	if (!out->listed || !src->listed || times == NULL || !times->compared || out->content == NULL ||
	    src->content == NULL)
		return g_strdup("its packets could not be listed whole in both files to compare them with the original's");
	if (out->packets != src->packets)
		return g_strdup_printf("it has %" G_GUINT64_FORMAT " packets and the same track of the original %"
			G_GUINT64_FORMAT, out->packets, src->packets);
	if (g_ascii_strcasecmp(out->content, src->content) != 0)
		return g_strdup("its packets are not the original's (their sizes or CRCs differ, packet by packet), so it is "
			"not shown to be no worse");
	if (evidence->output_hashes == NULL || evidence->source_hashes == NULL ||
	    g_strv_length(evidence->output_hashes) != checks->n_tracks ||
	    g_strv_length(evidence->source_hashes) != checks->n_tracks)
		return g_strdup("its packets could not be compared with the original's");
	if (g_ascii_strcasecmp(evidence->output_hashes[k], evidence->source_hashes[k]) != 0)
		return g_strdup_printf("its packets are not the original's (SHA-256 %.12s... in the converted file, %.12s... "
			"in the original), so it is not shown to be no worse", evidence->output_hashes[k],
			evidence->source_hashes[k]);
	tick = MAX(tick_ns(out->time_base_num, out->time_base_den), tick_ns(src->time_base_num, src->time_base_den));
	if (tick > (gdouble)AXIS_VERIFY_TICK_MAX_NS) {
		g_autofree gchar *ms = ms_text(tick);

		return g_strdup_printf("its packets' times are kept on a clock that ticks only every %s ms, too coarse to "
			"compare them with the original's", ms);
	}
	if (times->unmatched > 0)
		return g_strdup_printf("%" G_GUINT64_FORMAT " of its packets' timestamps or durations are known in one file "
			"and not in the other", times->unmatched);
	if ((gdouble)times->largest_ns > ceil(tick)) {
		g_autofree gchar *by = ms_text((gdouble)times->largest_ns);
		g_autofree gchar *allowed = ms_text(ceil(tick));

		return g_strdup_printf("its packets' times are not the original's: a timestamp or a duration, from the "
			"track's first packet, differs by up to %s ms, more than the %s ms that putting it on a container's "
			"clock explains", by, allowed);
	}
	return NULL;
}

/* Whether what the full decode said is what excused copied track @k said
 * decoded alone up to its first error, of the same track, ending the same
 * way: then nothing the full decode said is unexplained. */
static gboolean
decode_tied(
	const AxisVerifyEvidence *evidence,
	guint                     k
){
	const AxisVerifyAlone *first = &evidence->output_first[k];

	return evidence->decode_signature != NULL && first->measured && first->signature != NULL &&
		first->run.status == evidence->decode.status && first->run.code == evidence->decode.code &&
		g_ascii_strcasecmp(first->signature, evidence->decode_signature) == 0;
}

gboolean
axis_verify_judge_whole_copied(
	const AxisVerifyEvidence  *evidence,
	const AxisVerifyPlan      *checks,
	const AxisConvertPlan     *plan,
	gchar                    **detail,
	gchar                    **damaged
){
	g_autofree gchar *first = NULL;
	GString *note;
	GString *said_here;
	gboolean passed;
	gboolean tied = FALSE;
	guint failed = 0;
	guint k;

	g_return_val_if_fail(evidence != NULL && detail != NULL, FALSE);

	if (damaged != NULL)
		*damaged = NULL;
	passed = axis_verify_judge_whole(evidence, &first);
	if (passed || !evidence->copied || checks == NULL || checks->n_tracks == 0 ||
	    evidence->n_alone != checks->n_tracks || evidence->output_alone == NULL || evidence->source_alone == NULL ||
	    evidence->output_first == NULL || evidence->times == NULL) {
		*detail = g_steal_pointer(&first);
		return passed;
	}
	/* What the decode said ends in a space where it ended a line. */
	g_strchomp(first);
	/* A decode stopped by a limit, or one whose fault is the picture's: a
	 * rejection as before (the second look is not made for it, and a
	 * worker's that says otherwise is not believed). */
	if ((evidence->decode.status != AXIS_PROBE_RUN_OK && evidence->decode.status != AXIS_PROBE_RUN_EXITED) ||
	    axis_verify_said_names_picture(&evidence->decode, checks->picture_output)) {
		*detail = g_steal_pointer(&first);
		return FALSE;
	}
	if (!clean(&evidence->rest)) {
		*detail = g_strdup_printf("%s Decoded again without its copied tracks, the picture and the tracks made anew did "
			"not end cleanly either: %s", first, said(&evidence->rest));
		return FALSE;
	}
	note = g_string_new(NULL);
	said_here = g_string_new(NULL);
	for (k = 0; k < checks->n_tracks; k++) {
		const AxisVerifyAlone *out = &evidence->output_alone[k];
		const AxisVerifyAlone *src = &evidence->source_alone[k];
		const AxisConvertStream *stream = stream_at(plan, checks->tracks[k].output);
		g_autofree gchar *name = NULL;
		g_autofree gchar *here = NULL;
		g_autofree gchar *there = NULL;
		const gchar *why = NULL;
		g_autofree gchar *why_text = NULL;

		if (!out->measured) {
			*detail = g_strdup_printf("%s Its copied tracks could not all be decoded apart to see which failed.", first);
			goto fail;
		}
		if (clean(&out->run))
			continue;
		failed++;
		name = track_name(plan, &checks->tracks[k]);
		here = said_short(&out->run, 160);
		if (checks->tracks[k].output == checks->picture_output || stream == NULL || stream->kind == AXIS_STREAM_VIDEO)
			why = "a picture track that does not decode cleanly is not excused, damaged in the original or not";
		/* The full decode reads the picture and the sound only: a copied
		 * track of another kind that fails is not one of its faults, and
		 * is not excused. */
		else if (stream->kind != AXIS_STREAM_AUDIO)
			why = "only a copied sound track is excused, since the full decode reads only the picture and the sound";
		/* A run stopped by a limit (time, output, a signal) measured only
		 * part of the track. */
		else if (!ended(&out->run)) {
			why_text = g_strdup_printf("its decode to the end %s, so it could not be compared",
				axis_probe_run_status_describe(out->run.status));
			why = why_text;
		} else if (!src->measured)
			why = "the same track of the original could not be decoded to compare";
		else if (clean(&src->run))
			why = "the same track of the original decodes without an error, so the fault is the conversion's";
		else if (!ended(&src->run)) {
			why_text = g_strdup_printf("the decode to the end of the same track of the original %s, so it could not "
				"be compared", axis_probe_run_status_describe(src->run.status));
			why = why_text;
		} else if (!same_fault(out, src)) {
			there = said_short(&src->run, 160);
			why_text = g_strdup_printf("the same track of the original does not fail the same way (it says: %s)", there);
			why = why_text;
		} else if ((why_text = packets_differ(evidence, checks, k)) != NULL) {
			why = why_text;
		}
		if (why != NULL) {
			g_autofree gchar *lower = g_strdup(name);

			lower[0] = g_ascii_tolower(lower[0]);
			*detail = g_strdup_printf("%s Decoded apart, the picture and the tracks made anew end cleanly, but the copied "
				"%s does not (%s), and %s.", first, lower, here, why);
			goto fail;
		}
		tied = tied || decode_tied(evidence, k);
		if (out->other_bytes == 0 && out->dts > 0)
			g_string_append_printf(note, "%s%s has timestamps that do not increase in the original too (%u times there, "
				"%u in the converted file); it was copied unchanged.", note->len > 0 ? " " : "", name, src->dts, out->dts);
		else
			g_string_append_printf(note, "%s%s has the same decode errors in the original; it was copied unchanged.",
				note->len > 0 ? " " : "", name);
		g_string_append_printf(said_here, "%s%s: %s (SHA-256 of its packets %.12s... in both files)",
			said_here->len > 0 ? "; " : "", name, here, evidence->output_hashes[k]);
	}
	if (failed == 0) {
		*detail = g_strdup_printf("%s Decoded apart, the picture, the tracks made anew and each copied track end "
			"cleanly, so what failed is not a track of the original.", first);
		goto fail;
	}
	/* The pass is tied to the full decode's failure: what it said must be,
	 * all of it, what one of the excused tracks says alone, stopping at its
	 * first error as the full decode stops.  Anything else it said (another
	 * track's fault, the container's, a fault of the tracks read together)
	 * is not shown to be the original's. */
	if (!tied) {
		if (evidence->decode_signature == NULL)
			*detail = g_strdup_printf("%s Decoded apart, each copied track that fails fails as in the original, but what "
				"the full decode said could not be read whole, so it is not shown to be only their faults.", first);
		else
			*detail = g_strdup_printf("%s Decoded apart, each copied track that fails fails as in the original, but the "
				"full decode did not say what one of them says decoded alone up to its first error, so not every fault "
				"it found is shown to be the original's.", first);
		goto fail;
	}
	*detail = g_strdup_printf("The picture and the tracks made anew decode from start to end without an error. %s "
		"What the decode says of it, the same in the original: %s.", note->str, said_here->str);
	if (damaged != NULL)
		*damaged = g_strdup(note->str);
	g_string_free(note, TRUE);
	g_string_free(said_here, TRUE);
	return TRUE;

fail:
	g_string_free(note, TRUE);
	g_string_free(said_here, TRUE);
	return FALSE;
}

/* 6: why a count could not be made, or %NULL. */
static gchar *
not_counted(const AxisVerifyCount *count)
{
	if (count->run.status != AXIS_PROBE_RUN_OK)
		return g_strdup(said(&count->run));
	if (!count->read)
		return g_strdup("ffprobe's packet list is not one it writes");
	return NULL;
}

gboolean
axis_verify_judge_packets(
	const AxisVerifyEvidence  *evidence,
	guint64                   *packets,
	gchar                    **detail
){
	g_autofree gchar *why = NULL;

	g_return_val_if_fail(evidence != NULL && packets != NULL && detail != NULL, FALSE);

	*packets = 0;
	if (!evidence->counted) {
		*detail = g_strdup("The picture's packets cannot be counted: they were not counted.");
		return FALSE;
	}
	/* The original first, as it was always counted first. */
	why = not_counted(&evidence->source_packets);
	if (why == NULL)
		why = not_counted(&evidence->output_packets);
	if (why != NULL) {
		*detail = g_strdup_printf("The picture's packets cannot be counted: %s", why);
		return FALSE;
	}
	if (evidence->source_packets.count == 0 || evidence->source_packets.count != evidence->output_packets.count) {
		*detail = g_strdup_printf("The picture has %" G_GUINT64_FORMAT " packets; the original's has %" G_GUINT64_FORMAT
			".", evidence->output_packets.count, evidence->source_packets.count);
		return FALSE;
	}
	*packets = evidence->output_packets.count;
	return TRUE;
}

/* 7 */
static const gchar *
kind_word(AxisStreamKind kind)
{
	switch (kind) {
	case AXIS_STREAM_AUDIO:
		return "sound";
	case AXIS_STREAM_SUBTITLE:
		return "subtitle";
	case AXIS_STREAM_VIDEO:
		return "picture";
	case AXIS_STREAM_ATTACHMENT:
		return "attachment";
	default:
		return "data";
	}
}

/* 6: the tracks */

/* Nanoseconds in milliseconds to three places, its sign written: "+100",
 * "-0.333", "0". */
static gchar *
signed_ms(gint64 ns)
{
	gchar buffer[G_ASCII_DTOSTR_BUF_SIZE];
	g_autofree gchar *text = g_strdup(g_ascii_formatd(buffer, sizeof(buffer), "%.3f", (gdouble)ns / 1e6));
	gsize n = strlen(text);

	while (n > 0 && text[n - 1] == '0')
		text[--n] = '\0';
	if (n > 0 && text[n - 1] == '.')
		text[--n] = '\0';
	if (strcmp(text, "-0") == 0)
		return g_strdup("0");
	return ns > 0 && strcmp(text, "0") != 0 ? g_strconcat("+", text, NULL) : g_steal_pointer(&text);
}

/* The same without its sign. */
static gchar *
plain_ms(gint64 ns)
{
	g_autofree gchar *text = signed_ms(ns < 0 ? -ns : ns);

	return g_strdup(text[0] == '+' ? text + 1 : text);
}

/* One tick of a span's clock in nanoseconds (0 without one). */
static gint64
span_tick(const AxisVerifySpan *span)
{
	if (span == NULL || span->time_base_num <= 0 || span->time_base_den <= 0)
		return 0;
	return (gint64)ceil((gdouble)span->time_base_num * 1e9 / (gdouble)span->time_base_den);
}

/* Whether a timed span's figures lie as a listing gives them: its first
 * start before its latest start, that before its largest end, its last and
 * its common durations no longer than its largest, and its last packet
 * starting at or after its first.  Each figure is its own rounding of a
 * whole number of ticks to the nanosecond, so a relation of three of them
 * may be a nanosecond off (an end of 3906250 ns, a last packet of 976563 ns
 * and a start of 2929688 ns, on a clock of 1/1024): each is compared within a
 * tick of the stream's clock, and at least 2 ns. */
static gboolean
span_agrees(const AxisVerifySpan *s)
{
	gint64 slack = MAX(span_tick(s), 2);

	return s->start_ns <= s->latest_ns + slack && s->latest_ns <= s->end_ns + slack &&
		s->last_ns <= s->largest_ns + slack && s->common_ns <= s->largest_ns + slack &&
		s->end_ns - s->last_ns + slack >= s->start_ns;
}

/* A frame of the original's picture: the duration most of its packets have;
 * where its packets carry none, the mean step between its first and its
 * latest start.  The original's only, so that a converted file cannot widen
 * its own tolerance by the durations it writes. */
static gint64
picture_frame(const AxisVerifySpan *original)
{
	if (original->common_ns > 0)
		return original->common_ns;
	if (original->timed > 1 && original->latest_ns > original->start_ns)
		return (original->latest_ns - original->start_ns) / (gint64)(original->timed - 1);
	return 0;
}

/* "the picture", "copied sound track 2 (E-AC-3)", "sound track made anew
 * from track 2 (AAC)": a kept stream, in the check's sentences. */
static gchar *
kept_name(
	const AxisConvertStream *s,
	gboolean                 picture
){
	g_autofree gchar *codec = codec_word(s->codec);
	const gchar *kind = kind_word(s->kind);

	if (picture)
		return g_strdup("picture");
	if (s->action == AXIS_CONVERT_COPY)
		return g_strdup_printf("copied %s track %d (%s)", kind, s->source + 1, codec);
	return g_strdup_printf("%s track made anew from track %d (%s)", kind, s->source + 1, codec);
}

gboolean
axis_verify_judge_spans(
	const AxisVerifyEvidence  *evidence,
	const AxisVerifyPlan      *checks,
	const AxisConvertPlan     *plan,
	gchar                    **detail
){
	const AxisVerifySpan *p;
	const AxisVerifySpan *q;
	const AxisConvertStream *picture_stream;
	gboolean picture_anew;
	gint64 frame;
	gint64 widest_start = 0;
	gint64 widest_length = 0;
	guint measured = 0;
	guint i;

	g_return_val_if_fail(evidence != NULL && checks != NULL && plan != NULL && detail != NULL, FALSE);

	*detail = NULL;
	if (!evidence->spanned) {
		*detail = g_strdup("Each track's start and length were not measured.");
		return FALSE;
	}
	p = axis_verify_span_find(evidence->source_spans, evidence->n_source_spans, (guint)MAX(checks->picture_source, 0));
	q = axis_verify_span_find(evidence->output_spans, evidence->n_output_spans, checks->picture_output);
	if (checks->picture_source < 0 || p == NULL || q == NULL || p->timed == 0 || q->timed == 0) {
		*detail = g_strdup("The picture's packets have no times in one of the files, so its tracks cannot be measured "
			"against it.");
		return FALSE;
	}
	if (!span_agrees(p) || !span_agrees(q)) {
		*detail = g_strdup_printf("The picture's packet figures in %s do not agree with each other, so its tracks "
			"cannot be measured against it.", !span_agrees(p) ? "the original" : "the converted file");
		return FALSE;
	}
	picture_stream = stream_at(plan, checks->picture_output);
	picture_anew = picture_stream == NULL || picture_stream->action != AXIS_CONVERT_COPY;
	/* A frame of the original's picture.  The encoder puts the first frame
	 * on its own grid, up to half a frame from where it was; where the input
	 * starts off that grid (ffmpeg 7.1 moves the whole output by the input's
	 * start, as AAC's priming sets it), that half frame is the honest
	 * difference itself, so a whole frame is allowed: as much room again. */
	frame = picture_frame(p);
	for (i = 0; plan->streams != NULL && i < plan->streams->len; i++) {
		const AxisConvertStream *s = g_ptr_array_index(plan->streams, i);
		const AxisVerifySpan *x;
		const AxisVerifySpan *y;
		gboolean reference = s->position == checks->picture_output;
		gboolean anew = s->action != AXIS_CONVERT_COPY;
		g_autofree gchar *name = NULL;
		gint64 tick;
		gint64 made;
		gint64 allowed;
		gint64 apart;

		if (s->source < 0 || s->attached_pic ||
		    (s->kind != AXIS_STREAM_VIDEO && s->kind != AXIS_STREAM_AUDIO && s->kind != AXIS_STREAM_SUBTITLE) ||
		    (s->kind == AXIS_STREAM_SUBTITLE && anew))
			continue;
		x = axis_verify_span_find(evidence->source_spans, evidence->n_source_spans, (guint)s->source);
		y = axis_verify_span_find(evidence->output_spans, evidence->n_output_spans, s->position);
		if ((x == NULL || x->timed == 0) && (y == NULL || y->timed == 0))
			continue;
		name = kept_name(s, reference);
		if (x == NULL || x->timed == 0 || y == NULL || y->timed == 0) {
			*detail = g_strdup_printf("The %s (output stream %u) has packets with a time in %s only.", name, s->position,
				x == NULL || x->timed == 0 ? "the converted file" : "the original");
			return FALSE;
		}
		if (!reference && (!span_agrees(x) || !span_agrees(y))) {
			*detail = g_strdup_printf("The %s (output stream %u) has packet figures in %s that do not agree with each "
				"other.", name, s->position, !span_agrees(x) ? "the original" : "the converted file");
			return FALSE;
		}
		measured++;
		/* The coarsest clock of the four the two differences are read on:
		 * each time is on its container's clock, up to a tick from where it
		 * was (an AVI's sound ticks a frame at a time). */
		tick = MAX(MAX(span_tick(x), span_tick(y)), MAX(span_tick(p), span_tick(q)));
		/* A track made anew starts with its encoder's priming, not its
		 * source's: up to a packet of it apart. */
		made = anew && !reference ? y->largest_ns : 0;

		if (!reference) {
			gint64 here = y->start_ns - q->start_ns;
			gint64 there = x->start_ns - p->start_ns;

			apart = here - there;
			allowed = MIN(2 * tick + (picture_anew ? frame : 0) + made, AXIS_VERIFY_SPAN_MAX_NS);
			if (ABS(apart) > allowed) {
				g_autofree gchar *by = plain_ms(apart);
				g_autofree gchar *at_here = signed_ms(here);
				g_autofree gchar *at_there = signed_ms(there);
				g_autofree gchar *limit = plain_ms(allowed);

				*detail = g_strdup_printf("The %s (output stream %u) starts %s ms %s against the picture than in the "
					"original (at %s ms from the picture's first packet; %s ms in the original), more than the %s ms "
					"allowed.", name, s->position, by, apart > 0 ? "later" : "earlier", at_here, at_there, limit);
				return FALSE;
			}
			widest_start = MAX(widest_start, ABS(apart));
		}

		if (s->kind == AXIS_STREAM_SUBTITLE) {
			/* A subtitle's duration may be the container's: from its first
			 * packet's time to its last one's. */
			gint64 here = y->latest_ns - y->start_ns;
			gint64 there = x->latest_ns - x->start_ns;

			apart = here - there;
			allowed = MIN(2 * tick, AXIS_VERIFY_SPAN_MAX_NS);
			if (ABS(apart) > allowed) {
				g_autofree gchar *by = plain_ms(apart);
				g_autofree gchar *a = plain_ms(here);
				g_autofree gchar *b = plain_ms(there);
				g_autofree gchar *limit = plain_ms(allowed);

				*detail = g_strdup_printf("The %s (output stream %u) has its last packet %s ms after its first, and %s ms "
					"in the original: %s ms %s, more than the %s ms allowed.", name, s->position, a, b, by,
					apart > 0 ? "longer" : "shorter", limit);
				return FALSE;
			}
		} else {
			gint64 here = y->end_ns - y->start_ns;
			gint64 there = x->end_ns - x->start_ns;

			/* A short last packet in the original that the copy writes at
			 * the frame's own duration: its packet, measured with the
			 * original's duration. */
			if (!anew && y->last_ns == y->common_ns && x->last_ns < y->last_ns)
				here -= y->last_ns - x->last_ns;
			apart = here - there;
			if (reference)
				allowed = 2 * tick + (picture_anew ? frame : 0);
			else
				allowed = MIN(2 * tick + 2 * made, AXIS_VERIFY_SPAN_MAX_NS);
			if (ABS(apart) > allowed) {
				g_autofree gchar *by = plain_ms(apart);
				g_autofree gchar *a = plain_ms(here);
				g_autofree gchar *b = plain_ms(there);
				g_autofree gchar *limit = plain_ms(allowed);

				*detail = g_strdup_printf("The %s (output stream %u) lasts %s ms by its own packets, and %s ms in the "
					"original: %s ms %s, more than the %s ms allowed.", name, s->position, a, b, by,
					apart > 0 ? "longer" : "shorter", limit);
				return FALSE;
			}
		}
		widest_length = MAX(widest_length, ABS(apart));
	}
	{
		g_autofree gchar *a = plain_ms(widest_start);
		g_autofree gchar *b = plain_ms(widest_length);

		*detail = g_strdup_printf("each stream kept (%u) starts against the picture and lasts, by its own packets, as "
			"in the original: at most %s ms and %s ms apart", measured, a, b);
	}
	return TRUE;
}

gboolean
axis_verify_judge_tracks(
	const AxisVerifyEvidence  *evidence,
	const AxisConvertPlan     *plan,
	gchar                    **detail
){
	guint copied = 0;
	guint i;
	guint k;

	g_return_val_if_fail(evidence != NULL && plan != NULL && detail != NULL, FALSE);

	for (i = 0; i < plan->streams->len; i++) {
		const AxisConvertStream *s = g_ptr_array_index(plan->streams, i);

		if (s->action == AXIS_CONVERT_COPY && s->kind != AXIS_STREAM_ATTACHMENT)
			copied++;
	}
	if (copied == 0)
		return TRUE;
	if (evidence->output_hashes == NULL || g_strv_length(evidence->output_hashes) != copied) {
		*detail = g_strdup("The converted file's copied tracks could not be read for the comparison.");
		return FALSE;
	}
	if (!evidence->hashed || !clean(&evidence->tracks) || evidence->source_hashes == NULL ||
	    g_strv_length(evidence->source_hashes) != copied) {
		*detail = g_strdup_printf("The original's tracks could not be read for the comparison: %s",
			evidence->hashed ? said(&evidence->tracks) : "they were not read");
		return FALSE;
	}
	for (i = 0, k = 0; i < plan->streams->len; i++) {
		const AxisConvertStream *s = g_ptr_array_index(plan->streams, i);

		if (s->action != AXIS_CONVERT_COPY || s->kind == AXIS_STREAM_ATTACHMENT)
			continue;
		if (g_ascii_strcasecmp(evidence->source_hashes[k], evidence->output_hashes[k]) != 0) {
			*detail = g_strdup_printf("The copied %s track (stream %u of the converted file, stream %d of the "
				"original) is not the original's: its data differs (SHA-256 of its packets %.12s... in the "
				"converted file, %.12s... in the original).", kind_word(s->kind), s->position, s->source,
				evidence->output_hashes[k], evidence->source_hashes[k]);
			return FALSE;
		}
		k++;
	}
	return TRUE;
}

/* 8 */
gboolean
axis_verify_judge_picture(
	const AxisVerifyEvidence  *evidence,
	guint                      n_points,
	gdouble                    floor_value,
	gchar                    **detail
){
	GString *figures;
	gdouble overall = 1.0;
	guint k;

	g_return_val_if_fail(evidence != NULL && detail != NULL, FALSE);

	if (n_points == 0) {
		*detail = g_strdup("The movie's length is not known: no points to compare at.");
		return FALSE;
	}
	figures = g_string_new(NULL);
	for (k = 0; k < n_points && k < AXIS_VERIFY_MAX_POINTS; k++) {
		const AxisVerifyPicture *p = &evidence->points[k];

		if (k >= evidence->n_points) {
			*detail = g_strdup_printf("The pictures at point %u could not be compared: they were not compared.", k + 1);
			g_string_free(figures, TRUE);
			return FALSE;
		}
		if (p->run.status != AXIS_PROBE_RUN_OK) {
			*detail = g_strdup_printf("The pictures at point %u could not be compared: %s", k + 1, said(&p->run));
			g_string_free(figures, TRUE);
			return FALSE;
		}
		if (!p->read || p->frames == 0 || !isfinite(p->lowest)) {
			*detail = g_strdup_printf("The comparison at point %u found no frames to compare.", k + 1);
			g_string_free(figures, TRUE);
			return FALSE;
		}
		g_string_append_printf(figures, "%s%.3f", k > 0 ? ", " : "", p->lowest);
		overall = MIN(overall, p->lowest);
		if (p->lowest < floor_value) {
			*detail = g_strdup_printf("At point %u of %u the lowest similarity (SSIM) is %.3f, below %.3f: it is not the "
				"same picture (%s).", k + 1, n_points, p->lowest, floor_value, figures->str);
			g_string_free(figures, TRUE);
			return FALSE;
		}
	}
	if (n_points > AXIS_VERIFY_MAX_POINTS) {
		*detail = g_strdup("There are more points than can be compared.");
		g_string_free(figures, TRUE);
		return FALSE;
	}
	*detail = g_strdup_printf("The lowest SSIM at each of %u points (picture and colour): %s; at least %.3f needed.",
		n_points, figures->str, floor_value);
	g_string_free(figures, TRUE);
	return overall >= floor_value;
}

gboolean
axis_verify_point_fails(
	const AxisVerifyEvidence *evidence,
	guint                     k,
	gdouble                   floor_value
){
	const AxisVerifyPicture *p;

	g_return_val_if_fail(evidence != NULL, TRUE);

	if (k >= evidence->n_points || k >= AXIS_VERIFY_MAX_POINTS)
		return TRUE;
	p = &evidence->points[k];
	return p->run.status != AXIS_PROBE_RUN_OK || !p->read || p->frames == 0 || !isfinite(p->lowest) ||
		p->lowest < floor_value;
}
