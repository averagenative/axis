/*
 * test-verify.c - the measurements of a converted file's checks 5 to 8, the
 * same on the daemon and on a worker, and the daemon's judges of them; the
 * check job's description and evidence in the protocol; the whole-file
 * digest
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * No database.  The measurements run ffmpeg on clips generated here and are
 * skipped, before anything is made, when ffmpeg is not installed.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <signal.h>
#include <string.h>
#include <unistd.h>

#include "api/axis-worker-proto.h"
#include "axis-test-media.h"
#include "storage/axis-file-check.h"
#include "transcode/axis-verify.h"

/* 64 of @c: a SHA-256 in hexadecimal, made up. */
static gchar *
hex_of(gchar c)
{
	return g_strnfill(64, c);
}

static const gchar *const ffmpeg[] = { "ffmpeg", NULL };
static const gchar *const ffprobe[] = { "ffprobe", NULL };

/* ── Plans made by hand ─────────────────────────────────────────── */

typedef struct
{
	AxisConvertPlan   plan;
	AxisConvertStream streams[6];
} Plan;

/* A picture encoded anew (0 -> 0), an AAC track copied (1 -> 1), a
 * subtitle copied (3 -> 2), a stereo track made anew (1 -> 3), an
 * attachment copied (4 -> 4). */
static void
plan_init(Plan *p)
{
	static const struct
	{
		guint             position;
		gint              source;
		AxisStreamKind    kind;
		AxisConvertAction action;
		const gchar      *codec;
	} rows[] = {
		{ 0, 0, AXIS_STREAM_VIDEO, AXIS_CONVERT_ENCODE, "hevc" },
		{ 1, 1, AXIS_STREAM_AUDIO, AXIS_CONVERT_COPY, "aac" },
		{ 2, 3, AXIS_STREAM_SUBTITLE, AXIS_CONVERT_COPY, "subrip" },
		{ 3, 1, AXIS_STREAM_AUDIO, AXIS_CONVERT_STEREO, "aac" },
		{ 4, 4, AXIS_STREAM_ATTACHMENT, AXIS_CONVERT_COPY, NULL }
	};
	guint i;

	memset(p, 0, sizeof(*p));
	p->plan.streams = g_ptr_array_new();
	for (i = 0; i < G_N_ELEMENTS(rows); i++) {
		p->streams[i].position = rows[i].position;
		p->streams[i].source = rows[i].source;
		p->streams[i].kind = rows[i].kind;
		p->streams[i].action = rows[i].action;
		p->streams[i].codec = (gchar *)rows[i].codec;
		g_ptr_array_add(p->plan.streams, &p->streams[i]);
	}
}

static void
plan_clear(Plan *p)
{
	g_ptr_array_unref(p->plan.streams);
}

/* Spec (conversion-execution): the measurements are of the tracks the plan
 * copies as packets, at the instants the checks always used. */
static void
test_plan(void)
{
	g_autoptr(AxisVerifyPlan) made = NULL;
	g_autoptr(AxisVerifyPlan) unknown = NULL;
	g_autoptr(AxisVerifyPlan) copy = NULL;
	g_autofree gchar *problem = NULL;
	Plan p;

	plan_init(&p);
	made = axis_verify_plan_make(&p.plan, 4000, 5, 60000);
	g_assert_nonnull(made);
	g_assert_cmpint(made->picture_source, ==, 0);
	g_assert_cmpuint(made->picture_output, ==, 0);
	/* The AAC and the subtitle; not the stereo track, not the attachment. */
	g_assert_cmpuint(made->n_tracks, ==, 2);
	g_assert_cmpint(made->tracks[0].source, ==, 1);
	g_assert_cmpuint(made->tracks[0].output, ==, 1);
	g_assert_true(made->tracks[0].aac);
	g_assert_cmpint(made->tracks[1].source, ==, 3);
	g_assert_cmpuint(made->tracks[1].output, ==, 2);
	g_assert_false(made->tracks[1].aac);
	/* Four seconds, five points: windows of 0.4 s centred at 0.4, 1.2, ... */
	g_assert_cmpuint(made->n_points, ==, 5);
	g_assert_cmpint(made->points[0].start_ms, ==, 200);
	g_assert_cmpint(made->points[0].length_ms, ==, 400);
	g_assert_cmpint(made->points[4].start_ms, ==, 3400);
	g_assert_cmpuint(made->timeout_ms, ==, 60000);
	g_assert_true(axis_verify_plan_check(made, NULL));
	copy = axis_verify_plan_copy(made);
	g_assert_cmpuint(copy->n_tracks, ==, 2);
	g_assert_cmpint(copy->tracks[1].source, ==, 3);

	/* Its length not known: no points (check 8 then fails). */
	unknown = axis_verify_plan_make(&p.plan, 0, 5, 60000);
	g_assert_cmpuint(unknown->n_points, ==, 0);

	/* Out of bounds. */
	copy->timeout_ms = 10;
	g_assert_false(axis_verify_plan_check(copy, &problem));
	g_assert_nonnull(problem);
	g_clear_pointer(&problem, g_free);
	copy->timeout_ms = 60000;
	copy->tracks[1].output = 1;
	g_assert_false(axis_verify_plan_check(copy, &problem));
	g_assert_nonnull(strstr(problem, "same place"));
	plan_clear(&p);
}

/* ── The commands ───────────────────────────────────────────────── */

static gint
index_of(
	gchar       **argv,
	const gchar  *word,
	gint          from
){
	gint i;

	for (i = from; argv[i] != NULL; i++) {
		if (strcmp(argv[i], word) == 0)
			return i;
	}
	return -1;
}

static guint
count_of(
	gchar       **argv,
	const gchar  *word
){
	guint n = 0;
	guint i;

	for (i = 0; argv[i] != NULL; i++)
		n += strcmp(argv[i], word) == 0 ? 1 : 0;
	return n;
}

/* Spec (conversion-execution): on the server every ffmpeg command of the
 * checks asks for a bounded number of threads for each input and for its
 * filters; a worker's leaves it to ffmpeg. */
static void
test_commands(void)
{
	g_autoptr(AxisVerifyPlan) plan = NULL;
	g_auto(GStrv) decode = NULL;
	g_auto(GStrv) point = NULL;
	g_auto(GStrv) tracks = NULL;
	g_auto(GStrv) packets = NULL;
	g_auto(GStrv) free_decode = NULL;
	g_auto(GStrv) free_point = NULL;
	AxisVerifyTools tools;
	Plan p;
	gint at;

	plan_init(&p);
	plan = axis_verify_plan_make(&p.plan, 4000, 2, 60000);
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = ffmpeg;
	tools.ffprobe = ffprobe;
	tools.threads = 2;
	decode = axis_verify_decode_argv(&tools, plan);
	point = axis_verify_point_argv(&tools, plan, 1);
	tracks = axis_verify_tracks_argv(&tools, plan);
	packets = axis_verify_packets_argv(&tools);

	/* The decode: two threads for its input, before the input; two for its
	 * filters; its copied tracks hashed in the same reading. */
	at = index_of(decode, "-threads", 0);
	g_assert_cmpint(at, >, 0);
	g_assert_cmpstr(decode[at + 1], ==, "2");
	g_assert_cmpint(at, <, index_of(decode, "-i", 0));
	at = index_of(decode, "-filter_threads", 0);
	g_assert_cmpint(at, >, 0);
	g_assert_cmpstr(decode[at + 1], ==, "2");
	g_assert_cmpint(index_of(decode, "-xerror", 0), >, 0);
	/* Every line said, none folded into "Last message repeated". */
	g_assert_cmpint(index_of(decode, "repeat+error", 0), >, 0);
	g_assert_cmpint(index_of(point, "repeat+error", 0), <, 0);
	g_assert_cmpint(index_of(decode, "streamhash", 0), >, 0);
	g_assert_cmpint(index_of(decode, "aac_adtstoasc", 0), >, 0);
	/* The comparison: two inputs of two threads each, and the graph's. */
	g_assert_cmpuint(count_of(point, "-threads"), ==, 2);
	at = index_of(point, "-filter_complex_threads", 0);
	g_assert_cmpint(at, >, 0);
	g_assert_cmpstr(point[at + 1], ==, "2");
	g_assert_cmpint(at, <, index_of(point, "-i", 0));
	at = index_of(point, "-ss", 0);
	g_assert_cmpstr(point[at + 1], ==, "2.500");
	at = index_of(point, "-t", 0);
	g_assert_cmpstr(point[at + 1], ==, "1.000");
	/* The original's tracks: its input too; the packet count is ffprobe's
	 * demuxing only. */
	g_assert_cmpuint(count_of(tracks, "-threads"), ==, 1);
	g_assert_cmpuint(count_of(packets, "-threads"), ==, 0);
	/* Only descriptors and the fd protocol. */
	g_assert_cmpint(index_of(decode, "fd:", 0), >, 0);
	g_assert_cmpint(index_of(point, "4", 0), >, 0);

	/* A worker's: ffmpeg's own threads. */
	tools.threads = 0;
	free_decode = axis_verify_decode_argv(&tools, plan);
	free_point = axis_verify_point_argv(&tools, plan, 0);
	g_assert_cmpuint(count_of(free_decode, "-threads"), ==, 0);
	g_assert_cmpuint(count_of(free_decode, "-filter_threads"), ==, 0);
	g_assert_cmpuint(count_of(free_point, "-threads"), ==, 0);
	g_assert_cmpuint(count_of(free_point, "-filter_complex_threads"), ==, 0);
	plan_clear(&p);
}

/* ── The judges ─────────────────────────────────────────────────── */

static void
set_run(
	AxisVerifyRun      *run,
	AxisProbeRunStatus  status,
	gint                code,
	const gchar        *said
){
	axis_verify_run_clear(run);
	run->status = status;
	run->code = code;
	run->said = g_strdup(said);
	run->error_bytes = said != NULL ? strlen(said) : 0;
}

/* Evidence of a good output for plan_init()'s plan, two points. */
static AxisVerifyEvidence *
good_evidence(void)
{
	AxisVerifyEvidence *e = axis_verify_evidence_new();
	guint k;

	e->decoded = TRUE;
	e->output_hashes = g_new0(gchar *, 3);
	e->output_hashes[0] = hex_of('a');
	e->output_hashes[1] = hex_of('b');
	e->counted = TRUE;
	e->source_packets.read = TRUE;
	e->source_packets.count = 96;
	e->source_packets.bytes = 1000;
	e->output_packets.read = TRUE;
	e->output_packets.count = 96;
	e->output_packets.bytes = 500;
	e->hashed = TRUE;
	e->source_hashes = g_strdupv(e->output_hashes);
	e->n_points = 2;
	for (k = 0; k < 2; k++) {
		e->points[k].read = TRUE;
		e->points[k].lowest = 0.97 + 0.01 * k;
		e->points[k].frames = 22;
	}
	e->output_digest = hex_of('c');
	e->output_sample = hex_of('d');
	e->source_sample = hex_of('e');
	return e;
}

/* Spec (conversion-execution): the daemon decides checks 5 to 8 from the
 * figures, with the sentences it always wrote. */
static void
test_judges(void)
{
	g_autoptr(AxisVerifyEvidence) e = good_evidence();
	g_autofree gchar *detail = NULL;
	guint64 packets = 0;
	Plan p;

	plan_init(&p);

	/* 5 */
	g_assert_true(axis_verify_judge_whole(e, &detail));
	g_assert_cmpstr(detail, ==, "The picture and every sound track decode from start to end without an error.");
	g_clear_pointer(&detail, g_free);
	set_run(&e->decode, AXIS_PROBE_RUN_OK, 0, "[hevc] error while decoding MB 3 4");
	g_assert_false(axis_verify_judge_whole(e, &detail));
	g_assert_cmpstr(detail, ==, "A complete decode of the picture and the sound did not end cleanly: [hevc] error "
		"while decoding MB 3 4");
	g_clear_pointer(&detail, g_free);
	/* Bytes on standard error that cleaned away to nothing still fail. */
	set_run(&e->decode, AXIS_PROBE_RUN_OK, 0, NULL);
	e->decode.error_bytes = 3;
	g_assert_false(axis_verify_judge_whole(e, &detail));
	g_clear_pointer(&detail, g_free);
	set_run(&e->decode, AXIS_PROBE_RUN_EXITED, 1, NULL);
	g_assert_false(axis_verify_judge_whole(e, &detail));
	g_assert_true(g_str_has_prefix(detail, "A complete decode of the picture and the sound did not end cleanly: "));
	g_clear_pointer(&detail, g_free);
	set_run(&e->decode, AXIS_PROBE_RUN_OK, 0, NULL);

	/* 6 */
	g_assert_true(axis_verify_judge_packets(e, &packets, &detail));
	g_assert_cmpuint(packets, ==, 96);
	g_assert_null(detail);
	e->output_packets.count = 95;
	g_assert_false(axis_verify_judge_packets(e, &packets, &detail));
	g_assert_cmpstr(detail, ==, "The picture has 95 packets; the original's has 96.");
	g_clear_pointer(&detail, g_free);
	e->output_packets.count = 96;
	e->source_packets.read = FALSE;
	g_assert_false(axis_verify_judge_packets(e, &packets, &detail));
	g_assert_cmpstr(detail, ==, "The picture's packets cannot be counted: ffprobe's packet list is not one it writes");
	g_clear_pointer(&detail, g_free);
	e->source_packets.read = TRUE;
	set_run(&e->output_packets.run, AXIS_PROBE_RUN_TIMEOUT, 0, NULL);
	g_assert_false(axis_verify_judge_packets(e, &packets, &detail));
	g_assert_true(g_str_has_prefix(detail, "The picture's packets cannot be counted: "));
	g_clear_pointer(&detail, g_free);
	set_run(&e->output_packets.run, AXIS_PROBE_RUN_OK, 0, NULL);
	e->source_packets.count = 0;
	e->output_packets.count = 0;
	g_assert_false(axis_verify_judge_packets(e, &packets, &detail));
	g_clear_pointer(&detail, g_free);
	e->source_packets.count = 96;
	e->output_packets.count = 96;

	/* 7 */
	g_assert_true(axis_verify_judge_tracks(e, &p.plan, &detail));
	g_assert_null(detail);
	g_free(e->source_hashes[1]);
	e->source_hashes[1] = hex_of('f');
	g_assert_false(axis_verify_judge_tracks(e, &p.plan, &detail));
	g_assert_cmpstr(detail, ==, "The copied subtitle track (stream 2 of the converted file, stream 3 of the original) "
		"is not the original's: its data differs (SHA-256 of its packets bbbbbbbbbbbb... in the converted file, "
		"ffffffffffff... in the original).");
	g_clear_pointer(&detail, g_free);
	g_clear_pointer(&e->output_hashes, g_strfreev);
	g_assert_false(axis_verify_judge_tracks(e, &p.plan, &detail));
	g_assert_cmpstr(detail, ==, "The converted file's copied tracks could not be read for the comparison.");
	g_clear_pointer(&detail, g_free);
	e->output_hashes = g_strdupv(e->source_hashes);
	set_run(&e->tracks, AXIS_PROBE_RUN_EXITED, 1, "moov atom not found");
	g_assert_false(axis_verify_judge_tracks(e, &p.plan, &detail));
	g_assert_cmpstr(detail, ==, "The original's tracks could not be read for the comparison: moov atom not found");
	g_clear_pointer(&detail, g_free);
	set_run(&e->tracks, AXIS_PROBE_RUN_OK, 0, NULL);

	/* 8 */
	g_assert_true(axis_verify_judge_picture(e, 2, 0.85, &detail));
	g_assert_cmpstr(detail, ==, "The lowest SSIM at each of 2 points (picture and colour): 0.970, 0.980; at least "
		"0.850 needed.");
	g_clear_pointer(&detail, g_free);
	e->points[1].lowest = 0.42;
	g_assert_false(axis_verify_judge_picture(e, 2, 0.85, &detail));
	g_assert_cmpstr(detail, ==, "At point 2 of 2 the lowest similarity (SSIM) is 0.420, below 0.850: it is not the "
		"same picture (0.970, 0.420).");
	g_clear_pointer(&detail, g_free);
	g_assert_true(axis_verify_point_fails(e, 1, 0.85));
	g_assert_false(axis_verify_point_fails(e, 0, 0.85));
	e->points[1].read = FALSE;
	g_assert_false(axis_verify_judge_picture(e, 2, 0.85, &detail));
	g_assert_cmpstr(detail, ==, "The comparison at point 2 found no frames to compare.");
	g_clear_pointer(&detail, g_free);
	set_run(&e->points[1].run, AXIS_PROBE_RUN_EXITED, 1, "Invalid argument");
	g_assert_false(axis_verify_judge_picture(e, 2, 0.85, &detail));
	g_assert_cmpstr(detail, ==, "The pictures at point 2 could not be compared: Invalid argument");
	g_clear_pointer(&detail, g_free);
	/* A point not measured is not a pass. */
	g_assert_false(axis_verify_judge_picture(e, 3, 0.85, &detail));
	g_clear_pointer(&detail, g_free);
	g_assert_false(axis_verify_judge_picture(e, 0, 0.85, &detail));
	g_assert_cmpstr(detail, ==, "The movie's length is not known: no points to compare at.");
	g_clear_pointer(&detail, g_free);
	plan_clear(&p);
}

/* ── The null muxer's equal timestamps ──────────────────────────── */

#define EQ_HEAD "[null @ 0x55d0c0ffee00] Application provided invalid, non monotonically increasing dts to muxer in stream "

static gboolean
equal_line(const gchar *line)
{
	return axis_verify_equal_dts_line(line, strlen(line));
}

/* A decode run that ended well and said @text, counted and kept as a DVD
 * title's measurement keeps it (axis_verify_run_said()). */
static void
said_run(
	AxisVerifyRun *run,
	const gchar   *text
){
	axis_verify_run_clear(run);
	run->status = AXIS_PROBE_RUN_OK;
	axis_verify_run_said(run, (const guint8 *)text, strlen(text), TRUE, TRUE);
}

/* Spec (import, dvd-disc-folders, dvd-decode-one-step-back): only the null
 * muxer's complaint about a timestamp equal to the one before, or one step
 * earlier, read whole and strictly, is a line the DVD title's decode check
 * may excuse, both kinds counted against one allowance; a timestamp that
 * goes back by two steps or more, one that goes forward, any other line, a
 * line cut short, or standard error that was cut is not. */
static void
test_equal_dts(void)
{
	g_autoptr(AxisVerifyEvidence) e = axis_verify_evidence_new();
	g_autofree gchar *detail = NULL;
	g_autofree gchar *others = NULL;
	g_autoptr(GString) many = g_string_new(NULL);
	guint64 other = 0;
	guint equal = 0;
	guint i;

	/* The lines a decode of a joined title made (made-up addresses). */
	g_assert_true(equal_line(EQ_HEAD "1: 63621120 >= 63621120"));
	g_assert_true(equal_line(EQ_HEAD "0: 39725 >= 39725"));
	g_assert_true(equal_line(EQ_HEAD "0: 0 >= 0"));
	g_assert_true(equal_line(EQ_HEAD "3: -3003 >= -3003"));
	g_assert_true(equal_line(EQ_HEAD "511: 9223372036854775807 >= 9223372036854775807"));
	g_assert_true(equal_line(EQ_HEAD "2: -9223372036854775808 >= -9223372036854775808"));
	g_assert_true(equal_line("[null @ 0x1] Application provided invalid, non monotonically increasing dts to muxer in "
		"stream 0: 7 >= 7"));
	g_assert_cmpuint(strlen("[null @ 0x0] Application provided invalid, non monotonically increasing dts to muxer in "
		"stream 0: 0 >= 0\n"), ==, AXIS_VERIFY_EQUAL_DTS_LINE_MIN);
	g_assert_true(equal_line("[null @ 0x55d0c0ffee000000] Application provided invalid, non monotonically increasing "
		"dts to muxer in stream 511: -9223372036854775808 >= -9223372036854775808"));
	g_assert_cmpuint(strlen("[null @ 0x55d0c0ffee000000] Application provided invalid, non monotonically increasing "
		"dts to muxer in stream 511: -9223372036854775808 >= -9223372036854775808\n"), ==,
		AXIS_VERIFY_EQUAL_DTS_LINE_MAX);
	/* What a run that said only such lines keeps of them, cleaned. */
	g_assert_true(axis_verify_said_equal_dts(EQ_HEAD "1: 5 >= 5 " EQ_HEAD "1: 6 >= 6"));
	g_assert_true(axis_verify_said_equal_dts("[null @ 0x1] Application provided invalid, non monotonically "
		"increasing dts to muxer in stream "));
	g_assert_false(axis_verify_said_equal_dts(NULL));
	g_assert_false(axis_verify_said_equal_dts(""));
	g_assert_false(axis_verify_said_equal_dts("[h264 @ 0x55d0c0ffee00] error while decoding"));
	g_assert_false(axis_verify_said_equal_dts("[null @ 0x] Application provided invalid, non monotonically "
		"increasing dts to muxer in stream 1: 5 >= 5"));
	g_assert_false(axis_verify_said_equal_dts("[null @ 0x55D0] Application provided invalid, non monotonically "
		"increasing dts to muxer in stream 1: 5 >= 5"));
	g_assert_false(axis_verify_said_equal_dts(" " EQ_HEAD "1: 5 >= 5"));
	g_assert_false(axis_verify_said_equal_dts("[null @ 0x55d0c0ffee00] Application provided invalid"));
	/* One step back (the first number one more than the second), as at the
	 * starts of chapters where a disc's cells are joined, to the ends of 64
	 * bits; the longest is no longer than an equal pair. */
	g_assert_true(equal_line(EQ_HEAD "0: 119 >= 118"));
	g_assert_true(equal_line(EQ_HEAD "0: 52011 >= 52010"));
	g_assert_true(equal_line(EQ_HEAD "1: 1 >= 0"));
	g_assert_true(equal_line(EQ_HEAD "1: 0 >= -1"));
	g_assert_true(equal_line(EQ_HEAD "3: -3002 >= -3003"));
	g_assert_true(equal_line(EQ_HEAD "1: 9223372036854775807 >= 9223372036854775806"));
	g_assert_true(equal_line(EQ_HEAD "2: -9223372036854775807 >= -9223372036854775808"));
	g_assert_true(equal_line("[null @ 0x55d0c0ffee000000] Application provided invalid, non monotonically increasing "
		"dts to muxer in stream 511: -9223372036854775807 >= -9223372036854775808"));
	g_assert_cmpuint(strlen("[null @ 0x55d0c0ffee000000] Application provided invalid, non monotonically increasing "
		"dts to muxer in stream 511: -9223372036854775807 >= -9223372036854775808\n"), <=,
		AXIS_VERIFY_EQUAL_DTS_LINE_MAX);
	g_assert_cmpuint(strlen("[null @ 0x0] Application provided invalid, non monotonically increasing dts to muxer in "
		"stream 0: 1 >= 0\n"), ==, AXIS_VERIFY_EQUAL_DTS_LINE_MIN);
	/* Two steps back or more, one step forward or more, none. */
	g_assert_false(equal_line(EQ_HEAD "0: 120 >= 118"));
	g_assert_false(equal_line(EQ_HEAD "0: 52012 >= 52010"));
	g_assert_false(equal_line(EQ_HEAD "1: 1 >= -1"));
	g_assert_false(equal_line(EQ_HEAD "1: 9223372036854775807 >= 9223372036854775805"));
	g_assert_false(equal_line(EQ_HEAD "1: -9223372036854775806 >= -9223372036854775808"));
	g_assert_false(equal_line(EQ_HEAD "0: 118 >= 119"));
	g_assert_false(equal_line(EQ_HEAD "1: -1 >= 0"));
	g_assert_false(equal_line(EQ_HEAD "1: 9223372036854775806 >= 9223372036854775807"));
	g_assert_false(equal_line(EQ_HEAD "1: -9223372036854775808 >= -9223372036854775807"));
	/* The ends of 64 bits against each other: nothing wraps. */
	g_assert_false(equal_line(EQ_HEAD "1: -9223372036854775808 >= 9223372036854775807"));
	g_assert_false(equal_line(EQ_HEAD "1: 9223372036854775807 >= -9223372036854775808"));
	g_assert_false(equal_line(EQ_HEAD "1: 5 >= NOPTS"));
	g_assert_false(equal_line(EQ_HEAD "1: NOPTS >= NOPTS"));
	g_assert_false(equal_line(EQ_HEAD "1: NOPTS >= 4"));
	/* Numbers not as ffmpeg writes them, or past 64 bits. */
	g_assert_false(equal_line(EQ_HEAD "1: 05 >= 05"));
	g_assert_false(equal_line(EQ_HEAD "1: 05 >= 5"));
	g_assert_false(equal_line(EQ_HEAD "1: +5 >= +5"));
	g_assert_false(equal_line(EQ_HEAD "1: -0 >= -0"));
	g_assert_false(equal_line(EQ_HEAD "1: 9223372036854775808 >= 9223372036854775808"));
	g_assert_false(equal_line(EQ_HEAD "1: 18446744073709551621 >= 5"));
	g_assert_false(equal_line(EQ_HEAD "1: 99999999999999999999 >= 99999999999999999999"));
	g_assert_false(equal_line(EQ_HEAD "1: 06 >= 5"));
	g_assert_false(equal_line(EQ_HEAD "1: 6 >= 05"));
	g_assert_false(equal_line(EQ_HEAD "1: +6 >= 5"));
	g_assert_false(equal_line(EQ_HEAD "1: 0 >= -0"));
	g_assert_false(equal_line(EQ_HEAD "1: 1 >= -0"));
	g_assert_false(equal_line(EQ_HEAD "1: 9223372036854775808 >= 9223372036854775807"));
	g_assert_false(equal_line(EQ_HEAD "1: -9223372036854775808 >= -9223372036854775809"));
	g_assert_false(equal_line(EQ_HEAD "01: 5 >= 5"));
	g_assert_false(equal_line(EQ_HEAD "512: 5 >= 5"));
	g_assert_false(equal_line(EQ_HEAD ": 5 >= 5"));
	/* Anything around it, another muxer, another sentence. */
	g_assert_false(equal_line(EQ_HEAD "1: 5 >= 5 "));
	g_assert_false(equal_line(EQ_HEAD "1: 5 >= 5\r"));
	g_assert_false(equal_line(" " EQ_HEAD "1: 5 >= 5"));
	g_assert_false(equal_line("[error] " EQ_HEAD "1: 5 >= 5"));
	g_assert_false(equal_line(EQ_HEAD "1: 5 >= 5" EQ_HEAD "1: 5 >= 5"));
	g_assert_false(equal_line("[matroska @ 0x55d0c0ffee00] Application provided invalid, non monotonically increasing "
		"dts to muxer in stream 1: 5 >= 5"));
	g_assert_false(equal_line("[out#0/null @ 0x55d0c0ffee00] Application provided invalid, non monotonically "
		"increasing dts to muxer in stream 1: 5 >= 5"));
	g_assert_false(equal_line("[null @ 0x55D0C0FFEE00] Application provided invalid, non monotonically increasing dts "
		"to muxer in stream 1: 5 >= 5"));
	g_assert_false(equal_line("[null @ 0x] Application provided invalid, non monotonically increasing dts to muxer in "
		"stream 1: 5 >= 5"));
	g_assert_false(equal_line("[null @ 0x55d0c0ffee000000a] Application provided invalid, non monotonically increasing "
		"dts to muxer in stream 1: 5 >= 5"));
	g_assert_false(equal_line("[null @ (nil)] Application provided invalid, non monotonically increasing dts to muxer "
		"in stream 1: 5 >= 5"));
	g_assert_false(equal_line("    Last message repeated 1 times"));
	g_assert_false(equal_line("[mpeg2video @ 0x55d0c0ffee00] ac-tex damaged at 12 20"));
	g_assert_false(equal_line(""));
	g_assert_false(axis_verify_equal_dts_line(EQ_HEAD "1: 5 >= 5", strlen(EQ_HEAD "1: 5 >= 5") - 1));
	{
		/* A NUL inside the line. */
		gchar line[] = EQ_HEAD "1: 5 >= 5";

		line[3] = '\0';
		g_assert_false(axis_verify_equal_dts_line(line, sizeof(line) - 1));
	}

#define CLASSIFY(text, cap) do { \
		g_clear_pointer(&others, g_free); \
		axis_verify_errors_classify((const guint8 *)(text), strlen(text), (cap), &equal, &other, &others); \
	} while (0)
	CLASSIFY(EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "0: 7 >= 7\n", AXIS_VERIFY_ERROR_CAP);
	g_assert_cmpuint(equal, ==, 2);
	g_assert_cmpuint(other, ==, 0);
	g_assert_null(others);
	/* One step back is counted with them, in one count. */
	CLASSIFY(EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "0: 119 >= 118\n" EQ_HEAD "0: 7 >= 7\n", AXIS_VERIFY_ERROR_CAP);
	g_assert_cmpuint(equal, ==, 3);
	g_assert_cmpuint(other, ==, 0);
	g_assert_null(others);
	/* A timestamp that goes back by two steps is the rest, and only the rest
	 * is said. */
	CLASSIFY(EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "0: 119 >= 118\n" EQ_HEAD "0: 120 >= 118\n", AXIS_VERIFY_ERROR_CAP);
	g_assert_cmpuint(equal, ==, 2);
	g_assert_cmpuint(other, ==, strlen(EQ_HEAD "0: 120 >= 118\n"));
	g_assert_cmpstr(others, ==, EQ_HEAD "0: 120 >= 118\n");
	/* ffmpeg's folding of a repeated line is not taken (the decode asks for
	 * every line). */
	CLASSIFY(EQ_HEAD "1: 5 >= 5\n    Last message repeated 1 times\n", AXIS_VERIFY_ERROR_CAP);
	g_assert_cmpuint(equal, ==, 1);
	g_assert_cmpuint(other, ==, strlen("    Last message repeated 1 times\n"));
	/* A last line without its newline was cut short. */
	CLASSIFY(EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "1: 6 >= 6", AXIS_VERIFY_ERROR_CAP);
	g_assert_cmpuint(equal, ==, 1);
	g_assert_cmpuint(other, ==, strlen(EQ_HEAD "1: 6 >= 6"));
	/* Standard error as long as the cap: cut, nothing explained. */
	CLASSIFY(EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "0: 7 >= 7\n", strlen(EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "0: 7 >= 7\n"));
	g_assert_cmpuint(equal, ==, 0);
	g_assert_cmpuint(other, ==, strlen(EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "0: 7 >= 7\n"));
	g_assert_null(others);
	CLASSIFY("", AXIS_VERIFY_ERROR_CAP);
	g_assert_cmpuint(equal, ==, 0);
	g_assert_cmpuint(other, ==, 0);
	CLASSIFY("\n", AXIS_VERIFY_ERROR_CAP);
	g_assert_cmpuint(equal, ==, 0);
	g_assert_cmpuint(other, ==, 1);
#undef CLASSIFY

	/* The judge: such lines alone, up to the bound, pass and are counted. */
	e->decoded = TRUE;
	said_run(&e->decode, EQ_HEAD "1: 63621120 >= 63621120\n" EQ_HEAD "1: 63621120 >= 63621120\n"
		EQ_HEAD "0: 39725 >= 39725\n");
	g_assert_cmpuint(e->decode.equal_dts, ==, 3);
	g_assert_true(axis_verify_judge_decode(e, 64, &detail));
	g_assert_cmpstr(detail, ==, "The picture and every sound track decode from start to end without an error. ffmpeg "
		"said 3 times that a decoded frame's timestamp is the same as the one before it or one step earlier, which "
		"happens where two pieces of a title are joined; up to 64 times are allowed.");
	g_clear_pointer(&detail, g_free);
	/* A conversion's check 5 allows none, with the sentence it always wrote. */
	g_assert_false(axis_verify_judge_whole(e, &detail));
	g_assert_true(g_str_has_prefix(detail, "A complete decode of the picture and the sound did not end cleanly: "
		"[null @ 0x55d0c0ffee00] Application provided invalid"));
	g_clear_pointer(&detail, g_free);
	g_assert_false(axis_verify_judge_decode(e, 0, &detail));
	g_clear_pointer(&detail, g_free);
	said_run(&e->decode, EQ_HEAD "1: 5 >= 5\n");
	g_assert_true(axis_verify_judge_decode(e, 64, &detail));
	g_assert_nonnull(strstr(detail, "said once that"));
	g_clear_pointer(&detail, g_free);

	/* Lines one step back among them pass the same way, counted in the same
	 * count against the same bound. */
	said_run(&e->decode, EQ_HEAD "1: 63621120 >= 63621120\n" EQ_HEAD "0: 41713 >= 41712\n"
		EQ_HEAD "0: 39725 >= 39725\n" EQ_HEAD "1: 98304001 >= 98304000\n");
	g_assert_cmpuint(e->decode.equal_dts, ==, 4);
	g_assert_cmpuint(e->decode.other_bytes, ==, 0);
	g_assert_true(axis_verify_judge_decode(e, 64, &detail));
	g_assert_cmpstr(detail, ==, "The picture and every sound track decode from start to end without an error. ffmpeg "
		"said 4 times that a decoded frame's timestamp is the same as the one before it or one step earlier, which "
		"happens where two pieces of a title are joined; up to 64 times are allowed.");
	g_clear_pointer(&detail, g_free);
	g_assert_true(axis_verify_judge_decode(e, 4, &detail));
	g_clear_pointer(&detail, g_free);
	g_assert_false(axis_verify_judge_decode(e, 3, &detail));
	g_assert_true(g_str_has_prefix(detail, "A complete decode of the picture and the sound did not end cleanly: it said "
		"4 times that a decoded frame's timestamp is the same as the one before it or one step earlier, more than the 3 "
		"times allowed ("));
	g_clear_pointer(&detail, g_free);
	/* A conversion's check 5 allows none of them either. */
	g_assert_false(axis_verify_judge_whole(e, &detail));
	g_assert_true(g_str_has_prefix(detail, "A complete decode of the picture and the sound did not end cleanly: "
		"[null @ 0x55d0c0ffee00] Application provided invalid"));
	g_clear_pointer(&detail, g_free);
	/* Only a line one step back. */
	said_run(&e->decode, EQ_HEAD "0: 41713 >= 41712\n");
	g_assert_cmpuint(e->decode.equal_dts, ==, 1);
	g_assert_true(axis_verify_judge_decode(e, 64, &detail));
	g_assert_nonnull(strstr(detail, "said once that a decoded frame's timestamp is the same as the one before it or one "
		"step earlier"));
	g_clear_pointer(&detail, g_free);
	g_assert_false(axis_verify_judge_whole(e, &detail));
	g_assert_cmpstr(detail, ==, "A complete decode of the picture and the sound did not end cleanly: " EQ_HEAD "0: 41713 "
		">= 41712");
	g_clear_pointer(&detail, g_free);

	/* A timestamp that goes back by two steps fails, and is what the
	 * sentence says. */
	said_run(&e->decode, EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "0: 119 >= 118\n" EQ_HEAD "0: 120 >= 118\n");
	g_assert_cmpuint(e->decode.equal_dts, ==, 2);
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_assert_cmpstr(detail, ==, "A complete decode of the picture and the sound did not end cleanly: " EQ_HEAD "0: 120 "
		">= 118 (It also said 2 times that a decoded frame's timestamp is the same as the one before it or one step "
		"earlier, which alone is allowed up to 64 times.)");
	g_clear_pointer(&detail, g_free);
	/* So does one that goes forward. */
	said_run(&e->decode, EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "0: 118 >= 119\n");
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_assert_nonnull(strstr(detail, "0: 118 >= 119 (It also said once that"));
	g_clear_pointer(&detail, g_free);
	/* So does any other line. */
	said_run(&e->decode, EQ_HEAD "1: 5 >= 5\n[mpeg2video @ 0x55d0c0ffee00] ac-tex damaged at 12 20\n");
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_assert_nonnull(strstr(detail, "ac-tex damaged"));
	g_clear_pointer(&detail, g_free);
	said_run(&e->decode, "[mpeg2video @ 0x55d0c0ffee00] ac-tex damaged at 12 20\n");
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_assert_cmpstr(detail, ==, "A complete decode of the picture and the sound did not end cleanly: [mpeg2video @ "
		"0x55d0c0ffee00] ac-tex damaged at 12 20");
	g_clear_pointer(&detail, g_free);

	/* More than the bound fails; the bound itself passes.  A third of the
	 * lines are one step back: one count, one bound. */
	for (i = 0; i < 65; i++)
		g_string_append_printf(many, EQ_HEAD "%u: %u >= %u\n", i % 2, 1000 + i + (i % 3 == 0 ? 1 : 0), 1000 + i);
	said_run(&e->decode, many->str);
	g_assert_cmpuint(e->decode.equal_dts, ==, 65);
	g_assert_cmpuint(e->decode.other_bytes, ==, 0);
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_assert_true(g_str_has_prefix(detail, "A complete decode of the picture and the sound did not end cleanly: it said "
		"65 times that a decoded frame's timestamp is the same as the one before it or one step earlier, more than the "
		"64 times allowed ("));
	g_clear_pointer(&detail, g_free);
	g_assert_true(axis_verify_judge_decode(e, 65, &detail));
	g_clear_pointer(&detail, g_free);

	/* Standard error that was cut fails, whatever count came with it. */
	e->decode.error_bytes = AXIS_VERIFY_ERROR_CAP;
	g_assert_false(axis_verify_judge_decode(e, 100, &detail));
	g_assert_nonnull(strstr(detail, "more on its standard error than the 16 KiB Axis keeps"));
	g_clear_pointer(&detail, g_free);
	/* So does a run that did not end well, and a count that leaves bytes
	 * unexplained (one made before the decode counted them). */
	said_run(&e->decode, EQ_HEAD "1: 5 >= 5\n");
	e->decode.status = AXIS_PROBE_RUN_EXITED;
	e->decode.code = 1;
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_clear_pointer(&detail, g_free);
	said_run(&e->decode, EQ_HEAD "1: 5 >= 5\n");
	e->decode.equal_dts = 0;
	e->decode.other_bytes = e->decode.error_bytes;
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_clear_pointer(&detail, g_free);
	/* Nothing said passes as always. */
	axis_verify_run_clear(&e->decode);
	g_assert_true(axis_verify_judge_decode(e, 64, &detail));
	g_assert_cmpstr(detail, ==, "The picture and every sound track decode from start to end without an error.");
}

/* Spec (worker-protocol): a worker's measurements must fit the plan it was
 * given, and be ones a measurement may be. */
static void
test_fits(void)
{
	g_autoptr(AxisVerifyPlan) plan = NULL;
	g_autoptr(AxisVerifyEvidence) e = NULL;
	g_autofree gchar *problem = NULL;
	Plan p;

	plan_init(&p);
	plan = axis_verify_plan_make(&p.plan, 4000, 2, 60000);
	e = good_evidence();
	g_assert_true(axis_verify_evidence_complete(e, plan));
	g_assert_true(axis_verify_evidence_fits(e, plan, 600, 1200, &problem));
	g_assert_null(problem);

#define REFUSED() do { \
		g_assert_false(axis_verify_evidence_fits(e, plan, 600, 1200, &problem)); \
		g_assert_nonnull(problem); \
		g_clear_pointer(&problem, g_free); \
	} while (0)
	/* Another number of points or hashes. */
	e->n_points = 1;
	REFUSED();
	e->n_points = 2;
	g_free(e->output_hashes[1]);
	e->output_hashes[1] = NULL;
	REFUSED();
	e->output_hashes[1] = g_strnfill(64, 'A');
	REFUSED();
	g_free(e->output_hashes[1]);
	e->output_hashes[1] = hex_of('b');
	/* Hashes from a decode that did not end cleanly. */
	set_run(&e->decode, AXIS_PROBE_RUN_EXITED, 1, "x");
	REFUSED();
	set_run(&e->decode, AXIS_PROBE_RUN_OK, 0, NULL);
	/* More packet bytes than the file has. */
	e->output_packets.bytes = 601;
	REFUSED();
	e->output_packets.bytes = 500;
	/* A similarity out of its range. */
	e->points[0].lowest = 1.5;
	REFUSED();
	e->points[0].lowest = 0.97;
	/* A crash, a cancellation: not measurements. */
	set_run(&e->points[1].run, AXIS_PROBE_RUN_SIGNALLED, SIGSEGV, NULL);
	g_assert_true(axis_verify_run_crashed(&e->points[1].run));
	REFUSED();
	set_run(&e->points[1].run, AXIS_PROBE_RUN_SIGNALLED, SIGXCPU, NULL);
	g_assert_false(axis_verify_run_crashed(&e->points[1].run));
	g_assert_true(axis_verify_run_reportable(&e->points[1].run));
	set_run(&e->tracks, AXIS_PROBE_RUN_CANCELLED, 0, NULL);
	REFUSED();
#undef REFUSED
	plan_clear(&p);
}

/* ── The protocol ───────────────────────────────────────────────── */

/* Spec (worker-protocol): the check job's description and result are read
 * strictly and written exactly. */
static void
test_protocol(void)
{
	g_autoptr(AxisVerifyPlan) plan = NULL;
	g_autoptr(AxisVerifyPlan) back = NULL;
	g_autoptr(AxisVerifyResult) result = g_new0(AxisVerifyResult, 1);
	g_autoptr(AxisVerifyResult) read = NULL;
	g_autofree gchar *plan_json = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *json = NULL;
	g_autofree gchar *json_again = NULL;
	g_autofree gchar *problem = NULL;
	Plan p;
	guint i;

	plan_init(&p);
	plan = axis_verify_plan_make(&p.plan, 4000, 2, 60000);
	plan_json = axis_verify_plan_to_json(plan);
	back = axis_verify_plan_parse(plan_json, strlen(plan_json), &problem);
	g_assert_nonnull(back);
	again = axis_verify_plan_to_json(back);
	g_assert_cmpstr(again, ==, plan_json);

	result->output = g_strdup("41-1.tmp");
	result->output_size = 600;
	result->evidence = good_evidence();
	set_run(&result->evidence->points[0].run, AXIS_PROBE_RUN_OK, 0, NULL);
	json = axis_verify_result_to_json(result);
	g_assert_nonnull(json);
	read = axis_verify_result_parse(json, strlen(json), &problem);
	if (read == NULL)
		g_error("%s: %s", json, problem);
	json_again = axis_verify_result_to_json(read);
	g_assert_cmpstr(json_again, ==, json);
	g_assert_true(axis_verify_evidence_fits(read->evidence, plan, 600, 1200, NULL));

	/* What a worker may not say: a run that is not a measurement, words
	 * without bytes, a hash not in lower case, a similarity out of range, a
	 * count without bytes, a member the protocol does not have. */
	{
		static const struct
		{
			const gchar *from;
			const gchar *to;
		} changes[] = {
			{ "\"status\":\"ok\"", "\"status\":\"cancelled\"" },
			{ "\"status\":\"ok\"", "\"status\":\"spawn-failed\"" },
			{ "\"status\":\"ok\",\"code\":0", "\"status\":\"signalled\",\"code\":11" },
			{ "\"error_bytes\":0,\"said\":null", "\"error_bytes\":0,\"said\":\"x\"" },
			{ "\"hashes\":[\"a", "\"hashes\":[\"A" },
			{ "\"lowest\":0.970000", "\"lowest\":1.500000" },
			{ "\"count\":96,\"bytes\":1000", "\"count\":96,\"bytes\":null" },
			{ "\"output\":\"41-1.tmp\"", "\"output\":\"../41-1.tmp\"" },
			{ "\"output_size\":600", "\"output_size\":600,\"passed\":true" },
			{ "\"output_digest\":\"c", "\"output_digest\":\"z" }
		};

		for (i = 0; i < G_N_ELEMENTS(changes); i++) {
			g_autofree gchar *bad = NULL;
			const gchar *at = strstr(json, changes[i].from);
			g_autoptr(AxisVerifyResult) refused = NULL;
			g_autofree gchar *why = NULL;

			g_assert_nonnull(at);
			bad = g_strdup_printf("%.*s%s%s", (gint)(at - json), json, changes[i].to, at + strlen(changes[i].from));
			refused = axis_verify_result_parse(bad, strlen(bad), &why);
			if (refused != NULL)
				g_error("accepted: %s", bad);
			g_assert_nonnull(why);
		}
	}
	/* A result that is not a measurement is not written. */
	set_run(&result->evidence->decode, AXIS_PROBE_RUN_SIGNALLED, SIGSEGV, NULL);
	g_assert_null(axis_verify_result_to_json(result));

	/* The description: written and read back; one with another kind of name
	 * or a plan out of bounds is refused. */
	{
		g_autoptr(AxisVerifyWork) work = g_new0(AxisVerifyWork, 1);
		AxisWorkerJob job;
		g_autofree gchar *claimed = NULL;
		g_autoptr(AxisWorkerJob) got = NULL;
		g_autofree gchar *bad = NULL;
		g_autofree gchar *why = NULL;
		AxisWorkerJob *refused = NULL;

		work->volume = g_strdup("3f2a5c1e-7b9d-4e2f-8a6b-1c3d5e7f9a0b");
		work->root = g_strdup("Movies");
		work->path = g_strdup("Example (2001)/Example (2001).mkv");
		work->size = 1200;
		work->mtime_sec = 1700000000;
		work->mtime_nsec = 5;
		work->inode = 77;
		work->source_sample = hex_of('e');
		work->output = g_strdup("41-1.tmp");
		work->output_size = 600;
		work->plan = axis_verify_plan_copy(plan);
		g_assert_true(axis_verify_work_check(work, NULL));
		memset(&job, 0, sizeof(job));
		job.id = 9;
		job.kind = (gchar *)AXIS_WORKER_KIND_VERIFY;
		job.lease_token = (gchar *)"0b8a7c1e-1d2e-4f3a-9b8c-7d6e5f4a3b2c";
		job.lease_ms = 60000;
		job.heartbeat_ms = 15000;
		job.attempt = 1;
		job.verify = work;
		claimed = axis_worker_claimed_to_json(&job, NULL);
		g_assert_true(axis_worker_claimed_parse(claimed, strlen(claimed), &got, NULL, NULL));
		g_assert_nonnull(got->verify);
		g_assert_cmpstr(got->verify->output, ==, "41-1.tmp");
		g_assert_cmpint(got->verify->output_size, ==, 600);
		g_assert_cmpuint(got->verify->plan->n_tracks, ==, 2);
		g_assert_cmpuint(got->verify->plan->n_points, ==, 2);
		bad = g_strdup(claimed);
		*strstr(bad, "41-1.tmp") = 'x';
		g_assert_false(axis_worker_claimed_parse(bad, strlen(bad), &refused, NULL, &why));
		g_assert_null(refused);
		g_assert_nonnull(why);
	}
	plan_clear(&p);
}

/* ── Check 5's second look at copied tracks ─────────────────────── */

/* What a decoder says of a damaged sound packet (made-up addresses), and
 * the null muxer's complaint about a timestamp that went back. */
#define AAC_SAID(address, stream) \
	"[aac @ 0x" address "] Number of bands (63) exceeds limit (51).\n" \
	"[aist#0:" stream "/aac @ 0x" address "] [dec:aac @ 0x" address "] Error submitting packet to decoder: " \
	"Invalid data found when processing input\n"
#define BACK_SAID(address, stream, from, to) \
	"[null @ 0x" address "] Application provided invalid, non monotonically increasing dts to muxer in stream " \
	stream ": " from " >= " to "\n"

/* A track decoded alone that ended as @status, @code, saying @text. */
static void
alone_saying(
	AxisVerifyAlone    *alone,
	AxisProbeRunStatus  status,
	gint                code,
	const gchar        *text
){
	axis_verify_alone_clear(alone);
	alone->measured = TRUE;
	alone->run.status = status;
	alone->run.code = code;
	axis_verify_alone_said(alone, (const guint8 *)text, text != NULL ? strlen(text) : 0, AXIS_VERIFY_ERROR_CAP, TRUE);
}

/* The same decoder's words in a decode to the end, which goes on past
 * each fault and says only what the decoder says. */
#define AAC_WHOLE(address) "[aac @ 0x" address "] Number of bands (63) exceeds limit (51).\n"

/* @alone's packets listed: @packets of them on a clock of @num/@den, their
 * sizes and CRCs signed @content. */
static void
listed(
	AxisVerifyAlone *alone,
	guint64          packets,
	gint             num,
	gint             den,
	gchar            content
){
	alone->listed = TRUE;
	alone->packets = packets;
	alone->time_base_num = num;
	alone->time_base_den = den;
	g_free(alone->content);
	alone->content = hex_of(content);
}

/* The full decode of @e ended as @status, @code, saying @text: its run and
 * its signature, as axis_verify_measure_decode() keeps them. */
static void
decode_saying(
	AxisVerifyEvidence *e,
	AxisProbeRunStatus  status,
	gint                code,
	const gchar        *text
){
	set_run(&e->decode, status, code, text);
	g_clear_pointer(&e->decode_signature, g_free);
	if (text != NULL)
		e->decode_signature = axis_verify_decode_signature((const guint8 *)text, strlen(text), AXIS_VERIFY_ERROR_CAP,
			TRUE);
}

/* A converted file's track decoded alone up to its first error, ending as
 * @status, @code, saying @text, signed as the full decode is. */
static void
first_saying(
	AxisVerifyAlone    *first,
	AxisProbeRunStatus  status,
	gint                code,
	const gchar        *text
){
	alone_saying(first, status, code, text);
	g_clear_pointer(&first->signature, g_free);
	if (text != NULL)
		first->signature = axis_verify_decode_signature((const guint8 *)text, strlen(text), AXIS_VERIFY_ERROR_CAP,
			TRUE);
}

static gboolean
dts_line(const gchar *line)
{
	return axis_verify_dts_line(line, strlen(line));
}

/* Spec (conversion-execution, check 5's second look): a track's faults are
 * compared by what its decode says with the addresses, stream numbers and
 * timestamps taken out; standard error that was cut is not compared. */
static void
test_alone_said(void)
{
	AxisVerifyAlone a;
	AxisVerifyAlone b;
	g_autofree gchar *long_text = NULL;

	memset(&a, 0, sizeof(a));
	memset(&b, 0, sizeof(b));

	/* A timestamp that did not increase, by any step; not one that did. */
	g_assert_true(dts_line("[null @ 0x55d0c0ffee00] Application provided invalid, non monotonically increasing dts to "
		"muxer in stream 1: 75008 >= 63328"));
	g_assert_true(dts_line(EQ_HEAD "0: 5 >= 5"));
	g_assert_true(dts_line(EQ_HEAD "0: 5 >= -7"));
	g_assert_false(dts_line(EQ_HEAD "0: 5 >= 6"));
	g_assert_false(dts_line(EQ_HEAD "0: 5 >= 4 and more"));
	g_assert_false(dts_line("[h264 @ 0x55d0c0ffee00] error while decoding MB 6 0, bytestream 651"));

	/* The same fault at other addresses and stream numbers: the same
	 * signature; another fault: another. */
	alone_saying(&a, AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("55d0c0a1b2c0", "1"));
	alone_saying(&b, AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("7f00ee120000", "3"));
	g_assert_nonnull(a.signature);
	g_assert_cmpuint(strlen(a.signature), ==, 64);
	g_assert_cmpstr(a.signature, ==, b.signature);
	g_assert_cmpuint(a.dts, ==, 0);
	g_assert_cmpuint(a.other_bytes, ==, strlen(AAC_SAID("55d0c0a1b2c0", "1")));
	g_assert_cmpuint(a.run.error_bytes, ==, a.other_bytes);
	g_assert_nonnull(a.run.said);
	alone_saying(&b, AXIS_PROBE_RUN_EXITED, 183, "[aac @ 0x55d0c0a1b2c0] Number of bands (62) exceeds limit (51).\n");
	g_assert_cmpstr(a.signature, !=, b.signature);
	/* A last line without its newline is not the same as one with it. */
	alone_saying(&b, AXIS_PROBE_RUN_EXITED, 183, "[aac @ 0x1] Number of bands (63) exceeds limit (51).");
	alone_saying(&a, AXIS_PROBE_RUN_EXITED, 183, "[aac @ 0x2] Number of bands (63) exceeds limit (51).\n");
	g_assert_cmpstr(a.signature, !=, b.signature);

	/* Timestamps that went back: counted, the same signature for as many
	 * lines whatever their numbers, another for more of them. */
	alone_saying(&a, AXIS_PROBE_RUN_OK, 0, BACK_SAID("55d0c0a1", "1", "75008", "63328") BACK_SAID("55d0c0a1", "1",
		"98336", "86656"));
	alone_saying(&b, AXIS_PROBE_RUN_OK, 0, BACK_SAID("7f00", "4", "12", "3") BACK_SAID("7f00", "4", "40", "40"));
	g_assert_cmpuint(a.dts, ==, 2);
	g_assert_cmpuint(a.other_bytes, ==, 0);
	g_assert_cmpstr(a.signature, ==, b.signature);
	alone_saying(&b, AXIS_PROBE_RUN_OK, 0, BACK_SAID("7f00", "4", "12", "3") BACK_SAID("7f00", "4", "40", "40")
		BACK_SAID("7f00", "4", "41", "41"));
	g_assert_cmpuint(b.dts, ==, 3);
	g_assert_cmpstr(a.signature, !=, b.signature);

	/* Nothing said, said past the cap, or not read to its end: no
	 * signature, nothing counted. */
	alone_saying(&a, AXIS_PROBE_RUN_OK, 0, NULL);
	g_assert_null(a.signature);
	g_assert_cmpuint(a.run.error_bytes, ==, 0);
	long_text = g_strnfill(AXIS_VERIFY_ERROR_CAP, 'x');
	axis_verify_alone_clear(&a);
	a.measured = TRUE;
	a.run.status = AXIS_PROBE_RUN_EXITED;
	axis_verify_alone_said(&a, (const guint8 *)long_text, strlen(long_text), AXIS_VERIFY_ERROR_CAP, TRUE);
	g_assert_null(a.signature);
	g_assert_cmpuint(a.other_bytes, ==, AXIS_VERIFY_ERROR_CAP);
	axis_verify_alone_said(&a, (const guint8 *)BACK_SAID("1", "1", "5", "4"), strlen(BACK_SAID("1", "1", "5", "4")),
		AXIS_VERIFY_ERROR_CAP, FALSE);
	g_assert_null(a.signature);
	g_assert_cmpuint(a.dts, ==, 0);
	axis_verify_alone_clear(&a);
	axis_verify_alone_clear(&b);

	/* The full decode's signature keeps the stream numbers: the same words
	 * of the same track at other addresses are the same; of another track,
	 * or with a line more, they are not. */
	{
		g_autofree gchar *one = NULL;
		g_autofree gchar *again = NULL;
		g_autofree gchar *other = NULL;
		g_autofree gchar *more = NULL;
		const gchar *more_text;
		const gchar *cut_text;

		one = axis_verify_decode_signature((const guint8 *)AAC_SAID("55d0c0a1b2c0", "1"),
			strlen(AAC_SAID("55d0c0a1b2c0", "1")), AXIS_VERIFY_ERROR_CAP, TRUE);
		again = axis_verify_decode_signature((const guint8 *)AAC_SAID("7f00ee120000", "1"),
			strlen(AAC_SAID("7f00ee120000", "1")), AXIS_VERIFY_ERROR_CAP, TRUE);
		other = axis_verify_decode_signature((const guint8 *)AAC_SAID("7f00ee120000", "3"),
			strlen(AAC_SAID("7f00ee120000", "3")), AXIS_VERIFY_ERROR_CAP, TRUE);
		more_text = AAC_SAID("7f00ee120000", "1") "[null @ 0x1] Too many packets buffered for output stream 0:1.\n";
		more = axis_verify_decode_signature((const guint8 *)more_text, strlen(more_text), AXIS_VERIFY_ERROR_CAP, TRUE);
		g_assert_nonnull(one);
		g_assert_cmpstr(one, ==, again);
		g_assert_cmpstr(one, !=, other);
		g_assert_cmpstr(one, !=, more);
		cut_text = AAC_SAID("1", "1");
		g_assert_null(axis_verify_decode_signature((const guint8 *)cut_text, strlen(cut_text), strlen(cut_text), TRUE));
		g_assert_null(axis_verify_decode_signature((const guint8 *)cut_text, strlen(cut_text), AXIS_VERIFY_ERROR_CAP,
			FALSE));
		g_assert_null(axis_verify_decode_signature(NULL, 0, AXIS_VERIFY_ERROR_CAP, TRUE));
	}
}

/* The converted file's copied AAC track and the original's listed, alike:
 * 94 packets, the sizes and CRCs the same, the times on Matroska's clock
 * and an MP4's, two thirds of a millisecond apart at most. */
static void
listed_alike(AxisVerifyEvidence *e)
{
	listed(&e->output_alone[0], 94, 1, 1000, '5');
	listed(&e->source_alone[0], 94, 1, 48000, '5');
	e->times[0].compared = TRUE;
	e->times[0].largest_ns = 666667;
	e->times[0].unmatched = 0;
}

/* The original's AAC track as damaged_evidence() has it. */
static void
source_damaged(AxisVerifyEvidence *e)
{
	alone_saying(&e->source_alone[0], AXIS_PROBE_RUN_OK, 0, AAC_WHOLE("7f00ee120000"));
	listed_alike(e);
}

/* Evidence of plan_init()'s plan (the AAC 1 -> 1 and the subtitle 3 -> 2
 * copied) whose decode stopped at a fault of the copied AAC track, with the
 * second look made: decoded without the copied tracks it ends cleanly; the
 * AAC track decoded to its end fails, as the original's does, its packets
 * listed as the original's and their data the original's, and decoded to
 * its first error it says what the full decode said; the subtitle alone is
 * clean. */
static AxisVerifyEvidence *
damaged_evidence(void)
{
	AxisVerifyEvidence *e = good_evidence();

	decode_saying(e, AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("55d0c0a1b2c0", "1"));
	e->copied = TRUE;
	e->n_alone = 2;
	e->output_alone = g_new0(AxisVerifyAlone, 2);
	e->source_alone = g_new0(AxisVerifyAlone, 2);
	e->output_first = g_new0(AxisVerifyAlone, 2);
	e->times = g_new0(AxisVerifyTimes, 2);
	set_run(&e->rest, AXIS_PROBE_RUN_OK, 0, NULL);
	alone_saying(&e->output_alone[0], AXIS_PROBE_RUN_OK, 0, AAC_WHOLE("55d0c0a1b2c0"));
	alone_saying(&e->output_alone[1], AXIS_PROBE_RUN_OK, 0, NULL);
	listed(&e->output_alone[1], 2, 1, 1000, '6');
	source_damaged(e);
	first_saying(&e->output_first[0], AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("0123456789ab", "1"));
	set_run(&e->tracks, AXIS_PROBE_RUN_OK, 0, NULL);
	return e;
}

/* The judge of check 5 with its second look, on @e; TRUE when it passed. */
static gboolean
judged(
	const AxisVerifyEvidence  *e,
	const AxisVerifyPlan      *checks,
	const AxisConvertPlan     *plan,
	gchar                    **detail,
	gchar                    **damaged
){
	g_clear_pointer(detail, g_free);
	g_clear_pointer(damaged, g_free);
	return axis_verify_judge_whole_copied(e, checks, plan, detail, damaged);
}

/* Fails, with @why in its detail and no note. */
static void
assert_not_excused(
	const AxisVerifyEvidence *e,
	const AxisVerifyPlan     *checks,
	const AxisConvertPlan    *plan,
	const gchar              *why
){
	g_autofree gchar *detail = NULL;
	g_autofree gchar *damaged = NULL;

	if (judged(e, checks, plan, &detail, &damaged))
		g_error("excused: %s", detail);
	g_assert_null(damaged);
	g_assert_nonnull(detail);
	g_assert_true(g_str_has_prefix(detail, "A complete decode of the picture and the sound did not end cleanly: "));
	if (strstr(detail, why) == NULL)
		g_error("\"%s\" is not in: %s", why, detail);
}

/* Spec (conversion-execution, check 5's second look; review of
 * convert-source-already-damaged): check 5 passes, with a note, only when
 * every fault is a copied sound track's, the original's same track decoded
 * to its end fails the same way, its packets are the original's bit for bit
 * with the same times, and the full decode said what that track says up to
 * its first error; a fault of the picture or of a track made anew, a copied
 * track that differs, one clean in the original, a run stopped by a limit,
 * or a look not made is a rejection as before. */
static void
test_judge_copied(void)
{
	g_autoptr(AxisVerifyPlan) checks = NULL;
	g_autoptr(AxisVerifyEvidence) e = NULL;
	g_autofree gchar *detail = NULL;
	g_autofree gchar *damaged = NULL;
	g_autofree gchar *problem = NULL;
	g_autofree gchar *plain = NULL;
	Plan p;

	plan_init(&p);
	checks = axis_verify_plan_make(&p.plan, 4000, 2, 60000);
	g_assert_cmpuint(checks->n_tracks, ==, 2);

	/* Passed by the second look: the detail says so, and the note names
	 * the track by its number in the original. */
	e = damaged_evidence();
	if (!axis_verify_evidence_fits(e, checks, 600, 1200, &problem))
		g_error("refused: %s", problem);
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));
	g_assert_cmpstr(damaged, ==, "Sound track 2 (AAC) has the same decode errors in the original; it was copied "
		"unchanged.");
	g_assert_true(g_str_has_prefix(detail, "The picture and the tracks made anew decode from start to end without an "
		"error. Sound track 2 (AAC) has the same decode errors in the original; it was copied unchanged. What the "
		"decode says of it, the same in the original: Sound track 2 (AAC): [aac @ 0x55d0c0a1b2c0] Number of bands"));
	g_assert_nonnull(strstr(detail, "(SHA-256 of its packets aaaaaaaaaaaa... in both files)."));
	/* Without the second look, the sentence check 5 always wrote. */
	g_assert_false(axis_verify_judge_whole(e, &plain));
	g_assert_true(g_str_has_prefix(plain, "A complete decode of the picture and the sound did not end cleanly: "));

	/* Its packets not the original's. */
	g_free(e->source_hashes[0]);
	e->source_hashes[0] = hex_of('f');
	assert_not_excused(e, checks, &p.plan, "and its packets are not the original's (SHA-256 aaaaaaaaaaaa... in the "
		"converted file, ffffffffffff... in the original), so it is not shown to be no worse.");
	g_clear_pointer(&e->source_hashes, g_strfreev);
	assert_not_excused(e, checks, &p.plan, "its packets could not be compared with the original's");
	e->source_hashes = g_strdupv(e->output_hashes);
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));

	/* The original's track decodes cleanly: the conversion's fault. */
	alone_saying(&e->source_alone[0], AXIS_PROBE_RUN_OK, 0, NULL);
	assert_not_excused(e, checks, &p.plan, "the same track of the original decodes without an error, so the fault is "
		"the conversion's");
	/* It fails another way, or with another code, or was not decoded. */
	alone_saying(&e->source_alone[0], AXIS_PROBE_RUN_OK, 0, "[aac @ 0x7f00] Reserved bit set.\n");
	listed_alike(e);
	assert_not_excused(e, checks, &p.plan, "the same track of the original does not fail the same way (it says: "
		"[aac @ 0x7f00] Reserved bit set.)");
	alone_saying(&e->source_alone[0], AXIS_PROBE_RUN_EXITED, 1, AAC_WHOLE("7f00ee120000"));
	assert_not_excused(e, checks, &p.plan, "does not fail the same way");
	axis_verify_alone_clear(&e->source_alone[0]);
	assert_not_excused(e, checks, &p.plan, "the same track of the original could not be decoded to compare");
	source_damaged(e);
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));

	/* The picture or a track made anew fails too. */
	set_run(&e->rest, AXIS_PROBE_RUN_EXITED, 183, "[h264 @ 0x1] error while decoding MB 6 0, bytestream 651");
	assert_not_excused(e, checks, &p.plan, "Decoded again without its copied tracks, the picture and the tracks made "
		"anew did not end cleanly either: [h264 @ 0x1] error while decoding MB 6 0");
	set_run(&e->rest, AXIS_PROBE_RUN_OK, 0, NULL);
	/* What the full decode said names the picture's decoder, or it was
	 * stopped by a limit: no excuse, whatever a worker says it found. */
	decode_saying(e, AXIS_PROBE_RUN_EXITED, 183, "[vist#0:0/h264 @ 0x1] [dec:h264 @ 0x2] corrupt decoded frame");
	g_assert_false(judged(e, checks, &p.plan, &detail, &damaged));
	g_assert_null(damaged);
	g_clear_pointer(&plain, g_free);
	g_assert_false(axis_verify_judge_whole(e, &plain));
	g_assert_cmpstr(detail, ==, plain);
	decode_saying(e, AXIS_PROBE_RUN_TIMEOUT, 0, AAC_SAID("55d0c0a1b2c0", "1"));
	g_assert_false(judged(e, checks, &p.plan, &detail, &damaged));
	g_assert_null(damaged);
	decode_saying(e, AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("55d0c0a1b2c0", "1"));
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));

	/* Every copied track clean alone: the fault is not the original's. */
	alone_saying(&e->output_alone[0], AXIS_PROBE_RUN_OK, 0, NULL);
	axis_verify_alone_clear(&e->source_alone[0]);
	assert_not_excused(e, checks, &p.plan, "each copied track end cleanly, so what failed is not a track of the "
		"original");
	axis_verify_alone_clear(&e->output_alone[0]);
	assert_not_excused(e, checks, &p.plan, "Its copied tracks could not all be decoded apart");

	/* Timestamps that went back in the copied track, as often or more
	 * often in the original, at the original's times: excused, and said
	 * so; more often in the converted file, or at other times: not. */
	alone_saying(&e->output_alone[0], AXIS_PROBE_RUN_OK, 0, BACK_SAID("55d0", "0", "75008", "63328")
		BACK_SAID("55d0", "0", "98336", "86656"));
	alone_saying(&e->source_alone[0], AXIS_PROBE_RUN_OK, 0, BACK_SAID("7f00", "1", "75008", "63328")
		BACK_SAID("7f00", "1", "98336", "86656") BACK_SAID("7f00", "1", "99000", "99000"));
	listed_alike(e);
	decode_saying(e, AXIS_PROBE_RUN_OK, 0, BACK_SAID("55d0", "1", "75008", "63328") BACK_SAID("55d0", "1", "98336",
		"86656"));
	first_saying(&e->output_first[0], AXIS_PROBE_RUN_OK, 0, BACK_SAID("aa", "0", "75008", "63328") BACK_SAID("aa",
		"0", "98336", "86656"));
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));
	g_assert_cmpstr(damaged, ==, "Sound track 2 (AAC) has timestamps that do not increase in the original too (3 "
		"times there, 2 in the converted file); it was copied unchanged.");
	/* The same lines, but the packets' times are not the original's (the
	 * review's case: a timestamp put back part-way): not excused. */
	e->times[0].largest_ns = G_GUINT64_CONSTANT(3000000000);
	assert_not_excused(e, checks, &p.plan, "its packets' times are not the original's: a timestamp or a duration, "
		"from the track's first packet, differs by up to 3000 ms, more than the 1 ms that putting it on a "
		"container's clock explains");
	e->times[0].largest_ns = 666667;
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));
	alone_saying(&e->source_alone[0], AXIS_PROBE_RUN_OK, 0, BACK_SAID("7f00", "1", "75008", "63328"));
	listed_alike(e);
	assert_not_excused(e, checks, &p.plan, "does not fail the same way");
	/* Timestamps and another complaint: compared as any fault. */
	alone_saying(&e->source_alone[0], AXIS_PROBE_RUN_OK, 0, BACK_SAID("7f00", "1", "75008", "63328")
		BACK_SAID("7f00", "1", "98336", "86656") "[aac @ 0x1] Reserved bit set.\n");
	listed_alike(e);
	assert_not_excused(e, checks, &p.plan, "does not fail the same way");
	g_clear_pointer(&e, axis_verify_evidence_free);

	/* Without the second look (a worker of an earlier release): check 5
	 * as it always was. */
	e = damaged_evidence();
	axis_verify_evidence_drop_copied(e);
	g_assert_false(e->copied);
	g_assert_null(e->output_hashes);
	g_assert_false(judged(e, checks, &p.plan, &detail, &damaged));
	g_assert_null(damaged);
	g_clear_pointer(&plain, g_free);
	g_assert_false(axis_verify_judge_whole(e, &plain));
	g_assert_cmpstr(detail, ==, plain);
	g_clear_pointer(&e, axis_verify_evidence_free);

	/* A copied picture that fails is not excused, whatever is said of it. */
	{
		Plan q;
		g_autoptr(AxisVerifyPlan) copy_checks = NULL;

		plan_init(&q);
		q.streams[0].action = AXIS_CONVERT_COPY;
		q.streams[0].codec = (gchar *)"h264";
		copy_checks = axis_verify_plan_make(&q.plan, 4000, 2, 60000);
		g_assert_cmpuint(copy_checks->n_tracks, ==, 3);
		g_assert_cmpuint(copy_checks->tracks[0].output, ==, 0);
		e = good_evidence();
		g_strfreev(e->output_hashes);
		e->output_hashes = g_new0(gchar *, 4);
		e->output_hashes[0] = hex_of('a');
		e->output_hashes[1] = hex_of('b');
		e->output_hashes[2] = hex_of('9');
		g_strfreev(e->source_hashes);
		e->source_hashes = g_strdupv(e->output_hashes);
		set_run(&e->decode, AXIS_PROBE_RUN_EXITED, 183, "[h264 @ 0x1] error while decoding MB 6 0, bytestream 651");
		e->copied = TRUE;
		e->n_alone = 3;
		e->output_alone = g_new0(AxisVerifyAlone, 3);
		e->source_alone = g_new0(AxisVerifyAlone, 3);
		e->output_first = g_new0(AxisVerifyAlone, 3);
		e->times = g_new0(AxisVerifyTimes, 3);
		set_run(&e->rest, AXIS_PROBE_RUN_OK, 0, NULL);
		alone_saying(&e->output_alone[0], AXIS_PROBE_RUN_EXITED, 183, "[h264 @ 0x1] error while decoding MB 6 0\n");
		alone_saying(&e->source_alone[0], AXIS_PROBE_RUN_EXITED, 183, "[h264 @ 0x2] error while decoding MB 6 0\n");
		alone_saying(&e->output_alone[1], AXIS_PROBE_RUN_OK, 0, NULL);
		alone_saying(&e->output_alone[2], AXIS_PROBE_RUN_OK, 0, NULL);
		assert_not_excused(e, copy_checks, &q.plan, "the copied picture track 1 (H264) does not");
		assert_not_excused(e, copy_checks, &q.plan, "a picture track that does not decode cleanly is not excused");
		g_clear_pointer(&e, axis_verify_evidence_free);
		plan_clear(&q);
	}

	/* What a worker may not say of the second look. */
	e = damaged_evidence();
	g_clear_pointer(&problem, g_free);
	set_run(&e->decode, AXIS_PROBE_RUN_OK, 0, NULL);
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_cmpstr(problem, ==, "there is a second look at the decode where it was not to be made");
	g_clear_pointer(&e, axis_verify_evidence_free);
	e = damaged_evidence();
	g_clear_pointer(&problem, g_free);
	alone_saying(&e->source_alone[1], AXIS_PROBE_RUN_OK, 0, NULL);
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_cmpstr(problem, ==, "a track was decoded alone where it was not to be");
	g_clear_pointer(&e, axis_verify_evidence_free);
	e = damaged_evidence();
	g_clear_pointer(&problem, g_free);
	set_run(&e->rest, AXIS_PROBE_RUN_EXITED, 1, "x");
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_clear_pointer(&e, axis_verify_evidence_free);
	e = damaged_evidence();
	g_clear_pointer(&problem, g_free);
	e->hashed = FALSE;
	g_clear_pointer(&e->source_hashes, g_strfreev);
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_nonnull(problem);
	g_clear_pointer(&e, axis_verify_evidence_free);
	e = damaged_evidence();
	g_clear_pointer(&problem, g_free);
	e->output_alone[0].dts = 1000;
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_cmpstr(problem, ==, "a track decoded alone has figures that do not agree");
	g_clear_pointer(&e, axis_verify_evidence_free);
	e = damaged_evidence();
	g_clear_pointer(&problem, g_free);
	e->n_alone = 1;
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	e->n_alone = 2;
	g_clear_pointer(&e, axis_verify_evidence_free);

	/* In the protocol: written and read back the same; a result without
	 * it is read as before; one that says too much is refused. */
	{
		g_autoptr(AxisVerifyResult) result = g_new0(AxisVerifyResult, 1);
		g_autoptr(AxisVerifyResult) read = NULL;
		g_autofree gchar *json = NULL;
		g_autofree gchar *again = NULL;
		static const struct
		{
			const gchar *from;
			const gchar *to;
		} changes[] = {
			{ "\"copied\":{\"rest\"", "\"copied\":{\"more\":1,\"rest\"" },
			{ "\"tracks\":[{\"output\"", "\"tracks\":[{\"extra\":null,\"output\"" },
			{ "\"dts\":0", "\"dts\":-1" },
			{ "\"other_bytes\":", "\"other_bytes\":\"x\",\"y\":" },
			{ "\"signature\":\"", "\"signature\":\"Z" },
			{ "\"tracks\":[{", "\"tracks\":[],\"x\":[{" },
			{ "\"decode\":\"", "\"decode\":\"Z" },
			{ "\"packets\":94", "\"packets\":null" },
			{ "\"time_base\":[1,", "\"time_base\":[0," },
			{ "\"time_base\":[1,1000]", "\"time_base\":[1,1000,1]" },
			{ "\"content\":\"", "\"content\":\"Z" },
			{ "\"times\":{", "\"times\":{\"x\":1," },
			{ "\"largest_ns\":", "\"largest_ns\":-" },
			{ "\"first\":{", "\"first\":{\"y\":1," }
		};
		guint i;

		result->output = g_strdup("41-1.tmp");
		result->output_size = 600;
		result->evidence = damaged_evidence();
		set_run(&result->evidence->points[0].run, AXIS_PROBE_RUN_OK, 0, NULL);
		json = axis_verify_result_to_json(result);
		g_assert_nonnull(json);
		g_assert_nonnull(strstr(json, "\"copied\":{\"rest\":"));
		read = axis_verify_result_parse(json, strlen(json), &problem);
		if (read == NULL)
			g_error("%s: %s", json, problem);
		again = axis_verify_result_to_json(read);
		g_assert_cmpstr(again, ==, json);
		g_assert_true(read->evidence->copied);
		g_assert_cmpuint(read->evidence->n_alone, ==, 2);
		g_assert_cmpstr(read->evidence->output_alone[0].signature, ==, result->evidence->output_alone[0].signature);
		g_assert_false(read->evidence->source_alone[1].measured);
		g_assert_cmpstr(read->evidence->decode_signature, ==, result->evidence->decode_signature);
		g_assert_true(read->evidence->output_alone[0].listed);
		g_assert_cmpuint(read->evidence->output_alone[0].packets, ==, 94);
		g_assert_cmpint(read->evidence->source_alone[0].time_base_den, ==, 48000);
		g_assert_cmpstr(read->evidence->source_alone[0].content, ==, result->evidence->source_alone[0].content);
		g_assert_true(read->evidence->times[0].compared);
		g_assert_cmpuint(read->evidence->times[0].largest_ns, ==, 666667);
		g_assert_false(read->evidence->times[1].compared);
		g_assert_cmpstr(read->evidence->output_first[0].signature, ==, result->evidence->output_first[0].signature);
		g_assert_false(read->evidence->output_first[1].measured);
		g_assert_true(axis_verify_evidence_fits(read->evidence, checks, 600, 1200, NULL));
		g_assert_true(judged(read->evidence, checks, &p.plan, &detail, &damaged));
		for (i = 0; i < G_N_ELEMENTS(changes); i++) {
			g_autofree gchar *bad = NULL;
			const gchar *at = strstr(json, changes[i].from);
			g_autoptr(AxisVerifyResult) refused = NULL;
			g_autofree gchar *why = NULL;

			if (at == NULL)
				g_error("not in the result: %s", changes[i].from);
			bad = g_strdup_printf("%.*s%s%s", (gint)(at - json), json, changes[i].to, at + strlen(changes[i].from));
			refused = axis_verify_result_parse(bad, strlen(bad), &why);
			if (refused != NULL)
				g_error("accepted: %s", bad);
			g_assert_nonnull(why);
		}
		/* The worker's answer to a daemon that refuses it: the same result
		 * without the second look, as workers before it wrote it. */
		axis_verify_evidence_drop_copied(result->evidence);
		g_clear_pointer(&json, g_free);
		json = axis_verify_result_to_json(result);
		g_assert_nonnull(json);
		g_assert_null(strstr(json, "copied"));
		g_assert_nonnull(strstr(json, "\"},\"hashes\":null},\"packets\""));
	}
	plan_clear(&p);
}

/* Spec (conversion-execution, check 5's second look; review of
 * convert-source-already-damaged, items 1 to 4): the pass is tied to what
 * the full decode said, and covers the copied track's packets and times:
 * a copied subtitle that fails too, a full decode that said more or other
 * than the excused track says up to its first error (or could not be read
 * whole), a track whose list has other packets, other contents, times that
 * do not match or a clock too coarse, and a run of the look stopped by a
 * limit are rejections; times within one tick of the coarser clock pass. */
static void
test_judge_copied_tied(void)
{
	g_autoptr(AxisVerifyPlan) checks = NULL;
	g_autoptr(AxisVerifyEvidence) e = NULL;
	g_autofree gchar *detail = NULL;
	g_autofree gchar *damaged = NULL;
	g_autofree gchar *problem = NULL;
	Plan p;

	plan_init(&p);
	checks = axis_verify_plan_make(&p.plan, 4000, 2, 60000);

	/* A copied subtitle that fails alone, as it does in the original,
	 * beside the sound track damaged in the original: not excused. */
	e = damaged_evidence();
	alone_saying(&e->output_alone[1], AXIS_PROBE_RUN_OK, 0, BACK_SAID("55d0", "0", "4000", "3000"));
	listed(&e->output_alone[1], 2, 1, 1000, '6');
	alone_saying(&e->source_alone[1], AXIS_PROBE_RUN_OK, 0, BACK_SAID("7f00", "0", "4000", "3000"));
	listed(&e->source_alone[1], 2, 1, 1000, '6');
	e->times[1].compared = TRUE;
	first_saying(&e->output_first[1], AXIS_PROBE_RUN_OK, 0, BACK_SAID("55d0", "0", "4000", "3000"));
	if (!axis_verify_evidence_fits(e, checks, 600, 1200, &problem))
		g_error("refused: %s", problem);
	assert_not_excused(e, checks, &p.plan, "the copied subtitle track 4 (SUBRIP) does not ([null @ 0x55d0] "
		"Application provided invalid");
	assert_not_excused(e, checks, &p.plan, "only a copied sound track is excused, since the full decode reads only "
		"the picture and the sound");
	g_clear_pointer(&e, axis_verify_evidence_free);

	/* The full decode said more than the excused track says up to its
	 * first error (the tracks read together): not excused; nor where it
	 * said the same of another track, could not be read whole, ended
	 * otherwise, or the track was not decoded to its first error. */
	e = damaged_evidence();
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));
	decode_saying(e, AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("55d0c0a1b2c0", "1") "[vost#0:1/null @ 0x1] Too many "
		"packets buffered for output stream 0:1.\n");
	assert_not_excused(e, checks, &p.plan, "but the full decode did not say what one of them says decoded alone up to "
		"its first error, so not every fault it found is shown to be the original's.");
	decode_saying(e, AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("55d0c0a1b2c0", "3"));
	assert_not_excused(e, checks, &p.plan, "but the full decode did not say what one of them says");
	decode_saying(e, AXIS_PROBE_RUN_EXITED, 1, AAC_SAID("55d0c0a1b2c0", "1"));
	assert_not_excused(e, checks, &p.plan, "but the full decode did not say what one of them says");
	decode_saying(e, AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("55d0c0a1b2c0", "1"));
	g_clear_pointer(&e->decode_signature, g_free);
	assert_not_excused(e, checks, &p.plan, "but what the full decode said could not be read whole, so it is not shown "
		"to be only their faults.");
	decode_saying(e, AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("55d0c0a1b2c0", "1"));
	axis_verify_alone_clear(&e->output_first[0]);
	assert_not_excused(e, checks, &p.plan, "but the full decode did not say what one of them says");
	first_saying(&e->output_first[0], AXIS_PROBE_RUN_TIMEOUT, 0, AAC_SAID("0123456789ab", "1"));
	assert_not_excused(e, checks, &p.plan, "but the full decode did not say what one of them says");
	first_saying(&e->output_first[0], AXIS_PROBE_RUN_EXITED, 183, AAC_SAID("0123456789ab", "1"));
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));

	/* The packets: as many, the same sizes and CRCs, listed whole in both
	 * files and compared. */
	e->output_alone[0].packets = 80;
	assert_not_excused(e, checks, &p.plan, "it has 80 packets and the same track of the original 94");
	e->output_alone[0].packets = 94;
	g_free(e->output_alone[0].content);
	e->output_alone[0].content = hex_of('7');
	assert_not_excused(e, checks, &p.plan, "its packets are not the original's (their sizes or CRCs differ, packet by "
		"packet)");
	listed_alike(e);
	e->output_alone[0].listed = FALSE;
	assert_not_excused(e, checks, &p.plan, "its packets could not be listed whole in both files to compare them with "
		"the original's");
	listed_alike(e);
	e->times[0].compared = FALSE;
	assert_not_excused(e, checks, &p.plan, "could not be listed whole");
	listed_alike(e);
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));

	/* The times: within one tick of the coarser clock (Matroska's
	 * millisecond here), every one known in both files, on a clock fine
	 * enough. */
	e->times[0].largest_ns = 1000000;
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));
	e->times[0].largest_ns = 1000001;
	assert_not_excused(e, checks, &p.plan, "differs by up to 1.000001 ms, more than the 1 ms that putting it on a "
		"container's clock explains");
	e->times[0].largest_ns = 666667;
	e->times[0].unmatched = 2;
	assert_not_excused(e, checks, &p.plan, "2 of its packets' timestamps or durations are known in one file and not in "
		"the other");
	e->times[0].unmatched = 0;
	e->source_alone[0].time_base_num = 1;
	e->source_alone[0].time_base_den = 5;
	assert_not_excused(e, checks, &p.plan, "its packets' times are kept on a clock that ticks only every 200 ms, too "
		"coarse to compare them with the original's");
	listed_alike(e);
	/* Two MP4 clocks, finer: a millisecond is too far apart. */
	listed(&e->output_alone[0], 94, 1, 48000, '5');
	e->times[0].largest_ns = 1000000;
	assert_not_excused(e, checks, &p.plan, "differs by up to 1 ms, more than the 0.020834 ms");
	listed_alike(e);
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));

	/* A run of the look stopped by a limit: the converted file's track
	 * decoded to its end, or the original's. */
	e->output_alone[0].run.status = AXIS_PROBE_RUN_TIMEOUT;
	assert_not_excused(e, checks, &p.plan, "its decode to the end did not finish in time and was stopped, so it could "
		"not be compared");
	e->output_alone[0].run.status = AXIS_PROBE_RUN_TOO_MUCH;
	assert_not_excused(e, checks, &p.plan, "its decode to the end wrote more output than is accepted and was stopped");
	e->output_alone[0].run.status = AXIS_PROBE_RUN_OK;
	e->source_alone[0].run.status = AXIS_PROBE_RUN_TIMEOUT;
	assert_not_excused(e, checks, &p.plan, "the decode to the end of the same track of the original did not finish "
		"in time and was stopped, so it could not be compared");
	e->source_alone[0].run.status = AXIS_PROBE_RUN_OK;
	g_assert_true(judged(e, checks, &p.plan, &detail, &damaged));

	/* What a worker may not say of the lists and the times. */
	g_clear_pointer(&problem, g_free);
	e->output_first[0].listed = TRUE;
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_cmpstr(problem, ==, "a track's packet list has figures that do not agree");
	e->output_first[0].listed = FALSE;
	g_clear_pointer(&problem, g_free);
	e->output_alone[0].listed = FALSE;
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_cmpstr(problem, ==, "a track's packet list has figures that do not agree");
	listed_alike(e);
	g_clear_pointer(&problem, g_free);
	e->times[1].largest_ns = 5;
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_cmpstr(problem, ==, "a track's packet times were compared where they could not be");
	e->times[1].largest_ns = 0;
	g_clear_pointer(&problem, g_free);
	axis_verify_alone_clear(&e->source_alone[0]);
	e->times[0].compared = FALSE;
	e->times[0].largest_ns = 0;
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_cmpstr(problem, ==, "a track was decoded alone where it was not to be");
	g_clear_pointer(&e, axis_verify_evidence_free);
	e = damaged_evidence();
	g_clear_pointer(&problem, g_free);
	g_free(e->decode_signature);
	e->decode_signature = hex_of('1');
	g_free(e->decode.said);
	e->decode.said = NULL;
	e->decode.error_bytes = 0;
	e->decode.status = AXIS_PROBE_RUN_EXITED;
	g_assert_false(axis_verify_evidence_fits(e, checks, 600, 1200, &problem));
	g_assert_cmpstr(problem, ==, "the decode's signature does not agree with what it said");
	g_clear_pointer(&e, axis_verify_evidence_free);
	plan_clear(&p);
}

/* ── The whole file's digest ────────────────────────────────────── */

static gchar *
scratch_file(
	const gchar *dir,
	gsize        size
){
	g_autofree gchar *data = g_malloc(size);
	gchar *path = g_build_filename(dir, "whole.bin", NULL);
	gsize i;

	for (i = 0; i < size; i++)
		data[i] = (gchar)(i * 7 + 3);
	g_assert_true(g_file_set_contents(path, data, (gssize)size, NULL));
	return path;
}

/* Spec (conversion-execution): the SHA-256 of a whole file binds a worker's
 * measurements to the file; it is plain (what sha256sum says), read without
 * moving the descriptor's offset, and refuses a file of another length. */
static void
test_whole_digest(void)
{
	g_autofree gchar *dir = g_dir_make_tmp("axis-verify-XXXXXX", NULL);
	g_autofree gchar *path = scratch_file(dir, 9 * 1024 * 1024 + 5);
	g_autofree gchar *content = NULL;
	g_autofree gchar *hex = NULL;
	g_autofree gchar *expected = NULL;
	gsize length = 0;
	gint stop = 0;
	gint err = 0;
	gint fd;

	g_assert_true(g_file_get_contents(path, &content, &length, NULL));
	expected = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)content, length);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	g_assert_cmpint(lseek(fd, 1234, SEEK_SET), ==, 1234);
	g_assert_true(axis_file_whole_digest(fd, (gint64)length, NULL, &hex, &err));
	g_assert_cmpstr(hex, ==, expected);
	g_assert_cmpint(lseek(fd, 0, SEEK_CUR), ==, 1234);
	g_clear_pointer(&hex, g_free);
	/* Shorter or longer than it must be. */
	g_assert_false(axis_file_whole_digest(fd, (gint64)length + 1, NULL, &hex, &err));
	g_assert_cmpint(err, ==, EIO);
	g_assert_false(axis_file_whole_digest(fd, (gint64)length - 1, NULL, &hex, &err));
	g_assert_cmpint(err, ==, EIO);
	/* Stopped. */
	stop = 1;
	g_assert_false(axis_file_whole_digest(fd, (gint64)length, &stop, &hex, &err));
	g_assert_cmpint(err, ==, ECANCELED);
	g_assert_null(hex);
	close(fd);
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* ── The measurements, for real ─────────────────────────────────── */

static gboolean
run(const gchar *const *argv)
{
	gint status = 0;

	if (!g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
	                  G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &status, NULL))
		return FALSE;
	return g_spawn_check_wait_status(status, NULL);
}

static void
measure_all(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   src,
	gint                   out,
	AxisVerifyEvidence    *e
){
	guint k;

	axis_verify_measure_decode(tools, plan, out, e);
	axis_verify_measure_packets(tools, plan, src, out, e);
	axis_verify_measure_tracks(tools, plan, src, e);
	for (k = 0; k < plan->n_points; k++)
		axis_verify_measure_point(tools, plan, k, src, out, e);
}

/* Spec (conversion-execution): the measurements of a good output pass every
 * judge; those of a cut output fail one. */
static void
test_measure(void)
{
	g_autofree gchar *found = g_find_program_in_path("ffmpeg");
	g_autofree gchar *found_probe = g_find_program_in_path("ffprobe");
	g_autofree gchar *dir = NULL;
	g_autofree gchar *clip = NULL;
	g_autofree gchar *cut = NULL;
	g_autofree gchar *detail = NULL;
	g_autofree gchar *content = NULL;
	g_autoptr(AxisVerifyPlan) plan = NULL;
	g_autoptr(AxisVerifyEvidence) good = NULL;
	g_autoptr(AxisVerifyEvidence) bad = NULL;
	const gchar *programs[2];
	const gchar *probe_programs[2];
	AxisVerifyTools tools;
	gsize length = 0;
	guint64 packets = 0;
	gint src;
	gint out;
	guint k;

	/* Nothing is made before this. */
	if (found == NULL || found_probe == NULL) {
		g_test_skip("ffmpeg is not installed");
		return;
	}
	dir = g_dir_make_tmp("axis-verify-XXXXXX", NULL);
	clip = g_build_filename(dir, "clip.mkv", NULL);
	cut = g_build_filename(dir, "cut.mkv", NULL);
	{
		const gchar *argv[] = {
			"ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=24:duration=2",
			"-f", "lavfi", "-i", "sine=frequency=440:duration=2", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a",
			"aac", "-b:a", "96k", clip, NULL
		};

		g_assert_true(run(argv));
	}
	g_assert_true(g_file_get_contents(clip, &content, &length, NULL));
	g_assert_true(g_file_set_contents(cut, content, (gssize)(length / 2), NULL));

	/* The picture 0 -> 0 and the AAC copied 1 -> 1, two points: the clip
	 * itself as its own "converted" file. */
	plan = axis_verify_plan_new();
	plan->picture_source = 0;
	plan->picture_output = 0;
	axis_verify_plan_add_track(plan, 1, 1, TRUE);
	plan->n_points = 2;
	plan->points[0].start_ms = 300;
	plan->points[0].length_ms = 500;
	plan->points[1].start_ms = 1200;
	plan->points[1].length_ms = 500;
	plan->timeout_ms = 120000;
	/* The runner runs a program by its path: it searches nothing. */
	programs[0] = found;
	programs[1] = NULL;
	probe_programs[0] = found_probe;
	probe_programs[1] = NULL;
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = programs;
	tools.ffprobe = probe_programs;
	tools.scratch = dir;
	tools.threads = 1;

	src = open(clip, O_RDONLY | O_CLOEXEC);
	out = open(clip, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(src, >=, 0);
	g_assert_cmpint(out, >=, 0);
	good = axis_verify_evidence_new();
	measure_all(&tools, plan, src, out, good);
	g_assert_true(axis_verify_evidence_complete(good, plan));
	g_assert_nonnull(good->output_hashes);
	g_assert_nonnull(good->source_hashes);
	g_assert_true(axis_verify_judge_whole(good, &detail));
	g_clear_pointer(&detail, g_free);
	g_assert_true(axis_verify_judge_packets(good, &packets, &detail));
	g_assert_cmpuint(packets, ==, 48);
	g_assert_cmpstr(good->output_hashes[0], ==, good->source_hashes[0]);
	for (k = 0; k < 2; k++) {
		g_assert_true(good->points[k].read);
		g_assert_cmpfloat(good->points[k].lowest, >, 0.999);
	}
	g_assert_true(axis_verify_judge_picture(good, 2, 0.85, &detail));
	g_clear_pointer(&detail, g_free);
	close(out);

	/* Half of it: whatever the decode says, the packets are not all there. */
	out = open(cut, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(out, >=, 0);
	bad = axis_verify_evidence_new();
	measure_all(&tools, plan, src, out, bad);
	g_assert_false(axis_verify_judge_whole(bad, &detail) && axis_verify_judge_packets(bad, &packets, &detail));
	close(out);
	close(src);

	g_assert_cmpint(g_unlink(clip), ==, 0);
	g_assert_cmpint(g_unlink(cut), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* @from converted as Axis plans it here: the picture made anew, the sound
 * copied; then, where @stream is not NULL, @count packets of it damaged
 * from @first (axis_test_media_damage()). */
static void
converted_from(
	const gchar *from,
	const gchar *to,
	const gchar *stream,
	guint        first,
	guint        count
){
	const gchar *argv[] = {
		"ffmpeg", "-nostdin", "-v", "error", "-y", "-i", from, "-map", "0:0", "-map", "0:1", "-c:v", "libx264",
		"-crf", "30", "-pix_fmt", "yuv420p", "-c:a", "copy", to, NULL
	};

	g_assert_true(run(argv));
	if (stream != NULL)
		g_assert_true(axis_test_media_damage(to, stream, first, count, 1));
}

/* @from converted the same way, with a fault of the conversion in its copied
 * sound track made by the bitstream filter @filter (a muxing fault's stand-in:
 * timestamps moved part-way, packets dropped). */
static void
converted_with(
	const gchar *from,
	const gchar *to,
	const gchar *filter
){
	const gchar *argv[] = {
		"ffmpeg", "-nostdin", "-v", "error", "-y", "-i", from, "-map", "0:0", "-map", "0:1", "-c:v", "libx264",
		"-crf", "30", "-pix_fmt", "yuv420p", "-c:a", "copy", "-bsf:a", filter, to, NULL
	};

	g_assert_true(run(argv));
}

/* Check 5 and its second look measured on @out against @src, judged. */
static gboolean
copied_judged(
	const AxisVerifyTools  *tools,
	const AxisVerifyPlan   *checks,
	const AxisConvertPlan  *plan,
	const gchar            *src_path,
	const gchar            *out_path,
	AxisVerifyEvidence    **evidence,
	gchar                 **detail,
	gchar                 **damaged
){
	gint src = open(src_path, O_RDONLY | O_CLOEXEC);
	gint out = open(out_path, O_RDONLY | O_CLOEXEC);
	gboolean passed;

	g_assert_cmpint(src, >=, 0);
	g_assert_cmpint(out, >=, 0);
	g_clear_pointer(evidence, axis_verify_evidence_free);
	g_clear_pointer(detail, g_free);
	g_clear_pointer(damaged, g_free);
	*evidence = axis_verify_evidence_new();
	axis_verify_measure_decode(tools, checks, out, *evidence);
	axis_verify_measure_copied(tools, checks, out, src, *evidence);
	if (!(*evidence)->hashed)
		axis_verify_measure_tracks(tools, checks, src, *evidence);
	passed = axis_verify_judge_whole_copied(*evidence, checks, plan, detail, damaged);
	close(src);
	close(out);
	return passed;
}

/* Spec (conversion-execution, check 5's second look; review of
 * convert-source-already-damaged), for real: an E-AC-3 track damaged in the
 * original and copied passes check 5 with the note; the same damage made
 * by the conversion (a clean original), more damage than the original's,
 * and a damaged picture are rejections. */
static void
test_measure_copied(void)
{
	g_autofree gchar *found = g_find_program_in_path("ffmpeg");
	g_autofree gchar *found_probe = g_find_program_in_path("ffprobe");
	g_autofree gchar *dir = NULL;
	g_autofree gchar *clean = NULL;
	g_autofree gchar *damaged_src = NULL;
	g_autofree gchar *out = NULL;
	g_autofree gchar *detail = NULL;
	g_autofree gchar *damaged = NULL;
	g_autoptr(AxisVerifyPlan) checks = NULL;
	g_autoptr(AxisVerifyEvidence) e = NULL;
	AxisConvertStream streams[2];
	AxisConvertPlan plan;
	const gchar *programs[2];
	const gchar *probe_programs[2];
	AxisVerifyTools tools;

	if (found == NULL || found_probe == NULL) {
		g_test_skip("ffmpeg is not installed");
		return;
	}
	dir = g_dir_make_tmp("axis-verify-XXXXXX", NULL);
	clean = g_build_filename(dir, "clean.mkv", NULL);
	damaged_src = g_build_filename(dir, "damaged.mkv", NULL);
	out = g_build_filename(dir, "out.mkv", NULL);
	{
		const gchar *argv[] = {
			"ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=24:duration=4",
			"-f", "lavfi", "-i", "sine=frequency=440:duration=4", "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a",
			"eac3", "-b:a", "192k", clean, NULL
		};
		const gchar *copy[] = { "cp", clean, damaged_src, NULL };

		g_assert_true(run(argv));
		g_assert_true(run(copy));
	}
	/* The original's sound damaged a second and a half in. */
	g_assert_true(axis_test_media_damage(damaged_src, "a:0", 40, 3, 0));

	/* The picture 0 -> 0 made anew, the E-AC-3 1 -> 1 copied. */
	memset(streams, 0, sizeof(streams));
	streams[0].position = 0;
	streams[0].source = 0;
	streams[0].kind = AXIS_STREAM_VIDEO;
	streams[0].action = AXIS_CONVERT_ENCODE;
	streams[0].codec = (gchar *)"h264";
	streams[1].position = 1;
	streams[1].source = 1;
	streams[1].kind = AXIS_STREAM_AUDIO;
	streams[1].action = AXIS_CONVERT_COPY;
	streams[1].codec = (gchar *)"eac3";
	memset(&plan, 0, sizeof(plan));
	plan.streams = g_ptr_array_new();
	g_ptr_array_add(plan.streams, &streams[0]);
	g_ptr_array_add(plan.streams, &streams[1]);
	checks = axis_verify_plan_make(&plan, 4000, 2, 120000);
	g_assert_cmpuint(checks->n_tracks, ==, 1);
	programs[0] = found;
	programs[1] = NULL;
	probe_programs[0] = found_probe;
	probe_programs[1] = NULL;
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = programs;
	tools.ffprobe = probe_programs;
	tools.scratch = dir;
	tools.threads = 1;

	/* Damaged in the original, copied unchanged: passed, with the note;
	 * the converted file's track hashed by the look and equal to the
	 * original's; and the same through the protocol, as a worker reports
	 * it. */
	converted_from(damaged_src, out, NULL, 0, 0);
	if (!copied_judged(&tools, checks, &plan, damaged_src, out, &e, &detail, &damaged))
		g_error("rejected: %s", detail);
	g_assert_true(e->copied);
	g_assert_cmpint(e->decode.status, ==, AXIS_PROBE_RUN_EXITED);
	g_assert_cmpint(e->rest.status, ==, AXIS_PROBE_RUN_OK);
	/* Decoded to its end, past every fault: it ends well, and says more
	 * than the full decode, which stopped at the first. */
	g_assert_cmpint(e->output_alone[0].run.status, ==, AXIS_PROBE_RUN_OK);
	g_assert_cmpuint(e->output_alone[0].run.error_bytes, >, 0);
	g_assert_cmpstr(e->output_alone[0].signature, ==, e->source_alone[0].signature);
	g_assert_cmpstr(e->output_hashes[0], ==, e->source_hashes[0]);
	/* Its packets listed in both files, alike, at the same times. */
	g_assert_true(e->output_alone[0].listed);
	g_assert_true(e->source_alone[0].listed);
	g_assert_cmpuint(e->output_alone[0].packets, >, 100);
	g_assert_cmpuint(e->output_alone[0].packets, ==, e->source_alone[0].packets);
	g_assert_cmpstr(e->output_alone[0].content, ==, e->source_alone[0].content);
	g_assert_cmpint(e->output_alone[0].time_base_den, ==, 1000);
	g_assert_true(e->times[0].compared);
	g_assert_cmpuint(e->times[0].unmatched, ==, 0);
	g_assert_cmpuint(e->times[0].largest_ns, <=, 1000000);
	g_test_message("honest copy: times %" G_GUINT64_FORMAT " ns apart at most", e->times[0].largest_ns);
	/* Decoded to its first error, it says what the full decode said. */
	g_assert_cmpint(e->output_first[0].run.status, ==, AXIS_PROBE_RUN_EXITED);
	g_assert_nonnull(e->decode_signature);
	g_assert_cmpstr(e->output_first[0].signature, ==, e->decode_signature);
	g_assert_cmpstr(damaged, ==, "Sound track 2 (E-AC-3) has the same decode errors in the original; it was copied "
		"unchanged.");
	{
		g_autoptr(AxisVerifyResult) result = g_new0(AxisVerifyResult, 1);
		g_autoptr(AxisVerifyResult) read = NULL;
		g_autofree gchar *json = NULL;
		g_autofree gchar *problem = NULL;
		g_autofree gchar *again = NULL;
		g_autofree gchar *note = NULL;
		guint k;

		result->output = g_strdup("41-1.tmp");
		result->output_size = 600;
		result->evidence = g_steal_pointer(&e);
		/* The digests a worker reads of the files, made up. */
		result->evidence->output_digest = hex_of('c');
		result->evidence->output_sample = hex_of('d');
		result->evidence->source_sample = hex_of('e');
		{
			gint src = open(damaged_src, O_RDONLY | O_CLOEXEC);
			gint o = open(out, O_RDONLY | O_CLOEXEC);

			axis_verify_measure_packets(&tools, checks, src, o, result->evidence);
			for (k = 0; k < checks->n_points; k++)
				axis_verify_measure_point(&tools, checks, k, src, o, result->evidence);
			close(src);
			close(o);
		}
		json = axis_verify_result_to_json(result);
		g_assert_nonnull(json);
		read = axis_verify_result_parse(json, strlen(json), &problem);
		if (read == NULL)
			g_error("%s: %s", json, problem);
		{
			GStatBuf src_stat;
			GStatBuf out_stat;

			g_assert_cmpint(g_stat(damaged_src, &src_stat), ==, 0);
			g_assert_cmpint(g_stat(out, &out_stat), ==, 0);
			if (!axis_verify_evidence_fits(read->evidence, checks, out_stat.st_size, src_stat.st_size, &problem))
				g_error("refused: %s", problem);
		}
		g_assert_true(axis_verify_judge_whole_copied(read->evidence, checks, &plan, &again, &note));
		g_assert_cmpstr(again, ==, detail);
		g_assert_cmpstr(note, ==, damaged);
	}

	/* A clean original whose conversion damaged the same packets: the
	 * conversion's fault. */
	converted_from(clean, out, "a:0", 40, 3);
	g_assert_false(copied_judged(&tools, checks, &plan, clean, out, &e, &detail, &damaged));
	g_assert_null(damaged);
	g_assert_nonnull(strstr(detail, "the same track of the original decodes without an error, so the fault is the "
		"conversion's"));

	/* Damaged in the original and more in the conversion. */
	converted_from(damaged_src, out, "a:0", 20, 2);
	g_assert_false(copied_judged(&tools, checks, &plan, damaged_src, out, &e, &detail, &damaged));
	g_assert_null(damaged);
	g_test_message("more damage: %s", detail);
	/* More after the original's fault: decoded to its end the track says
	 * more, and its packets are not the original's either. */
	converted_from(damaged_src, out, "a:0", 80, 2);
	g_assert_false(copied_judged(&tools, checks, &plan, damaged_src, out, &e, &detail, &damaged));
	g_assert_null(damaged);
	g_assert_nonnull(strstr(detail, "the same track of the original does not fail the same way"));
	g_assert_cmpuint(e->output_alone[0].packets, ==, e->source_alone[0].packets);
	g_assert_cmpstr(e->output_alone[0].content, !=, e->source_alone[0].content);
	g_assert_cmpstr(e->output_hashes[0], !=, e->source_hashes[0]);

	/* The picture damaged after the sound's fault: found by the decode
	 * without the copied track. */
	converted_from(damaged_src, out, "v:0", 80, 3);
	g_assert_false(copied_judged(&tools, checks, &plan, damaged_src, out, &e, &detail, &damaged));
	g_assert_null(damaged);
	g_assert_nonnull(strstr(detail, "the picture and the tracks made anew did not end cleanly either"));

	/* The review's case: the conversion puts the copied track's timestamps
	 * a second back from packet 60, after the original's fault (the muxer
	 * puts those packets on one timestamp, and the sound runs early from
	 * there); its packets are the original's.  Decoded to its end, it says
	 * so, and the original does not. */
	converted_with(damaged_src, out, "setts=ts=if(gte(N\\,60)\\,TS-1000\\,TS)");
	g_assert_false(copied_judged(&tools, checks, &plan, damaged_src, out, &e, &detail, &damaged));
	g_assert_null(damaged);
	g_assert_cmpstr(e->output_hashes[0], ==, e->source_hashes[0]);
	g_assert_cmpstr(e->output_alone[0].content, ==, e->source_alone[0].content);
	g_assert_cmpuint(e->output_alone[0].dts, >, 0);
	if (strstr(detail, "the same track of the original does not fail the same way") == NULL)
		g_error("timestamps put back: %s", detail);
	/* The same a second forward: nothing more is said, the packets are the
	 * original's, only their times are not. */
	converted_with(damaged_src, out, "setts=ts=if(gte(N\\,60)\\,TS+1000\\,TS)");
	g_assert_false(copied_judged(&tools, checks, &plan, damaged_src, out, &e, &detail, &damaged));
	g_assert_null(damaged);
	g_assert_cmpstr(e->output_alone[0].signature, ==, e->source_alone[0].signature);
	g_assert_cmpstr(e->output_hashes[0], ==, e->source_hashes[0]);
	if (strstr(detail, "its packets' times are not the original's: a timestamp or a duration, from the track's first "
	           "packet, differs by up to 1000 ms") == NULL)
		g_error("timestamps put forward: %s", detail);
	/* The copied track cut short after the original's fault: as damaged, but
	 * not all of it. */
	converted_with(damaged_src, out, "noise=drop=gte(n\\,100)");
	g_assert_false(copied_judged(&tools, checks, &plan, damaged_src, out, &e, &detail, &damaged));
	g_assert_null(damaged);
	g_assert_cmpstr(e->output_alone[0].signature, ==, e->source_alone[0].signature);
	if (strstr(detail, "it has 100 packets and the same track of the original") == NULL)
		g_error("cut short: %s", detail);

	/* An honest copy onto another container's clock: from an MP4 into a
	 * Matroska file, and from a Matroska file into an MP4. The times move
	 * by less than a millisecond, Matroska's tick: passed. */
	{
		g_autofree gchar *src_mp4 = g_build_filename(dir, "damaged.mp4", NULL);
		g_autofree gchar *out_mp4 = g_build_filename(dir, "out.mp4", NULL);
		const gchar *remux[] = {
			"ffmpeg", "-nostdin", "-v", "error", "-y", "-i", damaged_src, "-map", "0", "-c", "copy", src_mp4, NULL
		};

		g_assert_true(run(remux));
		converted_from(src_mp4, out, NULL, 0, 0);
		if (!copied_judged(&tools, checks, &plan, src_mp4, out, &e, &detail, &damaged))
			g_error("MP4 into Matroska rejected: %s", detail);
		g_assert_true(e->times[0].compared);
		g_assert_cmpint(e->source_alone[0].time_base_den, !=, 1000);
		g_assert_cmpuint(e->times[0].largest_ns, >, 0);
		g_assert_cmpuint(e->times[0].largest_ns, <=, 1000000);
		g_test_message("MP4 into Matroska: times %" G_GUINT64_FORMAT " ns apart at most", e->times[0].largest_ns);
		converted_from(damaged_src, out_mp4, NULL, 0, 0);
		if (!copied_judged(&tools, checks, &plan, damaged_src, out_mp4, &e, &detail, &damaged))
			g_error("Matroska into MP4 rejected: %s", detail);
		g_assert_true(e->times[0].compared);
		g_assert_cmpuint(e->times[0].largest_ns, <=, 1000000);
		g_test_message("Matroska into MP4: times %" G_GUINT64_FORMAT " ns apart at most", e->times[0].largest_ns);
		/* The same, a second forward from packet 60: rejected there too. */
		converted_with(src_mp4, out, "setts=ts=if(gte(N\\,60)\\,TS+1000\\,TS)");
		g_assert_false(copied_judged(&tools, checks, &plan, src_mp4, out, &e, &detail, &damaged));
		if (strstr(detail, "its packets' times are not the original's") == NULL)
			g_error("MP4 put forward: %s", detail);
		g_assert_cmpint(g_unlink(src_mp4), ==, 0);
		g_assert_cmpint(g_unlink(out_mp4), ==, 0);
	}

	g_ptr_array_unref(plan.streams);
	g_assert_cmpint(g_unlink(clean), ==, 0);
	g_assert_cmpint(g_unlink(damaged_src), ==, 0);
	g_assert_cmpint(g_unlink(out), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* What the stand-in for ffmpeg of test_measure_copied_limits() does: the
 * full decode fails on a copied track, the decode without it ends cleanly,
 * the hashes are the same in both files; a decode to the end lists two
 * packets and says one line (@whole), a decode to the first error says what
 * the full decode said (@first). */
#define STAND_IN_HASH "0,a,SHA256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
#define STAND_IN_SAID "[eac3 @ 0x1] expacc 125 is out-of-range"
#define STAND_IN_LIST "#tb 0: 1/1000\n0,          0,          0,       32,      768, 0x12345678\n" \
	"0,         32,         32,       32,      768, 0x12345679\n"
#define STAND_IN_WHOLE "printf '" STAND_IN_LIST "'; printf '%s\\n' '" STAND_IN_SAID "' >&2; exit 0"
#define STAND_IN_FIRST "printf '%s\\n' '" STAND_IN_SAID "' >&2; exit 183"

/* Check 5 and its second look measured and judged with a stand-in for
 * ffmpeg whose decode to the end does @whole and whose decode to the first
 * error does @first (shell commands), each run limited to @timeout_ms. */
static gboolean
stand_in_judged(
	const gchar         *dir,
	const gchar         *whole,
	const gchar         *first,
	guint                timeout_ms,
	AxisVerifyEvidence **evidence,
	gchar              **detail
){
	g_autofree gchar *path = g_build_filename(dir, "fake-ffmpeg", NULL);
	g_autofree gchar *script = g_strdup_printf("#!/bin/sh\ncase \"$*\" in\n"
		"*framecrc*) %s ;;\n"
		"*\"-map -0:\"*) printf '%%s\\n' '" STAND_IN_HASH "'; exit 0 ;;\n"
		"*-xerror*streamhash*) printf '%%s\\n' '" STAND_IN_SAID "' >&2; exit 183 ;;\n"
		"*streamhash*) printf '%%s\\n' '" STAND_IN_HASH "'; exit 0 ;;\n"
		"*) %s ;;\nesac\n", whole, first);
	g_autoptr(AxisVerifyPlan) checks = axis_verify_plan_new();
	AxisConvertStream streams[2];
	AxisConvertPlan plan;
	const gchar *programs[2];
	AxisVerifyTools tools;
	gboolean passed;
	gint in;

	g_assert_true(g_file_set_contents(path, script, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0700), ==, 0);
	programs[0] = path;
	programs[1] = NULL;
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = programs;
	tools.ffprobe = programs;
	tools.scratch = dir;
	checks->picture_source = 0;
	checks->picture_output = 0;
	axis_verify_plan_add_track(checks, 1, 1, FALSE);
	checks->timeout_ms = timeout_ms;
	memset(streams, 0, sizeof(streams));
	streams[0].position = 0;
	streams[0].kind = AXIS_STREAM_VIDEO;
	streams[0].action = AXIS_CONVERT_ENCODE;
	streams[0].codec = (gchar *)"h264";
	streams[1].position = 1;
	streams[1].source = 1;
	streams[1].kind = AXIS_STREAM_AUDIO;
	streams[1].action = AXIS_CONVERT_COPY;
	streams[1].codec = (gchar *)"eac3";
	memset(&plan, 0, sizeof(plan));
	plan.streams = g_ptr_array_new();
	g_ptr_array_add(plan.streams, &streams[0]);
	g_ptr_array_add(plan.streams, &streams[1]);
	in = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(in, >=, 0);
	g_clear_pointer(evidence, axis_verify_evidence_free);
	g_clear_pointer(detail, g_free);
	*evidence = axis_verify_evidence_new();
	axis_verify_measure_decode(&tools, checks, in, *evidence);
	axis_verify_measure_copied(&tools, checks, in, in, *evidence);
	if (!(*evidence)->hashed)
		axis_verify_measure_tracks(&tools, checks, in, *evidence);
	passed = axis_verify_judge_whole_copied(*evidence, checks, &plan, detail, NULL);
	close(in);
	g_ptr_array_unref(plan.streams);
	g_assert_cmpint(g_unlink(path), ==, 0);
	return passed;
}

/* Spec (conversion-execution, check 5's second look; review of
 * convert-source-already-damaged, item 4): a run of the second look stopped
 * by its time limit, or by the output cap, or whose standard error is more
 * than Axis keeps, ends in a rejection, measured for real by the runner;
 * the same runs ending well pass. */
static void
test_measure_copied_limits(void)
{
	g_autofree gchar *dir = g_dir_make_tmp("axis-verify-limits-XXXXXX", NULL);
	g_autoptr(AxisVerifyEvidence) e = NULL;
	g_autofree gchar *detail = NULL;
	g_autofree gchar *loud = NULL;
	g_autofree gchar *flood = NULL;

	g_assert_nonnull(dir);

	/* The stand-in as it should be: passed, its two packets alike. */
	if (!stand_in_judged(dir, STAND_IN_WHOLE, STAND_IN_FIRST, 30000, &e, &detail))
		g_error("rejected: %s", detail);
	g_assert_true(e->output_alone[0].listed);
	g_assert_cmpuint(e->output_alone[0].packets, ==, 2);
	g_assert_true(e->times[0].compared);
	g_assert_cmpuint(e->times[0].largest_ns, ==, 0);

	/* The decode to the end runs past its time limit: stopped there, the
	 * original not decoded, a rejection. */
	g_assert_false(stand_in_judged(dir, "while :; do :; done", STAND_IN_FIRST, 1000, &e, &detail));
	g_assert_cmpint(e->output_alone[0].run.status, ==, AXIS_PROBE_RUN_TIMEOUT);
	g_assert_false(e->output_alone[0].listed);
	g_assert_false(e->source_alone[0].measured);
	g_assert_false(e->output_first[0].measured);
	if (strstr(detail, "its decode to the end did not finish in time and was stopped, so it could not be compared") ==
	    NULL)
		g_error("timed out: %s", detail);

	/* It says more than Axis keeps of a track decoded to its end: no
	 * signature in either file, a rejection. */
	loud = g_strdup("i=0; while [ $i -lt 4000 ]; do printf '%s\\n' '" STAND_IN_SAID " and words enough to make a long "
		"line'; i=$((i+1)); done >&2; printf '" STAND_IN_LIST "'; exit 0");
	g_assert_false(stand_in_judged(dir, loud, STAND_IN_FIRST, 30000, &e, &detail));
	g_assert_cmpuint(e->output_alone[0].run.error_bytes, ==, AXIS_VERIFY_ALONE_ERROR_CAP);
	g_assert_null(e->output_alone[0].signature);
	g_assert_null(e->source_alone[0].signature);
	if (strstr(detail, "the same track of the original does not fail the same way") == NULL)
		g_error("cut: %s", detail);

	/* The decode to the first error writes more than the output cap: it is
	 * stopped, and what the full decode said is not tied to the track. */
	flood = g_strdup("i=0; while [ $i -lt 40000 ]; do printf '%s\\n' 'a line of output, written again and again'; "
		"i=$((i+1)); done; " STAND_IN_FIRST);
	g_assert_false(stand_in_judged(dir, STAND_IN_WHOLE, flood, 30000, &e, &detail));
	g_assert_cmpint(e->output_first[0].run.status, ==, AXIS_PROBE_RUN_TOO_MUCH);
	if (strstr(detail, "but the full decode did not say what one of them says decoded alone up to its first error") ==
	    NULL)
		g_error("too much: %s", detail);

	/* A list that is not one ffmpeg writes: not listed, a rejection. */
	g_assert_false(stand_in_judged(dir, "printf '#tb 0: 1/1000\\n0, 0, 0\\n'; printf '%s\\n' '" STAND_IN_SAID "' >&2; "
		"exit 0", STAND_IN_FIRST, 30000, &e, &detail));
	g_assert_false(e->output_alone[0].listed);
	if (strstr(detail, "its packets could not be listed whole in both files") == NULL)
		g_error("not a list: %s", detail);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* Spec (conversion-execution, check 5's second look): a track's packet list
 * as ffmpeg's framecrc muxer writes it is read in any pieces, its packets'
 * sizes and CRCs signed and its times compared with another list's from
 * each track's first packet, on each list's clock; a list Axis does not
 * read whole is not listed and not compared. */
static void
test_list(void)
{
	static const gchar *const mkv =
		"#software: Lavf63.1.103\n#tb 0: 1/1000\n#media_type 0: audio\n"
		"0,         -6,         -6,       34,      834, 0x6e079557, S=1, Skip Samples,       10, 0x00090001\n"
		"0,         29,         29,       34,      836, 0x1912938a\n"
		"0,         64,         64,       34,      836, 0x3281882b\n";
	/* The same track in an MP4, at 44.1 kHz, its first packet's flags
	 * another. */
	static const gchar *const mp4 =
		"#tb 0: 1/44100\n"
		"0,       -265,       -265,     1536,      834, 0x6e079557, F=0x5\n"
		"0,       1279,       1279,     1536,      836, 0x1912938a\n"
		"0,       2822,       2822,     1536,      836, 0x3281882b\n";
	/* Its third packet a second late. */
	static const gchar *const late =
		"#tb 0: 1/1000\n"
		"0,         -6,         -6,       34,      834, 0x6e079557\n"
		"0,         29,         29,       34,      836, 0x1912938a\n"
		"0,       1064,       1064,       34,      836, 0x3281882b\n";
	static const gchar *const unknown =
		"#tb 0: 1/1000\n"
		"0,         -6,         -6,       34,      834, 0x6e079557\n"
		"0, -9223372036854775808, -9223372036854775808,        0,      836, 0x1912938a\n"
		"0,         64,         64,       34,      836, 0x3281882b\n";
	static const gchar *const bad[] = {
		"0,          0,          0,       34,      834, 0x6e079557\n",	/* no clock */
		"#tb 0: 1/1000\n#tb 1: 1/1000\n0, 0, 0, 34, 834, 0x6e079557\n",	/* another stream */
		"#tb 0: 1/1000\n1, 0, 0, 34, 834, 0x6e079557\n",
		"#tb 0: 1/1000\n0, 0, 0, 34, 834, 0x6e07955\n",
		"#tb 0: 1/1000\n0, 0, 0, -34, 834, 0x6e079557\n",
		"#tb 0: 1/1000\n0, 0, 0, 34, 834, 0x6e079557",	/* unfinished */
		"#tb 0: 0/1000\n0, 0, 0, 34, 834, 0x6e079557\n",
		"#tb 0: 1/1000\n0, x, 0, 34, 834, 0x6e079557\n",
		"#tb 0: 1/1000\n",	/* no packet */
		"#tb 0: 1/1000\n0, 99999999999999999999, 0, 34, 834, 0x6e079557\n"
	};
	AxisVerifyAlone a;
	AxisVerifyAlone b;
	AxisVerifyTimes times;
	guint i;

	memset(&a, 0, sizeof(a));
	memset(&b, 0, sizeof(b));
	/* The Matroska list, fed a byte at a time; the MP4's against it. */
	{
		g_autoptr(AxisVerifyList) one = axis_verify_list_new(NULL);
		g_autoptr(AxisVerifyList) two = NULL;
		gsize k;

		for (k = 0; mkv[k] != '\0'; k++)
			axis_verify_list_feed(one, (const guint8 *)mkv + k, 1);
		g_assert_true(axis_verify_list_finish(one, &a, NULL));
		g_assert_true(a.listed);
		g_assert_cmpuint(a.packets, ==, 3);
		g_assert_cmpint(a.time_base_num, ==, 1);
		g_assert_cmpint(a.time_base_den, ==, 1000);
		g_assert_cmpuint(strlen(a.content), ==, 64);
		two = axis_verify_list_new(one);
		axis_verify_list_feed(two, (const guint8 *)mp4, strlen(mp4));
		g_assert_true(axis_verify_list_finish(two, &b, &times));
		g_assert_cmpstr(a.content, ==, b.content);
		g_assert_true(times.compared);
		g_assert_cmpuint(times.unmatched, ==, 0);
		/* The durations most: 34 ms against 1536/44100 s (34.83 ms). */
		g_assert_cmpuint(times.largest_ns, >, 820000);
		g_assert_cmpuint(times.largest_ns, <, 840000);
	}
	/* A packet a second late; one with no timestamps and no duration. */
	{
		g_autoptr(AxisVerifyList) one = axis_verify_list_new(NULL);
		g_autoptr(AxisVerifyList) two = NULL;

		axis_verify_list_feed(one, (const guint8 *)mkv, strlen(mkv));
		g_assert_true(axis_verify_list_finish(one, &a, NULL));
		two = axis_verify_list_new(one);
		axis_verify_list_feed(two, (const guint8 *)late, strlen(late));
		g_assert_true(axis_verify_list_finish(two, &b, &times));
		g_assert_cmpstr(a.content, ==, b.content);
		g_assert_cmpuint(times.largest_ns, ==, 1000000000);
		g_clear_pointer(&two, axis_verify_list_free);
		two = axis_verify_list_new(one);
		axis_verify_list_feed(two, (const guint8 *)unknown, strlen(unknown));
		g_assert_true(axis_verify_list_finish(two, &b, &times));
		g_assert_cmpuint(times.unmatched, ==, 3);
		g_assert_cmpuint(times.largest_ns, ==, 0);
	}
	/* Lists that are not whole: not listed, and nothing compared with
	 * one. */
	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autoptr(AxisVerifyList) one = axis_verify_list_new(NULL);
		g_autoptr(AxisVerifyList) two = NULL;

		axis_verify_list_feed(one, (const guint8 *)bad[i], strlen(bad[i]));
		if (axis_verify_list_finish(one, &a, NULL))
			g_error("read whole: %s", bad[i]);
		g_assert_false(a.listed);
		g_assert_null(a.content);
		two = axis_verify_list_new(one);
		axis_verify_list_feed(two, (const guint8 *)mkv, strlen(mkv));
		g_assert_true(axis_verify_list_finish(two, &b, &times));
		g_assert_false(times.compared);
	}
	axis_verify_alone_clear(&a);
	axis_verify_alone_clear(&b);
}

/* The full decode measured with a stand-in for ffmpeg that writes @text on
 * its standard error and ends well, as a DVD title's check 3 measures it
 * (@said_others) or a conversion's check 5. */
static AxisVerifyEvidence *
measured_saying(
	const gchar *dir,
	const gchar *text,
	gboolean     said_others
){
	g_autofree gchar *path = g_build_filename(dir, "fake-ffmpeg", NULL);
	g_autofree gchar *script = g_strdup_printf("#!/bin/sh\nprintf '%%s' '%s' >&2\nexit 0\n", text);
	g_autoptr(AxisVerifyPlan) plan = axis_verify_plan_new();
	AxisVerifyEvidence *e = axis_verify_evidence_new();
	const gchar *programs[2];
	AxisVerifyTools tools;
	gint in;

	g_assert_null(strchr(text, '\''));
	g_assert_true(g_file_set_contents(path, script, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0700), ==, 0);
	programs[0] = path;
	programs[1] = NULL;
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = programs;
	tools.ffprobe = programs;
	tools.scratch = dir;
	tools.said_others = said_others;
	plan->timeout_ms = 30000;
	in = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(in, >=, 0);
	axis_verify_measure_decode(&tools, plan, in, e);
	close(in);
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_cmpint(e->decode.status, ==, AXIS_PROBE_RUN_OK);
	g_assert_cmpuint(e->decode.error_bytes, ==, strlen(text));
	return e;
}

/*
 * Spec (import, dvd-disc-folders; conversion-execution): what the full
 * decode said, measured through the runner from a tool's real standard
 * error.  A DVD title's check 3 quotes what it said besides the lines about
 * a frame with the timestamp of the one before, or one step earlier
 * (counted in its sentence),
 * and all of it when the rest is blank; a conversion's check 5 quotes all
 * of it, so that its sentence is word for word what it always was.
 */
static void
test_measure_said(void)
{
	g_autofree gchar *dir = g_dir_make_tmp("axis-verify-said-XXXXXX", NULL);
	g_autofree gchar *detail = NULL;
	const gchar *mixed = EQ_HEAD "1: 63621120 >= 63621120\n" EQ_HEAD "0: 39725 >= 39725\n"
		"[ac3 @ 0x55d0c0ffee00] incomplete frame\n";
	const gchar *blank = EQ_HEAD "1: 5 >= 5\n\n";
	const gchar *only = EQ_HEAD "1: 5 >= 5\n" EQ_HEAD "1: 9 >= 9\n" EQ_HEAD "0: 7 >= 7\n" EQ_HEAD "0: 12 >= 11\n";
	AxisVerifyEvidence *e;

	g_assert_nonnull(dir);

	/* A conversion: all of it, as it was cleaned before. */
	e = measured_saying(dir, mixed, FALSE);
	g_assert_cmpuint(e->decode.equal_dts, ==, 2);
	g_assert_cmpuint(e->decode.other_bytes, ==, strlen("[ac3 @ 0x55d0c0ffee00] incomplete frame\n"));
	g_assert_true(g_str_has_prefix(e->decode.said, EQ_HEAD "1: 63621120 >= 63621120 " EQ_HEAD "0: 39725 >= 39725 "
		"[ac3 @ 0x55d0c0ffee00] incomplete frame"));
	g_assert_false(axis_verify_judge_whole(e, &detail));
	{
		g_autofree gchar *want = g_strdup_printf("A complete decode of the picture and the sound did not end cleanly: %s",
			e->decode.said);

		g_assert_cmpstr(detail, ==, want);
	}
	g_clear_pointer(&detail, g_free);
	axis_verify_evidence_free(e);

	/* A DVD title: the rest only, cleaned and trimmed. */
	e = measured_saying(dir, mixed, TRUE);
	g_assert_cmpuint(e->decode.equal_dts, ==, 2);
	g_assert_cmpstr(e->decode.said, ==, "[ac3 @ 0x55d0c0ffee00] incomplete frame");
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_assert_cmpstr(detail, ==, "A complete decode of the picture and the sound did not end cleanly: [ac3 @ "
		"0x55d0c0ffee00] incomplete frame (It also said 2 times that a decoded frame's timestamp is the same as the one "
		"before it or one step earlier, which alone is allowed up to 64 times.)");
	g_clear_pointer(&detail, g_free);
	axis_verify_evidence_free(e);

	/* The rest is a blank line: all of it is quoted, never "finished". */
	e = measured_saying(dir, blank, TRUE);
	g_assert_cmpuint(e->decode.equal_dts, ==, 1);
	g_assert_cmpuint(e->decode.other_bytes, ==, 1);
	g_assert_cmpstr(e->decode.said, ==, EQ_HEAD "1: 5 >= 5");
	g_assert_false(axis_verify_judge_decode(e, 64, &detail));
	g_assert_null(strstr(detail, "finished"));
	g_assert_nonnull(strstr(detail, "did not end cleanly: " EQ_HEAD "1: 5 >= 5 (It also said once"));
	g_clear_pointer(&detail, g_free);
	axis_verify_evidence_free(e);

	/* Nothing but such lines, one of them one step back: counted, and what
	 * it said is them. */
	e = measured_saying(dir, only, TRUE);
	g_assert_cmpuint(e->decode.equal_dts, ==, 4);
	g_assert_cmpuint(e->decode.other_bytes, ==, 0);
	g_assert_true(axis_verify_said_equal_dts(e->decode.said));
	g_assert_true(axis_verify_judge_decode(e, 64, &detail));
	g_assert_nonnull(strstr(detail, "ffmpeg said 4 times"));
	g_clear_pointer(&detail, g_free);
	axis_verify_evidence_free(e);

	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* ── Check 6's tracks ───────────────────────────────────────────── */

/* A span, its times in milliseconds. */
static void
set_span(
	AxisVerifySpan *s,
	guint           index,
	guint64         packets,
	gint            num,
	gint            den,
	gdouble         start_ms,
	gdouble         latest_ms,
	gdouble         end_ms,
	gdouble         last_ms,
	gdouble         common_ms,
	gdouble         largest_ms
){
	memset(s, 0, sizeof(*s));
	s->index = index;
	s->packets = packets;
	s->timed = packets;
	s->time_base_num = num;
	s->time_base_den = den;
	s->start_ns = (gint64)llround(start_ms * 1e6);
	s->latest_ns = (gint64)llround(latest_ms * 1e6);
	s->end_ns = (gint64)llround(end_ms * 1e6);
	s->last_ns = (gint64)llround(last_ms * 1e6);
	s->common_ns = (gint64)llround(common_ms * 1e6);
	s->largest_ns = (gint64)llround(largest_ms * 1e6);
}

/* Moves a span by @ms. */
static void
move_span(
	AxisVerifySpan *s,
	gdouble         ms
){
	gint64 by = (gint64)llround(ms * 1e6);

	s->start_ns += by;
	s->latest_ns += by;
	s->end_ns += by;
}

/* good_evidence() with the spans of plan_init()'s plan, as a Matroska
 * conversion lists them: the picture (24 frames a second), the AAC copied,
 * the subtitle copied (3 -> 2), the stereo AAC made anew (1 -> 3). */
static AxisVerifyEvidence *
spanned_evidence(void)
{
	AxisVerifyEvidence *e = good_evidence();

	e->spanned = TRUE;
	e->n_source_spans = 3;
	e->source_spans = g_new0(AxisVerifySpan, 3);
	set_span(&e->source_spans[0], 0, 96, 1, 1000, 0, 3958, 4000, 42, 42, 42);
	set_span(&e->source_spans[1], 1, 174, 1, 1000, -23, 3970, 3993, 23, 23, 23);
	set_span(&e->source_spans[2], 3, 2, 1, 1000, 500, 2000, 3000, 1000, 1000, 1000);
	e->n_output_spans = 4;
	e->output_spans = g_new0(AxisVerifySpan, 4);
	set_span(&e->output_spans[0], 0, 96, 1, 1000, 0, 3958, 4000, 42, 42, 42);
	set_span(&e->output_spans[1], 1, 174, 1, 1000, -23, 3970, 3993, 23, 23, 23);
	set_span(&e->output_spans[2], 2, 2, 1, 1000, 500, 2000, 3000, 1000, 1000, 1000);
	set_span(&e->output_spans[3], 3, 190, 1, 1000, -21, 3989, 4010, 21, 21, 21);
	return e;
}

/* Judged: whether it passed; *@detail the sentence. */
static gboolean
spans_judged(
	const AxisVerifyEvidence  *e,
	const AxisVerifyPlan      *checks,
	const Plan                *p,
	gchar                    **detail
){
	g_clear_pointer(detail, g_free);
	return axis_verify_judge_spans(e, checks, &p->plan, detail);
}

static void
assert_says(
	const gchar *detail,
	const gchar *part
){
	if (detail == NULL || strstr(detail, part) == NULL)
		g_error("expected \"%s\" in: %s", part, detail != NULL ? detail : "(nothing)");
}

/* Spec (conversion-execution, check 6's tracks; review of
 * convert-source-already-damaged, item 1; review of pull request 200, items
 * 3 and 4): every stream kept starts against the picture, and lasts by its
 * own packets, as its source does, within the clocks' ticks, a frame of the
 * original's picture where the picture is made anew and a packet of a track
 * made anew, never more than 49 ms; a track moved or cut by 100 ms is a
 * rejection whatever the clocks; a short last packet that a copy writes at
 * the frame's duration is the original's. */
static void
test_judge_spans(void)
{
	g_autoptr(AxisVerifyPlan) checks = NULL;
	g_autofree gchar *detail = NULL;
	AxisVerifyEvidence *e;
	Plan p;

	plan_init(&p);
	checks = axis_verify_plan_make(&p.plan, 4000, 2, 60000);

	/* As the original: the made-anew track 2 ms later (its priming), 15 ms
	 * longer. */
	e = spanned_evidence();
	if (!spans_judged(e, checks, &p, &detail))
		g_error("rejected: %s", detail);
	g_assert_cmpstr(detail, ==, "each stream kept (4) starts against the picture and lasts, by its own packets, as in "
		"the original: at most 2 ms and 15 ms apart");
	g_assert_true(axis_verify_evidence_fits(e, checks, 600, 1200, NULL));
	axis_verify_evidence_free(e);

	/* The copied track moved as a whole, by 100 ms either way and by 3 s:
	 * its packets' own times, from its first, are the original's. */
	e = spanned_evidence();
	move_span(&e->output_spans[1], 100);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	g_assert_cmpstr(detail, ==, "The copied sound track 2 (AAC) (output stream 1) starts 100 ms later against the "
		"picture than in the original (at +77 ms from the picture's first packet; -23 ms in the original), more than "
		"the 44 ms allowed.");
	move_span(&e->output_spans[1], -200);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "starts 100 ms earlier against the picture");
	move_span(&e->output_spans[1], 3100);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "ms later against the picture");
	/* Within a frame of the picture made anew (its first frame put on the
	 * encoder's grid, up to half a frame from where it was, and as much room
	 * again) and two ticks: as the original.  A tick more is not. */
	move_span(&e->output_spans[1], -3000 + 44);
	if (!spans_judged(e, checks, &p, &detail))
		g_error("a frame: %s", detail);
	move_span(&e->output_spans[1], -88);
	if (!spans_judged(e, checks, &p, &detail))
		g_error("a frame earlier: %s", detail);
	move_span(&e->output_spans[1], -1);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "starts 45 ms earlier against the picture than in the original (at -68 ms from the picture's "
		"first packet; -23 ms in the original), more than the 44 ms allowed.");
	axis_verify_evidence_free(e);

	/* The frame is the original's picture's: a converted picture whose
	 * packets say they last longer widens neither tolerance. */
	e = spanned_evidence();
	e->output_spans[0].common_ns = 100000000;
	e->output_spans[0].largest_ns = 100000000;
	e->output_spans[0].last_ns = 100000000;
	e->output_spans[0].end_ns += 58000000;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "The picture (output stream 0) lasts 4058 ms by its own packets, and 4000 ms in the original: "
		"58 ms longer, more than the 44 ms allowed.");
	e->output_spans[0].end_ns -= 58000000;
	move_span(&e->output_spans[1], 45);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "more than the 44 ms allowed.");
	axis_verify_evidence_free(e);
	/* An original whose picture's packets carry no duration: a frame is the
	 * mean step of its starts (3958 ms over 95 steps, 41.663 ms). */
	e = spanned_evidence();
	e->source_spans[0].common_ns = 0;
	e->source_spans[0].largest_ns = 0;
	e->source_spans[0].last_ns = 0;
	e->source_spans[0].end_ns = e->source_spans[0].latest_ns;
	e->output_spans[0].end_ns = e->output_spans[0].latest_ns;
	move_span(&e->output_spans[1], 43.663);
	if (!spans_judged(e, checks, &p, &detail))
		g_error("the mean step: %s", detail);
	move_span(&e->output_spans[1], 0.01);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "more than the 43.663 ms allowed.");
	axis_verify_evidence_free(e);

	/* The picture moved instead: every track is then early against it. */
	e = spanned_evidence();
	move_span(&e->output_spans[0], 100);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "starts 100 ms earlier against the picture");
	axis_verify_evidence_free(e);

	/* The track made anew: its priming apart is allowed (a packet), 100 ms
	 * is not, nor 100 ms less of it. */
	e = spanned_evidence();
	move_span(&e->output_spans[3], 40);
	if (!spans_judged(e, checks, &p, &detail))
		g_error("priming: %s", detail);
	move_span(&e->output_spans[3], 60);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	g_assert_cmpstr(detail, ==, "The sound track made anew from track 2 (AAC) (output stream 3) starts 102 ms later "
		"against the picture than in the original (at +79 ms from the picture's first packet; -23 ms in the "
		"original), more than the 49 ms allowed.");
	move_span(&e->output_spans[3], -100);
	e->output_spans[3].end_ns -= 100000000;
	e->output_spans[3].latest_ns -= 100000000;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	g_assert_cmpstr(detail, ==, "The sound track made anew from track 2 (AAC) (output stream 3) lasts 3931 ms by its "
		"own packets, and 4016 ms in the original: 85 ms shorter, more than the 44 ms allowed.");
	axis_verify_evidence_free(e);

	/* The copied track cut short at its end, the file's duration as it was:
	 * by its own length. */
	e = spanned_evidence();
	e->output_spans[1].end_ns -= 100000000;
	e->output_spans[1].latest_ns -= 100000000;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	g_assert_cmpstr(detail, ==, "The copied sound track 2 (AAC) (output stream 1) lasts 3916 ms by its own packets, "
		"and 4016 ms in the original: 100 ms shorter, more than the 2 ms allowed.");
	axis_verify_evidence_free(e);

	/* A short last packet in the original, written at the frame's duration
	 * by the copy: the original's.  Not when the copy's last is not the
	 * duration its packets have, nor when the original's is the longer. */
	e = spanned_evidence();
	e->source_spans[1].end_ns = 3983000000;
	e->source_spans[1].last_ns = 13000000;
	if (!spans_judged(e, checks, &p, &detail))
		g_error("short last packet: %s", detail);
	e->output_spans[1].common_ns = 22000000;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "10 ms longer, more than the 2 ms allowed");
	axis_verify_evidence_free(e);
	e = spanned_evidence();
	e->output_spans[1].end_ns = 3983000000;
	e->output_spans[1].last_ns = 13000000;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "10 ms shorter");
	axis_verify_evidence_free(e);

	/* The copied subtitle: its start, and its last packet's time. */
	e = spanned_evidence();
	move_span(&e->output_spans[2], 100);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "The copied subtitle track 4 (SUBRIP) (output stream 2) starts 100 ms later");
	move_span(&e->output_spans[2], -100);
	e->output_spans[2].latest_ns -= 100000000;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "has its last packet 1400 ms after its first, and 1500 ms in the original");
	axis_verify_evidence_free(e);

	/* The picture's own length: a frame and two ticks. */
	e = spanned_evidence();
	e->output_spans[0].end_ns += 44000000;
	if (!spans_judged(e, checks, &p, &detail))
		g_error("a frame: %s", detail);
	e->output_spans[0].end_ns += 1000000;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "The picture (output stream 0) lasts 4045 ms by its own packets");
	axis_verify_evidence_free(e);

	/* Times in one file only; no picture times; not measured. */
	e = spanned_evidence();
	set_span(&e->output_spans[1], 1, 174, 1, 1000, 0, 0, 0, 0, 0, 0);
	e->output_spans[1].timed = 0;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "has packets with a time in the original only");
	set_span(&e->source_spans[1], 1, 174, 1, 1000, 0, 0, 0, 0, 0, 0);
	e->source_spans[1].timed = 0;
	/* The track made anew from it has times, its source none. */
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "(output stream 3) has packets with a time in the converted file only");
	set_span(&e->output_spans[3], 3, 190, 1, 1000, 0, 0, 0, 0, 0, 0);
	e->output_spans[3].timed = 0;
	if (!spans_judged(e, checks, &p, &detail))
		g_error("untimed in both: %s", detail);
	e->output_spans[0].index = 9;
	g_assert_false(spans_judged(e, checks, &p, &detail));
	assert_says(detail, "The picture's packets have no times in one of the files");
	axis_verify_evidence_drop_spans(e);
	g_assert_false(spans_judged(e, checks, &p, &detail));
	g_assert_cmpstr(detail, ==, "Each track's start and length were not measured.");
	axis_verify_evidence_free(e);

	/* Figures each rounded to the nanosecond on their own, as a listing gives
	 * them: an original's one-packet stream at 3 ticks of 1/1024, lasting one,
	 * whose last packet then starts a nanosecond before its first.  Within a
	 * tick of its clock they agree; a stream the conversion does not keep is
	 * not judged at all, nor refused; the picture's figures, or a kept
	 * stream's, out of order by more fail the check (review of pull request
	 * 200, item 1). */
	e = spanned_evidence();
	e->source_spans = g_renew(AxisVerifySpan, e->source_spans, 4);
	e->n_source_spans = 4;
	memset(&e->source_spans[3], 0, sizeof(e->source_spans[3]));
	e->source_spans[3].index = 2;
	e->source_spans[3].packets = 1;
	e->source_spans[3].timed = 1;
	e->source_spans[3].time_base_num = 1;
	e->source_spans[3].time_base_den = 1024;
	e->source_spans[3].start_ns = 2929688;
	e->source_spans[3].latest_ns = 2929688;
	e->source_spans[3].end_ns = 3906250;
	e->source_spans[3].last_ns = 976563;
	e->source_spans[3].common_ns = 976563;
	e->source_spans[3].largest_ns = 976563;
	g_assert_true(axis_verify_evidence_fits(e, checks, 600, 1200, NULL));
	if (!spans_judged(e, checks, &p, &detail))
		g_error("an unmapped stream rounded: %s", detail);
	e->source_spans[3].latest_ns = 0;
	e->source_spans[3].last_ns = 5000000;
	g_assert_true(axis_verify_evidence_fits(e, checks, 600, 1200, NULL));
	if (!spans_judged(e, checks, &p, &detail))
		g_error("an unmapped stream out of order: %s", detail);
	/* The same rounding on a kept stream: its last packet a nanosecond
	 * before its first, on the picture's clock and on its own. */
	e->source_spans[1].last_ns = e->source_spans[1].end_ns - e->source_spans[1].start_ns + 1;
	e->source_spans[1].largest_ns = e->source_spans[1].last_ns;
	e->output_spans[1].last_ns = e->output_spans[1].end_ns - e->output_spans[1].start_ns + 1;
	e->output_spans[1].largest_ns = e->output_spans[1].last_ns;
	e->output_spans[1].common_ns = e->output_spans[1].last_ns;
	if (!spans_judged(e, checks, &p, &detail))
		g_error("a kept stream rounded: %s", detail);
	e->output_spans[1].latest_ns = e->output_spans[1].start_ns - 2000000;
	g_assert_true(axis_verify_evidence_fits(e, checks, 600, 1200, NULL));
	g_assert_false(spans_judged(e, checks, &p, &detail));
	g_assert_cmpstr(detail, ==, "The copied sound track 2 (AAC) (output stream 1) has packet figures in the converted "
		"file that do not agree with each other.");
	axis_verify_evidence_free(e);
	e = spanned_evidence();
	e->source_spans[0].latest_ns = e->source_spans[0].end_ns + 1000001;
	g_assert_true(axis_verify_evidence_fits(e, checks, 600, 1200, NULL));
	g_assert_false(spans_judged(e, checks, &p, &detail));
	g_assert_cmpstr(detail, ==, "The picture's packet figures in the original do not agree with each other, so its "
		"tracks cannot be measured against it.");
	e->source_spans[0].latest_ns = e->source_spans[0].end_ns + 1000000;
	if (!spans_judged(e, checks, &p, &detail))
		g_error("the picture within a tick: %s", detail);
	axis_verify_evidence_free(e);

	/* However coarse the clocks (an AVI's sound ticks every 26 ms, its
	 * picture every frame; here every 100 ms), at most 49 ms: a track 100
	 * ms off is a rejection. */
	{
		static const gint clocks[][2] = { { 1, 90000 }, { 32, 1225 }, { 1, 24 }, { 1, 10 } };
		guint c;

		for (c = 0; c < G_N_ELEMENTS(clocks); c++) {
			guint k;

			e = spanned_evidence();
			for (k = 0; k < e->n_source_spans; k++) {
				e->source_spans[k].time_base_num = clocks[c][0];
				e->source_spans[k].time_base_den = clocks[c][1];
			}
			for (k = 0; k < e->n_output_spans; k++) {
				e->output_spans[k].time_base_num = clocks[c][0];
				e->output_spans[k].time_base_den = clocks[c][1];
			}
			if (!spans_judged(e, checks, &p, &detail))
				g_error("clock %d/%d: %s", clocks[c][0], clocks[c][1], detail);
			move_span(&e->output_spans[1], 100);
			g_assert_false(spans_judged(e, checks, &p, &detail));
			move_span(&e->output_spans[1], -100);
			move_span(&e->output_spans[3], -100);
			g_assert_false(spans_judged(e, checks, &p, &detail));
			move_span(&e->output_spans[3], 100);
			e->output_spans[1].end_ns -= 100000000;
			g_assert_false(spans_judged(e, checks, &p, &detail));
			axis_verify_evidence_free(e);
		}
	}
	g_clear_pointer(&detail, g_free);
	plan_clear(&p);
}

/* Spec (conversion-execution, check 6's tracks): ffprobe's list of every
 * packet and stream is read in any pieces; a packet without a presentation
 * time counts the decoder's delay after its decoding time; a program's lines
 * and side data are passed over; anything else is not read. */
static void
test_span_list(void)
{
	/* A picture of 25 frames a second whose decoder holds one back, two of
	 * its packets with a decoding time only; 48 kHz sound; an attachment. */
	static const gchar *const list =
		"packet,0,N/A,0,1,100\n"
		"packet,1,0,0,1152,50\n"
		"packet,0,2,1,1,100\n"
		"packet,0,1,N/A,1,100,\n"
		"packet,1,1152,1152,1152,50,\n"
		"packet,0,N/A,3,1,100\n"
		"packet,2,N/A,N/A,N/A,7\n"
		"program,stream,0,video,1,1/25stream,1,audio,1/48000\n"
		"stream,0,video,1,1/25,\n"
		"stream,1,audio,1/48000\n"
		"stream,2,data,1/1000\n"
		"stream,3,attachment,1/1000\n"
		"stream,0,video,1,1/25\n";
	static const gchar *const bad[] = {
		"packet,0,0,0,1\nstream,0,video,0,1/25\n",	/* no size */
		"packet,0,x,0,1,1\nstream,0,video,0,1/25\n",
		"packet,0,0,0,-1,1\nstream,0,video,0,1/25\n",
		"packet,5,0,0,1,1\nstream,0,video,0,1/25\n",	/* a stream not described */
		"packet,0,0,0,1,1\nstream,0,video,0,1/25",	/* unfinished */
		"packet,0,0,0,1,1\nframe,0,0\nstream,0,video,0,1/25\n",
		"packet,0,0,0,1,1\nstream,0,video,0,1/25\nstream,0,video,1,1/25\n",	/* said otherwise */
		"packet,0,0,0,1,1\nstream,0,video,0,1/x\n",
		"packet,0,99999999999999999999,0,1,1\nstream,0,video,0,1/25\n",
		"packet,0,0,0,1,1\nstream,0,video,0,1/25\r\n",
		"packet,0,1152921504606846976,0,1,1\nstream,0,video,0,1/1\n"	/* past the bound, in nanoseconds */
	};
	AxisVerifyCount count;
	AxisVerifySpan *spans = NULL;
	guint n = 0;
	guint i;

	memset(&count, 0, sizeof(count));
	{
		g_autoptr(AxisVerifySpanList) spans_list = axis_verify_span_list_new();
		GString *program = g_string_new("program,");
		gsize k;

		/* A long program line first: passed over. */
		for (k = 0; k < 600; k++)
			g_string_append(program, "stream,0,video,1,1/25");
		g_string_append_c(program, '\n');
		axis_verify_span_list_feed(spans_list, (const guint8 *)program->str, program->len);
		g_string_free(program, TRUE);
		for (k = 0; list[k] != '\0'; k++)
			axis_verify_span_list_feed(spans_list, (const guint8 *)list + k, 1);
		g_assert_true(axis_verify_span_list_finish(spans_list, 0, &count, &spans, &n));
	}
	g_assert_true(count.read);
	g_assert_cmpuint(count.count, ==, 4);
	g_assert_cmpuint(count.bytes, ==, 400);
	g_assert_cmpuint(n, ==, 3);
	/* The picture: presented at 1 and 2, and (decoded at 0 and 3, a frame
	 * later) at 1 and 4: from 40 ms to 160 ms, ending at 200. */
	g_assert_cmpuint(spans[0].index, ==, 0);
	g_assert_cmpuint(spans[0].packets, ==, 4);
	g_assert_cmpuint(spans[0].timed, ==, 4);
	g_assert_cmpint(spans[0].time_base_num, ==, 1);
	g_assert_cmpint(spans[0].time_base_den, ==, 25);
	g_assert_cmpint(spans[0].start_ns, ==, 40000000);
	g_assert_cmpint(spans[0].latest_ns, ==, 160000000);
	g_assert_cmpint(spans[0].end_ns, ==, 200000000);
	g_assert_cmpint(spans[0].last_ns, ==, 40000000);
	g_assert_cmpint(spans[0].common_ns, ==, 40000000);
	g_assert_cmpint(spans[0].largest_ns, ==, 40000000);
	g_assert_cmpuint(spans[1].index, ==, 1);
	g_assert_cmpint(spans[1].start_ns, ==, 0);
	g_assert_cmpint(spans[1].latest_ns, ==, 24000000);
	g_assert_cmpint(spans[1].end_ns, ==, 48000000);
	g_assert_cmpint(spans[1].last_ns, ==, 24000000);
	/* The data stream's packet has no time. */
	g_assert_cmpuint(spans[2].index, ==, 2);
	g_assert_cmpuint(spans[2].packets, ==, 1);
	g_assert_cmpuint(spans[2].timed, ==, 0);
	g_assert_cmpint(spans[2].start_ns, ==, 0);
	g_assert_cmpint(spans[2].end_ns, ==, 0);
	g_assert_true(axis_verify_span_find(spans, n, 1) == &spans[1]);
	g_assert_null(axis_verify_span_find(spans, n, 3));
	g_free(spans);

	for (i = 0; i < G_N_ELEMENTS(bad); i++) {
		g_autoptr(AxisVerifySpanList) one = axis_verify_span_list_new();

		axis_verify_span_list_feed(one, (const guint8 *)bad[i], strlen(bad[i]));
		spans = NULL;
		if (axis_verify_span_list_finish(one, 0, &count, &spans, &n))
			g_error("read whole: %s", bad[i]);
		g_assert_false(count.read);
		g_assert_null(spans);
		g_assert_cmpuint(n, ==, 0);
	}
}

/* Spec (worker-protocol; conversion-execution, check 6's tracks): the spans
 * travel in the optional member spans, read back as written; a result
 * without it is a worker of an earlier release's, judged as before; spans
 * that do not agree with themselves or with the picture's count are
 * refused. */
static void
test_spans_protocol(void)
{
	g_autoptr(AxisVerifyPlan) checks = NULL;
	g_autoptr(AxisVerifyResult) result = g_new0(AxisVerifyResult, 1);
	g_autoptr(AxisVerifyResult) read = NULL;
	g_autofree gchar *json = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *problem = NULL;
	Plan p;
	guint i;

	plan_init(&p);
	checks = axis_verify_plan_make(&p.plan, 4000, 2, 60000);
	result->output = g_strdup("41-1.tmp");
	result->output_size = 600;
	result->evidence = spanned_evidence();
	json = axis_verify_result_to_json(result);
	g_assert_nonnull(json);
	assert_says(json, ",\"spans\":{\"source\":[[0,96,96,1,1000,0,3958000000,4000000000,42000000,42000000,42000000],"
		"[1,174,174,1,1000,-23000000,");
	read = axis_verify_result_parse(json, strlen(json), &problem);
	if (read == NULL)
		g_error("%s: %s", json, problem);
	g_assert_true(read->evidence->spanned);
	g_assert_cmpuint(read->evidence->n_output_spans, ==, 4);
	g_assert_cmpint(read->evidence->output_spans[3].start_ns, ==, -21000000);
	again = axis_verify_result_to_json(read);
	g_assert_cmpstr(again, ==, json);
	g_assert_true(axis_verify_evidence_fits(read->evidence, checks, 600, 1200, NULL));

	/* What may not be said of them. */
	{
		static const struct
		{
			const gchar *from;
			const gchar *to;
		} changes[] = {
			{ "[0,96,96,1,1000,0,", "[0,96,96,1,1000," },
			{ "[0,96,96,1,1000,0,", "[70000,96,96,1,1000,0," },
			{ "[0,96,96,1,1000,0,", "[0,96,96,1,1000,0.5," },
			{ "\"spans\":{\"source\"", "\"spans\":{\"extra\":[],\"source\"" },
			{ "\"count\":96,\"bytes\":1000", "\"count\":null,\"bytes\":null" }
		};

		for (i = 0; i < G_N_ELEMENTS(changes); i++) {
			g_autofree gchar *bad = NULL;
			const gchar *at = strstr(json, changes[i].from);
			g_autoptr(AxisVerifyResult) refused = NULL;
			g_autofree gchar *why = NULL;

			g_assert_nonnull(at);
			bad = g_strdup_printf("%.*s%s%s", (gint)(at - json), json, changes[i].to, at + strlen(changes[i].from));
			refused = axis_verify_result_parse(bad, strlen(bad), &why);
			if (refused != NULL)
				g_error("accepted: %s", bad);
			g_assert_nonnull(why);
		}
	}
	/* Read, but not what a listing gives: refused before judging.  How a
	 * stream's times lie against each other is judged with the streams the
	 * conversion keeps (test_judge_spans()), so that a stream it does not
	 * keep refuses nothing. */
	{
		static const struct
		{
			const gchar *from;
			const gchar *to;
		} implausible[] = {
			{ "[0,96,96,1,1000,0,", "[0,95,95,1,1000,0," },	/* not the picture's count */
			{ "[0,96,96,1,1000,0,", "[0,96,97,1,1000,0," },
			{ "[0,96,96,1,1000,0,", "[0,96,96,0,1000,0," },
			{ "[3,2,2,1,1000,", "[0,2,2,1,1000," }	/* stream 0 twice */
		};

		for (i = 0; i < G_N_ELEMENTS(implausible); i++) {
			g_autofree gchar *bad = NULL;
			const gchar *at = strstr(json, implausible[i].from);
			g_autoptr(AxisVerifyResult) taken = NULL;
			g_autofree gchar *why = NULL;

			g_assert_nonnull(at);
			bad = g_strdup_printf("%.*s%s%s", (gint)(at - json), json, implausible[i].to,
				at + strlen(implausible[i].from));
			taken = axis_verify_result_parse(bad, strlen(bad), &why);
			if (taken == NULL)
				g_error("%s: %s", bad, why);
			if (axis_verify_evidence_fits(taken->evidence, checks, 600, 1200, &why))
				g_error("plausible: %s", bad);
		}
	}

	/* Without them, as a worker of an earlier release reports it. */
	axis_verify_evidence_drop_spans(result->evidence);
	g_clear_pointer(&json, g_free);
	json = axis_verify_result_to_json(result);
	g_assert_null(strstr(json, "\"spans\""));
	g_clear_pointer(&read, axis_verify_result_free);
	read = axis_verify_result_parse(json, strlen(json), &problem);
	g_assert_nonnull(read);
	g_assert_false(read->evidence->spanned);
	g_assert_true(axis_verify_evidence_fits(read->evidence, checks, 600, 1200, NULL));
	plan_clear(&p);
}

/* The original (picture and sound track 1) converted the way the checks
 * below plan it: the picture made anew, sound track 1 copied as output
 * stream 1, a stereo AAC made anew from it as stream 2; @extra (nullable)
 * before the output. */
static void
converted_spans(
	const gchar        *from,
	const gchar        *to,
	const gchar *const *extra
){
	g_autoptr(GPtrArray) argv = g_ptr_array_new();
	static const gchar *const head[] = {
		"ffmpeg", "-nostdin", "-v", "error", "-y", "-i", NULL, "-map", "0:0", "-map", "0:1", "-map", "0:1", "-c:v",
		"libx264", "-preset", "ultrafast", "-crf", "30", "-pix_fmt", "yuv420p", "-c:a:0", "copy", "-c:a:1", "aac",
		"-ac:a:1", "2", "-b:a:1", "128k"
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(head); i++)
		g_ptr_array_add(argv, (gpointer)(head[i] != NULL ? head[i] : from));
	for (i = 0; extra != NULL && extra[i] != NULL; i++)
		g_ptr_array_add(argv, (gpointer)extra[i]);
	g_ptr_array_add(argv, (gpointer)to);
	g_ptr_array_add(argv, NULL);
	g_assert_true(run((const gchar *const *)argv->pdata));
}

/* Check 6's packets measured on @out against @src and its tracks judged. */
static gboolean
spans_measured(
	const AxisVerifyTools  *tools,
	const AxisVerifyPlan   *checks,
	const AxisConvertPlan  *plan,
	const gchar            *src_path,
	const gchar            *out_path,
	AxisVerifyEvidence    **evidence,
	gchar                 **detail
){
	gint src = open(src_path, O_RDONLY | O_CLOEXEC);
	gint out = open(out_path, O_RDONLY | O_CLOEXEC);
	guint64 packets = 0;
	gboolean passed;

	g_assert_cmpint(src, >=, 0);
	g_assert_cmpint(out, >=, 0);
	g_clear_pointer(evidence, axis_verify_evidence_free);
	g_clear_pointer(detail, g_free);
	*evidence = axis_verify_evidence_new();
	axis_verify_measure_packets(tools, checks, src, out, *evidence);
	close(src);
	close(out);
	g_assert_true((*evidence)->spanned);
	g_assert_true(axis_verify_judge_packets(*evidence, &packets, detail));
	g_clear_pointer(detail, g_free);
	passed = axis_verify_judge_spans(*evidence, checks, plan, detail);
	g_test_message("%s: %s", out_path, *detail);
	return passed;
}

/* Spec (conversion-execution, check 6's tracks; review of
 * convert-source-already-damaged, item 1), for real: a copied sound track
 * and one made anew, each moved as a whole by 100 ms either way or by 3 s,
 * or cut short at its end while the file lasts as long, are rejections, from
 * a clean original and from one whose copied track is damaged; the honest
 * conversion passes; and an honest copy of an original whose last sound
 * packet is short (ffmpeg's Matroska muxer keeps 13 ms of an E-AC-3 frame)
 * passes. */
static void
test_measure_spans(void)
{
	g_autofree gchar *found = g_find_program_in_path("ffmpeg");
	g_autofree gchar *found_probe = g_find_program_in_path("ffprobe");
	g_autofree gchar *dir = NULL;
	g_autofree gchar *clean = NULL;
	g_autofree gchar *damaged = NULL;
	g_autofree gchar *longer = NULL;
	g_autofree gchar *out = NULL;
	g_autofree gchar *detail = NULL;
	g_autoptr(AxisVerifyPlan) checks = NULL;
	g_autoptr(AxisVerifyEvidence) e = NULL;
	AxisConvertStream streams[3];
	AxisConvertPlan plan;
	const gchar *programs[2];
	const gchar *probe_programs[2];
	AxisVerifyTools tools;
	guint o;

	if (found == NULL || found_probe == NULL) {
		g_test_skip("ffmpeg is not installed");
		return;
	}
	dir = g_dir_make_tmp("axis-verify-spans-XXXXXX", NULL);
	clean = g_build_filename(dir, "clean.mkv", NULL);
	damaged = g_build_filename(dir, "damaged.mkv", NULL);
	longer = g_build_filename(dir, "longer.mkv", NULL);
	out = g_build_filename(dir, "out.mkv", NULL);
	{
		const gchar *argv[] = {
			"ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=160x90:rate=24:duration=4",
			"-f", "lavfi", "-i", "sine=frequency=440:duration=4", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt",
			"yuv420p", "-c:a", "eac3", "-b:a", "192k", clean, NULL
		};
		const gchar *copy[] = { "cp", clean, damaged, NULL };

		g_assert_true(run(argv));
		g_assert_true(run(copy));
		g_assert_true(axis_test_media_damage(damaged, "a:0", 40, 3, 0));
	}
	memset(streams, 0, sizeof(streams));
	streams[0].position = 0;
	streams[0].source = 0;
	streams[0].kind = AXIS_STREAM_VIDEO;
	streams[0].action = AXIS_CONVERT_ENCODE;
	streams[0].codec = (gchar *)"h264";
	streams[1].position = 1;
	streams[1].source = 1;
	streams[1].kind = AXIS_STREAM_AUDIO;
	streams[1].action = AXIS_CONVERT_COPY;
	streams[1].codec = (gchar *)"eac3";
	streams[2].position = 2;
	streams[2].source = 1;
	streams[2].kind = AXIS_STREAM_AUDIO;
	streams[2].action = AXIS_CONVERT_STEREO;
	streams[2].codec = (gchar *)"aac";
	memset(&plan, 0, sizeof(plan));
	plan.streams = g_ptr_array_new();
	for (o = 0; o < G_N_ELEMENTS(streams); o++)
		g_ptr_array_add(plan.streams, &streams[o]);
	checks = axis_verify_plan_make(&plan, 4000, 2, 120000);
	programs[0] = found;
	programs[1] = NULL;
	probe_programs[0] = found_probe;
	probe_programs[1] = NULL;
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = programs;
	tools.ffprobe = probe_programs;
	tools.scratch = dir;
	tools.threads = 1;

	for (o = 0; o < 2; o++) {
		const gchar *src = o == 0 ? clean : damaged;
		static const gchar *const copied_later[] = { "-bsf:a:0", "setts=ts=TS+0.1/TB", NULL };
		static const gchar *const copied_earlier[] = { "-bsf:a:0", "setts=ts=TS-0.1/TB", NULL };
		static const gchar *const copied_seconds[] = { "-bsf:a:0", "setts=ts=TS+3/TB", NULL };
		static const gchar *const anew_later[] = { "-filter:a:1", "asetpts=PTS+0.1/TB", NULL };
		static const gchar *const anew_earlier[] = { "-filter:a:1", "asetpts=PTS-0.1/TB", NULL };
		static const gchar *const anew_cut[] = { "-filter:a:1", "atrim=end=3.6", NULL };
		const gchar *copied_cut[] = { "-bsf:a:0", NULL, NULL };
		g_autofree gchar *drop = NULL;
		const AxisVerifySpan *x;

		g_test_message("%s original", o == 0 ? "clean" : "damaged");
		converted_spans(src, out, NULL);
		if (!spans_measured(&tools, checks, &plan, src, out, &e, &detail))
			g_error("honest conversion rejected: %s", detail);
		x = axis_verify_span_find(e->source_spans, e->n_source_spans, 1);
		g_assert_nonnull(x);
		g_assert_cmpuint(x->packets, >, 100);
		drop = g_strdup_printf("noise=drop=gte(n\\,%" G_GUINT64_FORMAT ")", x->packets - 10);
		copied_cut[1] = drop;

		converted_spans(src, out, copied_later);
		g_assert_false(spans_measured(&tools, checks, &plan, src, out, &e, &detail));
		/* (About 100 ms: where the original's sound starts depends on the
		 * ffmpeg that wrote the clip.) */
		assert_says(detail, "The copied sound track 2 (E-AC-3) (output stream 1) starts ");
		assert_says(detail, "ms later against the picture than in the original");
		converted_spans(src, out, copied_earlier);
		g_assert_false(spans_measured(&tools, checks, &plan, src, out, &e, &detail));
		assert_says(detail, "The copied sound track 2 (E-AC-3) (output stream 1) starts ");
		assert_says(detail, "ms earlier against the picture");
		converted_spans(src, out, copied_seconds);
		g_assert_false(spans_measured(&tools, checks, &plan, src, out, &e, &detail));
		assert_says(detail, "ms later against the picture");
		converted_spans(src, out, anew_later);
		g_assert_false(spans_measured(&tools, checks, &plan, src, out, &e, &detail));
		assert_says(detail, "The sound track made anew from track 2 (AAC) (output stream 2) starts");
		assert_says(detail, "later against the picture");
		converted_spans(src, out, anew_earlier);
		g_assert_false(spans_measured(&tools, checks, &plan, src, out, &e, &detail));
		assert_says(detail, "The sound track made anew from track 2 (AAC) (output stream 2) starts");
		assert_says(detail, "earlier against the picture");
		/* Cut short, the picture as long as it was: the file lasts as long. */
		converted_spans(src, out, copied_cut);
		g_assert_false(spans_measured(&tools, checks, &plan, src, out, &e, &detail));
		assert_says(detail, "The copied sound track 2 (E-AC-3) (output stream 1) lasts");
		assert_says(detail, "ms shorter");
		converted_spans(src, out, anew_cut);
		g_assert_false(spans_measured(&tools, checks, &plan, src, out, &e, &detail));
		assert_says(detail, "The sound track made anew from track 2 (AAC) (output stream 2) lasts");
		assert_says(detail, "ms shorter");
	}

	/* Twenty seconds at 44.1 kHz: the original's last E-AC-3 packet lasts
	 * 13 ms, the copy's 34 ms, the frame's: passed. */
	{
		const gchar *argv[] = {
			"ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=160x90:rate=24:duration=20",
			"-f", "lavfi", "-i", "sine=frequency=440:duration=20", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt",
			"yuv420p", "-c:a", "eac3", "-b:a", "192k", longer, NULL
		};
		const AxisVerifySpan *x;
		const AxisVerifySpan *y;

		g_assert_true(run(argv));
		converted_spans(longer, out, NULL);
		if (!spans_measured(&tools, checks, &plan, longer, out, &e, &detail))
			g_error("short last packet rejected: %s", detail);
		x = axis_verify_span_find(e->source_spans, e->n_source_spans, 1);
		y = axis_verify_span_find(e->output_spans, e->n_output_spans, 1);
		g_assert_nonnull(x);
		g_assert_nonnull(y);
		/* (An older ffmpeg writes the original's last packet with the
		 * frame's duration already: then the two are equal.) */
		g_assert_cmpint(x->last_ns, <=, y->last_ns);
		g_assert_cmpint(y->last_ns, ==, y->common_ns);
	}

	g_ptr_array_unref(plan.streams);
	g_assert_cmpint(g_unlink(clean), ==, 0);
	g_assert_cmpint(g_unlink(damaged), ==, 0);
	g_assert_cmpint(g_unlink(longer), ==, 0);
	g_assert_cmpint(g_unlink(out), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* Check 6's packets measured with a stand-in for ffprobe that runs @script
 * (a shell command), with the time limit @timeout_ms. */
static AxisVerifyEvidence *
spans_stand_in(
	const gchar *dir,
	const gchar *script,
	guint        timeout_ms
){
	g_autofree gchar *path = g_build_filename(dir, "fake-ffprobe", NULL);
	g_autofree gchar *text = g_strdup_printf("#!/bin/sh\n%s\n", script);
	g_autoptr(AxisVerifyPlan) checks = axis_verify_plan_new();
	AxisVerifyEvidence *e = axis_verify_evidence_new();
	const gchar *programs[2];
	AxisVerifyTools tools;
	gint in;

	g_assert_true(g_file_set_contents(path, text, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0700), ==, 0);
	programs[0] = path;
	programs[1] = NULL;
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = programs;
	tools.ffprobe = programs;
	tools.scratch = dir;
	checks->timeout_ms = timeout_ms;
	in = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(in, >=, 0);
	axis_verify_measure_packets(&tools, checks, in, in, e);
	close(in);
	g_assert_cmpint(g_unlink(path), ==, 0);
	return e;
}

/* Spec (conversion-execution, check 6's tracks): the listing stopped by its
 * time limit, or one that is not ffprobe's, is not read, and check 6 rejects
 * the file; the same listing ending well is read. */
static void
test_measure_spans_limits(void)
{
	g_autofree gchar *dir = g_dir_make_tmp("axis-verify-spans-limits-XXXXXX", NULL);
	g_autofree gchar *detail = NULL;
	AxisVerifyEvidence *e;
	guint64 packets = 0;

	g_assert_nonnull(dir);
	e = spans_stand_in(dir, "printf 'packet,0,0,0,1,10\\npacket,0,1,1,1,10\\nstream,0,video,0,1/24\\n'; exit 0", 30000);
	g_assert_true(e->spanned);
	g_assert_true(axis_verify_judge_packets(e, &packets, &detail));
	g_assert_cmpuint(packets, ==, 2);
	g_clear_pointer(&detail, g_free);
	axis_verify_evidence_free(e);

	/* Past its time limit: stopped, not read, a rejection. */
	e = spans_stand_in(dir, "printf 'packet,0,0,0,1,10\\n'; while :; do :; done", 1000);
	g_assert_cmpint(e->source_packets.run.status, ==, AXIS_PROBE_RUN_TIMEOUT);
	g_assert_false(e->source_packets.read);
	g_assert_false(e->spanned);
	g_assert_null(e->source_spans);
	g_assert_false(axis_verify_judge_packets(e, &packets, &detail));
	assert_says(detail, "The picture's packets cannot be counted");
	g_clear_pointer(&detail, g_free);
	axis_verify_evidence_free(e);

	/* Not ffprobe's list: not read. */
	e = spans_stand_in(dir, "printf 'packet,0,0,0,1\\nstream,0,video,0,1/24\\n'; exit 0", 30000);
	g_assert_cmpint(e->source_packets.run.status, ==, AXIS_PROBE_RUN_OK);
	g_assert_false(e->source_packets.read);
	g_assert_false(e->spanned);
	g_assert_false(axis_verify_judge_packets(e, &packets, &detail));
	assert_says(detail, "ffprobe's packet list is not one it writes");
	g_clear_pointer(&detail, g_free);
	axis_verify_evidence_free(e);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* Spec (conversion-execution, check 5's second look; review of
 * convert-source-already-damaged, item 2): a copied track whose last packet
 * is short in the original and the frame's own duration in the converted
 * file, the duration most of its packets have there, is not shown to have
 * other times; any other last duration that differs is. */
static void
test_list_last_packet(void)
{
	static const gchar *const original =
		"#tb 0: 1/1000\n"
		"0,         -6,         -6,       34,      834, 0x6e079557\n"
		"0,         29,         29,       34,      836, 0x1912938a\n"
		"0,         64,         64,       13,      836, 0x3281882b\n";
	static const gchar *const copied =
		"#tb 0: 1/1000\n"
		"0,         -6,         -6,       34,      834, 0x6e079557\n"
		"0,         29,         29,       34,      836, 0x1912938a\n"
		"0,         64,         64,       34,      836, 0x3281882b\n";
	/* Its last packet longer than the others. */
	static const gchar *const longer =
		"#tb 0: 1/1000\n"
		"0,         -6,         -6,       34,      834, 0x6e079557\n"
		"0,         29,         29,       34,      836, 0x1912938a\n"
		"0,         64,         64,       40,      836, 0x3281882b\n";
	/* A middle packet's duration changed. */
	static const gchar *const middle =
		"#tb 0: 1/1000\n"
		"0,         -6,         -6,       34,      834, 0x6e079557\n"
		"0,         29,         29,       13,      836, 0x1912938a\n"
		"0,         64,         64,       13,      836, 0x3281882b\n";
	static const struct
	{
		const gchar *converted;
		const gchar *source;
		guint64      largest_ns;
	} cases[] = {
		{ copied, original, 0 },
		{ longer, original, 27000000 },
		{ original, copied, 21000000 },	/* the converted file's the shorter */
		{ copied, middle, 21000000 }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autoptr(AxisVerifyList) converted = axis_verify_list_new(NULL);
		g_autoptr(AxisVerifyList) source = NULL;
		AxisVerifyAlone a;
		AxisVerifyAlone b;
		AxisVerifyTimes times;

		memset(&a, 0, sizeof(a));
		memset(&b, 0, sizeof(b));
		axis_verify_list_feed(converted, (const guint8 *)cases[i].converted, strlen(cases[i].converted));
		g_assert_true(axis_verify_list_finish(converted, &a, NULL));
		source = axis_verify_list_new(converted);
		axis_verify_list_feed(source, (const guint8 *)cases[i].source, strlen(cases[i].source));
		g_assert_true(axis_verify_list_finish(source, &b, &times));
		g_assert_true(times.compared);
		g_assert_cmpuint(times.unmatched, ==, 0);
		if (times.largest_ns != cases[i].largest_ns)
			g_error("case %u: %" G_GUINT64_FORMAT " ns apart", i, times.largest_ns);
		axis_verify_alone_clear(&a);
		axis_verify_alone_clear(&b);
	}
}

/* Spec (conversion-execution, check 5's second look; review of
 * convert-source-already-damaged, item 2), for real: an original of twenty
 * seconds whose copied E-AC-3 track is damaged and ends on a short packet
 * (13 ms, which the copy writes as the frame's 34 ms) passes check 5 by its
 * second look. */
static void
test_measure_copied_last_packet(void)
{
	g_autofree gchar *found = g_find_program_in_path("ffmpeg");
	g_autofree gchar *found_probe = g_find_program_in_path("ffprobe");
	g_autofree gchar *dir = NULL;
	g_autofree gchar *damaged_src = NULL;
	g_autofree gchar *out = NULL;
	g_autofree gchar *detail = NULL;
	g_autofree gchar *damaged = NULL;
	g_autoptr(AxisVerifyPlan) checks = NULL;
	g_autoptr(AxisVerifyEvidence) e = NULL;
	AxisConvertStream streams[2];
	AxisConvertPlan plan;
	const gchar *programs[2];
	const gchar *probe_programs[2];
	AxisVerifyTools tools;

	if (found == NULL || found_probe == NULL) {
		g_test_skip("ffmpeg is not installed");
		return;
	}
	dir = g_dir_make_tmp("axis-verify-XXXXXX", NULL);
	damaged_src = g_build_filename(dir, "damaged.mkv", NULL);
	out = g_build_filename(dir, "out.mkv", NULL);
	{
		const gchar *argv[] = {
			"ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=160x90:rate=24:duration=20",
			"-f", "lavfi", "-i", "sine=frequency=440:duration=20", "-c:v", "libx264", "-preset", "ultrafast", "-pix_fmt",
			"yuv420p", "-c:a", "eac3", "-b:a", "192k", damaged_src, NULL
		};

		g_assert_true(run(argv));
	}
	g_assert_true(axis_test_media_damage(damaged_src, "a:0", 40, 3, 0));
	memset(streams, 0, sizeof(streams));
	streams[0].position = 0;
	streams[0].source = 0;
	streams[0].kind = AXIS_STREAM_VIDEO;
	streams[0].action = AXIS_CONVERT_ENCODE;
	streams[0].codec = (gchar *)"h264";
	streams[1].position = 1;
	streams[1].source = 1;
	streams[1].kind = AXIS_STREAM_AUDIO;
	streams[1].action = AXIS_CONVERT_COPY;
	streams[1].codec = (gchar *)"eac3";
	memset(&plan, 0, sizeof(plan));
	plan.streams = g_ptr_array_new();
	g_ptr_array_add(plan.streams, &streams[0]);
	g_ptr_array_add(plan.streams, &streams[1]);
	checks = axis_verify_plan_make(&plan, 20000, 2, 120000);
	programs[0] = found;
	programs[1] = NULL;
	probe_programs[0] = found_probe;
	probe_programs[1] = NULL;
	memset(&tools, 0, sizeof(tools));
	tools.ffmpeg = programs;
	tools.ffprobe = probe_programs;
	tools.scratch = dir;
	tools.threads = 1;

	converted_from(damaged_src, out, NULL, 0, 0);
	if (!copied_judged(&tools, checks, &plan, damaged_src, out, &e, &detail, &damaged))
		g_error("rejected: %s", detail);
	g_assert_true(e->copied);
	g_assert_true(e->times[0].compared);
	g_assert_cmpuint(e->times[0].largest_ns, <=, 1000000);
	g_assert_cmpstr(damaged, ==, "Sound track 2 (E-AC-3) has the same decode errors in the original; it was copied "
		"unchanged.");
	g_ptr_array_unref(plan.streams);
	g_assert_cmpint(g_unlink(damaged_src), ==, 0);
	g_assert_cmpint(g_unlink(out), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	g_test_add_func("/verify/plan", test_plan);
	g_test_add_func("/verify/commands", test_commands);
	g_test_add_func("/verify/judges", test_judges);
	g_test_add_func("/verify/equal-dts", test_equal_dts);
	g_test_add_func("/verify/fits", test_fits);
	g_test_add_func("/verify/protocol", test_protocol);
	g_test_add_func("/verify/alone-said", test_alone_said);
	g_test_add_func("/verify/judge-copied", test_judge_copied);
	g_test_add_func("/verify/judge-copied-tied", test_judge_copied_tied);
	g_test_add_func("/verify/list", test_list);
	g_test_add_func("/verify/whole-digest", test_whole_digest);
	g_test_add_func("/verify/measure", test_measure);
	g_test_add_func("/verify/measure-said", test_measure_said);
	g_test_add_func("/verify/measure-copied", test_measure_copied);
	g_test_add_func("/verify/measure-copied-limits", test_measure_copied_limits);
	g_test_add_func("/verify/judge-spans", test_judge_spans);
	g_test_add_func("/verify/span-list", test_span_list);
	g_test_add_func("/verify/spans-protocol", test_spans_protocol);
	g_test_add_func("/verify/measure-spans", test_measure_spans);
	g_test_add_func("/verify/measure-spans-limits", test_measure_spans_limits);
	g_test_add_func("/verify/list-last-packet", test_list_last_packet);
	g_test_add_func("/verify/measure-copied-last-packet", test_measure_copied_last_packet);
	return g_test_run();
}
