/*
 * axis-verify-measure.c - the measurements of checks 5 to 8, the same on the
 * daemon and on a worker
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The commands are the ones the daemon's checks always ran (design.md of
 * add-conversion-execution, of fix-first-conversion and of
 * verify-on-worker), with a thread count for each input and the filters
 * when one is given.  What the tools say is kept as figures and as how each
 * run ended; nothing here decides a check (axis-verify-judge.c does, for the
 * daemon only).
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "transcode/axis-verify.h"

#include <math.h>
#include <string.h>
#include <unistd.h>

#include "library/axis-library-name.h"
#include "probe/axis-probe-model.h"

#define ERROR_CAP        AXIS_VERIFY_ERROR_CAP
#define ALONE_ERROR_CAP  AXIS_VERIFY_ALONE_ERROR_CAP
#define SIMILARITY_CAP   (1024 * 1024)
#define HASH_CAP         (1024 * 1024)
#define MEMORY_LIMIT     (G_GUINT64_CONSTANT(8) * 1024 * 1024 * 1024)
/* A track's packet list (framecrc), read as it is written and not kept:
 * the most it may write (about 60 bytes a packet, more with side data: some
 * 17 million packets, four hours of TrueHD), the most of it kept as times
 * (a few bytes a packet), and the longest line. */
#define LIST_CAP         ((gsize)MIN((guint64)G_MAXSIZE, G_GUINT64_CONSTANT(1) << 30))
#define LIST_KEEP_CAP    (64 * 1024 * 1024)
#define LIST_LINE_MAX    4096

/* ── Commands ───────────────────────────────────────────────────── */

static GPtrArray *
command(const gchar *const *prefix)
{
	GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
	guint i;

	for (i = 0; prefix != NULL && prefix[i] != NULL; i++)
		g_ptr_array_add(argv, g_strdup(prefix[i]));
	return argv;
}

static gchar **
finish_argv(GPtrArray *argv)
{
	g_ptr_array_add(argv, NULL);
	/* The array's free function is dropped with it: the strings are the
	 * vector's now. */
	g_ptr_array_set_free_func(argv, NULL);
	return (gchar **)g_ptr_array_free(argv, FALSE);
}

/* The common head of every input: its decoder's threads when given, quiet,
 * the descriptor only. */
static void
add_input(
	GPtrArray             *argv,
	const AxisVerifyTools *tools,
	const gchar           *fd,
	const gchar           *seek,
	const gchar           *length
){
	if (tools->threads > 0) {
		g_ptr_array_add(argv, g_strdup("-threads"));
		g_ptr_array_add(argv, g_strdup_printf("%u", MIN(tools->threads, (guint)AXIS_VERIFY_MAX_THREADS)));
	}
	g_ptr_array_add(argv, g_strdup("-protocol_whitelist"));
	g_ptr_array_add(argv, g_strdup("fd"));
	g_ptr_array_add(argv, g_strdup("-format_whitelist"));
	g_ptr_array_add(argv, g_strdup(axis_probe_format_whitelist()));
	if (seek != NULL) {
		g_ptr_array_add(argv, g_strdup("-ss"));
		g_ptr_array_add(argv, g_strdup(seek));
	}
	if (length != NULL) {
		g_ptr_array_add(argv, g_strdup("-t"));
		g_ptr_array_add(argv, g_strdup(length));
	}
	g_ptr_array_add(argv, g_strdup("-fd"));
	g_ptr_array_add(argv, g_strdup(fd));
	g_ptr_array_add(argv, g_strdup("-i"));
	g_ptr_array_add(argv, g_strdup("fd:"));
}

/* The filters' threads: a global option, before the inputs. */
static void
add_filter_threads(
	GPtrArray             *argv,
	const AxisVerifyTools *tools,
	const gchar           *option
){
	if (tools->threads == 0)
		return;
	g_ptr_array_add(argv, g_strdup(option));
	g_ptr_array_add(argv, g_strdup_printf("%u", MIN(tools->threads, (guint)AXIS_VERIFY_MAX_THREADS)));
}

/* Errors only.  @repeat: every line said, none folded into "Last message
 * repeated N times" (which ffmpeg writes only when another line follows, so
 * that a run of the same line at the end would go uncounted). */
static void
add_quiet(
	GPtrArray *argv,
	gboolean   repeat
){
	g_ptr_array_add(argv, g_strdup("-nostdin"));
	g_ptr_array_add(argv, g_strdup("-hide_banner"));
	g_ptr_array_add(argv, g_strdup("-v"));
	g_ptr_array_add(argv, g_strdup(repeat ? "repeat+error" : "error"));
	g_ptr_array_add(argv, g_strdup("-nostats"));
}

/*
 * An output of ffmpeg's streamhash muxer for the plan's copied tracks,
 * mapped by their index in the original (@source) or in the converted file:
 * copied, every packet (the first ones too), and the SHA-256 of each track's
 * packet payloads, in order, written to standard output as
 * "k,type,SHA256=hex".  Timestamps and the container's framing are not
 * hashed, only the payload, so the same track hashes the same in Matroska
 * and MP4.  AAC is brought to one framing first: a muxer that copies ADTS
 * AAC (from MPEG-TS) takes the ADTS headers off, and aac_adtstoasc does the
 * same here and leaves raw AAC as it is.
 */
static void
add_hash_output(
	GPtrArray            *argv,
	const AxisVerifyPlan *plan,
	gboolean              source
){
	guint k;

	for (k = 0; k < plan->n_tracks; k++) {
		g_ptr_array_add(argv, g_strdup("-map"));
		g_ptr_array_add(argv, g_strdup_printf("0:%d", source ? plan->tracks[k].source : (gint)plan->tracks[k].output));
	}
	g_ptr_array_add(argv, g_strdup("-c"));
	g_ptr_array_add(argv, g_strdup("copy"));
	g_ptr_array_add(argv, g_strdup("-copyinkf"));
	for (k = 0; k < plan->n_tracks; k++) {
		if (plan->tracks[k].aac) {
			g_ptr_array_add(argv, g_strdup_printf("-bsf:%u", k));
			g_ptr_array_add(argv, g_strdup("aac_adtstoasc"));
		}
	}
	g_ptr_array_add(argv, g_strdup("-f"));
	g_ptr_array_add(argv, g_strdup("streamhash"));
	g_ptr_array_add(argv, g_strdup("-hash"));
	g_ptr_array_add(argv, g_strdup("sha256"));
	g_ptr_array_add(argv, g_strdup("-"));
}

gchar **
axis_verify_decode_argv(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan
){
	GPtrArray *argv = command(tools->ffmpeg);

	/* Each line on its own: the judge counts the null muxer's lines about
	 * equal timestamps (axis_verify_errors_classify()). */
	add_quiet(argv, TRUE);
	g_ptr_array_add(argv, g_strdup("-xerror"));
	add_filter_threads(argv, tools, "-filter_threads");
	add_input(argv, tools, "3", NULL, NULL);
	g_ptr_array_add(argv, g_strdup("-map"));
	g_ptr_array_add(argv, g_strdup("0:v?"));
	g_ptr_array_add(argv, g_strdup("-map"));
	g_ptr_array_add(argv, g_strdup("0:a?"));
	g_ptr_array_add(argv, g_strdup("-f"));
	g_ptr_array_add(argv, g_strdup("null"));
	g_ptr_array_add(argv, g_strdup("-"));
	/* The same reading of the file hashes its copied tracks for check 7:
	 * the converted file is read once for both. */
	if (plan->n_tracks > 0)
		add_hash_output(argv, plan, FALSE);
	return finish_argv(argv);
}

gchar **
axis_verify_rest_argv(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan
){
	GPtrArray *argv = command(tools->ffmpeg);
	guint k;

	/* The full decode's command, its copied tracks left out of the decode
	 * (a negative map takes a stream out of those mapped before it) and
	 * hashed in the same reading. */
	add_quiet(argv, TRUE);
	g_ptr_array_add(argv, g_strdup("-xerror"));
	add_filter_threads(argv, tools, "-filter_threads");
	add_input(argv, tools, "3", NULL, NULL);
	g_ptr_array_add(argv, g_strdup("-map"));
	g_ptr_array_add(argv, g_strdup("0:v?"));
	g_ptr_array_add(argv, g_strdup("-map"));
	g_ptr_array_add(argv, g_strdup("0:a?"));
	for (k = 0; k < plan->n_tracks; k++) {
		g_ptr_array_add(argv, g_strdup("-map"));
		g_ptr_array_add(argv, g_strdup_printf("-0:%u", plan->tracks[k].output));
	}
	g_ptr_array_add(argv, g_strdup("-f"));
	g_ptr_array_add(argv, g_strdup("null"));
	g_ptr_array_add(argv, g_strdup("-"));
	if (plan->n_tracks > 0)
		add_hash_output(argv, plan, FALSE);
	return finish_argv(argv);
}

gchar **
axis_verify_alone_argv(
	const AxisVerifyTools *tools,
	gint                   index
){
	GPtrArray *argv = command(tools->ffmpeg);

	add_quiet(argv, TRUE);
	g_ptr_array_add(argv, g_strdup("-xerror"));
	add_filter_threads(argv, tools, "-filter_threads");
	add_input(argv, tools, "3", NULL, NULL);
	g_ptr_array_add(argv, g_strdup("-map"));
	g_ptr_array_add(argv, g_strdup_printf("0:%d", index));
	/* The full decode decodes pictures and sound only: a subtitle or data
	 * track is passed through, not decoded (the null muxer has no encoder
	 * for one). */
	g_ptr_array_add(argv, g_strdup("-c:s"));
	g_ptr_array_add(argv, g_strdup("copy"));
	g_ptr_array_add(argv, g_strdup("-c:d"));
	g_ptr_array_add(argv, g_strdup("copy"));
	g_ptr_array_add(argv, g_strdup("-f"));
	g_ptr_array_add(argv, g_strdup("null"));
	g_ptr_array_add(argv, g_strdup("-"));
	return finish_argv(argv);
}

gchar **
axis_verify_whole_argv(
	const AxisVerifyTools *tools,
	gint                   index,
	gboolean               aac
){
	GPtrArray *argv = command(tools->ffmpeg);

	/* No -xerror: the track is decoded to its end, so that every fault it
	 * has is in what it says (review of convert-source-already-damaged:
	 * with -xerror both files stopped at the original's first fault, and
	 * what came after went unseen). */
	add_quiet(argv, TRUE);
	add_filter_threads(argv, tools, "-filter_threads");
	add_input(argv, tools, "3", NULL, NULL);
	g_ptr_array_add(argv, g_strdup("-map"));
	g_ptr_array_add(argv, g_strdup_printf("0:%d", index));
	g_ptr_array_add(argv, g_strdup("-c:s"));
	g_ptr_array_add(argv, g_strdup("copy"));
	g_ptr_array_add(argv, g_strdup("-c:d"));
	g_ptr_array_add(argv, g_strdup("copy"));
	g_ptr_array_add(argv, g_strdup("-f"));
	g_ptr_array_add(argv, g_strdup("null"));
	g_ptr_array_add(argv, g_strdup("-"));
	/*
	 * The same reading lists its packets: copied, every packet (the first
	 * ones too), as a conversion copies a track, to the framecrc muxer,
	 * which writes each packet's timestamps, duration, size and CRC.  The
	 * copy is ffmpeg's own: where an original's timestamp goes back, it is
	 * put on the one before it, and an MPEG-TS's discontinuity is joined,
	 * as the conversion's copy did; a converted file's copied track cannot
	 * have such a timestamp (the decode without its copied tracks copies
	 * them with -xerror, which stops at one).  AAC is brought to one
	 * framing first, as for its hash, so that ADTS and raw AAC list the
	 * same sizes and CRCs.
	 */
	g_ptr_array_add(argv, g_strdup("-map"));
	g_ptr_array_add(argv, g_strdup_printf("0:%d", index));
	g_ptr_array_add(argv, g_strdup("-c"));
	g_ptr_array_add(argv, g_strdup("copy"));
	g_ptr_array_add(argv, g_strdup("-copyinkf"));
	if (aac) {
		g_ptr_array_add(argv, g_strdup("-bsf:0"));
		g_ptr_array_add(argv, g_strdup("aac_adtstoasc"));
	}
	g_ptr_array_add(argv, g_strdup("-f"));
	g_ptr_array_add(argv, g_strdup("framecrc"));
	g_ptr_array_add(argv, g_strdup("-"));
	return finish_argv(argv);
}

gchar **
axis_verify_packets_argv(const AxisVerifyTools *tools)
{
	GPtrArray *argv = command(tools->ffprobe);

	g_ptr_array_add(argv, g_strdup("-v"));
	g_ptr_array_add(argv, g_strdup("error"));
	g_ptr_array_add(argv, g_strdup("-hide_banner"));
	g_ptr_array_add(argv, g_strdup("-protocol_whitelist"));
	g_ptr_array_add(argv, g_strdup("fd"));
	g_ptr_array_add(argv, g_strdup("-format_whitelist"));
	g_ptr_array_add(argv, g_strdup(axis_probe_format_whitelist()));
	g_ptr_array_add(argv, g_strdup("-fd"));
	g_ptr_array_add(argv, g_strdup("3"));
	/* Every stream's packets (check 6 measures each track by its own), and
	 * every stream's kind, decoder delay and clock, printed after them. */
	g_ptr_array_add(argv, g_strdup("-show_entries"));
	g_ptr_array_add(argv, g_strdup("packet=stream_index,pts,dts,duration,size:stream=index,codec_type,has_b_frames,"
		"time_base"));
	g_ptr_array_add(argv, g_strdup("-of"));
	g_ptr_array_add(argv, g_strdup("csv"));
	g_ptr_array_add(argv, g_strdup("-i"));
	g_ptr_array_add(argv, g_strdup("fd:"));
	return finish_argv(argv);
}

gchar **
axis_verify_tracks_argv(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan
){
	GPtrArray *argv = command(tools->ffmpeg);

	add_quiet(argv, FALSE);
	add_input(argv, tools, "3", NULL, NULL);
	add_hash_output(argv, plan, TRUE);
	return finish_argv(argv);
}

gchar **
axis_verify_point_argv(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	guint                  k
){
	GPtrArray *argv;
	gchar at[G_ASCII_DTOSTR_BUF_SIZE];
	gchar span[G_ASCII_DTOSTR_BUF_SIZE];

	g_return_val_if_fail(k < plan->n_points, NULL);

	argv = command(tools->ffmpeg);
	g_ascii_formatd(at, sizeof(at), "%.3f", (gdouble)plan->points[k].start_ms / 1000.0);
	g_ascii_formatd(span, sizeof(span), "%.3f", (gdouble)plan->points[k].length_ms / 1000.0);
	add_quiet(argv, FALSE);
	add_filter_threads(argv, tools, "-filter_complex_threads");
	add_input(argv, tools, "3", at, span);
	add_input(argv, tools, "4", at, span);
	/* Frames paired by the nearest timestamp: the two containers round the
	 * same frame's time differently (measured on ffmpeg 8.1: an MKV source
	 * and its MP4 output paired by the default rule are one frame apart,
	 * SSIM 0.89 instead of 0.99). */
	g_ptr_array_add(argv, g_strdup("-lavfi"));
	g_ptr_array_add(argv, g_strdup_printf("[0:%d]format=yuv420p10le,setsar=1[a];[1:%u]format=yuv420p10le,setsar=1[b];"
		"[a][b]ssim=stats_file=-:ts_sync_mode=nearest", plan->picture_source, plan->picture_output));
	g_ptr_array_add(argv, g_strdup("-an"));
	g_ptr_array_add(argv, g_strdup("-sn"));
	g_ptr_array_add(argv, g_strdup("-dn"));
	g_ptr_array_add(argv, g_strdup("-f"));
	g_ptr_array_add(argv, g_strdup("null"));
	g_ptr_array_add(argv, g_strdup("-"));
	return finish_argv(argv);
}

/* ── Running ────────────────────────────────────────────────────── */

/* Runs @argv with @in as descriptor 3 and @second (or -1) as 4, which is
 * read only (the child may write no file); with @list, its standard output
 * is fed to it as it is read and not kept, and its standard error is kept
 * up to the alone cap. */
static void
run_tool_list(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gchar                **argv,
	gint                   in,
	gint                   second,
	guint64                output_cap,
	AxisVerifyList        *list,
	AxisProbeRunResult    *result
);

static void
run_tool(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gchar                **argv,
	gint                   in,
	gint                   second,
	guint64                output_cap,
	AxisProbeRunResult    *result
){
	run_tool_list(tools, plan, argv, in, second, output_cap, NULL, result);
}

static void
on_list_output(
	const guint8 *data,
	gsize         length,
	gpointer      user_data
){
	axis_verify_list_feed(user_data, data, length);
}

/* Runs @argv as run_tool() does, its standard output given to @func as it is
 * read and not kept, its standard error kept up to @error_cap. */
static void
run_tool_feed(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gchar                **argv,
	gint                   in,
	gint                   second,
	guint64                output_cap,
	void                 (*func)(const guint8 *data, gsize length, gpointer user_data),
	gpointer               data,
	gsize                  error_cap,
	AxisProbeRunResult    *result
);

static void
run_tool_list(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gchar                **argv,
	gint                   in,
	gint                   second,
	guint64                output_cap,
	AxisVerifyList        *list,
	AxisProbeRunResult    *result
){
	run_tool_feed(tools, plan, argv, in, second, output_cap, list != NULL ? on_list_output : NULL, list,
		list != NULL ? ALONE_ERROR_CAP : ERROR_CAP, result);
}

static void
run_tool_feed(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gchar                **argv,
	gint                   in,
	gint                   second,
	guint64                output_cap,
	void                 (*func)(const guint8 *data, gsize length, gpointer user_data),
	gpointer               data,
	gsize                  error_cap,
	AxisProbeRunResult    *result
){
	g_autoptr(GPtrArray) own = axis_sandbox_command_join(tools->ffmpeg, tools->ffprobe);
	AxisProbeRunSpec spec;

	if (in >= 0)
		(void)lseek(in, 0, SEEK_SET);
	if (second >= 0)
		(void)lseek(second, 0, SEEK_SET);
	memset(&spec, 0, sizeof(spec));
	/* A measurement: it reads its descriptors and prints; the GPU only
	 * when its arguments decode there. */
	spec.sandbox.profile = axis_sandbox_argv_uses_gpu((const gchar *const *)argv) ? AXIS_SANDBOX_CONVERT :
		AXIS_SANDBOX_PROBE;
	spec.sandbox.devices = spec.sandbox.profile == AXIS_SANDBOX_CONVERT;
	spec.sandbox.command = (const gchar *const *)own->pdata;
	spec.sandbox.write = tools->sandbox_write;
	spec.argv = (const gchar *const *)argv;
	spec.fd = in;
	spec.output_fd = second >= 0 ? second : 0;
	spec.file_size_limit = 0;
	spec.timeout_ms = plan->timeout_ms;
	spec.output_cap = (gsize)output_cap;
	spec.error_cap = error_cap;
	if (func != NULL) {
		spec.discard_output = TRUE;
		spec.output_func = func;
		spec.output_data = data;
	}
	spec.cancellable = tools->cancellable;
	spec.memory_limit = MEMORY_LIMIT;
	spec.working_directory = tools->scratch;
	spec.cpu_seconds = plan->timeout_ms / 1000 * 16 + 60;
	axis_probe_run(&spec, result);
}

/* What a run wrote on standard error, as evidence: its bytes, and the text,
 * cleaned and cut. */
static void
keep_said(
	AxisVerifyRun *run,
	const guint8  *data,
	gsize          length
){
	g_clear_pointer(&run->said, g_free);
	run->error_bytes = length;
	if (data != NULL && length > 0) {
		g_autofree gchar *raw = g_strndup((const gchar *)data, length);

		run->said = axis_library_text_clean(raw, AXIS_VERIFY_SAID_MAX_CHARS);
		if (run->said != NULL && run->said[0] == '\0')
			g_clear_pointer(&run->said, g_free);
	}
}

/* How the run ended, as evidence. */
static void
keep_run(
	const AxisProbeRunResult *result,
	AxisVerifyRun            *run
){
	axis_verify_run_clear(run);
	run->status = result->status;
	run->code = result->exit_status;
	if (result->errors != NULL)
		keep_said(run, result->errors->data, result->errors->len);
}

void
axis_verify_run_said(
	AxisVerifyRun *run,
	const guint8  *data,
	gsize          length,
	gboolean       ended,
	gboolean       said_others
){
	g_autofree gchar *others = NULL;

	g_return_if_fail(run != NULL);

	keep_said(run, data, length);
	run->equal_dts = 0;
	run->other_bytes = run->error_bytes;
	if (data == NULL || length == 0)
		return;
	/* Standard error whose end was not read may have said more: counted as
	 * cut, nothing explained. */
	axis_verify_errors_classify(data, length, ended ? ERROR_CAP : 0, &run->equal_dts, &run->other_bytes, &others);
	if (!said_others || run->said == NULL)
		return;
	g_strstrip(run->said);
	if (run->equal_dts > 0 && others != NULL) {
		g_autofree gchar *rest = axis_library_text_clean(others, AXIS_VERIFY_SAID_MAX_CHARS);

		if (rest != NULL && g_strstrip(rest)[0] != '\0') {
			g_free(run->said);
			run->said = g_steal_pointer(&rest);
		}
	}
	if (run->said[0] == '\0')
		g_clear_pointer(&run->said, g_free);
}

/* What a tool wrote on standard output, as text ("" for nothing). */
static gchar *
output_text(const GByteArray *output)
{
	if (output == NULL || output->len == 0 || output->data == NULL)
		return g_strdup("");
	return g_strndup((const gchar *)output->data, output->len);
}

/* The hashes a streamhash output wrote, by output index; %NULL unless there
 * is exactly one well-formed line for each of @n. */
static gchar **
parse_hashes(
	const GByteArray *output,
	guint             n
){
	g_autofree gchar *text = output_text(output);
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	g_auto(GStrv) hashes = g_new0(gchar *, n + 1);
	guint i;

	for (i = 0; lines[i] != NULL; i++) {
		const gchar *at;
		gchar *end = NULL;
		guint64 k;
		guint j;

		g_strstrip(lines[i]);
		if (lines[i][0] == '\0')
			continue;
		k = g_ascii_strtoull(lines[i], &end, 10);
		at = strstr(lines[i], ",SHA256=");
		if (end == lines[i] || *end != ',' || at == NULL || k >= n || hashes[k] != NULL)
			return NULL;
		at += strlen(",SHA256=");
		for (j = 0; at[j] != '\0'; j++) {
			if (!g_ascii_isxdigit(at[j]))
				return NULL;
		}
		if (j != 64)
			return NULL;
		hashes[k] = g_ascii_strdown(at, -1);
	}
	for (i = 0; i < n; i++) {
		if (hashes[i] == NULL)
			return NULL;
	}
	return g_steal_pointer(&hashes);
}

/* ── 5: the decode ──────────────────────────────────────────────── */

void
axis_verify_measure_decode(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   out_fd,
	AxisVerifyEvidence    *evidence
){
	g_auto(GStrv) argv = axis_verify_decode_argv(tools, plan);
	AxisProbeRunResult result;

	run_tool(tools, plan, argv, out_fd, -1, HASH_CAP, &result);
	keep_run(&result, &evidence->decode);
	/* Which of its lines are the null muxer's about a timestamp equal to the
	 * one before; for a DVD title's check 3, what it said besides them.  A
	 * conversion's check 5 quotes all it said, as it always did. */
	if (result.errors != NULL)
		axis_verify_run_said(&evidence->decode, result.errors->data, result.errors->len, result.errors_ended,
			tools->said_others);
	/* All of what it said, signed, for check 5's second look to tie to a
	 * copied track (what @decode keeps of it is cut). */
	g_clear_pointer(&evidence->decode_signature, g_free);
	if (result.errors != NULL)
		evidence->decode_signature = axis_verify_decode_signature(result.errors->data, result.errors->len, ERROR_CAP,
			result.errors_ended);
	g_clear_pointer(&evidence->output_hashes, g_strfreev);
	if (plan->n_tracks > 0 && result.status == AXIS_PROBE_RUN_OK && result.errors->len == 0)
		evidence->output_hashes = parse_hashes(result.output, plan->n_tracks);
	evidence->decoded = TRUE;
	axis_probe_run_result_clear(&result);
}

/* ── 5 again: the copied tracks apart ───────────────────────────── */

static gboolean
run_clean(const AxisVerifyRun *run)
{
	return run->status == AXIS_PROBE_RUN_OK && run->error_bytes == 0;
}

/* A run that ended by itself: what it said is a measurement of the file
 * (not a time limit, too much output, a crash or a cancellation). */
static gboolean
ended_by_itself(const AxisVerifyRun *run)
{
	return run->status == AXIS_PROBE_RUN_OK || run->status == AXIS_PROBE_RUN_EXITED;
}

/* Appends @line (@length bytes) to @out with its addresses and the numbers
 * of a timestamp line taken out, and its stream numbers unless
 * @keep_streams. */
static void
normalise_line(
	GString     *out,
	const gchar *line,
	gsize        length,
	gboolean     keep_streams
){
	gsize i = 0;

	if (axis_verify_dts_line(line, length)) {
		g_string_append(out, "dts");
		return;
	}
	while (i < length) {
		if (line[i] == '0' && i + 2 < length && line[i + 1] == 'x' && g_ascii_isxdigit(line[i + 2])) {
			g_string_append(out, "0x");
			for (i += 2; i < length && g_ascii_isxdigit(line[i]); i++)
				;
			continue;
		}
		if (keep_streams) {
			g_string_append_c(out, line[i]);
			i++;
			continue;
		}
		/* "#0:1" (an input or output stream), "stream 1". */
		if (line[i] == '#' && i + 1 < length && g_ascii_isdigit(line[i + 1])) {
			g_string_append_c(out, '#');
			for (i++; i < length && (g_ascii_isdigit(line[i]) || line[i] == ':'); i++)
				;
			continue;
		}
		if (i + 7 <= length && memcmp(line + i, "stream ", 7) == 0 && i + 7 < length &&
		    g_ascii_isdigit(line[i + 7])) {
			g_string_append(out, "stream ");
			for (i += 7; i < length && g_ascii_isdigit(line[i]); i++)
				;
			continue;
		}
		g_string_append_c(out, line[i]);
		i++;
	}
}

/* The SHA-256 of @data's lines normalised (normalise_line()), each with its
 * newline or, unfinished, "$"; *@dts and *@other_bytes (optional) its
 * timestamp lines counted and the bytes of the others.  %NULL when it is
 * empty, cut at @cap or not read to its end. */
static gchar *
sign_said(
	const guint8 *data,
	gsize         length,
	gsize         cap,
	gboolean      ended,
	gboolean      keep_streams,
	guint        *dts,
	guint64      *other_bytes
){
	g_autoptr(GChecksum) checksum = NULL;
	g_autoptr(GString) normal = NULL;
	gsize at = 0;

	if (dts != NULL)
		*dts = 0;
	if (other_bytes != NULL)
		*other_bytes = length;
	if (data == NULL || length == 0 || !ended || length >= cap)
		return NULL;
	if (other_bytes != NULL)
		*other_bytes = 0;
	checksum = g_checksum_new(G_CHECKSUM_SHA256);
	normal = g_string_new(NULL);
	while (at < length) {
		const guint8 *newline = memchr(data + at, '\n', length - at);
		gsize line = newline != NULL ? (gsize)(newline - (data + at)) : length - at;
		gsize taken = newline != NULL ? line + 1 : line;

		/* A last line without its newline was not finished. */
		if (newline != NULL && axis_verify_dts_line((const gchar *)data + at, line)) {
			if (dts != NULL)
				(*dts)++;
		} else if (other_bytes != NULL) {
			*other_bytes += taken;
		}
		g_string_truncate(normal, 0);
		normalise_line(normal, (const gchar *)data + at, line, keep_streams);
		g_string_append_c(normal, newline != NULL ? '\n' : '$');
		g_checksum_update(checksum, (const guchar *)normal->str, (gssize)normal->len);
		at += taken;
	}
	return g_strdup(g_checksum_get_string(checksum));
}

void
axis_verify_alone_said(
	AxisVerifyAlone *alone,
	const guint8    *data,
	gsize            length,
	gsize            cap,
	gboolean         ended
){
	g_return_if_fail(alone != NULL);

	keep_said(&alone->run, data, length);
	g_clear_pointer(&alone->signature, g_free);
	alone->signature = sign_said(data, length, cap, ended, FALSE, &alone->dts, &alone->other_bytes);
	if (alone->signature == NULL) {
		alone->dts = 0;
		alone->other_bytes = alone->run.error_bytes;
	}
}

gchar *
axis_verify_decode_signature(
	const guint8 *data,
	gsize         length,
	gsize         cap,
	gboolean      ended
){
	return sign_said(data, length, cap, ended, TRUE, NULL, NULL);
}

/* ── A track's packets, listed ──────────────────────────────────── */

/* The largest timestamp a list may name (NOPTS aside): every difference of
 * two fits in a gint64. */
#define LIST_VALUE_MAX (G_GINT64_CONSTANT(1) << 60)
/* How many different durations of a list's packets are counted. */
#define LIST_DURATIONS 16

struct _AxisVerifyList
{
	const AxisVerifyList *against;
	GString              *line;
	gboolean              bad;
	gboolean              whole;	/* finished, and whole */
	gboolean              clock;
	gint                  num;
	gint                  den;
	guint64               packets;
	gint64                ref;	/* the first packet's dts (or pts) */
	GChecksum            *content;
	/* Without @against: each packet's times, relative to @ref, encoded:
	 * a flags byte (1 dts, 2 pts), the dts's step from the last dts, the
	 * pts's from the dts (or the last dts), the duration, as zig-zag
	 * varints. */
	GByteArray           *kept;
	/* With @against: where its kept times are read, and the figures. */
	gsize                 at;
	gint64                against_last;
	gdouble               largest;
	guint64               unmatched;
	gint64                last;	/* this list's last dts, relative */
	/* Without @against: how often each of the first LIST_DURATIONS
	 * durations was seen, the last packet's, and (when finished) the one
	 * most packets but the last have, @common, if any (@has_common). */
	gint64                durations[LIST_DURATIONS];
	guint64               duration_counts[LIST_DURATIONS];
	guint                 n_durations;
	gint64                last_duration;
	gboolean              has_common;
	gint64                common;
	/* With @against: the last packet's two durations, weighed when the list
	 * ends (list_last_weighed()). */
	gboolean              pending;
	gint64                pending_mine;
	gint64                pending_theirs;
};

/* A duration of a kept list's packet, counted. */
static void
count_duration(
	gint64    *durations,
	guint64   *counts,
	guint     *n,
	guint      max,
	gint64     duration
){
	guint i;

	for (i = 0; i < *n; i++) {
		if (durations[i] == duration) {
			counts[i]++;
			return;
		}
	}
	if (*n < max) {
		durations[*n] = duration;
		counts[*n] = 1;
		(*n)++;
	}
}

/* The duration most often counted (the earliest counted of two as often),
 * not counting one packet of @minus (the last one), or FALSE when none is
 * left. */
static gboolean
common_duration(
	const gint64  *durations,
	const guint64 *counts,
	guint          n,
	gboolean       less_one,
	gint64         minus,
	gint64        *common
){
	guint64 best = 0;
	guint i;

	for (i = 0; i < n; i++) {
		guint64 c = counts[i] - (less_one && durations[i] == minus && counts[i] > 0 ? 1 : 0);

		if (c > best) {
			best = c;
			*common = durations[i];
		}
	}
	return best > 0;
}

AxisVerifyList *
axis_verify_list_new(const AxisVerifyList *against)
{
	AxisVerifyList *list = g_new0(AxisVerifyList, 1);

	list->against = against;
	list->line = g_string_new(NULL);
	list->content = g_checksum_new(G_CHECKSUM_SHA256);
	if (against == NULL)
		list->kept = g_byte_array_new();
	return list;
}

void
axis_verify_list_free(AxisVerifyList *list)
{
	if (list == NULL)
		return;
	g_string_free(list->line, TRUE);
	g_checksum_free(list->content);
	if (list->kept != NULL)
		g_byte_array_unref(list->kept);
	g_free(list);
}

static void
put_varint(
	GByteArray *into,
	guint64     value
){
	guint8 bytes[10];
	guint n = 0;

	do {
		bytes[n] = (guint8)(value & 0x7f);
		value >>= 7;
		if (value != 0)
			bytes[n] |= 0x80;
		n++;
	} while (value != 0);
	g_byte_array_append(into, bytes, n);
}

static void
put_signed(
	GByteArray *into,
	gint64      value
){
	put_varint(into, ((guint64)value << 1) ^ (guint64)(value >> 63));
}

static gboolean
get_varint(
	const GByteArray *from,
	gsize            *at,
	guint64          *value
){
	guint shift = 0;

	*value = 0;
	while (*at < from->len && shift < 64) {
		guint8 b = from->data[(*at)++];

		*value |= (guint64)(b & 0x7f) << shift;
		if ((b & 0x80) == 0)
			return TRUE;
		shift += 7;
	}
	return FALSE;
}

static gboolean
get_signed(
	const GByteArray *from,
	gsize            *at,
	gint64           *value
){
	guint64 v = 0;

	if (!get_varint(from, at, &v))
		return FALSE;
	*value = (gint64)(v >> 1) ^ -(gint64)(v & 1);
	return TRUE;
}

/* One field of a packet line: spaces, a whole number as ffmpeg writes one
 * ("-9223372036854775808" is AV_NOPTS_VALUE: *@known FALSE), spaces, and a
 * comma. */
static gboolean
take_list_number(
	const gchar **at,
	const gchar  *end,
	gboolean     *known,
	gint64       *value
){
	const gchar *p = *at;
	gboolean minus = FALSE;
	guint64 magnitude = 0;
	guint digits = 0;

	while (p < end && *p == ' ')
		p++;
	if (p < end && *p == '-') {
		minus = TRUE;
		p++;
	}
	while (p < end && g_ascii_isdigit(*p)) {
		if (++digits > 19)
			return FALSE;
		magnitude = magnitude * 10 + (guint64)(*p - '0');
		p++;
	}
	if (digits == 0 || p >= end || *p != ',')
		return FALSE;
	*at = p + 1;
	if (minus && magnitude == (G_GUINT64_CONSTANT(1) << 63)) {
		*known = FALSE;
		*value = 0;
		return TRUE;
	}
	if (magnitude > (guint64)LIST_VALUE_MAX)
		return FALSE;
	*known = TRUE;
	*value = minus ? -(gint64)magnitude : (gint64)magnitude;
	return TRUE;
}

/* How far apart @mine (in this list's clock) and @theirs (in @against's)
 * are; the largest kept. */
static void
note_difference(
	AxisVerifyList *list,
	gint64          mine,
	gint64          theirs
){
	gdouble a = (gdouble)mine * list->num / list->den;
	gdouble b = (gdouble)theirs * list->against->num / list->against->den;
	gdouble d = fabs(a - b);

	if (d > list->largest)
		list->largest = d;
}

/* Packet @list->packets of @against, read from its kept times, compared with
 * this list's (relative to its own first packet). */
static void
compare_packet(
	AxisVerifyList *list,
	gboolean        has_dts,
	gint64          dts,
	gboolean        has_pts,
	gint64          pts,
	gint64          duration
){
	const AxisVerifyList *o = list->against;
	gint64 o_dts = 0;
	gint64 o_pts = 0;
	gint64 o_duration = 0;
	gint64 step = 0;
	guint8 flags;

	if (o == NULL || !o->whole || o->kept == NULL || list->packets >= o->packets || list->at >= o->kept->len)
		return;
	flags = o->kept->data[list->at++];
	if ((flags & 1) != 0) {
		if (!get_signed(o->kept, &list->at, &step))
			return;
		list->against_last += step;
		o_dts = list->against_last;
	}
	if ((flags & 2) != 0) {
		if (!get_signed(o->kept, &list->at, &step))
			return;
		o_pts = ((flags & 1) != 0 ? o_dts : list->against_last) + step;
	}
	if (!get_signed(o->kept, &list->at, &o_duration))
		return;
	if (has_dts != ((flags & 1) != 0))
		list->unmatched++;
	else if (has_dts)
		note_difference(list, dts, o_dts);
	if (has_pts != ((flags & 2) != 0))
		list->unmatched++;
	else if (has_pts)
		note_difference(list, pts, o_pts);
	if ((duration == 0) != (o_duration == 0)) {
		list->unmatched++;
	} else if (duration != 0) {
		/* The converted file's last packet: weighed when the list ends. */
		if (list->packets + 1 == o->packets) {
			list->pending = TRUE;
			list->pending_mine = duration;
			list->pending_theirs = o_duration;
		} else {
			note_difference(list, duration, o_duration);
		}
	}
}

/*
 * The last packet's durations, weighed: their difference counts unless the
 * converted file's is the one most of its packets have and the original's is
 * shorter.  A muxer that keeps a short last packet's duration (ffmpeg's
 * Matroska muxer: 13 ms of an E-AC-3 frame of 34.83) is copied by one that
 * writes the frame's own (34 ms); the packet, its data and its time are the
 * original's.
 */
static void
list_last_weighed(AxisVerifyList *list)
{
	const AxisVerifyList *o = list->against;

	if (!list->pending)
		return;
	list->pending = FALSE;
	if (o != NULL && o->has_common && list->pending_theirs == o->common && list->packets == o->packets &&
	    (gdouble)list->pending_mine * list->num / list->den <
	    (gdouble)list->pending_theirs * o->num / o->den)
		return;
	note_difference(list, list->pending_mine, list->pending_theirs);
}

/* "0, dts, pts, duration, size, 0xCRC[, ...]" */
static gboolean
list_packet(
	AxisVerifyList *list,
	const gchar    *line,
	gsize           length
){
	const gchar *at = line + 2;
	const gchar *end = line + length;
	gboolean has_dts = FALSE;
	gboolean has_pts = FALSE;
	gboolean known = FALSE;
	gint64 dts = 0;
	gint64 pts = 0;
	gint64 duration = 0;
	gint64 size = 0;
	guint32 crc = 0;
	gchar text[32];
	guint i;

	if (length < 2 || line[0] != '0' || line[1] != ',' || !list->clock)
		return FALSE;
	if (!take_list_number(&at, end, &has_dts, &dts) || !take_list_number(&at, end, &has_pts, &pts) ||
	    !take_list_number(&at, end, &known, &duration) || !known || duration < 0 ||
	    !take_list_number(&at, end, &known, &size) || !known || size < 0 || size > G_MAXINT32)
		return FALSE;
	while (at < end && *at == ' ')
		at++;
	if (end - at < 10 || at[0] != '0' || at[1] != 'x')
		return FALSE;
	for (i = 2; i < 10; i++) {
		if (!g_ascii_isxdigit(at[i]))
			return FALSE;
		crc = (crc << 4) | (guint32)g_ascii_xdigit_value(at[i]);
	}
	/* The flags and the side data after it are not compared: a remux may
	 * change them (an MP4's discard flag, an MPEG-TS's stream id). */
	if (at + 10 != end && at[10] != ',')
		return FALSE;
	if (list->packets == 0) {
		if (!has_dts && !has_pts)
			return FALSE;
		list->ref = has_dts ? dts : pts;
	}
	dts = has_dts ? dts - list->ref : 0;
	pts = has_pts ? pts - list->ref : 0;
	g_snprintf(text, sizeof(text), "%" G_GINT64_FORMAT ",%08x\n", size, crc);
	g_checksum_update(list->content, (const guchar *)text, -1);
	if (list->kept != NULL) {
		guint8 flags = (guint8)((has_dts ? 1 : 0) | (has_pts ? 2 : 0));

		g_byte_array_append(list->kept, &flags, 1);
		if (has_dts)
			put_signed(list->kept, dts - list->last);
		if (has_pts)
			put_signed(list->kept, pts - (has_dts ? dts : list->last));
		put_signed(list->kept, duration);
		count_duration(list->durations, list->duration_counts, &list->n_durations, LIST_DURATIONS, duration);
		list->last_duration = duration;
		if (list->kept->len > LIST_KEEP_CAP) {
			g_clear_pointer(&list->kept, g_byte_array_unref);
			return FALSE;
		}
	} else {
		compare_packet(list, has_dts, dts, has_pts, pts, duration);
	}
	if (has_dts)
		list->last = dts;
	list->packets++;
	return TRUE;
}

/* "#tb 0: N/D" */
static gboolean
list_clock(
	AxisVerifyList *list,
	const gchar    *line,
	gsize           length
){
	const gchar *at = line + strlen("#tb 0: ");
	const gchar *end = line + length;
	guint64 parts[2] = { 0, 0 };
	guint k;

	if (list->clock || list->packets > 0)
		return FALSE;
	for (k = 0; k < 2; k++) {
		guint digits = 0;

		while (at < end && g_ascii_isdigit(*at)) {
			if (++digits > 10)
				return FALSE;
			parts[k] = parts[k] * 10 + (guint64)(*at - '0');
			at++;
		}
		if (digits == 0 || parts[k] == 0 || parts[k] > G_MAXINT32)
			return FALSE;
		if (k == 0) {
			if (at >= end || *at != '/')
				return FALSE;
			at++;
		}
	}
	if (at != end)
		return FALSE;
	list->clock = TRUE;
	list->num = (gint)parts[0];
	list->den = (gint)parts[1];
	return TRUE;
}

static gboolean
list_line(
	AxisVerifyList *list,
	const gchar    *line,
	gsize           length
){
	if (length >= strlen("#tb ") && memcmp(line, "#tb ", strlen("#tb ")) == 0)
		return length > strlen("#tb 0: ") && memcmp(line, "#tb 0: ", strlen("#tb 0: ")) == 0 &&
			list_clock(list, line, length);
	/* The muxer's other headers: its version, the codec, the rate. */
	if (length > 0 && line[0] == '#')
		return TRUE;
	return list_packet(list, line, length);
}

void
axis_verify_list_feed(
	AxisVerifyList *list,
	const guint8   *data,
	gsize           length
){
	gsize at = 0;

	g_return_if_fail(list != NULL);

	while (!list->bad && at < length) {
		const guint8 *newline = memchr(data + at, '\n', length - at);
		gsize piece = newline != NULL ? (gsize)(newline - (data + at)) : length - at;

		if (list->line->len + piece > LIST_LINE_MAX) {
			list->bad = TRUE;
			return;
		}
		g_string_append_len(list->line, (const gchar *)data + at, (gssize)piece);
		at += piece;
		if (newline == NULL)
			return;
		at++;
		if (memchr(list->line->str, '\0', list->line->len) != NULL ||
		    !list_line(list, list->line->str, list->line->len))
			list->bad = TRUE;
		g_string_truncate(list->line, 0);
	}
}

gboolean
axis_verify_list_finish(
	AxisVerifyList  *list,
	AxisVerifyAlone *alone,
	AxisVerifyTimes *times
){
	g_return_val_if_fail(list != NULL && alone != NULL, FALSE);

	list->whole = !list->bad && list->line->len == 0 && list->clock && list->packets > 0 &&
		(list->against != NULL || list->kept != NULL);
	if (list->whole && list->kept != NULL)
		list->has_common = common_duration(list->durations, list->duration_counts, list->n_durations, TRUE,
			list->last_duration, &list->common);
	if (list->whole)
		list_last_weighed(list);
	g_clear_pointer(&alone->content, g_free);
	alone->listed = list->whole;
	alone->packets = list->whole ? list->packets : 0;
	alone->time_base_num = list->whole ? list->num : 0;
	alone->time_base_den = list->whole ? list->den : 0;
	if (list->whole)
		alone->content = g_strdup(g_checksum_get_string(list->content));
	if (times != NULL) {
		memset(times, 0, sizeof(*times));
		if (list->whole && list->against != NULL && list->against->whole) {
			/* To the nearest nanosecond: a double's error on the times of a
			 * track hours long is far below one, and a whole second must not
			 * read as a nanosecond more. */
			gdouble ns = round(list->largest * 1e9);

			times->compared = TRUE;
			times->largest_ns = ns >= (gdouble)AXIS_VERIFY_MAX_COUNT ? (guint64)AXIS_VERIFY_MAX_COUNT : (guint64)ns;
			times->unmatched = MIN(list->unmatched, (guint64)AXIS_VERIFY_MAX_COUNT);
		}
	}
	return list->whole;
}

/* One track (@index of the file at @fd) decoded alone to its end, its
 * packets listed into @list in the same reading; with @times, the list's
 * comparison (a list made against the converted file's). */
static void
measure_whole(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   fd,
	gint                   index,
	gboolean               aac,
	AxisVerifyList        *list,
	AxisVerifyAlone       *alone,
	AxisVerifyTimes       *times
){
	g_auto(GStrv) argv = axis_verify_whole_argv(tools, index, aac);
	AxisProbeRunResult result;

	axis_verify_alone_clear(alone);
	if (times != NULL)
		memset(times, 0, sizeof(*times));
	run_tool_list(tools, plan, argv, fd, -1, LIST_CAP, list, &result);
	keep_run(&result, &alone->run);
	alone->measured = TRUE;
	if (result.errors != NULL)
		axis_verify_alone_said(alone, result.errors->data, result.errors->len, ALONE_ERROR_CAP, result.errors_ended);
	/* A list is whole only from a run that ended well: one stopped by a
	 * limit, or that failed, may have listed only part of the track. */
	if (result.status == AXIS_PROBE_RUN_OK)
		axis_verify_list_finish(list, alone, times);
	axis_probe_run_result_clear(&result);
}

/* One track of the converted file decoded alone as the full decode decodes
 * it, stopping at its first error: what it says is signed as the full
 * decode's is (axis_verify_decode_signature()). */
static void
measure_first(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   fd,
	gint                   index,
	AxisVerifyAlone       *alone
){
	g_auto(GStrv) argv = axis_verify_alone_argv(tools, index);
	AxisProbeRunResult result;

	axis_verify_alone_clear(alone);
	run_tool(tools, plan, argv, fd, -1, HASH_CAP, &result);
	keep_run(&result, &alone->run);
	alone->measured = TRUE;
	if (result.errors != NULL) {
		axis_verify_alone_said(alone, result.errors->data, result.errors->len, ERROR_CAP, result.errors_ended);
		g_clear_pointer(&alone->signature, g_free);
		alone->signature = axis_verify_decode_signature(result.errors->data, result.errors->len, ERROR_CAP,
			result.errors_ended);
	}
	axis_probe_run_result_clear(&result);
}

static gboolean
tools_cancelled(const AxisVerifyTools *tools)
{
	return tools->cancellable != NULL && g_cancellable_is_cancelled(tools->cancellable);
}

void
axis_verify_measure_copied(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   out_fd,
	gint                   src_fd,
	AxisVerifyEvidence    *evidence
){
	g_auto(GStrv) argv = NULL;
	AxisProbeRunResult result;
	gboolean any = FALSE;
	guint k;

	g_return_if_fail(tools != NULL && plan != NULL && evidence != NULL);

	axis_verify_evidence_drop_copied(evidence);
	/* Only a decode that ended by itself, not cleanly, of a plan that copies
	 * tracks, with nothing said of the picture's decoder. */
	if (!evidence->decoded || plan->n_tracks == 0 || run_clean(&evidence->decode) ||
	    !ended_by_itself(&evidence->decode) || axis_verify_said_names_picture(&evidence->decode, plan->picture_output) ||
	    tools_cancelled(tools))
		return;
	evidence->copied = TRUE;
	evidence->n_alone = plan->n_tracks;
	evidence->output_alone = g_new0(AxisVerifyAlone, plan->n_tracks);
	evidence->source_alone = g_new0(AxisVerifyAlone, plan->n_tracks);
	evidence->output_first = g_new0(AxisVerifyAlone, plan->n_tracks);
	evidence->times = g_new0(AxisVerifyTimes, plan->n_tracks);

	/* The picture and the tracks made anew, whole; the copied tracks hashed
	 * in the same reading (the full decode stopped before it hashed them). */
	argv = axis_verify_rest_argv(tools, plan);
	run_tool(tools, plan, argv, out_fd, -1, HASH_CAP, &result);
	keep_run(&result, &evidence->rest);
	if (result.status == AXIS_PROBE_RUN_OK && result.errors != NULL && result.errors->len == 0)
		evidence->output_hashes = parse_hashes(result.output, plan->n_tracks);
	axis_probe_run_result_clear(&result);
	if (!run_clean(&evidence->rest))
		return;	/* the picture's fault, or a track made anew: as before */

	/*
	 * Each copied track alone in the converted file, to its end, its packets
	 * listed; where it does not end cleanly, the same track of the original
	 * the same way, its list compared with the converted file's as it is
	 * read, and the converted file's track again as the full decode decodes
	 * it.  A run that did not end by itself ends the look (nothing it says
	 * can be compared).
	 */
	for (k = 0; k < plan->n_tracks; k++) {
		const AxisVerifyTrack *track = &plan->tracks[k];
		g_autoptr(AxisVerifyList) out_list = NULL;
		g_autoptr(AxisVerifyList) src_list = NULL;

		if (tools_cancelled(tools))
			return;
		out_list = axis_verify_list_new(NULL);
		measure_whole(tools, plan, out_fd, (gint)track->output, track->aac, out_list, &evidence->output_alone[k], NULL);
		if (!ended_by_itself(&evidence->output_alone[k].run))
			return;
		if (run_clean(&evidence->output_alone[k].run))
			continue;
		if (tools_cancelled(tools))
			return;
		src_list = axis_verify_list_new(out_list);
		measure_whole(tools, plan, src_fd, track->source, track->aac, src_list, &evidence->source_alone[k],
			&evidence->times[k]);
		any = TRUE;
		if (!ended_by_itself(&evidence->source_alone[k].run) || tools_cancelled(tools))
			return;
		measure_first(tools, plan, out_fd, (gint)track->output, &evidence->output_first[k]);
		if (!ended_by_itself(&evidence->output_first[k].run))
			return;
	}
	/* Check 7's hashes of the original, made once, here: the comparison of
	 * the data of a track that is damaged in both. */
	if (any && !evidence->hashed && !tools_cancelled(tools))
		axis_verify_measure_tracks(tools, plan, src_fd, evidence);
}

/* ── 6: the packets ─────────────────────────────────────────────── */

/* Every stream's packets listed, as text: at most 4 GiB of it, read as it is
 * written (a three-hour film with two TrueHD tracks of 1200 packets a second
 * lists about 1 GiB). */
#define SPANS_CAP       ((gsize)MIN((guint64)G_MAXSIZE, G_GUINT64_CONSTANT(4) << 30))
#define SPAN_LINE_MAX   4096
#define SPAN_DURATIONS  16
/* The longest decoder delay believed (has_b_frames): H.264 allows 16. */
#define SPAN_DELAY_MAX  64

typedef struct
{
	gboolean any;
	gint64   min;
	gint64   max;
	gint64   end;
	gint64   end_duration;
} SpanTimes;

typedef struct
{
	guint    index;
	gboolean described;
	gboolean attachment;
	gint     delay;
	gint     num;
	gint     den;
	guint64  packets;
	guint64  timed;
	guint64  bytes;
	SpanTimes pts;	/* packets with a presentation time */
	SpanTimes dts;	/* packets with a decoding time only */
	gint64   durations[SPAN_DURATIONS];
	guint64  duration_counts[SPAN_DURATIONS];
	guint    n_durations;
	gint64   largest;
} SpanStream;

struct _AxisVerifySpanList
{
	GString    *line;
	gboolean    bad;
	gboolean    skipping;	/* a line of another section, passed over */
	GArray     *streams;	/* SpanStream */
	GHashTable *positions;	/* index -> position in @streams, plus 1 */
	guint       last;	/* the last packet's stream's position, plus 1 */
};

AxisVerifySpanList *
axis_verify_span_list_new(void)
{
	AxisVerifySpanList *list = g_new0(AxisVerifySpanList, 1);

	list->line = g_string_new(NULL);
	list->streams = g_array_new(FALSE, TRUE, sizeof(SpanStream));
	list->positions = g_hash_table_new(g_direct_hash, g_direct_equal);
	return list;
}

void
axis_verify_span_list_free(AxisVerifySpanList *list)
{
	if (list == NULL)
		return;
	g_string_free(list->line, TRUE);
	g_array_unref(list->streams);
	g_hash_table_unref(list->positions);
	g_free(list);
}

/* Stream @index's figures, made when first named. */
static SpanStream *
span_stream(
	AxisVerifySpanList *list,
	guint               index
){
	guint at;

	if (list->last > 0 && g_array_index(list->streams, SpanStream, list->last - 1).index == index)
		return &g_array_index(list->streams, SpanStream, list->last - 1);
	at = GPOINTER_TO_UINT(g_hash_table_lookup(list->positions, GUINT_TO_POINTER(index + 1)));
	if (at == 0) {
		SpanStream fresh;

		/* More streams than a probe reads (attachments aside) is not a
		 * file Axis converts. */
		if (list->streams->len >= 2 * AXIS_VERIFY_MAX_TRACKS)
			return NULL;
		memset(&fresh, 0, sizeof(fresh));
		fresh.index = index;
		g_array_append_val(list->streams, fresh);
		at = list->streams->len;
		g_hash_table_insert(list->positions, GUINT_TO_POINTER(index + 1), GUINT_TO_POINTER(at));
	}
	list->last = at;
	return &g_array_index(list->streams, SpanStream, at - 1);
}

/* One CSV field: a whole number as ffprobe writes one (*@known TRUE), or
 * "N/A" (*@known FALSE), ended by a comma or the line's end (*@at past the
 * comma, or at the end). */
static gboolean
take_span_number(
	const gchar **at,
	const gchar  *end,
	gboolean     *known,
	gint64       *value
){
	const gchar *p = *at;
	gboolean minus = FALSE;
	guint64 magnitude = 0;
	guint digits = 0;

	if (end - p >= 3 && memcmp(p, "N/A", 3) == 0) {
		p += 3;
		*known = FALSE;
		*value = 0;
	} else {
		if (p < end && *p == '-') {
			minus = TRUE;
			p++;
		}
		while (p < end && g_ascii_isdigit(*p)) {
			if (++digits > 19)
				return FALSE;
			magnitude = magnitude * 10 + (guint64)(*p - '0');
			p++;
		}
		if (digits == 0 || magnitude > (guint64)LIST_VALUE_MAX)
			return FALSE;
		*known = TRUE;
		*value = minus ? -(gint64)magnitude : (gint64)magnitude;
	}
	if (p < end) {
		if (*p != ',')
			return FALSE;
		p++;
	}
	*at = p;
	return TRUE;
}

/* A packet's time (@t, its duration @duration) into @times. */
static void
span_time(
	SpanTimes *times,
	gint64     t,
	gint64     duration
){
	if (!times->any) {
		times->any = TRUE;
		times->min = t;
		times->max = t;
		times->end = t + duration;
		times->end_duration = duration;
		return;
	}
	times->min = MIN(times->min, t);
	times->max = MAX(times->max, t);
	if (t + duration > times->end) {
		times->end = t + duration;
		times->end_duration = duration;
	}
}

/* "packet,STREAM,PTS,DTS,DURATION,SIZE[,...]" */
static gboolean
span_packet(
	AxisVerifySpanList *list,
	const gchar        *line,
	gsize               length
){
	const gchar *at = line + strlen("packet,");
	const gchar *end = line + length;
	gboolean known = FALSE;
	gboolean has_pts = FALSE;
	gboolean has_dts = FALSE;
	gint64 index = 0;
	gint64 pts = 0;
	gint64 dts = 0;
	gint64 duration = 0;
	gint64 size = 0;
	SpanStream *stream;

	if (!take_span_number(&at, end, &known, &index) || !known || index < 0 || index > AXIS_VERIFY_MAX_STREAM_INDEX ||
	    !take_span_number(&at, end, &has_pts, &pts) || !take_span_number(&at, end, &has_dts, &dts) ||
	    !take_span_number(&at, end, &known, &duration) || (known && duration < 0))
		return FALSE;
	/* What follows the size, after a comma, is side data: passed over. */
	if (at >= end || !take_span_number(&at, end, &known, &size) || !known || size < 0 || size > G_MAXINT32)
		return FALSE;
	stream = span_stream(list, (guint)index);
	if (stream == NULL)
		return FALSE;
	stream->packets++;
	stream->bytes += (guint64)size;
	count_duration(stream->durations, stream->duration_counts, &stream->n_durations, SPAN_DURATIONS, duration);
	stream->largest = MAX(stream->largest, duration);
	if (has_pts)
		span_time(&stream->pts, pts, duration);
	else if (has_dts)
		span_time(&stream->dts, dts, duration);
	stream->timed += has_pts || has_dts ? 1 : 0;
	return TRUE;
}

/* "N/D", ended by a comma or the line's end. */
static gboolean
take_span_clock(
	const gchar **at,
	const gchar  *end,
	gint         *num,
	gint         *den
){
	const gchar *p = *at;
	guint64 parts[2] = { 0, 0 };
	guint k;

	for (k = 0; k < 2; k++) {
		guint digits = 0;

		while (p < end && g_ascii_isdigit(*p)) {
			if (++digits > 10)
				return FALSE;
			parts[k] = parts[k] * 10 + (guint64)(*p - '0');
			p++;
		}
		if (digits == 0 || parts[k] > G_MAXINT32)
			return FALSE;
		if (k == 0) {
			if (p >= end || *p != '/')
				return FALSE;
			p++;
		}
	}
	if (p < end) {
		if (*p != ',')
			return FALSE;
		p++;
	}
	*at = p;
	/* "0/0": no clock. */
	*num = parts[0] > 0 && parts[1] > 0 ? (gint)parts[0] : 0;
	*den = parts[0] > 0 && parts[1] > 0 ? (gint)parts[1] : 0;
	return TRUE;
}

/* "stream,INDEX,KIND[,DELAY],N/D[,...]" */
static gboolean
span_description(
	AxisVerifySpanList *list,
	const gchar        *line,
	gsize               length
){
	const gchar *at = line + strlen("stream,");
	const gchar *end = line + length;
	const gchar *kind;
	gsize kind_length;
	gboolean known = FALSE;
	gint64 index = 0;
	gint64 delay = 0;
	gint num = 0;
	gint den = 0;
	SpanStream *stream;

	if (!take_span_number(&at, end, &known, &index) || !known || index < 0 || index > AXIS_VERIFY_MAX_STREAM_INDEX)
		return FALSE;
	kind = at;
	while (at < end && (g_ascii_isalpha(*at) || *at == '_'))
		at++;
	kind_length = (gsize)(at - kind);
	if (kind_length == 0 || at >= end || *at != ',')
		return FALSE;
	at++;
	if (kind_length == strlen("video") && memcmp(kind, "video", kind_length) == 0) {
		if (!take_span_number(&at, end, &known, &delay) || (known && (delay < 0 || delay > SPAN_DELAY_MAX)))
			return FALSE;
	}
	if (!take_span_clock(&at, end, &num, &den))
		return FALSE;
	stream = span_stream(list, (guint)index);
	if (stream == NULL)
		return FALSE;
	/* Listed twice (a program's streams, where they are written as lines of
	 * their own): the same each time. */
	if (stream->described)
		return stream->delay == (gint)delay && stream->num == num && stream->den == den;
	stream->described = TRUE;
	stream->attachment = kind_length == strlen("attachment") && memcmp(kind, "attachment", kind_length) == 0;
	stream->delay = (gint)delay;
	stream->num = num;
	stream->den = den;
	return TRUE;
}

static gboolean
span_line(
	AxisVerifySpanList *list,
	const gchar        *line,
	gsize               length
){
	if (length >= strlen("packet,") && memcmp(line, "packet,", strlen("packet,")) == 0)
		return span_packet(list, line, length);
	if (length >= strlen("stream,") && memcmp(line, "stream,", strlen("stream,")) == 0)
		return span_description(list, line, length);
	/* A program's lines (its streams joined to it), and nothing else. */
	return length >= strlen("program,") && memcmp(line, "program,", strlen("program,")) == 0;
}

/* Whether the line begun in @line is one of a section passed over. */
static gboolean
span_line_passed_over(const GString *line)
{
	return line->len >= strlen("program,") && memcmp(line->str, "program,", strlen("program,")) == 0;
}

void
axis_verify_span_list_feed(
	AxisVerifySpanList *list,
	const guint8       *data,
	gsize               length
){
	gsize at = 0;

	g_return_if_fail(list != NULL);

	while (!list->bad && at < length) {
		const guint8 *newline = memchr(data + at, '\n', length - at);
		gsize piece = newline != NULL ? (gsize)(newline - (data + at)) : length - at;

		if (!list->skipping) {
			if (list->line->len + piece > SPAN_LINE_MAX) {
				/* A program's line names every stream: passed over, however
				 * long; any other this long is not ffprobe's. */
				g_string_append_len(list->line, (const gchar *)data + at,
					(gssize)MIN(piece, (gsize)strlen("program,")));
				if (!span_line_passed_over(list->line)) {
					list->bad = TRUE;
					return;
				}
				list->skipping = TRUE;
				g_string_truncate(list->line, 0);
			} else {
				g_string_append_len(list->line, (const gchar *)data + at, (gssize)piece);
			}
		}
		at += piece;
		if (newline == NULL)
			return;
		at++;
		if (list->skipping) {
			list->skipping = FALSE;
		} else {
			/* A carriage return before the newline is not ffprobe's. */
			if (memchr(list->line->str, '\0', list->line->len) != NULL ||
			    !span_line(list, list->line->str, list->line->len))
				list->bad = TRUE;
		}
		g_string_truncate(list->line, 0);
	}
}

/* @value ticks of @num/@den, in nanoseconds, into *@ns: FALSE beyond
 * AXIS_VERIFY_MAX_COUNT.  To the nearest nanosecond: a double's error on the
 * times of a file hours long is far below one. */
static gboolean
span_ns(
	gint64  value,
	gint    num,
	gint    den,
	gint64 *ns
){
	gdouble v = round((gdouble)value * (gdouble)num * 1e9 / (gdouble)den);

	if (!(fabs(v) <= (gdouble)AXIS_VERIFY_MAX_COUNT))
		return FALSE;
	*ns = (gint64)v;
	return TRUE;
}

/* One stream's figures into @span: FALSE when a time is beyond the bound. */
static gboolean
span_made(
	const SpanStream *stream,
	AxisVerifySpan   *span
){
	gint64 common = 0;
	gint64 offset = 0;
	gint64 start = 0;
	gint64 latest = 0;
	gint64 end = 0;
	gint64 last = 0;
	gboolean any = FALSE;
	guint k;

	memset(span, 0, sizeof(*span));
	span->index = stream->index;
	span->packets = stream->packets;
	span->time_base_num = stream->num;
	span->time_base_den = stream->den;
	/* No clock, or no time: nothing timed. */
	if (stream->den <= 0 || stream->num <= 0 || (!stream->pts.any && !stream->dts.any))
		return TRUE;
	(void)common_duration(stream->durations, stream->duration_counts, stream->n_durations, FALSE, 0, &common);
	/* A packet with no presentation time (an AVI's picture, an MPEG program
	 * stream's frames between the ones that carry one) is shown the decoder's
	 * delay after it is decoded: as many frames as it holds back. */
	offset = (gint64)stream->delay * common;
	for (k = 0; k < 2; k++) {
		const SpanTimes *t = k == 0 ? &stream->pts : &stream->dts;
		gint64 shift = k == 0 ? 0 : offset;

		if (!t->any)
			continue;
		if (!any || t->min + shift < start)
			start = t->min + shift;
		if (!any || t->max + shift > latest)
			latest = t->max + shift;
		if (!any || t->end + shift > end) {
			end = t->end + shift;
			last = t->end_duration;
		}
		any = TRUE;
	}
	span->timed = stream->timed;
	return span_ns(start, stream->num, stream->den, &span->start_ns) &&
		span_ns(latest, stream->num, stream->den, &span->latest_ns) &&
		span_ns(end, stream->num, stream->den, &span->end_ns) &&
		span_ns(last, stream->num, stream->den, &span->last_ns) &&
		span_ns(common, stream->num, stream->den, &span->common_ns) &&
		span_ns(stream->largest, stream->num, stream->den, &span->largest_ns);
}

gboolean
axis_verify_span_list_finish(
	AxisVerifySpanList  *list,
	gint                 picture,
	AxisVerifyCount     *count,
	AxisVerifySpan     **spans,
	guint               *n_spans
){
	g_autofree AxisVerifySpan *made = NULL;
	guint n = 0;
	guint i;

	g_return_val_if_fail(list != NULL && count != NULL && spans != NULL && n_spans != NULL, FALSE);

	*spans = NULL;
	*n_spans = 0;
	count->read = FALSE;
	count->count = 0;
	count->bytes = 0;
	if (list->bad || list->skipping || list->line->len != 0)
		return FALSE;
	made = g_new0(AxisVerifySpan, MAX(list->streams->len, 1));
	for (i = 0; i < list->streams->len; i++) {
		const SpanStream *stream = &g_array_index(list->streams, SpanStream, i);

		/* A packet of a stream the list does not describe is not ffprobe's. */
		if (!stream->described)
			return FALSE;
		if (stream->attachment && stream->packets == 0)
			continue;
		if (n >= AXIS_VERIFY_MAX_TRACKS || !span_made(stream, &made[n]))
			return FALSE;
		if (picture >= 0 && stream->index == (guint)picture) {
			count->count = stream->packets;
			count->bytes = stream->bytes;
		}
		n++;
	}
	count->read = TRUE;
	*n_spans = n;
	*spans = n > 0 ? g_steal_pointer(&made) : NULL;
	return TRUE;
}

static void
on_span_output(
	const guint8 *data,
	gsize         length,
	gpointer      user_data
){
	axis_verify_span_list_feed(user_data, data, length);
}

/* The packets of every stream of the file at @fd listed, @index's counted. */
static void
span_packets(
	const AxisVerifyTools  *tools,
	const AxisVerifyPlan   *plan,
	gint                    fd,
	gint                    index,
	AxisVerifyCount        *count,
	AxisVerifySpan        **spans,
	guint                  *n_spans
){
	g_auto(GStrv) argv = axis_verify_packets_argv(tools);
	g_autoptr(AxisVerifySpanList) list = axis_verify_span_list_new();
	AxisProbeRunResult result;

	run_tool_feed(tools, plan, argv, fd, -1, SPANS_CAP, on_span_output, list, ERROR_CAP, &result);
	keep_run(&result, &count->run);
	count->read = FALSE;
	count->count = 0;
	count->bytes = 0;
	*spans = NULL;
	*n_spans = 0;
	if (result.status == AXIS_PROBE_RUN_OK)
		(void)axis_verify_span_list_finish(list, index, count, spans, n_spans);
	axis_probe_run_result_clear(&result);
}

void
axis_verify_measure_packets(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   src_fd,
	gint                   out_fd,
	AxisVerifyEvidence    *evidence
){
	axis_verify_evidence_drop_spans(evidence);
	span_packets(tools, plan, src_fd, plan->picture_source, &evidence->source_packets, &evidence->source_spans,
		&evidence->n_source_spans);
	span_packets(tools, plan, out_fd, (gint)plan->picture_output, &evidence->output_packets, &evidence->output_spans,
		&evidence->n_output_spans);
	evidence->counted = TRUE;
	evidence->spanned = evidence->source_packets.read && evidence->output_packets.read;
	if (!evidence->spanned)
		axis_verify_evidence_drop_spans(evidence);
}

/* ── 7: the original's tracks ───────────────────────────────────── */

void
axis_verify_measure_tracks(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   src_fd,
	AxisVerifyEvidence    *evidence
){
	g_auto(GStrv) argv = NULL;
	AxisProbeRunResult result;

	g_clear_pointer(&evidence->source_hashes, g_strfreev);
	axis_verify_run_clear(&evidence->tracks);
	evidence->hashed = TRUE;
	if (plan->n_tracks == 0)
		return;	/* nothing copied: a run that ended well, with nothing said */
	argv = axis_verify_tracks_argv(tools, plan);
	run_tool(tools, plan, argv, src_fd, -1, HASH_CAP, &result);
	keep_run(&result, &evidence->tracks);
	if (result.status == AXIS_PROBE_RUN_OK && result.errors->len == 0)
		evidence->source_hashes = parse_hashes(result.output, plan->n_tracks);
	axis_probe_run_result_clear(&result);
}

/* ── 8: the pictures ────────────────────────────────────────────── */

/* The lowest of Y, U and V of SSIM's per-frame lines; frames counted.  The
 * first and the last frame of a window are not counted when there are more
 * than four: where the two files' timestamps are rounded differently (a
 * Matroska source's milliseconds, an MP4's exact frame times), the cut at
 * the window's edges can keep a frame in one and not the other, and that
 * one pair is two different frames. */
static gboolean
lowest_similarity(
	const gchar *text,
	gdouble     *lowest,
	guint       *frames
){
	g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
	g_autoptr(GArray) values = g_array_new(FALSE, FALSE, sizeof(gdouble));
	guint first;
	guint last;
	guint i;

	*lowest = 1.0;
	*frames = 0;
	for (i = 0; lines[i] != NULL; i++) {
		static const gchar *const keys[] = { " Y:", " U:", " V:", NULL };
		gdouble frame = 1.0;
		guint k;

		if (!g_str_has_prefix(lines[i], "n:"))
			continue;
		for (k = 0; keys[k] != NULL; k++) {
			const gchar *at = strstr(lines[i], keys[k]);
			gchar *end = NULL;
			gdouble value;

			if (at == NULL)
				return FALSE;
			value = g_ascii_strtod(at + 3, &end);
			if (end == at + 3 || !isfinite(value))
				return FALSE;
			frame = MIN(frame, value);
		}
		g_array_append_val(values, frame);
	}
	first = values->len > 4 ? 1 : 0;
	last = values->len > 4 ? values->len - 1 : values->len;
	for (i = first; i < last; i++) {
		*lowest = MIN(*lowest, g_array_index(values, gdouble, i));
		(*frames)++;
	}
	return *frames > 0;
}

void
axis_verify_measure_point(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	guint                  k,
	gint                   src_fd,
	gint                   out_fd,
	AxisVerifyEvidence    *evidence
){
	g_auto(GStrv) argv = NULL;
	AxisVerifyPicture *p;
	AxisProbeRunResult result;

	g_return_if_fail(k < plan->n_points && k == evidence->n_points);

	argv = axis_verify_point_argv(tools, plan, k);
	p = &evidence->points[k];
	run_tool(tools, plan, argv, src_fd, out_fd, SIMILARITY_CAP, &result);
	keep_run(&result, &p->run);
	p->read = FALSE;
	p->lowest = 0.0;
	p->frames = 0;
	if (result.status == AXIS_PROBE_RUN_OK) {
		g_autofree gchar *text = output_text(result.output);
		gdouble lowest = 0.0;
		guint frames = 0;

		if (lowest_similarity(text, &lowest, &frames)) {
			p->read = TRUE;
			p->lowest = lowest;
			p->frames = frames;
		}
	}
	axis_probe_run_result_clear(&result);
	evidence->n_points = k + 1;
}
