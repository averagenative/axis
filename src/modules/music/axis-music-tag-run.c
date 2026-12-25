/*
 * axis-music-tag-run.c - the runs of ffmpeg and ffprobe by which a song's
 * tags are written into a new file, and the file proven
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * See axis-music-tag.h and design.md section 8: each run is under the
 * probe profile of the helpers' sandbox, its input descriptor 3 and its
 * output descriptor 4, with a time, CPU, memory and file size limit.
 */

#include "modules/music/axis-music-tag.h"

#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "probe/axis-probe-model.h"
#include "probe/axis-probe-run.h"

/* What a written file may grow by, past its input. */
#define WRITE_GROWTH (G_GUINT64_CONSTANT(8) * 1024 * 1024)
#define RUN_TIMEOUT_MS 120000
#define RUN_CPU_SECONDS 60
#define RUN_MEMORY (G_GUINT64_CONSTANT(1024) * 1024 * 1024)
#define HASH_CAP AXIS_MUSIC_TAG_HASH_CAP
#define ERROR_CAP (16 * 1024)

/* ── The runs ───────────────────────────────────────────────────── */

static void
run_tool(
	const AxisMusicTagTools *tools,
	gchar                  **argv,
	const gchar *const      *prefix,
	gint                     in_fd,
	gint                     out_fd,
	guint64                  size_limit,
	gsize                    output_cap,
	AxisProbeRunResult      *result
){
	AxisProbeRunSpec spec;

	memset(&spec, 0, sizeof(spec));
	spec.argv = (const gchar *const *)argv;
	spec.fd = in_fd;
	spec.output_fd = out_fd > 2 ? out_fd : 0;
	spec.file_size_limit = size_limit;
	spec.timeout_ms = tools->timeout_ms > 0 ? MAX(tools->timeout_ms, 100) : RUN_TIMEOUT_MS;
	spec.output_cap = output_cap;
	spec.error_cap = ERROR_CAP;
	spec.cancellable = tools->cancellable;
	spec.memory_limit = RUN_MEMORY;
	spec.cpu_seconds = RUN_CPU_SECONDS;
	spec.sandbox.profile = AXIS_SANDBOX_PROBE;
	spec.sandbox.command = prefix;
	spec.sandbox.read = tools->sandbox_read;
	axis_probe_run(&spec, result);
}

/* What went wrong with a run, in words. */
static gchar *
run_failed(
	const gchar              *what,
	const AxisProbeRunResult *result
){
	if (result->status == AXIS_PROBE_RUN_SPAWN_FAILED)
		return g_strdup_printf("%s could not be started", what);
	if (result->status == AXIS_PROBE_RUN_EXITED)
		return g_strdup_printf("%s ended with the status %d", what, result->exit_status);
	return g_strdup_printf("%s stopped: %s", what, axis_probe_run_status_describe(result->status));
}

static gboolean
rewind_fd(gint fd)
{
	return lseek(fd, 0, SEEK_SET) == 0;
}

static AxisMusicTagProbe *
probe_fd(
	const AxisMusicTagTools  *tools,
	gint                      fd,
	const gchar              *which,
	gchar                   **why
){
	g_auto(GStrv) argv = axis_music_tag_probe_argv(tools->ffprobe);
	AxisProbeRunResult result;
	AxisMusicTagProbe *probe = NULL;
	g_autofree gchar *problem = NULL;

	memset(&result, 0, sizeof(result));
	if (!rewind_fd(fd)) {
		*why = g_strdup_printf("%s could not be read (%s)", which, g_strerror(errno));
		return NULL;
	}
	run_tool(tools, argv, tools->ffprobe, fd, -1, 0, AXIS_PROBE_OUTPUT_CAP, &result);
	if (result.status != AXIS_PROBE_RUN_OK) {
		g_autofree gchar *what = g_strdup_printf("ffprobe, reading %s,", which);

		*why = run_failed(what, &result);
	} else {
		probe = axis_music_tag_probe_read((const gchar *)result.output->data, result.output->len, &problem);
		if (probe == NULL)
			*why = g_strdup_printf("ffprobe's answer of %s could not be read: %s", which,
				problem != NULL ? problem : "?");
	}
	axis_probe_run_result_clear(&result);
	return probe;
}

static gchar **
hash_fd(
	const AxisMusicTagTools  *tools,
	gint                      fd,
	guint                     n,
	gboolean                  decode,
	const gchar              *which,
	gchar                   **why
){
	g_auto(GStrv) argv = axis_music_tag_hash_argv(tools->ffmpeg, decode);
	AxisProbeRunResult result;
	gchar **hashes = NULL;

	memset(&result, 0, sizeof(result));
	if (!rewind_fd(fd)) {
		*why = g_strdup_printf("%s could not be read (%s)", which, g_strerror(errno));
		return NULL;
	}
	run_tool(tools, argv, tools->ffmpeg, fd, -1, 0, HASH_CAP, &result);
	if (result.status != AXIS_PROBE_RUN_OK) {
		if (decode && result.status == AXIS_PROBE_RUN_EXITED)
			*why = g_strdup("the written file did not decode cleanly");
		else {
			g_autofree gchar *what = g_strdup_printf("ffmpeg, reading %s,", which);

			*why = run_failed(what, &result);
		}
	} else if (decode && result.errors != NULL && result.errors->len > 0) {
		*why = g_strdup("the written file did not decode cleanly");
	} else {
		hashes = axis_music_tag_hashes_read((const gchar *)result.output->data, result.output->len, n);
		if (hashes == NULL)
			*why = g_strdup_printf("the hashes of %s could not be read", which);
	}
	axis_probe_run_result_clear(&result);
	return hashes;
}

gboolean
axis_music_tag_write(
	const AxisMusicTagTools  *tools,
	const AxisMusicTagFields *fields,
	gint                      source,
	gint                      out,
	gchar                   **why
){
	g_autoptr(AxisMusicTagProbe) before = NULL;
	g_autoptr(AxisMusicTagProbe) after = NULL;
	g_autoptr(GPtrArray) pairs = NULL;
	g_auto(GStrv) before_hashes = NULL;
	g_auto(GStrv) after_hashes = NULL;
	g_auto(GStrv) argv = NULL;
	const AxisMusicTagStream *audio;
	AxisProbeRunResult result;
	AxisMusicTagKind kind;
	struct stat st;
	gboolean no_xing;

	*why = NULL;
	if (tools->ffmpeg == NULL || tools->ffmpeg[0] == NULL)
		return (*why = g_strdup("ffmpeg is not installed, or not where its setting says")), FALSE;
	if (tools->ffprobe == NULL || tools->ffprobe[0] == NULL)
		return (*why = g_strdup("ffprobe is not installed, or not where its setting says")), FALSE;
	if (fstat(source, &st) != 0 || !S_ISREG(st.st_mode))
		return (*why = g_strdup("the download's file could not be read")), FALSE;
	before = probe_fd(tools, source, "the download's file", why);
	if (before == NULL)
		return FALSE;
	kind = axis_music_tag_kind(before, why);
	if (kind == AXIS_MUSIC_TAG_NONE)
		return FALSE;
	before_hashes = hash_fd(tools, source, before->streams->len, FALSE, "the download's file", why);
	if (before_hashes == NULL)
		return FALSE;
	/* An MP3 without LAME's frame of delay and padding starts at 0: written
	 * with one, it would start later (design.md section 8). */
	audio = axis_music_tag_first_audio(before);
	no_xing = kind == AXIS_MUSIC_TAG_MP3 && audio != NULL && audio->has_start && audio->start < 0.0000005 &&
		audio->start > -0.0000005;
	pairs = axis_music_tag_pairs(kind, fields);
	argv = axis_music_tag_write_argv(tools->ffmpeg, kind, no_xing, pairs);
	if (!rewind_fd(source) || !rewind_fd(out))
		return (*why = g_strdup_printf("the files could not be read (%s)", g_strerror(errno))), FALSE;
	memset(&result, 0, sizeof(result));
	run_tool(tools, argv, tools->ffmpeg, source, out, (guint64)st.st_size + WRITE_GROWTH, HASH_CAP, &result);
	if (result.status != AXIS_PROBE_RUN_OK) {
		*why = result.status == AXIS_PROBE_RUN_SIGNALLED && result.exit_status == SIGXFSZ ?
			g_strdup("the written file would be more than 8 MiB larger than the download's") :
			run_failed("ffmpeg, writing the tags,", &result);
		axis_probe_run_result_clear(&result);
		return FALSE;
	}
	axis_probe_run_result_clear(&result);
	after = probe_fd(tools, out, "the written file", why);
	if (after == NULL)
		return FALSE;
	after_hashes = hash_fd(tools, out, after->streams->len, TRUE, "the written file", why);
	if (after_hashes == NULL)
		return FALSE;
	*why = axis_music_tag_compare(kind, before, before_hashes, after, after_hashes, pairs);
	return *why == NULL;
}
