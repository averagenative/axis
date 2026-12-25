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
#define PACKETS_CAP      (G_GUINT64_CONSTANT(64) * 1024 * 1024)
#define SIMILARITY_CAP   (1024 * 1024)
#define HASH_CAP         (1024 * 1024)
#define MEMORY_LIMIT     (G_GUINT64_CONSTANT(8) * 1024 * 1024 * 1024)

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
axis_verify_packets_argv(
	const AxisVerifyTools *tools,
	gint                   index
){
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
	g_ptr_array_add(argv, g_strdup("-select_streams"));
	g_ptr_array_add(argv, g_strdup_printf("%d", index));
	g_ptr_array_add(argv, g_strdup("-show_entries"));
	g_ptr_array_add(argv, g_strdup("packet=size"));
	g_ptr_array_add(argv, g_strdup("-of"));
	g_ptr_array_add(argv, g_strdup("csv=p=0"));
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
 * read only (the child may write no file). */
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
	spec.error_cap = ERROR_CAP;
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

/* Appends @line (@length bytes) to @out with its addresses, stream numbers
 * and the numbers of a timestamp line taken out. */
static void
normalise_line(
	GString     *out,
	const gchar *line,
	gsize        length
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

void
axis_verify_alone_said(
	AxisVerifyAlone *alone,
	const guint8    *data,
	gsize            length,
	gsize            cap,
	gboolean         ended
){
	g_autoptr(GChecksum) checksum = NULL;
	g_autoptr(GString) normal = NULL;
	gsize at = 0;

	g_return_if_fail(alone != NULL);

	keep_said(&alone->run, data, length);
	alone->dts = 0;
	alone->other_bytes = alone->run.error_bytes;
	g_clear_pointer(&alone->signature, g_free);
	if (data == NULL || length == 0 || !ended || length >= cap)
		return;
	alone->other_bytes = 0;
	checksum = g_checksum_new(G_CHECKSUM_SHA256);
	normal = g_string_new(NULL);
	while (at < length) {
		const guint8 *newline = memchr(data + at, '\n', length - at);
		gsize line = newline != NULL ? (gsize)(newline - (data + at)) : length - at;
		gsize taken = newline != NULL ? line + 1 : line;

		/* A last line without its newline was not finished. */
		if (newline != NULL && axis_verify_dts_line((const gchar *)data + at, line))
			alone->dts++;
		else
			alone->other_bytes += taken;
		g_string_truncate(normal, 0);
		normalise_line(normal, (const gchar *)data + at, line);
		g_string_append_c(normal, newline != NULL ? '\n' : '$');
		g_checksum_update(checksum, (const guchar *)normal->str, (gssize)normal->len);
		at += taken;
	}
	alone->signature = g_strdup(g_checksum_get_string(checksum));
}

/* One track (@index of the file at @fd) decoded alone. */
static void
measure_alone(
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
	if (result.errors != NULL)
		axis_verify_alone_said(alone, result.errors->data, result.errors->len, ERROR_CAP, result.errors_ended);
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
	    !ended_by_itself(&evidence->decode) || axis_verify_said_names_picture(&evidence->decode, plan->picture_output) || tools_cancelled(tools))
		return;
	evidence->copied = TRUE;
	evidence->n_alone = plan->n_tracks;
	evidence->output_alone = g_new0(AxisVerifyAlone, plan->n_tracks);
	evidence->source_alone = g_new0(AxisVerifyAlone, plan->n_tracks);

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

	/* Each copied track alone in the converted file; a run that did not end
	 * by itself ends the look (nothing it says can be compared). */
	for (k = 0; k < plan->n_tracks; k++) {
		if (tools_cancelled(tools))
			return;
		measure_alone(tools, plan, out_fd, (gint)plan->tracks[k].output, &evidence->output_alone[k]);
		if (!ended_by_itself(&evidence->output_alone[k].run))
			return;
	}
	/* The same track of the original, the same way, where the converted
	 * file's did not end cleanly. */
	for (k = 0; k < plan->n_tracks; k++) {
		if (run_clean(&evidence->output_alone[k].run))
			continue;
		if (tools_cancelled(tools))
			return;
		measure_alone(tools, plan, src_fd, plan->tracks[k].source, &evidence->source_alone[k]);
		any = TRUE;
		if (!ended_by_itself(&evidence->source_alone[k].run))
			return;
	}
	/* Check 7's hashes of the original, made once, here: the comparison of
	 * the data of a track that is damaged in both. */
	if (any && !evidence->hashed && !tools_cancelled(tools))
		axis_verify_measure_tracks(tools, plan, src_fd, evidence);
}

/* ── 6: the packets ─────────────────────────────────────────────── */

static void
count_packets(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   fd,
	gint                   index,
	AxisVerifyCount       *count
){
	g_auto(GStrv) argv = axis_verify_packets_argv(tools, index);
	g_auto(GStrv) lines = NULL;
	g_autofree gchar *text = NULL;
	AxisProbeRunResult result;
	guint i;

	run_tool(tools, plan, argv, fd, -1, PACKETS_CAP, &result);
	keep_run(&result, &count->run);
	count->read = FALSE;
	count->count = 0;
	count->bytes = 0;
	if (result.status != AXIS_PROBE_RUN_OK) {
		axis_probe_run_result_clear(&result);
		return;
	}
	text = output_text(result.output);
	axis_probe_run_result_clear(&result);
	lines = g_strsplit(text, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		gchar *end = NULL;
		guint64 n;

		g_strstrip(lines[i]);
		if (lines[i][0] == '\0')
			continue;
		n = g_ascii_strtoull(lines[i], &end, 10);
		if (end == lines[i] || (*end != '\0' && *end != ',')) {
			count->count = 0;
			count->bytes = 0;
			return;
		}
		count->count++;
		count->bytes += n;
	}
	count->read = TRUE;
}

void
axis_verify_measure_packets(
	const AxisVerifyTools *tools,
	const AxisVerifyPlan  *plan,
	gint                   src_fd,
	gint                   out_fd,
	AxisVerifyEvidence    *evidence
){
	count_packets(tools, plan, src_fd, plan->picture_source, &evidence->source_packets);
	count_packets(tools, plan, out_fd, (gint)plan->picture_output, &evidence->output_packets);
	evidence->counted = TRUE;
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
