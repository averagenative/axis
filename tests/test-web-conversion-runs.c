/*
 * test-web-conversion-runs.c - the conversion runs' pages: planning a run,
 * its review before it starts (the list a page at a time, what is not in it
 * and why, a series with its episodes), starting it (trials; replacing only
 * with a proven revision and the box ticked), where it is and why (the
 * polled block), pausing, resuming, cancelling, moving from trials to
 * replacing, taking files out, the limits, the dashboard's card, a
 * conversion's page naming its run; administrators only, with the CSRF
 * token; and every page at scale costing the same few statements
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The real shell and the storage, library, probe, workers and conversions
 * modules on an ephemeral loopback port, a real database and a scratch
 * disk; probe records and the worker written by SQL (as in
 * tests/test-conversion-runs.c), so no ffmpeg is needed and no encoder
 * runs.  With AXIS_TEST_RUN_PAGES set to a directory, the pages are saved
 * there (for screenshots).
 */

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>
#include <math.h>
#include <string.h>

#include "axis-test-analysis.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-savings.h"
#include "axis-test-storage.h"
#include "axis-test-web.h"
#include "api/axis-api.h"
#include "api/axis-api-tokens.h"
#include "api/axis-api-write.h"
#include "api/axis-worker-store.h"
#include "core/axis-module-state.h"
#include "core/axis-size.h"
#include "library/axis-library.h"
#include "probe/axis-probe.h"
#include "transcode/axis-conversion.h"
#include "transcode/axis-conversion-run.h"
#include "transcode/axis-convert-caps.h"
#include "transcode/axis-estimator.h"
#include "transcode/axis-profile-store.h"
#include "web/axis-password.h"
#include "web/axis-web-api-access.h"
#include "web/axis-secret.h"
#include "web/axis-session-store.h"
#include "web/axis-user-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-conversions.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-library.h"
#include "web/axis-web-probe.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-storage.h"
#include "web/axis-web-workers.h"

typedef struct
{
	AxisTestDb         *db;
	AxisDbPool         *pool;
	AxisSettings       *settings;
	AxisWebSettings    *web_settings;
	AxisStorage        *storage;
	AxisLibrary        *library;
	AxisProbe          *probe;
	AxisEstimator      *estimator;
	AxisConversions    *conv;
	AxisWorkerTokens   *tokens;
	AxisJobRegistry    *kinds;
	AxisWebStorage     *storage_ui;
	AxisWebLibrary     *library_ui;
	AxisWebProbe       *probe_ui;
	AxisWebWorkers     *workers_ui;
	AxisWebConversions *conversions_ui;
	AxisConversionRuns *runs;
	AxisModuleRegistry *registry;
	HtmxServer         *server;
	AxisWebAuth        *auth;
	AxisWeb            *web;
	AxisWebHub         *hub;
	SoupSession        *session;
	guint16             port;
	gchar              *admin;
	gchar              *viewer;
	gchar              *dir;
	AxisTestLibrary     view;
	gchar              *disk;
	gint64              volume;
	gint64              movies;
	gint64              tv;
	gint64              space_saver;
	GPtrArray          *strings;
} Fixture;

/* The test of a disk's card to save space (disk-space-view) asks for this: a
 * stand-in for the Space savings module, whose switch the card reads, on and
 * with no pages of its own. */
#define WITH_SAVINGS "savings"

static const AxisModuleInfo stand_in_savings = {
	.id = AXIS_ESTIMATE_MODULE_ID,
	.name = "Space savings"
};

static AxisCompatVerdict
always_safe(
	gpointer     data,
	gint64       root_id,
	const gchar *slug,
	gchar      **accepted
){
	return AXIS_VERDICT_SAFE;
}

static const gchar *
keep(
	Fixture *fx,
	gchar   *text
){
	if (text != NULL)
		g_ptr_array_add(fx->strings, text);
	return text;
}

#define N(fx, ...) axis_test_library_n(&(fx)->view, __VA_ARGS__)
#define Q(fx, ...) keep((fx), axis_test_library_q(&(fx)->view, __VA_ARGS__))

static void
sql(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
sql(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *statement = NULL;
	va_list args;

	va_start(args, format);
	statement = g_strdup_vprintf(format, args);
	va_end(args);
	if (!axis_db_pool_exec(fx->pool, statement, 0, NULL, NULL, &error))
		g_error("%s: %s", statement, error->message);
}

static void
add_worker(Fixture *fx)
{
	g_autoptr(AxisEncoderCapabilities) caps = axis_encoder_capabilities_new();
	g_autoptr(GError) error = NULL;
	g_autofree gchar *machine = axis_worker_machine("garage");
	const AxisConvertEncoder *table = axis_convert_encoders();
	AxisDbConn *conn;
	guint i;

	sql(fx, "INSERT INTO worker (name, token_hash, registered_at, last_seen_at, max_jobs, worker_version)"
		" VALUES ('garage', md5('a') || md5('b'), now(), now(), 1, '1.0')");
	sql(fx, "INSERT INTO worker_volume (worker_id, volume_id, path) SELECT id, %" G_GINT64_FORMAT ", '/media/disk1'"
		" FROM worker WHERE name = 'garage'", fx->volume);
	caps->tool_version = g_strdup("8.1.3");
	caps->tool_digest = g_strdup("0000000000000000000000000000000000000000000000000000000000000000");
	caps->aac = caps->mov_text = caps->subrip = TRUE;
	for (i = 0; i < AXIS_CONVERT_N_ENCODERS; i++) {
		gboolean soft = table[i].family == AXIS_ENCODER_SOFTWARE;

		axis_encoder_capabilities_set(caps, &table[i], soft, soft && table[i].ten_bit, soft && table[i].ten_bit,
			soft ? NULL : "not on this test's worker");
	}
	conn = axis_db_pool_acquire(fx->pool, &error);
	g_assert_nonnull(conn);
	g_assert_true(axis_convert_capabilities_store(conn, machine, caps, &error));
	axis_db_pool_release(fx->pool, conn);
	g_assert_no_error(error);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisLibraryTuning tuning;

	memset(fx, 0, sizeof(*fx));
	fx->strings = g_ptr_array_new_with_free_func(g_free);
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "conversions: *");
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->dir = axis_test_storage_dir_new();
	fx->pool = axis_test_jobs_pool(fx->db, 12);
	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->pool);
	fx->hub = axis_web_hub_new(NULL);
	fx->storage = axis_storage_new(fx->pool, fx->settings);
	fx->library = axis_library_new(fx->pool, fx->storage);
	memset(&tuning, 0, sizeof(tuning));
	tuning.racy_window_ns = 0;
	tuning.guard_interval_ms = 1;
	axis_library_set_tuning(fx->library, &tuning);
	fx->probe = axis_probe_new(fx->pool, fx->storage, fx->settings);
	fx->estimator = axis_estimator_new(fx->pool, fx->storage, fx->settings);
	fx->conv = axis_conversions_new(fx->pool, fx->settings, fx->storage, fx->probe, fx->estimator);
	axis_conversions_set_verdict(fx->conv, always_safe, NULL);

	fx->tokens = axis_worker_tokens_new();
	fx->kinds = axis_job_registry_new();
	g_assert_true(axis_worker_api_register_kinds(fx->kinds, NULL, &error));
	fx->storage_ui = axis_web_storage_new(fx->storage, fx->hub);
	fx->library_ui = axis_web_library_new(fx->library, fx->storage);
	fx->probe_ui = axis_web_probe_new(fx->probe, fx->storage);
	fx->workers_ui = axis_web_workers_new(fx->pool, fx->tokens, fx->estimator, 500);
	axis_web_workers_set_kinds(fx->workers_ui, fx->kinds);
	fx->conversions_ui = axis_web_conversions_new(fx->conv);
	fx->runs = axis_web_conversions_get_runs(fx->conversions_ui);

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_storage_get_module(), fx->storage_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_library_get_module(), fx->library_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_probe_get_module(), fx->probe_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_workers_get_module(), fx->workers_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_conversions_get_module(), fx->conversions_ui,
		&error));
	if (g_strcmp0(data, WITH_SAVINGS) == 0)
		g_assert_true(axis_module_registry_register(fx->registry, &stand_in_savings, NULL, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->pool, &error));
	g_assert_true(axis_storage_load(fx->storage, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);
	g_assert_true(axis_settings_set(fx->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_MIN_FREE, "1MiB", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_MIN_FREE_PERCENT, "0", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_PROVE_TRIALS, "20", &error));
	g_assert_true(axis_profile_store_sync_builtins(fx->pool, NULL, &error));
	g_assert_no_error(error);

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	axis_web_hub_install(fx->hub, fx->web, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 60, "idle-timeout", 60, NULL);

	fx->view.db = fx->db;
	fx->view.pool = fx->pool;
	fx->view.settings = fx->settings;
	fx->view.storage = fx->storage;
	fx->view.library = fx->library;
	fx->view.dir = fx->dir;
	fx->view.media = g_build_filename(fx->dir, "media", NULL);
	fx->view.stash = g_build_filename(fx->dir, "stash", NULL);
	axis_test_storage_mkdir(fx->view.media);
	axis_test_storage_mkdir(fx->view.stash);
	fx->disk = axis_test_library_disk(&fx->view, "disk1");
	fx->volume = axis_test_library_add_volume(&fx->view, fx->disk, "Disk one");
	fx->movies = axis_test_library_add_root(&fx->view, fx->volume, fx->disk, "Movies", AXIS_MEDIA_MOVIES);
	fx->tv = axis_test_library_add_root(&fx->view, fx->volume, fx->disk, "TV", AXIS_MEDIA_TV);
	fx->space_saver = N(fx, "SELECT current_revision_id FROM conversion_profile WHERE slug = 'space_saver'");
	add_worker(fx);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	g_ptr_array_unref(fx->strings);
	if (fx->db == NULL) {
		axis_test_log_reset();
		return;
	}
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_web_conversions_stop(fx->conversions_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_workers_stop(fx->workers_ui);
	axis_web_probe_stop(fx->probe_ui);
	axis_web_library_stop(fx->library_ui);
	axis_web_storage_stop(fx->storage_ui);
	axis_web_settings_stop(fx->web_settings);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	axis_web_hub_free(fx->hub);
	axis_web_conversions_free(fx->conversions_ui);
	axis_web_workers_free(fx->workers_ui);
	axis_web_probe_free(fx->probe_ui);
	axis_web_library_free(fx->library_ui);
	axis_web_storage_free(fx->storage_ui);
	axis_web_settings_free(fx->web_settings);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_job_registry_unref(fx->kinds);
	axis_worker_tokens_free(fx->tokens);
	axis_conversions_unref(fx->conv);
	axis_estimator_unref(fx->estimator);
	axis_probe_unref(fx->probe);
	axis_library_unref(fx->library);
	axis_storage_stop(fx->storage);
	axis_storage_unref(fx->storage);
	axis_settings_unref(fx->settings);
	axis_db_pool_free(fx->pool);
	axis_test_db_free(fx->db);
	axis_test_storage_dir_free(fx->dir);
	g_free(fx->view.media);
	g_free(fx->view.stash);
	g_free(fx->admin);
	g_free(fx->viewer);
	g_free(fx->disk);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->db != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static AxisTestReply
get_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
}

/* A form posted with the CSRF token of the Conversion runs page. */
static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path,
	const gchar *form
){
	AxisTestReply page = get_as(fx, fx->admin, "/conversions/runs");
	g_autofree gchar *csrf = axis_test_web_csrf_token(page.body);
	const gchar *extra[3];

	g_assert_nonnull(csrf);
	axis_test_reply_clear(&page);
	extra[0] = "X-CSRF-Token";
	extra[1] = csrf;
	extra[2] = NULL;
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, extra, form);
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = haystack != NULL ? axis_test_web_unbroken(haystack) : NULL;

	if (plain == NULL || strstr(plain, needle) == NULL)
		g_error("expected to find '%s' in:\n%s", needle, haystack != NULL ? haystack : "(null)");
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = axis_test_web_unbroken(haystack);

	if (strstr(plain, needle) != NULL)
		g_error("did not expect '%s' in:\n%s", needle, haystack);
}

static void
save(
	const gchar *name,
	const gchar *body
){
	const gchar *dir = g_getenv("AXIS_TEST_RUN_PAGES");
	g_autofree gchar *file = NULL;
	g_autofree gchar *path = NULL;

	if (dir == NULL || dir[0] == '\0')
		return;
	file = g_strconcat(name, ".html", NULL);
	path = g_build_filename(dir, file, NULL);
	g_assert_true(g_file_set_contents(path, body, -1, NULL));
}

/* A page of this module: 200, an intro, tables that declare their kind. */
static AxisTestReply
page(
	Fixture     *fx,
	const gchar *path,
	const gchar *name
){
	AxisTestReply reply = get_as(fx, fx->admin, path);

	if (reply.status != 200)
		g_error("%s: %u\n%s", path, reply.status, reply.body);
	assert_contains(reply.body, "page-intro");
	axis_test_web_assert_tables(reply.body);
	if (name != NULL)
		save(name, reply.body);
	return reply;
}

static void
expect_redirect(
	AxisTestReply *reply,
	const gchar   *location
){
	if (reply->status != 303)
		g_error("answered %u, not 303:\n%s", reply->status, reply->body);
	g_assert_cmpstr(axis_test_reply_header(reply, "Location"), ==, location);
	axis_test_reply_clear(reply);
}

static void
put_video(
	Fixture     *fx,
	gint64       root,
	const gchar *rel,
	gdouble      mbits,
	gint         season,
	gint         number
){
	AxisTestProbeStream streams[3];
	gint64 id;

	memset(streams, 0, sizeof(streams));
	streams[0].kind = "video";
	streams[0].codec = "h264";
	streams[0].bitrate = (gint64)(mbits * 1000000);
	streams[0].width = 1920;
	streams[0].height = 1080;
	streams[0].fps = 24.0;
	streams[0].hdr = "sdr";
	streams[0].field_order = "progressive";
	streams[1].kind = "audio";
	streams[1].codec = "aac";
	streams[1].bitrate = 128000;
	streams[1].channels = 2;
	streams[1].sample_rate = 48000;
	streams[1].lossless = "false";
	streams[1].language = "eng";
	axis_test_scenario_put(fx->disk, root == fx->tv ? "TV" : "Movies", rel, axis_test_savings_size(streams, 1.0));
	axis_scan_result_free(axis_test_library_scan_expect(&fx->view, root, AXIS_SCAN_COMPLETE, AXIS_SCAN_REASON_NONE));
	id = axis_test_scenario_file(&fx->view, root, rel);
	axis_test_savings_probe(&fx->view, id, "matroska,webm", 1.0, streams, "false");
	sql(fx, "UPDATE media_stream SET pixel_format = 'yuv420p' WHERE file_id = %" G_GINT64_FORMAT " AND kind = 'video'",
		id);
	if (season >= 0) {
		g_autofree gchar *show = g_strndup(rel, strcspn(rel, "/"));

		sql(fx, "INSERT INTO library_identity_file (file_id, identity_id, best, quality) SELECT %" G_GINT64_FORMAT ", id,"
			" false, 'webdl_1080p' FROM library_identity WHERE root_id = %" G_GINT64_FORMAT " AND rel_path = '%s'", id,
			fx->tv, show);
		sql(fx, "INSERT INTO library_identity_episode (file_id, position, season_number, number) VALUES (%"
			G_GINT64_FORMAT ", 0, %d, %d)", id, season, number);
	}
}

static void
series(
	Fixture     *fx,
	const gchar *title,
	gint         year
){
	sql(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id, detail_fetched_at, name_keys)"
		" VALUES ('series', '%s', %d, 'ended', 'fixture', 'test-%s', now(), lower(replace('%s', ' ', '')))", title, year,
		title, title);
	sql(fx, "INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, confidence, title_id,"
		" linked_how) SELECT %" G_GINT64_FORMAT ", library_path_hash('%s'), 'folder', '%s', 'linked', 'sure', id, 'auto'"
		" FROM meta_title WHERE provider_id = 'test-%s'", fx->tv, title, title, title);
}

static void
episode(
	Fixture     *fx,
	const gchar *show,
	gint         season,
	gint         number,
	gdouble      mbits
){
	g_autofree gchar *rel = g_strdup_printf("%s/Season %02d/%s - S%02dE%02d.mkv", show, season, show, season, number);

	put_video(fx, fx->tv, rel, mbits, season, number);
}

static void
movie(
	Fixture     *fx,
	const gchar *title,
	gdouble      mbits
){
	g_autofree gchar *rel = g_strdup_printf("%s/%s.mkv", title, title);

	put_video(fx, fx->movies, rel, mbits, -1, -1);
}

/* A run made through the page; its list made by the job's work. */
static gint64
plan(
	Fixture     *fx,
	const gchar *form
){
	g_autoptr(GError) error = NULL;
	AxisTestReply reply = post_as(fx, fx->admin, "/conversions/runs", form);
	const gchar *location;
	gint64 id;

	if (reply.status != 303)
		g_error("the run was answered %u:\n%s", reply.status, reply.body);
	location = axis_test_reply_header(&reply, "Location");
	g_assert_true(g_str_has_prefix(location, "/conversions/runs/"));
	g_assert_true(g_str_has_suffix(location, "?done=created"));
	id = g_ascii_strtoll(location + strlen("/conversions/runs/"), NULL, 10);
	axis_test_reply_clear(&reply);
	return id;
}

static void
list(
	Fixture *fx,
	gint64   run
){
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_conversion_runs_build_list(fx->runs, run, NULL, &error));
	g_assert_no_error(error);
}

static void
step(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_conversion_runs_step(fx->runs, NULL, &error));
	g_assert_no_error(error);
}

/* ── The pages ──────────────────────────────────────────────────── */

/*
 * Spec (conversion-runs): Planning a run; the review; starting; where it
 * is.  Only administrators, with the token.  The review shows the list
 * ranked, what is left out and why, and the start (trials only with a
 * locked revision); a run started shows what it asked for, linked to the
 * ordinary conversion page, which names its run.
 */
static void
test_pages(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	AxisTestReply reply;
	gint64 conversion;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	put_video(fx, fx->movies, "Quiet Field (2005)/Quiet Field (2005).mkv", 1.0, -1, -1);

	/* The list of runs and the plan, an administrator's only. */
	reply = page(fx, "/conversions/runs", "runs-empty");
	assert_contains(reply.body, "Conversion runs");
	assert_contains(reply.body, "There is no conversion run yet. Plan one with Plan a conversion run above.");
	assert_contains(reply.body, "Plan a conversion run");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/conversions/runs");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = page(fx, "/conversions/runs/new", "runs-new");
	assert_contains(reply.body, "Every movie library folder");
	assert_contains(reply.body, "Movies (Movies)");
	assert_contains(reply.body, "Space saver (locked: trials only)");
	assert_contains(reply.body, "No series on disk is identified yet");
	axis_test_reply_clear(&reply);
	/* The Conversions page leads here. */
	reply = page(fx, "/conversions", NULL);
	assert_contains(reply.body, "href=\"/conversions/runs/new\"");
	axis_test_reply_clear(&reply);

	/* Not without the token, nor by a viewer. */
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/conversions/runs", fx->admin, NULL, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/conversions/runs", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run"), ==, 0);

	run = plan(fx, form);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	/* Make the run clicked again while it is not started: that run, nothing
	 * new, said at its controls (add-activity-feedback). */
	{
		g_autofree gchar *again = g_strdup_printf("%s?done=exists&at=run-controls#run-controls", path);
		g_autofree gchar *shown = g_strdup_printf("%s?done=exists&at=run-controls", path);
		guint i;

		for (i = 0; i < 4; i++) {
			reply = post_as(fx, fx->admin, "/conversions/runs", form);
			g_assert_cmpuint(reply.status, ==, 303);
			g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, again);
			axis_test_reply_clear(&reply);
		}
		g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run"), ==, 1);
		g_assert_cmpint(N(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_CONVERSION_RUN_LIST_KIND "'"), ==, 1);
		reply = page(fx, shown, NULL);
		assert_contains(reply.body, "Nothing new was made: this run");
		assert_contains(reply.body, "id=\"run-controls\"");
		axis_test_reply_clear(&reply);
	}
	reply = page(fx, path, "run-listing");
	assert_contains(reply.body, "Making the list");
	assert_contains(reply.body, "hx-trigger=\"every 15s\"");
	axis_test_reply_clear(&reply);

	list(fx, run);
	reply = page(fx, path, "run-ready");
	assert_contains(reply.body, "Ready to start");
	assert_contains(reply.body, "Copper Road (2002).mkv");
	assert_contains(reply.body, "Lantern Hill (2001).mkv");
	assert_contains(reply.body, "2 movies and series, 2 files of the 3 looked at");
	assert_contains(reply.body, "Start with trials");
	assert_lacks(reply.body, "Start replacing originals");
	assert_contains(reply.body, "Replacing originals needs the version proven");
	assert_contains(reply.body, "Files left out, and why");
	g_assert_true(strstr(reply.body, "Copper Road") < strstr(reply.body, "Lantern Hill"));
	assert_lacks(reply.body, fx->dir);
	axis_test_reply_clear(&reply);
	/* What is left out, and the file it is. */
	{
		const gchar *reason = Q(fx, "SELECT reason FROM conversion_run_reason WHERE run_id = %" G_GINT64_FORMAT, run);
		g_autofree gchar *left = g_strdup_printf("%s/left-out?reason=%s", path, reason);

		g_assert_nonnull(reason);
		reply = page(fx, left, "run-left-out");
		assert_contains(reply.body, "Quiet Field (2005)/Quiet Field (2005).mkv");
		axis_test_reply_clear(&reply);
	}
	reply = get_as(fx, fx->admin, "/conversions/runs/999999");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* Limits, then the start. */
	action = g_strdup_printf("%s/limits", path);
	reply = post_as(fx, fx->admin, action, "at_once=1&cap_files=&cap_gib=&cap_hours=48&window_from=22:00&window_to=06:00");
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=limits&at=run-controls#run-controls", path);

		expect_redirect(&reply, done);
	}
	g_assert_cmpint(N(fx, "SELECT cap_seconds FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 48 * 3600);
	g_assert_cmpint(N(fx, "SELECT window_start FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, 22 * 60);
	reply = post_as(fx, fx->admin, action, "at_once=9");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "at_once=1&window_from=25:00&window_to=06:00");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "at_once=1");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/start", path);
	/* Replacing is refused with a locked revision, whatever the form says. */
	reply = post_as(fx, fx->admin, action, "outcome=replace&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "is locked");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "outcome=trial");
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=started&at=run-controls#run-controls", path);

		expect_redirect(&reply, done);
	}
	step(fx);
	conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run);
	g_assert_cmpint(conversion, >, 0);
	reply = page(fx, path, "run-running");
	assert_contains(reply.body, "Running");
	assert_contains(reply.body, "Files being converted or checked now");
	assert_contains(reply.body, ": Waiting for a worker");
	assert_contains(reply.body, "Pause the run");
	assert_contains(reply.body, "0 of 2 files done");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *status = g_strdup_printf("%s/status", path);

		reply = get_as(fx, fx->admin, status);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "id=\"run-status\"");
		assert_lacks(reply.body, "<html");
		axis_test_reply_clear(&reply);
	}
	/* The conversion is an ordinary one, and names its run. */
	{
		g_autofree gchar *one = g_strdup_printf("/conversions/%" G_GINT64_FORMAT, conversion);
		g_autofree gchar *link = g_strdup_printf("href=\"%s\"", path);

		reply = page(fx, one, NULL);
		assert_contains(reply.body, "Part of");
		assert_contains(reply.body, link);
		axis_test_reply_clear(&reply);
	}
	/* The list of runs. */
	reply = page(fx, "/conversions/runs", "runs");
	assert_contains(reply.body, "Run 1: Every movie library folder");
	assert_contains(reply.body, "0 of 2");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (conversion-runs): Pause, resume, cancel; trials to replacing; the
 * dashboard.  A paused run is on the dashboard as something to look at;
 * once its revision is proven the page offers replacing originals with the
 * single replacement's own sentence and box, and refuses it without the
 * box; taking files out; cancelling.
 */
static void
test_actions(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	AxisTestReply reply;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	/* (add-attention-notices, after the N2 review.)  Ready and not started:
	 * no notice while its list is fresh (the person who planned it is on its
	 * page), one ten minutes after the list was finished. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "is ready and was not started");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention_at(fx->web, 11);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "id=\"attention-look\"");
	assert_contains(reply.body, "<bdi>Conversion run 1</bdi><span> is ready and was not started.</span>");
	assert_contains(reply.body, "<a href=\"/conversions/runs/1\">Open the conversion run</a>");
	axis_test_reply_clear(&reply);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	action = g_strdup_printf("%s/start", path);
	reply = post_as(fx, fx->admin, action, "outcome=trial");
	axis_test_reply_clear(&reply);
	step(fx);

	/* Paused: on the dashboard. */
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/pause", path);
	reply = post_as(fx, fx->admin, action, "");
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=paused&at=run-controls#run-controls", path);

		expect_redirect(&reply, done);
	}
	reply = page(fx, path, "run-paused");
	assert_contains(reply.body, "Paused by root.");
	assert_contains(reply.body, "Resume the run");
	assert_lacks(reply.body, "Player compatibility, Playback verdicts</a>");
	axis_test_reply_clear(&reply);
	/* Paused by itself for the playback verdict: the page says where the
	 * verdict and its acceptance are (accept-unknown-verdict). */
	sql(fx, "UPDATE conversion_run SET pause_code = 'verdict', pause_text = 'Copper Road (2002).mkv was refused.'"
		" WHERE id = 1");
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "The run paused itself. Copper Road (2002).mkv was refused.");
	assert_contains(reply.body, "<a href=\"/compat/verdicts\">Player compatibility, Playback verdicts</a>");
	axis_test_reply_clear(&reply);
	sql(fx, "UPDATE conversion_run SET pause_code = 'person', pause_text = 'Paused by root.' WHERE id = 1");
	/* (Under what needs attention through the board: add-attention-notices,
	 * slice N2.  Paused by a person, it is "Worth a look".) */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"dash-runs\"");
	assert_contains(reply.body, "Every movie library folder. Space saver, version 1");
	assert_contains(reply.body, "attention-level\">Worth a look</span><a href=\"/conversions/runs/1\"><span></span>"
		"<bdi>Conversion run 1</bdi><span> is paused: a person paused it.</span></a>");
	save("dashboard", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/");
	assert_lacks(reply.body, "Conversion run 1");
	axis_test_reply_clear(&reply);

	/* Proven: replacing is offered, with the sentence and its box. */
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "Replace originals from now on");
	assert_contains(reply.body, "For each file: The original will be deleted after the new file has passed every check;"
		" it cannot be recovered.");
	assert_contains(reply.body, "I understand: the originals will be deleted");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/replace", path);
	reply = post_as(fx, fx->admin, action, "");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT outcome FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "trial");
	reply = post_as(fx, fx->admin, action, "confirm=yes");
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=replacing&at=run-controls#run-controls", path);

		expect_redirect(&reply, done);
	}
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || confirmed_by FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run),
		==, "replace root");

	/* A unit, then a file of one, taken out. */
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/units/3/remove", path);
	reply = post_as(fx, fx->admin, action, "");
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=removed&at=run-unit-3#run-unit-3", path);

		expect_redirect(&reply, done);
	}
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND unit_position = 3", run), ==, "removed");
	{
		gint64 entry = N(fx, "SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND unit_position = 2", run);
		g_autofree gchar *remove = g_strdup_printf("%s/entries/%" G_GINT64_FORMAT "/remove", path, entry);
		g_autofree gchar *done = g_strdup_printf("%s/units/2?done=removed&at=run-entry-%" G_GINT64_FORMAT
			"#run-entry-%" G_GINT64_FORMAT, path, entry, entry);
		g_autofree gchar *unit = g_strdup_printf("%s/units/2", path);

		reply = page(fx, unit, "run-unit");
		assert_contains(reply.body, "Take out");
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, remove, "unit=2");
		expect_redirect(&reply, done);
	}

	/* Cancelled: the conversion waiting for a worker is given back. */
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/cancel", path);
	reply = post_as(fx, fx->admin, action, "");
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=cancelled&at=run-controls#run-controls", path);

		expect_redirect(&reply, done);
	}
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, "cancelled");
	reply = page(fx, path, "run-cancelled");
	assert_contains(reply.body, "Cancelled by root.");
	assert_lacks(reply.body, "Pause the run");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
}

/* A form's answer is a redirect to the element the person acted on, and the
 * page there draws its notice inside that element (the element comes before
 * the first notice in the page). */
static void
assert_back_to_place(
	Fixture       *fx,
	AxisTestReply *reply,
	const gchar   *place
){
	g_autofree gchar *at = g_strdup_printf("at=%s", place);
	g_autofree gchar *tail = g_strdup_printf("#%s", place);
	g_autofree gchar *id = g_strdup_printf("id=\"%s\"", place);
	g_autofree gchar *path = NULL;
	const gchar *location = axis_test_reply_header(reply, "Location");
	const gchar *element;
	const gchar *notice;
	AxisTestReply got;

	g_assert_cmpuint(reply->status, ==, 303);
	g_assert_nonnull(location);
	g_assert_nonnull(strstr(location, at));
	g_assert_true(g_str_has_suffix(location, tail));
	path = g_strndup(location, strlen(location) - strlen(tail));
	got = get_as(fx, fx->admin, path);
	g_assert_cmpuint(got.status, ==, 200);
	element = strstr(got.body, id);
	notice = strstr(got.body, "notice-here");
	if (element == NULL || notice == NULL || element > notice)
		g_error("expected the notice inside %s in:\n%s", place, got.body);
	axis_test_reply_clear(&got);
	axis_test_reply_clear(reply);
}

/* Spec: a form comes back to the card or row it was posted from */
static void
test_back_to_place(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	AxisTestReply reply;
	gint64 entry;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);

	/* "What you can do": limits, start, pause, resume, replace. */
	action = g_strdup_printf("%s/limits", path);
	reply = post_as(fx, fx->admin, action, "at_once=1&cap_files=&cap_gib=&cap_hours=48");
	assert_back_to_place(fx, &reply, "run-controls");
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/start", path);
	reply = post_as(fx, fx->admin, action, "outcome=trial");
	assert_back_to_place(fx, &reply, "run-controls");
	step(fx);
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/pause", path);
	reply = post_as(fx, fx->admin, action, "");
	assert_back_to_place(fx, &reply, "run-controls");
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/resume", path);
	reply = post_as(fx, fx->admin, action, "");
	assert_back_to_place(fx, &reply, "run-controls");
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/replace", path);
	reply = post_as(fx, fx->admin, action, "confirm=yes");
	assert_back_to_place(fx, &reply, "run-controls");

	/* A unit's row in the list: taken out. */
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/units/3/remove", path);
	reply = post_as(fx, fx->admin, action, "");
	assert_back_to_place(fx, &reply, "run-unit-3");

	/* A file's row on the unit page: taken out. */
	entry = N(fx, "SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND unit_position = 2", run);
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/entries/%" G_GINT64_FORMAT "/remove", path, entry);
	reply = post_as(fx, fx->admin, action, "unit=2");
	{
		g_autofree gchar *row = g_strdup_printf("run-entry-%" G_GINT64_FORMAT, entry);

		assert_back_to_place(fx, &reply, row);
	}

	/* Cancelled: the controls go with the run, so the notice takes their
	 * place at the top; the answer still names them. */
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/cancel", path);
	reply = post_as(fx, fx->admin, action, "");
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "at=run-controls");
	axis_test_reply_clear(&reply);
}

/* Defined with the plan from a disk's page, below. */
static gchar *
input_tag(const gchar *body, const gchar *id);

/* A ready run with every limit set, its page's path in @path. */
static gint64
limited_run(
	Fixture  *fx,
	gchar   **path
){
	g_autofree gchar *form = NULL;
	g_autofree gchar *action = NULL;
	AxisTestReply reply;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	*path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	action = g_strdup_printf("%s/limits", *path);
	reply = post_as(fx, fx->admin, action, "at_once=2&cap_files=5&cap_gib=7&cap_hours=48&window_from=22:00&window_to=06:00");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	return run;
}

static const gchar *
limits_of(
	Fixture *fx,
	gint64   run
){
	return Q(fx, "SELECT concat_ws('|', at_once, coalesce(cap_files::text, '-'), coalesce(cap_bytes::text, '-'),"
		" coalesce(cap_seconds::text, '-'), coalesce(window_start::text, '-'), coalesce(window_end::text, '-'))"
		" FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run);
}

/* A limit that may be left empty is not a field the browser insists on. */
static void
test_limits_not_required(Fixture *fx, gconstpointer data)
{
	static const gchar *const optional[] = { "run-cap-files", "run-cap-gib", "run-cap-hours", "run-window-from",
		"run-window-to" };
	g_autofree gchar *path = NULL;
	g_autofree gchar *at_once = NULL;
	AxisTestReply reply;
	guint i;

	limited_run(fx, &path);
	reply = page(fx, path, NULL);
	for (i = 0; i < G_N_ELEMENTS(optional); i++) {
		g_autofree gchar *tag = input_tag(reply.body, optional[i]);

		assert_lacks(tag, "required");
	}
	at_once = input_tag(reply.body, "run-at-once");
	assert_contains(at_once, "required");
	axis_test_reply_clear(&reply);
}

/* Caps and hours posted empty are removed. */
static void
test_limits_emptied(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	AxisTestReply reply;
	gint64 run;

	run = limited_run(fx, &path);
	g_assert_cmpstr(limits_of(fx, run), ==, "2|5|7516192768|172800|1320|360");
	action = g_strdup_printf("%s/limits", path);
	reply = post_as(fx, fx->admin, action, "at_once=2&cap_files=&cap_gib=&cap_hours=&window_from=&window_to=");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(limits_of(fx, run), ==, "2|-|-|-|-|-");
}

/* Remove the hours: there only while hours are set, and the other limits
 * stay exactly as they are stored. */
static void
test_remove_hours(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *done = NULL;
	AxisTestReply reply;
	gint64 run;

	run = limited_run(fx, &path);
	/* Figures the form would round up if it posted them again. */
	sql(fx, "UPDATE conversion_run SET cap_bytes = 1500000000, cap_seconds = 5400 WHERE id = %" G_GINT64_FORMAT, run);
	action = g_strdup_printf("%s/hours/remove", path);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, ">Remove the hours</button>");
	assert_contains(reply.body, action);
	/* The first button of the limits' form stays its Save, for Enter. */
	assert_contains(reply.body, "form=\"run-hours-remove\"");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, action, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "");
	done = g_strdup_printf("%s?done=limits&at=run-controls#run-controls", path);
	expect_redirect(&reply, done);
	g_assert_cmpstr(limits_of(fx, run), ==, "2|5|1500000000|5400|-|-");
	reply = page(fx, path, NULL);
	assert_lacks(reply.body, "Remove the hours");
	assert_lacks(reply.body, "run-hours-remove");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (conversion-runs): The files skipped as a run went.  The run's page
 * counts the files it skipped as it went by reason, with their size and
 * what the reason means, each reason a link to a page of its files: each
 * with its name and size, its words and its conversion (what was found), a
 * file skipped as alike with links to the conversions it was skipped on and
 * a button to convert it anyway (the single conversion's page, which says
 * what happens), a remembered one saying that a new version tries it; no
 * other reason's files; an address with a reason not of the right form is
 * refused.
 */
static void
test_skipped(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *skipped = NULL;
	g_autofree gchar *expect = NULL;
	AxisTestReply reply;
	gint64 conversion;
	gint64 paper;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Paper Tide (2004)", 9);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	action = g_strdup_printf("%s/start", path);
	reply = post_as(fx, fx->admin, action, "outcome=trial");
	axis_test_reply_clear(&reply);
	step(fx);
	/* Nothing skipped yet: no card. */
	reply = page(fx, path, NULL);
	assert_lacks(reply.body, "Files skipped as the run went, and why");
	axis_test_reply_clear(&reply);
	/* The file asked for first (the largest saving) was stopped as not
	 * smaller: its conversion is the evidence for the file skipped as alike. */
	g_assert_cmpstr(Q(fx, "SELECT rel_path FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run), ==, "Copper Road (2002)/Copper Road (2002).mkv");
	conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run);
	g_assert_cmpint(conversion, >, 0);
	sql(fx, "UPDATE conversion_run_entry SET state = 'skipped', reason_code = 'not_smaller', result_size = size,"
		" reason_text = 'Not converted: the result would not have been smaller than the file. Its encode was stopped.'"
		" WHERE run_id = %" G_GINT64_FORMAT " AND rel_path LIKE 'Copper Road%%'", run);
	sql(fx, "UPDATE conversion_run_entry SET state = 'skipped', reason_code = 'not_smaller', result_size = size,"
		" reason_text = 'Not converted: the result would not have been smaller than the file. Its encode was stopped.'"
		" WHERE run_id = %" G_GINT64_FORMAT " AND rel_path LIKE 'Glass Orchard%%'", run);
	sql(fx, "UPDATE conversion_run_entry SET state = 'skipped', reason_code = 'alike_not_smaller',"
		" reason_text = 'Skipped: 2 files of this folder with the same kind of picture would not have been smaller.',"
		" alike_of = ARRAY[%" G_GINT64_FORMAT "]::bigint[] WHERE run_id = %" G_GINT64_FORMAT
		" AND rel_path LIKE 'Paper Tide%%'", conversion, run);
	paper = N(fx, "SELECT file_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND rel_path LIKE 'Paper Tide%%'", run);
	reply = page(fx, path, "run-skipped");
	assert_contains(reply.body, "Files skipped as the run went, and why");
	assert_contains(reply.body, "Would not have been smaller</a>");
	assert_contains(reply.body, "Like files that would not have been smaller</a>");
	skipped = g_strdup_printf("<a href=\"/conversions/runs/%" G_GINT64_FORMAT "/skipped?reason=not_smaller\">", run);
	assert_contains(reply.body, skipped);
	assert_contains(reply.body, "and is remembered: this version of the profile does not try it again");
	assert_contains(reply.body, "so to try it anyway, convert it from its page; a run with this version skips it again");
	axis_test_reply_clear(&reply);

	g_clear_pointer(&skipped, g_free);
	skipped = g_strdup_printf("%s/skipped?reason=not_smaller", path);
	reply = page(fx, skipped, "run-skipped-not-smaller");
	assert_contains(reply.body, "Files skipped by conversion run 1: Would not have been smaller");
	assert_contains(reply.body, "Copper Road (2002).mkv");
	assert_contains(reply.body, "Glass Orchard (2003).mkv");
	assert_contains(reply.body, "Not converted: the result would not have been smaller than the file.");
	g_clear_pointer(&expect, g_free);
	expect = g_strdup_printf("<a href=\"/conversions/%" G_GINT64_FORMAT "\">Conversion %" G_GINT64_FORMAT
		": its checks and what it found</a>", conversion, conversion);
	assert_contains(reply.body, expect);
	/* Remembered: no button that the single conversion would refuse. */
	assert_contains(reply.body, "Remembered for this version: a new version of the profile tries it again.");
	assert_lacks(reply.body, "Convert it anyway");
	assert_lacks(reply.body, "Paper Tide (2004).mkv");
	assert_lacks(reply.body, "Lantern Hill (2001).mkv");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&skipped, g_free);
	skipped = g_strdup_printf("%s/skipped?reason=alike_not_smaller", path);
	reply = page(fx, skipped, "run-skipped-alike");
	assert_contains(reply.body, "Paper Tide (2004).mkv");
	assert_contains(reply.body, "Skipped: 2 files of this folder with the same kind of picture");
	assert_lacks(reply.body, "Copper Road (2002).mkv</a></span>");
	/* The conversions it was skipped on, by their file's name. */
	assert_contains(reply.body, "Skipped on the results of these conversions:");
	g_clear_pointer(&expect, g_free);
	expect = g_strdup_printf("<a href=\"/conversions/%" G_GINT64_FORMAT "\">Copper Road (2002).mkv</a>", conversion);
	assert_contains(reply.body, expect);
	/* Convert it anyway: the single conversion's page, with the run's version
	 * and outcome. */
	assert_contains(reply.body, "action=\"/conversions/new\" method=\"get\"");
	g_clear_pointer(&expect, g_free);
	expect = g_strdup_printf("name=\"file\" value=\"%" G_GINT64_FORMAT "\"", paper);
	assert_contains(reply.body, expect);
	g_clear_pointer(&expect, g_free);
	expect = g_strdup_printf("name=\"revision\" value=\"%" G_GINT64_FORMAT "\"", fx->space_saver);
	assert_contains(reply.body, expect);
	assert_contains(reply.body, "name=\"outcome\" value=\"trial\"");
	assert_contains(reply.body, ">Convert it anyway</button>");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&expect, g_free);
	expect = g_strdup_printf("/conversions/new?file=%" G_GINT64_FORMAT "&revision=%" G_GINT64_FORMAT "&outcome=trial",
		paper, fx->space_saver);
	reply = get_as(fx, fx->admin, expect);
	if (reply.status != 200)
		g_error("%s: %u\n%s", expect, reply.status, reply.body);
	assert_contains(reply.body, "Paper Tide (2004).mkv");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&skipped, g_free);
	skipped = g_strdup_printf("%s/skipped?reason=check_9", path);
	reply = page(fx, skipped, NULL);
	assert_contains(reply.body, "There is no file skipped for this reason.");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&skipped, g_free);
	skipped = g_strdup_printf("%s/skipped?reason=Not-Smaller", path);
	reply = get_as(fx, fx->admin, skipped);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, skipped);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/conversions/runs/99/skipped?reason=not_smaller");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (conversion-runs, review of convert-source-already-damaged): the
 * files a run converted with a copied track damaged in the original.  Not
 * among the skips: a card of their own, with how many and a link to them,
 * each with the note that says which track and a link to its conversion,
 * no button to convert it anyway; the run's list of files says the note.
 */
static void
test_damaged_in_original(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *listed = NULL;
	g_autofree gchar *expect = NULL;
	AxisTestReply reply;
	gint64 conversion;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	action = g_strdup_printf("%s/start", path);
	reply = post_as(fx, fx->admin, action, "outcome=trial");
	axis_test_reply_clear(&reply);
	step(fx);
	reply = page(fx, path, NULL);
	assert_lacks(reply.body, "Converted with a track already damaged in the original");
	axis_test_reply_clear(&reply);
	conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run);
	g_assert_cmpint(conversion, >, 0);
	sql(fx, "UPDATE conversion_run_entry SET state = 'done', reason_code = 'damaged_in_original', result_size = 5,"
		" settled_at = now(),"
		" reason_text = 'Sound track 2 (E-AC-3) has the same decode errors in the original; it was copied unchanged.'"
		" WHERE run_id = %" G_GINT64_FORMAT " AND conversion_id = %" G_GINT64_FORMAT, run, conversion);

	reply = page(fx, path, "run-damaged");
	assert_contains(reply.body, "id=\"run-damaged\"");
	assert_contains(reply.body, "Not skipped: converted like any other file.");
	expect = g_strdup_printf("<a href=\"/conversions/runs/%" G_GINT64_FORMAT "/skipped?reason=damaged_in_original\">1 "
		"file (", run);
	assert_contains(reply.body, expect);
	assert_contains(reply.body, "converted with a track already damaged in the original: which track of each</a>");
	/* Not a skip. */
	assert_lacks(reply.body, "Files skipped as the run went, and why");
	/* The files finished last say it. */
	assert_contains(reply.body, "Sound track 2 (E-AC-3) has the same decode errors in the original");
	axis_test_reply_clear(&reply);

	listed = g_strdup_printf("%s/skipped?reason=damaged_in_original", path);
	reply = page(fx, listed, "run-damaged-files");
	assert_contains(reply.body, "Files converted by conversion run 1 with a track already damaged in the original");
	assert_contains(reply.body, "Copper Road (2002).mkv");
	assert_contains(reply.body, "Sound track 2 (E-AC-3) has the same decode errors in the original; it was copied "
		"unchanged.");
	g_clear_pointer(&expect, g_free);
	expect = g_strdup_printf("<a href=\"/conversions/%" G_GINT64_FORMAT "\">Conversion %" G_GINT64_FORMAT
		": its checks and what it found</a>", conversion, conversion);
	assert_contains(reply.body, expect);
	assert_contains(reply.body, "Converted: its conversion says what each check found.");
	assert_lacks(reply.body, "Convert it anyway");
	assert_lacks(reply.body, "Lantern Hill (2001).mkv");
	assert_lacks(reply.body, "Files skipped by conversion run");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (conversion-runs): A series with its episodes.  The run's list names
 * the series, its unit page lists its episodes in order with their
 * progress; a run of one series is planned from the series on disk.
 */
static void
test_series_page(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	gint64 title;
	gint64 run;

	series(fx, "Harbour Lights", 2011);
	episode(fx, "Harbour Lights", 1, 2, 10);
	episode(fx, "Harbour Lights", 1, 1, 10);
	episode(fx, "Harbour Lights", 1, 3, 10);
	title = N(fx, "SELECT id FROM meta_title WHERE title = 'Harbour Lights'");
	reply = page(fx, "/conversions/runs/new", NULL);
	assert_contains(reply.body, "Harbour Lights (2011)");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/conversions/runs", "scope=series");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("scope=series&series=%" G_GINT64_FORMAT "&revision=%" G_GINT64_FORMAT, title,
		fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "The series Harbour Lights (2011)");
	assert_contains(reply.body, "0 of 3 episodes done");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/units/1", run);
	reply = page(fx, path, "run-series");
	assert_contains(reply.body, "S01E01");
	g_assert_true(strstr(reply.body, "S01E01") < strstr(reply.body, "S01E02"));
	g_assert_true(strstr(reply.body, "S01E02") < strstr(reply.body, "S01E03"));
	assert_contains(reply.body, "its episodes are converted one after another");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (conversion-runs, The order of the list; The space on each disk;
 * Estimates corrected from results): the plan offers the three orders, by
 * saving by default, and refuses one that is none of them; the run keeps
 * the order chosen and says it; a run that has not started offers to plan
 * it again in another order, which makes another run; its page shows each
 * disk with its size, used and free space now, the files and the saving to
 * come, and the free space when it is done, as estimates, and a disk whose
 * space is not known shows no figure; each estimate says it is the model's;
 * once the run has started, what it saved so far.
 */
static void
test_order_and_space(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	gint64 run;
	gint64 other;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	reply = page(fx, "/conversions/runs/new", NULL);
	assert_contains(reply.body, "Order of the list");
	assert_contains(reply.body, "value=\"saving\"");
	assert_contains(reply.body, "value=\"fullest_volume\"");
	assert_contains(reply.body, "value=\"size\"");
	assert_contains(reply.body, "The fullest disk first: the files on the disk with the least free space come first");
	axis_test_reply_clear(&reply);

	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT "&order=fullest", fx->space_saver);
	reply = post_as(fx, fx->admin, "/conversions/runs", form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Choose one of the orders offered.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run"), ==, 0);
	g_clear_pointer(&form, g_free);

	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT "&order=fullest_volume", fx->space_saver);
	run = plan(fx, form);
	g_assert_cmpstr(Q(fx, "SELECT ordering FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "fullest_volume");
	list(fx, run);
	sql(fx, "UPDATE volume SET total_bytes = 4000000000000, free_bytes = 1000000000000, available_bytes = 1000000000000"
		" WHERE id = %" G_GINT64_FORMAT, fx->volume);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	reply = page(fx, path, "run-space");
	assert_contains(reply.body, "Order of the list");
	assert_contains(reply.body, "Ranked by disk, the disk with the least free space when the list was made first");
	assert_contains(reply.body, "Space on each disk");
	assert_contains(reply.body, "kind-conversion-run-space");
	assert_contains(reply.body, "Disk one");
	assert_contains(reply.body, "Free when done (estimate)");
	assert_contains(reply.body, "Saving (estimate)");
	assert_lacks(reply.body, "Saved so far</th>");
	assert_contains(reply.body, "3.6\xc2\xa0TiB");
	assert_contains(reply.body, "2.7\xc2\xa0TiB");
	assert_contains(reply.body, "931.3\xc2\xa0GiB");
	assert_contains(reply.body, "Every estimate is the model&#39;s: no kind of file in the list has had 5 files");
	assert_lacks(reply.body, "This run makes trials");
	assert_contains(reply.body, "Fewer than 5 files of this version have been converted in runs");
	assert_contains(reply.body, "A replaced original is deleted as soon as its converted file is in place");
	assert_contains(reply.body, "(from the model)");
	assert_contains(reply.body, "Plan the run again in this order");
	axis_test_reply_clear(&reply);

	/* Another order is another run; this one stays. */
	{
		g_autofree gchar *base = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT "&order=size", fx->space_saver);

		other = plan(fx, base);
	}
	g_assert_cmpint(other, !=, run);
	g_assert_cmpstr(Q(fx, "SELECT ordering FROM conversion_run WHERE id = %" G_GINT64_FORMAT, other), ==, "size");
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "ready");

	/* A disk whose space is not known shows no figure. */
	sql(fx, "UPDATE volume SET total_bytes = NULL, free_bytes = NULL, available_bytes = NULL WHERE id = %" G_GINT64_FORMAT,
		fx->volume);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "Not known yet");
	assert_lacks(reply.body, "3.6\xc2\xa0TiB");
	axis_test_reply_clear(&reply);
	/* Nor one that is away, whatever its last figures were. */
	sql(fx, "UPDATE volume SET total_bytes = 4000000000000, free_bytes = 1000000000000, available_bytes = 1000000000000,"
		" state = 'offline', state_reason = 'path_missing' WHERE id = %" G_GINT64_FORMAT, fx->volume);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "Not known while it is away");
	assert_lacks(reply.body, "3.6\xc2\xa0TiB");
	axis_test_reply_clear(&reply);
	sql(fx, "UPDATE volume SET state = 'online', state_reason = 'none' WHERE id = %" G_GINT64_FORMAT, fx->volume);

	/* Started: what was saved so far, what is still to come; a run of trials
	 * says that it frees nothing. */
	sql(fx, "UPDATE volume SET total_bytes = 4000000000000, free_bytes = 1000000000000, available_bytes = 1000000000000"
		" WHERE id = %" G_GINT64_FORMAT, fx->volume);
	{
		g_autofree gchar *start = g_strdup_printf("%s/start", path);

		reply = post_as(fx, fx->admin, start, "outcome=trial");
		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
	}
	reply = page(fx, path, "run-space-running");
	assert_contains(reply.body, "Saved so far");
	assert_contains(reply.body, "Still to come (estimate)");
	assert_contains(reply.body, "This run makes trials: it replaces nothing and frees no space");
	assert_lacks(reply.body, "Plan the run again in this order");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT "/units/1", run);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "(from the model)");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (conversion-runs, The space on each disk): a disk with less available
 * than the next file on it needs and the free-space floor says it is too full
 * to convert on, with the figures, whatever the order; one with enough does
 * not.  "Free now" is the space a conversion may use.  The order's help says
 * that such a disk waits.  While the list is being made again (kept files
 * added), no figure of the space when it is done is shown.  The units' saving
 * is an estimate.
 */
static void
test_space_too_full(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	reply = page(fx, "/conversions/runs/new", NULL);
	assert_contains(reply.body, "cannot be started on: its files wait");
	axis_test_reply_clear(&reply);

	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT "&order=size", fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);

	/* 5% of 4 TB is 200 GB: 100 GB is not enough, whatever the order. */
	g_assert_true(axis_settings_set(fx->settings, "convert.min_free", "10GiB", NULL));
	g_assert_true(axis_settings_set(fx->settings, "convert.min_free_percent", "5", NULL));
	sql(fx, "UPDATE volume SET total_bytes = 4000000000000, free_bytes = 600000000000, available_bytes = 100000000000"
		" WHERE id = %" G_GINT64_FORMAT, fx->volume);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "Room to convert");
	assert_contains(reply.body, "Too full to convert on: 93.1\xc2\xa0GiB free, the next file needs ");
	assert_contains(reply.body, "Free now");
	assert_contains(reply.body, "the space a conversion may use");
	assert_contains(reply.body, "Saving (estimate)</th>");
	axis_test_reply_clear(&reply);

	sql(fx, "UPDATE volume SET free_bytes = 3000000000000, available_bytes = 2900000000000 WHERE id = %" G_GINT64_FORMAT,
		fx->volume);
	reply = page(fx, path, NULL);
	assert_lacks(reply.body, "Too full to convert on");
	assert_contains(reply.body, "Enough for the next file");
	axis_test_reply_clear(&reply);

	/* The list made again: nothing is to come yet. */
	sql(fx, "UPDATE conversion_run SET state = 'listing' WHERE id = %" G_GINT64_FORMAT, run);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "The list is being made. The space the run would free on each disk is shown when it is done.");
	assert_lacks(reply.body, "Free when done (estimate)");
	assert_lacks(reply.body, "Too full to convert on");
	axis_test_reply_clear(&reply);
}

/* ── At scale ───────────────────────────────────────────────────── */

#define SCALE_MOVIES   5000
#define SCALE_SERIES   1500
#define SCALE_EPISODES 30

/* 5,000 movies and 1,500 series of 30 episodes, made by SQL as the
 * scanner, the probe and identification leave them. */
static gint64
make_scale(Fixture *fx)
{
	sql(fx, "INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation, last_seen_generation,"
		" changed_generation, changed) SELECT %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Shelf Film ' || j || '/Shelf Film '"
		" || j || '.mkv', 'video', 1000000 + j * 37, 1, 0, 1, 0, 9000000 + j, 1, false, false, false, 1, 1, 1, false"
		" FROM generate_series(1, %d) j", fx->movies, fx->volume, SCALE_MOVIES);
	sql(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id, detail_fetched_at, name_keys)"
		" SELECT 'series', 'Shelf Series ' || j, 1960 + j %% 60, 'ended', 'fixture', 'shelf' || j, now(),"
		" 'shelfseries' || j FROM generate_series(1, %d) j", SCALE_SERIES);
	sql(fx, "INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, confidence, title_id,"
		" linked_how) SELECT %" G_GINT64_FORMAT ", library_path_hash(t.title), 'folder', t.title, 'linked', 'sure', t.id,"
		" 'auto' FROM meta_title t WHERE t.provider_id LIKE 'shelf%%'", fx->tv);
	sql(fx, "INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation, last_seen_generation,"
		" changed_generation, changed) SELECT %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", i.rel_path || '/Season 0'"
		" || (1 + e / 16) || '/' || i.rel_path || ' - S0' || (1 + e / 16) || 'E' || lpad((1 + e %% 16)::text, 2, '0')"
		" || '.mkv', 'video', 700000 + i.id * 11 + e, 1, 0, 1, 0, 8000000 + i.id * 100 + e, 1, false, false, false,"
		" 1, 1, 1, false FROM library_identity i, generate_series(0, %d) e WHERE i.root_id = %" G_GINT64_FORMAT, fx->tv,
		fx->volume, SCALE_EPISODES - 1, fx->tv);
	sql(fx, "INSERT INTO library_identity_file (file_id, identity_id, best, quality) SELECT f.id, i.id, false,"
		" 'webdl_1080p' FROM library_file f JOIN library_identity i ON i.root_id = f.root_id"
		" AND i.rel_path = split_part(f.rel_path, '/', 1)");
	sql(fx, "INSERT INTO library_identity_episode (file_id, position, season_number, number) SELECT lif.file_id, 0,"
		" substring(f.rel_path FROM ' - S0([0-9])E')::int, substring(f.rel_path FROM ' - S0[0-9]E([0-9]+)')::int"
		" FROM library_identity_file lif JOIN library_file f ON f.id = lif.file_id");
	/* A tenth of the movies hard-linked (a download client's): left out as
	 * pinned. */
	sql(fx, "UPDATE library_file SET nlink = 2, pinned = true, pinned_links = true WHERE root_id = %" G_GINT64_FORMAT
		" AND id %% 10 = 0", fx->movies);
	/* About 8 Mbit/s for a movie, 5.6 for an episode, over the second the
	 * size holds, as the probe records it. */
	sql(fx, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, container, duration_ms, bitrate, stream_count, video_streams, audio_streams,"
		" subtitle_streams, video_codec, width, height, resolution_class, bit_depth, frame_rate, hdr_format, hdr_uncertain,"
		" bits_per_pixel, interlaced, audio_codec, audio_channels, audio_sample_rate, audio_lossless)"
		" SELECT f.id, 'ok', %d, f.size, f.mtime_sec, f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 'matroska,webm',"
		" 1000, f.size * 8 - 128000, 2, 1, 1, 0, 'h264', 1920, 1080, '1080p', 8, 24, 'sdr', false,"
		" (f.size * 8 - 256000)::float8 / (1920 * 1080 * 24), false, 'aac', 2, 48000, false FROM library_file f",
		AXIS_PROBE_VERSION);
	sql(fx, "INSERT INTO media_stream (file_id, idx, kind, codec, bitrate, width, height, bit_depth, frame_rate,"
		" field_order, hdr_format, pixel_format, duration_ms, is_default) SELECT m.file_id, 0, 'video', m.video_codec,"
		" m.bitrate - 128000, 1920, 1080, 8, 24, 'progressive', 'sdr', 'yuv420p', 1000, true FROM media_info m"
		" UNION ALL SELECT m.file_id, 1, 'audio', 'aac', 128000, NULL, NULL, NULL, NULL, NULL, NULL, NULL, 1000, true"
		" FROM media_info m");
	sql(fx, "UPDATE media_stream SET channels = 2, sample_rate = 48000, lossless = false, language = 'eng'"
		" WHERE kind = 'audio'");
	axis_test_db_exec(fx->db, "ANALYZE");
	return N(fx, "SELECT count(*) FROM library_file");
}

/* GETs @path and the statements the server sent for it. */
static guint
statements_for(
	Fixture     *fx,
	const gchar *path,
	const gchar *must
){
	guint before = axis_db_pool_get_statements_sent(fx->pool);
	gint64 started = g_get_monotonic_time();
	AxisTestReply reply = page(fx, path, NULL);
	guint spent = axis_db_pool_get_statements_sent(fx->pool) - before;

	g_test_message("%s: %u statements, %" G_GINT64_FORMAT " ms", path, spent, (g_get_monotonic_time() - started) / 1000);
	if (must != NULL)
		assert_contains(reply.body, must);
	axis_test_reply_clear(&reply);
	return spent;
}

/*
 * Spec (conversion-runs): The list works for a large library.  50,000 files
 * and 1,500 series: the list is made by its job in a number of statements
 * that grows with batches of 2,000 files, not with files, and every page of
 * it (the run with its first units, a page of units at the end of the list,
 * the last series with its episodes, the files left out) costs the same
 * few statements wherever it is in the list.  A second run's list, made
 * when the statistics know the first run's entries and not its own, takes
 * about as long as the first's (at most four times as long), and leaves
 * statistics that know its own.
 */
static void
test_scale(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *order = NULL;
	guint first;
	guint other;
	guint before;
	guint spent;
	gint64 started;
	gint64 first_ms;
	gint64 files;
	gint64 run;
	gint64 second;
	gint last;

	/* Autovacuum off for the two tables: it may analyse them, or hold them
	 * (and so make the list's own ANALYZE (SKIP_LOCKED) skip them), at any
	 * moment, which would leave the statistics checked below to chance.  The
	 * only analyses are then the test's own and the list's. */
	sql(fx, "ALTER TABLE conversion_run_entry SET (autovacuum_enabled = off)");
	sql(fx, "ALTER TABLE conversion_run_unit SET (autovacuum_enabled = off)");
	files = make_scale(fx);
	g_test_message("%" G_GINT64_FORMAT " files, %d series", files, SCALE_SERIES);
	g_assert_cmpint(files, >=, 50000);
	form = g_strdup_printf("scope=roots&root_%" G_GINT64_FORMAT "=yes&root_%" G_GINT64_FORMAT "=yes&revision=%"
		G_GINT64_FORMAT, fx->movies, fx->tv, fx->space_saver);
	run = plan(fx, form);

	/* The list, by its job's work. */
	before = axis_db_pool_get_statements_sent(fx->pool);
	started = g_get_monotonic_time();
	list(fx, run);
	spent = axis_db_pool_get_statements_sent(fx->pool) - before;
	first_ms = (g_get_monotonic_time() - started) / 1000;
	g_test_message("the list of %" G_GINT64_FORMAT " files: %u statements, %" G_GINT64_FORMAT " ms", files, spent,
		first_ms);
	/* Each batch of 2,000: a fetch, its streams, its entries and the files
	 * left out; then the units and the totals. */
	g_assert_cmpuint(spent, <=, 4 * (files / 2000 + 1) + 20);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT
		" AND kind = 'series'", run), ==, SCALE_SERIES);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run) +
		N(fx, "SELECT coalesce(sum(files), 0) FROM conversion_run_reason WHERE run_id = %" G_GINT64_FORMAT, run), ==, files);
	/* A series' episodes one after another, in order. */
	order = axis_test_library_q(&fx->view, "SELECT string_agg(regexp_replace(e.rel_path, '^.* - ', ''), ','"
		" ORDER BY e.position) FROM (SELECT * FROM conversion_run_entry x WHERE x.run_id = %" G_GINT64_FORMAT
		" AND x.unit_position = (SELECT position FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT
		" AND kind = 'series' AND files = %d ORDER BY position LIMIT 1) ORDER BY x.position LIMIT 3) e", run, run,
		SCALE_EPISODES);
	g_assert_cmpstr(order, ==, "S01E01.mkv,S01E02.mkv,S01E03.mkv");

	/* Every page, the same few statements wherever it is. */
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	first = statements_for(fx, path, "Ready to start");
	last = (gint)N(fx, "SELECT max(position) FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT, run);
	{
		g_autofree gchar *end = g_strdup_printf("%s?after=%d", path, last - 20);

		other = statements_for(fx, end, "Ready to start");
		g_assert_cmpuint(other, ==, first);
	}
	g_assert_cmpuint(first, <=, 16);
	{
		gint series_last = (gint)N(fx, "SELECT max(position) FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT
			" AND kind = 'series'", run);
		gint series_first = (gint)N(fx, "SELECT min(position) FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT
			" AND kind = 'series'", run);
		g_autofree gchar *a = g_strdup_printf("%s/units/%d", path, series_first);
		g_autofree gchar *b = g_strdup_printf("%s/units/%d", path, series_last);

		g_assert_cmpuint(statements_for(fx, a, "episodes done"), ==, statements_for(fx, b, "episodes done"));
		g_assert_cmpuint(statements_for(fx, b, NULL), <=, 12);
	}
	{
		const gchar *reason = Q(fx, "SELECT reason FROM conversion_run_reason WHERE run_id = %" G_GINT64_FORMAT
			" ORDER BY files DESC LIMIT 1", run);
		g_autofree gchar *left = g_strdup_printf("%s/left-out?reason=%s", path, reason);

		g_assert_nonnull(reason);
		g_assert_cmpuint(statements_for(fx, left, "Shelf"), <=, 6);
	}
	g_assert_cmpuint(statements_for(fx, "/conversions/runs", "Run 1:"), <=, 6);

	/* Paging reaches every unit once, two statements a page. */
	{
		guint pages = 0;
		gint64 seen = 0;
		gint after = 0;

		for (;;) {
			g_autoptr(GPtrArray) units = NULL;
			gboolean more = FALSE;

			before = axis_db_pool_get_statements_sent(fx->pool);
			g_assert_true(axis_conversion_runs_units(fx->runs, run, after, AXIS_CONVERSION_RUN_PAGE, &units, &more,
				&error));
			g_assert_no_error(error);
			g_assert_cmpuint(axis_db_pool_get_statements_sent(fx->pool) - before, <=, 2);
			pages++;
			seen += units->len;
			if (!more)
				break;
			after = ((AxisConversionRunUnit *)g_ptr_array_index(units, units->len - 1))->position;
		}
		g_assert_cmpint(seen, ==, N(fx, "SELECT count(*) FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT, run));
		g_assert_cmpuint(pages, ==, (seen + AXIS_CONVERSION_RUN_PAGE - 1) / AXIS_CONVERSION_RUN_PAGE);
	}

	/* A history: the first run settled 3,000 of its files and was cancelled;
	 * a second run of the same files in another order is planned.  Its page
	 * reads the results and the share of every run of the revision, and costs
	 * the same few statements, answered from the entries that settled, not
	 * from all of the 99,000. */
	sql(fx, "UPDATE conversion_run_entry SET state = 'done', outcome = 'replace', result_size = size / 2,"
		" settled_at = now() WHERE run_id = %" G_GINT64_FORMAT " AND position <= 3000", run);
	sql(fx, "UPDATE conversion_run_entry SET state = 'failed', reason_code = 'convert', settled_at = now() WHERE run_id = %"
		G_GINT64_FORMAT " AND position BETWEEN 3001 AND 3500", run);
	g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "root", &error));
	g_assert_no_error(error);
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("scope=roots&root_%" G_GINT64_FORMAT "=yes&root_%" G_GINT64_FORMAT "=yes&order=size&revision=%"
		G_GINT64_FORMAT, fx->movies, fx->tv, fx->space_saver);
	second = plan(fx, form);
	g_assert_cmpint(second, !=, run);
	/* The statistics as autovacuum leaves them after the first run: its
	 * entries and units are counted, the second run's (written in the list's
	 * own transaction) are not.  The planner then takes the second run for a
	 * row or two; its list must not cost more for that (it joined its 6,000
	 * units to its 49,500 entries in a nested loop: eight times the first
	 * list on a developer's machine, six on a runner). */
	axis_test_db_exec(fx->db, "ANALYZE");
	started = g_get_monotonic_time();
	list(fx, second);
	{
		gint64 second_ms = (g_get_monotonic_time() - started) / 1000;

		g_test_message("the list of the second run: %" G_GINT64_FORMAT " ms, the first's %" G_GINT64_FORMAT " ms",
			second_ms, first_ms);
		g_assert_cmpint(second_ms, <=, 4 * MAX(first_ms, 1000));
	}
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id IN (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ")", run, second), >=, 90000);
	/* The list, committed, analysed the two tables again: the statistics
	 * count the second run's entries and units too (the ANALYZE above, the
	 * first's alone), and its page is planned knowing them. */
	g_assert_cmpint(N(fx, "SELECT (c.reltuples >= 0.9 * (SELECT count(*) FROM conversion_run_entry))::int FROM pg_class c"
		" WHERE c.oid = 'conversion_run_entry'::regclass"), ==, 1);
	g_assert_cmpint(N(fx, "SELECT c.reltuples::bigint FROM pg_class c WHERE c.oid = 'conversion_run_unit'::regclass"), ==,
		N(fx, "SELECT count(*) FROM conversion_run_unit"));
	g_free(path);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, second);
	started = g_get_monotonic_time();
	g_assert_cmpuint(statements_for(fx, path, "Ready to start"), <=, 16);
	g_test_message("the page of a second run of %" G_GINT64_FORMAT " files: %" G_GINT64_FORMAT " ms", files,
		(g_get_monotonic_time() - started) / 1000);
	sql(fx, "ALTER TABLE conversion_run_entry RESET (autovacuum_enabled)");
	sql(fx, "ALTER TABLE conversion_run_unit RESET (autovacuum_enabled)");
}

/* ── Kept files, by choice (convert-kept-files) ─────────────────── */

/* Marks the movie file at @title kept by hand (a made-up movie of its own). */
static gint64
keep_movie(
	Fixture     *fx,
	const gchar *title
){
	g_autofree gchar *rel = g_strdup_printf("%s/%s.mkv", title, title);
	gint64 file = axis_test_scenario_file(&fx->view, fx->movies, rel);

	sql(fx, "INSERT INTO meta_title (kind, title, year, provider, provider_id) VALUES ('film', 'Kept %" G_GINT64_FORMAT
		"', 2001, 'fixture', 'kept-%" G_GINT64_FORMAT "')", file, file);
	sql(fx, "INSERT INTO movie (title_id, quality_profile_id) SELECT t.id, (SELECT min(id) FROM quality_profile)"
		" FROM meta_title t WHERE t.provider_id = 'kept-%" G_GINT64_FORMAT "'", file);
	sql(fx, "INSERT INTO movie_file (file_id, movie_id, quality, kept) SELECT %" G_GINT64_FORMAT
		", m.id, 'webdl_1080p', true FROM movie m JOIN meta_title t ON t.id = m.title_id"
		" WHERE t.provider_id = 'kept-%" G_GINT64_FORMAT "'", file, file);
	return file;
}

/*
 * Spec (conversion-runs, Kept files are converted only by choice; Kept
 * files added to a run): the plan offers the choice, off, with its sentence;
 * a run made without it says that kept files are left out and offers, on the
 * row of those files, to add them; only an administrator with the token may;
 * the page then says who chose it; a run made with the choice lists them
 * from the start; and the action is refused for a run that is running or has
 * a file in flight, whatever the form says.
 */
static void
test_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *chosen_form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *done = NULL;
	AxisTestReply reply;
	gint64 run;
	gint64 chosen;
	gint64 busy;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	keep_movie(fx, "Lantern Hill (2001)");
	keep_movie(fx, "Glass Orchard (2003)");

	/* The plan: the choice, not ticked, with what it means. */
	reply = page(fx, "/conversions/runs/new", "runs-new-kept");
	assert_contains(reply.body, "Also convert files Axis keeps");
	assert_contains(reply.body, "A file kept by hand is re-encoded in place after every check passes. It stays kept, "
		"so Axis "
		"still does not replace it with another release.");
	assert_contains(reply.body, "name=\"convert_kept\"");
	assert_lacks(reply.body, "name=\"convert_kept\" checked");
	axis_test_reply_clear(&reply);

	/* A viewer cannot make a run with it, nor anyone without the token. */
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	chosen_form = g_strdup_printf("%s&convert_kept=yes", form);
	reply = post_as(fx, fx->viewer, "/conversions/runs", chosen_form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/conversions/runs", fx->admin, NULL, chosen_form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run"), ==, 0);

	/* Made without it: kept files are left out, and can be added. */
	run = plan(fx, form);
	list(fx, run);
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "false");
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	action = g_strdup_printf("%s/include-kept", path);
	reply = page(fx, path, "run-kept-left-out");
	assert_contains(reply.body, "Files Axis keeps");
	assert_contains(reply.body, "Left out: the run converts no file kept by hand. Files brought over from Radarr "
		"or Sonarr are not kept");
	assert_contains(reply.body, "Kept by hand: Axis does not replace this file");
	assert_contains(reply.body, "Add these 2 files to the run");
	assert_contains(reply.body, "/include-kept\"");
	/* The crumbs are one line: links with " / " between, no paragraph
	 * inside the paragraph. */
	assert_contains(reply.body, "<a href=\"/conversions\">Conversions</a><span> / </span><a href=\"/conversions/runs\">");
	/* Why each of them is kept, on the page of that reason. */
	{
		g_autofree gchar *left = g_strdup_printf("%s/left-out?reason=kept", path);
		AxisTestReply why = get_as(fx, fx->admin, left);

		g_assert_cmpuint(why.status, ==, 200);
		assert_contains(why.body, "Why Axis keeps it");
		assert_contains(why.body, "A file kept by hand is one a person chose to keep");
		g_assert_true(strstr(why.body, "Brought over from Radarr or Sonarr") != NULL ||
			strstr(why.body, "You chose &quot;Keep it by hand&quot;") != NULL ||
			strstr(why.body, "You chose \"Keep it by hand\"") != NULL);
		axis_test_reply_clear(&why);
	}
	assert_contains(reply.body, "1 movies and series, 1 files of the 3 looked at");
	/* A run not started: nothing is converted until it is, and how is
	 * chosen then; no box to tick here. */
	assert_contains(reply.body, "They join the list. Nothing is converted until you start the run: with trials, or "
		"replacing originals once you confirm that for every file of the list.");
	assert_lacks(reply.body, "This run replaces originals");
	assert_lacks(reply.body, "name=\"confirm\"");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, action, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "POST", action, fx->admin, NULL, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || convert_kept::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT,
		run), ==, "ready false");

	/* An administrator adds them: back at the row, the list being added to. */
	reply = post_as(fx, fx->admin, action, "");
	done = g_strdup_printf("%s?done=kept&at=run-left-out#run-left-out", path);
	expect_redirect(&reply, done);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || relist_state || ' ' || convert_kept_by FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, run), ==, "listing ready root");
	{
		g_autofree gchar *shown = g_strdup_printf("%s?done=kept&at=run-left-out", path);

		reply = page(fx, shown, "run-kept-adding");
		assert_contains(reply.body, "The files Axis keeps are being added to the list");
		assert_contains(reply.body, "Adding the files Axis keeps");
		assert_contains(reply.body, "id=\"run-left-out\"");
		assert_lacks(reply.body, "Add these 2 files to the run");
		axis_test_reply_clear(&reply);
	}
	list(fx, run);
	reply = page(fx, path, "run-kept-added");
	assert_contains(reply.body, "Ready to start");
	assert_contains(reply.body, "Included: a file kept by hand is converted in place after every check passes, and "
		"stays kept. "
		"Chosen by root, ");
	assert_contains(reply.body, "3 movies and series, 3 files of the 3 looked at");
	assert_contains(reply.body, "Every file looked at is in the list.");
	assert_lacks(reply.body, "Add these");
	axis_test_reply_clear(&reply);
	/* Not twice. */
	reply = post_as(fx, fx->admin, action, "");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "converts the files Axis keeps already");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N(fx, "SELECT (SELECT count(*) FROM movie_file WHERE kept)"), ==, 2);

	/* The run has the choice now: the same selection asked for with it, not
	 * started yet, is this run. */
	reply = post_as(fx, fx->admin, "/conversions/runs", chosen_form);
	{
		g_autofree gchar *again = g_strdup_printf("%s?done=exists&at=run-controls#run-controls", path);

		expect_redirect(&reply, again);
	}
	/* The same selection without the choice is another run; and anything
	 * but the tick is no choice. */
	{
		g_autofree gchar *odd = g_strdup_printf("%s&convert_kept=1", form);

		busy = plan(fx, odd);
		g_assert_cmpint(busy, !=, run);
		g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, busy), ==,
			"false");
		list(fx, busy);
	}
	/* Made with the choice: the kept files are listed from the start. */
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "root", &error));
		g_assert_no_error(error);
	}
	chosen = plan(fx, chosen_form);
	g_assert_cmpint(chosen, !=, run);
	list(fx, chosen);
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text || ' ' || convert_kept_by FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, chosen), ==, "true root");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, chosen), ==, 3);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_reason WHERE run_id = %" G_GINT64_FORMAT, chosen), ==, 0);

	/* Running, then paused with a file in flight: refused, and the row says
	 * what to do instead. */
	{
		g_autoptr(GError) error = NULL;
		g_autofree gchar *busy_path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, busy);
		g_autofree gchar *busy_action = g_strdup_printf("%s/include-kept", busy_path);

		g_assert_true(axis_conversion_runs_start(fx->runs, busy, AXIS_CONVERSION_TRIAL, FALSE, "root", &error));
		g_assert_no_error(error);
		reply = page(fx, busy_path, NULL);
		assert_contains(reply.body, "Pause the run to add these files.");
		assert_lacks(reply.body, "Add these 2 files to the run");
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, busy_action, "");
		g_assert_cmpuint(reply.status, ==, 409);
		axis_test_reply_clear(&reply);
		step(fx);
		g_assert_true(axis_conversion_runs_pause(fx->runs, busy, "root", &error));
		g_assert_no_error(error);
		reply = page(fx, busy_path, NULL);
		assert_contains(reply.body, "You can add these files once nothing of the run is in flight.");
		assert_lacks(reply.body, "Add these 2 files to the run");
		axis_test_reply_clear(&reply);
		reply = post_as(fx, fx->admin, busy_action, "");
		g_assert_cmpuint(reply.status, ==, 409);
		assert_contains(reply.body, "in flight");
		axis_test_reply_clear(&reply);
		g_assert_cmpstr(Q(fx, "SELECT state || ' ' || convert_kept::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT,
			busy), ==, "paused false");
		reply = post_as(fx, fx->admin, "/conversions/runs/999999/include-kept", "");
		g_assert_cmpuint(reply.status, ==, 404);
		axis_test_reply_clear(&reply);
	}
}

/*
 * Spec (conversion-runs, Kept files are converted only by choice): the plan
 * says how many files are kept, with a notice when more than half are; a run
 * whose left-out kept files outnumber its list says so near the top, with the
 * add form while it can take them and, once cancelled, a form that plans the
 * same run again with them; that form makes a run that lists them; no notice
 * when the kept files do not outnumber the list.
 */
static void
test_kept_notice(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	gint64 run;
	gint64 again;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	movie(fx, "Maple Court (2004)", 30);
	keep_movie(fx, "Lantern Hill (2001)");
	keep_movie(fx, "Glass Orchard (2003)");
	keep_movie(fx, "Maple Court (2004)");

	/* The plan: the numbers, a notice, the box beside the files, not ticked. */
	reply = page(fx, "/conversions/runs/new", "runs-new-kept-counts");
	assert_contains(reply.body, "3 of your 4 films are kept by hand. Without this tick the run skips them.");
	assert_contains(reply.body, "More than half of your files are kept");
	assert_lacks(reply.body, "name=\"convert_kept\" checked");
	g_assert_true(strstr(reply.body, "Files Axis keeps") < strstr(reply.body, "Conversion profile"));
	axis_test_reply_clear(&reply);

	/* A run that lists 1 and leaves out 3 kept: the notice, the add form. */
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	reply = page(fx, path, "run-kept-notice");
	assert_contains(reply.body, "id=\"run-kept-notice\"");
	assert_contains(reply.body, "This run leaves out 3 files that Axis keeps, and lists 1.");
	assert_contains(reply.body, "To convert only the first 100, enter 100 here before you start.");
	assert_contains(reply.body, "Add these 3 files to the run");
	assert_lacks(reply.body, "Plan a new run with the same files and profile that includes kept files");
	axis_test_reply_clear(&reply);

	/* Cancelled: the add form is gone, the plan-again form is there. */
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_conversion_runs_cancel(fx->runs, run, "root", &error));
		g_assert_no_error(error);
	}
	reply = page(fx, path, "run-kept-notice-cancelled");
	assert_contains(reply.body, "This run leaves out 3 files that Axis keeps, and lists 1.");
	assert_contains(reply.body, "Plan a new run with the same files and profile that includes kept files");
	assert_contains(reply.body, "name=\"scope\" value=\"movies\"");
	assert_contains(reply.body, "name=\"convert_kept\" value=\"yes\"");
	assert_lacks(reply.body, "/include-kept\" ");
	axis_test_reply_clear(&reply);

	/* What the form posts makes a run that lists the kept files too. */
	{
		g_autofree gchar *posted = g_strdup_printf("%s&convert_kept=yes", form);

		again = plan(fx, posted);
	}
	list(fx, again);
	g_assert_cmpstr(Q(fx, "SELECT convert_kept::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, again), ==, "true");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, again), ==, 4);
	{
		g_autofree gchar *again_path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, again);

		reply = page(fx, again_path, NULL);
		assert_lacks(reply.body, "id=\"run-kept-notice\"");
		axis_test_reply_clear(&reply);
	}
}

/*
 * Spec (conversion-execution, A kept file is converted only by choice): the
 * confirmation of a replacement of a kept file that nothing else holds back
 * offers the choice as a tick of its own, not ticked; without the tick the
 * request is refused by the condition, with it the conversion is asked for
 * and carries the choice; only an administrator may.
 */
static void
test_kept_single(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *new_replace = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *ticked = NULL;
	AxisTestReply reply;
	gint64 file;
	gint64 other;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	file = keep_movie(fx, "Lantern Hill (2001)");
	other = axis_test_scenario_file(&fx->view, fx->movies, "Copper Road (2002)/Copper Road (2002).mkv");
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);

	new_replace = g_strdup_printf("/conversions/new?file=%" G_GINT64_FORMAT "&revision=%" G_GINT64_FORMAT
		"&outcome=replace", file, fx->space_saver);
	reply = page(fx, new_replace, "new-replace-kept");
	assert_contains(reply.body, "Kept by hand: Axis does not replace this file.");
	assert_contains(reply.body, "Also convert files Axis keeps");
	assert_contains(reply.body, "A file kept by hand is re-encoded in place after every check passes. It stays kept");
	assert_contains(reply.body, "name=\"convert_kept\"");
	assert_lacks(reply.body, "name=\"convert_kept\" checked");
	assert_contains(reply.body, "I understand: the original will be deleted");
	assert_lacks(reply.body, "This conversion cannot start now");
	axis_test_reply_clear(&reply);
	/* A file that is not kept is not offered it. */
	{
		g_autofree gchar *plain = g_strdup_printf("/conversions/new?file=%" G_GINT64_FORMAT "&revision=%" G_GINT64_FORMAT
			"&outcome=replace", other, fx->space_saver);

		reply = page(fx, plain, NULL);
		assert_lacks(reply.body, "convert_kept");
		axis_test_reply_clear(&reply);
	}

	form = g_strdup_printf("file=%" G_GINT64_FORMAT "&revision=%" G_GINT64_FORMAT "&outcome=replace&confirm=yes", file,
		fx->space_saver);
	ticked = g_strdup_printf("%s&convert_kept=yes", form);
	/* Without the tick: refused by the condition. */
	reply = post_as(fx, fx->admin, "/conversions", form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Kept by hand: Axis does not replace this file.");
	axis_test_reply_clear(&reply);
	/* Not a viewer's, nor without the token. */
	reply = post_as(fx, fx->viewer, "/conversions", ticked);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/conversions", fx->admin, NULL, ticked);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion"), ==, 0);

	reply = post_as(fx, fx->admin, "/conversions", ticked);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT outcome || ' ' || convert_kept::text || ' ' || requested_by FROM conversion"
		" WHERE file_id = %" G_GINT64_FORMAT, file), ==, "replace true root");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM movie_file WHERE file_id = %" G_GINT64_FORMAT " AND kept", file), ==, 1);
	reply = page(fx, "/conversions/1", NULL);
	assert_contains(reply.body, "Asked for with the choice to convert kept files: if the file is kept by hand, it is "
		"converted "
		"in place and stays kept.");
	axis_test_reply_clear(&reply);
}

/* ── Progress bars ──────────────────────────────────────────────── */

/*
 * The figures of a conversion in flight and their words, at their edges: a
 * fraction reported past the end is the end; one that is not a number is
 * nothing known; a speed below once real time has two decimals, and one
 * too small to say is not said; the time left of an enormous figure is a
 * year at most.  A bar of a value that is not a number is at 0, and of a
 * max that is not above 0 is of 1.
 */
static void
test_progress_figures(void)
{
	AxisConversionProgress p;
	HtmxNode *bar;
	gchar *text;

	axis_conversion_progress("encoding", "trial", "running", 1.2, 120, NULL, -1.0, -1, 600000, &p);
	g_assert_cmpstr(p.stage, ==, "encoding");
	g_assert_cmpfloat(p.fraction, ==, 1.0);
	g_assert_cmpint(p.left_s, ==, 0);
	g_assert_cmpfloat_with_epsilon(p.speed, 5.0, 1e-9);
	text = axis_web_conversions_progress_text(&p);
	g_assert_cmpstr(text, ==, "Encoding: 100%, 5.0 times real time");
	g_free(text);

	axis_conversion_progress("encoding", "trial", "running", NAN, 120, NULL, -1.0, -1, 600000, &p);
	g_assert_cmpfloat(p.fraction, ==, -1.0);
	g_assert_cmpfloat(p.speed, ==, -1.0);
	text = axis_web_conversions_progress_text(&p);
	g_assert_cmpstr(text, ==, "Encoding: no progress reported yet");
	g_free(text);

	/* 4 percent of a ten-minute source in ten minutes. */
	axis_conversion_progress("encoding", "trial", "running", 0.04, 600, NULL, -1.0, -1, 600000, &p);
	text = axis_web_conversions_progress_text(&p);
	g_assert_cmpstr(text, ==, "Encoding: 4%, 0.04 times real time, about 4 hours left");
	g_free(text);

	/* 1 percent of a one-second source in an hour: too slow to say. */
	axis_conversion_progress("encoding", "trial", "running", 0.01, 3600, NULL, -1.0, -1, 1000, &p);
	g_assert_cmpfloat(p.speed, >, 0.0);
	text = axis_web_conversions_progress_text(&p);
	g_assert_cmpstr(text, ==, "Encoding: 1%, about 99 hours left");
	g_free(text);

	/* Checks running for an age: a year left at most, and no speed. */
	axis_conversion_progress("verifying", "replace", NULL, -1.0, -1, "running", 0.01, G_MAXINT64 / 2, 600000, &p);
	g_assert_cmpstr(p.stage, ==, "checking");
	g_assert_cmpint(p.left_s, ==, G_GINT64_CONSTANT(31622400));
	g_assert_cmpfloat(p.speed, ==, -1.0);
	text = axis_web_conversions_progress_text(&p);
	g_assert_cmpstr(text, ==, "Checking: 1%, about 8784 hours left");
	g_free(text);

	bar = axis_web_conversions_bar(NAN, 0.0, "Nothing known");
	text = htmx_element_render(HTMX_ELEMENT(bar));
	assert_contains(text, " max=\"1\"");
	assert_contains(text, " value=\"0\"");
	g_free(text);
	g_object_unref(bar);
}

/*
 * The <progress> element of @body named @label (its accessible name) has
 * @max and @value as its attributes (in whatever order they are written), or
 * neither when @max is NULL: a bar without a value is indeterminate.  The
 * same words stand beside it as text.
 */
static void
assert_bar(
	const gchar *body,
	const gchar *label,
	const gchar *max,
	const gchar *value
){
	g_autofree gchar *plain = axis_test_web_unbroken(body);
	g_autofree gchar *name = g_strdup_printf("aria-label=\"%s\"", label);
	g_autofree gchar *words = g_strdup_printf("<span class=\"conversion-progress-text\">%s</span>", label);
	g_autofree gchar *tag = NULL;
	const gchar *at = strstr(plain, name);
	const gchar *open;
	const gchar *close;

	if (at == NULL)
		g_error("expected a bar named '%s' in:\n%s", label, body);
	for (open = at; open > plain && *open != '<'; open--)
		;
	close = strchr(at, '>');
	g_assert_nonnull(close);
	tag = g_strndup(open, (gsize)(close - open + 1));
	if (!g_str_has_prefix(tag, "<progress "))
		g_error("'%s' names %s, not a progress element", label, tag);
	if (max == NULL) {
		if (strstr(tag, "value=") != NULL || strstr(tag, "max=") != NULL)
			g_error("the bar '%s' should have no value (indeterminate): %s", label, tag);
	} else {
		g_autofree gchar *max_attr = g_strdup_printf(" max=\"%s\"", max);
		g_autofree gchar *value_attr = g_strdup_printf(" value=\"%s\"", value);

		if (strstr(tag, max_attr) == NULL || strstr(tag, value_attr) == NULL)
			g_error("the bar '%s' should be %s of %s: %s", label, value, max, tag);
	}
	if (strstr(plain, words) == NULL)
		g_error("expected the words '%s' beside the bar in:\n%s", label, body);
}

/* Half way after two minutes of a ten-minute source. */
#define HALF "Encoding: 50%, 2.5 times real time, about 2 minutes left"

/* The encode job of @conversion as a worker has it now: running since
 * @seconds ago, having reported @progress ("NULL" for nothing yet). */
static void
job_running(
	Fixture     *fx,
	gint64       conversion,
	gint         seconds,
	const gchar *progress
){
	sql(fx, "UPDATE conversion SET state = 'encoding' WHERE id = %" G_GINT64_FORMAT, conversion);
	sql(fx, "UPDATE job SET state = 'running', attempts = 1, lease_token = coalesce(lease_token, gen_random_uuid()),"
		" lease_expires_at = now() + interval '1 hour', started_at = now() - interval '%d seconds', progress = %s,"
		" progress_message = CASE WHEN %s IS NULL THEN NULL ELSE 'converting: ' || round(%s * 100) || '%% of the source"
		" read' END WHERE id = (SELECT job_id FROM conversion WHERE id = %" G_GINT64_FORMAT ")", seconds, progress,
		progress, progress, conversion);
}

/*
 * Spec (conversion-execution, Progress that can be seen; conversion-runs, A
 * run's progress as bars): a conversion in flight has a progress bar with
 * its words beside it and as its name: no value (indeterminate) while
 * nothing is known, the percent of 100 at 0, in the middle and at the end,
 * the speed and the time left once they can be worked out, the stage in
 * words; the block asks for itself again while the conversion is in flight
 * and not after; the Latest conversions table and a run's page carry the
 * same bar, and the run's page a bar of its files and one of what it saved.
 */
static void
test_progress(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *run_path = NULL;
	g_autofree gchar *status = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *progress = NULL;
	AxisTestReply reply;
	gint64 conversion;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	run_path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	status = g_strdup_printf("%s/status", run_path);

	/* A run that has not started: its files as a bar at nothing of two. */
	reply = get_as(fx, fx->admin, status);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_bar(reply.body, "0 of 2 files settled (0%)", "2", "0");
	axis_test_reply_clear(&reply);

	g_assert_true(axis_conversion_runs_start(fx->runs, run, AXIS_CONVERSION_TRIAL, FALSE, "root", &error));
	g_assert_no_error(error);
	step(fx);
	conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run);
	g_assert_cmpint(conversion, >, 0);
	/* Ten minutes of source from here on, so that a speed can be worked out
	 * (the files were listed and asked for as the second they are). */
	sql(fx, "UPDATE media_info SET duration_ms = 600000");
	one = g_strdup_printf("/conversions/%" G_GINT64_FORMAT, conversion);
	progress = g_strdup_printf("%s/progress", one);

	/* Only an administrator's. */
	reply = get_as(fx, fx->viewer, progress);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* A conversion that is not there: a block that asks for nothing more
	 * (htmx swaps no error, so an error would be asked for again). */
	reply = get_as(fx, fx->admin, "/conversions/999999/progress");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"conversion-progress\"");
	assert_contains(reply.body, "There is no such conversion any more.");
	assert_lacks(reply.body, "hx-get");
	assert_lacks(reply.body, "<html");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/conversions/0/progress");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "hx-get");
	axis_test_reply_clear(&reply);

	/* Waiting for a worker: nothing is known, the bar has no value. */
	reply = get_as(fx, fx->admin, progress);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "<html");
	assert_contains(reply.body, "id=\"conversion-progress\"");
	assert_contains(reply.body, "hx-trigger=\"every 5s\"");
	assert_contains(reply.body, "hx-swap=\"outerHTML\"");
	assert_bar(reply.body, "Waiting for a worker", NULL, NULL);
	axis_test_reply_clear(&reply);

	/* Taken by a worker that has reported nothing yet: indeterminate. */
	job_running(fx, conversion, 120, "NULL");
	reply = get_as(fx, fx->admin, progress);
	assert_bar(reply.body, "Encoding: no progress reported yet", NULL, NULL);
	assert_lacks(reply.body, "value=");
	axis_test_reply_clear(&reply);

	/* 0 percent: a value, of 100. */
	job_running(fx, conversion, 120, "0");
	reply = get_as(fx, fx->admin, progress);
	assert_bar(reply.body, "Encoding: 0%", "100", "0");
	axis_test_reply_clear(&reply);

	/* Half way after two minutes: 2.5 times real time, about two minutes left. */
	job_running(fx, conversion, 120, "0.5");
	reply = get_as(fx, fx->admin, progress);
	assert_bar(reply.body, HALF, "100", "50");
	assert_contains(reply.body, "converting: 50% of the source read");
	axis_test_reply_clear(&reply);
	/* The same on the conversion's page, in the Latest conversions table and
	 * its fragment, and on the run's page for the file in flight. */
	reply = page(fx, one, "conversion-encoding");
	assert_contains(reply.body, "id=\"conversion-progress\"");
	assert_bar(reply.body, HALF, "100", "50");
	axis_test_reply_clear(&reply);
	reply = page(fx, "/conversions", "conversions-encoding");
	assert_contains(reply.body, "id=\"conversions-latest\"");
	assert_contains(reply.body, "hx-get=\"/conversions/latest\"");
	assert_contains(reply.body, "hx-trigger=\"every 15s\"");
	assert_bar(reply.body, HALF, "100", "50");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/conversions/latest");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "<html");
	assert_contains(reply.body, "id=\"conversions-latest\"");
	assert_bar(reply.body, HALF, "100", "50");
	axis_test_web_assert_tables(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/conversions/latest");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, status);
	assert_contains(reply.body, "Files being converted or checked now");
	assert_bar(reply.body, HALF, "100", "50");
	assert_bar(reply.body, "0 of 2 files settled (0%)", "2", "0");
	axis_test_reply_clear(&reply);

	/* All of the source read. */
	job_running(fx, conversion, 120, "1");
	reply = get_as(fx, fx->admin, progress);
	assert_bar(reply.body, "Encoding: 100%, 5.0 times real time", "100", "100");
	assert_lacks(reply.body, " left");
	axis_test_reply_clear(&reply);

	/* Being checked, then being put aside: the stage in words. */
	sql(fx, "UPDATE job SET state = 'succeeded', lease_token = NULL, lease_expires_at = NULL, finished_at = now()"
		" WHERE id = (SELECT job_id FROM conversion WHERE id = %" G_GINT64_FORMAT ")", conversion);
	sql(fx, "UPDATE conversion SET state = 'verifying' WHERE id = %" G_GINT64_FORMAT, conversion);
	reply = get_as(fx, fx->admin, progress);
	assert_bar(reply.body, "Checking: no progress reported yet", NULL, NULL);
	assert_contains(reply.body, "hx-trigger=\"every 5s\"");
	axis_test_reply_clear(&reply);
	sql(fx, "UPDATE conversion SET state = 'placing' WHERE id = %" G_GINT64_FORMAT, conversion);
	reply = get_as(fx, fx->admin, progress);
	assert_bar(reply.body, "Keeping the trial aside", NULL, NULL);
	axis_test_reply_clear(&reply);

	/* Ended: the block asks for nothing more, and points at the page. */
	sql(fx, "INSERT INTO conversion_check (conversion_id, number, result, detail) SELECT %" G_GINT64_FORMAT ", n,"
		" 'passed', 'as planned' FROM generate_series(1, 10) n", conversion);
	sql(fx, "UPDATE conversion SET state = 'done', finished_at = now(), output_size = src_size / 2,"
		" output_reported = src_size / 2, trial_name = 'trial-1.mkv', trial_state = 'kept', checks_version = "
		G_STRINGIFY(AXIS_CONVERSION_CHECKS_VERSION) " WHERE id = %" G_GINT64_FORMAT, conversion);
	reply = get_as(fx, fx->admin, progress);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"conversion-progress\"");
	assert_contains(reply.body, "The conversion is no longer in flight");
	assert_lacks(reply.body, "hx-get");
	assert_lacks(reply.body, "<progress");
	axis_test_reply_clear(&reply);
	/* Its page has no bar, and the table asks for nothing while no other
	 * conversion is in flight. */
	reply = page(fx, one, NULL);
	assert_lacks(reply.body, "<progress");
	assert_lacks(reply.body, "no longer in flight");
	axis_test_reply_clear(&reply);

	/* The run: one file settled of two, and what it saved against the
	 * estimate, as bars with their words. */
	sql(fx, "UPDATE conversion_run SET state = 'paused', pause_code = 'person', pause_text = 'Paused in a test.',"
		" paused_at = now(), paused_by = 'root' WHERE id = %" G_GINT64_FORMAT, run);
	step(fx);
	reply = get_as(fx, fx->admin, "/conversions/latest");
	assert_lacks(reply.body, "hx-get");
	assert_lacks(reply.body, "<progress");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, status);
	assert_bar(reply.body, "1 of 2 files settled (50%)", "2", "1");
	/* What it saved, of what was estimated for the whole list, as a percent. */
	{
		g_autofree gchar *saved = axis_size_format((guint64)N(fx, "SELECT sum(size - result_size) FROM"
			" conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND state = 'done'", run));
		g_autofree gchar *estimate = axis_size_format((guint64)N(fx, "SELECT sum(size - mid) FROM conversion_run_entry"
			" WHERE run_id = %" G_GINT64_FORMAT, run));
		g_autofree gchar *label = g_strdup_printf("%s saved of about %s estimated (as trials, nothing replaced)", saved,
			estimate);
		g_autofree gchar *percent = g_strdup_printf("%" G_GINT64_FORMAT, N(fx, "SELECT least((SELECT sum(size -"
			" result_size) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT " AND state = 'done'),"
			" sum(size - mid)) * 100 / sum(size - mid) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run,
			run));

		assert_bar(reply.body, label, "100", percent);
	}
	axis_test_reply_clear(&reply);
	/* A cap of one file: the bar is of the files within it. */
	{
		AxisConversionRunLimits limits;

		memset(&limits, 0, sizeof(limits));
		limits.at_once = 1;
		limits.cap_files = 1;
		limits.window_start = limits.window_end = -1;
		g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "root", &error));
		g_assert_no_error(error);
	}
	reply = get_as(fx, fx->admin, status);
	assert_bar(reply.body, "1 of 1 files within its caps settled (100%)", "1", "1");
	axis_test_reply_clear(&reply);
	/* The dashboard's card of the run carries the same bar. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_bar(reply.body, "1 of 1 files within its caps settled (100%)", "1", "1");
	axis_test_reply_clear(&reply);
}

/*
 * Spec (conversion-runs, Kept files added to a run): on a run that replaces
 * originals, "Add these N files to the run" says that their N originals are
 * replaced by their converted files once every check passes, with the
 * sentence and the box of the switch to replacing; a form without the tick
 * is refused and nothing changes; with it the files are added, each with
 * who confirmed it, and the run waits, paused, its Resume saying how many
 * originals it will replace.  On a run of trials the row says that they are
 * added as trials, with no box.
 */
static void
test_kept_replacing(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *done = NULL;
	g_autofree gchar *trials_path = NULL;
	AxisTestReply reply;
	gint64 run;
	gint64 trials;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	keep_movie(fx, "Lantern Hill (2001)");
	keep_movie(fx, "Glass Orchard (2003)");
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);

	/* A run that replaces originals, paused after its one file. */
	run = plan(fx, form);
	list(fx, run);
	g_assert_true(axis_conversion_runs_start(fx->runs, run, AXIS_CONVERSION_REPLACE, TRUE, "root", &error));
	g_assert_no_error(error);
	step(fx);
	g_assert_true(axis_conversion_runs_pause(fx->runs, run, "root", &error));
	g_assert_no_error(error);
	sql(fx, "INSERT INTO conversion_check (conversion_id, number, result, detail) SELECT c.id, n, 'passed', 'as planned'"
		" FROM conversion c, generate_series(1, 10) n WHERE c.run_id = %" G_GINT64_FORMAT, run);
	sql(fx, "UPDATE conversion SET state = 'done', finished_at = now(), output_size = src_size / 2,"
		" output_reported = src_size / 2, checks_version = " G_STRINGIFY(AXIS_CONVERSION_CHECKS_VERSION) " WHERE run_id = %"
		G_GINT64_FORMAT, run);
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || outcome FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"paused replace");

	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	action = g_strdup_printf("%s/include-kept", path);
	reply = page(fx, path, "run-kept-replacing");
	assert_contains(reply.body, "This run replaces originals. If you add these 2 files, their 2 originals are replaced "
		"by their converted files once every check passes. They stay kept, so Axis still does not replace them with "
		"another release. The run waits, paused, until you resume it.");
	assert_contains(reply.body, "For each file: The original will be deleted after the new file has passed every check");
	assert_contains(reply.body, "I understand: the originals will be deleted");
	assert_contains(reply.body, "name=\"confirm\"");
	assert_contains(reply.body, "Add these 2 files to the run");
	/* Nothing waits within its caps: the plain label, no figure of zero. */
	assert_lacks(reply.body, "replacing up to");
	assert_contains(reply.body, "Resume the run");
	assert_lacks(reply.body, "They are added as trials");
	axis_test_reply_clear(&reply);

	/* Without the tick (a form forged without it, or anything but the
	 * tick): refused, and nothing changes. */
	reply = post_as(fx, fx->admin, action, "");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "This run replaces originals");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "confirm=on");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || convert_kept::text || ' ' || coalesce(relist_state, '-')"
		" FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "paused false -");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==, 1);

	/* With it: added, each with who confirmed it; the run waits. */
	reply = post_as(fx, fx->admin, action, "confirm=yes");
	done = g_strdup_printf("%s?done=kept&at=run-left-out#run-left-out", path);
	expect_redirect(&reply, done);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || relist_state || ' ' || convert_kept_by FROM conversion_run WHERE id = %"
		G_GINT64_FORMAT, run), ==, "listing paused root");
	list(fx, run);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND confirmed_by = 'root' AND confirmed_at IS NOT NULL AND state = 'waiting'", run), ==, 2);
	reply = page(fx, path, "run-kept-replacing-added");
	assert_contains(reply.body, "Resume the run, replacing up to 2 originals");
	assert_contains(reply.body, "The run replaces originals: resuming it replaces up to 2 originals, the files of the "
		"list that wait within its caps, each once every check passes.");
	assert_contains(reply.body, "Paused by root.");
	assert_lacks(reply.body, "Add these");
	axis_test_reply_clear(&reply);
	step(fx);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion WHERE run_id = %" G_GINT64_FORMAT, run), ==, 1);

	/* A run of trials, paused with nothing in flight (its version is proven
	 * already, so it pauses itself for the switch to replacing): added as
	 * trials. */
	sql(fx, "DELETE FROM conversion_memory");
	trials = plan(fx, form);
	g_assert_cmpint(trials, !=, run);
	list(fx, trials);
	g_assert_true(axis_conversion_runs_start(fx->runs, trials, AXIS_CONVERSION_TRIAL, FALSE, "root", &error));
	g_assert_no_error(error);
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || outcome FROM conversion_run WHERE id = %" G_GINT64_FORMAT, trials), ==,
		"paused trial");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", trials), ==, 0);
	trials_path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, trials);
	sql(fx, "UPDATE conversion_run SET pause_code = 'person', pause_text = 'Paused in a test.' WHERE id = %" G_GINT64_FORMAT,
		trials);
	reply = page(fx, trials_path, "run-kept-trials");
	assert_contains(reply.body, "They are added as trials: each is converted and checked, and the converted file is kept "
		"aside to be played. The library is not touched. The run waits, paused, until you resume it.");
	assert_contains(reply.body, "Add these 2 files to the run");
	assert_lacks(reply.body, "This run replaces originals");
	assert_lacks(reply.body, "replacing up to");
	axis_test_reply_clear(&reply);

	/* The same run, paused for its profile to be proven: the add form says
	 * that the files are trials now and are replaced like the rest after the
	 * switch, which asks again. */
	sql(fx, "UPDATE conversion_run SET pause_code = 'proven' WHERE id = %" G_GINT64_FORMAT, trials);
	reply = page(fx, trials_path, "run-kept-trials-proven");
	assert_contains(reply.body, "They are added as trials now");
	assert_contains(reply.body, "for its profile to be proven");
	assert_contains(reply.body, "these files are replaced like the rest, and that form asks again, with the numbers.");
	assert_lacks(reply.body, "The library is not touched. The run waits, paused, until you resume it.");
	/* No kept file in the list yet: the switch form says so. */
	assert_contains(reply.body, "0 of them files Axis keeps");
	axis_test_reply_clear(&reply);

	/* Add them (as trials, no tick), then look at the switch again. */
	g_free(action);
	action = g_strdup_printf("%s/include-kept", trials_path);
	reply = post_as(fx, fx->admin, action, "");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	list(fx, trials);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND convert_kept", trials), ==, 2);
	sql(fx, "UPDATE conversion_run SET pause_code = 'person', pause_text = 'Paused in a test.' WHERE id = %" G_GINT64_FORMAT,
		trials);
	{
		g_autofree gchar *count = g_strdup_printf("This run will replace up to %" G_GINT64_FORMAT " originals, 2 of them "
			"files Axis keeps, each once every check of its converted file passes. A replaced original cannot be brought "
			"back.", N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND (state = 'waiting' OR (state = 'done' AND outcome = 'trial'))", trials));

		reply = page(fx, trials_path, "run-kept-trials-switch");
		assert_contains(reply.body, count);
		assert_contains(reply.body, "name=\"kept_seen\"");
		axis_test_reply_clear(&reply);
	}

	/* A tick given on a page that showed fewer kept files (or none) is
	 * refused, and the run stays as it was. */
	g_free(action);
	action = g_strdup_printf("%s/replace", trials_path);
	reply = post_as(fx, fx->admin, action, "confirm=yes&kept_seen=1");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "were added to the run since this page was drawn");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT state || ' ' || outcome FROM conversion_run WHERE id = %" G_GINT64_FORMAT, trials), ==,
		"paused trial");

	/* With the count the person saw, it switches. */
	reply = post_as(fx, fx->admin, action, "confirm=yes&kept_seen=2");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT outcome FROM conversion_run WHERE id = %" G_GINT64_FORMAT, trials), ==, "replace");
}

/* ── Needs attention: held work, versions that wait ─────────────── */

/* The page "Needs attention" as the administrator sees it after a
 * reading. */
static gchar *
notices_now(Fixture *fx)
{
	AxisTestReply reply;
	gchar *body;

	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return body;
}

/* Spec (attention): Conversion work held (attention-missing-sources).  No
 * notice while nothing waits for it; "Waiting for you" while a job of
 * conversion work or a started run waits; gone with the resume. */
static void
test_held_work(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *idle = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *both = NULL;
	g_autofree gchar *resumed = NULL;
	gboolean was_held = FALSE;

	axis_conversions_hold_after_start(fx->conv);
	g_assert_true(axis_conversions_is_held(fx->conv, NULL));
	idle = notices_now(fx);
	assert_lacks(idle, "Conversion work has been paused");

	sql(fx, "INSERT INTO job (kind, queue, max_attempts) VALUES ('" AXIS_WORKER_KIND_CONVERT "', 'worker', 1)");
	one = notices_now(fx);
	assert_contains(one, "id=\"attention-waiting\"");
	assert_contains(one, "Conversion work has been paused since Axis started, as the setting &quot;Conversion work "
		"waits after a restart&quot; says: 1 conversion job waits until you select Resume conversion work on the "
		"Conversions page.");
	assert_contains(one, "<a href=\"/conversions\">Open Conversions</a>");

	sql(fx, "INSERT INTO conversion_run (revision_id, scope, scope_text, created_by, state, started_at, started_by)"
		" VALUES (%" G_GINT64_FORMAT ", 'movies', 'Every movie', 'root', 'running', now(), 'root')", fx->space_saver);
	both = notices_now(fx);
	assert_contains(both, "says: 1 conversion job and 1 conversion run wait until you select Resume");

	g_assert_true(axis_conversions_resume(fx->conv, "root", &was_held, &error));
	g_assert_no_error(error);
	g_assert_true(was_held);
	resumed = notices_now(fx);
	assert_lacks(resumed, "Conversion work has been paused");
}

/* A trial of the space saver's current version on the file at @rel, in
 * @state, its ten checks passed when it is done.  Returns its id. */
static gint64
add_trial(
	Fixture     *fx,
	const gchar *rel,
	const gchar *state,
	gint         failed_check
){
	g_autofree gchar *check = failed_check > 0 ? g_strdup_printf("%d", failed_check) : g_strdup("NULL");
	gint64 id = N(fx, "INSERT INTO conversion (file_id, volume_id, root_id, root_path, rel_path, new_rel_path,"
		" container, revision_id, outcome, state, requested_by, verdict, src_size, src_mtime_sec, src_mtime_nsec,"
		" src_ctime_sec, src_ctime_nsec, src_inode, src_nlink, failed_check, finished_at, checks_version) SELECT f.id,"
		" f.volume_id, f.root_id, 'Movies', f.rel_path, f.rel_path, 'mkv', %" G_GINT64_FORMAT ", 'trial', '%s', 'root',"
		" 'safe', f.size, 0, 0, 0, 0, f.inode, 1, %s, now(), " G_STRINGIFY(AXIS_CONVERSION_CHECKS_VERSION)
		" FROM library_file f WHERE f.root_id = %" G_GINT64_FORMAT
		" AND f.rel_path = '%s' RETURNING id", fx->space_saver, state, check, fx->movies, rel);

	if (g_strcmp0(state, "done") == 0)
		sql(fx, "INSERT INTO conversion_check (conversion_id, number, result, detail) SELECT %" G_GINT64_FORMAT ", n,"
			" 'passed', 'as planned' FROM generate_series(1, 10) n", id);
	return id;
}

/* Spec (attention): A profile version waiting to be proved; A rejected
 * trial (attention-missing-sources).  Proved: gone; a rejected trial keeps
 * the version from proof and is its own notice until it is set aside. */
static void
test_versions_waiting(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *short_of = NULL;
	g_autofree gchar *enough = NULL;
	g_autofree gchar *rejected = NULL;
	g_autofree gchar *aside = NULL;
	g_autofree gchar *proven = NULL;
	g_autofree gchar *prove = NULL;
	g_autofree gchar *open = NULL;
	gint64 first;
	gint64 second;
	gint64 bad;

	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_PROVE_TRIALS, "2", &error));
	g_assert_no_error(error);
	put_video(fx, fx->movies, "Harbour Lights (2001)/Harbour Lights (2001).mkv", 8.0, -1, 0);
	put_video(fx, fx->movies, "Copper Bell (2002)/Copper Bell (2002).mkv", 8.0, -1, 0);
	put_video(fx, fx->movies, "Gull Rock (2003)/Gull Rock (2003).mkv", 8.0, -1, 0);
	first = add_trial(fx, "Harbour Lights (2001)/Harbour Lights (2001).mkv", "done", 0);
	short_of = notices_now(fx);
	assert_lacks(short_of, "waits for you to prove it");

	second = add_trial(fx, "Copper Bell (2002)/Copper Bell (2002).mkv", "done", 0);
	enough = notices_now(fx);
	assert_contains(enough, "id=\"attention-waiting\"");
	assert_contains(enough, "</bdi><span> passed 2 trials on different files and waits for you to prove it, after playing "
		"its trial files. Until then it makes trials only, and replaces no file.</span>");
	prove = g_strdup_printf("<a href=\"/conversions/prove/%" G_GINT64_FORMAT "\">Open the proving page</a>",
		fx->space_saver);
	assert_contains(enough, prove);

	/* A trial rejected by a check of the converted file: the version cannot
	 * be proven, and that is the notice. */
	bad = add_trial(fx, "Gull Rock (2003)/Gull Rock (2003).mkv", "rejected", 5);
	rejected = notices_now(fx);
	assert_lacks(rejected, "waits for you to prove it");
	assert_contains(rejected, "</bdi><span> has a trial rejected by a check of the converted file, so it cannot be "
		"proven. Look at the trial: set it aside if the profile is not to blame, or change the profile.</span>");
	open = g_strdup_printf("<a href=\"/conversions/%" G_GINT64_FORMAT "\">Open the trial</a>", bad);
	assert_contains(rejected, open);

	sql(fx, "UPDATE conversion SET set_aside_at = now(), set_aside_by = 'root', set_aside_reason = 'A check found"
		" wrong since.' WHERE id = %" G_GINT64_FORMAT, bad);
	aside = notices_now(fx);
	assert_lacks(aside, "rejected by a check");
	assert_contains(aside, "waits for you to prove it");

	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method, recorded_by, trials) VALUES (%" G_GINT64_FORMAT
		", 'trials', 'root', ARRAY[%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT "]::bigint[])", fx->space_saver, first,
		second);
	proven = notices_now(fx);
	assert_lacks(proven, "waits for you to prove it");
	assert_lacks(proven, "rejected by a check");
}

/* ── Standing runs (standing-conversion-runs) ───────────────────── */

/* The conversions of @run in flight, done as their finish jobs would end
 * them, and the step after. */
static void
finish_asked(
	Fixture *fx,
	gint64   run
){
	sql(fx, "INSERT INTO conversion_check (conversion_id, number, result, detail) SELECT c.id, n, 'passed', 'as planned'"
		" FROM conversion c, generate_series(1, 10) n WHERE c.run_id = %" G_GINT64_FORMAT " AND c.state = 'queued'", run);
	sql(fx, "UPDATE conversion SET state = 'done', finished_at = now(), output_size = src_size / 2,"
		" output_reported = src_size / 2, checks_version = " G_STRINGIFY(AXIS_CONVERSION_CHECKS_VERSION) " WHERE run_id = %"
		G_GINT64_FORMAT " AND state = 'queued'", run);
	step(fx);
}

static void
pick_up(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_conversion_runs_pick_up(fx->runs, NULL, &error));
	g_assert_no_error(error);
}

/*
 * Spec (conversion-runs): A standing run's pages.  Planning offers the tick,
 * and a locked version cannot stand; a standing run ready to start offers
 * replacing only, and says it stands; once its list is done it says it waits
 * for new files, when it last looked, what was taken and what waits; a
 * standing run whose version cannot replace any more is a notice that says
 * so; switched off, it takes no new file and finishes.
 */
static void
test_standing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *notices = NULL;
	AxisTestReply reply;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	reply = page(fx, "/conversions/runs/new", NULL);
	assert_contains(reply.body, "Keep this run standing: convert the files that arrive later too");
	assert_contains(reply.body, "Before a standing run takes a new file, wait");
	axis_test_reply_clear(&reply);
	/* A locked version cannot stand. */
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT "&standing=yes", fx->space_saver);
	reply = post_as(fx, fx->admin, "/conversions/runs", form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "only a run with a proven version can stand");
	axis_test_reply_clear(&reply);

	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	g_assert_cmpstr(Q(fx, "SELECT standing::text FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "true");
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	reply = page(fx, path, "run-standing-ready");
	assert_contains(reply.body, "Files that arrive later");
	assert_contains(reply.body, "Standing: it takes the movies and episodes that arrive in its library folders after its "
		"list was made");
	assert_contains(reply.body, "and has been in the library for 2 days");
	assert_contains(reply.body, "A standing run replaces originals: the files that arrive later are converted with no one "
		"looking at them first.");
	assert_lacks(reply.body, "Start with trials");
	assert_contains(reply.body, "Start replacing originals");
	assert_contains(reply.body, "Switch standing off");
	axis_test_reply_clear(&reply);
	reply = page(fx, "/conversions/runs", NULL);
	assert_contains(reply.body, "<small> Standing</small>");
	axis_test_reply_clear(&reply);

	action = g_strdup_printf("%s/start", path);
	reply = post_as(fx, fx->admin, action, "outcome=trial");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "A standing run replaces originals");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "outcome=replace&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	step(fx);
	finish_asked(fx, run);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "idle");
	pick_up(fx);

	/* Done with its list: it waits for new files. */
	reply = page(fx, path, "run-standing-idle");
	assert_contains(reply.body, "Waiting for new files");
	assert_contains(reply.body, "Waiting for new files: every file of its list is done or was skipped.");
	assert_contains(reply.body, "Last looked");
	assert_contains(reply.body, "0 added to the list.");
	assert_contains(reply.body, "0 files added since its list was made, 0 of them converted");
	assert_contains(reply.body, "Pause the run");
	assert_lacks(reply.body, "Resume the run");
	axis_test_reply_clear(&reply);
	/* Its facts come with the statements the page reads anyway. */
	g_assert_cmpuint(statements_for(fx, path, "Last looked"), <=, 16);

	/* A movie arrives: it waits for its quiet period, and the page says
	 * until when. */
	movie(fx, "Night Ferry (2005)", 20);
	pick_up(fx);
	reply = page(fx, path, "run-standing-waiting");
	assert_contains(reply.body, "0 added to the list; 1 waits for the time a new file is left alone after it arrives "
		"(the first can be taken from");
	axis_test_reply_clear(&reply);
	/* Over: taken, converted, and the page counts it. */
	sql(fx, "UPDATE library_file SET created_at = now() - interval '3 days', content_changed_at = now() - interval"
		" '3 days' WHERE rel_path LIKE 'Night Ferry%%'");
	pick_up(fx);
	step(fx);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "running");
	finish_asked(fx, run);
	reply = page(fx, path, NULL);
	assert_contains(reply.body, "1 file added since its list was made, 1 of them converted");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *unit = g_strdup_printf("%s/units/2", path);

		reply = page(fx, unit, NULL);
		assert_contains(reply.body, "<small> Added ");
		axis_test_reply_clear(&reply);
	}

	/* Its version cannot replace any more: the notice says so. */
	sql(fx, "DELETE FROM conversion_profile_proof WHERE revision_id = %" G_GINT64_FORMAT, fx->space_saver);
	pick_up(fx);
	notices = notices_now(fx);
	assert_contains(notices, " paused itself: its profile version cannot replace files any more. Open it to see why; "
		"resuming does not help: make a new run with the current version.");
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);

	/* Switched off: it takes no new file, and ends with its list. */
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/stop-standing", path);
	reply = post_as(fx, fx->admin, action, "");
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=standing_off&at=run-controls#run-controls", path);

		expect_redirect(&reply, done);
	}
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=standing_off", path);

		reply = page(fx, done, "run-standing-off");
	}
	assert_contains(reply.body, "Standing is switched off: the run takes no new file from now on");
	assert_contains(reply.body, "Not taken: standing was switched off by root");
	assert_lacks(reply.body, "Switch standing off");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, action, "");
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
}

/*
 * Spec (conversion-runs): A standing run held for a person, on its pages.  A
 * look that found more new files at once than Settings allow is a notice that
 * says how many; the run's page lists them, each with Take out, offers no
 * Resume, and one button confirms them: an administrator's, with the token.
 * Confirmed, the run waits for its turn to convert them.  A movie library
 * folder added after the run was planned is named as one it does not cover;
 * the page stays within the statements it reads anyway.
 */
static void
test_standing_held(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *notices = NULL;
	AxisTestReply reply;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT "&standing=yes", fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	path = g_strdup_printf("/conversions/runs/%" G_GINT64_FORMAT, run);
	action = g_strdup_printf("%s/start", path);
	reply = post_as(fx, fx->admin, action, "outcome=replace&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	step(fx);
	finish_asked(fx, run);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "idle");

	g_assert_true(axis_settings_set(fx->settings, AXIS_CONVERSION_SETTING_RUN_PICKUP_LIMIT, "1", &error));
	g_assert_no_error(error);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	sql(fx, "UPDATE library_file SET created_at = now() - interval '3 days', content_changed_at = now() - interval"
		" '3 days' WHERE rel_path LIKE 'Copper Road%%' OR rel_path LIKE 'Glass Orchard%%'");
	pick_up(fx);
	g_assert_cmpstr(Q(fx, "SELECT state || '/' || pause_code FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==,
		"paused/added");
	notices = notices_now(fx);
	assert_contains(notices, ": 2 new files were found at once; read the list before they are converted.");

	reply = page(fx, path, "run-standing-held");
	assert_contains(reply.body, "2 new files were found at once; read the list before they are converted.");
	assert_contains(reply.body, "New files to read before they are converted");
	assert_contains(reply.body, "Copper Road (2002)");
	assert_contains(reply.body, "Glass Orchard (2003)");
	assert_contains(reply.body, "Take out of the run");
	assert_contains(reply.body, "Convert these files, replacing their originals");
	assert_lacks(reply.body, "Resume the run");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(statements_for(fx, path, "New files to read"), <=, 16);

	/* Not a viewer's, nor without the token. */
	g_clear_pointer(&action, g_free);
	action = g_strdup_printf("%s/confirm-added", path);
	reply = post_as(fx, fx->viewer, action, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "POST", action, fx->admin, NULL, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "paused");
	reply = post_as(fx, fx->admin, action, "");
	{
		g_autofree gchar *done = g_strdup_printf("%s?done=confirmed&at=run-controls#run-controls", path);

		expect_redirect(&reply, done);
	}
	g_assert_cmpstr(Q(fx, "SELECT state FROM conversion_run WHERE id = %" G_GINT64_FORMAT, run), ==, "idle");
	g_assert_cmpstr(Q(fx, "SELECT count(*)::text FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND confirmed_by = 'root'", run), ==, "2");

	/* A movie folder added since: named as one it does not cover. */
	axis_test_library_add_root(&fx->view, fx->volume, fx->disk, "Films", AXIS_MEDIA_MOVIES);
	reply = page(fx, path, "run-standing-uncovered");
	assert_contains(reply.body, "Library folders it does not cover");
	assert_contains(reply.body, "Films: added after this run was planned, so it takes none of their files");
	axis_test_reply_clear(&reply);
}

/* ── Planned from a disk's page (disk-space-view) ───────────────── */

/* The <input> of @body with the id @id (transfer full). */
static gchar *
input_tag(
	const gchar *body,
	const gchar *id
){
	g_autofree gchar *attribute = g_strdup_printf("id=\"%s\"", id);
	const gchar *at = strstr(body, attribute);
	const gchar *start;
	const gchar *end;

	if (at == NULL)
		g_error("no input %s in:\n%s", id, body);
	for (start = at; start > body && strncmp(start, "<input", 6) != 0; start--)
		;
	end = strchr(at, '>');
	g_assert_nonnull(end);
	return g_strndup(start, (gsize)(end - start) + 1);
}

static void
assert_ticked(
	const gchar *body,
	const gchar *id,
	gboolean     ticked
){
	g_autofree gchar *tag = input_tag(body, id);

	if (ticked != (strstr(tag, "checked") != NULL))
		g_error("%s should %sbe ticked: %s", id, ticked ? "" : "not ", tag);
}

/* The card "Save space on this disk" of a disk's page (transfer full). */
static gchar *
save_card(const gchar *body)
{
	const gchar *start = strstr(body, "id=\"volume-save\"");
	const gchar *end;

	if (start == NULL)
		g_error("no card to save space in:\n%s", body);
	end = strstr(start, "</section>");
	g_assert_nonnull(end);
	return g_strndup(start, (gsize)(end - start));
}

/* Spec (conversion-runs): A run planned from a volume's page.
 * Spec (storage-volumes): Saving space on a volume. */
static void
test_plan_from_disk(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *disk_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT, fx->volume);
	g_autofree gchar *plan_href = g_strdup_printf("/conversions/runs/new?volume=%" G_GINT64_FORMAT, fx->volume);
	g_autofree gchar *movies_box = g_strdup_printf("run-root-%" G_GINT64_FORMAT, fx->movies);
	g_autofree gchar *tv_box = g_strdup_printf("run-root-%" G_GINT64_FORMAT, fx->tv);
	g_autofree gchar *card = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *run_href = NULL;
	g_autofree gchar *other_disk = NULL;
	g_autofree gchar *other_page = NULL;
	g_autofree gchar *other_plan = NULL;
	AxisTestReply reply;
	gint64 other;
	gint64 run;

	/* The disk's page offers a plan of its two library folders. */
	reply = get_as(fx, fx->admin, disk_page);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_web_assert_tables(reply.body);
	card = save_card(reply.body);
	assert_contains(card, "Save space on this disk");
	assert_contains(card, "A run for this disk looks at its library folders Movies and TV.");
	{
		g_autofree gchar *link = g_strdup_printf("href=\"%s\"", plan_href);

		assert_contains(card, link);
	}
	assert_contains(card, "Plan a conversion run for this disk");
	assert_lacks(card, "already looks at this disk");
	axis_test_reply_clear(&reply);
	/* A viewer has no such card (the plan is an administrator's). */
	reply = get_as(fx, fx->viewer, disk_page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "volume-save");
	axis_test_reply_clear(&reply);

	/* The plan opens with both folders ticked and "The library folders ticked
	 * below" chosen. */
	reply = page(fx, plan_href, "plan-from-disk");
	assert_contains(reply.body, "To save space on disk Disk one, its library folders are ticked below.");
	assert_ticked(reply.body, "run-scope-roots", TRUE);
	assert_ticked(reply.body, "run-scope-movies", FALSE);
	assert_ticked(reply.body, movies_box, TRUE);
	assert_ticked(reply.body, tv_box, TRUE);
	axis_test_reply_clear(&reply);

	/* Planned from it: the disk's page names the run, and offers another. */
	form = g_strdup_printf("scope=roots&root_%" G_GINT64_FORMAT "=yes&root_%" G_GINT64_FORMAT "=yes&revision=%"
		G_GINT64_FORMAT, fx->movies, fx->tv, fx->space_saver);
	run = plan(fx, form);
	run_href = g_strdup_printf("<a href=\"/conversions/runs/%" G_GINT64_FORMAT "\">Run %" G_GINT64_FORMAT "</a>", run,
		run);
	reply = get_as(fx, fx->admin, disk_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, "A conversion run that is not over already looks at this disk:");
	assert_contains(card, run_href);
	assert_contains(card, "Plan another conversion run for this disk");
	axis_test_reply_clear(&reply);

	/* A disk with no library folder: nothing to plan, and the plan, asked for
	 * it all the same, ticks nothing. */
	other_disk = axis_test_library_disk(&fx->view, "disk2");
	other = axis_test_library_add_volume_beside(&fx->view, other_disk, "Disk two");
	other_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT, other);
	other_plan = g_strdup_printf("/conversions/runs/new?volume=%" G_GINT64_FORMAT, other);
	reply = get_as(fx, fx->admin, other_page);
	g_assert_cmpuint(reply.status, ==, 200);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, "There is no library folder on this disk yet, so there is nothing here to convert.");
	assert_lacks(card, "/conversions/runs/new");
	axis_test_reply_clear(&reply);
	reply = page(fx, other_plan, NULL);
	assert_contains(reply.body, "Disk two has no movie, TV or other library folder, so nothing is ticked for it.");
	assert_ticked(reply.body, "run-scope-movies", TRUE);
	assert_ticked(reply.body, "run-scope-roots", FALSE);
	assert_ticked(reply.body, movies_box, FALSE);
	assert_ticked(reply.body, tv_box, FALSE);
	axis_test_reply_clear(&reply);

	/* Anything else in the address is no disk: the plan as it always was. */
	reply = page(fx, "/conversions/runs/new?volume=one", NULL);
	assert_lacks(reply.body, "To save space on disk");
	assert_ticked(reply.body, "run-scope-movies", TRUE);
	assert_ticked(reply.body, movies_box, FALSE);
	axis_test_reply_clear(&reply);
	reply = page(fx, "/conversions/runs/new?volume=999", NULL);
	assert_lacks(reply.body, "To save space on disk");
	axis_test_reply_clear(&reply);
}

/* Spec (storage-volumes): Saving space on a volume (the figures, the disk away). */
static void
test_save_space_figures(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *disk_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT, fx->volume);
	g_autofree gchar *card = NULL;
	g_autofree gchar *name = NULL;
	g_autofree gchar *line = NULL;
	g_autofree gchar *mid = axis_size_format(G_GINT64_CONSTANT(40) << 30);
	g_autofree gchar *low = axis_size_format(G_GINT64_CONSTANT(30) << 30);
	g_autofree gchar *high = axis_size_format(G_GINT64_CONSTANT(50) << 30);
	g_autofree gchar *away = NULL;
	AxisTestReply reply;

	/* No figures yet. */
	reply = get_as(fx, fx->admin, disk_page);
	card = save_card(reply.body);
	assert_contains(card, "Space savings has no figures for this disk yet");
	axis_test_reply_clear(&reply);

	/* The latest figures, as the Space savings page has them for this disk:
	 * 100 GiB now, 60 GiB after (50 to 70). */
	sql(fx, "INSERT INTO estimate_snapshot (taken_at, trigger, took_ms, coverage, config) VALUES"
		" (now() - interval '1 day', 'schedule', 5, '{}', '{}'), (now(), 'schedule', 5, '{}', '{}')");
	sql(fx, "INSERT INTO estimate_fact (snapshot_id, revision_id, report, dim, paths, bytes, low, mid, high)"
		" SELECT max(id), %" G_GINT64_FORMAT ", 'volume', '%" G_GINT64_FORMAT "', 12, 100::bigint << 30,"
		" 50::bigint << 30, 60::bigint << 30, 70::bigint << 30 FROM estimate_snapshot", fx->space_saver,
		fx->volume);
	/* An older snapshot's figure is not read. */
	sql(fx, "INSERT INTO estimate_fact (snapshot_id, revision_id, report, dim, paths, bytes, low, mid, high)"
		" SELECT min(id), %" G_GINT64_FORMAT ", 'volume', '%" G_GINT64_FORMAT "', 99, 900::bigint << 30,"
		" 1, 2, 3 FROM estimate_snapshot", fx->space_saver, fx->volume);
	name = g_strdup(Q(fx, "SELECT name || ', version ' || number FROM conversion_profile_revision WHERE id = %"
		G_GINT64_FORMAT, fx->space_saver));
	line = g_strdup_printf("%s</a><span>: about %s from 12 files (%s to %s).</span>", name, mid, low, high);
	reply = get_as(fx, fx->admin, disk_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, "What converting would save on this disk, by the Space savings figures of");
	assert_contains(card, "href=\"/savings/target/space_saver\"");
	assert_contains(card, line);
	assert_lacks(card, "99 files");
	axis_test_reply_clear(&reply);

	/* The disk goes away: no plan, and why. */
	away = g_build_filename(fx->view.stash, "disk1", NULL);
	g_assert_cmpint(g_rename(fx->disk, away), ==, 0);
	axis_test_storage_mkdir(fx->disk);
	{
		g_autoptr(GError) error = NULL;

		g_assert_true(axis_storage_check_volume(fx->storage, fx->volume, NULL, &error));
		g_assert_no_error(error);
	}
	reply = get_as(fx, fx->admin, disk_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, "This disk is offline. Axis converts nothing on a disk that is not online");
	assert_lacks(card, "/conversions/runs/new");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_rmdir(fx->disk), ==, 0);
	g_assert_cmpint(g_rename(away, fx->disk), ==, 0);
}

/* Spec (storage-volumes): Saving space on a volume (which runs reach the
 * disk: a run of every movie folder covers a folder only when it was there
 * when the run was planned, or a standing run reached it). */
static void
test_save_card_runs(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *disk_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT, fx->volume);
	g_autofree gchar *second_disk = axis_test_library_disk(&fx->view, "disk2");
	g_autofree gchar *form = NULL;
	g_autofree gchar *card = NULL;
	g_autofree gchar *second_page = NULL;
	g_autofree gchar *run_link = NULL;
	AxisTestReply reply;
	gint64 second;
	gint64 second_movies;
	gint64 run;

	/* A run of every movie folder, planned while only Disk one had one. */
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	run_link = g_strdup_printf("<a href=\"/conversions/runs/%" G_GINT64_FORMAT "\">Run %" G_GINT64_FORMAT "</a>", run,
		run);
	/* A second disk with a movie folder added after it. */
	second = axis_test_library_add_volume_beside(&fx->view, second_disk, "Disk two");
	second_movies = axis_test_library_add_root(&fx->view, second, second_disk, "Films", AXIS_MEDIA_MOVIES);
	second_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT, second);

	reply = get_as(fx, fx->admin, disk_page);
	card = save_card(reply.body);
	assert_contains(card, run_link);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, second_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_lacks(card, "already looks at this disk");
	assert_lacks(card, run_link);
	axis_test_reply_clear(&reply);

	/* Made standing, it takes the files of the folders it reached when it
	 * was planned: Disk one's, and not the folder added since. */
	sql(fx, "UPDATE conversion_run SET standing = true, standing_media = ARRAY['movies'],"
		" standing_roots = ARRAY[%" G_GINT64_FORMAT "]::bigint[] WHERE id = %" G_GINT64_FORMAT, fx->movies, run);
	reply = get_as(fx, fx->admin, disk_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, run_link);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, second_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_lacks(card, run_link);
	axis_test_reply_clear(&reply);

	/* Once it has looked again and reached the folder, it covers it. */
	sql(fx, "UPDATE conversion_run SET standing_roots = ARRAY[%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT "]::bigint[]"
		" WHERE id = %" G_GINT64_FORMAT, fx->movies, second_movies, run);
	reply = get_as(fx, fx->admin, second_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, run_link);
	axis_test_reply_clear(&reply);
}

/* Spec (storage-volumes): Saving space on a volume (the disk's own state:
 * read-only mount, no marker, read-only storage, more folders than a run
 * takes). */
static void
test_save_card_states(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *disk_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT, fx->volume);
	g_autofree gchar *plan_href = g_strdup_printf("/conversions/runs/new?volume=%" G_GINT64_FORMAT, fx->volume);
	g_autofree gchar *many_disk = NULL;
	g_autofree gchar *many_page = NULL;
	g_autofree gchar *many_plan = NULL;
	g_autofree gchar *card = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;
	gint64 many;
	guint i;

	/* Read-only storage (the setting): the run can make its list. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, disk_page);
	card = save_card(reply.body);
	assert_contains(card, "Read-only storage is on: a run can make its list, and replaces nothing until you turn it off.");
	assert_contains(card, plan_href);
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_set(fx->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);

	/* No marker: the run can make its list, and no worker converts here. */
	sql(fx, "UPDATE volume SET identity = 'filesystem', marker_created_at = NULL, ident_magic = 1,"
		" ident_fsid = '0000000100000001', ident_ino = 1, ident_bytes = 1 WHERE id = %" G_GINT64_FORMAT, fx->volume);
	g_assert_true(axis_storage_load(fx->storage, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, disk_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, "This disk has no marker yet, so no conversion worker can work on it");
	assert_contains(card, plan_href);
	axis_test_reply_clear(&reply);

	/* Mounted read-only: no plan, and why. */
	sql(fx, "UPDATE volume SET state = 'read_only' WHERE id = %" G_GINT64_FORMAT, fx->volume);
	g_assert_true(axis_storage_load(fx->storage, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, disk_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, "This disk is mounted read-only, so Axis cannot replace a file on it.");
	assert_lacks(card, "/conversions/runs/new");
	axis_test_reply_clear(&reply);

	/* More video folders than a run takes: the card says so, and the plan
	 * ticks none of them. */
	many_disk = axis_test_library_disk(&fx->view, "disk3");
	many = axis_test_library_add_volume_beside(&fx->view, many_disk, "Disk many");
	for (i = 0; i < 65; i++) {
		g_autofree gchar *name = g_strdup_printf("Films %02u", i);

		axis_test_library_add_root(&fx->view, many, many_disk, name, AXIS_MEDIA_MOVIES);
	}
	many_page = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT, many);
	many_plan = g_strdup_printf("/conversions/runs/new?volume=%" G_GINT64_FORMAT, many);
	reply = get_as(fx, fx->admin, many_page);
	g_clear_pointer(&card, g_free);
	card = save_card(reply.body);
	assert_contains(card, "This disk has more than 64 movie, TV and other library folders, and a conversion run "
		"takes at most 64.");
	axis_test_reply_clear(&reply);
	reply = page(fx, many_plan, NULL);
	assert_contains(reply.body, "has 65 movie, TV and other library folders, and a run takes at most 64, so nothing "
		"is ticked.");
	assert_ticked(reply.body, "run-scope-roots", FALSE);
	assert_ticked(reply.body, "run-scope-movies", TRUE);
	axis_test_reply_clear(&reply);
}

/* ── The dashboard's card ───────────────────────────────────────── */

/* The card "Conversion runs" of the dashboard as @cookie sees it, without the
 * break opportunities of names, or %NULL for none. */
static gchar *
dash_card(
	Fixture     *fx,
	const gchar *cookie
){
	AxisTestReply reply = get_as(fx, cookie, "/");
	g_autofree gchar *plain = NULL;
	gchar *card = NULL;
	const gchar *at;

	g_assert_cmpuint(reply.status, ==, 200);
	plain = axis_test_web_unbroken(reply.body);
	at = strstr(plain, "id=\"dash-runs\"");
	if (at != NULL) {
		const gchar *end = strstr(at, "</section>");

		g_assert_nonnull(end);
		card = g_strndup(at, (gsize)(end - at));
	}
	axis_test_reply_clear(&reply);
	return card;
}

/* A run of every movie folder with its list made, by the pages. */
static gint64
dash_planned(Fixture *fx)
{
	g_autofree gchar *form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	gint64 run = plan(fx, form);

	list(fx, run);
	return run;
}

static guint
count_of(
	const gchar *text,
	const gchar *what
){
	guint n = 0;

	for (text = strstr(text, what); text != NULL; text = strstr(text + strlen(what), what))
		n++;
	return n;
}

/*
 * Spec (conversion-runs, Conversion runs on the dashboard): with no run that
 * is unfinished there is no card, also on a started dashboard (drawn from
 * memory), which does not keep a run that ended.
 */
static void
test_dashboard_none(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *none = NULL;
	g_autofree gchar *shown = NULL;
	g_autofree gchar *over = NULL;
	gint64 deadline;
	guint before;
	gint64 run;

	none = dash_card(fx, fx->admin);
	g_assert_null(none);
	movie(fx, "Lantern Hill (2001)", 12);
	run = dash_planned(fx);
	axis_web_dashboard_set_tuning(fx->web, 1, 3600 * 1000);
	axis_web_dashboard_start(fx->web);
	deadline = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
	while (axis_web_dashboard_get_readings(fx->web) == 0) {
		g_assert_cmpint(g_get_monotonic_time(), <, deadline);
		g_main_context_iteration(NULL, TRUE);
	}
	shown = dash_card(fx, fx->admin);
	g_assert_nonnull(shown);
	assert_contains(shown, "Ready to start");

	sql(fx, "UPDATE conversion_run SET state = 'finished', finished_at = now() WHERE id = %" G_GINT64_FORMAT, run);
	/* The page just loaded asked for a reading, which may have begun before
	 * the run ended: wait for the second from here. */
	for (before = axis_web_dashboard_get_readings(fx->web); axis_web_dashboard_get_readings(fx->web) < before + 2; ) {
		guint at = axis_web_dashboard_get_readings(fx->web);
		AxisTestReply reply = get_as(fx, fx->admin, "/");

		axis_test_reply_clear(&reply);
		while (axis_web_dashboard_get_readings(fx->web) == at) {
			g_assert_cmpint(g_get_monotonic_time(), <, deadline);
			g_main_context_iteration(NULL, TRUE);
		}
	}
	over = dash_card(fx, fx->admin);
	g_assert_null(over);
	axis_web_stop(fx->web);
}

/* Spec: a run whose list is being made, then ready and not started: its
 * definition in the words of its page, and nothing saved yet. */
static void
test_dashboard_ready(Fixture *fx, gconstpointer data)
{
	static const gchar *const said[] = {
		"Every movie library folder", "Space saver, version 1 (locked: trials only)",
		"Trials or replacements, chosen when it is started"
	};
	g_autofree gchar *form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	g_autofree gchar *card = NULL;
	AxisTestReply reply;
	gint64 run;
	guint i;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	run = plan(fx, form);
	card = dash_card(fx, fx->admin);
	g_assert_nonnull(card);
	assert_contains(card, "Making the list");
	assert_contains(card, "List of files: Waiting for its turn");
	assert_lacks(card, "files settled");
	g_clear_pointer(&card, g_free);

	list(fx, run);
	card = dash_card(fx, fx->admin);
	g_assert_nonnull(card);
	assert_contains(card, "<a href=\"/conversions/runs\">Conversion runs</a>");
	assert_contains(card, "<a href=\"/conversions/runs/1\">Conversion run 1</a>");
	assert_contains(card, "Ready to start");
	assert_contains(card, "0 of 2 files settled (0%)");
	assert_contains(card, "0 done, 2 waiting");
	assert_contains(card, "Estimated saving of the whole run: about ");
	assert_contains(card, ">Open run</a>");
	assert_contains(card, "As of ");
	assert_lacks(card, "Saved so far");
	assert_lacks(card, "Now: ");
	assert_lacks(card, "<form");
	/* The run's page says the same. */
	reply = page(fx, "/conversions/runs/1", NULL);
	for (i = 0; i < G_N_ELEMENTS(said); i++) {
		assert_contains(card, said[i]);
		assert_contains(reply.body, said[i]);
	}
	axis_test_reply_clear(&reply);
	/* The Conversions page leads to it in one click. */
	reply = page(fx, "/conversions", NULL);
	assert_contains(reply.body, "<a href=\"/conversions/runs/1\">Conversion run 1: Every movie library folder</a>");
	axis_test_reply_clear(&reply);
}

/*
 * Spec: a running run that replaces originals, with files done, skipped,
 * failed and in flight: its counts, its limits, what it saved from what size
 * to what size, and the file converted now with its percent; with two in
 * flight, how many.  The card costs the run page's five statements and the
 * one for the file, whatever the list holds.
 */
static void
test_dashboard_running(Fixture *fx, gconstpointer data)
{
	static const gchar *const titles[] = {
		"Lantern Hill (2001)", "Copper Road (2002)", "Glass Orchard (2003)", "Paper Harbor (2004)", "Tin Meadow (2006)"
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *card = NULL;
	g_autofree gchar *saved = NULL;
	g_autofree gchar *name = NULL;
	AxisConversionRunLimits limits;
	AxisTestReply reply;
	gint64 conversion;
	guint before;
	guint none;
	guint i;
	gint64 run;

	for (i = 0; i < G_N_ELEMENTS(titles); i++)
		movie(fx, titles[i], 12 + 2 * i);
	before = axis_db_pool_get_statements_sent(fx->pool);
	g_assert_null(dash_card(fx, fx->admin));
	none = axis_db_pool_get_statements_sent(fx->pool) - before;

	sql(fx, "INSERT INTO conversion_profile_proof (revision_id, method) VALUES (%" G_GINT64_FORMAT ", 'canary')",
		fx->space_saver);
	run = dash_planned(fx);
	memset(&limits, 0, sizeof(limits));
	limits.at_once = 1;
	limits.cap_seconds = 48 * 3600;
	limits.window_start = limits.window_end = -1;
	g_assert_true(axis_conversion_runs_set_limits(fx->runs, run, &limits, "root", &error));
	g_assert_no_error(error);
	g_assert_true(axis_conversion_runs_start(fx->runs, run, AXIS_CONVERSION_REPLACE, TRUE, "root", &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE conversion_run_entry SET state = 'done', outcome = 'replace', result_size = size / 2,"
		" settled_at = now() WHERE run_id = %" G_GINT64_FORMAT " AND position = 1", run);
	sql(fx, "UPDATE conversion_run_entry SET state = 'skipped', reason_code = 'changed', reason_text = 'It changed.',"
		" settled_at = now() WHERE run_id = %" G_GINT64_FORMAT " AND position = 2", run);
	sql(fx, "UPDATE conversion_run_entry SET state = 'failed', reason_code = 'failed', reason_text = 'It failed.',"
		" settled_at = now() WHERE run_id = %" G_GINT64_FORMAT " AND position = 3", run);
	step(fx);
	conversion = N(fx, "SELECT conversion_id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run);
	g_assert_cmpint(conversion, >, 0);
	job_running(fx, conversion, 60, "0.5");

	before = axis_db_pool_get_statements_sent(fx->pool);
	card = dash_card(fx, fx->admin);
	g_assert_cmpuint(axis_db_pool_get_statements_sent(fx->pool) - before, ==, none + 6);
	g_assert_nonnull(card);
	save("dashboard-running", card);
	assert_contains(card, "Running");
	assert_contains(card, "Every movie library folder. Space saver, version 1 (proven). Replacements.");
	assert_contains(card, "Time budget: 2 days from its start.");
	assert_lacks(card, "Files at once");
	assert_bar(card, "3 of 5 files settled (60%)", "5", "3");
	assert_contains(card, "1 done, 1 skipped, 1 failed, 1 in flight, 1 waiting");
	{
		gint64 size = N(fx, "SELECT size FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
			" AND position = 1", run);
		g_autofree gchar *from = axis_size_format((guint64)size);
		g_autofree gchar *to = axis_size_format((guint64)(size / 2));
		g_autofree gchar *less = axis_size_format((guint64)(size - size / 2));

		saved = g_strdup_printf("Saved so far: %s (from %s to %s).", less, from, to);
	}
	assert_contains(card, saved);
	name = g_path_get_basename(Q(fx, "SELECT rel_path FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'asked'", run));
	assert_contains(card, "Now: ");
	assert_contains(card, name);
	assert_contains(card, "Encoding: 50%");
	g_assert_cmpuint(count_of(card, "class=\"button"), ==, 1);

	/* Its page says what the card says. */
	reply = page(fx, "/conversions/runs/1", NULL);
	assert_contains(reply.body, "Replacements: each converted file takes its original");
	assert_contains(reply.body, "2 days from its start");
	assert_bar(reply.body, "3 of 5 files settled (60%)", "5", "3");
	axis_test_reply_clear(&reply);

	/* Two in flight: the count. */
	sql(fx, "UPDATE conversion_run_entry SET state = 'asked' WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'waiting'", run);
	g_clear_pointer(&card, g_free);
	card = dash_card(fx, fx->admin);
	assert_contains(card, "Now: 2 files are being converted or checked.");
	assert_lacks(card, name);

	/* On, and asking for nothing: it waits, and the card says for what. */
	sql(fx, "UPDATE conversion_run SET wait_code = 'hours', wait_text = 'It is outside its hours.', wait_since = now(),"
		" window_start = 1320, window_end = 360 WHERE id = %" G_GINT64_FORMAT, run);
	g_clear_pointer(&card, g_free);
	card = dash_card(fx, fx->admin);
	assert_contains(card, "Waiting: It is outside its hours. Since ");
	assert_contains(card, "Hours it asks for files: From 22:00 to 06:00 (this server");
	assert_lacks(card, ">Running<");
}

/* Spec: a paused run says why and since when, paused by a person or by
 * itself; a run of trials says that what it saved replaced nothing. */
static void
test_dashboard_paused(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *card = NULL;
	gint64 run;

	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	run = dash_planned(fx);
	g_assert_true(axis_conversion_runs_start(fx->runs, run, AXIS_CONVERSION_TRIAL, FALSE, "root", &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE conversion_run_entry SET state = 'done', outcome = 'trial', result_size = size / 2,"
		" settled_at = now() WHERE run_id = %" G_GINT64_FORMAT " AND position = 1", run);
	g_assert_true(axis_conversion_runs_pause(fx->runs, run, "root", &error));
	g_assert_no_error(error);
	card = dash_card(fx, fx->admin);
	g_assert_nonnull(card);
	assert_contains(card, ">Paused<");
	assert_contains(card, "Paused by root. Since ");
	assert_contains(card, "(locked: trials only). Trials.");
	assert_contains(card, "1 done, 1 waiting");
	assert_contains(card, "Saved so far: (as trials, nothing replaced) ");
	assert_lacks(card, "skipped");
	assert_lacks(card, "failed");
	assert_lacks(card, "Resume");

	sql(fx, "UPDATE conversion_run SET pause_code = 'failures', pause_text = '3 files in a row failed.' WHERE id = %"
		G_GINT64_FORMAT, run);
	g_clear_pointer(&card, g_free);
	card = dash_card(fx, fx->admin);
	assert_contains(card, "The run paused itself. 3 files in a row failed. Since ");
}

/* Spec: at most three runs, the running one first, then the paused, then
 * those set up, the newest first; the others are a link to the list. */
static void
test_dashboard_many(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *card = NULL;
	const gchar *running;
	const gchar *paused;
	const gchar *ready;
	AxisTestReply reply;

	sql(fx, "INSERT INTO conversion_run (revision_id, scope, scope_text, state, outcome, created_by, started_by,"
		" started_at, pause_code, pause_text, paused_by, paused_at) VALUES"
		" (%" G_GINT64_FORMAT ", 'movies', 'Every movie library folder', 'running', 'trial', 'root', 'root', now(),"
		"  NULL, NULL, NULL, NULL),"
		" (%" G_GINT64_FORMAT ", 'movies', 'Every movie library folder', 'paused', 'trial', 'root', 'root', now(),"
		"  'person', 'Paused by root.', 'root', now()),"
		" (%" G_GINT64_FORMAT ", 'tv', 'Every TV library folder', 'ready', 'trial', 'root', NULL, NULL,"
		"  NULL, NULL, NULL, NULL),"
		" (%" G_GINT64_FORMAT ", 'tv', 'Every TV library folder', 'ready', 'trial', 'root', NULL, NULL,"
		"  NULL, NULL, NULL, NULL),"
		" (%" G_GINT64_FORMAT ", 'tv', 'Every TV library folder', 'ready', 'trial', 'root', NULL, NULL,"
		"  NULL, NULL, NULL, NULL)", fx->space_saver, fx->space_saver, fx->space_saver, fx->space_saver,
		fx->space_saver);
	card = dash_card(fx, fx->admin);
	g_assert_nonnull(card);
	running = strstr(card, ">Conversion run 1</a>");
	paused = strstr(card, ">Conversion run 2</a>");
	ready = strstr(card, ">Conversion run 5</a>");
	g_assert_nonnull(running);
	g_assert_true(paused > running);
	g_assert_true(ready > paused);
	assert_lacks(card, "Conversion run 3");
	assert_lacks(card, "Conversion run 4");
	g_assert_cmpuint(count_of(card, ">Open run</a>"), ==, 3);
	assert_contains(card, "<a href=\"/conversions/runs\">and 2 more</a>");

	/* Three are all shown, with no such line. */
	sql(fx, "UPDATE conversion_run SET state = 'cancelled', finished_at = now() WHERE id IN (3, 4)");
	g_clear_pointer(&card, g_free);
	card = dash_card(fx, fx->admin);
	g_assert_cmpuint(count_of(card, ">Open run</a>"), ==, 3);
	assert_lacks(card, " more</a>");
	reply = get_as(fx, fx->admin, "/conversions");
	assert_lacks(reply.body, "href=\"/conversions/runs/3\"");
	assert_contains(reply.body, "href=\"/conversions/runs/5\"");
	axis_test_reply_clear(&reply);
}

/* Spec: a person who is not an administrator sees no card, and nothing of
 * the run. */
static void
test_dashboard_viewer(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *card = NULL;
	AxisTestReply reply;

	movie(fx, "Lantern Hill (2001)", 12);
	dash_planned(fx);
	card = dash_card(fx, fx->admin);
	g_assert_nonnull(card);
	reply = get_as(fx, fx->viewer, "/");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "dash-runs");
	assert_lacks(reply.body, "Conversion run");
	assert_lacks(reply.body, "Every movie library folder");
	assert_lacks(reply.body, "/conversions/runs");
	axis_test_reply_clear(&reply);
}

/* ── The API: a run's list, and taking out of it ─────────────────── */

typedef struct
{
	AxisApiTokens *tokens;
	AxisApi       *api;
	HtmxServer    *server;
	guint          port;
	gchar         *token;
} ApiRig;

static void
api_rig_open(
	Fixture *fx,
	ApiRig  *rig
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *hash = NULL;
	AxisApiEngine engine;
	AxisUser *user;
	gint64 made = 0;

	memset(rig, 0, sizeof(*rig));
	g_assert_true(axis_password_init());
	axis_password_use_test_cost();
	hash = axis_password_hash("a made-up password of the tests", &error);
	g_assert_no_error(error);
	user = axis_user_store_create(fx->pool, "alice", hash, AXIS_USER_ROLE_ADMIN, &error);
	g_assert_no_error(error);
	rig->tokens = axis_api_tokens_new();
	g_assert_true(axis_api_tokens_create(rig->tokens, fx->pool, user->id, "alice", "home-agent", AXIS_API_SCOPE_ACT, 90, &rig->token,
		&made, &error));
	g_assert_no_error(error);
	axis_user_free(user);
	memset(&engine, 0, sizeof(engine));
	engine.pool = fx->pool;
	engine.tokens = rig->tokens;
	engine.auth = fx->auth;
	engine.conversions = fx->conv;
	engine.runs = fx->runs;
	engine.settings = fx->settings;
	rig->api = axis_api_new(&engine);
	rig->server = htmx_server_new();
	axis_api_install(rig->api, rig->server, 0);
	g_assert_true(htmx_server_listen_on(rig->server, "127.0.0.1", 0, &error));
	g_assert_true(htmx_server_start(rig->server, &error));
	g_assert_no_error(error);
	rig->port = axis_test_web_port(rig->server);
}

static void
api_rig_close(ApiRig *rig)
{
	htmx_server_stop(rig->server);
	axis_api_free(rig->api);
	g_object_unref(rig->server);
	axis_secret_free(rig->token);
	axis_api_tokens_free(rig->tokens);
}

static AxisTestReply
api_call(
	Fixture     *fx,
	ApiRig      *rig,
	const gchar *method,
	const gchar *path,
	const gchar *body
){
	g_autofree gchar *url = g_strdup_printf("http://127.0.0.1:%u%s", rig->port, path);
	g_autofree gchar *bearer = g_strconcat("Bearer ", rig->token, NULL);
	g_autoptr(GError) error = NULL;
	SoupMessage *message = soup_message_new(method, url);
	AxisTestReply reply = { 0 };
	GBytes *bytes;

	soup_message_headers_append(soup_message_get_request_headers(message), "Authorization", bearer);
	if (body != NULL) {
		g_autoptr(GBytes) data = g_bytes_new(body, strlen(body));

		soup_message_set_request_body_from_bytes(message, "application/json", data);
	}
	bytes = axis_test_web_send(fx->session, message, &error);
	g_assert_no_error(error);
	reply.status = soup_message_get_status(message);
	reply.message = message;
	reply.body = g_strndup(g_bytes_get_data(bytes, NULL), g_bytes_get_size(bytes));
	reply.length = g_bytes_get_size(bytes);
	g_bytes_unref(bytes);
	return reply;
}

/* The answer's items, checked against the operation's schema. */
static guint
api_items(
	const gchar *op,
	const gchar *body
){
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autofree gchar *problem = NULL;
	JsonObject *root;

	g_assert_true(json_parser_load_from_data(parser, body, -1, NULL));
	if (!axis_api_check_answer(axis_api_operation_by_id(op)->answer, json_parser_get_root(parser), &problem))
		g_error("%s answered outside its schema: %s\n%s", op, problem, body);
	root = json_node_get_object(json_parser_get_root(parser));
	return json_array_get_length(json_object_get_array_member(root, "items"));
}

/*
 * (The homelab branch: limiting a run through the API.)  A run's movies
 * and series are listed with their positions and a series' episodes with
 * their ids; keep_units keeps only those named and takes out the rest, a
 * mistyped one takes out nothing; file_ids takes out single episodes, and
 * one that no longer waits is refused.
 */
static void
test_api_take_out(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *body = NULL;
	AxisTestReply reply;
	ApiRig rig;
	gint64 run;
	gint64 kept_unit;
	gint64 episode_id;

	api_rig_open(fx, &rig);
	movie(fx, "Lantern Hill (2001)", 12);
	movie(fx, "Copper Road (2002)", 24);
	movie(fx, "Glass Orchard (2003)", 18);
	form = g_strdup_printf("scope=movies&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);

	path = g_strdup_printf("/api/v1/conversion-runs/%" G_GINT64_FORMAT "/units", run);
	reply = api_call(fx, &rig, "GET", path, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(api_items("list_conversion_run_units", reply.body), ==, 3);
	assert_contains(reply.body, "\"path\":\"Copper Road (2002)/Copper Road (2002).mkv\"");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);

	kept_unit = N(fx, "SELECT unit_position FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND rel_path LIKE 'Copper Road%%'", run);
	path = g_strdup_printf("/api/v1/conversion-runs/%" G_GINT64_FORMAT "/take-out", run);
	/* Nothing named, or units with keep_units: refused. */
	reply = api_call(fx, &rig, "POST", path, "{}");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = api_call(fx, &rig, "POST", path, "{\"units\": [1], \"keep_units\": [2]}");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* A position not in the list: nothing is taken out. */
	reply = api_call(fx, &rig, "POST", path, "{\"keep_units\": [99]}");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND state = 'removed'", run), ==, 0);
	/* Keep only Copper Road. */
	body = g_strdup_printf("{\"keep_units\": [%" G_GINT64_FORMAT "]}", kept_unit);
	reply = api_call(fx, &rig, "POST", path, body);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "\"waiting\":1");
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT string_agg(rel_path, ',' ORDER BY rel_path) FROM conversion_run_entry WHERE run_id = %"
		G_GINT64_FORMAT " AND state = 'waiting'", run), ==, "Copper Road (2002)/Copper Road (2002).mkv");
	g_assert_cmpint(N(fx, "SELECT count(*) FROM conversion_run_unit WHERE run_id = %" G_GINT64_FORMAT
		" AND removed", run), ==, 2);
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/api/v1/conversion-runs/%" G_GINT64_FORMAT "/units", run);
	reply = api_call(fx, &rig, "GET", path, NULL);
	g_assert_cmpuint(api_items("list_conversion_run_units", reply.body), ==, 3);
	assert_contains(reply.body, "\"taken_out\":true");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);

	/* A series: one episode taken out. */
	series(fx, "Harbour Lights", 2011);
	episode(fx, "Harbour Lights", 1, 1, 10);
	episode(fx, "Harbour Lights", 1, 2, 10);
	episode(fx, "Harbour Lights", 1, 3, 10);
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("scope=tv&revision=%" G_GINT64_FORMAT, fx->space_saver);
	run = plan(fx, form);
	list(fx, run);
	path = g_strdup_printf("/api/v1/conversion-runs/%" G_GINT64_FORMAT "/units/1/files", run);
	reply = api_call(fx, &rig, "GET", path, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(api_items("list_conversion_run_files", reply.body), ==, 3);
	assert_contains(reply.body, "\"season\":1,\"episode\":2");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/api/v1/conversion-runs/%" G_GINT64_FORMAT "/units/7/files", run);
	reply = api_call(fx, &rig, "GET", path, NULL);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);

	episode_id = N(fx, "SELECT id FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT
		" AND episode_number = 2", run);
	path = g_strdup_printf("/api/v1/conversion-runs/%" G_GINT64_FORMAT "/take-out", run);
	g_clear_pointer(&body, g_free);
	body = g_strdup_printf("{\"file_ids\": [%" G_GINT64_FORMAT "]}", episode_id);
	reply = api_call(fx, &rig, "POST", path, body);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpstr(Q(fx, "SELECT string_agg(episode_number::text || state, ',' ORDER BY episode_number)"
		" FROM conversion_run_entry WHERE run_id = %" G_GINT64_FORMAT, run), ==, "1waiting,2removed,3waiting");
	/* Taken out already: it no longer waits. */
	reply = api_call(fx, &rig, "POST", path, body);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);

	api_rig_close(&rig);
}

/* resume_conversion_work with a "Read and act" token: refused with scope
 * while a replacing run runs, resumed once none does. */
static void
test_api_resume_replacing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;
	ApiRig rig;

	api_rig_open(fx, &rig);
	sql = g_strdup_printf("INSERT INTO conversion_run (revision_id, scope, scope_text, state, outcome, created_by, "
		"started_by, started_at, confirmed_by, confirmed_at) VALUES (%" G_GINT64_FORMAT ", 'movies', 'Movies', "
		"'running', 'replace', 'root', 'root', now(), 'root', now())", fx->space_saver);
	axis_test_db_exec(fx->db, sql);
	reply = api_call(fx, &rig, "POST", "/api/v1/conversion-work/resume", "{}");
	g_assert_cmpuint(reply.status, ==, 403);
	assert_contains(reply.body, "\"scope\"");
	axis_test_reply_clear(&reply);
	axis_test_db_exec(fx->db, "UPDATE conversion_run SET state = 'finished', finished_at = now()");
	reply = api_call(fx, &rig, "POST", "/api/v1/conversion-work/resume", "{}");
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	api_rig_close(&rig);
}

/* The main listener answers the API's paths with other-listener, before
 * any credential is read; the page API access is for administrators, and
 * offers the four scopes, replace said to delete originals and add said to
 * download. */
static void
test_api_listener_and_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisApiTokens) tokens = axis_api_tokens_new();
	g_autoptr(AxisWebApiAccess) page = NULL;
	AxisTestReply reply;

	reply = get_as(fx, fx->admin, "/api/v1/token");
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "\"error\":\"other-listener\"");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/api/v1/conversion-settings", "{}");
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "other-listener");
	axis_test_reply_clear(&reply);

	page = axis_web_api_access_register(fx->web, fx->pool, tokens, "127.0.0.1", 0);
	reply = get_as(fx, fx->viewer, AXIS_WEB_API_ACCESS_PATH);
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, AXIS_WEB_API_ACCESS_PATH);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "value=\"read\"");
	assert_contains(reply.body, "value=\"act\"");
	assert_contains(reply.body, "value=\"replace\"");
	assert_contains(reply.body, "Read, act and replace originals");
	assert_contains(reply.body, "which deletes each original");
	assert_contains(reply.body, "value=\"add\"");
	assert_contains(reply.body, "Read and add titles: it may also add movies and series");
	axis_test_reply_clear(&reply);
	/* A scope the form does not offer: nothing is made. */
	reply = post_as(fx, fx->admin, AXIS_WEB_API_ACCESS_PATH "/tokens", "name=home-agent&scope=delete&days=90");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM api_token"), ==, 0);
	/* "Read and add titles" is stored as it says, without act. */
	sql(fx, "INSERT INTO app_user (id, username, password_hash, role) OVERRIDING SYSTEM VALUE VALUES (1, 'morgan',"
		" '$argon2id$not-a-password', 'admin')");
	reply = post_as(fx, fx->admin, AXIS_WEB_API_ACCESS_PATH "/tokens", "name=seerr-bridge&scope=add&days=90");
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(N(fx, "SELECT count(*) FROM api_token WHERE scopes = ARRAY['read', 'add']"), ==, 1);
	reply = get_as(fx, fx->admin, AXIS_WEB_API_ACCESS_PATH);
	assert_contains(reply.body, "seerr-bridge");
	axis_test_reply_clear(&reply);
	axis_web_api_access_stop(page);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/kept", Fixture, NULL, test_kept);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/api-take-out", Fixture, NULL, test_api_take_out);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/api-listener-and-page", Fixture, NULL, test_api_listener_and_page);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/api-resume-replacing", Fixture, NULL, test_api_resume_replacing);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/kept-notice", Fixture, NULL, test_kept_notice);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/kept-single", Fixture, NULL, test_kept_single);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/kept-replacing", Fixture, NULL, test_kept_replacing);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/progress", Fixture, NULL, test_progress);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/pages", Fixture, NULL, test_pages);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/actions", Fixture, NULL, test_actions);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/skipped", Fixture, NULL, test_skipped);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/damaged-in-original", Fixture, NULL, test_damaged_in_original);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/back-to-place", Fixture, NULL, test_back_to_place);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/limits-not-required", Fixture, NULL, test_limits_not_required);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/limits-emptied", Fixture, NULL, test_limits_emptied);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/remove-hours", Fixture, NULL, test_remove_hours);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/series", Fixture, NULL, test_series_page);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/order-and-space", Fixture, NULL, test_order_and_space);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/space-too-full", Fixture, NULL, test_space_too_full);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/scale", Fixture, NULL, test_scale);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/attention/held-work", Fixture, NULL, test_held_work);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/attention/versions-waiting", Fixture, NULL, test_versions_waiting);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/standing", Fixture, NULL, test_standing);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/standing-held", Fixture, NULL, test_standing_held);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/plan-from-disk", Fixture, NULL, test_plan_from_disk);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/save-space-figures", Fixture, WITH_SAVINGS, test_save_space_figures);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/save-card-runs", Fixture, NULL, test_save_card_runs);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/save-card-states", Fixture, NULL, test_save_card_states);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/dashboard/none", Fixture, NULL, test_dashboard_none);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/dashboard/ready", Fixture, NULL, test_dashboard_ready);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/dashboard/running", Fixture, NULL, test_dashboard_running);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/dashboard/paused", Fixture, NULL, test_dashboard_paused);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/dashboard/many", Fixture, NULL, test_dashboard_many);
	AXIS_TEST_ADD_DB_CASE("/web/conversion-runs/dashboard/viewer", Fixture, NULL, test_dashboard_viewer);
	g_test_add_func("/web/conversion-runs/progress-figures", test_progress_figures);
	return g_test_run();
}
