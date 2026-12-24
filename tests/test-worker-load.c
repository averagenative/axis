/*
 * test-worker-load.c - a worker's load limits: ffmpeg's threads, decoding on
 * the GPU and going back to the processor when that fails; real axis-worker
 * processes against a stand-in daemon on the test's main loop
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * No database, no GPU, no media.  The daemon is a stand-in that hands out
 * the conversion the test describes, with the vector the plan builder makes.
 * ffmpeg is a stand-in that writes down each command it is given and then
 * does what the mode file says: "ok" writes a made-up conversion to its
 * output (descriptor 4) and succeeds; "gpu-fails" fails after writing half
 * of one when it is asked to decode on the GPU, and succeeds otherwise;
 * "fails" always fails; "gpu-crashes" dies of SIGSEGV when asked to decode
 * on the GPU.  The real ffmpeg only says its version, for the capability
 * measurement the test seeds.  A worker told it may run NVENC is given that
 * measurement too, so nothing ever asks a GPU anything: every encode is the
 * stand-in's.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "axis-test-convert.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-storage.h"
#include "axis-test-worker.h"
#include "api/axis-worker-proto.h"
#include "storage/axis-file-check.h"
#include "transcode/axis-convert.h"
#include "transcode/axis-convert-caps.h"
#include "transcode/axis-profile.h"

#define UUID_A        "7d3e9f50-2b4c-4d6e-8f90-1a2b3c4d5e6f"
#define TOKEN         "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQ"
#define LEASE_MS      4000
#define BEAT_MS       500
#define POLL_MS       200
#define SOURCE_ROOT   "Films"
#define SOURCE_NAME   "Another Made Up Film (2003).mkv"
#define SOURCE_BYTES  (1024 * 1024)
#define CONVERSION    "a made-up conversion\n"

static gboolean have_ffmpeg;

#define SKIP_UNLESS_READY() do { \
	if (!have_ffmpeg) { \
		g_test_skip("ffmpeg is not installed"); \
		return; \
	} \
} while (0)

typedef struct
{
	GQueue    jobs;		/* gchar *: claim answers, one per claim that lists the volume */
	guint     completes;
	guint     fails;
	GString  *reports;	/* the bodies of every complete and fail */
} Daemon;

typedef struct
{
	gchar       *dir;
	gchar       *volume;
	gchar       *area;
	gchar       *mode;		/* what the stand-in encoder does */
	gchar       *commands;	/* what it was given, a line per run */
	gchar       *ffmpeg;
	struct stat  st;		/* the source's */
	gchar       *sample;
	SoupServer  *server;
	gchar       *url;
	Daemon       d;
} Fixture;

/* ── The stand-in daemon ────────────────────────────────────────── */

static void
answer(
	SoupServerMessage *message,
	guint              status,
	gchar             *body
){
	soup_server_message_set_status(message, status, NULL);
	soup_server_message_set_response(message, "application/json", SOUP_MEMORY_TAKE, body, strlen(body));
}

static gchar *
request_body(SoupServerMessage *message)
{
	g_autoptr(GBytes) bytes = soup_message_body_flatten(soup_server_message_get_request_body(message));
	gsize length = 0;
	const gchar *data = g_bytes_get_data(bytes, &length);

	return g_strndup(data != NULL ? data : "", length);
}

static void
on_request(
	SoupServer        *server,
	SoupServerMessage *message,
	const char        *path,
	GHashTable        *query,
	gpointer           data
){
	Fixture *fx = data;
	Daemon *d = &fx->d;
	g_autofree gchar *body = request_body(message);

	if (g_str_has_suffix(path, "/register")) {
		g_autoptr(AxisWorkerRegistered) registered = axis_worker_registered_new();

		registered->worker = g_strdup("shed");
		registered->lease_ms = LEASE_MS;
		registered->heartbeat_ms = BEAT_MS;
		registered->poll_ms = POLL_MS;
		axis_worker_registered_add_volume(registered, UUID_A, TRUE, NULL);
		answer(message, 200, axis_worker_registered_to_json(registered));
	} else if (g_str_has_suffix(path, "/claim")) {
		gchar *job = strstr(body, UUID_A) != NULL ? g_queue_pop_head(&d->jobs) : NULL;

		answer(message, 200, job != NULL ? job : axis_worker_claimed_to_json(NULL, NULL));
	} else if (g_str_has_suffix(path, "/heartbeat")) {
		AxisWorkerBeat beat;

		memset(&beat, 0, sizeof(beat));
		beat.lease_ms = LEASE_MS;
		answer(message, 200, axis_worker_beat_to_json(&beat));
	} else if (g_str_has_suffix(path, "/complete")) {
		AxisWorkerCompleted completed;

		d->completes++;
		g_string_append_printf(d->reports, "%s\n", body);
		completed.recorded = 1;
		completed.refused = 0;
		answer(message, 200, axis_worker_completed_to_json(&completed));
	} else if (g_str_has_suffix(path, "/fail")) {
		d->fails++;
		g_string_append_printf(d->reports, "%s\n", body);
		answer(message, 200, axis_worker_failed_to_json("queued"));
	} else {
		answer(message, 404, axis_worker_error_to_json("not-found", "no such request"));
	}
}

/* ── The fixture ────────────────────────────────────────────────── */

static gchar *
stand_in_ffmpeg(Fixture *fx)
{
	g_autofree gchar *path = g_build_filename(fx->dir, "stand-in-ffmpeg.sh", NULL);
	static const gchar script[] =
		"# A stand-in for ffmpeg (test-worker-load.c).\n"
		"commands=$1\n"
		"mode=$2\n"
		"shift 2\n"
		"gpu=no\n"
		"for a in \"$@\"; do\n"
		"\tif [ \"$a\" = -version ]; then exec ffmpeg \"$@\"; fi\n"
		"\tif [ \"$a\" = -hwaccel ]; then gpu=yes; fi\n"
		"done\n"
		"printf '%s\\n' \"$*\" >> \"$commands\"\n"
		"case \"$(cat \"$mode\")-$gpu\" in\n"
		"gpu-fails-yes)\n"
		"\tprintf 'half of a conversion' >&4\n"
		"\techo 'Device creation failed: a made-up error' >&2\n"
		"\texit 1 ;;\n"
		"gpu-crashes-yes)\n"
		"\tkill -SEGV $$ ;;\n"
		"fails-*)\n"
		"\techo 'a made-up failure' >&2\n"
		"\texit 1 ;;\n"
		"esac\n"
		"printf '" "a made-up conversion\\n" "' >&4\n"
		"exit 0\n";

	g_assert_true(g_file_set_contents(path, script, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0700), ==, 0);
	return g_strdup_printf("/bin/sh;%s;%s;%s", path, fx->commands, fx->mode);
}

static void
set_mode(
	Fixture     *fx,
	const gchar *mode
){
	axis_test_storage_write(fx->mode, mode);
}

static void
make_source(Fixture *fx)
{
	g_autofree gchar *root = g_build_filename(fx->volume, SOURCE_ROOT, NULL);
	g_autofree gchar *path = g_build_filename(root, SOURCE_NAME, NULL);
	g_autofree gchar *bytes = g_malloc(SOURCE_BYTES);
	gint err = 0;
	gint fd;
	guint i;

	for (i = 0; i < SOURCE_BYTES; i++)
		bytes[i] = (gchar)((i * 2246822519u) >> 24);
	axis_test_storage_mkdir(root);
	g_assert_true(g_file_set_contents(path, bytes, SOURCE_BYTES, NULL));
	g_assert_cmpint(g_stat(path, &fx->st), ==, 0);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	g_assert_cmpint(fd, >=, 0);
	g_assert_true(axis_file_sample_digest(fd, (gint64)fx->st.st_size, &fx->sample, &err));
	close(fd);
}

static Fixture *
fixture_new(void)
{
	g_autoptr(GError) error = NULL;
	Fixture *fx = g_new0(Fixture, 1);
	GSList *uris;

	axis_test_log_init();
	axis_test_log_reset();
	fx->dir = axis_test_storage_dir_new();
	fx->volume = g_build_filename(fx->dir, "disk", NULL);
	fx->area = g_build_filename(fx->volume, ".axis-work", NULL);
	axis_test_storage_mkdir(fx->volume);
	axis_test_storage_write_marker(fx->volume, UUID_A);
	g_assert_cmpint(g_mkdir(fx->area, 0700), ==, 0);
	make_source(fx);
	fx->mode = g_build_filename(fx->dir, "encoder-mode", NULL);
	fx->commands = g_build_filename(fx->dir, "encoder-commands", NULL);
	set_mode(fx, "ok");
	fx->ffmpeg = stand_in_ffmpeg(fx);

	g_queue_init(&fx->d.jobs);
	fx->d.reports = g_string_new(NULL);
	fx->server = soup_server_new(NULL, NULL);
	g_assert_true(soup_server_listen_local(fx->server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error));
	g_assert_no_error(error);
	uris = soup_server_get_uris(fx->server);
	fx->url = g_strdup_printf("http://127.0.0.1:%u", (guint)g_uri_get_port(uris->data));
	g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
	soup_server_add_handler(fx->server, NULL, on_request, fx, NULL);
	return fx;
}

static void
fixture_free(Fixture *fx)
{
	soup_server_disconnect(fx->server);
	g_object_unref(fx->server);
	g_queue_clear_full(&fx->d.jobs, g_free);
	g_string_free(fx->d.reports, TRUE);
	axis_test_storage_dir_free(fx->dir);
	g_free(fx->volume);
	g_free(fx->area);
	g_free(fx->mode);
	g_free(fx->commands);
	g_free(fx->ffmpeg);
	g_free(fx->sample);
	g_free(fx->url);
	g_free(fx);
	axis_test_log_reset();
}

/* The measurement a worker that runs NVENC only keeps for this machine's
 * ffmpeg, as if it had measured: both NVENC encoders usable, HEVC with 10
 * bits and HDR10.  Seeded so that such a worker measures nothing. */
static gboolean
seed_nvenc_caps(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ffmpeg = g_find_program_in_path("ffmpeg");
	g_autofree gchar *ffprobe = g_find_program_in_path("ffprobe");
	g_autofree gchar *version = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *json = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(AxisEncoderCapabilities) caps = NULL;
	const gchar *ffmpeg_argv[2];
	const gchar *ffprobe_argv[2];
	AxisCapabilityTool tool;
	guint skip;

	if (ffmpeg == NULL || ffprobe == NULL)
		return FALSE;
	ffmpeg_argv[0] = ffmpeg;
	ffmpeg_argv[1] = NULL;
	ffprobe_argv[0] = ffprobe;
	ffprobe_argv[1] = NULL;
	memset(&tool, 0, sizeof(tool));
	tool.ffmpeg = ffmpeg_argv;
	tool.ffprobe = ffprobe_argv;
	tool.scratch = axis_test_worker_state_dir();
	if (!axis_convert_tool_identity(&tool, &version, &digest, &error))
		return FALSE;
	caps = axis_encoder_capabilities_new();
	caps->tool_version = g_strdup(version);
	caps->tool_digest = g_strdup(digest);
	caps->measured_at_us = g_get_real_time();
	caps->aac = TRUE;
	axis_encoder_capabilities_set(caps, axis_convert_encoder_named("hevc_nvenc"), TRUE, TRUE, TRUE, NULL);
	axis_encoder_capabilities_set(caps, axis_convert_encoder_named("h264_nvenc"), TRUE, FALSE, FALSE, NULL);
	skip = AXIS_CONVERT_FAMILY_BIT(AXIS_ENCODER_SOFTWARE) | AXIS_CONVERT_FAMILY_BIT(AXIS_ENCODER_VAAPI);
	name = g_strdup_printf("capabilities-%u.json", skip);
	path = g_build_filename(axis_test_worker_state_dir(), name, NULL);
	json = axis_worker_tool_to_json(caps);
	g_assert_true(g_file_set_contents(path, json, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0600), ==, 0);
	/* A worker that runs without the sandbox keeps its measurement under a
	 * name of its own (axis-worker-work.c): seeded for it too. */
	{
		g_autofree gchar *off_name = g_strdup_printf("capabilities-%u-off.json", skip);
		g_autofree gchar *off_path = g_build_filename(axis_test_worker_state_dir(), off_name, NULL);

		g_assert_true(g_file_set_contents(off_path, json, -1, NULL));
		g_assert_cmpint(g_chmod(off_path, 0600), ==, 0);
	}
	return TRUE;
}

/* ── Jobs ───────────────────────────────────────────────────────── */

/* The picture and two tracks, as a probe would record them. */
static AxisMediaInfo *
film(void)
{
	AxisMediaInfo *info = axis_test_convert_info("matroska,webm");

	axis_test_convert_video(info, 0, "h264", 1920, 1080, "yuv420p", 8, "bt709", "bt709", "bt709", "tv", AXIS_HDR_SDR);
	axis_test_convert_audio(info, 1, "ac3", 6, "eng", TRUE);
	axis_test_convert_subtitle(info, 2, "subrip", "eng", FALSE, FALSE);
	axis_test_convert_finish(info);
	return info;
}

/* A conversion of the source with @family's vector, as the plan builder
 * makes it; the vector as one line. */
static gchar *
add_convert(
	Fixture           *fx,
	gint64             id,
	AxisEncoderFamily  family
){
	g_autoptr(AxisEncoderCapabilities) caps = axis_test_convert_caps_all();
	g_autoptr(AxisMediaInfo) info = film();
	g_autoptr(AxisConvertPlan) plan = NULL;
	AxisConvertRefusal refusal = AXIS_CONVERT_OK;
	AxisProfileDefinition def;
	AxisWorkerJob *job = g_new0(AxisWorkerJob, 1);
	AxisConvertWork *work = g_new0(AxisConvertWork, 1);
	gchar *json;
	gchar *line;

	g_assert_true(axis_profile_definition_parse(axis_profile_builtin("space_saver")->definition, -1, &def, NULL));
	if (!axis_convert_plan_build(&def, info, G_GINT64_CONSTANT(8000000000), family, caps, NULL, &plan, &refusal))
		g_error("no plan: %s", axis_convert_refusal_to_string(refusal));
	job->id = id;
	job->kind = g_strdup(AXIS_WORKER_KIND_CONVERT);
	job->lease_token = g_uuid_string_random();
	job->lease_ms = LEASE_MS;
	job->heartbeat_ms = BEAT_MS;
	job->attempt = 1;
	work->volume = g_strdup(UUID_A);
	work->root = g_strdup(SOURCE_ROOT);
	work->path = g_strdup(SOURCE_NAME);
	work->size = (gint64)fx->st.st_size;
	work->mtime_sec = (gint64)fx->st.st_mtim.tv_sec;
	work->mtime_nsec = (gint)fx->st.st_mtim.tv_nsec;
	work->inode = (gint64)fx->st.st_ino;
	work->source_sample = g_strdup(fx->sample);
	work->output = g_strdup_printf("%" G_GINT64_FORMAT "-1.tmp", id);
	work->args = g_strdupv(plan->args);
	work->source_streams = info->streams->len;
	work->duration_ms = 60000;
	work->timeout_ms = 600000;
	job->convert = work;
	json = axis_worker_claimed_to_json(job, NULL);
	axis_worker_job_free(job);
	g_assert_nonnull(json);
	g_queue_push_tail(&fx->d.jobs, json);
	line = g_strjoinv(" ", plan->args);
	return line;
}

/* ── The worker ─────────────────────────────────────────────────── */

/* A worker of this test's: @nvenc, one that runs NVENC only (the measurement
 * seeded for it); @extra, lines of its configuration. */
static AxisTestWorker *
start_worker(
	Fixture     *fx,
	gboolean     nvenc,
	const gchar *extra
){
	const gchar *volumes[2];
	const gchar *env[3];
	AxisTestWorkerOptions options;

	volumes[0] = fx->volume;
	volumes[1] = NULL;
	env[0] = nvenc ? "AXIS_WORKER_ENCODER_FAMILIES" : NULL;
	env[1] = "nvenc";
	env[2] = NULL;
	memset(&options, 0, sizeof(options));
	options.url = fx->url;
	options.token = TOKEN;
	options.volumes = volumes;
	options.ffmpeg = fx->ffmpeg;
	options.env = nvenc ? env : NULL;
	options.extra_config = extra;
	/* The stand-in encoder writes down each command in a file of the
	 * test's, outside the job's folder, which an encode's sandbox does not
	 * let it write: these workers run without the sandbox.  What is tested
	 * here is the command they give the encoder; test-worker-process and
	 * test-conversion run real encodes in it. */
	options.sandbox = "off";
	return axis_test_worker_start(&options);
}

static void
wait_log(
	AxisTestWorker *w,
	const gchar    *needle
){
	if (!axis_test_worker_wait_log(w, needle, AXIS_TEST_WAIT_MS))
		g_error("the worker did not log '%s' in time; its log:\n%s", needle, axis_test_worker_get_log(w));
}

static void
finish(AxisTestWorker *w)
{
	axis_test_worker_signal(w, SIGTERM);
	g_assert_true(axis_test_worker_wait_exit(w, AXIS_TEST_WAIT_MS));
	if (axis_test_worker_get_status(w) != 0 || strstr(axis_test_worker_get_log(w), "Sanitizer") != NULL)
		g_error("the worker did not end well (status %d); its log:\n%s", axis_test_worker_get_status(w),
			axis_test_worker_get_log(w));
	g_assert_null(strstr(axis_test_worker_get_log(w), TOKEN));
	axis_test_worker_free(w);
}

/* The commands the stand-in encoder was given, one per run. */
static gchar **
commands(Fixture *fx)
{
	g_autofree gchar *text = NULL;
	gchar **lines;
	guint n;

	if (!g_file_get_contents(fx->commands, &text, NULL, NULL))
		return g_new0(gchar *, 1);
	lines = g_strsplit(text, "\n", -1);
	n = g_strv_length(lines);
	if (n > 0 && lines[n - 1][0] == '\0') {
		g_free(lines[n - 1]);
		lines[n - 1] = NULL;
	}
	return lines;
}

/* What the encoder ran after the program: the stand-in writes down its
 * arguments after its own two (the files it writes down to and reads its
 * mode from). */
static gchar *
vector_of(
	Fixture     *fx,
	const gchar *line
){
	g_assert_null(strstr(line, fx->commands));
	return g_strdup(line);
}

static gchar *
output_text(
	Fixture *fx,
	gint64   id
){
	g_autofree gchar *name = g_strdup_printf("%" G_GINT64_FORMAT "-1.tmp", id);
	g_autofree gchar *path = g_build_filename(fx->area, name, NULL);
	gchar *text = NULL;

	if (!g_file_get_contents(path, &text, NULL, NULL))
		return NULL;
	return text;
}

/* @text without its first @part. */
static void
cut(
	gchar       *text,
	const gchar *part
){
	gchar *at = strstr(text, part);

	g_assert_nonnull(at);
	memmove(at, at + strlen(part), strlen(at + strlen(part)) + 1);
}

static gboolean
area_empty(Fixture *fx)
{
	g_autoptr(GDir) dir = g_dir_open(fx->area, 0, NULL);

	return dir != NULL && g_dir_read_name(dir) == NULL;
}

/* ── The tests ──────────────────────────────────────────────────── */

/* Spec (worker-protocol, A worker's load limits: their values): a number of
 * threads out of range, or a decode_on_gpu that is not true or false, from
 * the file or the environment, and the worker does not start. */
static void
test_config(void)
{
	static const struct
	{
		const gchar *extra;
		const gchar *env_name;
		const gchar *env_value;
		const gchar *expect;
	} cases[] = {
		{ "ffmpeg_threads = 65\n", NULL, NULL, "is not a number of threads from 1 to 64 (0: ffmpeg's own choice)" },
		{ "ffmpeg_threads = -2\n", NULL, NULL, "is not a number of threads from 1 to 64" },
		{ NULL, "AXIS_WORKER_FFMPEG_THREADS", "four", "AXIS_WORKER_FFMPEG_THREADS is not a number of threads" },
		{ "encode_memory = 0\n", NULL, NULL, "is not a number of GiB from 1 to 256" },
		{ NULL, "AXIS_WORKER_ENCODE_MEMORY", "lots", "AXIS_WORKER_ENCODE_MEMORY is not a number of GiB" },
		{ "decode_on_gpu = sometimes\n", NULL, NULL, "worker.decode_on_gpu in" },
		{ NULL, "AXIS_WORKER_DECODE_ON_GPU", "cuda", "AXIS_WORKER_DECODE_ON_GPU is not true or false" }
	};
	Fixture *fx;
	guint i;

	SKIP_UNLESS_READY();
	fx = fixture_new();
	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		const gchar *volumes[2];
		const gchar *env[3];
		AxisTestWorkerOptions options;
		AxisTestWorker *w;

		volumes[0] = fx->volume;
		volumes[1] = NULL;
		env[0] = cases[i].env_name;
		env[1] = cases[i].env_value;
		env[2] = NULL;
		memset(&options, 0, sizeof(options));
		options.url = "http://127.0.0.1:9";
		options.token = TOKEN;
		options.volumes = volumes;
		options.ffmpeg = fx->ffmpeg;
		options.env = cases[i].env_name != NULL ? env : NULL;
		options.extra_config = cases[i].extra;
		w = axis_test_worker_start(&options);
		g_assert_true(axis_test_worker_wait_exit(w, AXIS_TEST_WAIT_MS));
		g_assert_cmpint(axis_test_worker_get_status(w), ==, 1);
		if (strstr(axis_test_worker_get_log(w), cases[i].expect) == NULL)
			g_error("expected '%s' in:\n%s", cases[i].expect, axis_test_worker_get_log(w));
		if (cases[i].extra != NULL && strstr(cases[i].extra, "decode_on_gpu") != NULL)
			g_assert_nonnull(strstr(axis_test_worker_get_log(w), "is not true or false"));
		axis_test_worker_free(w);
	}
	fixture_free(fx);
}

/* Spec (worker-protocol, A worker's load limits: Nothing configured): with
 * no limit the encoder is given the vector the daemon sent, argument for
 * argument, and the log says what the worker was configured with. */
static void
test_none(void)
{
	g_autofree gchar *sent = NULL;
	g_autofree gchar *ran = NULL;
	g_autofree gchar *made = NULL;
	g_auto(GStrv) lines = NULL;
	AxisTestWorker *w;
	Fixture *fx;

	SKIP_UNLESS_READY();
	fx = fixture_new();
	sent = add_convert(fx, 8101, AXIS_ENCODER_SOFTWARE);
	w = start_worker(fx, FALSE, NULL);
	wait_log(w, "ffmpeg_threads=0 decode_on_gpu=false");
	wait_log(w, "registered as shed");
	wait_log(w, "job 8101: reported");
	g_assert_cmpuint(fx->d.completes, ==, 1);
	lines = commands(fx);
	g_assert_cmpuint(g_strv_length(lines), ==, 1);
	ran = vector_of(fx, lines[0]);
	g_assert_cmpstr(ran, ==, sent);
	made = output_text(fx, 8101);
	g_assert_cmpstr(made, ==, CONVERSION);
	finish(w);
	fixture_free(fx);
}

/* Spec (worker-protocol, A worker's load limits: The threads): with
 * ffmpeg_threads the decoder, the filters and x265 are each given that
 * many; nothing else of the vector changes. */
static void
test_threads(void)
{
	g_autofree gchar *sent = NULL;
	g_autofree gchar *ran = NULL;
	g_auto(GStrv) lines = NULL;
	AxisTestWorker *w;
	Fixture *fx;

	SKIP_UNLESS_READY();
	fx = fixture_new();
	sent = add_convert(fx, 8201, AXIS_ENCODER_SOFTWARE);
	w = start_worker(fx, FALSE, "ffmpeg_threads = 3\ndecode_on_gpu = true\n");
	wait_log(w, "ffmpeg_threads=3 decode_on_gpu=true");
	wait_log(w, "job 8201: reported");
	g_assert_cmpuint(fx->d.completes, ==, 1);
	lines = commands(fx);
	g_assert_cmpuint(g_strv_length(lines), ==, 1);
	ran = vector_of(fx, lines[0]);
	g_assert_nonnull(strstr(ran, "-progress pipe:1 -filter_threads 3 -threads 3 -protocol_whitelist fd "));
	g_assert_nonnull(strstr(ran, ":pools=3:log-level=error -a53cc:0 1 "));
	/* x265 on the processor: the GPU is not asked to decode. */
	g_assert_null(strstr(ran, "-hwaccel"));
	{
		g_autofree gchar *back = g_strdup(ran);

		cut(back, "-filter_threads 3 -threads 3 ");
		cut(back, "pools=3:");
		g_assert_cmpstr(back, ==, sent);
	}
	finish(w);
	fixture_free(fx);
}

/* Spec (worker-protocol, A worker's load limits: Decoding on the GPU): a
 * worker with decode_on_gpu given an NVENC conversion has the GPU decode,
 * and with ffmpeg_threads the threads come first. */
static void
test_gpu_decode(void)
{
	g_autofree gchar *sent = NULL;
	g_autofree gchar *ran = NULL;
	g_autofree gchar *made = NULL;
	g_auto(GStrv) lines = NULL;
	AxisTestWorker *w;
	Fixture *fx;

	SKIP_UNLESS_READY();
	fx = fixture_new();
	sent = add_convert(fx, 8301, AXIS_ENCODER_NVENC);
	w = start_worker(fx, TRUE, "ffmpeg_threads = 2\ndecode_on_gpu = yes\n");
	wait_log(w, "encoder_families=nvenc ffmpeg_threads=2 decode_on_gpu=true");
	wait_log(w, "job 8301: reported");
	g_assert_cmpuint(fx->d.completes, ==, 1);
	g_assert_cmpuint(fx->d.fails, ==, 0);
	lines = commands(fx);
	g_assert_cmpuint(g_strv_length(lines), ==, 1);
	ran = vector_of(fx, lines[0]);
	g_assert_nonnull(strstr(ran, "-progress pipe:1 -filter_threads 2 -threads 2 -hwaccel cuda -protocol_whitelist fd "));
	g_assert_nonnull(strstr(ran, " -c:0 hevc_nvenc "));
	made = output_text(fx, 8301);
	g_assert_cmpstr(made, ==, CONVERSION);
	g_assert_null(strstr(axis_test_worker_get_log(w), "converting again"));
	finish(w);
	fixture_free(fx);
}

/* Spec (worker-protocol, A worker's load limits: The GPU cannot decode the
 * file): the encoder that gave up while decoding on the GPU is run again
 * with the processor decoding, from the start, into the output emptied;
 * the conversion succeeds with what the second run made. */
static void
test_gpu_fallback(void)
{
	g_autofree gchar *sent = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *made = NULL;
	g_autofree gchar *size = g_strdup_printf("\"size\":%u", (guint)strlen(CONVERSION));
	g_auto(GStrv) lines = NULL;
	AxisTestWorker *w;
	Fixture *fx;

	SKIP_UNLESS_READY();
	fx = fixture_new();
	set_mode(fx, "gpu-fails");
	sent = add_convert(fx, 8401, AXIS_ENCODER_NVENC);
	w = start_worker(fx, TRUE, "decode_on_gpu = true\n");
	wait_log(w, "job 8401: reported");
	g_test_message("the worker's report: %s", fx->d.reports->str);
	g_assert_cmpuint(fx->d.completes, ==, 1);
	g_assert_cmpuint(fx->d.fails, ==, 0);
	g_assert_nonnull(strstr(fx->d.reports->str, size));
	lines = commands(fx);
	g_assert_cmpuint(g_strv_length(lines), ==, 2);
	first = vector_of(fx, lines[0]);
	second = vector_of(fx, lines[1]);
	g_assert_nonnull(strstr(first, "-progress pipe:1 -hwaccel cuda -protocol_whitelist fd "));
	/* The second is the daemon's vector itself: no threads were set. */
	g_assert_cmpstr(second, ==, sent);
	made = output_text(fx, 8401);
	g_assert_cmpstr(made, ==, CONVERSION);
	g_assert_nonnull(strstr(axis_test_worker_get_log(w), "job 8401: the encoder failed while decoding on the GPU: "
		"Device creation failed: a made-up error; converting again, decoding on the processor"));
	finish(w);
	fixture_free(fx);
}

/* Spec (worker-protocol, A worker's load limits: The processor cannot
 * either): when the second run fails too, the conversion fails as any
 * encoder failure does, saying what the second run said, and its output is
 * removed. */
static void
test_gpu_fallback_fails(void)
{
	g_autofree gchar *sent = NULL;
	g_auto(GStrv) lines = NULL;
	AxisTestWorker *w;
	Fixture *fx;

	SKIP_UNLESS_READY();
	fx = fixture_new();
	set_mode(fx, "fails");
	sent = add_convert(fx, 8501, AXIS_ENCODER_NVENC);
	w = start_worker(fx, TRUE, "decode_on_gpu = true\n");
	wait_log(w, "job 8501: failed");
	wait_log(w, "job 8501: reported");
	g_test_message("the worker's report: %s", fx->d.reports->str);
	g_assert_cmpuint(fx->d.completes, ==, 0);
	g_assert_cmpuint(fx->d.fails, ==, 1);
	g_assert_nonnull(strstr(fx->d.reports->str, "a made-up failure"));
	lines = commands(fx);
	g_assert_cmpuint(g_strv_length(lines), ==, 2);
	g_assert_nonnull(strstr(lines[0], " -hwaccel cuda "));
	g_assert_null(strstr(lines[1], "-hwaccel"));
	g_assert_true(area_empty(fx));
	finish(w);
	fixture_free(fx);
}

/* Spec (conversion-arguments, A machine's load options: Given with load
 * options): the daemon's vector never carries them; one that does is not a
 * vector Axis makes, and nothing runs. */
static void
test_given_load_options(void)
{
	g_autofree gchar *sent = NULL;
	g_auto(GStrv) lines = NULL;
	AxisTestWorker *w;
	Fixture *fx;

	SKIP_UNLESS_READY();
	fx = fixture_new();
	sent = add_convert(fx, 8701, AXIS_ENCODER_NVENC);
	{
		/* The job queued, its vector given -hwaccel cuda before the input. */
		gchar *json = g_queue_pop_tail(&fx->d.jobs);
		g_autofree gchar *before = g_strdup("\"-protocol_whitelist\",\"fd\",\"-format_whitelist\"");
		g_autofree gchar *after = g_strdup("\"-hwaccel\",\"cuda\",\"-protocol_whitelist\",\"fd\",\"-format_whitelist\"");
		g_auto(GStrv) parts = g_strsplit(json, before, 2);

		g_assert_cmpuint(g_strv_length(parts), ==, 2);
		g_queue_push_tail(&fx->d.jobs, g_strjoinv(after, parts));
		g_free(json);
	}
	w = start_worker(fx, TRUE, "decode_on_gpu = false\n");
	wait_log(w, "job 8701: failed");
	wait_log(w, "job 8701: reported");
	g_test_message("the worker's report: %s", fx->d.reports->str);
	g_assert_cmpuint(fx->d.fails, ==, 1);
	g_assert_nonnull(strstr(fx->d.reports->str, "the arguments are not ones Axis makes"));
	lines = commands(fx);
	g_assert_cmpuint(g_strv_length(lines), ==, 0);
	g_assert_true(area_empty(fx));
	finish(w);
	fixture_free(fx);
}

/* An encoder that crashes while decoding on the GPU is not run again: a
 * crash pauses the worker, as it does without the GPU decoding. */
static void
test_gpu_crash(void)
{
	g_autofree gchar *sent = NULL;
	g_auto(GStrv) lines = NULL;
	AxisTestWorker *w;
	Fixture *fx;

	SKIP_UNLESS_READY();
	fx = fixture_new();
	set_mode(fx, "gpu-crashes");
	sent = add_convert(fx, 8601, AXIS_ENCODER_NVENC);
	w = start_worker(fx, TRUE, "decode_on_gpu = true\n");
	wait_log(w, "job 8601: its encoder crashed");
	wait_log(w, "job 8601: reported");
	g_assert_cmpuint(fx->d.completes, ==, 0);
	g_assert_cmpuint(fx->d.fails, ==, 1);
	lines = commands(fx);
	g_assert_cmpuint(g_strv_length(lines), ==, 1);
	g_assert_null(strstr(axis_test_worker_get_log(w), "converting again"));
	g_assert_true(area_empty(fx));
	finish(w);
	fixture_free(fx);
}

int
main(int argc, char **argv)
{
	gint status;

	g_test_init(&argc, &argv, NULL);
	have_ffmpeg = axis_test_worker_seed_caps(FALSE) && seed_nvenc_caps();
	g_test_add_func("/worker/load/config", test_config);
	g_test_add_func("/worker/load/none", test_none);
	g_test_add_func("/worker/load/threads", test_threads);
	g_test_add_func("/worker/load/gpu-decode", test_gpu_decode);
	g_test_add_func("/worker/load/gpu-fallback", test_gpu_fallback);
	g_test_add_func("/worker/load/gpu-fallback-fails", test_gpu_fallback_fails);
	g_test_add_func("/worker/load/given-load-options", test_given_load_options);
	g_test_add_func("/worker/load/gpu-crash", test_gpu_crash);
	status = g_test_run();
	axis_test_worker_cleanup();
	return status;
}
