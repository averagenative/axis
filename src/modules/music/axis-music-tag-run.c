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
#include <fcntl.h>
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

/* Axis's reader of tags reads a file through its descriptor. */
static gboolean
read_fd(
	gpointer  data,
	guint64   offset,
	guint8   *buffer,
	gsize     length
){
	gint fd = GPOINTER_TO_INT(data);
	gsize done = 0;

	while (done < length) {
		gssize n = pread(fd, buffer + done, length - done, (off_t)(offset + done));

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return FALSE;
		done += (gsize)n;
	}
	return TRUE;
}

/* The same file, untouched: its device, inode, size and both its times to
 * the nanosecond (a write, a truncation, or anything else done to it,
 * changes its change time, which nobody can set back). */
static gboolean
same_file(
	const struct stat *a,
	const struct stat *b
){
	return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
		a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
		a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}

/* @fd's file opened again for reading only (through /proc/self/fd), so
 * that a proof's run is never given a descriptor it could write or cut the
 * file through; -1 when it cannot be, or is not that file. */
static gint
open_read_only(
	gint               fd,
	const struct stat *st
){
	g_autofree gchar *path = g_strdup_printf("/proc/self/fd/%d", fd);
	struct stat now;
	gint ro = open(path, O_RDONLY | O_NOCTTY | O_CLOEXEC);

	if (ro < 0)
		return -1;
	if (fstat(ro, &now) != 0 || now.st_dev != st->st_dev || now.st_ino != st->st_ino) {
		close(ro);
		return -1;
	}
	return ro;
}

/* The proof of @out (design.md section 8, step 3), through its descriptor
 * for reading only @ro. */
static gchar *
prove(
	const AxisMusicTagTools  *tools,
	AxisMusicTagKind          kind,
	const AxisMusicTagProbe  *before,
	gchar                   **before_hashes,
	const AxisMusicTagSurvey *before_survey,
	GPtrArray                *pairs,
	gint                      ro,
	guint64                   size
){
	g_autoptr(AxisMusicTagProbe) after = NULL;
	g_auto(GStrv) after_hashes = NULL;
	AxisMusicTagSurvey after_survey;
	gchar *why = NULL;

	after = probe_fd(tools, ro, "the written file", &why);
	if (after == NULL)
		return why;
	after_hashes = hash_fd(tools, ro, after->streams->len, TRUE, "the written file", &why);
	if (after_hashes == NULL)
		return why;
	why = axis_music_tag_compare(kind, before, before_hashes, after, after_hashes, pairs);
	if (why != NULL || kind != AXIS_MUSIC_TAG_MP3)
		return why;
	/* LAME's delay and padding, read by Axis: ffprobe 7.1.6 gives an MP3's
	 * length without regard to its padding, so the length alone would not
	 * show one lost. */
	if (!axis_music_tag_survey_gapless(read_fd, GINT_TO_POINTER(ro), size, &after_survey))
		return g_strdup("the start of the written file could not be read");
	return axis_music_tag_gapless_differ(before_survey, &after_survey);
}

gboolean
axis_music_tag_write(
	const AxisMusicTagTools  *tools,
	const AxisMusicTagFields *fields,
	gint                      source,
	gint                      out,
	struct stat              *proven,
	gchar                   **why
){
	g_autoptr(AxisMusicTagProbe) before = NULL;
	g_autoptr(GPtrArray) pairs = NULL;
	g_auto(GStrv) before_hashes = NULL;
	g_auto(GStrv) argv = NULL;
	const AxisMusicTagStream *audio;
	AxisMusicTagSurvey survey;
	AxisProbeRunResult result;
	AxisMusicTagKind kind;
	struct stat st;
	struct stat written;
	struct stat now;
	gboolean no_xing;
	gint ro;

	*why = NULL;
	memset(proven, 0, sizeof(*proven));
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
	pairs = axis_music_tag_pairs(kind, fields);
	/* What ffprobe does not show as it is, and ffmpeg would lose or change:
	 * read by Axis itself (do no harm). */
	if (!axis_music_tag_survey(kind, read_fd, GINT_TO_POINTER(source), (guint64)st.st_size, pairs, &survey, why))
		return FALSE;
	before_hashes = hash_fd(tools, source, before->streams->len, FALSE, "the download's file", why);
	if (before_hashes == NULL)
		return FALSE;
	/* An MP3 without LAME's frame of delay and padding starts at 0: written
	 * with one, it would start later (design.md section 8). */
	audio = axis_music_tag_first_audio(before);
	no_xing = kind == AXIS_MUSIC_TAG_MP3 && audio != NULL && audio->has_start && audio->start < 0.0000005 &&
		audio->start > -0.0000005;
	argv = axis_music_tag_write_argv(tools->ffmpeg, kind, no_xing, kind == AXIS_MUSIC_TAG_MP3 && survey.id3v1, pairs);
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
	/* What was written, as it is proven: the proof's runs read it through a
	 * descriptor of their own for reading only, and it must be this very
	 * file still, of this size and these times, after them. */
	if (fstat(out, &written) != 0 || !S_ISREG(written.st_mode))
		return (*why = g_strdup("the written file could not be read")), FALSE;
	if (written.st_size == 0)
		return (*why = g_strdup("ffmpeg wrote an empty file")), FALSE;
	ro = open_read_only(out, &written);
	if (ro < 0)
		return (*why = g_strdup("the written file could not be opened again for reading only")), FALSE;
	*why = prove(tools, kind, before, before_hashes, &survey, pairs, ro, (guint64)written.st_size);
	close(ro);
	if (*why != NULL)
		return FALSE;
	if (fstat(out, &now) != 0 || !same_file(&written, &now))
		return (*why = g_strdup("the written file changed while it was proven")), FALSE;
	*proven = written;
	return TRUE;
}
