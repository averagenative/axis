/*
 * test-worker-builtin.c - this server's own worker (built-in-worker): a
 * conversion with no worker of a person; off by its setting and under
 * worker_only; nothing while conversion work is held, not even its
 * measurement; started again with a growing delay and a notice, and once
 * idle for a new disk; a pause that its restarts keep; a child that does
 * not register, or does not stop; a program that is missing; its token kept
 * from the command line, the environment, the logs, every other address
 * and every proxy; a worker of a person preferred; the worker's token from
 * a descriptor; the Workers page; the real axisd stopped during a job, and
 * killed
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The supervisor runs in this process against the worker API of
 * axis-test-worker.h, and starts the real axis-worker (AXIS_WORKER_PATH),
 * told to run software encoders only, its capability measurement seeded in
 * its state folder.  One case runs the real axisd.  The clip is generated
 * here with ffmpeg's own sources.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <signal.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "axis-test-analysis.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-storage.h"
#include "axis-test-worker.h"
#include "api/axis-worker-builtin.h"
#include "api/axis-worker-proto.h"
#include "api/axis-worker-store.h"
#include "core/axis-config.h"
#include "jobs/axis-job-lifecycle.h"
#include "library/axis-analysis.h"
#include "library/axis-library-kind.h"
#include "probe/axis-probe.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-estimator.h"
#include "transcode/axis-profile-store.h"
#include "web/axis-password.h"
#include "web/axis-web-conversions.h"

#ifndef AXISD_PATH
#error "AXISD_PATH must be defined by the build"
#endif

#define LONG_WAIT_MS 180000
#define UUID_A       "5e6f7a8b-9c0d-4e1f-8a2b-3c4d5e6f7a8b"
#define TOKEN_FORM   "(?<![A-Za-z0-9_-])[A-Za-z0-9_-]{43}(?![A-Za-z0-9_-])"

static gboolean have_ffmpeg;
static gchar *clips;

typedef struct
{
	AxisTestLibrary   *t;
	AxisSettings      *settings;
	AxisEstimator     *estimator;
	AxisProbe         *probe;
	AxisConversions   *conv;
	AxisTestDaemon    *d;
	AxisWorkerBuiltIn *b;
	gchar             *admin;
	gchar             *disk;
	gchar             *data;
	gchar             *name;
	gint64             worker;
	gint64             volume;
	gint64             movies;
	guint              n_movies;
} Fixture;

#define SKIP_UNLESS_READY(fx) do { \
	if (!have_ffmpeg) { g_test_skip("ffmpeg is not installed"); return; } \
	if ((fx)->t == NULL) return; \
} while (0)

/* ── Helpers ────────────────────────────────────────────────────── */

static gboolean
run_quietly(const gchar *const *argv)
{
	gint status = 0;

	if (!g_spawn_sync(NULL, (gchar **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
	                  G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &status, NULL))
		return FALSE;
	return g_spawn_check_wait_status(status, NULL);
}

/* Four seconds of a moving test picture and a tone, H.264 at a high rate. */
static gboolean
make_clip(const gchar *dir)
{
	g_autofree gchar *movie = g_build_filename(dir, "movie.mkv", NULL);
	const gchar *argv[] = {
		"ffmpeg", "-nostdin", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=24:duration=4",
		"-f", "lavfi", "-i", "sine=frequency=440:duration=4", "-vf",
		"setparams=field_mode=prog:color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv",
		"-c:v", "libx264", "-b:v", "4M", "-pix_fmt", "yuv420p", "-x264-params",
		"colorprim=bt709:transfer=bt709:colormatrix=bt709:range=tv", "-c:a", "aac", "-b:a", "96k",
		"-metadata:s:a:0", "language=eng", movie, NULL
	};

	return run_quietly(argv);
}

static void
copy_file(
	const gchar *from,
	const gchar *to
){
	g_autofree gchar *content = NULL;
	g_autofree gchar *dir = g_path_get_dirname(to);
	gsize length = 0;

	g_assert_true(g_file_get_contents(from, &content, &length, NULL));
	axis_test_storage_mkdir(dir);
	g_assert_true(g_file_set_contents(to, content, (gssize)length, NULL));
}

static void
private_mkdir(const gchar *path)
{
	g_assert_true(g_mkdir(path, 0700) == 0 || errno == EEXIST);
	g_assert_cmpint(g_chmod(path, 0700), ==, 0);
}

/* The capability measurement the tests' workers keep (axis-test-worker.h),
 * put in this server's own worker's state folder under @data, so that it
 * measures nothing when it starts. */
static void
seed_state(const gchar *data)
{
	g_autofree gchar *own = g_build_filename(data, AXIS_WORKER_BUILT_IN_DIR, NULL);
	g_autofree gchar *state = g_build_filename(own, "state", NULL);
	g_autoptr(GDir) dir = g_dir_open(axis_test_worker_state_dir(), 0, NULL);
	const gchar *entry;

	private_mkdir(data);
	private_mkdir(own);
	private_mkdir(state);
	g_assert_nonnull(dir);
	while ((entry = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *from = NULL;
		g_autofree gchar *to = NULL;

		if (!g_str_has_prefix(entry, "capabilities-"))
			continue;
		from = g_build_filename(axis_test_worker_state_dir(), entry, NULL);
		to = g_build_filename(state, entry, NULL);
		copy_file(from, to);
		g_assert_cmpint(g_chmod(to, 0600), ==, 0);
	}
}

static AxisCompatVerdict
verdict_safe(
	gpointer     data,
	gint64       root_id,
	const gchar *slug,
	gchar      **accepted
){
	*accepted = NULL;
	return AXIS_VERDICT_SAFE;
}

/* A worker registered: the pages, and this server's own worker. */
static void
on_registered(
	const gchar *worker,
	gpointer     user_data
){
	Fixture *fx = user_data;

	axis_web_workers_note_registered(fx->d->workers_ui, worker);
	if (fx->b != NULL)
		axis_worker_builtin_note_registered(fx->b, worker);
}

/* Conversion work resumed: this server's own worker looks again (as
 * axisd's on_conversions_resumed() has it). */
static void
on_resumed(gpointer user_data)
{
	Fixture *fx = user_data;

	if (fx->b != NULL)
		axis_worker_builtin_note_resumed(fx->b);
}

static void
set(
	Fixture     *fx,
	const gchar *key,
	const gchar *value
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_settings_set(fx->settings, key, value, &error));
	g_assert_no_error(error);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisConversionTuning tuning;
	AxisSampleTuning sample;
	AxisWorkerApiTiming timing;
	g_autofree gchar *scratch = NULL;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "this server's worker*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*the lease of worker*expired*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "conversions: *");
	if (!have_ffmpeg)
		return;
	fx->t = axis_test_library_new(12);
	if (fx->t == NULL)
		return;
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	fx->settings = axis_settings_new();
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_ESTIMATE_MODULE_ID, axis_estimator_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_ANALYSIS_MODULE_ID, axis_analysis_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_CONVERSION_MODULE_ID,
		axis_conversions_get_setting_table(), &error));
	g_assert_true(axis_settings_load(fx->settings, NULL, &error));
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE, "1MiB");
	set(fx, AXIS_CONVERSION_SETTING_MIN_FREE_PERCENT, "0");

	fx->estimator = axis_estimator_new(fx->t->pool, fx->t->storage, fx->settings);
	scratch = g_build_filename(fx->t->dir, "sample-scratch", NULL);
	axis_test_storage_mkdir(scratch);
	memset(&sample, 0, sizeof(sample));
	sample.scratch_parent = scratch;
	axis_estimator_set_sample_tuning(fx->estimator, &sample);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	g_assert_true(axis_profile_store_sync_builtins(fx->t->pool, NULL, &error));
	g_assert_no_error(error);
	fx->conv = axis_conversions_new(fx->t->pool, fx->settings, fx->t->storage, fx->probe, fx->estimator);
	axis_conversions_set_verdict(fx->conv, verdict_safe, fx);
	memset(&tuning, 0, sizeof(tuning));
	tuning.software_preset = "fast";
	tuning.threads = 2;
	tuning.tool_timeout_ms = 120000;
	tuning.similarity_points = 2;
	tuning.scan_wait_ms = 300;
	axis_conversions_set_tuning(fx->conv, &tuning);

	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume = axis_test_library_add_volume(fx->t, fx->disk, "Disk");
	fx->movies = axis_test_library_add_root(fx->t, fx->volume, fx->disk, "Movies", AXIS_MEDIA_MOVIES);

	memset(&timing, 0, sizeof(timing));
	timing.lease_ms = 60000;
	timing.heartbeat_ms = 500;
	timing.poll_ms = 200;
	timing.reap_ms = 50;
	fx->d = axis_test_daemon_new(fx->t->pool, fx->estimator, &timing, NULL);
	axis_worker_api_set_convert(fx->d->api, axis_web_conversions_worker_hooks(), fx->conv);
	axis_worker_api_set_registered(fx->d->api, on_registered, fx);
	axis_conversions_set_on_resume(fx->conv, on_resumed, fx);
	axis_web_workers_set_conversions(fx->d->workers_ui, fx->conv);
	fx->admin = axis_web_auth_open_test_session(fx->d->auth, "root", AXIS_USER_ROLE_ADMIN);

	/* This server's own worker's row, as axisd makes it. */
	g_assert_true(axis_worker_store_ensure_built_in(fx->t->pool, &fx->worker, &fx->name, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(fx->name, ==, AXIS_WORKER_BUILT_IN_NAME);
	axis_worker_api_set_built_in(fx->d->api, fx->worker);
	fx->data = g_build_filename(fx->t->dir, "data", NULL);
	seed_state(fx->data);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	if (fx->b != NULL) {
		axis_web_workers_set_built_in(fx->d->workers_ui, NULL);
		axis_conversions_set_this_server(fx->conv, NULL, NULL);
		axis_worker_builtin_free(fx->b);
		fx->b = NULL;
	}
	axis_test_daemon_free(fx->d);
	axis_conversions_unref(fx->conv);
	axis_probe_unref(fx->probe);
	axis_estimator_unref(fx->estimator);
	axis_settings_unref(fx->settings);
	g_free(fx->admin);
	g_free(fx->disk);
	g_free(fx->data);
	g_free(fx->name);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

/* What a case changes of builtin_new()'s options (0: as there). */
typedef struct
{
	guint backoff_first_ms;
	guint stop_wait_ms;
	guint register_wait_ms;
} Tweak;

/* This server's own worker for the fixture's daemon, held by its conversions'
 * hold and its API's leases: the real axis-worker unless @program, software
 * encoders only, quick back-off unless @tweak; @extra: further environment
 * entries ("NAME=value"), ended by NULL. */
static AxisWorkerBuiltIn *
builtin_new_full(
	Fixture            *fx,
	const gchar        *program,
	const gchar *const *extra,
	const Tweak        *tweak
){
	AxisWorkerBuiltInOptions options;
	GPtrArray *environ = g_ptr_array_new_with_free_func(g_free);
	const gchar *sanitizers[] = { "ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS", NULL };
	AxisWorkerBuiltIn *b;
	guint i;

	g_ptr_array_add(environ, g_strdup("AXIS_WORKER_ENCODER_FAMILIES=software"));
	for (i = 0; sanitizers[i] != NULL; i++) {
		if (g_getenv(sanitizers[i]) != NULL)
			g_ptr_array_add(environ, g_strdup_printf("%s=%s", sanitizers[i], g_getenv(sanitizers[i])));
	}
	for (i = 0; extra != NULL && extra[i] != NULL; i++)
		g_ptr_array_add(environ, g_strdup(extra[i]));
	g_ptr_array_add(environ, NULL);
	memset(&options, 0, sizeof(options));
	options.program = program != NULL ? program : AXIS_WORKER_PATH;
	options.url = fx->d->url;
	options.data_dir = fx->data;
	options.log_level = AXIS_LOG_LEVEL_INFO;
	options.environ = (const gchar *const *)environ->pdata;
	options.backoff_first_ms = tweak != NULL && tweak->backoff_first_ms != 0 ? tweak->backoff_first_ms : 200;
	options.backoff_cap_ms = MAX(800, options.backoff_first_ms);
	options.stop_wait_ms = tweak != NULL && tweak->stop_wait_ms != 0 ? tweak->stop_wait_ms : 20000;
	options.register_wait_ms = tweak != NULL ? tweak->register_wait_ms : 0;
	b = axis_worker_builtin_new(&options, fx->d->tokens, fx->worker, fx->name, fx->settings, fx->t->storage);
	g_ptr_array_unref(environ);
	axis_worker_builtin_set_conversions(b, fx->conv);
	axis_worker_builtin_set_api(b, fx->d->api);
	axis_web_workers_set_built_in(fx->d->workers_ui, b);
	axis_conversions_set_this_server(fx->conv, axis_worker_builtin_why_not, b);
	return b;
}

static AxisWorkerBuiltIn *
builtin_new(
	Fixture            *fx,
	const gchar        *program,
	const gchar *const *extra
){
	return builtin_new_full(fx, program, extra, NULL);
}

static AxisWorkerBuiltInState
state_of(Fixture *fx)
{
	AxisWorkerBuiltInStatus status;
	AxisWorkerBuiltInState state;

	memset(&status, 0, sizeof(status));
	axis_worker_builtin_get_status(fx->b, &status);
	state = status.state;
	axis_worker_builtin_status_clear(&status);
	return state;
}

static GPid
pid_of(Fixture *fx)
{
	AxisWorkerBuiltInStatus status;
	GPid pid;

	memset(&status, 0, sizeof(status));
	axis_worker_builtin_get_status(fx->b, &status);
	pid = status.pid;
	axis_worker_builtin_status_clear(&status);
	return pid;
}

typedef struct
{
	Fixture                *fx;
	AxisWorkerBuiltInState  state;
} StateWait;

static gboolean
in_state(gpointer data)
{
	StateWait *wait = data;

	return state_of(wait->fx) == wait->state;
}

static void
wait_state(
	Fixture                *fx,
	AxisWorkerBuiltInState  state,
	guint                   timeout_ms
){
	StateWait wait;

	wait.fx = fx;
	wait.state = state;
	if (!axis_test_pump_until(in_state, &wait, timeout_ms)) {
		AxisWorkerBuiltInStatus status;

		memset(&status, 0, sizeof(status));
		axis_worker_builtin_get_status(fx->b, &status);
		g_error("this server's worker did not reach state %d; it is %d: %s", state, status.state,
			status.sentence != NULL ? status.sentence : "?");
	}
}

static gchar *
status_text(Fixture *fx)
{
	AxisWorkerBuiltInStatus status;
	gchar *text;

	memset(&status, 0, sizeof(status));
	axis_worker_builtin_get_status(fx->b, &status);
	text = g_strdup_printf("%s | %s | %s", status.sentence != NULL ? status.sentence : "",
		status.why_not != NULL ? status.why_not : "", status.notice != NULL ? status.notice : "");
	axis_worker_builtin_status_clear(&status);
	return text;
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	if (haystack == NULL || strstr(haystack, needle) == NULL)
		g_error("expected to find '%s' in:\n%s", needle, haystack != NULL ? haystack : "(null)");
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	if (haystack != NULL && strstr(haystack, needle) != NULL)
		g_error("did not expect '%s' in:\n%s", needle, haystack);
}

static AxisTestReply
page_get(
	Fixture     *fx,
	const gchar *path
){
	return axis_test_web_request(fx->d->session, fx->d->port, "GET", path, fx->admin, NULL, NULL);
}

static AxisTestReply
page_post(
	Fixture     *fx,
	const gchar *path,
	const gchar *form
){
	AxisTestReply page = page_get(fx, "/workers");
	g_autofree gchar *csrf = axis_test_web_csrf_token(page.body);
	const gchar *extra[3];

	g_assert_nonnull(csrf);
	axis_test_reply_clear(&page);
	extra[0] = "X-CSRF-Token";
	extra[1] = csrf;
	extra[2] = NULL;
	return axis_test_web_request(fx->d->session, fx->d->port, "POST", path, fx->admin, extra, form);
}

/* A new movie file from the clip, scanned and probed. */
static gint64
add_movie(Fixture *fx)
{
	g_autofree gchar *from = g_build_filename(clips, "movie.mkv", NULL);
	g_autofree gchar *rel = NULL;
	g_autofree gchar *to = NULL;
	g_autoptr(GError) error = NULL;
	AxisProbeOutcome outcome = AXIS_PROBE_OUTCOME_NOTHING;
	guint number = ++fx->n_movies;
	gint64 id;

	rel = g_strdup_printf("Movie %u (2001)/Movie %u (2001).mkv", number, number);
	to = g_build_filename(fx->disk, "Movies", rel, NULL);
	copy_file(from, to);
	axis_scan_result_free(axis_test_library_scan_expect(fx->t, fx->movies, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	id = axis_test_scenario_file(fx->t, fx->movies, rel);
	g_assert_true(axis_probe_file(fx->probe, id, NULL, &outcome, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_PROBE_OUTCOME_STORED);
	return id;
}

static gint64
request_trial(
	Fixture *fx,
	gint64   file
){
	g_autoptr(GError) error = NULL;
	gint64 revision = axis_test_library_n(fx->t, "SELECT current_revision_id FROM conversion_profile"
		" WHERE slug = 'space_saver'");
	gint64 id = 0;

	if (!axis_conversions_request(fx->conv, file, revision, AXIS_CONVERSION_TRIAL, TRUE, "root", &id, &error))
		g_error("the request was refused: %s", error->message);
	return id;
}

/* The nice value of process @pid (its stat's 19th field). */
static gint
nice_of(GPid pid)
{
	g_autofree gchar *path = g_strdup_printf("/proc/%d/stat", (gint)pid);
	g_autofree gchar *text = NULL;
	g_auto(GStrv) fields = NULL;
	const gchar *after;

	g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
	after = strrchr(text, ')');
	g_assert_nonnull(after);
	/* After the name: state is field 3, nice field 19. */
	fields = g_strsplit(after + 2, " ", -1);
	g_assert_cmpuint(g_strv_length(fields), >, 16);
	return atoi(fields[16]);
}

/* The process group of @pid (its stat's 5th field). */
static gint
pgid_of(GPid pid)
{
	g_autofree gchar *path = g_strdup_printf("/proc/%d/stat", (gint)pid);
	g_autofree gchar *text = NULL;
	g_auto(GStrv) fields = NULL;
	const gchar *after;

	g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
	after = strrchr(text, ')');
	g_assert_nonnull(after);
	fields = g_strsplit(after + 2, " ", -1);
	g_assert_cmpuint(g_strv_length(fields), >, 3);
	return atoi(fields[2]);
}

/* The oom_score_adj of @pid. */
static gint
oom_adj_of(GPid pid)
{
	g_autofree gchar *path = g_strdup_printf("/proc/%d/oom_score_adj", (gint)pid);
	g_autofree gchar *text = NULL;

	g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
	return atoi(text);
}

/* The I/O priority class of @pid (3: idle). */
static gint
ioprio_class_of(GPid pid)
{
	glong prio = syscall(SYS_ioprio_get, 1 /* IOPRIO_WHO_PROCESS */, (gint)pid);

	g_assert_cmpint(prio, >=, 0);
	return (gint)(prio >> 13);
}

/* A worker program that stands for axis-worker: a shell script, @body after
 * its first line. */
static gchar *
fake_program(
	Fixture     *fx,
	const gchar *name,
	const gchar *body
){
	g_autofree gchar *path = g_build_filename(fx->t->dir, name, NULL);
	g_autofree gchar *script = g_strconcat("#!/bin/sh\n", body, NULL);

	g_assert_true(g_file_set_contents(path, script, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0700), ==, 0);
	return g_steal_pointer(&path);
}

/* ── A conversion with no worker of a person ────────────────────── */

/* Spec (worker-protocol): this server's own worker converts a trial when no
 * worker was attached; the daemon checks it as any worker's. */
static void
test_converts(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *threads = NULL;
	g_autofree gchar *by = NULL;
	gint64 file;
	gint64 id;
	GPid pid;

	SKIP_UNLESS_READY(fx);
	file = add_movie(fx);
	fx->b = builtin_new(fx, NULL, NULL);
	axis_worker_builtin_start(fx->b);
	wait_state(fx, AXIS_WORKER_BUILT_IN_RUNNING, LONG_WAIT_MS);
	pid = pid_of(fx);
	g_assert_cmpint(pid, >, 0);
	/* At the lowest priority, in a group of its own, first for the kernel
	 * when memory runs out, with about half the processors' threads. */
	g_assert_cmpint(nice_of(pid), ==, 19);
	g_assert_cmpint(ioprio_class_of(pid), ==, 3);
	g_assert_cmpint(pgid_of(pid), ==, pid);
	g_assert_cmpint(oom_adj_of(pid), ==, 1000);
	g_assert_cmpuint(axis_worker_builtin_default_threads(), >=, 1);
	g_assert_cmpuint(axis_worker_builtin_default_threads(), <=, MAX(1u, g_get_num_processors() / 2));
	threads = g_strdup_printf("*this server's worker: *ffmpeg_threads=%u *", axis_worker_builtin_default_threads());
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, threads), >=, 1);
	/* It proved the disk at the daemon's own path. */
	{
		g_autofree gchar *path = axis_test_library_q(fx->t, "SELECT path FROM worker_volume WHERE worker_id = %"
			G_GINT64_FORMAT, fx->worker);

		g_assert_cmpstr(path, ==, fx->disk);
	}

	id = request_trial(fx, file);
	{
		g_autofree gchar *sql = g_strdup_printf("SELECT state FROM conversion WHERE id = %" G_GINT64_FORMAT, id);

		if (!axis_test_wait_query(fx->t->db, sql, "verifying", LONG_WAIT_MS))
			g_error("the conversion was not encoded by this server's own worker");
	}
	{
		g_autoptr(GError) error = NULL;

		if (!axis_conversions_finish(fx->conv, id, NULL, &error))
			g_error("finishing failed: %s", error->message);
	}
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM conversion WHERE id = %" G_GINT64_FORMAT
		" AND state = 'done'", id), ==, 1);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM conversion_check WHERE conversion_id = %"
		G_GINT64_FORMAT " AND result = 'passed'", id), ==, AXIS_CONVERSION_N_CHECKS);
	by = axis_test_library_q(fx->t, "SELECT worker FROM conversion WHERE id = %" G_GINT64_FORMAT, id);
	g_assert_cmpstr(by, ==, AXIS_WORKER_BUILT_IN_NAME);

	/* Stopped: its job given back, the process gone, its token refused. */
	axis_worker_builtin_stop(fx->b);
	g_assert_false(axis_test_process_alive(pid));
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_OFF);
	g_assert_true(axis_worker_tokens_is_active(fx->d->tokens, fx->worker) == FALSE);
}

/* ── Off by the setting, and under worker_only ──────────────────── */

static gboolean
job_started_logged(gpointer data)
{
	return axis_test_log_count(G_LOG_LEVEL_MESSAGE, data) > 0;
}

typedef struct
{
	GPid parent;
	GPid found;
} ChildWait;

static gboolean
child_there(gpointer data)
{
	ChildWait *wait = data;

	wait->found = axis_test_find_child(wait->parent, "sleep");
	return wait->found != 0;
}

/* An ffmpeg that is the real one, but stands still (`sleep 600`, a child of
 * the worker called "sleep") while @flag exists. */
static gchar *
slow_ffmpeg(
	const gchar *dir,
	const gchar *flag
){
	g_autofree gchar *path = g_build_filename(dir, "slow-ffmpeg.sh", NULL);
	g_autofree gchar *script = g_strdup_printf(
		"#!/bin/sh\n"
		"for a in \"$@\"; do\n"
		"\tif [ \"$a\" = -version ]; then exec ffmpeg \"$@\"; fi\n"
		"done\n"
		"if [ -e '%s' ]; then exec sleep 600; fi\n"
		"exec ffmpeg \"$@\"\n", flag);

	g_assert_true(g_file_set_contents(path, script, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0700), ==, 0);
	return g_steal_pointer(&path);
}

/* Spec (worker-protocol): off by convert.on_this_server: nothing started;
 * turned on, it starts and registers; turned off during a job, the job is
 * given back unspent and the program exits. */
static void
test_off_by_setting(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *flag = NULL;
	g_autofree gchar *ffmpeg = NULL;
	g_autofree gchar *env_ffmpeg = NULL;
	g_autofree gchar *needle = NULL;
	g_autofree gchar *text = NULL;
	const gchar *extra[2];
	ChildWait wait;
	gint64 job = 0;
	GPid pid;

	SKIP_UNLESS_READY(fx);
	flag = g_build_filename(fx->t->dir, "stand-still", NULL);
	ffmpeg = slow_ffmpeg(fx->t->dir, flag);
	env_ffmpeg = g_strdup_printf("AXIS_WORKER_FFMPEG=%s", ffmpeg);
	extra[0] = env_ffmpeg;
	extra[1] = NULL;
	set(fx, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, "false");
	fx->b = builtin_new(fx, NULL, extra);
	axis_worker_builtin_start(fx->b);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_OFF);
	axis_test_pump_for(500);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_OFF);
	g_assert_cmpint(pid_of(fx), ==, 0);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM worker WHERE built_in AND registered_at IS NOT NULL"),
		==, 0);
	text = axis_conversions_this_server_why(fx->conv);
	assert_contains(text, "This server's own worker is off: the setting \"Convert on this server\" is off");

	/* On: it starts and registers. */
	set(fx, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, "true");
	wait_state(fx, AXIS_WORKER_BUILT_IN_RUNNING, LONG_WAIT_MS);
	g_clear_pointer(&text, g_free);
	text = axis_conversions_this_server_why(fx->conv);
	g_assert_null(text);

	/* A job running, its encoder standing still. */
	axis_test_storage_write(flag, "");
	g_assert_true(axis_worker_store_request_measure(fx->t->pool, fx->name, &job, NULL, &error));
	g_assert_no_error(error);
	needle = g_strdup_printf("*this server's worker: job %" G_GINT64_FORMAT " (worker.capabilities), attempt 1: "
		"started*", job);
	g_assert_true(axis_test_pump_until(job_started_logged, needle, LONG_WAIT_MS));
	pid = pid_of(fx);
	wait.parent = pid;
	wait.found = 0;
	g_assert_true(axis_test_pump_until(child_there, &wait, AXIS_TEST_WAIT_MS));

	/* Off: SIGTERM; the job given back unspent, the encoder gone. */
	set(fx, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, "false");
	wait_state(fx, AXIS_WORKER_BUILT_IN_OFF, AXIS_TEST_WAIT_MS * 3);
	g_assert_false(axis_test_process_alive(pid));
	g_assert_false(axis_test_process_alive(wait.found));
	{
		g_autofree gchar *state = axis_test_library_q(fx->t, "SELECT state || ' ' || attempts FROM job WHERE id = %"
			G_GINT64_FORMAT, job);

		g_assert_cmpstr(state, ==, "queued 0");
	}
	g_assert_false(axis_worker_tokens_is_active(fx->d->tokens, fx->worker));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*this server's worker: told to stop (\"Convert on this "
		"server\" is off)*"), ==, 1);
	(void)g_unlink(flag);
}

/* Spec (worker-protocol): never started while convert.checks_where is
 * worker_only, whatever convert.on_this_server says; started once it is
 * not; worker_only while a restart waits for its delay: none is made. */
static void
test_worker_only(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;
	Tweak tweak = { 2000, 0, 0 };
	GPid pid;

	SKIP_UNLESS_READY(fx);
	set(fx, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker_only");
	set(fx, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, "true");
	fx->b = builtin_new_full(fx, NULL, NULL, &tweak);
	axis_worker_builtin_start(fx->b);
	axis_test_pump_for(500);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY);
	g_assert_cmpint(pid_of(fx), ==, 0);
	text = status_text(fx);
	assert_contains(text, "this server does no heavy work");
	assert_contains(text, "Only on a worker");
	/* The Workers page says so. */
	{
		AxisTestReply page = page_get(fx, "/workers");

		g_assert_cmpuint(page.status, ==, 200);
		assert_contains(page.body, "this server runs no worker of its own");
		axis_test_reply_clear(&page);
	}

	set(fx, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "server");
	wait_state(fx, AXIS_WORKER_BUILT_IN_RUNNING, LONG_WAIT_MS);
	/* Killed, and waiting the 2 seconds before it is started again: then
	 * worker_only, and it is not started again at all. */
	pid = pid_of(fx);
	g_assert_cmpint(kill(pid, SIGKILL), ==, 0);
	wait_state(fx, AXIS_WORKER_BUILT_IN_WAITING, AXIS_TEST_WAIT_MS);
	set(fx, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker_only");
	wait_state(fx, AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY, 1000);
	axis_test_pump_for(2500);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY);
	g_assert_cmpint(pid_of(fx), ==, 0);
	/* Back to "server": started again. */
	set(fx, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "server");
	wait_state(fx, AXIS_WORKER_BUILT_IN_RUNNING, LONG_WAIT_MS);
	/* And back: stopped. */
	set(fx, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker_only");
	wait_state(fx, AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY, AXIS_TEST_WAIT_MS * 3);
	g_assert_cmpint(pid_of(fx), ==, 0);
}

/* ── Started again ──────────────────────────────────────────────── */

typedef struct
{
	Fixture *fx;
	GPid     not;
} NewPid;

static gboolean
running_again(gpointer data)
{
	NewPid *wait = data;
	GPid pid = pid_of(wait->fx);

	return pid != 0 && pid != wait->not && state_of(wait->fx) == AXIS_WORKER_BUILT_IN_RUNNING;
}

static gboolean
notice_due(gpointer data)
{
	Fixture *fx = data;
	AxisWorkerBuiltInStatus status;
	gboolean due;

	memset(&status, 0, sizeof(status));
	axis_worker_builtin_get_status(fx->b, &status);
	due = status.notice != NULL;
	axis_worker_builtin_status_clear(&status);
	return due;
}

static gint64
notice_since(Fixture *fx)
{
	AxisWorkerBuiltInStatus status;
	gint64 since;

	memset(&status, 0, sizeof(status));
	axis_worker_builtin_get_status(fx->b, &status);
	since = status.notice_since_s;
	axis_worker_builtin_status_clear(&status);
	return since;
}

/* Started again (not registered yet) with the notice still due: read
 * together, under the supervisor's lock. */
static gboolean
starting_with_notice(gpointer data)
{
	Fixture *fx = data;
	AxisWorkerBuiltInStatus status;
	gboolean both;

	memset(&status, 0, sizeof(status));
	axis_worker_builtin_get_status(fx->b, &status);
	both = status.state == AXIS_WORKER_BUILT_IN_STARTING && status.notice != NULL;
	axis_worker_builtin_status_clear(&status);
	return both;
}

/* Spec (worker-protocol): a program killed is started again after the
 * delay and registers; exits before a registration double the delay up to
 * its cap and raise the notice after three, which stays, with its time,
 * through the starts after them; a registration ends it. */
static void
test_restart_backoff(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *scratch = NULL;
	g_autofree gchar *text = NULL;
	NewPid wait;
	gint64 since;
	GPid first;

	SKIP_UNLESS_READY(fx);
	fx->b = builtin_new(fx, NULL, NULL);
	axis_worker_builtin_start(fx->b);
	wait_state(fx, AXIS_WORKER_BUILT_IN_RUNNING, LONG_WAIT_MS);
	first = pid_of(fx);

	/* Killed: started again after the first delay. */
	g_assert_cmpint(kill(first, SIGKILL), ==, 0);
	wait.fx = fx;
	wait.not = first;
	g_assert_true(axis_test_pump_until(running_again, &wait, LONG_WAIT_MS));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*this server's worker stopped by itself (killed by signal 9*"
		"started again in 200 ms*"), ==, 1);

	/* Its scratch folder taken away: it exits before it registers, again and
	 * again, each time later, and the notice comes after three. */
	scratch = g_build_filename(fx->data, AXIS_WORKER_BUILT_IN_DIR, "scratch", NULL);
	first = pid_of(fx);
	g_assert_cmpint(kill(first, SIGKILL), ==, 0);
	g_assert_cmpint(g_rmdir(scratch), ==, 0);
	axis_test_storage_write(scratch, "not a folder");
	g_assert_true(axis_test_pump_until(notice_due, fx, LONG_WAIT_MS));
	text = status_text(fx);
	assert_contains(text, "This server's own worker cannot run: it stopped 3 times in a row before it registered");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*started again in 400 ms*"), >=, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*started again in 800 ms*"), >=, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*started again in 1600 ms*"), ==, 0);
	/* Its own refusal, relayed. */
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*this server's worker: axis-worker: *scratch*"), >=, 1);
	/* The notice on the page Needs attention. */
	axis_test_web_read_attention(fx->d->web);
	{
		AxisTestReply page = page_get(fx, "/attention");

		g_assert_cmpuint(page.status, ==, 200);
		assert_contains(page.body, "This server&#39;s own worker cannot run");
		axis_test_reply_clear(&page);
	}
	/* Started again, before it registers: still due, since the same time. */
	since = notice_since(fx);
	g_assert_cmpint(since, >, 0);
	axis_test_pump_for(1200);
	g_assert_true(axis_test_pump_until(starting_with_notice, fx, LONG_WAIT_MS));
	g_assert_cmpint(notice_since(fx), ==, since);
	g_clear_pointer(&text, g_free);
	text = status_text(fx);
	assert_contains(text, "Axis started it again and waits for it to register");

	/* Put right: it registers at its next start, and the notice ends. */
	g_assert_cmpint(g_unlink(scratch), ==, 0);
	wait.not = first;
	g_assert_true(axis_test_pump_until(running_again, &wait, LONG_WAIT_MS));
	g_assert_false(notice_due(fx));
}

/* Spec (worker-protocol, attention): no axis-worker beside the program: the
 * daemon carries on, the notice and the Workers page say why; turned off,
 * the notice ends. */
static void
test_missing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *missing = NULL;
	g_autofree gchar *text = NULL;

	SKIP_UNLESS_READY(fx);
	missing = g_build_filename(fx->t->dir, "no-such-folder", "axis-worker", NULL);
	fx->b = builtin_new(fx, missing, NULL);
	axis_worker_builtin_start(fx->b);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_CANNOT_START);
	g_assert_cmpint(pid_of(fx), ==, 0);
	text = status_text(fx);
	assert_contains(text, "axis-worker is not installed beside axisd");
	g_assert_true(notice_due(fx));
	{
		AxisTestReply page = page_get(fx, "/workers");

		g_assert_cmpuint(page.status, ==, 200);
		assert_contains(page.body, "Cannot start");
		assert_contains(page.body, "axis-worker is not installed beside axisd");
		axis_test_reply_clear(&page);
	}
	axis_test_web_read_attention(fx->d->web);
	{
		AxisTestReply page = page_get(fx, "/attention");

		assert_contains(page.body, "This server&#39;s own worker cannot run: axis-worker is not installed");
		/* Never "not heard from". */
		assert_lacks(page.body, "has not been heard from");
		axis_test_reply_clear(&page);
	}
	/* A run waiting for a worker would say so. */
	g_clear_pointer(&text, g_free);
	text = axis_conversions_this_server_why(fx->conv);
	assert_contains(text, "This server's own worker cannot start: axis-worker is not installed beside axisd");

	set(fx, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, "false");
	wait_state(fx, AXIS_WORKER_BUILT_IN_OFF, AXIS_TEST_WAIT_MS);
	g_assert_false(notice_due(fx));
	axis_test_web_read_attention(fx->d->web);
	{
		AxisTestReply page = page_get(fx, "/attention");

		assert_lacks(page.body, "own worker cannot run");
		axis_test_reply_clear(&page);
	}
}

/* Spec (worker-protocol): the Workers page lists it first as "This
 * server", running, with no Revoke button; revoking it is refused. */
static void
test_page(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *revoke = NULL;
	g_autofree gchar *form = NULL;
	const gchar *mine;
	const gchar *garage;
	AxisTestReply page;
	gchar *token;

	SKIP_UNLESS_READY(fx);
	token = axis_test_daemon_add_worker(fx->d, "attic", NULL);
	axis_secret_free(token);
	fx->b = builtin_new(fx, NULL, NULL);
	axis_worker_builtin_start(fx->b);
	wait_state(fx, AXIS_WORKER_BUILT_IN_RUNNING, LONG_WAIT_MS);
	page = page_get(fx, "/workers");
	g_assert_cmpuint(page.status, ==, 200);
	axis_test_web_assert_tables(page.body);
	mine = strstr(page.body, AXIS_WORKER_BUILT_IN_LABEL);
	garage = strstr(page.body, "attic");
	g_assert_nonnull(mine);
	g_assert_nonnull(garage);
	g_assert_true(mine < garage);
	assert_contains(page.body, "On: Axis runs it on this server");
	assert_contains(page.body, "It cannot be revoked");
	revoke = g_strdup_printf("/workers/%s/revoke", fx->name);
	assert_lacks(page.body, revoke);
	assert_contains(page.body, "/workers/attic/revoke");
	axis_test_reply_clear(&page);

	/* Revoked by its route all the same: refused. */
	page = page_post(fx, revoke, "confirm=yes");
	g_assert_cmpuint(page.status, ==, 303);
	assert_contains(axis_test_reply_header(&page, "Location"), "done=built-in");
	axis_test_reply_clear(&page);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM worker WHERE built_in AND revoked_at IS NULL"), ==,
		1);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_RUNNING);
	form = g_strdup_printf("/workers?done=built-in");
	page = page_get(fx, form);
	assert_contains(page.body, "This server&#39;s own worker cannot be revoked");
	axis_test_reply_clear(&page);
}

/* ── Held, paused, a new disk, silent, deaf ─────────────────────── */

static gboolean
gone(gpointer data)
{
	return !axis_test_process_alive(GPOINTER_TO_INT(data));
}

/* No capability measurement kept in its state folder: its next start
 * measures. */
static void
forget_measurement(Fixture *fx)
{
	g_autofree gchar *state = g_build_filename(fx->data, AXIS_WORKER_BUILT_IN_DIR, "state", NULL);
	g_autoptr(GDir) dir = g_dir_open(state, 0, NULL);
	const gchar *entry;

	g_assert_nonnull(dir);
	while ((entry = g_dir_read_name(dir)) != NULL) {
		g_autofree gchar *path = g_build_filename(state, entry, NULL);

		if (g_str_has_prefix(entry, "capabilities-"))
			g_assert_cmpint(g_unlink(path), ==, 0);
	}
}

/* Spec (worker-protocol): while conversion work is held since the start, no
 * child runs, not even to measure its encoders (none is kept here); resumed,
 * it starts and measures; worker_only during that measurement stops it at
 * once, its ffmpeg with it, rather than after the measurement. */
static void
test_held(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *flag = NULL;
	g_autofree gchar *ffmpeg = NULL;
	g_autofree gchar *env_ffmpeg = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *why = NULL;
	const gchar *extra[2];
	gboolean was_held = FALSE;
	ChildWait wait;
	gint64 since;
	GPid pid;

	SKIP_UNLESS_READY(fx);
	flag = g_build_filename(fx->t->dir, "stand-still", NULL);
	ffmpeg = slow_ffmpeg(fx->t->dir, flag);
	env_ffmpeg = g_strdup_printf("AXIS_WORKER_FFMPEG=%s", ffmpeg);
	extra[0] = env_ffmpeg;
	extra[1] = NULL;
	forget_measurement(fx);
	axis_test_storage_write(flag, "");
	/* The daemon started with convert.wait_after_start on (the default). */
	axis_conversions_hold_after_start(fx->conv);
	g_assert_true(axis_conversions_is_held(fx->conv, NULL));
	fx->b = builtin_new(fx, NULL, extra);
	axis_worker_builtin_start(fx->b);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_HELD);
	axis_test_pump_for(1000);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_HELD);
	g_assert_cmpint(pid_of(fx), ==, 0);
	g_assert_false(notice_due(fx));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*this server's worker: started*"), ==, 0);
	text = status_text(fx);
	assert_contains(text, "conversion work is paused since Axis started");
	assert_contains(text, "not even the measurement of its encoders");
	why = axis_conversions_this_server_why(fx->conv);
	assert_contains(why, "waits until conversion work is resumed");
	{
		AxisTestReply page = page_get(fx, "/workers");

		g_assert_cmpuint(page.status, ==, 200);
		assert_contains(page.body, "Waiting");
		axis_test_reply_clear(&page);
	}

	/* Resumed by a person: started, and measuring (its ffmpeg stands still). */
	g_assert_true(axis_conversions_resume(fx->conv, "root", &was_held, &error));
	g_assert_no_error(error);
	g_assert_true(was_held);
	wait_state(fx, AXIS_WORKER_BUILT_IN_STARTING, AXIS_TEST_WAIT_MS);
	pid = pid_of(fx);
	wait.parent = pid;
	wait.found = 0;
	g_assert_true(axis_test_pump_until(child_there, &wait, LONG_WAIT_MS));
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_STARTING);

	/* worker_only: killed at once (it holds no job), its ffmpeg with it. */
	since = g_get_monotonic_time();
	set(fx, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "worker_only");
	wait_state(fx, AXIS_WORKER_BUILT_IN_OFF_WORKER_ONLY, AXIS_TEST_WAIT_MS);
	g_assert_cmpint((g_get_monotonic_time() - since) / 1000, <, 5000);
	g_assert_false(axis_test_process_alive(pid));
	g_assert_true(axis_test_pump_until(gone, GINT_TO_POINTER(wait.found), AXIS_TEST_WAIT_MS));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*this server's worker: told to stop (this server does no "
		"heavy work); killed at once, as it holds no job yet*"), ==, 1);
	(void)g_unlink(flag);
}

/* Spec (worker-protocol): paused after an encoder crash, this server's own
 * worker stays paused through a restart Axis makes by itself (here for a new
 * thread cap): it registers and takes nothing until a person resumes it. */
static void
test_paused_kept(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *resume = NULL;
	g_autofree gchar *sql = NULL;
	AxisTestReply page;
	NewPid wait;
	gint64 job = 0;
	GPid first;

	SKIP_UNLESS_READY(fx);
	fx->b = builtin_new(fx, NULL, NULL);
	axis_worker_builtin_start(fx->b);
	wait_state(fx, AXIS_WORKER_BUILT_IN_RUNNING, LONG_WAIT_MS);
	first = pid_of(fx);

	/* Paused, as the daemon records an encoder crash. */
	axis_test_db_exec(fx->t->db, "UPDATE worker SET paused_at = now(), paused_job = 4242,"
		" paused_reason = 'signal 11, SIGSEGV' WHERE built_in");
	/* A new thread cap: it holds no job, so it is started again at once, and
	 * registers. */
	set(fx, AXIS_CONVERSION_SETTING_ON_THIS_SERVER_THREADS, "1");
	wait.fx = fx;
	wait.not = first;
	g_assert_true(axis_test_pump_until(running_again, &wait, LONG_WAIT_MS));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*this server's worker: started again for the new thread "
		"cap (1)*"), ==, 1);
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT count(*) FROM worker WHERE built_in AND paused_at IS NOT NULL"
		" AND paused_job = 4242 AND registered_at > now() - interval '5 minutes'"), ==, 1);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*audit: worker this-server registered again and stays "
		"paused*"), >=, 1);

	/* It asks, and is given nothing. */
	g_assert_true(axis_worker_store_request_measure(fx->t->pool, fx->name, &job, NULL, &error));
	g_assert_no_error(error);
	axis_test_pump_for(1500);
	sql = g_strdup_printf("SELECT state || ' ' || attempts FROM job WHERE id = %" G_GINT64_FORMAT, job);
	{
		g_autofree gchar *state = axis_test_library_q(fx->t, "%s", sql);

		g_assert_cmpstr(state, ==, "queued 0");
	}
	page = page_get(fx, "/workers");
	assert_contains(page.body, "Paused");
	assert_contains(page.body, "which Axis&#39;s own restarts of it do not do");
	axis_test_reply_clear(&page);

	/* Resumed by a person: it takes the job. */
	resume = g_strdup_printf("/workers/%s/resume", fx->name);
	page = page_post(fx, resume, "x=1");
	g_assert_cmpuint(page.status, ==, 303);
	axis_test_reply_clear(&page);
	g_clear_pointer(&sql, g_free);
	sql = g_strdup_printf("SELECT state <> 'queued' FROM job WHERE id = %" G_GINT64_FORMAT, job);
	if (!axis_test_wait_query(fx->t->db, sql, "t", LONG_WAIT_MS))
		g_error("the resumed worker did not take the job");
}

/* A stand-in for ffmpeg that waits while @flag exists (a shell, its child
 * "sleep" a moment at a time), then is the real one. */
static gchar *
waiting_ffmpeg(
	const gchar *dir,
	const gchar *flag
){
	g_autofree gchar *path = g_build_filename(dir, "waiting-ffmpeg.sh", NULL);
	g_autofree gchar *script = g_strdup_printf(
		"#!/bin/sh\n"
		"for a in \"$@\"; do\n"
		"\tif [ \"$a\" = -version ]; then exec ffmpeg \"$@\"; fi\n"
		"done\n"
		"while [ -e '%s' ]; do sleep 0.1; done\n"
		"exec ffmpeg \"$@\"\n", flag);

	g_assert_true(g_file_set_contents(path, script, -1, NULL));
	g_assert_cmpint(g_chmod(path, 0700), ==, 0);
	return g_steal_pointer(&path);
}

static gboolean
sentence_says(gpointer data)
{
	gpointer *pair = data;
	g_autofree gchar *text = status_text(pair[0]);

	return strstr(text, pair[1]) != NULL;
}

/* Spec (worker-protocol): a disk added while the child holds a job (here a
 * measurement, standing still) does not throw the job away: it takes no new
 * one, and is started again with the disk once the job ends. */
static void
test_disk_added(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *flag = NULL;
	g_autofree gchar *ffmpeg = NULL;
	g_autofree gchar *env_ffmpeg = NULL;
	g_autofree gchar *needle = NULL;
	g_autofree gchar *disk = NULL;
	g_autofree gchar *sql = NULL;
	const gchar *extra[2];
	gpointer says[2];
	NewPid wait;
	gint64 job = 0;
	GPid first;

	SKIP_UNLESS_READY(fx);
	flag = g_build_filename(fx->t->dir, "wait-a-moment", NULL);
	ffmpeg = waiting_ffmpeg(fx->t->dir, flag);
	env_ffmpeg = g_strdup_printf("AXIS_WORKER_FFMPEG=%s", ffmpeg);
	extra[0] = env_ffmpeg;
	extra[1] = NULL;
	fx->b = builtin_new(fx, NULL, extra);
	axis_worker_builtin_start(fx->b);
	wait_state(fx, AXIS_WORKER_BUILT_IN_RUNNING, LONG_WAIT_MS);
	first = pid_of(fx);

	/* A job running, its encoder waiting. */
	axis_test_storage_write(flag, "");
	g_assert_true(axis_worker_store_request_measure(fx->t->pool, fx->name, &job, NULL, &error));
	g_assert_no_error(error);
	needle = g_strdup_printf("*this server's worker: job %" G_GINT64_FORMAT " (worker.capabilities), attempt 1: "
		"started*", job);
	g_assert_true(axis_test_pump_until(job_started_logged, needle, LONG_WAIT_MS));

	/* A disk added: not started again while the job runs. */
	disk = axis_test_library_disk(fx->t, "disk2");
	(void)axis_test_library_add_volume_beside(fx->t, disk, "Second disk");
	says[0] = fx;
	says[1] = "started again for the new list of disks once the job it holds ends";
	g_assert_true(axis_test_pump_until(sentence_says, says, AXIS_TEST_WAIT_MS));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*this server's worker: to be started again for the new "
		"list of disks once the job it holds ends*"), ==, 1);
	{
		AxisTestReply page = page_get(fx, "/workers");

		assert_contains(page.body, "started again for the new list of disks once the job it holds ends");
		axis_test_reply_clear(&page);
	}
	axis_test_pump_for(1500);
	g_assert_cmpint(pid_of(fx), ==, first);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_RUNNING);
	sql = g_strdup_printf("SELECT state || ' ' || attempts FROM job WHERE id = %" G_GINT64_FORMAT, job);
	{
		g_autofree gchar *state = axis_test_library_q(fx->t, "%s", sql);

		g_assert_cmpstr(state, ==, "running 1");
	}

	/* The job ends, once: then it is started again, with the disk. */
	g_assert_cmpint(g_unlink(flag), ==, 0);
	if (!axis_test_wait_query(fx->t->db, sql, "succeeded 1", LONG_WAIT_MS))
		g_error("the measurement did not finish");
	wait.fx = fx;
	wait.not = first;
	g_assert_true(axis_test_pump_until(running_again, &wait, LONG_WAIT_MS));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*this server's worker: started again for the new list "
		"of disks*"), ==, 1);
	{
		g_autofree gchar *count = g_strdup_printf("SELECT count(*) FROM worker_volume WHERE worker_id = %"
			G_GINT64_FORMAT, fx->worker);

		if (!axis_test_wait_query(fx->t->db, count, "2", AXIS_TEST_WAIT_MS))
			g_error("the second disk was not proved");
	}
}

/* Spec (worker-protocol, attention): a child that runs and does not
 * register raises the notice, naming the address it should reach; turned
 * off, it is killed at once (it holds no job). */
static void
test_register_overdue(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *program = NULL;
	g_autofree gchar *text = NULL;
	Tweak tweak = { 0, 0, 300 };
	gint64 since;
	GPid pid;

	SKIP_UNLESS_READY(fx);
	program = fake_program(fx, "silent-worker", "exec sleep 600\n");
	fx->b = builtin_new_full(fx, program, NULL, &tweak);
	axis_worker_builtin_start(fx->b);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_STARTING);
	g_assert_false(notice_due(fx));
	g_assert_true(axis_test_pump_until(notice_due, fx, AXIS_TEST_WAIT_MS));
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_STARTING);
	text = status_text(fx);
	assert_contains(text, "has not registered 1 second after Axis started it");
	assert_contains(text, fx->d->url);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*this server's worker has not registered*"), ==, 1);
	axis_test_web_read_attention(fx->d->web);
	{
		AxisTestReply page = page_get(fx, "/attention");

		assert_contains(page.body, "This server&#39;s own worker has not registered");
		axis_test_reply_clear(&page);
	}

	pid = pid_of(fx);
	since = g_get_monotonic_time();
	set(fx, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, "false");
	wait_state(fx, AXIS_WORKER_BUILT_IN_OFF, AXIS_TEST_WAIT_MS);
	g_assert_cmpint((g_get_monotonic_time() - since) / 1000, <, 3000);
	g_assert_false(axis_test_process_alive(pid));
	g_assert_false(notice_due(fx));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*told to stop (\"Convert on this server\" is off); "
		"killed at once, as it holds no job yet*"), ==, 1);
}

static gboolean
comm_is(gpointer data)
{
	gpointer *pair = data;
	g_autofree gchar *path = g_strdup_printf("/proc/%d/comm", GPOINTER_TO_INT(pair[0]));
	g_autofree gchar *comm = NULL;

	return g_file_get_contents(path, &comm, NULL, NULL) && strcmp(g_strstrip(comm), pair[1]) == 0;
}

/* Spec (worker-protocol): a child that does not stop within the stop's
 * wait is killed. */
static void
test_kill_after_wait(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *program = NULL;
	Tweak tweak = { 0, 500, 0 };
	gpointer pair[2];
	gint64 since;
	gint64 took_ms;
	GPid pid;

	SKIP_UNLESS_READY(fx);
	/* SIGTERM ignored, in the shell and in what it becomes. */
	program = fake_program(fx, "deaf-worker", "trap '' TERM\nexec sleep 600\n");
	fx->b = builtin_new_full(fx, program, NULL, &tweak);
	axis_worker_builtin_start(fx->b);
	pid = pid_of(fx);
	g_assert_cmpint(pid, >, 0);
	pair[0] = GINT_TO_POINTER(pid);
	pair[1] = "sleep";
	g_assert_true(axis_test_pump_until(comm_is, pair, AXIS_TEST_WAIT_MS));
	/* As if it had registered: it may hold a job, so it is asked to stop
	 * (SIGTERM), not killed at once. */
	axis_worker_builtin_note_registered(fx->b, fx->name);
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_RUNNING);

	since = g_get_monotonic_time();
	axis_worker_builtin_stop(fx->b);
	took_ms = (g_get_monotonic_time() - since) / 1000;
	g_assert_cmpint(took_ms, >=, 500);
	g_assert_cmpint(took_ms, <, 5500);
	g_assert_false(axis_test_process_alive(pid));
	g_assert_cmpint(state_of(fx), ==, AXIS_WORKER_BUILT_IN_OFF);
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*this server's worker did not stop within 500 ms: "
		"killed*"), ==, 1);
}

/* The thread cap's default: the tightest cpu.max on the way up from the
 * process's cgroup. */
static void
test_cgroup_cpus(void)
{
	g_autofree gchar *root = axis_test_storage_dir_new();
	g_autofree gchar *a = g_build_filename(root, "a", NULL);
	g_autofree gchar *b = g_build_filename(a, "b", NULL);
	g_autofree gchar *a_max = g_build_filename(a, "cpu.max", NULL);
	g_autofree gchar *b_max = g_build_filename(b, "cpu.max", NULL);
	g_autofree gchar *root_max = g_build_filename(root, "cpu.max", NULL);

	axis_test_storage_mkdir(b);
	g_assert_cmpfloat(axis_worker_builtin_cgroup_cpus(root, "0::/a/b\n"), ==, 0);
	axis_test_storage_write(b_max, "max 100000\n");
	g_assert_cmpfloat(axis_worker_builtin_cgroup_cpus(root, "0::/a/b\n"), ==, 0);
	axis_test_storage_write(a_max, "300000 100000\n");
	g_assert_cmpfloat(axis_worker_builtin_cgroup_cpus(root, "0::/a/b\n"), ==, 3.0);
	axis_test_storage_write(b_max, "150000 100000\n");
	g_assert_cmpfloat(axis_worker_builtin_cgroup_cpus(root, "12:cpu:/x\n0::/a/b\n"), ==, 1.5);
	/* A container's namespace: its own root. */
	axis_test_storage_write(root_max, "200000 100000\n");
	g_assert_cmpfloat(axis_worker_builtin_cgroup_cpus(root, "0::/\n"), ==, 2.0);
	/* cgroup v1 only, or nothing: none. */
	g_assert_cmpfloat(axis_worker_builtin_cgroup_cpus(root, "4:cpu,cpuacct:/a\n"), ==, 0);
	g_assert_cmpfloat(axis_worker_builtin_cgroup_cpus(root, NULL), ==, 0);
	g_assert_cmpfloat(axis_worker_builtin_cgroup_cpus(root, "0::/../x\n"), ==, 0);
	axis_test_storage_dir_free(g_steal_pointer(&root));
}

/* ── The API: loopback only, no DVD title, the preference ───────── */

typedef struct
{
	AxisTestDb     *db;
	AxisDbPool     *pool;
	AxisTestDaemon *d;
	gchar          *token;
	gint64          worker;
} ApiFixture;

static void
api_setup(ApiFixture *fx, gconstpointer data)
{
	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "worker API: a request from * carried the token of this server's own*");
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->pool = axis_test_jobs_pool(fx->db, 8);
	fx->d = axis_test_daemon_new(fx->pool, NULL, NULL, "127.0.0.0/8, ::1");
	/* A worker whose token the test knows, made this server's own. */
	fx->token = axis_test_daemon_add_worker(fx->d, "this-server", &fx->worker);
	axis_test_db_exec(fx->db, "UPDATE worker SET built_in = true WHERE name = 'this-server'");
	axis_worker_api_set_built_in(fx->d->api, fx->worker);
	axis_test_db_exec(fx->db, "INSERT INTO volume (uuid, name, path, mount_root, state, marker_created_at) VALUES"
		" ('" UUID_A "', 'Disk A', '/srv/a', false, 'online', now())");
}

static void
api_teardown(ApiFixture *fx, gconstpointer data)
{
	if (fx->db == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_test_daemon_free(fx->d);
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	axis_secret_free(fx->token);
	axis_test_log_reset();
}

/* Spec (worker-protocol): its token from an address that is not loopback
 * is refused, a trusted proxy's forwarded address included, and so is
 * anything a proxy on this machine forwards, trusted or not, whatever
 * address it names; it never takes the assembly of a DVD title. */
static void
test_loopback_only(ApiFixture *fx, gconstpointer data)
{
	const gchar *const forwarded[] = { "X-Forwarded-For", "192.0.2.7", NULL };
	const gchar *const forwarded_local[] = { "X-Forwarded-For", "127.0.0.1", NULL };
	const gchar *const forwarded_rfc[] = { "Forwarded", "for=127.0.0.1", NULL };
	const gchar *const volumes[] = { UUID_A, "/srv/a", NULL };
	const gchar *const kinds[] = { AXIS_WORKER_KIND_DISC, NULL };
	const gchar *const proved[] = { UUID_A, NULL };
	g_autofree gchar *body = axis_test_register_json(FALSE, volumes);
	g_autofree gchar *job = NULL;
	AxisWorkerClaim claim;
	AxisTestReply reply;

	if (fx->db == NULL)
		return;
	reply = axis_test_daemon_post(fx->d, "POST", "register", fx->token, NULL, body, forwarded);
	g_assert_cmpuint(reply.status, ==, 403);
	assert_contains(reply.body, "this server's own worker answers on this machine only");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*from 192.0.2.7 carried the token of this server's own*"),
		==, 1);
	{
		g_autofree gchar *registered = axis_test_db_query(fx->db, "SELECT coalesce(registered_at::text, 'never')"
			" FROM worker WHERE name = 'this-server'");

		g_assert_cmpstr(registered, ==, "never");
	}
	/* A trusted proxy on this machine forwarding a client of this machine,
	 * in either header: refused all the same. */
	reply = axis_test_daemon_post(fx->d, "POST", "register", fx->token, NULL, body, forwarded_local);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = axis_test_daemon_post(fx->d, "POST", "register", fx->token, NULL, body, forwarded_rfc);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*from 127.0.0.1 carried the token of this server's own "
		"worker through a proxy (a forwarding header)*"), ==, 2);

	/* A proxy on this machine that is not trusted (its forwarding header is
	 * not believed, so the client address is its own, loopback): refused. */
	{
		AxisTestDaemon *untrusting = axis_test_daemon_new(fx->pool, NULL, NULL, NULL);
		gchar *token;
		gint64 id = 0;

		token = axis_test_daemon_add_worker(untrusting, "proxied", &id);
		axis_worker_api_set_built_in(untrusting->api, id);
		reply = axis_test_daemon_post(untrusting, "POST", "register", token, NULL, body, forwarded);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
		g_assert_cmpint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*from 127.0.0.1 carried the token of this server's "
			"own worker through a proxy*"), ==, 3);
		/* Straight from this machine: accepted. */
		reply = axis_test_daemon_post(untrusting, "POST", "register", token, NULL, body, NULL);
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
		axis_secret_free(token);
		axis_test_daemon_free(untrusting);
	}

	/* From this machine: accepted. */
	reply = axis_test_daemon_post(fx->d, "POST", "register", fx->token, NULL, body, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);

	/* A DVD title waits: its claim of that kind alone takes nothing. */
	job = axis_test_db_query(fx->db, "INSERT INTO job (kind, queue, max_attempts, payload) VALUES"
		" ('" AXIS_WORKER_KIND_DISC "', '" AXIS_WORKER_QUEUE "', 2, '{}') RETURNING id::text");
	memset(&claim, 0, sizeof(claim));
	claim.kinds = (gchar **)kinds;
	claim.volumes = (gchar **)proved;
	{
		g_autofree gchar *json = axis_worker_claim_to_json(&claim);

		reply = axis_test_daemon_post(fx->d, "POST", "claim", fx->token, NULL, json, NULL);
	}
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "\"job\":{");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *sql = g_strdup_printf("SELECT state || coalesce(worker_id, '-') FROM job WHERE id = %s", job);
		g_autofree gchar *state = axis_test_db_query(fx->db, sql);
		g_autofree gchar *assembles = axis_test_db_query(fx->db, "SELECT count(*) FROM worker WHERE"
			" '" AXIS_WORKER_KIND_DISC "' = ANY (kinds)");

		g_assert_cmpstr(state, ==, "queued-");
		/* Nor is it written down as a worker that would: an import of a DVD
		 * does not wait for it. */
		g_assert_cmpstr(assembles, ==, "0");
	}
}

/* The claim of @worker (the built-in one when @defer_s), on the job queue
 * "remote", of the kind "review.remote", held jobs let go @floor_age_s ago
 * (-1: none): the job's id, or 0. */
static gint64
claim_as(
	ApiFixture  *fx,
	const gchar *worker,
	guint        defer_s,
	gint64       floor_age_s
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisJobClaim) claim = NULL;
	g_autofree gchar *holder = g_strconcat("worker:", worker, NULL);
	g_autofree gchar *machine = g_strconcat("worker-", worker, NULL);
	const gchar *const kinds[] = { "review.remote", NULL };
	AxisJobRemoteFilter filter;
	AxisDbConn *conn;
	gint64 id;

	memset(&filter, 0, sizeof(filter));
	filter.worker = worker;
	filter.machine = machine;
	filter.volumes_json = "[\"" UUID_A "\"]";
	filter.defer_s = defer_s;
	filter.defer_floor_age_s = floor_age_s;
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_job_claim_remote(conn, "remote", kinds, holder, &filter, 60000, &claim, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->pool, conn);
	id = claim != NULL ? claim->id : 0;
	return id;
}

/* One job of review.remote, the only one queued, needing the disk and
 * @requires_more (JSON members, or ""), ready since @ago seconds. */
static gint64
one_job(
	ApiFixture  *fx,
	const gchar *requires_more,
	guint        ago
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *id = NULL;

	axis_test_db_exec(fx->db, "DELETE FROM job");
	sql = g_strdup_printf("INSERT INTO job (kind, queue, max_attempts, run_at, payload) VALUES ('review.remote',"
		" 'remote', 3, now() - %u * interval '1 second', '{\"requires\": {\"volumes\": [\"" UUID_A "\"]%s}}')"
		" RETURNING id::text", ago, requires_more);
	id = axis_test_db_query(fx->db, sql);
	return g_ascii_strtoll(id, NULL, 10);
}

/* Spec (worker-protocol): a job that a connected worker of a person could
 * take waits 30 seconds for it before this server's own worker takes it;
 * one no such worker could take is taken at once. */
static void
test_preference(ApiFixture *fx, gconstpointer data)
{
	gint64 job;

	if (fx->db == NULL)
		return;
	/* The worker of a person: registered, heard from now, with the disk. */
	axis_test_db_exec(fx->db, "INSERT INTO worker (name, token_hash, created_by, registered_at, last_seen_at, max_jobs)"
		" VALUES ('garage', repeat('a', 64), 'test', now(), now(), 1);"
		" INSERT INTO worker_volume (worker_id, volume_id, path) SELECT w.id, v.id, '/mnt/a' FROM worker w, volume v"
		" WHERE w.name = 'garage' AND v.uuid = '" UUID_A "'");

	/* Fresh: passed over by this server's own worker, not by the other. */
	job = one_job(fx, "", 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, 0);
	g_assert_cmpint(claim_as(fx, "garage", 0, -1), ==, job);
	/* Ready for longer than the wait: taken. */
	job = one_job(fx, "", 31);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, job);
	/* Queued long ago but let go a moment ago (a resume, 0 seconds ago by the
	 * database's clock): passed over; let go a minute ago: taken. */
	job = one_job(fx, "", 3600);
	g_assert_cmpint(claim_as(fx, "this-server", 30, 0), ==, 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, 60), ==, job);

	/* No such worker to wait for: taken at once. */
	axis_test_db_exec(fx->db, "UPDATE worker SET paused_at = now(), paused_job = 1, paused_reason = 'crashed'"
		" WHERE name = 'garage'");
	job = one_job(fx, "", 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, job);
	axis_test_db_exec(fx->db, "UPDATE worker SET paused_at = NULL, paused_job = NULL, paused_reason = NULL,"
		" last_seen_at = now() - interval '2 minutes' WHERE name = 'garage'");
	job = one_job(fx, "", 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, job);
	axis_test_db_exec(fx->db, "UPDATE worker SET last_seen_at = now(), kinds = '{convert.encode}' WHERE name = 'garage'");
	job = one_job(fx, "", 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, job);
	axis_test_db_exec(fx->db, "UPDATE worker SET kinds = NULL WHERE name = 'garage'");
	job = one_job(fx, ", \"worker\": \"this-server\"", 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, job);
	/* A job for an encoder this server's own worker has and the other has
	 * not: taken at once; once the other has it usable too, it waits. */
	axis_test_db_exec(fx->db, "INSERT INTO encoder_tool (machine, tool_version, tool_digest, measured_at, aac,"
		" mov_text, subrip) VALUES ('worker-this-server', '8.1', repeat('b', 64), now(), true, true, true),"
		" ('worker-garage', '8.1', repeat('b', 64), now(), true, true, true);"
		" INSERT INTO encoder_capability (machine, encoder, usable, ten_bit, hdr10)"
		" VALUES ('worker-this-server', 'libx265', true, true, false)");
	job = one_job(fx, ", \"encoder\": \"libx265\"", 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, job);
	axis_test_db_exec(fx->db, "INSERT INTO encoder_capability (machine, encoder, usable, ten_bit, hdr10) VALUES"
		" ('worker-garage', 'libx265', true, true, false)");
	job = one_job(fx, ", \"encoder\": \"libx265\"", 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, 0);
	/* Without the disk there: taken at once. */
	axis_test_db_exec(fx->db, "DELETE FROM worker_volume WHERE worker_id = (SELECT id FROM worker WHERE name ="
		" 'garage')");
	job = one_job(fx, "", 0);
	g_assert_cmpint(claim_as(fx, "this-server", 30, -1), ==, job);

	/* Through the worker API: the deferral is this server's own worker's
	 * alone.  A worker of a person registered with the disk; a fresh sample
	 * measurement on it. */
	{
		const gchar *const volumes[] = { UUID_A, "/srv/a", NULL };
		const gchar *const proved[] = { UUID_A, NULL };
		g_autofree gchar *body = axis_test_register_json(FALSE, volumes);
		g_autofree gchar *claim = axis_test_claim_json(proved);
		g_autofree gchar *sql = NULL;
		g_autofree gchar *state = NULL;
		g_autofree gchar *id = NULL;
		AxisTestReply reply;
		gchar *attic;

		attic = axis_test_daemon_add_worker(fx->d, "attic", NULL);
		reply = axis_test_daemon_post(fx->d, "POST", "register", attic, NULL, body, NULL);
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
		reply = axis_test_daemon_post(fx->d, "POST", "register", fx->token, NULL, body, NULL);
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
		axis_test_db_exec(fx->db, "DELETE FROM job");
		id = axis_test_db_query(fx->db, "INSERT INTO job (kind, queue, max_attempts, payload) VALUES ('"
			AXIS_WORKER_KIND_SAMPLE "', '" AXIS_WORKER_QUEUE "', 3, '{\"requires\": {\"volumes\": [\"" UUID_A "\"]}}')"
			" RETURNING id::text");
		sql = g_strdup_printf("SELECT state || ' ' || attempts FROM job WHERE id = %s", id);
		/* This server's own: nothing, the job untouched. */
		reply = axis_test_daemon_post(fx->d, "POST", "claim", fx->token, NULL, claim, NULL);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_lacks(reply.body, "\"job\":{");
		axis_test_reply_clear(&reply);
		state = axis_test_db_query(fx->db, sql);
		g_assert_cmpstr(state, ==, "queued 0");
		/* The person's: taken (its payload is no real measurement and this
		 * daemon has no estimator, so it ends there, but it was claimed). */
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "worker API: job * cannot be described to worker attic*");
		reply = axis_test_daemon_post(fx->d, "POST", "claim", attic, NULL, claim, NULL);
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
		g_free(state);
		state = axis_test_db_query(fx->db, sql);
		g_assert_cmpstr(state, !=, "queued 0");
		axis_secret_free(attic);
	}
}

/* ── The worker's token from a descriptor ───────────────────────── */

/* axis-worker with @fd (or none, -1) as its descriptor 3 and @env (name and
 * value pairs), its standard error read to its end when @wait. */
static GSubprocess *
worker_with_fd(
	gint                fd,
	const gchar *const *env,
	GError            **error
){
	g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_PIPE |
		G_SUBPROCESS_FLAGS_STDOUT_SILENCE);
	gchar **names = g_listenv();
	const gchar *argv[2];
	guint i;

	for (i = 0; names[i] != NULL; i++) {
		if (g_str_has_prefix(names[i], "AXIS_"))
			g_subprocess_launcher_unsetenv(launcher, names[i]);
	}
	g_strfreev(names);
	g_subprocess_launcher_setenv(launcher, "AXIS_WORKER_ENCODER_FAMILIES", "software", TRUE);
	g_subprocess_launcher_setenv(launcher, "AXIS_WORKER_STATE", axis_test_worker_state_dir(), TRUE);
	for (i = 0; env != NULL && env[i] != NULL; i += 2)
		g_subprocess_launcher_setenv(launcher, env[i], env[i + 1], TRUE);
	if (fd >= 0)
		g_subprocess_launcher_take_fd(launcher, fd, 3);
	argv[0] = AXIS_WORKER_PATH;
	argv[1] = NULL;
	return g_subprocess_launcher_spawnv(launcher, argv, error);
}

/* Its refusal: it exits 1, saying @needle. */
static void
refused_with_fd(
	gint                fd,
	const gchar *const *env,
	const gchar        *needle
){
	g_autoptr(GError) error = NULL;
	g_autoptr(GSubprocess) worker = worker_with_fd(fd, env, &error);
	g_autofree gchar *err = NULL;

	g_assert_no_error(error);
	g_assert_true(g_subprocess_communicate_utf8(worker, NULL, NULL, NULL, &err, &error));
	g_assert_no_error(error);
	g_assert_true(g_subprocess_get_if_exited(worker));
	g_assert_cmpint(g_subprocess_get_exit_status(worker), ==, 1);
	assert_contains(err, needle);
}

/* A socket pair: the token written into one end, which is shut for
 * writing; the other end returned, to give the worker. */
static gint
token_socket(
	const gchar *token,
	gint        *ours
){
	gint pair[2];

	g_assert_cmpint(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair), ==, 0);
	g_assert_cmpint(write(pair[0], token, strlen(token)), ==, (gssize)strlen(token));
	g_assert_cmpint(shutdown(pair[0], SHUT_WR), ==, 0);
	*ours = pair[0];
	return pair[1];
}

static gboolean
subprocess_gone(gpointer data)
{
	return g_subprocess_get_identifier(data) == NULL;
}

static gboolean
peer_closed(gpointer data)
{
	struct pollfd p;

	p.fd = *(gint *)data;
	p.events = POLLIN;
	p.revents = 0;
	return poll(&p, 1, 0) == 1 && (p.revents & (POLLHUP | POLLIN)) != 0 && recv(p.fd, &p.events, 1, MSG_DONTWAIT) == 0;
}

/* Spec (worker-protocol): the worker reads its token from descriptor 3 and
 * closes it; given twice, or a descriptor that is not open or holds no
 * token, it refuses to start. */
static void
test_token_fd(ApiFixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GSubprocess) worker = NULL;
	g_autofree gchar *token_file = NULL;
	g_autofree gchar *dir = NULL;
	gint ours = -1;
	gint theirs;

	if (fx->db == NULL)
		return;
	dir = axis_test_storage_dir_new();
	token_file = g_build_filename(dir, "token", NULL);
	g_assert_true(g_file_set_contents(token_file, fx->token, -1, NULL));
	g_assert_cmpint(g_chmod(token_file, 0600), ==, 0);
	{
		const gchar *const env[] = { "AXIS_WORKER_URL", fx->d->url, "AXIS_WORKER_TOKEN_FD", "3",
			"AXIS_WORKER_TOKEN_FILE", token_file, NULL };

		theirs = token_socket(fx->token, &ours);
		refused_with_fd(theirs, env, "the token is given twice (AXIS_WORKER_TOKEN_FILE and AXIS_WORKER_TOKEN_FD)");
		close(ours);
	}
	{
		const gchar *const env[] = { "AXIS_WORKER_URL", fx->d->url, "AXIS_WORKER_TOKEN_FD", "7", NULL };

		refused_with_fd(-1, env, "AXIS_WORKER_TOKEN_FD names descriptor 7, which is not open");
	}
	{
		const gchar *const env[] = { "AXIS_WORKER_URL", fx->d->url, "AXIS_WORKER_TOKEN_FD", "3", NULL };

		theirs = token_socket("not a token", &ours);
		refused_with_fd(theirs, env, "the token (AXIS_WORKER_TOKEN_FD) is not in the form the daemon gives");
		close(ours);
	}

	/* Read and closed: it registers with it, and its end of the pair is
	 * closed in it. */
	{
		const gchar *const env[] = { "AXIS_WORKER_URL", fx->d->url, "AXIS_WORKER_TOKEN_FD", "3", NULL };

		theirs = token_socket(fx->token, &ours);
		worker = worker_with_fd(theirs, env, &error);
		g_assert_no_error(error);
	}
	g_assert_true(axis_test_wait_query(fx->db, "SELECT registered_at IS NOT NULL FROM worker WHERE name = 'this-server'",
		"t", LONG_WAIT_MS));
	g_assert_true(axis_test_pump_until(peer_closed, &ours, AXIS_TEST_WAIT_MS));
	close(ours);
	/* Stopped while the daemon in this process still answers it. */
	g_subprocess_send_signal(worker, SIGTERM);
	g_subprocess_wait_async(worker, NULL, NULL, NULL);
	g_assert_true(axis_test_pump_until(subprocess_gone, worker, LONG_WAIT_MS));
	g_assert_cmpint(g_subprocess_get_exit_status(worker), ==, 0);
	axis_test_storage_dir_free(g_steal_pointer(&dir));
}

/* ── The real axisd: the token nowhere ──────────────────────────── */

/* Every token-shaped word of @text, into @found. */
static void
collect_tokens(
	const gchar *text,
	gsize        length,
	GHashTable  *found
){
	g_autoptr(GRegex) regex = g_regex_new(TOKEN_FORM, G_REGEX_RAW, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;

	g_assert_nonnull(regex);
	if (text == NULL)
		return;
	g_regex_match_full(regex, text, (gssize)length, 0, 0, &match, NULL);
	while (g_match_info_matches(match)) {
		g_hash_table_add(found, g_match_info_fetch(match, 0));
		g_match_info_next(match, NULL);
	}
}

/* Every file under @dir, read for token-shaped words. */
static void
collect_tree(
	const gchar *dir,
	GHashTable  *found
){
	g_autoptr(GDir) d = g_dir_open(dir, 0, NULL);
	const gchar *entry;

	if (d == NULL)
		return;
	while ((entry = g_dir_read_name(d)) != NULL) {
		g_autofree gchar *path = g_build_filename(dir, entry, NULL);
		g_autofree gchar *content = NULL;
		gsize length = 0;

		if (g_file_test(path, G_FILE_TEST_IS_SYMLINK))
			continue;
		if (g_file_test(path, G_FILE_TEST_IS_DIR))
			collect_tree(path, found);
		else if (g_file_get_contents(path, &content, &length, NULL))
			collect_tokens(content, length, found);
	}
}

static guint
claim_status(
	SoupSession *session,
	const gchar *url,
	const gchar *token
){
	g_autofree gchar *address = g_strdup_printf("%s%sclaim", url, AXIS_WORKER_API_PREFIX);
	g_autofree gchar *bearer = g_strconcat("Bearer ", token, NULL);
	g_autofree gchar *body = axis_test_claim_json(NULL);
	g_autoptr(SoupMessage) message = soup_message_new("POST", address);
	g_autoptr(GBytes) bytes = g_bytes_new(body, strlen(body));
	g_autoptr(GBytes) answer = NULL;
	g_autoptr(GError) error = NULL;

	soup_message_headers_replace(soup_message_get_request_headers(message), "Authorization", bearer);
	soup_message_set_request_body_from_bytes(message, "application/json", bytes);
	answer = soup_session_send_and_read(session, message, NULL, &error);
	g_assert_no_error(error);
	return soup_message_get_status(message);
}

/* The real axisd, its own worker on, on a database migrated here with
 * conversion work not held after its start (so that its worker starts), its
 * data directory's state seeded; @extra: name and value pairs for its
 * environment.  Waits until its worker registered and returns its pid in
 * *@child. */
typedef struct
{
	AxisTestDb     *db;
	AxisDbPool     *pool;
	gchar          *dir;
	gchar          *data_dir;
	gchar          *port;
	gchar          *url;
	AxisTestWorker *axisd;
	GPid            child;
} RealDaemon;

static gboolean
real_daemon_start(
	RealDaemon         *rd,
	const gchar *const *extra
){
	g_autoptr(GPtrArray) env = g_ptr_array_new();
	g_autofree gchar *line = NULL;
	const gchar *argv[] = { AXISD_PATH, NULL };
	const gchar *started;
	guint i;

	memset(rd, 0, sizeof(*rd));
	rd->db = axis_test_db_new();
	if (rd->db == NULL)
		return FALSE;
	rd->pool = axis_test_jobs_pool(rd->db, 2);
	axis_test_db_exec(rd->db, "INSERT INTO setting (key, value) VALUES ('" AXIS_CONVERSION_SETTING_WAIT_AFTER_START
		"', 'false')");
	rd->dir = axis_test_storage_dir_new();
	rd->data_dir = g_build_filename(rd->dir, "data", NULL);
	seed_state(rd->data_dir);
	rd->port = g_strdup_printf("%u", (guint)axis_test_free_port());
	rd->url = g_strdup_printf("http://127.0.0.1:%s", rd->port);
	{
		const gchar *const base[] = {
			"AXIS_LISTEN_HOST", "0.0.0.0", "AXIS_LISTEN_PORT", rd->port, "AXIS_DATABASE_URL",
			axis_test_db_get_url(rd->db), "AXIS_DATA_DIR", rd->data_dir, "AXIS_CONVERT_ON_THIS_SERVER", "on",
			"AXIS_CORE_DUMPS", "1", "AXIS_WORKER_ENCODER_FAMILIES", "software", "AXIS_ADMIN_USERNAME", "root",
			"AXIS_ADMIN_PASSWORD", "made-up-password-for-tests", NULL
		};

		for (i = 0; base[i] != NULL; i++)
			g_ptr_array_add(env, (gpointer)base[i]);
	}
	for (i = 0; extra != NULL && extra[i] != NULL; i++)
		g_ptr_array_add(env, (gpointer)extra[i]);
	g_ptr_array_add(env, NULL);
	rd->axisd = axis_test_process_spawn(argv, (const gchar *const *)env->pdata);
	line = g_strdup_printf("listening on 0.0.0.0:%s", rd->port);
	if (!axis_test_worker_wait_log(rd->axisd, line, LONG_WAIT_MS) ||
	    !axis_test_worker_wait_log(rd->axisd, "audit: worker " AXIS_WORKER_BUILT_IN_NAME " registered from 127.0.0.1",
	                               LONG_WAIT_MS))
		g_error("axisd's own worker did not register; its log:\n%s", axis_test_worker_get_log(rd->axisd));
	started = strstr(axis_test_worker_get_log(rd->axisd), "this server's worker: started (process ");
	g_assert_nonnull(started);
	rd->child = (GPid)atoi(started + strlen("this server's worker: started (process "));
	g_assert_cmpint(rd->child, >, 0);
	g_assert_true(axis_test_process_alive(rd->child));
	return TRUE;
}

static void
real_daemon_free(RealDaemon *rd)
{
	axis_test_worker_free(rd->axisd);
	axis_db_pool_free(rd->pool);
	axis_test_db_free(rd->db);
	axis_test_storage_dir_free(g_steal_pointer(&rd->dir));
	g_free(rd->data_dir);
	g_free(rd->port);
	g_free(rd->url);
}

/* Spec (worker-protocol): the real axisd starts its own worker with the
 * token in a pipe: the child's command line is the program alone, its
 * environment holds no token and none of axisd's secrets, and no
 * token-shaped word of the child's command line or environment, of either
 * log, or of the data directory works as a worker's token; stopped, axisd
 * stops it first. */
static void
test_token_hidden(void)
{
	g_autoptr(SoupSession) session = NULL;
	g_autoptr(GHashTable) found = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree gchar *cmdline = NULL;
	g_autofree gchar *environ = NULL;
	g_autofree gchar *path = NULL;
	gsize cmdline_length = 0;
	gsize environ_length = 0;
	GHashTableIter iter;
	gpointer word;
	RealDaemon rd;
	GPid child;

	if (!have_ffmpeg) {
		g_test_skip("ffmpeg is not installed");
		return;
	}
	if (!real_daemon_start(&rd, NULL))
		return;
	child = rd.child;

	/* The command line: the program alone. */
	path = g_strdup_printf("/proc/%d/cmdline", (gint)child);
	g_assert_true(g_file_get_contents(path, &cmdline, &cmdline_length, NULL));
	g_assert_true(g_str_has_suffix(cmdline, "/axis-worker"));
	g_assert_cmpuint(cmdline_length, ==, strlen(cmdline) + 1);
	/* The environment: a descriptor's number, none of axisd's secrets. */
	g_free(path);
	path = g_strdup_printf("/proc/%d/environ", (gint)child);
	g_assert_true(g_file_get_contents(path, &environ, &environ_length, NULL));
	{
		g_autofree gchar *flat = g_memdup2(environ, environ_length + 1);
		gsize i;

		for (i = 0; i < environ_length; i++)
			if (flat[i] == '\0')
				flat[i] = '\n';
		assert_contains(flat, "AXIS_WORKER_TOKEN_FD=3\n");
		assert_lacks(flat, "AXIS_WORKER_TOKEN=");
		assert_lacks(flat, "AXIS_WORKER_TOKEN_FILE=");
		assert_lacks(flat, "AXIS_DATABASE_URL");
		assert_lacks(flat, "AXIS_ADMIN_PASSWORD");
		assert_lacks(flat, "made-up-password-for-tests");
		assert_contains(flat, "AXIS_WORKER_MAX_JOBS=1\n");
	}

	/* The search finds a token where there is one, and only a whole one. */
	{
		g_autoptr(GHashTable) sample = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		g_autofree gchar *token = axis_random_token();
		g_autofree gchar *text = g_strdup_printf("a=%s b=x%s c=%s\n", token, token, "abc");

		collect_tokens(text, strlen(text), sample);
		g_assert_cmpuint(g_hash_table_size(sample), ==, 1);
		g_assert_true(g_hash_table_contains(sample, token));
	}
	/* Every token-shaped word anywhere works as nothing. */
	collect_tokens(cmdline, cmdline_length, found);
	collect_tokens(environ, environ_length, found);
	collect_tokens(axis_test_worker_get_log(rd.axisd), strlen(axis_test_worker_get_log(rd.axisd)), found);
	collect_tree(rd.data_dir, found);
	session = soup_session_new_with_options("timeout", 10u, NULL);
	g_test_message("%u token-shaped words to try", g_hash_table_size(found));
	g_assert_cmpuint(g_hash_table_size(found), <, 8);
	g_hash_table_iter_init(&iter, found);
	while (g_hash_table_iter_next(&iter, &word, NULL))
		g_assert_cmpuint(claim_status(session, rd.url, word), ==, 401);

	/* Stopped: its worker first, and gone. */
	axis_test_worker_signal(rd.axisd, SIGTERM);
	g_assert_true(axis_test_worker_wait_exit(rd.axisd, LONG_WAIT_MS));
	g_assert_cmpint(axis_test_worker_get_status(rd.axisd), ==, 0);
	g_assert_false(axis_test_process_alive(child));
	assert_contains(axis_test_worker_get_log(rd.axisd), "this server's worker: told to stop (Axis stops)");
	real_daemon_free(&rd);
}

/* Spec (worker-protocol, deployment): the real axisd stopped while its own
 * worker holds a job: the worker gives it back unspent while the daemon
 * still answers it, and the whole stop fits the examples' 45 seconds; pages
 * are refused while it stops. */
static void
test_daemon_stops_mid_job(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *flag = NULL;
	g_autofree gchar *ffmpeg = NULL;
	g_autofree gchar *needle = NULL;
	g_autofree gchar *sql = NULL;
	g_autofree gchar *state = NULL;
	const gchar *extra[3];
	ChildWait wait;
	RealDaemon rd;
	gint64 job = 0;
	gint64 since;
	gint64 took_ms;

	if (!have_ffmpeg) {
		g_test_skip("ffmpeg is not installed");
		return;
	}
	flag = g_build_filename(clips, "stand-still-daemon", NULL);
	ffmpeg = slow_ffmpeg(clips, flag);
	extra[0] = "AXIS_WORKER_FFMPEG";
	extra[1] = ffmpeg;
	extra[2] = NULL;
	if (!real_daemon_start(&rd, extra))
		return;

	/* A job held by its own worker, its encoder standing still. */
	axis_test_storage_write(flag, "");
	g_assert_true(axis_worker_store_request_measure(rd.pool, AXIS_WORKER_BUILT_IN_NAME, &job, NULL, &error));
	g_assert_no_error(error);
	needle = g_strdup_printf("this server's worker: job %" G_GINT64_FORMAT " (worker.capabilities), attempt 1: started",
		job);
	if (!axis_test_worker_wait_log(rd.axisd, needle, LONG_WAIT_MS))
		g_error("its worker did not start the job; the log:\n%s", axis_test_worker_get_log(rd.axisd));
	wait.parent = rd.child;
	wait.found = 0;
	g_assert_true(axis_test_pump_until(child_there, &wait, AXIS_TEST_WAIT_MS));

	since = g_get_monotonic_time();
	axis_test_worker_signal(rd.axisd, SIGTERM);
	g_assert_true(axis_test_worker_wait_exit(rd.axisd, LONG_WAIT_MS));
	took_ms = (g_get_monotonic_time() - since) / 1000;
	g_test_message("axisd stopped in %" G_GINT64_FORMAT " ms", took_ms);
	g_assert_cmpint(axis_test_worker_get_status(rd.axisd), ==, 0);
	g_assert_cmpint(took_ms, <, 40000);
	/* Given back unspent: heard by the daemon before it stopped. */
	sql = g_strdup_printf("SELECT state || ' ' || attempts FROM job WHERE id = %" G_GINT64_FORMAT, job);
	state = axis_test_db_query(rd.db, sql);
	g_assert_cmpstr(state, ==, "queued 0");
	g_assert_false(axis_test_process_alive(rd.child));
	g_assert_true(axis_test_pump_until(gone, GINT_TO_POINTER(wait.found), AXIS_TEST_WAIT_MS));
	assert_contains(axis_test_worker_get_log(rd.axisd), "this server's worker: told to stop (Axis stops)");
	(void)g_unlink(flag);
	real_daemon_free(&rd);
}

/* Spec (worker-protocol): its own worker runs in a group of its own, first
 * for the kernel when memory runs out, and does not outlive axisd: axisd
 * killed (SIGKILL, no say), the worker gets its parent-death signal and
 * exits. */
static void
test_parent_death(void)
{
	RealDaemon rd;

	if (!have_ffmpeg) {
		g_test_skip("ffmpeg is not installed");
		return;
	}
	if (!real_daemon_start(&rd, NULL))
		return;
	g_assert_cmpint(pgid_of(rd.child), ==, rd.child);
	g_assert_cmpint(pgid_of(rd.child), !=, pgid_of(axis_test_worker_get_pid(rd.axisd)));
	g_assert_cmpint(oom_adj_of(rd.child), ==, 1000);
	g_assert_cmpint(oom_adj_of(axis_test_worker_get_pid(rd.axisd)), <, 1000);
	g_assert_cmpint(nice_of(rd.child), ==, 19);

	axis_test_worker_signal(rd.axisd, SIGKILL);
	g_assert_true(axis_test_worker_wait_exit(rd.axisd, LONG_WAIT_MS));
	if (!axis_test_pump_until(gone, GINT_TO_POINTER(rd.child), LONG_WAIT_MS))
		g_error("this server's worker outlived axisd");
	real_daemon_free(&rd);
}

/* ── The deployment gives it ────────────────────────────────────── */

/* Spec (settings): AXIS_CONVERT_ON_THIS_SERVER gives convert.on_this_server,
 * which the page then cannot change; a word that is not on or off stops
 * the start. */
static void
test_given(void)
{
	g_autoptr(AxisConfig) config = axis_config_new();
	g_autoptr(AxisSettings) settings = axis_settings_new();
	g_autoptr(GError) error = NULL;
	gchar *env_off[] = { "AXIS_CONVERT_ON_THIS_SERVER=off", NULL };
	gchar *env_bad[] = { "AXIS_CONVERT_ON_THIS_SERVER=maybe", NULL };
	const gchar *origin = NULL;
	g_autofree gchar *given = NULL;

	g_assert_null(axis_config_get_convert_on_this_server(config, &origin));
	g_assert_false(axis_config_apply_environment(config, env_bad, &error));
	assert_contains(error->message, "AXIS_CONVERT_ON_THIS_SERVER: 'maybe' is not on or off");
	g_clear_error(&error);
	g_assert_true(axis_config_apply_environment(config, env_off, &error));
	g_assert_no_error(error);
	g_assert_cmpstr(axis_config_get_convert_on_this_server(config, &origin), ==, "false");
	g_assert_cmpstr(origin, ==, "AXIS_CONVERT_ON_THIS_SERVER");

	g_assert_true(axis_settings_add_table(settings, AXIS_CONVERSION_MODULE_ID, axis_conversions_get_setting_table(),
		&error));
	g_assert_true(axis_settings_load(settings, NULL, &error));
	g_assert_true(axis_settings_get_boolean(settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER));
	g_assert_true(axis_settings_give(settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, "false", origin, &error));
	g_assert_no_error(error);
	g_assert_false(axis_settings_get_boolean(settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER));
	given = axis_settings_given_by(settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER);
	g_assert_cmpstr(given, ==, "AXIS_CONVERT_ON_THIS_SERVER");
	g_assert_false(axis_settings_set(settings, AXIS_CONVERSION_SETTING_ON_THIS_SERVER, "true", &error));
	g_assert_nonnull(error);
	assert_contains(error->message, "AXIS_CONVERT_ON_THIS_SERVER");
	g_clear_error(&error);
	/* Another setting that is no secret still cannot be given. */
	g_assert_false(axis_settings_give(settings, AXIS_CONVERSION_SETTING_CHECKS_WHERE, "server", "AXIS_X", &error));
	g_assert_nonnull(error);
}

/* ── The address ────────────────────────────────────────────────── */

static void
test_url(void)
{
	static const struct
	{
		const gchar *host;
		const gchar *url;
	} cases[] = {
		{ "0.0.0.0", "http://127.0.0.1:7800" },
		{ "127.0.0.1", "http://127.0.0.1:7800" },
		{ "127.0.0.5", "http://127.0.0.5:7800" },
		{ "::", "http://[::1]:7800" },
		{ "::1", "http://[::1]:7800" },
		{ "[::1]", "http://[::1]:7800" },
		{ "localhost", "http://localhost:7800" },
		{ "192.0.2.10", NULL },
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *problem = NULL;
		g_autofree gchar *url = axis_worker_builtin_url(cases[i].host, 7800, &problem);

		g_assert_cmpstr(url, ==, cases[i].url);
		if (url == NULL)
			assert_contains(problem, "listens on 192.0.2.10 only");
	}
}

int
main(int argc, char **argv)
{
	gint status;

	g_test_init(&argc, &argv, NULL);
	g_assert_true(axis_password_init());
	have_ffmpeg = axis_test_worker_seed_caps(FALSE);
	if (have_ffmpeg) {
		clips = axis_test_storage_dir_new();
		if (!make_clip(clips))
			g_error("the clip could not be made");
	}
#define ADD(name, func) g_test_add("/worker/builtin/" name, Fixture, NULL, fixture_setup, func, fixture_teardown)
#define ADD_API(name, func) g_test_add("/worker/builtin/" name, ApiFixture, NULL, api_setup, func, api_teardown)
	g_test_add_func("/worker/builtin/url", test_url);
	g_test_add_func("/worker/builtin/given", test_given);
	g_test_add_func("/worker/builtin/cgroup-cpus", test_cgroup_cpus);
	ADD("converts", test_converts);
	ADD("off-by-setting", test_off_by_setting);
	ADD("worker-only", test_worker_only);
	ADD("held", test_held);
	ADD("restart-backoff", test_restart_backoff);
	ADD("paused-kept", test_paused_kept);
	ADD("disk-added", test_disk_added);
	ADD("register-overdue", test_register_overdue);
	ADD("kill-after-wait", test_kill_after_wait);
	ADD("missing", test_missing);
	ADD("page", test_page);
	ADD_API("loopback-only", test_loopback_only);
	ADD_API("preference", test_preference);
	ADD_API("token-fd", test_token_fd);
	g_test_add_func("/worker/builtin/token-hidden", test_token_hidden);
	g_test_add_func("/worker/builtin/daemon-stops-mid-job", test_daemon_stops_mid_job);
	g_test_add_func("/worker/builtin/parent-death", test_parent_death);
	status = g_test_run();
	axis_test_worker_cleanup();
	if (clips != NULL)
		axis_test_storage_dir_free(clips);
	return status;
}
