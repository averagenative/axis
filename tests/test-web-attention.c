/*
 * test-web-attention.c - what needs a person (add-attention-notices, slice
 * N1): the bell in the header, the page "Needs attention", each module's
 * source, the waits, dismissal for each user, who sees what, what a page
 * view costs and the event told through the hub; with the real shell on an
 * ephemeral loopback port, a real database and a real volume
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Tasks 6.1 to 6.5 of the change, and what is told outside Axis
 * (notices-outside-axis, tasks 1.30 to 1.46).  The states behind the notices
 * are written into the database as the modules write them (an import's
 * state, a client's state and since when), the disks are unplugged for real,
 * and the clock of the readings is moved (AxisAttentionTuning.clock_offset_us)
 * to pass a wait.
 * A module of the test's own gives a notice the test controls: how many, how
 * serious, whether it fails.
 *
 * Every name here is made up.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-library.h"
#include "axis-test-meta-fixture.h"
#include "axis-test-tvdb.h"
#include "axis-test-web.h"
#include "arr/axis-arr.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "core/axis-outbound.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-newznab.h"
#include "indexer/axis-indexer-prowlarr.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-tvdb.h"
#include "modules/movies/axis-movies.h"
#include "modules/tv/axis-tv.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality-store.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-arr.h"
#include "web/axis-web-attention.h"
#include "web/axis-web-unmonitor.h"
#include "web/axis-web-attention-reason.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-auth-private.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-imports.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-jobs-private.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-storage.h"

#define PASSWORD   AXIS_TEST_DOWNLOAD_PASSWORD
#define KEY        "0123456789abcdef0123456789abcdef"

/* Nothing listens here: a contact fails at once. */
#define NOWHERE    "http://127.0.0.1:9"

#define MINUTES    (G_GINT64_CONSTANT(60) * G_USEC_PER_SEC)

/* Since when a client or an indexer has not been working, in its row. */
#define NOT_WORKING_SINCE "not_working_since"

/* A fixture whose disk was found offline before the pages' objects were made. */
#define OFFLINE_BEFORE_START "offline-before-start"

/* The test's own module: one notice, as the test sets it. */
typedef struct
{
	gint  calls;	/* atomic */
	gint  fail;	/* atomic */
	gint  count;	/* atomic: 0 for no notice */
	gint  level;	/* atomic */
	gint  newest;	/* atomic */
	gint  not_known;	/* atomic: it answers "not known yet" (and gives no item) */
	gint  block;	/* atomic: it runs a statement that takes BLOCK_SECONDS, with no deadline */
	gint  entered;	/* atomic: how many times it began that statement */
	gint  answered;	/* atomic: how many times that statement was answered */
	gint  after;	/* atomic: how many times the source registered after it ran */
	gint  hold;	/* atomic: once it read its number, it waits while this is set (HOLD_SECONDS at most) */
	gint  holding;	/* atomic: how many times it began such a wait */
	AxisDbPool *pool;	/* for the statement; set before @block */
} Fake;

/* How long a held source waits at most: a test that fails while it holds the
 * source must not leave the stop waiting for it. */
#define HOLD_SECONDS 20

/* How long the statement of a blocked source takes: far longer than a stop
 * may. */
#define BLOCK_SECONDS 8

typedef struct
{
	AxisTestLibrary      *t;
	gchar                *disk;
	gint64                volume_id;
	gint64                root_id;
	AxisDataDir          *data;
	AxisSettings         *settings;
	AxisWebSettings      *web_settings;
	AxisTestMetaFixture  *fa;
	AxisTestTvdb         *tvdb;
	AxisMeta             *meta;
	AxisWebMeta          *meta_ui;
	AxisIndexers         *indexers;
	AxisWebIndexers      *indexers_ui;
	AxisDownloads        *downloads;
	AxisWebDownloads     *downloads_ui;
	gint64                client_id;
	AxisQualityStore     *quality;
	AxisWebQuality       *quality_ui;
	AxisMovies           *movies;
	AxisTv               *tv;
	AxisProbe            *probe;
	AxisImport           *import;
	AxisWebImports       *imports_ui;
	AxisArr              *arr;
	AxisWebArr           *arr_ui;
	AxisWebHub           *hub;
	AxisWebJobs          *jobs;
	AxisWebStorage       *storage_ui;
	Fake                  fake;
	AxisModuleRegistry   *registry;
	HtmxServer           *server;
	AxisWebAuth          *auth;
	AxisWeb              *web;
	SoupSession          *session;
	guint16               port;
	gchar                *admin;	/* user 1 */
	gchar                *viewer;	/* user 2, not an administrator */
	gchar                *ops;	/* user 3, a second administrator */
	gint64                clock_offset_us;
} Fixture;

/* ── The test's own module ──────────────────────────────────────── */

static gboolean
fake_source(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	Fake *fake = user_data;
	gint count = g_atomic_int_get(&fake->count);

	g_atomic_int_inc(&fake->calls);
	if (g_atomic_int_get(&fake->hold)) {
		gint64 until = g_get_monotonic_time() + HOLD_SECONDS * G_USEC_PER_SEC;

		g_atomic_int_inc(&fake->holding);
		while (g_atomic_int_get(&fake->hold) && g_get_monotonic_time() < until)
			g_usleep(1000);
	}
	if (g_atomic_int_get(&fake->block)) {
		/* As a source whose database has gone silent in the middle of a
		 * statement that has no deadline on this side. */
		g_atomic_int_inc(&fake->entered);
		if (!axis_db_pool_exec(fake->pool, "SELECT pg_sleep(" G_STRINGIFY(BLOCK_SECONDS) ")", 0, NULL, NULL, error))
			return FALSE;
		g_atomic_int_inc(&fake->answered);
		return TRUE;
	}
	if (g_atomic_int_get(&fake->fail)) {
		g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "made to fail");
		return FALSE;
	}
	if (g_atomic_int_get(&fake->not_known)) {
		axis_attention_not_known(items, "test.thing", NULL);
		return TRUE;
	}
	if (count > 0) {
		AxisAttentionItem *item = axis_attention_item_new("test.thing", "", (AxisAttentionLevel)g_atomic_int_get(
			&fake->level), (guint64)count, g_atomic_int_get(&fake->newest));
		g_autofree gchar *text = g_strdup_printf("%d test things wait at ", count);

		axis_attention_item_say(item, text, "Pier <Nine>", ".");
		axis_attention_item_link(item, "/test-things", "Open Test things");
		g_ptr_array_add(items, item);
	}
	return TRUE;
}

/* The source after the test's own: it has nothing to say, and counts. */
static gboolean
fake_source_after(
	const AxisAttentionReading  *reading,
	GPtrArray                   *items,
	gpointer                     user_data,
	GError                     **error
){
	Fake *fake = user_data;

	g_atomic_int_inc(&fake->after);
	return TRUE;
}

/* A page that reads nothing: its cost is the header's. */
static HtmxResponse *
fake_page(
	HtmxRequest *request,
	GHashTable  *params,
	gpointer     user_data
){
	g_autoptr(HtmxDiv) content = htmx_div_new();

	htmx_node_set_text_content(HTMX_NODE(content), "A page of the test.");
	return axis_web_page_respond(request, "Test things", HTMX_NODE(content));
}

/* The statements sent while page views are made: a page view must send none
 * for the board.  The shell's own periodic work (its sessions' flush, the
 * header's count of jobs) runs on timers whatever is viewed, and one of them
 * may fall inside the views; it is named in the test's output and allowed,
 * up to STATEMENTS_SLACK.  A statement that names the board never is. */
#define STATEMENTS_SLACK 2

static GMutex watch_lock;
static GPtrArray *watch_seen;

static void
on_watched_statement(
	const gchar        *sql,
	guint               n_params,
	const gchar *const *params,
	gpointer            data
){
	g_mutex_lock(&watch_lock);
	if (watch_seen != NULL)
		g_ptr_array_add(watch_seen, g_strdup(sql));
	g_mutex_unlock(&watch_lock);
}

static void
watch_statements(AxisDbPool *pool)
{
	g_mutex_lock(&watch_lock);
	g_clear_pointer(&watch_seen, g_ptr_array_unref);
	watch_seen = g_ptr_array_new_with_free_func(g_free);
	g_mutex_unlock(&watch_lock);
	axis_db_pool_set_statement_observer(pool, on_watched_statement, NULL);
}

static void
assert_no_statement_for_the_board(AxisDbPool *pool)
{
	guint i;

	axis_db_pool_set_statement_observer(pool, NULL, NULL);
	g_mutex_lock(&watch_lock);
	for (i = 0; i < watch_seen->len; i++) {
		const gchar *sql = g_ptr_array_index(watch_seen, i);

		g_test_message("a statement sent during the page views: %.200s", sql);
		if (strstr(sql, "attention") != NULL)
			g_error("a page view sent a statement for the board: %.300s", sql);
	}
	g_assert_cmpuint(watch_seen->len, <=, STATEMENTS_SLACK);
	g_clear_pointer(&watch_seen, g_ptr_array_unref);
	g_mutex_unlock(&watch_lock);
}

static void
fake_routes(
	AxisWeb  *web,
	gpointer  user_data
){
	axis_web_add_attention_source(web, "the test things", fake_source, user_data);
	axis_web_add_attention_source(web, "what comes after the test things", fake_source_after, user_data);
	axis_web_get(web, "/test-things", fake_page, user_data);
}

static const AxisModuleInfo *
fake_module(void)
{
	static AxisModuleInfo info;

	if (info.id == NULL) {
		info.id = "attntest";
		info.name = "Attention test";
		info.register_routes = fake_routes;
	}
	return &info;
}

/* ── The fixture ────────────────────────────────────────────────── */

/* Whether every volume was checked at @since or later. */
static gboolean
volumes_checked_since(
	AxisStorage *storage,
	gint64       since
){
	g_autoptr(GPtrArray) volumes = axis_storage_list_volumes(storage);
	guint i;

	for (i = 0; i < volumes->len; i++) {
		const AxisVolumeInfo *volume = g_ptr_array_index(volumes, i);

		if (volume->last_checked_us < since)
			return FALSE;
	}
	return TRUE;
}

/*
 * The storage module's first check of the disks, which its start runs on a
 * thread of its own: until it ends, the board does not know the disk ("not
 * known yet"), and a reading after it finds the board changed, which the
 * board's telling follows with one more reading that no test asked for.
 * Waited for in the fixture, so that a test begins with the disk checked and
 * the board read by start() as it stays.  The check's result is in memory
 * before its event is on the main loop, so an iteration that waits wakes for
 * that event at the latest.
 */
static void
wait_first_check(
	Fixture *fx,
	gint64   since
){
	gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;

	while (!volumes_checked_since(fx->t->storage, since)) {
		g_assert_cmpint(g_get_monotonic_time(), <, deadline);
		g_main_context_iteration(NULL, TRUE);
	}
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisMetaTuning meta_tuning;
	AxisIndexerTuning indexer_tuning;
	AxisDownloadTuning download_tuning;
	AxisDownloadClientSpec client;
	AxisAttentionTuning tuning;
	gint64 storage_started;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Attic");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "films", AXIS_MEDIA_MOVIES);
	/* The disk went away, and was found away, before this "daemon" (the
	 * pages' objects below) started. */
	if (g_strcmp0(data, OFFLINE_BEFORE_START) == 0) {
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*volume 'Attic'*is offline at*");
		axis_test_library_unplug(fx->t, fx->disk, "attic-away");
		g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
		g_assert_no_error(error);
		g_usleep(20 * 1000);
	}
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->fa = axis_test_meta_fixture_new("fixture", 50.0, 10);
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->fa->info, &error));
	/* TheTVDB at a stand-in: a provider whose key can be refused. */
	fx->tvdb = axis_test_tvdb_new();
	g_assert_true(axis_meta_add_provider(fx->meta, axis_test_tvdb_info(fx->tvdb), &error));
	g_assert_no_error(error);
	memset(&meta_tuning, 0, sizeof(meta_tuning));
	meta_tuning.request_timeout_ms = 3000;
	meta_tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &meta_tuning);
	fx->meta_ui = axis_web_meta_new(fx->meta);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_prowlarr_kind(), &error));
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_newznab_kind(), &error));
	memset(&indexer_tuning, 0, sizeof(indexer_tuning));
	indexer_tuning.request_timeout_ms = 2000;
	indexer_tuning.wait_ms = 2000;
	axis_indexers_set_tuning(fx->indexers, &indexer_tuning);
	fx->indexers_ui = axis_web_indexers_new(fx->indexers);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_TORRENT), &error));
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	memset(&download_tuning, 0, sizeof(download_tuning));
	download_tuning.request_timeout_ms = 1500;
	axis_downloads_set_tuning(fx->downloads, &download_tuning);
	fx->downloads_ui = axis_web_downloads_new(fx->downloads, fx->t->storage, NULL);
	fx->quality = axis_quality_store_new(fx->t->pool, fx->settings);
	fx->quality_ui = axis_web_quality_new(fx->quality);
	fx->movies = axis_movies_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage,
		fx->quality);
	fx->tv = axis_tv_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage,
		fx->quality);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);
	axis_movies_set_import(fx->movies, fx->import);
	axis_tv_set_import(fx->tv, fx->import);
	fx->imports_ui = axis_web_imports_new(fx->import, fx->settings);
	fx->arr = axis_arr_new(fx->t->pool, fx->meta);
	fx->arr_ui = axis_web_arr_new(fx->arr);
	fx->hub = axis_web_hub_new(NULL);
	fx->jobs = axis_web_jobs_new(fx->t->pool, fx->hub);
	fx->storage_ui = axis_web_storage_new(fx->t->storage, fx->hub);
	/* (A check at this time or later is one since its start.) */
	storage_started = g_get_real_time();

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_jobs_get_module(), fx->jobs, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_storage_get_module(), fx->storage_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_meta_get_module(fx->meta_ui), fx->meta_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_downloads_get_module(), fx->downloads_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_indexers_get_module(), fx->indexers_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_quality_get_module(), fx->quality_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_movies_get_module(), fx->movies, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_tv_get_module(), fx->tv, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_imports_get_module(), fx->imports_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_arr_get_module(), fx->arr_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, fake_module(), &fx->fake, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	/* These tests are of the quality profiles' upgrade rules: Better releases lets
	 * the profiles decide (brought-over-not-kept tests its default, never, by
	 * itself). */
	g_assert_true(axis_settings_set(fx->settings, "quality.upgrades", "profile", &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);
	g_assert_true(axis_settings_set(fx->settings, "metadata.fixture_key", AXIS_TEST_META_KEY, &error));
	g_assert_no_error(error);

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	axis_web_hub_install(fx->hub, fx->web, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	/* (The storage module checks every disk when it starts.  The fixture
	 * whose disk went away before the start is of the moment before that
	 * check: its modules are not started, and the test checks when it wants
	 * to.) */
	if (g_strcmp0(data, OFFLINE_BEFORE_START) != 0) {
		g_assert_true(axis_module_registry_start_all(fx->registry, &error));
		g_assert_no_error(error);
		wait_first_check(fx, storage_started);
	}
	g_assert_no_error(error);
	/* The accounts of the sessions, with the ids the sessions have: a
	 * dismissal refers to its user. */
	axis_test_db_exec(fx->t->db, "INSERT INTO app_user (username, password_hash, role) VALUES"
		" ('root', '$argon2id$none', 'admin'), ('viewer', '$argon2id$none', 'user'), ('ops', '$argon2id$none', 'admin')");
	g_assert_cmpint(axis_test_library_n(fx->t, "SELECT id FROM app_user WHERE username = 'ops'"), ==, 3);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->ops = axis_web_auth_open_test_session(fx->auth, "ops", AXIS_USER_ROLE_ADMIN);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);

	memset(&client, 0, sizeof(client));
	client.name = "Harbor";
	client.kind = "fixturenzb";
	client.address = NOWHERE;
	client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client.enabled = TRUE;
	client.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &client, &fx->client_id, &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;

	/* A reading follows an event at once, and never by itself: every
	 * reading here is one the test asked for. */
	memset(&tuning, 0, sizeof(tuning));
	tuning.min_gap_ms = 20;
	tuning.period_ms = 3600 * 1000;
	tuning.deadline_ms = 10000;
	axis_web_attention_set_tuning(fx->web, &tuning);
	fx->fake.level = AXIS_ATTENTION_WAITING;
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_web_stop(fx->web);
	axis_arr_stop(fx->arr);
	axis_web_arr_stop(fx->arr_ui);
	axis_web_jobs_stop(fx->jobs);
	axis_movies_stop(fx->movies);
	axis_tv_stop(fx->tv);
	axis_web_meta_stop(fx->meta_ui);
	axis_web_downloads_stop(fx->downloads_ui);
	axis_web_indexers_stop(fx->indexers_ui);
	axis_web_quality_stop(fx->quality_ui);
	axis_web_imports_stop(fx->imports_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_storage_stop(fx->storage_ui);
	axis_web_settings_stop(fx->web_settings);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	axis_web_hub_free(fx->hub);
	axis_web_jobs_free(fx->jobs);
	axis_web_storage_free(fx->storage_ui);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_web_arr_free(fx->arr_ui);
	axis_arr_unref(fx->arr);
	axis_web_imports_free(fx->imports_ui);
	axis_movies_unref(fx->movies);
	axis_tv_unref(fx->tv);
	axis_import_unref(fx->import);
	axis_probe_unref(fx->probe);
	axis_web_quality_free(fx->quality_ui);
	axis_quality_store_unref(fx->quality);
	axis_web_downloads_free(fx->downloads_ui);
	axis_downloads_unref(fx->downloads);
	axis_web_indexers_free(fx->indexers_ui);
	axis_indexers_unref(fx->indexers);
	axis_web_meta_free(fx->meta_ui);
	axis_meta_unref(fx->meta);
	axis_web_settings_free(fx->web_settings);
	axis_test_meta_fixture_free(fx->fa);
	axis_test_tvdb_free(fx->tvdb);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->disk);
	g_free(fx->admin);
	g_free(fx->viewer);
	g_free(fx->ops);
	axis_test_library_free(fx->t);
	axis_test_log_reset();
}

AXIS_TEST_DB_CASES(Fixture, fx->t != NULL)

/* ── Helpers ────────────────────────────────────────────────────── */

static AxisTestReply
get_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
}

/* A form posted from /attention as it is open for @cookie's user
 * (@with_token %FALSE: without the CSRF token). */
static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	gboolean     with_token,
	const gchar *path,
	const gchar *form
){
	g_autofree gchar *token = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *body = NULL;

	if (with_token) {
		AxisTestReply opened = get_as(fx, cookie, "/test-things");

		token = axis_test_web_csrf_token(opened.body);
		axis_test_reply_clear(&opened);
	}
	escaped = token != NULL ? g_uri_escape_string(token, NULL, TRUE) : g_strdup("");
	body = g_strdup_printf("_csrf=%s&%s", escaped, form);
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, body);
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
	g_autofree gchar *text = NULL;
	va_list ap;

	va_start(ap, format);
	text = g_strdup_vprintf(format, ap);
	va_end(ap);
	axis_test_db_exec(fx->t->db, text);
}

#define qi(fx, ...) axis_test_library_n((fx)->t, __VA_ARGS__)

static void
pump_until_reading(
	Fixture *fx,
	guint    before
){
	gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;

	while (axis_web_attention_get_readings(fx->web) == before) {
		g_assert_cmpint(g_get_monotonic_time(), <, deadline);
		g_main_context_iteration(NULL, TRUE);
	}
}

/* One reading asked for, and waited for until one ends: the one in flight
 * when there is one, else one that begins after this call. */
static void
read_once(Fixture *fx)
{
	guint before = axis_web_attention_get_readings(fx->web);

	axis_web_attention_changed(fx->web);
	pump_until_reading(fx, before);
}

/*
 * The board as it is after everything the test did so far: two readings are
 * asked for one after the other, so that the second began after this call
 * whatever was in flight before it.  (When a reading ends, the next one
 * begins at a later turn of the main loop: none is in flight when
 * read_once() returns.)
 */
static void
read_board(Fixture *fx)
{
	read_once(fx);
	read_once(fx);
}

/*
 * The board as read_board() leaves it, and told (the tests of what is told
 * outside Axis): what a reading found is told by the reading after it, so a
 * third is asked for.  The second began after this call, the third after the
 * second ended, and the third tells what the second found before it ends.
 * Two readings are not enough when one was in flight at the call: one that
 * began before what the test did last (and found the board as it was), as
 * the readings that a disk's check, a person's action or the telling of a
 * change ask for do while a test's request turns the main loop.
 */
static void
read_and_tell(Fixture *fx)
{
	read_board(fx);
	read_once(fx);
}

static void
start(Fixture *fx)
{
	axis_web_attention_start(fx->web, fx->t->pool);
	read_board(fx);
}

/* Moves the readings' clock to @minutes from now. */
static void
clock_at(
	Fixture *fx,
	gint     minutes
){
	AxisAttentionTuning tuning;

	memset(&tuning, 0, sizeof(tuning));
	tuning.clock_offset_us = minutes * MINUTES;
	axis_web_attention_set_tuning(fx->web, &tuning);
}

/* The bell of @cookie's user as its own request gives it (the body; "" for
 * a refusal). */
static gchar *
bell_of(
	Fixture     *fx,
	const gchar *cookie
){
	AxisTestReply reply = get_as(fx, cookie, "/attention/bell");
	gchar *body = g_strdup(reply.status == 200 ? reply.body : "");

	axis_test_reply_clear(&reply);
	return body;
}

static gchar *
page_of(
	Fixture     *fx,
	const gchar *cookie
){
	AxisTestReply reply = get_as(fx, cookie, "/attention");
	gchar *body;

	g_assert_cmpuint(reply.status, ==, 200);
	body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return body;
}

static void
set_fake(
	Fixture *fx,
	gint     count,
	gint     level,
	gint     newest
){
	g_atomic_int_set(&fx->fake.count, count);
	g_atomic_int_set(&fx->fake.level, level);
	g_atomic_int_set(&fx->fake.newest, newest);
}

/* A movie Axis manages, with its last search's outcome (%NULL: none) and
 * its destination (or none).  Returns its id. */
static gint64
add_movie(
	Fixture     *fx,
	const gchar *title,
	const gchar *outcome,
	gboolean     with_root,
	const gchar *hold
){
	g_autofree gchar *root = with_root ? g_strdup_printf("%" G_GINT64_FORMAT, fx->root_id) : g_strdup("NULL");
	g_autofree gchar *held = hold != NULL ? g_strdup_printf("'%s'", hold) : g_strdup("NULL");
	gint64 title_id = qi(fx, "INSERT INTO meta_title (kind, title, year, status, release_date, provider, provider_id)"
		" VALUES ('film', '%s', 2001, 'released', DATE '2001-03-04', 'fixture', 'm' || nextval('meta_title_id_seq'))"
		" RETURNING id", title);
	gint64 id = qi(fx, "INSERT INTO movie (title_id, quality_profile_id, root_id, search_hold) VALUES (%" G_GINT64_FORMAT
		", (SELECT id FROM quality_profile WHERE slug = 'balanced'), %s, %s) RETURNING id", title_id, root, held);

	if (outcome != NULL)
		sql(fx, "INSERT INTO movie_search (movie_id, cause, finished_at, outcome, outcome_text) VALUES (%"
			G_GINT64_FORMAT ", 'scheduled', now(), '%s', 'As the test made it.')", id, outcome);
	return id;
}

/* An indexer in @state, in it since @since_minutes ago, last contacted
 * @checked_minutes ago.  Returns its id. */
static gint64
add_indexer(
	Fixture     *fx,
	const gchar *name,
	const gchar *state,
	gint         since_minutes,
	gint         checked_minutes
){
	g_autoptr(GError) error = NULL;
	AxisIndexerSourceSpec source;
	gint64 id = 0;

	memset(&source, 0, sizeof(source));
	source.name = name;
	source.kind = AXIS_INDEXER_PROWLARR_NAME;
	source.address = NOWHERE;
	source.enabled = TRUE;
	source.secret = KEY;
	g_assert_true(axis_indexers_save_source(fx->indexers, 0, &source, &id, &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE indexer_source SET state = '%s', " NOT_WORKING_SINCE " = now() - interval '%d minutes',"
		" last_checked_at = now() - interval '%d minutes' WHERE id = %" G_GINT64_FORMAT, state, since_minutes,
		checked_minutes, id);
	return id;
}

/* ── The bell and the page with nothing waiting ─────────────────── */

/* Spec (web-shell): Nothing waits; The page is in no tab.  (attention):
 * Nothing waits. */
static void
test_nothing_waits(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	g_autofree gchar *page = NULL;
	const gchar *search;
	const gchar *bell;
	const gchar *widget;

	start(fx);
	reply = get_as(fx, fx->admin, "/test-things");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<a id=\"attention-bell\"");
	assert_contains(reply.body, "href=\"/attention\"");
	assert_contains(reply.body, "aria-label=\"Nothing needs attention\"");
	assert_contains(reply.body, "attn-bell-none");
	assert_lacks(reply.body, "attn-bell-badge");
	/* To the right of the search box's place, before the running-jobs
	 * indicator and the user's corner. */
	search = strstr(reply.body, "class=\"search-slot\"");
	bell = strstr(reply.body, "id=\"attention-bell\"");
	widget = strstr(reply.body, "class=\"user-menu\"");
	g_assert_nonnull(search);
	g_assert_nonnull(bell);
	g_assert_nonnull(widget);
	g_assert_true(search < bell && bell < widget);
	/* It works without script: a plain link.  With script, it asks for
	 * itself when the page is told. */
	assert_contains(reply.body, "hx-get=\"/attention/bell\"");
	assert_contains(reply.body, "hx-trigger=\"sse:attention\"");
	assert_contains(reply.body, "topic=attention");
	assert_lacks(reply.body, "style=\"");
	axis_test_reply_clear(&reply);

	page = page_of(fx, fx->admin);
	assert_contains(page, "<h1>Needs attention</h1>");
	assert_contains(page, "Nothing needs attention.");
	assert_lacks(page, "attn-row");
	/* No primary tab is marked; the bell is. */
	assert_contains(page, "aria-current=\"page\"");
	assert_lacks(page, "class=\"current\"");
	g_assert_nonnull(strstr(strstr(page, "id=\"attention-bell\""), "aria-current=\"page\""));
}

/* ── The sources ────────────────────────────────────────────────── */

/* Spec (attention): A disk; A short outage; Mends itself; Dismissed for one
 * user's "It happens again". */
static void
test_disk_offline(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *short_outage = NULL;
	g_autofree gchar *long_outage = NULL;
	g_autofree gchar *back = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *bell = NULL;
	AxisTestReply reply;

	start(fx);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*volume 'Attic'*is offline at*");
	axis_test_library_unplug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);

	/* Three minutes: Axis is still trying. */
	clock_at(fx, 3);
	read_board(fx);
	short_outage = page_of(fx, fx->admin);
	assert_contains(short_outage, "Nothing needs attention.");
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_clear_pointer(&bell, g_free);

	/* Eleven: a notice, under "Not working", naming the disk and not its
	 * path, linking to the disk's page. */
	clock_at(fx, 11);
	read_board(fx);
	long_outage = page_of(fx, fx->admin);
	assert_contains(long_outage, "id=\"attention-broken\"");
	assert_contains(long_outage, "<span>The disk </span><bdi>Attic</bdi><span> has been offline for 11 minutes.");
	assert_contains(long_outage, "the disk is not mounted");
	assert_lacks(long_outage, fx->disk);
	form = g_strdup_printf("<a href=\"/storage/volumes/%" G_GINT64_FORMAT "\">Open the disk</a>", fx->volume_id);
	assert_contains(long_outage, form);
	assert_contains(long_outage, "Since 20");
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention, 1 not working\"");
	assert_contains(bell, "attn-bell-broken");
	assert_contains(bell, "attn-bell-badge");
	assert_contains(bell, ">1</span>");
	g_clear_pointer(&bell, g_free);

	/* Dismissed, then the disk comes back: the notice is gone without anyone
	 * touching it; and when it goes again, that is a new occurrence. */
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("kind=volume.offline&subject=%" G_GINT64_FORMAT "&severity=3&count=1&newest=%"
		G_GINT64_FORMAT, fx->volume_id, qi(fx, "SELECT floor(extract(epoch FROM unusable_since))::bigint FROM volume"
		" WHERE id = %" G_GINT64_FORMAT, fx->volume_id));
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_clear_pointer(&bell, g_free);

	g_usleep(1100 * 1000);
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	read_board(fx);
	back = page_of(fx, fx->admin);
	assert_contains(back, "Nothing needs attention.");
	assert_lacks(back, "Attic");
	assert_lacks(back, "Dismissed (");

	axis_test_library_unplug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	read_board(fx);
	again = page_of(fx, fx->admin);
	assert_contains(again, "<bdi>Attic</bdi>");
	assert_contains(again, "id=\"attention-broken\"");
	assert_lacks(again, "Dismissed (");
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
}

/* Spec (attention): Several of a kind; One of a kind; Dealt with on its own
 * page.  And the Imports page's badge of a partly imported import. */
static void
test_imports(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *one = NULL;
	g_autofree gchar *three = NULL;
	g_autofree gchar *mixed = NULL;
	g_autofree gchar *done = NULL;
	AxisTestReply imports;

	start(fx);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state) VALUES"
		" ('movies', 'Lantern Bay (2025)', 'downloads/lantern.bay', 'blocked')");
	read_board(fx);
	one = page_of(fx, fx->admin);
	assert_contains(one, "id=\"attention-waiting\"");
	assert_contains(one, "1 import is blocked: it needs a person to decide what to do with its files.");
	assert_contains(one, "<a href=\"/imports\">Open Imports</a>");
	/* A count names no title. */
	assert_lacks(one, "Lantern Bay");

	sql(fx, "INSERT INTO import (module, title_label, source_path, state) VALUES"
		" ('movies', 'Copper Kettle Lane (2019)', 'downloads/copper', 'blocked'),"
		" ('movies', 'Gullwing Ferry (2021)', 'downloads/gullwing', 'blocked')");
	read_board(fx);
	three = page_of(fx, fx->admin);
	assert_contains(three, "3 imports are blocked: each needs a person to decide what to do with its files.");

	sql(fx, "INSERT INTO import (module, title_label, source_path, state, finished_at) VALUES"
		" ('tv', 'The Morning Tide Report', 'downloads/tide', 'partial', now())");
	read_board(fx);
	mixed = page_of(fx, fx->admin);
	assert_contains(mixed, "3 imports are blocked and 1 is partly done: each needs a person");

	/* The Imports page says of the one partly done what it is, not
	 * "Waiting". */
	imports = get_as(fx, fx->admin, "/imports");
	g_assert_cmpuint(imports.status, ==, 200);
	assert_contains(imports.body, "Partly imported");
	assert_contains(imports.body, "The Morning Tide Report");
	axis_test_reply_clear(&imports);

	/* Decided on their own page: the notice is gone by itself. */
	sql(fx, "UPDATE import SET state = 'dismissed', finished_at = now() WHERE state IN ('blocked', 'partial')");
	read_board(fx);
	done = page_of(fx, fx->admin);
	assert_contains(done, "Nothing needs attention.");
	assert_lacks(done, "import");
}

/* Spec (attention): A refused key (a download client's); the wait of a
 * client that does not answer; a client switched off. */
static void
test_download_client(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *early = NULL;
	g_autofree gchar *late = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *setup = NULL;
	g_autofree gchar *off = NULL;
	g_autofree gchar *link = NULL;
	gint64 since;

	start(fx);
	/* The client's state is written with since when, and since when stays
	 * while the state does. */
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download_client WHERE not_working_since IS NOT NULL"), ==, 0);
	g_assert_true(axis_downloads_test_client(fx->downloads, fx->client_id, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download_client WHERE state = 'unreachable'"
		" AND not_working_since IS NOT NULL"), ==, 1);
	since = qi(fx, "SELECT (extract(epoch FROM not_working_since) * 1000000)::bigint FROM download_client");
	g_usleep(20 * 1000);
	g_assert_true(axis_downloads_test_client(fx->downloads, fx->client_id, NULL, &error));
	g_assert_cmpint(qi(fx, "SELECT (extract(epoch FROM not_working_since) * 1000000)::bigint FROM download_client"), ==,
		since);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download_client WHERE last_checked_at > not_working_since"), ==, 1);

	/* Not answering for a moment, and for five minutes: Axis is trying. */
	read_board(fx);
	first = page_of(fx, fx->admin);
	assert_contains(first, "Nothing needs attention.");
	clock_at(fx, 5);
	read_board(fx);
	early = page_of(fx, fx->admin);
	assert_contains(early, "Nothing needs attention.");

	/* For half an hour: a notice. */
	clock_at(fx, 31);
	read_board(fx);
	late = page_of(fx, fx->admin);
	assert_contains(late, "id=\"attention-broken\"");
	assert_contains(late, "<span>The download client </span><bdi>Harbor</bdi><span> has not answered for 31 minutes."
		"</span>");
	link = g_strdup_printf("<a href=\"/downloads/clients/%" G_GINT64_FORMAT "\">Open the download client</a>",
		fx->client_id);
	assert_contains(late, link);

	/* Refused: at once, whatever the clock. */
	clock_at(fx, 0);
	sql(fx, "UPDATE download_client SET state = 'refused', not_working_since = now()");
	read_board(fx);
	refused = page_of(fx, fx->admin);
	assert_contains(refused, "<bdi>Harbor</bdi><span> refused the password or key Axis has for it.</span>");

	/* Set up so that it takes nothing of Axis's: at once too, with the
	 * client's words for what to change. */
	sql(fx, "UPDATE download_client SET state_message = 'Set up so that it cannot take Axis''s downloads: The Label "
		"plugin is not enabled in Deluge (Preferences, Plugins). Axis tells its torrents apart by a label.'");
	read_board(fx);
	setup = page_of(fx, fx->admin);
	assert_contains(setup, "<bdi>Harbor</bdi><span> cannot take Axis&#39;s downloads as it is set up: The Label plugin "
		"is not enabled in Deluge (Preferences, Plugins). Axis tells its torrents apart by a label.</span>");
	assert_lacks(setup, "refused the password or key");

	/* Switched off with nothing in progress: left out. */
	sql(fx, "UPDATE download_client SET enabled = false");
	read_board(fx);
	off = page_of(fx, fx->admin);
	assert_contains(off, "Nothing needs attention.");
}

/* Spec (attention): Order's indexer; A level can rise; An allowance used
 * up; the contact after the wait; more than five as one. */
static void
test_indexers(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *look = NULL;
	g_autofree gchar *once = NULL;
	g_autofree gchar *twice = NULL;
	g_autofree gchar *none_works = NULL;
	g_autofree gchar *many = NULL;
	g_autofree gchar *link = NULL;
	gint64 works;
	gint64 refused;
	gint64 quiet;
	guint i;

	start(fx);
	works = add_indexer(fx, "Driftwood", "ok", 600, 1);
	refused = add_indexer(fx, "Lanternfish", "refused", 0, 0);
	/* Found not answering 40 minutes ago by one contact, and not contacted
	 * since: one contact's bad luck is no notice. */
	quiet = add_indexer(fx, "Saltmarsh", "unreachable", 40, 40);
	/* Asked to wait, its allowance used up: it works, and that ends by
	 * itself. */
	sql(fx, "UPDATE indexer_source SET held_until = now() + interval '1 hour', hold_message = 'Asked to wait.',"
		" api_used = 100, api_max = 100, limits_at = now() WHERE id = %" G_GINT64_FORMAT, works);
	read_board(fx);
	look = page_of(fx, fx->admin);
	assert_contains(look, "id=\"attention-look\"");
	assert_lacks(look, "id=\"attention-broken\"");
	assert_contains(look, "<span>The indexer </span><bdi>Lanternfish</bdi><span> refused its API key.</span>");
	link = g_strdup_printf("<a href=\"/indexers/%" G_GINT64_FORMAT "\">Open the indexer</a>", refused);
	assert_contains(look, link);
	assert_lacks(look, "Saltmarsh");
	assert_lacks(look, "Driftwood");
	once = g_steal_pointer(&look);

	/* A contact 38 minutes after the first found it so: a notice. */
	sql(fx, "UPDATE indexer_source SET last_checked_at = now() - interval '2 minutes' WHERE id = %" G_GINT64_FORMAT,
		quiet);
	read_board(fx);
	twice = page_of(fx, fx->admin);
	assert_contains(twice, "<bdi>Saltmarsh</bdi><span> has not answered for 40 minutes.</span>");
	assert_contains(twice, "id=\"attention-look\"");

	/* The one that worked fails as well: every indexer notice is "Not
	 * working". */
	sql(fx, "UPDATE indexer_source SET state = 'failing', not_working_since = now() - interval '45 minutes',"
		" last_checked_at = now() WHERE id = %" G_GINT64_FORMAT, works);
	read_board(fx);
	none_works = page_of(fx, fx->admin);
	assert_contains(none_works, "id=\"attention-broken\"");
	assert_lacks(none_works, "id=\"attention-look\"");
	assert_contains(none_works, "<bdi>Driftwood</bdi><span> has been failing for 45 minutes.</span>");

	/* More than five: one notice with their number. */
	for (i = 0; i < 4; i++) {
		g_autofree gchar *name = g_strdup_printf("Tidepool %u", i + 1);

		add_indexer(fx, name, "refused", 0, 0);
	}
	read_board(fx);
	many = page_of(fx, fx->admin);
	assert_contains(many, "7 indexers are not working, and none of the others answers");
	assert_contains(many, "<a href=\"/indexers\">Open Indexers</a>");
	assert_lacks(many, "Tidepool");

	/* The indexer's state is written with since when, and a second failed
	 * contact moves only the time of the last one. */
	sql(fx, "UPDATE indexer_source SET state = 'ok', not_working_since = NULL WHERE id = %" G_GINT64_FORMAT, works);
	axis_indexers_test_source(fx->indexers, works, NULL, &error);
	g_clear_error(&error);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM indexer_source WHERE id = %" G_GINT64_FORMAT " AND state <> 'ok'"
		" AND not_working_since IS NOT NULL AND NOT last_checked_at > not_working_since", works), ==, 1);
	g_usleep(20 * 1000);
	axis_indexers_test_source(fx->indexers, works, NULL, &error);
	g_clear_error(&error);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM indexer_source WHERE id = %" G_GINT64_FORMAT
		" AND last_checked_at > not_working_since", works), ==, 1);
}

/* Spec (attention): A consequence; the movies' count and its reasons; read
 * only after the module's jobs. */
static void
test_movies(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *none = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *still = NULL;
	g_autofree gchar *three = NULL;

	start(fx);
	/* Ten movies that cannot be searched for because no indexer is set up:
	 * a consequence, whose cause has its own notice. */
	{
		guint i;

		for (i = 0; i < 10; i++) {
			g_autofree gchar *title = g_strdup_printf("Quiet Harbour %u", i + 1);

			add_movie(fx, title, "no_indexer", TRUE, NULL);
		}
	}
	/* (Each count is at least five minutes after the one before.) */
	clock_at(fx, 6);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	none = page_of(fx, fx->admin);
	assert_contains(none, "Nothing needs attention.");

	add_movie(fx, "Lantern Bay", "exhausted", TRUE, NULL);
	add_movie(fx, "Copper Kettle Lane", "exhausted", TRUE, NULL);
	clock_at(fx, 12);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	two = page_of(fx, fx->admin);
	assert_contains(two, "id=\"attention-waiting\"");
	assert_contains(two, "2 movies need attention, each because every acceptable release failed.");
	assert_contains(two, "<a href=\"/films/wanted?state=attention\">Open Movies, Wanted</a>");
	assert_lacks(two, "Lantern Bay");
	assert_lacks(two, "Quiet Harbour");

	/* The count is the heaviest reading: it is not made again while no job
	 * that can change it ended (another module's search does not count)... */
	add_movie(fx, "Gullwing Ferry", NULL, FALSE, NULL);
	clock_at(fx, 18);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	still = page_of(fx, fx->admin);
	assert_contains(still, "2 movies need attention");

	/* ...and is made after one did: an import, here. */
	axis_web_attention_job_ended(fx->web, "import.run");
	read_board(fx);
	three = page_of(fx, fx->admin);
	assert_contains(three, "3 movies need attention, most often because every acceptable release failed.");
}

/* Spec (attention): the series' count; A module switched off. */
static void
test_series(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *off = NULL;
	g_autofree gchar *bell = NULL;
	gint64 title;
	gint64 series;

	start(fx);
	title = qi(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'The Morning Tide Report', 2019, 'ended', 'fixture', 's1') RETURNING id");
	/* No library folder is its destination: only a person ends that. */
	series = qi(fx, "INSERT INTO series (title_id, quality_profile_id) VALUES (%" G_GINT64_FORMAT ","
		" (SELECT id FROM quality_profile WHERE slug = 'balanced')) RETURNING id", title);
	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true)", series);
	sql(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored) VALUES"
		" (%" G_GINT64_FORMAT ", 1, 1, 'Low Water', DATE '2019-03-04', true),"
		" (%" G_GINT64_FORMAT ", 1, 2, 'The Ropes', DATE '2019-03-11', true)", series, series);
	clock_at(fx, 6);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	one = page_of(fx, fx->admin);
	assert_contains(one, "1 series needs attention because no library folder is set as the destination.");
	assert_contains(one, "<a href=\"/series/wanted?state=attention\">Open TV, Wanted</a>");
	assert_lacks(one, "Morning Tide");

	/* The series are gone through fifty at a time: 121 are three batches.
	 * The job that follows the downloads ends every minute and causes no
	 * count; a search does. */
	sql(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id)"
		" SELECT 'series', 'Generated Series ' || i, 2019, 'ended', 'fixture', 'g' || i FROM generate_series(1, 120) i"
		" RETURNING id), s AS (INSERT INTO series (title_id, quality_profile_id) SELECT id,"
		" (SELECT id FROM quality_profile WHERE slug = 'balanced') FROM t RETURNING id),"
		" n AS (INSERT INTO series_season (series_id, number, monitored) SELECT id, 1, true FROM s RETURNING 1)"
		" INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" SELECT id, 1, 1, 'Low Water', DATE '2019-03-04', true FROM s");
	clock_at(fx, 12);
	axis_web_attention_job_ended(fx->web, "tv.follow");
	axis_web_attention_job_ended(fx->web, "tv.schedule");
	read_board(fx);
	g_clear_pointer(&one, g_free);
	one = page_of(fx, fx->admin);
	assert_contains(one, "1 series needs attention because");
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	g_clear_pointer(&one, g_free);
	one = page_of(fx, fx->admin);
	assert_contains(one, "121 series need attention, each because no library folder is set as the destination.");
	sql(fx, "DELETE FROM series WHERE id <> %" G_GINT64_FORMAT, series);
	clock_at(fx, 18);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
	assert_contains(bell, "attn-bell-waiting");

	/* The module switched off: no notice about series, shown or counted,
	 * from the very next page view. */
	g_assert_true(axis_module_registry_set_enabled(fx->registry, "tv", FALSE, &error));
	g_assert_no_error(error);
	off = page_of(fx, fx->admin);
	assert_contains(off, "Nothing needs attention.");
	g_clear_pointer(&bell, g_free);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	read_board(fx);
	g_clear_pointer(&off, g_free);
	off = page_of(fx, fx->admin);
	assert_contains(off, "Nothing needs attention.");
}

/* A file of the library's index, present, as a scan would have left it.
 * Returns its id. */
static gint64
add_library_file(
	Fixture *fx,
	guint    n
){
	return qi(fx, "INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ","
		" 'Brought %u/Brought %u.mkv', 'video', 2147483648, 1, 0, 1, 0, %u, 1, false, false, false, 1, 1, 1)"
		" RETURNING id", fx->root_id, fx->volume_id, n, n, 4200000 + n);
}

/* A movie a connection migrated, held as brought.  @with_file: with the
 * file the run linked, kept as a migrated file is.  Returns its id. */
static gint64
add_brought_movie(
	Fixture  *fx,
	gint64    source,
	guint     n,
	gboolean  with_file
){
	g_autofree gchar *title = g_strdup_printf("Brought Film %u", n);
	gint64 movie = add_movie(fx, title, NULL, TRUE, "brought");

	sql(fx, "INSERT INTO arr_brought (source_id, title_id, movie_id, label) SELECT %" G_GINT64_FORMAT
		", title_id, id, 'Brought Film' FROM movie WHERE id = %" G_GINT64_FORMAT, source, movie);
	if (with_file)
		sql(fx, "INSERT INTO movie_file (file_id, movie_id, hand_how, hand_by, hand_at, kept, kept_how) VALUES (%"
			G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'brought', 'root', now(), true, 'brought')",
			add_library_file(fx, n), movie);
	return movie;
}

/* A series a connection migrated, held as brought, with one aired episode.
 * @monitored: the episode is.  @with_file: it has the file the run linked. */
static void
add_brought_series(
	Fixture  *fx,
	gint64    source,
	guint     n,
	gboolean  monitored,
	gboolean  with_file
){
	gint64 title = qi(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'Brought Show %u', 2019, 'ended', 'fixture', 'bs%u') RETURNING id", n, n);
	gint64 series = qi(fx, "INSERT INTO series (title_id, quality_profile_id, search_hold) VALUES (%" G_GINT64_FORMAT ","
		" (SELECT id FROM quality_profile WHERE slug = 'balanced'), 'brought') RETURNING id", title);
	gint64 episode;

	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true)", series);
	episode = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored) VALUES"
		" (%" G_GINT64_FORMAT ", 1, 1, 'Low Water', DATE '2019-03-04', %s) RETURNING id", series,
		monitored ? "true" : "false");
	sql(fx, "INSERT INTO arr_brought (source_id, title_id, series_id, label) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Brought Show')", source, title, series);
	if (with_file) {
		gint64 file = add_library_file(fx, 500 + n);

		sql(fx, "INSERT INTO series_file (file_id, series_id, hand_how, hand_by, hand_at, kept, kept_how) VALUES (%"
			G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'brought', 'root', now(), true, 'brought')", file, series);
		sql(fx, "INSERT INTO series_file_episode (file_id, episode_id) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
			")", file, episode);
	}
}

/* Spec (attention): A migration that waits; Migrated titles that have their
 * files.  Only a held title that "Start searching" would have Axis search
 * for is counted: a monitored movie without a file, a series with a
 * monitored episode without one. */
static void
test_migration(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *kept = NULL;
	g_autofree gchar *waits = NULL;
	g_autofree gchar *started = NULL;
	g_autofree gchar *forgotten = NULL;
	g_autofree gchar *link = NULL;
	g_autofree gchar *link_plain = NULL;
	g_autofree gchar *link_kept = NULL;
	g_autofree gchar *link_tv = NULL;
	gint64 source;
	gint64 plain;
	gint64 all_kept;
	gint64 tv;
	gint64 movie;
	guint i;

	start(fx);
	/* A migration whose every movie has its file, kept: nothing waits, so
	 * there is no notice at all. */
	all_kept = qi(fx, "INSERT INTO arr_source (app, name, origin) VALUES ('radarr', 'Kept shelf', 'http://kept.test')"
		" RETURNING id");
	for (i = 0; i < 3; i++)
		add_brought_movie(fx, all_kept, 100 + i, TRUE);
	read_board(fx);
	kept = page_of(fx, fx->admin);
	assert_lacks(kept, "migrated from");
	assert_lacks(kept, "Open the migration");

	source = qi(fx, "INSERT INTO arr_source (app, name, origin) VALUES ('radarr', 'Old shelf', 'http://radarr.test')"
		" RETURNING id");
	for (i = 0; i < 12; i++) {
		/* Three have the file that was migrated, kept: starting searching
		 * changes nothing for them. */
		movie = add_brought_movie(fx, source, i + 1, i >= 1 && i <= 3);
		/* One is held because the other app has a file Axis does not see:
		 * "Start searching" does not end that. */
		if (i == 0)
			sql(fx, "UPDATE movie SET search_hold = 'file_unseen' WHERE id = %" G_GINT64_FORMAT, movie);
		/* One has no file and is not monitored: nothing searches for it,
		 * held or not. */
		if (i == 4)
			sql(fx, "UPDATE movie SET monitored = false WHERE id = %" G_GINT64_FORMAT, movie);
	}
	/* A connection named as its app is: the notice says the app once. */
	plain = qi(fx, "INSERT INTO arr_source (app, name, origin) VALUES ('radarr', 'radarr', 'http://plain.test')"
		" RETURNING id");
	add_brought_movie(fx, plain, 200, FALSE);
	add_brought_movie(fx, plain, 201, TRUE);
	/* Series: one with a monitored episode without a file; one whose episode
	 * has its file; one whose episode without a file is not monitored. */
	tv = qi(fx, "INSERT INTO arr_source (app, name, origin) VALUES ('sonarr', 'Sonarr', 'http://sonarr.test')"
		" RETURNING id");
	add_brought_series(fx, tv, 1, TRUE, FALSE);
	add_brought_series(fx, tv, 2, TRUE, TRUE);
	add_brought_series(fx, tv, 3, FALSE, FALSE);
	read_board(fx);
	waits = page_of(fx, fx->admin);
	assert_contains(waits, "id=\"attention-waiting\"");
	assert_contains(waits, "<span>7 movies migrated from Radarr (</span><bdi>Old shelf</bdi><span>) have no file. Axis "
		"does not search for them until you start searching.</span>");
	link = g_strdup_printf("<a href=\"/migrate/%" G_GINT64_FORMAT "\">Open the migration</a>", source);
	assert_contains(waits, link);
	assert_contains(waits, "<span>1 movie migrated from Radarr has no file. Axis does not search for it until you start "
		"searching.</span>");
	link_plain = g_strdup_printf("<a href=\"/migrate/%" G_GINT64_FORMAT "\">Open the migration</a>", plain);
	assert_contains(waits, link_plain);
	assert_contains(waits, "<span>1 series migrated from Sonarr has monitored episodes without a file. Axis does not "
		"search for them until you start searching.</span>");
	link_tv = g_strdup_printf("<a href=\"/migrate/%" G_GINT64_FORMAT "\">Open the migration</a>", tv);
	assert_contains(waits, link_tv);
	link_kept = g_strdup_printf("<a href=\"/migrate/%" G_GINT64_FORMAT "\">Open the migration</a>", all_kept);
	assert_lacks(waits, link_kept);
	assert_lacks(waits, "wait for you to start searching");
	assert_lacks(waits, "Brought Film");
	assert_lacks(waits, "Brought Show");

	/* Two connections are forgotten: their held titles have a notice of
	 * their own, counted the same way, that leads to the one step that starts
	 * them; the connections' own notices are gone. */
	sql(fx, "DELETE FROM arr_source WHERE id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")", source, tv);
	read_board(fx);
	forgotten = page_of(fx, fx->admin);
	assert_contains(forgotten, "<span>7 movies migrated from Radarr through a connection that was forgotten have no "
		"file. Axis does not search for them until you start them.</span>");
	assert_contains(forgotten, "<span>1 series migrated from Sonarr through a connection that was forgotten has "
		"monitored episodes without a file. Axis does not search for them until you start it.</span>");
	assert_contains(forgotten, "<a href=\"/migrate/held\">Start the held titles</a>");
	assert_lacks(forgotten, link);
	assert_lacks(forgotten, link_tv);
	assert_contains(forgotten, link_plain);

	/* "Start searching" was selected. */
	sql(fx, "UPDATE movie SET search_hold = NULL WHERE search_hold = 'brought'");
	sql(fx, "UPDATE series SET search_hold = NULL WHERE search_hold = 'brought'");
	read_board(fx);
	started = page_of(fx, fx->admin);
	assert_lacks(started, "migrated from");
}

/* Spec (attention): a details provider that refused its key. */
static void
test_provider_refused(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *csrf = NULL;
	const gchar *extra[3];
	AxisTestReply opened;
	AxisTestReply reply;

	start(fx);
	before = page_of(fx, fx->admin);
	assert_contains(before, "Nothing needs attention.");

	axis_test_tvdb_refuse(fx->tvdb, TRUE);
	g_assert_true(axis_settings_set(fx->settings, AXIS_META_TVDB_SETTING_KEY, AXIS_TEST_TVDB_KEY, &error));
	g_assert_no_error(error);
	opened = get_as(fx, fx->admin, "/metadata");
	csrf = axis_test_web_csrf_token(opened.body);
	axis_test_reply_clear(&opened);
	extra[0] = "X-CSRF-Token";
	extra[1] = csrf;
	extra[2] = NULL;
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/metadata/test-key", fx->admin, extra,
		"provider=tvdb");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);

	read_board(fx);
	refused = page_of(fx, fx->admin);
	assert_contains(refused, "id=\"attention-broken\"");
	assert_contains(refused, "TheTVDB refused the key Axis has");
	assert_contains(refused, "<a href=\"/metadata\">Open Movie and TV details</a>");
	assert_lacks(refused, AXIS_TEST_TVDB_KEY);
}

/* ── The levels ─────────────────────────────────────────────────── */

/* Spec (attention): Order.  (web-shell): Something waits; A large number. */
static void
test_levels_and_count(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *bell = NULL;
	const gchar *broken;
	const gchar *waiting;
	const gchar *look;

	start(fx);
	set_fake(fx, 2, AXIS_ATTENTION_BROKEN, 5);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state) VALUES"
		" ('movies', 'Lantern Bay (2025)', 'downloads/lantern.bay', 'blocked'),"
		" ('movies', 'Copper Kettle Lane (2019)', 'downloads/copper', 'blocked')");
	add_indexer(fx, "Driftwood", "ok", 600, 1);
	add_indexer(fx, "Lanternfish", "refused", 0, 0);
	read_board(fx);

	page = page_of(fx, fx->admin);
	broken = strstr(page, "id=\"attention-broken\"");
	waiting = strstr(page, "id=\"attention-waiting\"");
	look = strstr(page, "id=\"attention-look\"");
	g_assert_nonnull(broken);
	g_assert_nonnull(waiting);
	g_assert_nonnull(look);
	g_assert_true(broken < waiting && waiting < look);
	assert_contains(page, "<h2>Not working</h2>");
	assert_contains(page, "<h2>Waiting for you</h2>");
	assert_contains(page, "<h2>Worth a look</h2>");
	/* A name is text in its own <bdi>: markup in it is escaped. */
	assert_contains(page, "<bdi>Pier &lt;Nine&gt;</bdi>");
	assert_lacks(page, "<Nine>");

	/* The number is of notices, not of the things they count. */
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"3 things need attention, 1 not working\"");
	assert_contains(bell, ">3</span>");
}

/* ── Dismissal ──────────────────────────────────────────────────── */

/* Spec (attention): Dismissed for one user; More of them; Fewer of them;
 * Show again; a level that rises; it happens again. */
static void
test_dismiss(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *bell = NULL;
	AxisTestReply reply;

	start(fx);
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 10);
	read_board(fx);
	page = page_of(fx, fx->admin);
	/* The form carries what the page shows, and the session's token. */
	assert_contains(page, "action=\"/attention/dismiss\"");
	assert_contains(page, "method=\"post\"");
	assert_contains(page, "name=\"_csrf\"");
	assert_contains(page, "<input type=\"hidden\" name=\"kind\" value=\"test.thing\"");
	assert_contains(page, "<input type=\"hidden\" name=\"count\" value=\"3\"");
	assert_contains(page, "<input type=\"hidden\" name=\"newest\" value=\"10\"");
	g_clear_pointer(&page, g_free);

	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", "kind=test.thing&subject=&severity=2&count=3&newest=10");
	g_assert_cmpuint(reply.status, ==, 303);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/attention");
	axis_test_reply_clear(&reply);

	/* Out of that user's count and into their dismissed list... */
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_clear_pointer(&bell, g_free);
	page = page_of(fx, fx->admin);
	assert_contains(page, "Nothing needs attention.");
	assert_contains(page, "<summary>Dismissed (1)</summary>");
	assert_contains(page, "action=\"/attention/restore\"");
	assert_contains(page, "Show again");
	assert_contains(page, "3 test things wait at ");
	g_clear_pointer(&page, g_free);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal WHERE user_id = 1 AND kind = 'test.thing'"
		" AND subject = '' AND severity = 2 AND count = 3 AND newest = 10"), ==, 1);

	/* ...and the other administrator still sees and counts it. */
	bell = bell_of(fx, fx->ops);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
	g_clear_pointer(&bell, g_free);
	page = page_of(fx, fx->ops);
	assert_contains(page, "id=\"attention-waiting\"");
	assert_lacks(page, "Dismissed (");
	g_clear_pointer(&page, g_free);

	/* It does not come back with time, nor with fewer. */
	clock_at(fx, 60 * 24 * 40);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_clear_pointer(&bell, g_free);
	set_fake(fx, 2, AXIS_ATTENTION_WAITING, 10);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_clear_pointer(&bell, g_free);

	/* More of them: back. */
	set_fake(fx, 4, AXIS_ATTENTION_WAITING, 10);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
	g_clear_pointer(&bell, g_free);

	/* As dismissed again; then it happens again (a later "newest"): back. */
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 10);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_clear_pointer(&bell, g_free);
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 11);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
	g_clear_pointer(&bell, g_free);

	/* More serious: back. */
	set_fake(fx, 3, AXIS_ATTENTION_BROKEN, 10);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention, 1 not working\"");
	g_clear_pointer(&bell, g_free);

	/* Show again: the row is gone and the notice is back in the list. */
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 10);
	read_board(fx);
	reply = post_as(fx, fx->admin, TRUE, "/attention/restore", "kind=test.thing&subject=");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 0);
}

/* Spec (attention): A forged form.  And a dismissal is of what is there:
 * never of more than the board holds, never of a thing that is not on it. */
static void
test_dismiss_refusals(Fixture *fx, gconstpointer data)
{
	static const gchar *const bad_forms[] = {
		"kind=Test.Thing&subject=&severity=2&count=3&newest=10",
		"kind=test.thing&subject=../../x&severity=2&count=3&newest=10",
		"kind=test.thing&subject=&severity=9&count=3&newest=10",
		"kind=test.thing&subject=&severity=2&count=-1&newest=10",
		"kind=test.thing&subject=&severity=2&count=3&newest=ten",
		"subject=&severity=2&count=3&newest=10"
	};
	g_autofree gchar *bell = NULL;
	AxisTestReply reply;
	guint i;

	start(fx);
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 10);
	read_board(fx);

	/* Without the session's CSRF token: refused, nothing dismissed. */
	reply = post_as(fx, fx->admin, FALSE, "/attention/dismiss", "kind=test.thing&subject=&severity=2&count=3&newest=10");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Without a session at all. */
	reply = post_as(fx, NULL, FALSE, "/attention/dismiss", "kind=test.thing&subject=&severity=2&count=3&newest=10");
	g_assert_cmpuint(reply.status, >=, 300);
	if (reply.status == 303)
		g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"), "/login"));
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 0);
	for (i = 0; i < G_N_ELEMENTS(bad_forms); i++) {
		reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", bad_forms[i]);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
	}
	/* A thing that is not on the board: nothing to dismiss. */
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", "kind=test.other&subject=&severity=3&count=9&newest=9");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 0);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
	g_clear_pointer(&bell, g_free);

	/* More than is there: what is stored is what is there, so one more
	 * brings it back. */
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss",
		"kind=test.thing&subject=&severity=3&count=999999&newest=999999");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal WHERE user_id = 1 AND severity = 2 AND count = 3"
		" AND newest = 10"), ==, 1);
	set_fake(fx, 4, AXIS_ATTENTION_WAITING, 10);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
}

/* What was dismissed is read from the database when the readings start: a
 * dismissal outlasts the daemon. */
static void
test_dismissals_are_kept(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *mine = NULL;
	g_autofree gchar *theirs = NULL;

	sql(fx, "INSERT INTO attention_dismissal (user_id, kind, subject, severity, count, newest) VALUES"
		" (1, 'test.thing', '', 2, 3, 10)");
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 10);
	start(fx);
	mine = page_of(fx, fx->admin);
	assert_contains(mine, "Nothing needs attention.");
	assert_contains(mine, "<summary>Dismissed (1)</summary>");
	theirs = bell_of(fx, fx->ops);
	assert_contains(theirs, "aria-label=\"1 thing needs attention\"");

	/* A deleted account's dismissals go with it. */
	sql(fx, "DELETE FROM app_user WHERE id = 1");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 0);
}

/* ── Who sees what ──────────────────────────────────────────────── */

/* Spec (attention): An ordinary user; An administrator.  Every source has
 * a notice here, and a user who is not an administrator is shown none of
 * it, by any of the four routes or in any header. */
static void
test_ordinary_user(Fixture *fx, gconstpointer data)
{
	static const gchar *const secrets[] = {
		"Attic", "Harbor", "Lanternfish", "Old shelf", "Lantern Bay", "Pier", "test things", "is blocked", "refused",
		"offline", "migrated", "wait for you", "attention-bell", "attn-", "/attention"
	};
	static const gchar *const pages[] = { "/test-things", "/storage", "/imports", "/films", "/downloads" };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *admin_page = NULL;
	g_autofree gchar *admin_bell = NULL;
	AxisTestReply reply;
	gint64 source;
	gint64 movie;
	guint i;
	guint k;

	start(fx);
	set_fake(fx, 2, AXIS_ATTENTION_BROKEN, 5);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state) VALUES"
		" ('movies', 'Lantern Bay (2025)', 'downloads/lantern.bay', 'blocked')");
	add_indexer(fx, "Lanternfish", "refused", 0, 0);
	sql(fx, "UPDATE download_client SET state = 'refused', not_working_since = now()");
	add_movie(fx, "Lantern Bay", "exhausted", TRUE, NULL);
	source = qi(fx, "INSERT INTO arr_source (app, name, origin) VALUES ('radarr', 'Old shelf', 'http://radarr.test')"
		" RETURNING id");
	movie = add_movie(fx, "Copper Kettle Lane", NULL, TRUE, "brought");
	sql(fx, "INSERT INTO arr_brought (source_id, title_id, movie_id, label) SELECT %" G_GINT64_FORMAT
		", title_id, id, 'Copper Kettle Lane' FROM movie WHERE id = %" G_GINT64_FORMAT, source, movie);
	clock_at(fx, 6);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	admin_page = page_of(fx, fx->admin);
	assert_contains(admin_page, "1 movie needs attention because every acceptable release failed.");
	g_clear_pointer(&admin_page, g_free);

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*volume 'Attic'*is offline at*");
	axis_test_library_unplug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	clock_at(fx, 17);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);

	/* The administrator sees all six: the movie's destination is on the
	 * disk that is offline now, so the movie is a consequence of what has
	 * its own notice, and is not counted any more. */
	admin_page = page_of(fx, fx->admin);
	admin_bell = bell_of(fx, fx->admin);
	assert_contains(admin_page, "<bdi>Attic</bdi>");
	assert_contains(admin_page, "<bdi>Harbor</bdi>");
	assert_contains(admin_page, "<bdi>Lanternfish</bdi>");
	assert_contains(admin_page, "<bdi>Old shelf</bdi>");
	assert_contains(admin_page, "1 import is blocked");
	assert_contains(admin_page, "2 test things wait at ");
	assert_lacks(admin_page, "needs attention because");
	assert_contains(admin_bell, "aria-label=\"6 things need attention, 4 not working\"");

	/* The page and the posts refuse the other user... */
	reply = get_as(fx, fx->viewer, "/attention");
	g_assert_cmpuint(reply.status, ==, 403);
	for (k = 0; k < G_N_ELEMENTS(secrets) - 3; k++)
		assert_lacks(reply.body, secrets[k]);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/attention?part=list");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, TRUE, "/attention/dismiss", "kind=test.thing&subject=&severity=3&count=2&newest=5");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, TRUE, "/attention/restore", "kind=test.thing&subject=");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 0);

	/* ...the bell's own request answers them 403 with nothing in it (which
	 * is what takes the bell off a page left open)... */
	reply = get_as(fx, fx->viewer, "/attention/bell");
	g_assert_cmpuint(reply.status, ==, 403);
	g_assert_cmpuint(reply.length, ==, 0);
	axis_test_reply_clear(&reply);

	/* ...and no page of theirs has a bell, a count or a word of a notice
	 * in its header. */
	for (i = 0; i < G_N_ELEMENTS(pages); i++) {
		const gchar *header_end;
		g_autofree gchar *header = NULL;

		reply = get_as(fx, fx->viewer, pages[i]);
		g_assert_cmpuint(reply.status, ==, 200);
		header_end = strstr(reply.body, "</header>");
		g_assert_nonnull(header_end);
		header = g_strndup(reply.body, (gsize)(header_end - reply.body));
		assert_lacks(header, "attention-bell");
		assert_lacks(header, "attn-");
		assert_lacks(header, "need attention");
		assert_lacks(header, "needs attention");
		assert_lacks(header, "topic=attention");
		axis_test_reply_clear(&reply);
	}
	reply = get_as(fx, fx->viewer, "/test-things");
	for (k = 0; k < G_N_ELEMENTS(secrets); k++) {
		/* "Test things" is the page's own title. */
		if (strcmp(secrets[k], "test things") != 0)
			assert_lacks(reply.body, secrets[k]);
	}
	axis_test_reply_clear(&reply);
	/* The dashboard has no card of what needs attention for them (slice N2:
	 * the card is the head of the page's list, and they have no list), and
	 * not a word of a notice. */
	reply = get_as(fx, fx->viewer, "/");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "href=\"/attention\"");
	assert_lacks(reply.body, "dash-attention");
	for (k = 0; k < G_N_ELEMENTS(secrets); k++) {
		/* The disk is on their Disk space card by its name and its state,
		 * and a movie they may open in "Movies added lately" by its title. */
		if (strcmp(secrets[k], "Attic") != 0 && strcmp(secrets[k], "offline") != 0 &&
		    strcmp(secrets[k], "Lantern Bay") != 0)
			assert_lacks(reply.body, secrets[k]);
	}
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/");
	assert_contains(reply.body, "id=\"dash-attention\"");
	assert_contains(reply.body, "<a href=\"/attention\">All 6 on the Needs attention page</a>");
	axis_test_reply_clear(&reply);

	/* Without a session: no page at all. */
	reply = get_as(fx, NULL, "/attention");
	g_assert_cmpuint(reply.status, !=, 200);
	assert_lacks(reply.body, "Attic");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, NULL, "/attention/bell");
	g_assert_cmpuint(reply.status, !=, 200);
	assert_lacks(reply.body, "attention-bell");
	axis_test_reply_clear(&reply);
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
}

/* ── What it costs ──────────────────────────────────────────────── */

/* Spec (attention): Many page views.  No statement and no reading for a
 * hundred pages, a hundred bells and a hundred lists, with notices and a
 * dismissal in memory. */
static void
test_page_views_cost_nothing(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	guint readings;
	gint calls;
	guint i;

	start(fx);
	set_fake(fx, 3, AXIS_ATTENTION_BROKEN, 10);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state) VALUES"
		" ('movies', 'Lantern Bay (2025)', 'downloads/lantern.bay', 'blocked')");
	read_board(fx);
	reply = post_as(fx, fx->ops, TRUE, "/attention/dismiss", "kind=import.blocked&subject=&severity=2&count=1&newest=1");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	/* The post asked for a reading: let it pass. */
	read_board(fx);
	while (g_main_context_iteration(NULL, FALSE))
		;

	watch_statements(fx->t->pool);
	readings = axis_web_attention_get_readings(fx->web);
	calls = g_atomic_int_get(&fx->fake.calls);
	for (i = 0; i < 100; i++) {
		reply = get_as(fx, i % 2 == 0 ? fx->admin : fx->ops, "/test-things");
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, i % 2 == 0 ? "aria-label=\"2 things need attention, 1 not working\"" :
			"aria-label=\"1 thing needs attention, 1 not working\"");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, "/attention/bell");
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->ops, "/attention");
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->viewer, "/test-things");
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
	}
	assert_no_statement_for_the_board(fx->t->pool);
	g_assert_cmpuint(axis_web_attention_get_readings(fx->web), ==, readings);
	g_assert_cmpint(g_atomic_int_get(&fx->fake.calls), ==, calls);
}

/* Spec (attention): A burst of changes.  Fifty jobs that end within a
 * moment are one reading, and the gap between two readings is kept. */
static void
test_burst_is_one_reading(Fixture *fx, gconstpointer data)
{
	AxisAttentionTuning tuning;
	gint64 until;
	guint readings;
	gint calls;
	guint i;

	start(fx);
	memset(&tuning, 0, sizeof(tuning));
	tuning.min_gap_ms = 400;
	axis_web_attention_set_tuning(fx->web, &tuning);
	/* Past the gap since the last reading. */
	until = g_get_monotonic_time() + 500 * 1000;
	while (g_get_monotonic_time() < until)
		g_main_context_iteration(NULL, FALSE);

	readings = axis_web_attention_get_readings(fx->web);
	calls = g_atomic_int_get(&fx->fake.calls);
	/* As the queue tells the Jobs pages, which tell the board. */
	for (i = 0; i < 50; i++) {
		AxisJobEvent event;

		memset(&event, 0, sizeof(event));
		event.type = AXIS_JOB_EVENT_STATE;
		event.id = 1000 + i;
		event.kind = (gchar *)"import.run";
		event.queue = (gchar *)"downloads";
		event.state = AXIS_JOB_STATE_SUCCEEDED;
		event.progress = -1.0;
		axis_web_jobs_bridge_event(fx->jobs, &event);
	}
	pump_until_reading(fx, readings);
	g_assert_cmpint(g_atomic_int_get(&fx->fake.calls), ==, calls + 1);
	/* Nothing more follows by itself. */
	until = g_get_monotonic_time() + 900 * 1000;
	while (g_get_monotonic_time() < until)
		g_main_context_iteration(NULL, FALSE);
	g_assert_cmpuint(axis_web_attention_get_readings(fx->web), ==, readings + 1);
	g_assert_cmpint(g_atomic_int_get(&fx->fake.calls), ==, calls + 1);

	/* A job that only started, or wrote its progress, changes nothing. */
	for (i = 0; i < 5; i++) {
		AxisJobEvent event;

		memset(&event, 0, sizeof(event));
		event.type = i % 2 == 0 ? AXIS_JOB_EVENT_STATE : AXIS_JOB_EVENT_PROGRESS;
		event.id = 2000 + i;
		event.kind = (gchar *)"import.run";
		event.queue = (gchar *)"downloads";
		event.state = AXIS_JOB_STATE_RUNNING;
		event.progress = 0.5;
		axis_web_jobs_bridge_event(fx->jobs, &event);
	}
	until = g_get_monotonic_time() + 900 * 1000;
	while (g_get_monotonic_time() < until)
		g_main_context_iteration(NULL, FALSE);
	g_assert_cmpuint(axis_web_attention_get_readings(fx->web), ==, readings + 1);
}

/* Spec (attention): A source that fails. */
static void
test_failing_source(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *mended = NULL;

	start(fx);
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 10);
	read_board(fx);

	g_atomic_int_set(&fx->fake.fail, 1);
	set_fake(fx, 9, AXIS_ATTENTION_WAITING, 10);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state) VALUES"
		" ('movies', 'Lantern Bay (2025)', 'downloads/lantern.bay', 'blocked')");
	read_board(fx);
	page = page_of(fx, fx->admin);
	/* Its last notice is still shown, and the page says since when; the
	 * other sources' are fresh. */
	assert_contains(page, "3 test things wait at ");
	assert_contains(page, "Axis could not read the test things at its last look. What this page says about them is "
		"unchanged since 20");
	assert_contains(page, "1 import is blocked");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*the test things could not be read*"), ==, 1);

	g_atomic_int_set(&fx->fake.fail, 0);
	read_board(fx);
	mended = page_of(fx, fx->admin);
	assert_contains(mended, "9 test things wait at ");
	assert_lacks(mended, "could not read");
}

/*
 * A stop while a reading waits on the database (spec attention: A stop while
 * the database does not answer).  The reading is in a statement that takes
 * %BLOCK_SECONDS and has no deadline on this side, as a source's is when the
 * database goes silent under it; the stop ends within a second all the same,
 * the statement is given up, no further source is run, and what the reading
 * gave is thrown away.  (The stop waited for the reading: before, for as long
 * as the statement took, and at a daemon whose database had gone silent for
 * the sum of every source's deadline, which ended tests/test-daemon.c's
 * /daemon/health/does-not-block.)
 */
static void
test_stop_while_blocked(Fixture *fx, gconstpointer data)
{
	gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
	guint readings;
	gint after;
	gint64 began;
	gint64 took;

	start(fx);
	readings = axis_web_attention_get_readings(fx->web);
	after = g_atomic_int_get(&fx->fake.after);
	g_assert_cmpint(after, >, 0);

	fx->fake.pool = fx->t->pool;
	g_atomic_int_set(&fx->fake.block, 1);
	axis_web_attention_changed(fx->web);
	while (g_atomic_int_get(&fx->fake.entered) == 0) {
		g_assert_cmpint(g_get_monotonic_time(), <, deadline);
		g_main_context_iteration(NULL, FALSE);
		g_usleep(5 * 1000);
	}
	/* The statement is with the server by now. */
	g_usleep(300 * 1000);
	g_assert_cmpint(g_atomic_int_get(&fx->fake.answered), ==, 0);

	began = g_get_monotonic_time();
	axis_web_stop(fx->web);
	took = g_get_monotonic_time() - began;
	g_test_message("the stop took %" G_GINT64_FORMAT " ms", took / 1000);
	g_assert_cmpint(took, <, 1 * G_USEC_PER_SEC);

	/* The statement was given up, the source after it was not run, and the
	 * reading does not count. */
	g_assert_cmpint(g_atomic_int_get(&fx->fake.entered), ==, 1);
	g_assert_cmpint(g_atomic_int_get(&fx->fake.answered), ==, 0);
	g_assert_cmpint(g_atomic_int_get(&fx->fake.after), ==, after);
	g_assert_cmpuint(axis_web_attention_get_readings(fx->web), ==, readings);
	/* Nothing is read after a stop, whatever happens. */
	g_atomic_int_set(&fx->fake.block, 0);
	axis_web_attention_changed(fx->web);
	while (g_main_context_iteration(NULL, FALSE))
		;
	g_assert_cmpuint(axis_web_attention_get_readings(fx->web), ==, readings);
	/* The connection of the statement that was given up went back to the
	 * pool, which closed it. */
	g_assert_cmpuint(axis_db_pool_get_n_in_use(fx->t->pool), ==, 0);
}

/* ── Live ───────────────────────────────────────────────────────── */

/* Spec (web-live): A new notice; Nothing changed; Nothing in the event;
 * Another tab. */
static void
test_live(Fixture *fx, gconstpointer data)
{
	g_autoptr(AxisTestStream) admin = NULL;
	g_autoptr(AxisTestStream) viewer = NULL;
	g_autofree gchar *list = NULL;
	const gchar *const htmx[] = { "HX-Request", "true", NULL };
	AxisTestReply reply;
	guint changes;

	start(fx);
	admin = axis_test_stream_open(fx->port, "/events?topic=attention:admin", fx->admin, 0);
	g_assert_true(axis_test_stream_wait_for(admin, "\r\n\r\n", 5000));
	g_assert_cmpuint(axis_test_stream_get_status(admin), ==, 200);
	/* The topic is administrators': anyone else is refused, and hears
	 * nothing, not even that something changed. */
	reply = get_as(fx, fx->viewer, "/events?topic=attention:admin");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	viewer = axis_test_stream_open(fx->port, "/events?topic=attention", fx->viewer, 0);
	g_assert_true(axis_test_stream_wait_for(viewer, "\r\n\r\n", 5000));

	/* A notice comes: the event, with nothing of it. */
	set_fake(fx, 3, AXIS_ATTENTION_BROKEN, 10);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state) VALUES"
		" ('movies', 'Lantern Bay (2025)', 'downloads/lantern.bay', 'blocked')");
	changes = axis_web_attention_get_changes(fx->web);
	read_board(fx);
	g_assert_true(axis_test_stream_wait_for(admin, "event: attention", 5000));
	g_assert_cmpuint(axis_web_attention_get_changes(fx->web), ==, changes + 1);
	g_assert_cmpuint(axis_test_stream_count(admin, "event: attention"), ==, 1);
	/* The event says only that something changed. */
	g_assert_null(strstr(axis_test_stream_get_text(admin), "Pier"));
	g_assert_null(strstr(axis_test_stream_get_text(admin), "import"));
	g_assert_null(strstr(axis_test_stream_get_text(admin), "Lantern"));
	g_assert_null(strstr(axis_test_stream_get_text(admin), "test"));
	g_assert_nonnull(strstr(axis_test_stream_get_text(admin), "data: changed"));
	/* Someone following the name the topic once had (open to everyone)
	 * hears nothing. */
	g_assert_cmpuint(axis_test_stream_count(viewer, "event: attention"), ==, 0);
	g_assert_null(strstr(axis_test_stream_get_text(viewer), "data: changed"));

	/* The same notices again: nothing is published. */
	read_board(fx);
	read_board(fx);
	g_assert_cmpuint(axis_web_attention_get_changes(fx->web), ==, changes + 1);
	g_assert_cmpuint(axis_test_stream_count(admin, "event: attention"), ==, 1);

	/* A dismissal tells the user's other pages. */
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", "kind=test.thing&subject=&severity=3&count=3&newest=10");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	{
		gint64 until = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;

		while (axis_test_stream_count(admin, "event: attention") < 2 && g_get_monotonic_time() < until)
			axis_test_stream_wait_for(admin, "never sent", 50);
		g_assert_cmpuint(axis_test_stream_count(admin, "event: attention"), >=, 2);
	}

	/* What a page asks for when told: its own list, and its own bell. */
	reply = axis_test_web_request(fx->session, fx->port, "GET", "/attention?part=list", fx->admin, htmx, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_true(g_str_has_prefix(reply.body, "<div "));
	assert_contains(reply.body, "id=\"attention-list\"");
	assert_contains(reply.body, "hx-get=\"/attention?part=list\"");
	assert_contains(reply.body, "hx-trigger=\"sse:attention\"");
	assert_contains(reply.body, "1 import is blocked");
	assert_contains(reply.body, "<summary>Dismissed (1)</summary>");
	assert_lacks(reply.body, "<html");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/attention/bell");
	g_assert_true(g_str_has_prefix(reply.body, "<a "));
	assert_contains(reply.body, "id=\"attention-bell\"");
	assert_contains(reply.body, "aria-label=\"1 thing needs attention\"");
	assert_contains(reply.body, "hx-swap=\"outerHTML\"");
	axis_test_reply_clear(&reply);
}

/* A shell whose readings were not started (every other test program's) has a
 * quiet bell for administrators, follows no topic for it and reads nothing. */
static void
test_not_started(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	set_fake(fx, 3, AXIS_ATTENTION_BROKEN, 10);
	axis_web_attention_changed(fx->web);
	axis_web_attention_job_ended(fx->web, "import.run");
	while (g_main_context_iteration(NULL, FALSE))
		;
	watch_statements(fx->t->pool);
	reply = get_as(fx, fx->admin, "/test-things");
	assert_contains(reply.body, "aria-label=\"Nothing needs attention\"");
	assert_lacks(reply.body, "topic=attention");
	assert_lacks(reply.body, "hx-get=\"/attention/bell\"");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing needs attention.");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(axis_web_attention_get_readings(fx->web), ==, 0);
	g_assert_cmpint(g_atomic_int_get(&fx->fake.calls), ==, 0);
	assert_no_statement_for_the_board(fx->t->pool);
}

/* ── The review's findings ──────────────────────────────────────── */

/* "Since 2026-11-22 19:34:37 UTC" of the first row of @page that has one. */
static gchar *
since_of(const gchar *page)
{
	const gchar *from = strstr(page, "Since ");
	const gchar *to = from != NULL ? strstr(from, " UTC") : NULL;

	g_assert_nonnull(to);
	return g_strndup(from, (gsize)(to - from));
}

/* Finding 1: the movies are counted after a search or an import ended, not
 * after the jobs that only follow or schedule (which run every minute); no
 * sooner than five minutes after the count before, whatever ended; and after
 * ten minutes whatever happened. */
static void
test_titles_are_counted_seldom(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *one = NULL;
	g_autofree gchar *follow = NULL;
	g_autofree gchar *search = NULL;
	g_autofree gchar *floor = NULL;
	g_autofree gchar *past_floor = NULL;
	g_autofree gchar *by_time = NULL;

	start(fx);
	add_movie(fx, "Lantern Bay", "exhausted", TRUE, NULL);
	clock_at(fx, 20);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	one = page_of(fx, fx->admin);
	assert_contains(one, "1 movie needs attention");

	/* The jobs that follow the downloads and plan the searches end every
	 * minute: they cause no count, even past the five minutes. */
	add_movie(fx, "Copper Kettle Lane", "exhausted", TRUE, NULL);
	clock_at(fx, 26);
	axis_web_attention_job_ended(fx->web, "movies.follow");
	axis_web_attention_job_ended(fx->web, "movies.schedule");
	axis_web_attention_job_ended(fx->web, "download.track");
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	follow = page_of(fx, fx->admin);
	assert_contains(follow, "1 movie needs attention");

	/* A search that ended does. */
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	search = page_of(fx, fx->admin);
	assert_contains(search, "2 movies need attention");

	/* Another one a minute later does not: five minutes between two counts. */
	add_movie(fx, "Gullwing Ferry", "exhausted", TRUE, NULL);
	clock_at(fx, 27);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	floor = page_of(fx, fx->admin);
	assert_contains(floor, "2 movies need attention");
	/* It is remembered, and counted once the five minutes are over. */
	clock_at(fx, 32);
	read_board(fx);
	past_floor = page_of(fx, fx->admin);
	assert_contains(past_floor, "3 movies need attention");

	/* With nothing ended: after ten minutes, not before. */
	add_movie(fx, "The Morning Tide Report", "exhausted", TRUE, NULL);
	clock_at(fx, 38);
	read_board(fx);
	g_clear_pointer(&past_floor, g_free);
	past_floor = page_of(fx, fx->admin);
	assert_contains(past_floor, "3 movies need attention");
	clock_at(fx, 43);
	read_board(fx);
	by_time = page_of(fx, fx->admin);
	assert_contains(by_time, "4 movies need attention");
}

/* small-batch, 1: a person's own change (here: a movie removed by its form)
 * is counted at the next reading, without the five minutes' floor; two such
 * counts are at least the gap apart; a job's end still waits for the floor;
 * and a post that is refused asks for no count. */
static void
test_titles_follow_a_person(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *page = NULL;
	AxisTestReply reply;
	gint64 film;

	start(fx);
	film = add_movie(fx, "Lantern Bay", "exhausted", TRUE, NULL);
	first = g_strdup_printf("/films/%" G_GINT64_FORMAT "/remove", film);
	film = add_movie(fx, "Copper Kettle Lane", "exhausted", TRUE, NULL);
	second = g_strdup_printf("/films/%" G_GINT64_FORMAT "/remove", film);
	add_movie(fx, "Gullwing Ferry", "exhausted", TRUE, NULL);
	clock_at(fx, 20);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	page = page_of(fx, fx->admin);
	assert_contains(page, "3 movies need attention");

	/* A minute later, well within the floor: one removed, and the count says
	 * so at once. */
	clock_at(fx, 21);
	reply = post_as(fx, fx->admin, TRUE, first, "keep_files=yes&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	read_board(fx);
	g_clear_pointer(&page, g_free);
	page = page_of(fx, fx->admin);
	assert_contains(page, "2 movies need attention");

	/* Another at once: within the gap, the count stays... */
	reply = post_as(fx, fx->admin, TRUE, second, "keep_files=yes&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	read_board(fx);
	g_clear_pointer(&page, g_free);
	page = page_of(fx, fx->admin);
	assert_contains(page, "2 movies need attention");
	/* ...and the change is remembered: counted once the gap is over, still
	 * within the floor. */
	clock_at(fx, 22);
	read_board(fx);
	g_clear_pointer(&page, g_free);
	page = page_of(fx, fx->admin);
	assert_contains(page, "1 movie needs attention");

	/* A search's end still waits for the floor after the last count. */
	add_movie(fx, "The Morning Tide Report", "exhausted", TRUE, NULL);
	clock_at(fx, 23);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	g_clear_pointer(&page, g_free);
	page = page_of(fx, fx->admin);
	assert_contains(page, "1 movie needs attention");
	clock_at(fx, 28);
	read_board(fx);
	g_clear_pointer(&page, g_free);
	page = page_of(fx, fx->admin);
	assert_contains(page, "2 movies need attention");

	/* A post that is refused changes nothing, and asks for no count. */
	add_movie(fx, "Harbour Lights", "exhausted", TRUE, NULL);
	clock_at(fx, 29);
	reply = post_as(fx, fx->admin, TRUE, first, "");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	read_board(fx);
	g_clear_pointer(&page, g_free);
	page = page_of(fx, fx->admin);
	assert_contains(page, "2 movies need attention");
}

/* small-batch, 1: the series' count goes through the series fifty at a time,
 * over as many readings as it needs.  A person's change while it is under
 * way begins it again (the series it went through may have changed): the
 * count it finishes includes the change, and is not finished first with what
 * it read before (which would show 3,000 here). */
static void
test_series_count_begins_again(Fixture *fx, gconstpointer data)
{
	AxisAttentionTuning tuning;
	AxisTestReply reply;
	g_autofree gchar *action = NULL;
	g_autofree gchar *page = NULL;
	gint64 title;
	gint64 first;
	guint readings = 0;

	start(fx);
	title = qi(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'The Morning Tide Report', 2019, 'ended', 'fixture', 's1') RETURNING id");
	first = qi(fx, "INSERT INTO series (title_id, quality_profile_id) VALUES (%" G_GINT64_FORMAT ","
		" (SELECT id FROM quality_profile WHERE slug = 'balanced')) RETURNING id", title);
	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true)", first);
	sql(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored) VALUES"
		" (%" G_GINT64_FORMAT ", 1, 1, 'Low Water', DATE '2019-03-04', true)", first);
	clock_at(fx, 6);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	page = page_of(fx, fx->admin);
	assert_contains(page, "1 series needs attention");

	/* 2,999 more: sixty batches, more than one reading of 20 ms goes
	 * through. */
	sql(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id)"
		" SELECT 'series', 'Generated Series ' || i, 2019, 'ended', 'fixture', 'g' || i FROM generate_series(1, 2999) i"
		" RETURNING id), s AS (INSERT INTO series (title_id, quality_profile_id) SELECT id,"
		" (SELECT id FROM quality_profile WHERE slug = 'balanced') FROM t RETURNING id),"
		" n AS (INSERT INTO series_season (series_id, number, monitored) SELECT id, 1, true FROM s RETURNING 1)"
		" INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" SELECT id, 1, 1, 'Low Water', DATE '2019-03-04', true FROM s");
	memset(&tuning, 0, sizeof(tuning));
	tuning.deadline_ms = 20;
	tuning.clock_offset_us = 12 * MINUTES;
	axis_web_attention_set_tuning(fx->web, &tuning);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_once(fx);
	/* The count is under way, the first series behind it: a person removes
	 * that one. */
	g_clear_pointer(&page, g_free);
	page = page_of(fx, fx->admin);
	assert_contains(page, "1 series needs attention");
	action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/remove", first);
	reply = post_as(fx, fx->admin, TRUE, action, "keep_files=yes&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	/* The first count finished after the change has it. */
	do {
		g_assert_cmpuint(readings, <, 400);
		read_once(fx);
		readings++;
		g_clear_pointer(&page, g_free);
		page = page_of(fx, fx->admin);
	} while (strstr(page, "1 series needs attention") != NULL);
	g_test_message("the count began again took %u readings", readings);
	assert_lacks(page, "3,000 series");
	assert_lacks(page, "3000 series");
	assert_contains(page, "2999 series need attention");
}

/* ── Stop monitoring from Wanted ────────────────────────────────── */

/* The page a post's redirect leads to, read as @cookie's user. */
static gchar *
followed(
	Fixture       *fx,
	const gchar   *cookie,
	AxisTestReply *reply
){
	const gchar *location = axis_test_reply_header(reply, "Location");
	AxisTestReply page;
	gchar *body;

	g_assert_cmpuint(reply->status, ==, 303);
	g_assert_nonnull(location);
	page = get_as(fx, cookie, location);
	g_assert_cmpuint(page.status, ==, 200);
	body = g_steal_pointer(&page.body);
	axis_test_reply_clear(&page);
	return body;
}

static gchar *
body_of(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	AxisTestReply page = get_as(fx, cookie, path);
	gchar *body;

	g_assert_cmpuint(page.status, ==, 200);
	body = g_steal_pointer(&page.body);
	axis_test_reply_clear(&page);
	return body;
}

static void
assert_tick(
	const gchar *body,
	gint64       id,
	gboolean     there
){
	g_autofree gchar *name = g_strdup_printf("name=\"pick_%" G_GINT64_FORMAT "\"", id);

	if (there)
		assert_contains(body, name);
	else
		assert_lacks(body, name);
}

/* Spec (movies): Stop monitoring many at once from Wanted. */
static void
test_wanted_unmonitor_movies(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *body = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *board = NULL;
	g_autoptr(GString) many = g_string_new("which=all&reason=exhausted&all=");
	AxisTestReply reply;
	gint64 lantern;
	gint64 copper;
	gint64 gullwing;
	gint64 pebble;
	gint64 kettle;
	gint64 harbour;
	guint i;

	start(fx);
	lantern = add_movie(fx, "Lantern Bay", "exhausted", TRUE, NULL);
	copper = add_movie(fx, "Copper Kettle Lane", "exhausted", TRUE, NULL);
	harbour = add_movie(fx, "Harbour Lights", "exhausted", TRUE, NULL);
	gullwing = add_movie(fx, "Gullwing Ferry", "no_indexer", TRUE, NULL);
	/* No destination: stopping it keeps it without one. */
	pebble = add_movie(fx, "Pebble Harbour", NULL, FALSE, NULL);
	/* Its import is blocked: in flight, which not monitoring it does not end. */
	kettle = add_movie(fx, "Kettle Point", NULL, TRUE, NULL);
	sql(fx, "INSERT INTO import (module, owner_id, title_label, source_path, state) VALUES ('movies', %"
		G_GINT64_FORMAT ", 'Kettle Point (2001)', 'downloads/kettle.point', 'blocked')", kettle);
	clock_at(fx, 20);
	axis_web_attention_job_ended(fx->web, "movies.search");
	read_board(fx);
	board = page_of(fx, fx->admin);
	/* (The blocked import and the missing indexer are told by their own
	 * lines.) */
	assert_contains(board, "4 movies need attention");

	/* The tab: a tick for each that not monitoring puts right, one button,
	 * and the reasons, each a link to its own. */
	body = body_of(fx, fx->admin, "/films/wanted?state=attention");
	assert_contains(body, "Stop monitoring the selected");
	assert_contains(body, "action=\"/films/wanted/unmonitor\"");
	assert_tick(body, lantern, TRUE);
	assert_tick(body, pebble, TRUE);
	assert_tick(body, gullwing, TRUE);
	assert_tick(body, kettle, FALSE);
	assert_lacks(body, "Stop monitoring all");
	assert_contains(body, "reason=exhausted");
	assert_contains(body, "Every acceptable release failed");
	assert_contains(body, "No destination");
	g_clear_pointer(&body, g_free);
	/* A viewer sees the list, not the form. */
	body = body_of(fx, fx->viewer, "/films/wanted?state=attention");
	assert_contains(body, "Lantern Bay");
	assert_lacks(body, "Stop monitoring");
	assert_lacks(body, "pick_");
	g_clear_pointer(&body, g_free);
	/* One reason: its films alone, and the button for all of them. */
	body = body_of(fx, fx->admin, "/films/wanted?state=attention&reason=exhausted");
	assert_contains(body, "Stop monitoring all 3 that need attention for this reason");
	assert_contains(body, "Copper Kettle Lane");
	assert_lacks(body, "Gullwing Ferry");
	assert_lacks(body, "Kettle Point");
	g_clear_pointer(&body, g_free);

	/* Refused: a viewer, a post without its token, a post that names none,
	 * one that names too many, the button of a reason without the reason. */
	form = g_strdup_printf("which=picked&pick_%" G_GINT64_FORMAT "=yes", lantern);
	reply = post_as(fx, fx->viewer, TRUE, "/films/wanted/unmonitor", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, FALSE, "/films/wanted/unmonitor", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, TRUE, "/films/wanted/unmonitor", "which=picked");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	for (i = 1; i <= AXIS_WEB_UNMONITOR_MAX + 1; i++)
		g_string_append_printf(many, "%s%u", i > 1 ? "," : "", i);
	reply = post_as(fx, fx->admin, TRUE, "/films/wanted/unmonitor", many->str);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("which=all&all=%" G_GINT64_FORMAT, lantern);
	reply = post_as(fx, fx->admin, TRUE, "/films/wanted/unmonitor", form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM movie WHERE NOT monitored"), ==, 0);

	/* The ticked: two stopped, the blocked import left, one gone. */
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("which=picked&pick_%" G_GINT64_FORMAT "=yes&pick_%" G_GINT64_FORMAT "=yes&pick_%"
		G_GINT64_FORMAT "=yes&pick_999999=yes", gullwing, pebble, kettle);
	reply = post_as(fx, fx->admin, TRUE, "/films/wanted/unmonitor", form);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/films/wanted?state=attention&stopped=2"
		"&in_flight=1&gone=1&done=unmonitored&at=wanted-list#wanted-list");
	body = followed(fx, fx->admin, &reply);
	axis_test_reply_clear(&reply);
	assert_contains(body, "2 movies are no longer monitored: Axis does not search for them by itself. Each change is "
		"in its history with your name. 2 were left as they were: 1 needs attention for a blocked import or a "
		"download left at its client, which stopping the monitoring does not end; 1 removed since the page was "
		"shown.");
	assert_lacks(body, "Gullwing Ferry");
	assert_lacks(body, "Pebble Harbour");
	assert_contains(body, "Kettle Point");
	g_clear_pointer(&body, g_free);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM movie WHERE NOT monitored"), ==, 2);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM movie WHERE id = %" G_GINT64_FORMAT " AND NOT monitored"
		" AND root_id IS NULL", pebble), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM movie_event WHERE movie_id = %" G_GINT64_FORMAT " AND by_user = 'root'"
		" AND text = 'Changed by root: not monitored.'", gullwing), ==, 1);

	/* The button of a reason: of what the page listed, only what still needs
	 * attention for it. */
	sql(fx, "DELETE FROM movie_search WHERE movie_id = %" G_GINT64_FORMAT, lantern);
	sql(fx, "UPDATE movie_search SET outcome = 'none_acceptable' WHERE movie_id = %" G_GINT64_FORMAT, harbour);
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("which=all&reason=exhausted&all=%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%"
		G_GINT64_FORMAT, lantern, copper, harbour);
	reply = post_as(fx, fx->admin, TRUE, "/films/wanted/unmonitor", form);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/films/wanted?state=attention&reason=exhausted"
		"&stopped=1&not_needed=1&other=1&done=unmonitored&at=wanted-list#wanted-list");
	body = followed(fx, fx->admin, &reply);
	axis_test_reply_clear(&reply);
	assert_contains(body, "1 movie is no longer monitored: Axis does not search for it by itself. Each change is in "
		"its history with your name. 2 were left as they were: 1 no longer needed attention; 1 needs attention for "
		"another reason now.");
	assert_contains(body, "No movie needs attention for this reason.");
	g_clear_pointer(&body, g_free);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM movie WHERE NOT monitored AND id IN (%" G_GINT64_FORMAT ",%"
		G_GINT64_FORMAT ",%" G_GINT64_FORMAT ")", lantern, copper, harbour), ==, 1);

	/* The count follows: the rejected alone is left of its own.  (The
	 * readings the pages' requests let run counted the first post; a
	 * person's count is made at most every few seconds, so the clock moves
	 * on.) */
	clock_at(fx, 21);
	read_board(fx);
	g_clear_pointer(&board, g_free);
	board = page_of(fx, fx->admin);
	assert_contains(board, "1 movie needs attention because the profile rejected what was found.");
}

/* Spec (tv): Stop monitoring many at once from Wanted; one series'. */
static void
test_wanted_unmonitor_series(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *body = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *board = NULL;
	g_autofree gchar *where = NULL;
	gint64 morning;
	gint64 watch;
	gint64 low_water;
	gint64 ropes;
	gint64 slack;
	gint64 mooring;
	gint64 fog;

	start(fx);
	/* Two series with no library folder as their destination. */
	morning = qi(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'The Morning Tide Report', 2019, 'ended', 'fixture', 's1') RETURNING id)"
		" INSERT INTO series (title_id, quality_profile_id) SELECT id, (SELECT id FROM quality_profile"
		" WHERE slug = 'balanced') FROM t RETURNING id");
	watch = qi(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'Harbour Watch', 2020, 'ended', 'fixture', 's2') RETURNING id)"
		" INSERT INTO series (title_id, quality_profile_id) SELECT id, (SELECT id FROM quality_profile"
		" WHERE slug = 'balanced') FROM t RETURNING id");
	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true), (%"
		G_GINT64_FORMAT ", 1, true)", morning, watch);
	low_water = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 1, 'Low Water', DATE '2019-03-04', true) RETURNING id", morning);
	ropes = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 2, 'The Ropes', DATE '2019-03-11', true) RETURNING id", morning);
	slack = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 1, 'Slack Tide', DATE '2020-05-01', true) RETURNING id", watch);
	mooring = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 2, 'Mooring Lines', DATE '2020-05-08', true) RETURNING id", watch);
	fog = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 3, 'Fog Bell', DATE '2020-05-15', true) RETURNING id", watch);
	clock_at(fx, 6);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	board = page_of(fx, fx->admin);
	assert_contains(board, "2 series need attention");

	/* The tab: a tick for each, the reasons, the series. */
	body = body_of(fx, fx->admin, "/series/wanted?state=attention");
	assert_contains(body, "Stop monitoring the selected");
	assert_contains(body, "action=\"/series/wanted/unmonitor\"");
	assert_tick(body, low_water, TRUE);
	assert_tick(body, fog, TRUE);
	assert_lacks(body, "Stop monitoring all");
	assert_contains(body, "reason=no_root");
	assert_contains(body, "No destination");
	/* Each tick is named for a screen reader. */
	assert_contains(body, "aria-label=\"Select ");
	/* No list of every series: a series' page leads to its own. */
	assert_lacks(body, "name=\"series\"");
	assert_lacks(body, "Show every series");
	g_clear_pointer(&body, g_free);
	body = body_of(fx, fx->viewer, "/series/wanted?state=attention");
	assert_contains(body, "Low Water");
	assert_lacks(body, "pick_");
	assert_lacks(body, "Stop monitoring");
	g_clear_pointer(&body, g_free);
	/* One reason of one series: its episodes alone, and the button for all
	 * of them. */
	path = g_strdup_printf("/series/wanted?state=attention&reason=no_root&series=%" G_GINT64_FORMAT, watch);
	body = body_of(fx, fx->admin, path);
	assert_contains(body, "Stop monitoring all 3 that need attention for this reason");
	assert_contains(body, "Fog Bell");
	assert_lacks(body, "Low Water");
	assert_contains(body, "Only the episodes of ");
	assert_contains(body, "href=\"/series/wanted?state=attention&amp;reason=no_root\"><bdi>Show every series</bdi></a>");
	g_clear_pointer(&body, g_free);
	/* A series' page leads there for its own. */
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/series/%" G_GINT64_FORMAT, morning);
	body = body_of(fx, fx->admin, path);
	g_clear_pointer(&where, g_free);
	where = g_strdup_printf("/series/wanted?state=attention&amp;series=%" G_GINT64_FORMAT, morning);
	assert_contains(body, where);
	assert_contains(body, "Stop monitoring several of these at once");
	g_clear_pointer(&body, g_free);

	/* A viewer's post is refused. */
	form = g_strdup_printf("which=picked&pick_%" G_GINT64_FORMAT "=yes", low_water);
	{
		AxisTestReply reply = post_as(fx, fx->viewer, TRUE, "/series/wanted/unmonitor", form);

		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
	}

	/* The ticked one, in the series' history with the person's name. */
	{
		AxisTestReply reply = post_as(fx, fx->admin, TRUE, "/series/wanted/unmonitor", form);

		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/series/wanted?state=attention&stopped=1"
			"&done=unmonitored&at=wanted-list#wanted-list");
		body = followed(fx, fx->admin, &reply);
		axis_test_reply_clear(&reply);
	}
	assert_contains(body, "1 episode is no longer monitored: Axis does not search for it by itself.");
	assert_lacks(body, "Low Water");
	assert_contains(body, "The Ropes");
	g_clear_pointer(&body, g_free);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_episode WHERE id = %" G_GINT64_FORMAT " AND NOT monitored",
		low_water), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_event WHERE episode_id = %" G_GINT64_FORMAT
		" AND kind = 'monitored' AND by_user = 'root'", low_water), ==, 1);

	/* Every one of the reason the page listed for one series. */
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("which=all&reason=no_root&series=%" G_GINT64_FORMAT "&all=%" G_GINT64_FORMAT ",%"
		G_GINT64_FORMAT ",%" G_GINT64_FORMAT, watch, slack, mooring, fog);
	{
		AxisTestReply reply = post_as(fx, fx->admin, TRUE, "/series/wanted/unmonitor", form);
		g_autofree gchar *expected = g_strdup_printf("/series/wanted?state=attention&reason=no_root&series=%"
			G_GINT64_FORMAT "&stopped=3&done=unmonitored&at=wanted-list#wanted-list", watch);

		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, expected);
		body = followed(fx, fx->admin, &reply);
		axis_test_reply_clear(&reply);
	}
	assert_contains(body, "3 episodes are no longer monitored: Axis does not search for them by itself.");
	assert_contains(body, "No episode needs attention for this reason.");
	g_clear_pointer(&body, g_free);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_episode WHERE NOT monitored"), ==, 4);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_episode WHERE id = %" G_GINT64_FORMAT " AND monitored",
		ropes), ==, 1);

	/* The count follows: one series still needs attention. */
	clock_at(fx, 7);
	read_board(fx);
	g_clear_pointer(&board, g_free);
	board = page_of(fx, fx->admin);
	assert_contains(board, "1 series needs attention");
}

/* Spec (tv): The box Series on Wanted: name contains, case ignored, from two
 * characters, in the counting itself; kept by the tabs, the reasons, the
 * pages and the buttons. */
static void
test_wanted_series_search(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *body = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *expected = NULL;
	gint64 morning;
	gint64 watch;
	gint64 low_water;
	gint64 slack;
	gint64 mooring;
	gint64 fog;

	start(fx);
	morning = qi(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'The Morning Tide Report', 2019, 'ended', 'fixture', 's1') RETURNING id)"
		" INSERT INTO series (title_id, quality_profile_id) SELECT id, (SELECT id FROM quality_profile"
		" WHERE slug = 'balanced') FROM t RETURNING id");
	watch = qi(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'Harbour Watch', 2020, 'ended', 'fixture', 's2') RETURNING id)"
		" INSERT INTO series (title_id, quality_profile_id) SELECT id, (SELECT id FROM quality_profile"
		" WHERE slug = 'balanced') FROM t RETURNING id");
	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true), (%"
		G_GINT64_FORMAT ", 1, true)", morning, watch);
	low_water = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 1, 'Low Water', DATE '2019-03-04', true) RETURNING id", morning);
	slack = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 1, 'Slack Tide', DATE '2020-05-01', true) RETURNING id", watch);
	mooring = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 2, 'Mooring Lines', DATE '2020-05-08', true) RETURNING id", watch);
	fog = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 3, 'Fog Bell', DATE '2020-05-15', true) RETURNING id", watch);
	clock_at(fx, 6);

	/* The box, empty, on every tab; no Clear while it is empty. */
	body = body_of(fx, fx->admin, "/series/wanted");
	assert_contains(body, "<label for=\"wanted-series\">Series</label>");
	assert_contains(body, "name=\"q\"");
	assert_contains(body, "Low Water");
	assert_contains(body, "Fog Bell");
	assert_lacks(body, ">Clear<");
	g_clear_pointer(&body, g_free);

	/* Part of the name, in another case: that series' episodes alone, the
	 * tabs counting them alone and keeping the search. */
	body = body_of(fx, fx->admin, "/series/wanted?state=attention&q=hARBOUR");
	assert_contains(body, "Fog Bell");
	assert_contains(body, "Slack Tide");
	assert_lacks(body, "Low Water");
	assert_contains(body, "value=\"hARBOUR\"");
	assert_contains(body, "href=\"/series/wanted?q=hARBOUR\"");
	assert_contains(body, "href=\"/series/wanted?state=attention&amp;q=hARBOUR\"");
	assert_contains(body, "href=\"/series/wanted?state=attention&amp;reason=no_root&amp;q=hARBOUR\"");
	assert_contains(body, "<span>Needs attention</span><span class=\"tab-count\">3</span>");
	assert_contains(body, "href=\"/series/wanted?state=attention\">Clear</a>");
	/* The form keeps the tab; the form that stops keeps the search. */
	assert_contains(body, "name=\"state\" value=\"attention\"");
	assert_contains(body, "name=\"q\" value=\"hARBOUR\"");
	g_clear_pointer(&body, g_free);

	/* One reason within the search: the button for all of them counts the
	 * search's episodes alone. */
	body = body_of(fx, fx->admin, "/series/wanted?state=attention&reason=no_root&q=watch");
	assert_contains(body, "Stop monitoring all 3 that need attention for this reason");
	assert_lacks(body, "Low Water");
	assert_contains(body, "name=\"reason\" value=\"no_root\"");
	g_clear_pointer(&body, g_free);
	body = body_of(fx, fx->admin, "/series/wanted?state=attention&reason=no_root&q=tide");
	assert_contains(body, "Stop monitoring all 1 that need attention for this reason");
	assert_contains(body, "Low Water");
	assert_lacks(body, "Fog Bell");
	g_clear_pointer(&body, g_free);

	/* One character: no filter, and the page says why. */
	body = body_of(fx, fx->admin, "/series/wanted?q=w");
	assert_contains(body, "Type at least 2 characters of the name: until then, every series is listed.");
	assert_contains(body, "Low Water");
	assert_contains(body, "Fog Bell");
	g_clear_pointer(&body, g_free);

	/* Nothing matches: said, with the way back. */
	body = body_of(fx, fx->admin, "/series/wanted?q=Lighthouse");
	assert_contains(body, "No episode of a series whose name contains &quot;Lighthouse&quot; is on this list.");
	assert_lacks(body, "Low Water");
	g_clear_pointer(&body, g_free);

	/* A % or _ is matched as itself. */
	body = body_of(fx, fx->admin, "/series/wanted?q=%25%25");
	assert_contains(body, "No episode of a series whose name contains");
	g_clear_pointer(&body, g_free);

	/* Every one of the reason the searched list listed; back to the same
	 * search. */
	form = g_strdup_printf("which=all&reason=no_root&q=watch&all=%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%"
		G_GINT64_FORMAT, slack, mooring, fog);
	{
		AxisTestReply reply = post_as(fx, fx->admin, TRUE, "/series/wanted/unmonitor", form);

		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/series/wanted?state=attention&reason=no_root"
			"&q=watch&stopped=3&done=unmonitored&at=wanted-list#wanted-list");
		body = followed(fx, fx->admin, &reply);
		axis_test_reply_clear(&reply);
	}
	assert_contains(body, "3 episodes are no longer monitored");
	assert_contains(body, "value=\"watch\"");
	g_clear_pointer(&body, g_free);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_episode WHERE id = %" G_GINT64_FORMAT " AND monitored",
		low_water), ==, 1);
	/* A search that is not one the list takes is not carried back. */
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("which=picked&q=w&pick_%" G_GINT64_FORMAT "=yes", low_water);
	{
		AxisTestReply reply = post_as(fx, fx->admin, TRUE, "/series/wanted/unmonitor", form);

		expected = g_strdup("/series/wanted?state=attention&stopped=1&done=unmonitored&at=wanted-list#wanted-list");
		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, expected);
		axis_test_reply_clear(&reply);
	}
}


/* The tag of the first <@element> whose attributes match @attribute, or
 * NULL. */
static gchar *
tag_of(
	const gchar *body,
	const gchar *element,
	const gchar *attribute
){
	g_autofree gchar *pattern = g_strdup_printf("<%s[^>]*%s[^>]*>", element, attribute);
	g_autoptr(GRegex) tag = g_regex_new(pattern, 0, 0, NULL);
	g_autoptr(GMatchInfo) info = NULL;

	if (!g_regex_match(tag, body, 0, &info))
		return NULL;
	return g_match_info_fetch(info, 0);
}

/* Whether the tick of @id is ticked; it must be there. */
static gboolean
tick_ticked(
	const gchar *body,
	gint64       id
){
	g_autofree gchar *name = g_strdup_printf("name=\"pick_%" G_GINT64_FORMAT "\"", id);
	g_autofree gchar *tag = tag_of(body, "input", name);

	g_assert_nonnull(tag);
	return strstr(tag, "checked") != NULL;
}

/* A Wanted list as "picks" leaves it (select-all): the box in the heading of
 * the first column, ticked or not, asking htmx for @other (the list's own
 * address with "picks" the other way, as written in the page); the links,
 * @links (the list's address with its query, as written) with "picks"; no
 * script. */
static void
assert_wanted_picks(
	const gchar *body,
	const gchar *noun,
	gboolean     ticked,
	const gchar *other,
	const gchar *links
){
	g_autofree gchar *box = tag_of(body, "input", "id=\"wanted-picks-all\"");
	g_autofree gchar *table = tag_of(body, "table", "id=\"wanted-picks\"");
	g_autofree gchar *label = g_strdup_printf("aria-label=\"Select all %s on this page\"", noun);
	g_autofree gchar *get = g_strdup_printf("hx-get=\"%s\"", other);
	g_autofree gchar *all = g_strdup_printf("<a href=\"%s&amp;picks=all#wanted-list\">Select all</a>", links);
	g_autofree gchar *none = g_strdup_printf("<a href=\"%s&amp;picks=none#wanted-list\">Select none</a>", links);
	g_autoptr(GRegex) script = g_regex_new("<script(?![^>]*\\ssrc=)", 0, 0, NULL);
	g_autoptr(GRegex) handler = g_regex_new("<[a-zA-Z][^>]*\\son[a-z]+=", 0, 0, NULL);

	g_assert_nonnull(box);
	g_assert_nonnull(table);
	assert_contains(box, label);
	assert_contains(box, get);
	assert_contains(box, "hx-target=\"#wanted-picks\"");
	assert_contains(box, "hx-select=\"#wanted-picks\"");
	assert_contains(box, "hx-swap=\"outerHTML\"");
	assert_contains(box, "hx-trigger=\"change\"");
	g_assert_null(strstr(box, "name="));
	g_assert_true((strstr(box, "checked") != NULL) == ticked);
	assert_contains(body, all);
	assert_contains(body, none);
	g_assert_false(g_regex_match(script, body, 0, NULL));
	g_assert_false(g_regex_match(handler, body, 0, NULL));
	assert_lacks(body, "<noscript");
}

/* Spec (web-shell): Select all and Select none on Wanted, for Movies and TV:
 * none ticked by default, "picks=all" ticks every one of the page,
 * "picks=none" none, any other value is the default; the box keeps the tab,
 * the reason, the series, the search and the page; what is posted is the
 * ticked boxes, as before, and the list comes back without "picks". */
static void
test_wanted_select_all(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *body = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *links = NULL;
	gint64 lantern;
	gint64 copper;
	gint64 kettle;
	gint64 watch;
	gint64 slack;
	gint64 mooring;

	start(fx);
	lantern = add_movie(fx, "Lantern Bay", "exhausted", TRUE, NULL);
	copper = add_movie(fx, "Copper Kettle Lane", "exhausted", TRUE, NULL);
	/* Its import is blocked: no tick, whatever the address says. */
	kettle = add_movie(fx, "Kettle Point", NULL, TRUE, NULL);
	sql(fx, "INSERT INTO import (module, owner_id, title_label, source_path, state) VALUES ('movies', %"
		G_GINT64_FORMAT ", 'Kettle Point (2001)', 'downloads/kettle.point', 'blocked')", kettle);
	watch = qi(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'Harbour Watch', 2020, 'ended', 'fixture', 's2') RETURNING id)"
		" INSERT INTO series (title_id, quality_profile_id) SELECT id, (SELECT id FROM quality_profile"
		" WHERE slug = 'balanced') FROM t RETURNING id");
	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true)", watch);
	slack = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 1, 'Slack Tide', DATE '2020-05-01', true) RETURNING id", watch);
	mooring = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 2, 'Mooring Lines', DATE '2020-05-08', true) RETURNING id", watch);
	clock_at(fx, 20);

	/* Movies, by default: no tick ticked, nor the box, which asks for all. */
	body = body_of(fx, fx->admin, "/films/wanted?state=attention");
	g_assert_false(tick_ticked(body, lantern));
	g_assert_false(tick_ticked(body, copper));
	assert_tick(body, kettle, FALSE);
	assert_wanted_picks(body, "movies", FALSE, "/films/wanted?state=attention&amp;picks=all",
		"/films/wanted?state=attention");
	/* The column keeps its heading. */
	assert_contains(body, "<th class=\"col-name\" scope=\"col\">Movie<input ");
	g_clear_pointer(&body, g_free);
	/* All: every tick of the page ticked, and the box, which asks for none;
	 * the one in flight has none still. */
	body = body_of(fx, fx->admin, "/films/wanted?state=attention&picks=all");
	g_assert_true(tick_ticked(body, lantern));
	g_assert_true(tick_ticked(body, copper));
	assert_tick(body, kettle, FALSE);
	assert_wanted_picks(body, "movies", TRUE, "/films/wanted?state=attention&amp;picks=none",
		"/films/wanted?state=attention");
	g_clear_pointer(&body, g_free);
	/* One reason's: the reason is kept. */
	body = body_of(fx, fx->admin, "/films/wanted?state=attention&reason=exhausted&picks=all");
	g_assert_true(tick_ticked(body, lantern));
	assert_wanted_picks(body, "movies", TRUE, "/films/wanted?state=attention&amp;reason=exhausted&amp;picks=none",
		"/films/wanted?state=attention&amp;reason=exhausted");
	g_clear_pointer(&body, g_free);
	/* None, and a value that is neither: unticked. */
	body = body_of(fx, fx->admin, "/films/wanted?state=attention&picks=none");
	g_assert_false(tick_ticked(body, lantern));
	assert_wanted_picks(body, "movies", FALSE, "/films/wanted?state=attention&amp;picks=all",
		"/films/wanted?state=attention");
	g_clear_pointer(&body, g_free);
	body = body_of(fx, fx->admin, "/films/wanted?state=attention&picks=everything");
	g_assert_false(tick_ticked(body, lantern));
	g_assert_false(tick_ticked(body, copper));
	g_clear_pointer(&body, g_free);
	/* A viewer: the list, no box. */
	body = body_of(fx, fx->viewer, "/films/wanted?state=attention&picks=all");
	assert_contains(body, "Lantern Bay");
	assert_lacks(body, "wanted-picks");
	assert_lacks(body, "Select none");
	g_clear_pointer(&body, g_free);
	/* What the box asks htmx for: the content, the table with its id. */
	{
		const gchar *extra[] = { "HX-Request", "true", "HX-Target", "wanted-picks", NULL };
		AxisTestReply reply = axis_test_web_request(fx->session, fx->port, "GET",
			"/films/wanted?state=attention&picks=all", fx->admin, extra, NULL);

		g_assert_cmpuint(reply.status, ==, 200);
		g_assert_null(strstr(reply.body, "<html"));
		g_assert_true(tick_ticked(reply.body, lantern));
		assert_wanted_picks(reply.body, "movies", TRUE, "/films/wanted?state=attention&amp;picks=none",
			"/films/wanted?state=attention");
		axis_test_reply_clear(&reply);
	}
	/* The post is what it sends, and comes back without "picks". */
	form = g_strdup_printf("which=picked&pick_%" G_GINT64_FORMAT "=yes", copper);
	{
		AxisTestReply reply = post_as(fx, fx->admin, TRUE, "/films/wanted/unmonitor", form);

		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/films/wanted?state=attention&stopped=1"
			"&done=unmonitored&at=wanted-list#wanted-list");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM movie WHERE NOT monitored"), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM movie WHERE id = %" G_GINT64_FORMAT " AND monitored", lantern), ==, 1);

	/* TV: one reason of one series, searched, on its first page: the box
	 * keeps every one of them. */
	path = g_strdup_printf("/series/wanted?state=attention&reason=no_root&series=%" G_GINT64_FORMAT "&q=watch",
		watch);
	body = body_of(fx, fx->admin, path);
	g_assert_false(tick_ticked(body, slack));
	g_assert_false(tick_ticked(body, mooring));
	links = g_strdup_printf("/series/wanted?state=attention&amp;reason=no_root&amp;series=%" G_GINT64_FORMAT
		"&amp;q=watch&amp;view=posters", watch);
	expected = g_strdup_printf("%s&amp;picks=all", links);
	assert_wanted_picks(body, "episodes", FALSE, expected, links);
	assert_contains(body, "<th class=\"col-name\" scope=\"col\">Episode<input ");
	g_clear_pointer(&body, g_free);
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/series/wanted?state=attention&reason=no_root&series=%" G_GINT64_FORMAT
		"&q=watch&picks=all", watch);
	body = body_of(fx, fx->admin, path);
	g_assert_true(tick_ticked(body, slack));
	g_assert_true(tick_ticked(body, mooring));
	g_clear_pointer(&expected, g_free);
	expected = g_strdup_printf("%s&amp;picks=none", links);
	assert_wanted_picks(body, "episodes", TRUE, expected, links);
	/* The forms of the page do not carry it. */
	assert_lacks(body, "name=\"picks\"");
	g_clear_pointer(&body, g_free);
	/* A page after the first: kept. */
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/series/wanted?state=attention&after=%" G_GINT64_FORMAT "&picks=all", slack);
	body = body_of(fx, fx->admin, path);
	g_assert_true(tick_ticked(body, mooring));
	g_clear_pointer(&links, g_free);
	links = g_strdup_printf("/series/wanted?state=attention&amp;view=posters&amp;after=%" G_GINT64_FORMAT, slack);
	g_clear_pointer(&expected, g_free);
	expected = g_strdup_printf("%s&amp;picks=none", links);
	assert_wanted_picks(body, "episodes", TRUE, expected, links);
	g_clear_pointer(&body, g_free);
	/* "Waiting for Grab this one" is the same list: no episode here. */
	body = body_of(fx, fx->admin, "/series/wanted?state=held&picks=all");
	assert_lacks(body, "wanted-picks");
	g_clear_pointer(&body, g_free);
	/* The post from a picks page: what it sends; back without "picks". */
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("which=picked&q=watch&pick_%" G_GINT64_FORMAT "=yes", mooring);
	{
		AxisTestReply reply = post_as(fx, fx->admin, TRUE, "/series/wanted/unmonitor", form);

		g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, "/series/wanted?state=attention&q=watch"
			"&stopped=1&done=unmonitored&at=wanted-list#wanted-list");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_episode WHERE NOT monitored"), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_episode WHERE id = %" G_GINT64_FORMAT " AND monitored", slack),
		==, 1);
}

/* Finding 2: a disk this daemon has not checked is not judged by the age its
 * row gives. */
static void
test_disk_not_checked_yet(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;

	/* Hours later, as its row would say of a disk that went offline while
	 * the daemon was stopped. */
	clock_at(fx, 180);
	start(fx);
	before = page_of(fx, fx->admin);
	assert_contains(before, "Nothing needs attention.");
	assert_lacks(before, "Attic");

	/* This daemon's own check finds it away: now it is said, with its age. */
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	read_board(fx);
	after = page_of(fx, fx->admin);
	assert_contains(after, "<bdi>Attic</bdi><span> has been offline for 3 hours.");
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
}

/* Finding 3: the wait and "since" count from when the thing stopped working,
 * not from the last change of why. */
static void
test_reason_changes_keep_the_clock(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *since_first = NULL;
	g_autofree gchar *since_second = NULL;
	g_autofree gchar *clients = NULL;
	gint64 indexer;

	start(fx);
	/* A disk away: its directory empty, then gone altogether. */
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*volume 'Attic'*is offline at*");
	axis_test_library_unplug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	clock_at(fx, 11);
	read_board(fx);
	first = page_of(fx, fx->admin);
	assert_contains(first, "The directory is empty and has no marker");
	since_first = since_of(first);
	g_usleep(1200 * 1000);
	g_assert_cmpint(g_rmdir(fx->disk), ==, 0);
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	read_board(fx);
	second = page_of(fx, fx->admin);
	assert_contains(second, "There is no directory at the disk");
	since_second = since_of(second);
	g_assert_cmpstr(since_first, ==, since_second);
	g_assert_cmpint(g_mkdir(fx->disk, 0700), ==, 0);
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));

	/* A client failing for 40 minutes that now does not answer at all, and
	 * an indexer the same: one outage, 40 minutes old. */
	clock_at(fx, 0);
	sql(fx, "UPDATE download_client SET state = 'failing', " NOT_WORKING_SINCE " = now() - interval '40 minutes',"
		" last_checked_at = now() - interval '2 minutes'");
	g_assert_true(axis_downloads_test_client(fx->downloads, fx->client_id, NULL, &error));
	g_assert_no_error(error);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download_client WHERE state = 'unreachable'"), ==, 1);
	add_indexer(fx, "Driftwood", "ok", 600, 1);
	indexer = add_indexer(fx, "Saltmarsh", "failing", 40, 2);
	axis_indexers_test_source(fx->indexers, indexer, NULL, &error);
	g_clear_error(&error);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM indexer_source WHERE id = %" G_GINT64_FORMAT
		" AND state = 'unreachable'", indexer), ==, 1);
	read_board(fx);
	clients = page_of(fx, fx->admin);
	assert_contains(clients, "<bdi>Harbor</bdi><span> has not answered for 40 minutes.</span>");
	assert_contains(clients, "<bdi>Saltmarsh</bdi><span> has not answered for 40 minutes.</span>");
}

/* Finding 4: a dismissal lasts while its notice lasts.  When the cause is
 * gone, the dismissal goes for everyone, so that other things of the same
 * kind and number are shown later. */
static void
test_dismissal_ends_with_its_notice(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *bell = NULL;
	AxisTestReply reply;

	start(fx);
	set_fake(fx, 12, AXIS_ATTENTION_WAITING, 40);
	read_board(fx);
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", "kind=test.thing&subject=&severity=2&count=12&newest=40");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->ops, TRUE, "/attention/dismiss", "kind=test.thing&subject=&severity=2&count=12&newest=40");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 2);

	/* Fewer, not none: the dismissal stays. */
	set_fake(fx, 5, AXIS_ATTENTION_WAITING, 40);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_clear_pointer(&bell, g_free);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 2);

	/* All mended: the notice is gone, and the dismissals with it. */
	set_fake(fx, 0, AXIS_ATTENTION_WAITING, 0);
	read_board(fx);
	read_board(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 0);

	/* Twelve others fail later, older ones: no more of them, nothing newer,
	 * nothing more serious; and they are shown, to both. */
	set_fake(fx, 12, AXIS_ATTENTION_WAITING, 30);
	read_board(fx);
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
	g_clear_pointer(&bell, g_free);
	bell = bell_of(fx, fx->ops);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");
}

/* Finding 5: only an administrator may follow the notices' topic. */
static void
test_topic_is_administrators(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	start(fx);
	reply = get_as(fx, fx->admin, "/test-things");
	assert_contains(reply.body, "topic=attention:admin");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/events?topic=attention:admin");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/test-things");
	assert_lacks(reply.body, "topic=attention");
	axis_test_reply_clear(&reply);
}

/* Finding 6: a client or an indexer switched off and on again is not said
 * to have been failing all the while. */
static void
test_switched_on_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *early = NULL;
	g_autofree gchar *later = NULL;
	AxisDownloadClientSpec client;
	AxisIndexerSourceSpec source;
	gint64 indexer;
	guint on;

	start(fx);
	add_indexer(fx, "Driftwood", "ok", 600, 1);
	indexer = add_indexer(fx, "Saltmarsh", "unreachable", 120, 60);
	sql(fx, "UPDATE download_client SET state = 'unreachable', " NOT_WORKING_SINCE " = now() - interval '120 minutes',"
		" last_checked_at = now() - interval '60 minutes'");
	read_board(fx);
	before = page_of(fx, fx->admin);
	assert_contains(before, "<bdi>Harbor</bdi>");
	assert_contains(before, "<bdi>Saltmarsh</bdi>");

	for (on = 0; on < 2; on++) {
		memset(&client, 0, sizeof(client));
		client.name = "Harbor";
		client.kind = "fixturenzb";
		client.address = NOWHERE;
		client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
		client.enabled = on == 1;
		g_assert_true(axis_downloads_save_client(fx->downloads, fx->client_id, &client, NULL, &error));
		g_assert_no_error(error);
		memset(&source, 0, sizeof(source));
		source.name = "Saltmarsh";
		source.kind = AXIS_INDEXER_PROWLARR_NAME;
		source.address = NOWHERE;
		source.enabled = on == 1;
		g_assert_true(axis_indexers_save_source(fx->indexers, indexer, &source, NULL, &error));
		g_assert_no_error(error);
	}
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download_client WHERE enabled AND state = 'unreachable'"), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM indexer_source WHERE enabled AND state = 'unreachable'"), ==, 1);
	read_board(fx);
	after = page_of(fx, fx->admin);
	assert_contains(after, "Nothing needs attention.");

	/* Still not answering half an hour on: said of the client, with the time
	 * since it was switched on.  The indexer was last asked 20 minutes on:
	 * the time alone is not enough (recheck-sources-not-working). */
	sql(fx, "UPDATE indexer_source SET last_checked_at = now() + interval '20 minutes' WHERE id = %" G_GINT64_FORMAT,
		indexer);
	clock_at(fx, 31);
	read_board(fx);
	early = page_of(fx, fx->admin);
	assert_contains(early, "<bdi>Harbor</bdi><span> has not answered for 31 minutes.</span>");
	assert_lacks(early, "Saltmarsh");
	/* Asked again 31 minutes on, and still not answering: said too. */
	sql(fx, "UPDATE indexer_source SET last_checked_at = now() + interval '31 minutes' WHERE id = %" G_GINT64_FORMAT,
		indexer);
	read_board(fx);
	later = page_of(fx, fx->admin);
	assert_contains(later, "<bdi>Harbor</bdi><span> has not answered for 31 minutes.</span>");
	assert_contains(later, "<bdi>Saltmarsh</bdi><span> has not answered for 31 minutes.</span>");
}

/* ── Slice N2 ───────────────────────────────────────────────────── */

/* The dashboard's card "Needs attention" as @cookie's user is sent it: the
 * section alone ("" when the page has none). */
static gchar *
card_of(
	Fixture     *fx,
	const gchar *cookie
){
	AxisTestReply reply = get_as(fx, cookie, "/");
	const gchar *begin;
	const gchar *end;
	gchar *card;

	g_assert_cmpuint(reply.status, ==, 200);
	begin = strstr(reply.body, "id=\"dash-attention\"");
	end = begin != NULL ? strstr(begin, "</section>") : NULL;
	card = begin != NULL && end != NULL ? g_strndup(begin, (gsize)(end - begin)) : g_strdup("");
	axis_test_reply_clear(&reply);
	return card;
}

/* Spec (web-shell): The dashboard's card is the head of the same list.  The
 * same waits, levels and dismissals as the page: no second computation. */
static void
test_dashboard_card(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *none = NULL;
	g_autofree gchar *early = NULL;
	g_autofree gchar *some = NULL;
	g_autofree gchar *mine = NULL;
	g_autofree gchar *theirs = NULL;
	g_autofree gchar *many = NULL;
	const gchar *client;
	const gchar *imports;
	AxisTestReply reply;
	gint i;

	start(fx);
	none = card_of(fx, fx->admin);
	assert_contains(none, "<a href=\"/attention\">Needs attention</a>");
	assert_contains(none, "Nothing needs attention.");
	assert_lacks(none, "attention-list");

	/* A disk away for three minutes is not on the page yet, so it is not on
	 * the card either (the Disk space card says it at once). */
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*volume 'Attic'*is offline at*");
	axis_test_library_unplug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	clock_at(fx, 3);
	read_board(fx);
	early = card_of(fx, fx->admin);
	assert_contains(early, "Nothing needs attention.");
	assert_lacks(early, "Attic");
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	clock_at(fx, 0);

	set_fake(fx, 2, AXIS_ATTENTION_LOOK, 5);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state) VALUES"
		" ('movies', 'Lantern Bay (2025)', 'downloads/lantern.bay', 'blocked')");
	sql(fx, "UPDATE download_client SET state = 'refused', not_working_since = now()");
	read_board(fx);
	some = card_of(fx, fx->admin);
	/* The most serious first, its level in words, the sentence as the link
	 * to where it is dealt with. */
	client = strstr(some, "<bdi>Harbor</bdi>");
	imports = strstr(some, "1 import is blocked");
	g_assert_true(client != NULL && imports != NULL && client < imports);
	assert_contains(some, "attention-level\">Not working</span><a href=\"/downloads/clients/");
	assert_contains(some, "attention-level\">Waiting for you</span><a href=\"/imports\">");
	assert_contains(some, "attention-level\">Worth a look</span><a href=\"/test-things\">");
	assert_contains(some, "<bdi>Pier &lt;Nine&gt;</bdi>");
	assert_contains(some, "<a href=\"/attention\">Open the Needs attention page</a>");
	assert_lacks(some, "Nothing needs attention.");
	/* A title is not named: the card holds what the page holds. */
	assert_lacks(some, "Lantern Bay");
	assert_lacks(some, "Dismiss");

	/* What one administrator dismissed is off their card, not the other's. */
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", "kind=test.thing&subject=&severity=1&count=2&newest=5");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	mine = card_of(fx, fx->admin);
	theirs = card_of(fx, fx->ops);
	assert_lacks(mine, "test things");
	assert_contains(mine, "1 import is blocked");
	assert_contains(theirs, "2 test things wait at ");

	/* More than the card shows: the first five, and how many there are. */
	for (i = 0; i < 4; i++) {
		g_autofree gchar *name = g_strdup_printf("Lanternfish %d", i);

		add_indexer(fx, name, "refused", 0, 0);
	}
	read_board(fx);
	many = card_of(fx, fx->ops);
	assert_contains(many, "<a href=\"/attention\">All 7 on the Needs attention page</a>");
	assert_contains(many, "<bdi>Harbor</bdi>");
	assert_contains(many, "<bdi>Lanternfish 0</bdi>");
	/* The least serious are left for the page. */
	assert_lacks(many, "test things");
	assert_lacks(many, "1 import is blocked");
}

/* Spec (attention): A disk that is almost full.  The setting, its notice
 * under "Worth a look", and "never". */
static void
test_low_space(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *off = NULL;
	g_autofree gchar *low = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *link = NULL;

	start(fx);
	off = page_of(fx, fx->admin);
	assert_contains(off, "Nothing needs attention.");

	/* Less free than the whole of it: any disk that holds a file. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_LOW_SPACE, "100", &error));
	g_assert_no_error(error);
	read_board(fx);
	low = page_of(fx, fx->admin);
	assert_contains(low, "id=\"attention-look\"");
	assert_contains(low, "<span>The disk </span><bdi>Attic</bdi><span> is almost full: ");
	assert_contains(low, " free of ");
	assert_contains(low, ", less than 100 percent.</span>");
	link = g_strdup_printf("<a href=\"/storage/volumes/%" G_GINT64_FORMAT "\">Open the disk</a>", fx->volume_id);
	assert_contains(low, link);
	assert_lacks(low, fx->disk);

	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_LOW_SPACE, "0", &error));
	g_assert_no_error(error);
	read_board(fx);
	again = page_of(fx, fx->admin);
	assert_contains(again, "Nothing needs attention.");
}

/* Spec (attention): Imports that wait for Read-only storage.  One thing
 * however many wait: dismissed once, it stays dismissed while more arrive. */
static void
test_imports_read_only(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *one = NULL;
	g_autofree gchar *more = NULL;
	g_autofree gchar *off = NULL;
	g_autofree gchar *bell = NULL;
	AxisTestReply reply;

	start(fx);
	/* The storage's own setting is on to begin with. */
	g_assert_true(axis_storage_is_read_only_mode(fx->t->storage));
	sql(fx, "INSERT INTO import (module, title_label, source_path, state, reason, reason_text) VALUES"
		" ('movies', 'Lantern Bay (2025)', 'downloads/lantern.bay', 'waiting', 'read_only', 'As the test made it.'),"
		/* One that waits for something else is not counted. */
		" ('movies', 'Gullwing Ferry (2021)', 'downloads/gullwing', 'waiting', 'offline', 'As the test made it.')");
	read_board(fx);
	one = page_of(fx, fx->admin);
	assert_contains(one, "id=\"attention-waiting\"");
	assert_contains(one, "1 import waits because Read-only storage is on: nothing is imported until you switch it off.");
	assert_contains(one, "<a href=\"/admin/settings#module-storage\">Open Settings, Storage</a>");
	assert_lacks(one, "Lantern Bay");

	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", "kind=import.read_only&subject=&severity=2&count=1&newest=0");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	sql(fx, "INSERT INTO import (module, title_label, source_path, state, reason, reason_text) VALUES"
		" ('movies', 'Copper Kettle Lane (2019)', 'downloads/copper', 'waiting', 'read_only', 'As the test made it.')");
	read_board(fx);
	more = page_of(fx, fx->admin);
	assert_contains(more, "Dismissed (1)");
	assert_contains(more, "2 imports wait because Read-only storage is on");
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");

	/* Switched off: no notice, and no statement asks. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	read_board(fx);
	off = page_of(fx, fx->admin);
	assert_contains(off, "Nothing needs attention.");
	assert_lacks(off, "Read-only storage");
	assert_lacks(off, "Dismissed (");
}

/* Spec (attention): Finished downloads that cannot be imported; Leftovers. */
static void
test_downloads_stuck(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *moving = NULL;
	g_autofree gchar *stuck = NULL;
	g_autofree gchar *away = NULL;
	g_autofree gchar *back = NULL;
	g_autofree gchar *left = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	start(fx);
	sql(fx, "UPDATE download_client SET state = 'ok'");
	sql(fx, "INSERT INTO download (client_id, client_name, source, module, title_label, release_name, protocol, state,"
		" client_ref, client_path, problem, progress_at) SELECT id, name, 'file', 'movies', 'Lantern Bay (2025)',"
		" 'Lantern.Bay.2025.1080p', 'usenet', 'downloading', 'ref-1', '/elsewhere/lantern',"
		" 'Finished at the download client, but cannot be imported yet: nothing is at the mapped place on Attic (check"
		" the mapping).', now() FROM download_client");
	/* (N2 review, S2.)  Finished three minutes ago: the client may still be
	 * moving it to its place, and nothing is said. */
	clock_at(fx, 3);
	read_board(fx);
	moving = page_of(fx, fx->admin);
	assert_contains(moving, "Nothing needs attention.");

	/* Eleven minutes: a notice, which names no cause (the row has one of a
	 * dozen) and sends the person to where each download's reason is shown. */
	clock_at(fx, 11);
	read_board(fx);
	stuck = page_of(fx, fx->admin);
	assert_contains(stuck, "id=\"attention-waiting\"");
	assert_contains(stuck, "<span>1 finished download at the download client </span><bdi>Harbor</bdi>"
		"<span> cannot be imported yet. The Downloads page says why.</span>");
	assert_contains(stuck, "<a href=\"/downloads\">Open Downloads</a>");
	assert_lacks(stuck, "maps to no disk");
	assert_lacks(stuck, "Lantern");
	assert_lacks(stuck, "/elsewhere");

	/* (N2 review, S1.)  Dismissed; then a disk goes away.  That may be why a
	 * download cannot be imported, so nothing is known of them meanwhile:
	 * the notice stays as it was, dismissed, and is still dismissed when the
	 * disk is back.  (It ended for the outage, and came back undismissed.) */
	form = g_strdup_printf("kind=download.stuck&subject=%" G_GINT64_FORMAT "&severity=2&count=1&newest=%" G_GINT64_FORMAT,
		fx->client_id, qi(fx, "SELECT max(id) FROM download"));
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*volume 'Attic'*is offline at*");
	axis_test_library_unplug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	clock_at(fx, 13);
	read_board(fx);
	read_board(fx);
	away = page_of(fx, fx->admin);
	assert_contains(away, "Dismissed (1)");
	assert_contains(away, "cannot be imported yet");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal WHERE kind = 'download.stuck'"), ==, 1);
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	read_board(fx);
	back = page_of(fx, fx->admin);
	assert_contains(back, "Dismissed (1)");
	assert_lacks(back, "id=\"attention-waiting\"");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal WHERE kind = 'download.stuck'"), ==, 1);
	sql(fx, "DELETE FROM download");

	/* What the hourly cleanup counted in the download folders. */
	sql(fx, "UPDATE download_client SET leftover_count = 3, leftover_checked_at = now()");
	read_board(fx);
	left = page_of(fx, fx->admin);
	assert_contains(left, "id=\"attention-look\"");
	assert_contains(left, "3 files and folders are left in the download folders and were never imported.");
	assert_contains(left, "<a href=\"/downloads/leftovers\">Open Leftovers in the download folders</a>");
	assert_lacks(left, "cannot be imported yet");
}

/* Spec (attention): An indexer Axis holds.  At once, with no second contact,
 * and not also as "failing". */
static void
test_indexer_held(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *alone = NULL;
	g_autofree gchar *held = NULL;
	g_autofree gchar *waits = NULL;
	gint64 definition;
	gint64 other;
	gint64 id;

	start(fx);
	definition = qi(fx, "SELECT coalesce((SELECT min(id) FROM indexer_definition), 0)");
	if (definition == 0) {
		g_test_skip("no site definition is installed in this fixture");
		return;
	}
	id = add_indexer(fx, "Lanternfish", "ok", 0, 0);
	sql(fx, "UPDATE indexer_source SET kind = 'cardigann', definition_id = %" G_GINT64_FORMAT ", state = 'failing',"
		" state_message = 'Lanternfish''s pages no longer look as expected', held_until = now() + interval '1 day',"
		" hold_message = 'Lanternfish''s pages no longer look as expected' WHERE id = %" G_GINT64_FORMAT, definition, id);
	/* (N2 review, S3.)  The only switched-on indexer, or the only one that
	 * is not failing: nothing can be searched for, which is "Not working",
	 * and the sentence says so. */
	other = add_indexer(fx, "Saltmarsh", "unreachable", 5, 5);
	read_board(fx);
	alone = page_of(fx, fx->admin);
	assert_contains(alone, "id=\"attention-broken\"");
	assert_lacks(alone, "id=\"attention-look\"");
	assert_contains(alone, "<span>Axis does not ask the indexer </span><bdi>Lanternfish</bdi><span>: its pages no longer "
		"look as its site definition expects. Test it, or install a newer definition. No other indexer can be searched "
		"either: nothing can be searched for.</span>");

	/* Another indexer answers: "Worth a look", the rest still works. */
	sql(fx, "UPDATE indexer_source SET state = 'ok', " NOT_WORKING_SINCE " = NULL WHERE id = %" G_GINT64_FORMAT, other);
	read_board(fx);
	held = page_of(fx, fx->admin);
	assert_contains(held, "id=\"attention-look\"");
	assert_lacks(held, "id=\"attention-broken\"");
	assert_contains(held, "<span>Axis does not ask the indexer </span><bdi>Lanternfish</bdi><span>: its pages no longer "
		"look as its site definition expects. Test it, or install a newer definition.</span>");
	assert_lacks(held, "has been failing");

	/* An indexer that asked Axis to wait ends by itself: no notice. */
	sql(fx, "UPDATE indexer_source SET state = 'ok', state_message = NULL, hold_message = 'asked to wait' WHERE id = %"
		G_GINT64_FORMAT, id);
	read_board(fx);
	waits = page_of(fx, fx->admin);
	assert_contains(waits, "Nothing needs attention.");
}

/* recheck-sources-not-working (issue 35): an indexer found not answering by
 * the contacts of one search, while its container restarted, and then left
 * alone has no notice, however long ago that was: the time alone is not
 * enough.  Axis asks it again by itself, and a contact at least 30 minutes
 * after the first that also fails makes the notice. */
static void
test_indexer_asked_again(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *quiet = NULL;
	g_autofree gchar *early = NULL;
	g_autofree gchar *asked = NULL;
	guint n = 0;
	gint64 id;

	start(fx);
	add_indexer(fx, "Driftwood", "ok", 0, 0);
	/* Two failed contacts of one search, a second apart, 40 minutes ago. */
	id = add_indexer(fx, "Saltmarsh", "unreachable", 40, 40);
	sql(fx, "UPDATE indexer_source SET last_checked_at = " NOT_WORKING_SINCE " + interval '1 second'"
		" WHERE id = %" G_GINT64_FORMAT, id);
	read_board(fx);
	quiet = page_of(fx, fx->admin);
	assert_lacks(quiet, "Saltmarsh");
	assert_contains(quiet, "Nothing needs attention.");

	/* A failed contact 29 minutes after the first: still none. */
	sql(fx, "UPDATE indexer_source SET last_checked_at = " NOT_WORKING_SINCE " + interval '29 minutes'"
		" WHERE id = %" G_GINT64_FORMAT, id);
	read_board(fx);
	early = page_of(fx, fx->admin);
	assert_lacks(early, "Saltmarsh");

	/* Its wait over (as long as it had then been not working, ten minutes
	 * at most), Axis asks it again; it still does not answer, 40 minutes
	 * after the first: the notice. */
	g_assert_true(axis_indexers_recheck(fx->indexers, NULL, &n, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(n, ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM indexer_source WHERE id = %" G_GINT64_FORMAT
		" AND state = 'unreachable' AND " NOT_WORKING_SINCE " < now() - interval '39 minutes'"
		" AND last_checked_at > now() - interval '1 minute'", id), ==, 1);
	read_board(fx);
	asked = page_of(fx, fx->admin);
	assert_contains(asked, "<bdi>Saltmarsh</bdi><span> has not answered for 40 minutes.</span>");
	assert_contains(asked, "id=\"attention-look\"");
}

/* (N2 review, S1; the reviewer's second probe.)  An indexer held for a
 * browser challenge is held until a contact works, not until the hold's hour
 * has passed: the next search only holds it again.  A notice that ended in
 * between came back undismissed every hour. */
static void
test_indexer_held_past_its_hour(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *held = NULL;
	g_autofree gchar *gap = NULL;
	g_autofree gchar *again = NULL;
	g_autofree gchar *works = NULL;
	g_autofree gchar *bell = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	gint64 definition;
	gint64 id;

	start(fx);
	definition = qi(fx, "SELECT coalesce((SELECT min(id) FROM indexer_definition), 0)");
	if (definition == 0) {
		g_test_skip("no site definition is installed in this fixture");
		return;
	}
	add_indexer(fx, "Driftwood", "ok", 0, 0);
	id = add_indexer(fx, "Lanternfish", "ok", 0, 0);
	sql(fx, "UPDATE indexer_source SET kind = 'cardigann', definition_id = %" G_GINT64_FORMAT ", state = 'failing',"
		" state_message = 'Lanternfish answered 403 with a browser challenge in front of its pages',"
		" held_until = now() + interval '50 minutes',"
		" hold_message = 'Lanternfish answers with a browser challenge Axis cannot pass' WHERE id = %" G_GINT64_FORMAT,
		definition, id);
	read_board(fx);
	held = page_of(fx, fx->admin);
	assert_contains(held, "<bdi>Lanternfish</bdi><span>: it answers with a browser challenge Axis cannot pass.");
	form = g_strdup_printf("kind=indexer.held&subject=%" G_GINT64_FORMAT "&severity=1&count=1&newest=0", id);
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);

	/* The hour passed and nothing contacted it yet: still held, still
	 * dismissed. */
	sql(fx, "UPDATE indexer_source SET held_until = now() - interval '1 minute' WHERE id = %" G_GINT64_FORMAT, id);
	read_board(fx);
	read_board(fx);
	gap = page_of(fx, fx->admin);
	assert_contains(gap, "Dismissed (1)");
	assert_contains(gap, "it answers with a browser challenge");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 1);
	/* (recheck-sources-not-working.)  Nor does the job that asks the
	 * indexers that are not working again ask it, however long it has been
	 * failing: a test that only reaches it would forget a hold that only a
	 * search or a person's test that reads its pages ends. */
	sql(fx, "UPDATE indexer_source SET " NOT_WORKING_SINCE " = now() - interval '2 hours',"
		" last_checked_at = now() - interval '1 hour' WHERE id = %" G_GINT64_FORMAT, id);
	{
		g_autoptr(GError) error = NULL;
		guint n = 99;

		g_assert_true(axis_indexers_recheck(fx->indexers, NULL, &n, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(n, ==, 0);
	}
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM indexer_source WHERE id = %" G_GINT64_FORMAT " AND state = 'failing'"
		" AND hold_message IS NOT NULL AND last_checked_at < now() - interval '50 minutes'", id), ==, 1);

	/* The next search contacts it and holds it again: nothing new. */
	sql(fx, "UPDATE indexer_source SET held_until = now() + interval '1 hour' WHERE id = %" G_GINT64_FORMAT, id);
	read_board(fx);
	again = page_of(fx, fx->admin);
	assert_contains(again, "Dismissed (1)");
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");

	/* A contact that works forgets the hold (as the store writes it): the
	 * notice ends, and the dismissal with it. */
	sql(fx, "UPDATE indexer_source SET state = 'ok', state_message = NULL, held_until = NULL, hold_message = NULL"
		" WHERE id = %" G_GINT64_FORMAT, id);
	read_board(fx);
	read_board(fx);
	works = page_of(fx, fx->admin);
	assert_contains(works, "Nothing needs attention.");
	assert_lacks(works, "Dismissed (");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 0);
}

/* A series with a destination and one aired, monitored episode whose last
 * search ended @outcome with @person_only releases only a person can grab.
 * Returns the series' id. */
static gint64
add_series_searched(
	Fixture     *fx,
	const gchar *title,
	const gchar *outcome,
	gint         person_only
){
	gint64 root = qi(fx, "SELECT coalesce((SELECT min(id) FROM library_root WHERE media_type = 'tv'), 0)");
	gint64 title_id;
	gint64 series;
	gint64 episode;

	if (root == 0)
		root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "series", AXIS_MEDIA_TV);
	title_id = qi(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', '%s', 2019, 'ended', 'fixture', 's' || nextval('meta_title_id_seq')) RETURNING id", title);
	series = qi(fx, "INSERT INTO series (title_id, quality_profile_id, root_id) VALUES (%" G_GINT64_FORMAT ","
		" (SELECT id FROM quality_profile WHERE slug = 'balanced'), %" G_GINT64_FORMAT ") RETURNING id", title_id, root);
	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true)", series);
	episode = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored) VALUES"
		" (%" G_GINT64_FORMAT ", 1, 1, 'Low Water', DATE '2019-03-04', true) RETURNING id", series);
	sql(fx, "INSERT INTO series_search (series_id, cause, finished_at, outcome, outcome_text, scope, episode_id,"
		" n_found, n_person_only) VALUES (%" G_GINT64_FORMAT ", 'scheduled', now(), '%s', 'As the test made it.',"
		" 'episode', %" G_GINT64_FORMAT ", 1, %d)", series, outcome, episode, person_only);
	return series;
}

/* Spec (attention): Releases that wait for Grab this one.  Their own line,
 * apart from the series that need attention for another reason. */
static void
test_series_held(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *one = NULL;
	g_autofree gchar *both = NULL;
	g_autofree gchar *bell = NULL;
	g_autofree gchar *gone = NULL;
	AxisTestReply reply;
	gint64 held;

	start(fx);
	held = add_series_searched(fx, "The Morning Tide Report", "none_acceptable", 1);
	clock_at(fx, 6);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	one = page_of(fx, fx->admin);
	assert_contains(one, "id=\"attention-waiting\"");
	assert_contains(one, "1 series has an episode that only a person can take: Axis found a release for it and no "
		"search grabs it by itself. Open the series&#39; manual search and select Grab this one.");
	/* (N2 review, S5.)  Its link lists exactly these episodes. */
	assert_contains(one, "<a href=\"/series/wanted?state=held\">Open TV, Wanted</a>");
	/* One cause, one notice: it is not also a series that needs attention. */
	assert_lacks(one, "needs attention because");
	assert_lacks(one, "Morning Tide");

	/* A series whose releases the profile rejected, none of them a
	 * person's: the general line, and both are counted. */
	add_series_searched(fx, "Gullwing Ferry", "none_acceptable", 0);
	clock_at(fx, 12);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	both = page_of(fx, fx->admin);
	assert_contains(both, "1 series has an episode that only a person can take");
	assert_contains(both, "1 series needs attention because the profile rejected what was found.");
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "aria-label=\"2 things need attention\"");

	/* The held line's link shows the held episode and not the other series';
	 * the general list shows both. */
	reply = get_as(fx, fx->admin, "/series/wanted?state=held");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Episodes with a release only you can grab");
	assert_contains(reply.body, "The Morning Tide Report");
	assert_lacks(reply.body, "Gullwing Ferry");
	assert_contains(reply.body, "Waiting for Grab this one</span><span class=\"tab-count\">1</span>");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/series/wanted?state=attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The Morning Tide Report");
	assert_contains(reply.body, "Gullwing Ferry");
	assert_lacks(reply.body, "Waiting for Grab this one");
	axis_test_reply_clear(&reply);

	/* The person grabbed it (a later search of the episode grabbed): gone. */
	sql(fx, "INSERT INTO series_search (series_id, cause, finished_at, outcome, outcome_text, scope, episode_id)"
		" SELECT series_id, 'manual', now(), 'grabbed', 'As the test made it.', 'episode', episode_id FROM series_search"
		" WHERE series_id = %" G_GINT64_FORMAT, held);
	clock_at(fx, 18);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_board(fx);
	gone = page_of(fx, fx->admin);
	assert_lacks(gone, "only a person can take");
	assert_contains(gone, "1 series needs attention because the profile rejected what was found.");
}

/* Spec (attention): Jobs that failed; Duplicates.  Work that failed for good,
 * never upkeep, as many as the list its link opens; and the number the hourly
 * cleanup left. */
static void
test_jobs_and_duplicates(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *failed = NULL;
	g_autofree gchar *dup = NULL;
	g_autofree gchar *none = NULL;
	AxisTestReply reply;
	const gchar *at;
	guint listed = 0;

	start(fx);
	sql(fx, "INSERT INTO job (kind, queue, state, attempts, max_attempts, finished_at, last_error) VALUES"
		" ('attntest.work', 'default', 'failed', 3, 3, now() - interval '1 hour', 'As the test made it.'),"
		" ('attntest.work', 'default', 'failed', 3, 3, now() - interval '2 days', 'As the test made it.'),"
		/* However old: it is listed, so it is counted. */
		" ('attntest.work', 'default', 'failed', 3, 3, now() - interval '9 days', 'As the test made it.'),"
		/* One that did not fail is neither. */
		" ('attntest.work', 'default', 'succeeded', 1, 3, now() - interval '1 hour', NULL)");
	/* One that a person dismissed is neither listed under Failed nor
	 * counted (job-dismiss). */
	sql(fx, "INSERT INTO job (kind, queue, state, attempts, max_attempts, finished_at, last_error, dismissed_at,"
		" dismissed_by) VALUES ('attntest.work', 'default', 'failed', 3, 3, now() - interval '1 hour',"
		" 'As the test made it.', now(), 'root')");
	read_board(fx);
	failed = page_of(fx, fx->admin);
	assert_contains(failed, "id=\"attention-look\"");
	assert_contains(failed, "3 jobs failed for good and were not retried. Retry them, or dismiss them.");
	assert_contains(failed, "<a href=\"/jobs?state=failed&amp;class=work\">Open Jobs</a>");
	/* (N2 review.)  The two figures agree: the link lists as many jobs as
	 * the notice counts. */
	reply = get_as(fx, fx->admin, "/jobs?state=failed&class=work");
	g_assert_cmpuint(reply.status, ==, 200);
	for (at = strstr(reply.body, "href=\"/jobs/"); at != NULL; at = strstr(at + 1, "href=\"/jobs/"))
		listed += g_ascii_isdigit(at[strlen("href=\"/jobs/")]) ? 1 : 0;
	g_assert_cmpuint(listed, ==, 3);
	axis_test_reply_clear(&reply);
	sql(fx, "DELETE FROM job WHERE kind = 'attntest.work'");

	sql(fx, "INSERT INTO attention_count (kind, count) VALUES ('duplicates', 4)");
	read_board(fx);
	dup = page_of(fx, fx->admin);
	assert_contains(dup, "4 movies or episodes have more than one file, at the last hourly count.");
	assert_contains(dup, "<a href=\"/duplicates\">Open Duplicates</a>");
	assert_lacks(dup, "failed for good");

	sql(fx, "UPDATE attention_count SET count = 0");
	read_board(fx);
	none = page_of(fx, fx->admin);
	assert_contains(none, "Nothing needs attention.");
}

/*
 * Task 3.3a: the series' count where the series are many.  The test tree has
 * no fixture of 1,500 series Axis manages (its 1,500-series fixtures are of
 * files on disk and their identities), so the smallest one is made here, by
 * one statement: 1,500 series of two seasons of twelve aired, monitored
 * episodes each (36,000 episodes), none with a destination, so every series
 * needs attention.  The count is made as the daemon makes it: fifty series a
 * batch, for as long as a reading's own deadline (500 ms), over as many
 * readings as it takes.  What is told: how many readings and how long.  What
 * is held: the count is right, and no reading held the board for longer than
 * the deadline and one batch's two statements (each cancelled by the server
 * after four deadlines).
 */
#define SCALE_SERIES 1500

static void
test_series_count_at_scale(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *want = g_strdup_printf("%d series need attention, each because no library folder is set as the "
		"destination.", SCALE_SERIES);
	AxisAttentionTuning tuning;
	gint64 began;
	gint64 slowest = 0;
	guint readings = 0;
	gboolean counted = FALSE;

	start(fx);
	began = g_get_monotonic_time();
	sql(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id)"
		" SELECT 'series', 'Generated Series ' || i, 2019, 'ended', 'fixture', 'z' || i FROM generate_series(1, %d) i"
		" RETURNING id), s AS (INSERT INTO series (title_id, quality_profile_id) SELECT id,"
		" (SELECT id FROM quality_profile WHERE slug = 'balanced') FROM t RETURNING id),"
		" n AS (INSERT INTO series_season (series_id, number, monitored) SELECT s.id, g, true FROM s,"
		" generate_series(1, 2) g RETURNING 1)"
		" INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" SELECT s.id, g, e, 'Part ' || e, DATE '2019-03-04' + e, true FROM s, generate_series(1, 2) g,"
		" generate_series(1, 12) e", SCALE_SERIES);
	g_test_message("the fixture (%d series, %d episodes) took %" G_GINT64_FORMAT " ms to make", SCALE_SERIES,
		SCALE_SERIES * 24, (g_get_monotonic_time() - began) / 1000);

	/* As the daemon reads: a reading gives the series 500 ms. */
	memset(&tuning, 0, sizeof(tuning));
	tuning.deadline_ms = AXIS_ATTENTION_DEADLINE_MS;
	tuning.clock_offset_us = 6 * MINUTES;
	axis_web_attention_set_tuning(fx->web, &tuning);
	axis_web_attention_job_ended(fx->web, "tv.search");
	began = g_get_monotonic_time();
	while (!counted) {
		guint before = axis_web_attention_get_readings(fx->web);
		gint64 reading_began = g_get_monotonic_time();
		g_autofree gchar *page = NULL;

		g_assert_cmpuint(readings, <, 400);
		axis_web_attention_changed(fx->web);
		pump_until_reading(fx, before);
		slowest = MAX(slowest, g_get_monotonic_time() - reading_began);
		readings++;
		page = page_of(fx, fx->admin);
		counted = strstr(page, want) != NULL;
	}
	g_test_message("the count of %d series (3.3a) took %u readings and %" G_GINT64_FORMAT " ms in all; the longest "
		"reading took %" G_GINT64_FORMAT " ms", SCALE_SERIES, readings, (g_get_monotonic_time() - began) / 1000,
		slowest / 1000);
	/* The deadline, and the batch in flight when it passed (two statements
	 * of four deadlines each at the very most; far less here). */
	g_assert_cmpint(slowest / 1000, <, AXIS_ATTENTION_DEADLINE_MS * 9);
}

/* ── After the N2 review: "not known yet" ───────────────────────── */

/* (S1.)  A source that answers "not known yet" for a kind keeps the notice it
 * last gave and every dismissal of it; one that then knows and has none ends
 * both; and "not known yet" with nothing before is no notice. */
static void
test_not_known_keeps(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *kept = NULL;
	g_autofree gchar *ended = NULL;
	g_autofree gchar *nothing = NULL;
	g_autofree gchar *bell = NULL;
	AxisTestReply reply;

	start(fx);
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 7);
	read_board(fx);
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", "kind=test.thing&subject=&severity=2&count=3&newest=7");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);

	/* Not known, for several readings: as it was, for both administrators. */
	g_atomic_int_set(&fx->fake.not_known, 1);
	read_board(fx);
	read_board(fx);
	kept = page_of(fx, fx->admin);
	assert_contains(kept, "Dismissed (1)");
	assert_contains(kept, "3 test things wait at ");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 1);
	bell = bell_of(fx, fx->ops);
	assert_contains(bell, "aria-label=\"1 thing needs attention\"");

	/* Known, and none: the notice has ended, and the dismissal with it. */
	set_fake(fx, 0, AXIS_ATTENTION_WAITING, 0);
	g_atomic_int_set(&fx->fake.not_known, 0);
	read_board(fx);
	read_board(fx);
	ended = page_of(fx, fx->admin);
	assert_contains(ended, "Nothing needs attention.");
	assert_lacks(ended, "Dismissed (");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 0);

	/* Not known with nothing before: nothing. */
	g_atomic_int_set(&fx->fake.not_known, 1);
	read_board(fx);
	nothing = page_of(fx, fx->admin);
	assert_contains(nothing, "Nothing needs attention.");
}

/* (S1; the reviewer's first probe.)  A notice of a disk that was dismissed
 * before the daemon was stopped is still dismissed after it starts: until
 * this daemon has checked the disk, nothing is known of it, and that is not
 * "the notice ended". */
static void
test_dismissed_disk_across_a_start(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *bell = NULL;

	clock_at(fx, 180);
	sql(fx, "INSERT INTO attention_dismissal (user_id, kind, subject, severity, count, newest)"
		" SELECT id, 'volume.offline', '%" G_GINT64_FORMAT "', 3, 1, 99999999999 FROM app_user WHERE role = 'admin'",
		fx->volume_id);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 2);
	start(fx);
	read_board(fx);
	before = page_of(fx, fx->admin);
	assert_lacks(before, "Attic");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 2);

	/* The first check finds it away, as it was left: the notice is there,
	 * and dismissed as it was. */
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	read_board(fx);
	after = page_of(fx, fx->admin);
	assert_contains(after, "Dismissed (1)");
	assert_contains(after, "<bdi>Attic</bdi><span> has been offline for 3 hours.");
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 2);
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
}

/* (S1.)  While the series' first count is not finished (it takes several
 * readings), neither of the series' lines is known: what was dismissed
 * before the start is kept, and is in force when the count is done. */
static void
test_series_first_count_keeps_dismissals(Fixture *fx, gconstpointer data)
{
	AxisAttentionTuning tuning;
	g_autofree gchar *early = NULL;
	g_autofree gchar *bell = NULL;
	gboolean counted = FALSE;
	guint readings = 0;

	sql(fx, "WITH t AS (INSERT INTO meta_title (kind, title, year, status, provider, provider_id)"
		" SELECT 'series', 'Generated Series ' || i, 2019, 'ended', 'fixture', 'z' || i FROM generate_series(1, 3000) i"
		" RETURNING id), s AS (INSERT INTO series (title_id, quality_profile_id) SELECT id,"
		" (SELECT id FROM quality_profile WHERE slug = 'balanced') FROM t RETURNING id),"
		" n AS (INSERT INTO series_season (series_id, number, monitored) SELECT s.id, 1, true FROM s RETURNING 1)"
		" INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" SELECT s.id, 1, 1, 'Part 1', DATE '2019-03-04', true FROM s");
	sql(fx, "INSERT INTO attention_dismissal (user_id, kind, subject, severity, count, newest)"
		" SELECT id, 'tv.attention', '', 2, 3000, 99999999999 FROM app_user WHERE username = 'root'");
	/* A reading gives the series a tenth of a second: a few batches of fifty
	 * (the other sources' statements take a few milliseconds). */
	memset(&tuning, 0, sizeof(tuning));
	tuning.deadline_ms = 100;
	axis_web_attention_set_tuning(fx->web, &tuning);
	start(fx);
	early = page_of(fx, fx->admin);
	assert_lacks(early, "series need attention");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 1);

	while (!counted) {
		g_autofree gchar *page = NULL;

		g_assert_cmpuint(readings++, <, 200);
		read_board(fx);
		page = page_of(fx, fx->admin);
		counted = strstr(page, "3000 series need attention") != NULL;
		if (counted)
			assert_contains(page, "Dismissed (1)");
	}
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 1);
}

/* (S1.)  A disk that is almost full and goes away for a moment: whether it
 * is almost full is not known while it is away, so the notice and its
 * dismissal are as they were when it is back. */
static void
test_low_space_while_away(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *away = NULL;
	g_autofree gchar *back = NULL;
	g_autofree gchar *bell = NULL;
	AxisTestReply reply;

	start(fx);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_LOW_SPACE, "100", &error));
	g_assert_no_error(error);
	read_board(fx);
	form = g_strdup_printf("kind=volume.low_space&subject=%" G_GINT64_FORMAT "&severity=1&count=1&newest=0",
		fx->volume_id);
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*volume 'Attic'*is offline at*");
	axis_test_library_unplug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	read_board(fx);
	read_board(fx);
	away = page_of(fx, fx->admin);
	assert_contains(away, "Dismissed (1)");
	assert_contains(away, "is almost full");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 1);

	axis_test_library_plug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	read_board(fx);
	back = page_of(fx, fx->admin);
	assert_contains(back, "Dismissed (1)");
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 1);
}

/* ── The sources of attention-missing-sources ───────────────────── */

/* An indexer of @kind saved as a person would, with its key or none.
 * Returns its id. */
static gint64
save_indexer(
	Fixture     *fx,
	const gchar *name,
	const gchar *kind,
	const gchar *key
){
	g_autoptr(GError) error = NULL;
	AxisIndexerSourceSpec source;
	gint64 id = 0;

	memset(&source, 0, sizeof(source));
	source.name = name;
	source.kind = kind;
	source.address = NOWHERE;
	source.enabled = TRUE;
	source.secret = key;
	g_assert_true(axis_indexers_save_source(fx->indexers, 0, &source, &id, &error));
	g_assert_no_error(error);
	return id;
}

/* Spec (attention): An indexer without its key; Capabilities that cannot be
 * read.  Raised at once, and gone when the key is added or the capabilities
 * are read; a refusal for want of a key is not the indexers' notice. */
static void
test_indexer_keys(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *alone = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *beside = NULL;
	g_autofree gchar *keyed = NULL;
	g_autofree gchar *link = NULL;
	gint64 keyless;
	gint64 native;

	start(fx);
	/* A Prowlarr saved without its key and not contacted yet, the only
	 * indexer: nothing can be searched. */
	keyless = save_indexer(fx, "Kelpwater", AXIS_INDEXER_PROWLARR_NAME, NULL);
	read_board(fx);
	alone = page_of(fx, fx->admin);
	assert_contains(alone, "id=\"attention-broken\"");
	assert_contains(alone, "<span>The indexer </span><bdi>Kelpwater</bdi><span> has no API key, which an indexer of its "
		"kind needs. Add the key in the indexer&#39;s settings.</span>");
	link = g_strdup_printf("<a href=\"/indexers/%" G_GINT64_FORMAT "\">Open the indexer</a>", keyless);
	assert_contains(alone, link);

	/* Refused for want of it: the refusal is the missing key's. */
	sql(fx, "UPDATE indexer_source SET state = 'refused', " NOT_WORKING_SINCE " = now(), last_checked_at = now()"
		" WHERE id = %" G_GINT64_FORMAT, keyless);
	read_board(fx);
	refused = page_of(fx, fx->admin);
	assert_contains(refused, "<bdi>Kelpwater</bdi><span> has no API key");
	assert_lacks(refused, "refused its API key");

	/* Another indexer works: worth a look.  A Newznab indexer whose
	 * capabilities could not be made out is searched by words only. */
	add_indexer(fx, "Driftwood", "ok", 600, 1);
	native = save_indexer(fx, "Brinefield", AXIS_INDEXER_NEWZNAB_NAME, KEY);
	sql(fx, "UPDATE indexer_source SET state = 'ok', caps_at = now(), caps_problem = 'it says it has no capabilities"
		" function' WHERE id = %" G_GINT64_FORMAT, native);
	/* A Prowlarr without a key whose contacts work all the same needs none. */
	sql(fx, "UPDATE indexer_source SET state = 'ok' WHERE id = %" G_GINT64_FORMAT,
		save_indexer(fx, "Saltgrass", AXIS_INDEXER_PROWLARR_NAME, NULL));
	read_board(fx);
	beside = page_of(fx, fx->admin);
	assert_contains(beside, "id=\"attention-look\"");
	assert_lacks(beside, "id=\"attention-broken\"");
	assert_contains(beside, "<bdi>Kelpwater</bdi><span> has no API key");
	assert_contains(beside, "<span>The indexer </span><bdi>Brinefield</bdi><span>: Axis could not read what it can be "
		"searched by, so it is searched by words only. Test it, or check its address and base path.</span>");
	assert_lacks(beside, "Saltgrass");
	assert_lacks(beside, "Driftwood");

	/* The key added, the capabilities read: both are gone, and the refusal
	 * of the key it had then is the indexers' own notice again. */
	sql(fx, "INSERT INTO indexer_source_secret (source_id, secret) VALUES (%" G_GINT64_FORMAT ", 'stand-in')", keyless);
	sql(fx, "UPDATE indexer_source SET caps_problem = NULL WHERE id = %" G_GINT64_FORMAT, native);
	read_board(fx);
	keyed = page_of(fx, fx->admin);
	assert_lacks(keyed, "has no API key");
	assert_lacks(keyed, "could not read what");
	assert_contains(keyed, "<bdi>Kelpwater</bdi><span> refused its API key.</span>");
}

/* Spec (attention): A details provider's key missing while titles need it.
 * None while no title does; "Not working" for the provider Axis relies on,
 * "Worth a look" for TheTVDB while a series follows its numbering; gone when
 * the key is set or nothing needs it. */
static void
test_provider_key_missing(Fixture *fx, gconstpointer data)
{
	static const gchar *const tvdb[] = { "tvdb", NULL };
	g_autoptr(GError) error = NULL;
	g_autofree gchar *none = NULL;
	g_autofree gchar *missing = NULL;
	g_autofree gchar *removed = NULL;
	g_autofree gchar *followed = NULL;
	g_autofree gchar *set = NULL;
	gint64 movie;

	start(fx);
	g_assert_true(axis_settings_clear(fx->settings, "metadata.fixture_key", &error));
	g_assert_no_error(error);
	read_board(fx);
	none = page_of(fx, fx->admin);
	assert_contains(none, "Nothing needs attention.");

	movie = add_movie(fx, "Lantern Bay", NULL, TRUE, NULL);
	read_board(fx);
	missing = page_of(fx, fx->admin);
	assert_contains(missing, "id=\"attention-broken\"");
	assert_contains(missing, "No Fixture key is set, and Axis has titles from Fixture: their details are not refreshed, "
		"and no title can be looked up, until a key is set.");
	assert_contains(missing, "<a href=\"/admin/settings#module-metadata\">Open Settings, Movie and TV details</a>");
	assert_lacks(missing, "Lantern Bay");

	/* The movie removed: nothing needs the key any more. */
	sql(fx, "DELETE FROM movie WHERE id = %" G_GINT64_FORMAT, movie);
	read_board(fx);
	removed = page_of(fx, fx->admin);
	assert_contains(removed, "Nothing needs attention.");

	/* A series follows TheTVDB's numbering, and its key is not set. */
	axis_meta_set_followed(fx->meta, tvdb);
	read_board(fx);
	followed = page_of(fx, fx->admin);
	assert_contains(followed, "id=\"attention-look\"");
	assert_contains(followed, "No TheTVDB key is set, and series follow TheTVDB&#39;s episode numbering: they are not "
		"refreshed until a key is set.");
	assert_lacks(followed, "New series are to follow");

	/* tvdb-keys-and-default-source: new series are to follow TheTVDB, and
	 * its key is not set: they follow TMDb until it is, which is said. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_TV_SETTING_NEW_SOURCE, "tvdb", &error));
	g_assert_no_error(error);
	read_board(fx);
	g_free(followed);
	followed = page_of(fx, fx->admin);
	assert_contains(followed, "New series are to follow TheTVDB&#39;s aired order, but Axis has no TheTVDB key that "
		"TheTVDB accepts: they follow TMDb until one is set.");

	g_assert_true(axis_settings_set(fx->settings, AXIS_META_TVDB_SETTING_KEY, AXIS_TEST_TVDB_KEY, &error));
	g_assert_no_error(error);
	add_movie(fx, "Copper Kettle Lane", NULL, TRUE, NULL);
	g_assert_true(axis_settings_set(fx->settings, "metadata.fixture_key", AXIS_TEST_META_KEY, &error));
	g_assert_no_error(error);
	read_board(fx);
	set = page_of(fx, fx->admin);
	assert_contains(set, "Nothing needs attention.");
	axis_meta_set_followed(fx->meta, NULL);
	g_assert_true(axis_settings_set(fx->settings, AXIS_TV_SETTING_NEW_SOURCE, "tmdb", &error));
}

/* A movie's grab, closed for @reason @minutes ago, or open for a %NULL
 * @reason (@set_aside: "hand" for Grab this one, %NULL for an ordinary
 * grab).  Returns its id. */
static gint64
add_movie_grab(
	Fixture     *fx,
	gint64       movie,
	const gchar *set_aside,
	const gchar *reason,
	gint         minutes
){
	g_autofree gchar *aside = set_aside != NULL ? g_strdup_printf("'%s'", set_aside) : g_strdup("NULL");
	g_autofree gchar *closed = reason != NULL ? g_strdup_printf("now() - interval '%d minutes'", minutes) :
		g_strdup("NULL");
	g_autofree gchar *why = reason != NULL ? g_strdup_printf("'%s'", reason) : g_strdup("NULL");

	return qi(fx, "INSERT INTO movie_grab (movie_id, release_name, protocol, name_key, manual, set_aside, closed_at,"
		" close_reason) VALUES (%" G_GINT64_FORMAT ", 'Made.Up.Release.2001.1080p', 'usenet', '1:0:made up release',"
		" %s, %s, %s, %s) RETURNING id", movie, set_aside != NULL ? "true" : "false", aside, closed, why);
}

/* Spec (attention): A grab by hand that failed.  Only Grab this one's
 * failures, while the grab is the latest word: a later grab or an automatic
 * search ends it, a person's manual search does not. */
static void
test_hand_grabs_failed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;
	g_autofree gchar *looked = NULL;
	g_autofree gchar *later = NULL;
	g_autofree gchar *searched = NULL;
	g_autofree gchar *link = NULL;
	g_autofree gchar *series_one = NULL;
	g_autofree gchar *other_episode = NULL;
	g_autofree gchar *season_searched = NULL;
	gint64 ferry;
	gint64 road;
	gint64 title;
	gint64 series;
	gint64 low_water;
	gint64 ropes;
	gint64 grab;

	start(fx);
	ferry = add_movie(fx, "Gullwing Ferry", NULL, TRUE, NULL);
	add_movie_grab(fx, ferry, "hand", "failed", 30);
	/* A grab by hand that worked, and an ordinary grab that failed (a
	 * search follows that one): neither. */
	add_movie_grab(fx, add_movie(fx, "Copper Kettle Lane", NULL, TRUE, NULL), "hand", "imported", 30);
	add_movie_grab(fx, add_movie(fx, "Tidewater Inn", NULL, TRUE, NULL), NULL, "failed", 30);
	read_board(fx);
	one = page_of(fx, fx->admin);
	assert_contains(one, "id=\"attention-waiting\"");
	assert_contains(one, "The release chosen by hand for 1 movie failed to download, and no search follows it: Axis "
		"leaves the next choice to a person. Choose another release from the movie&#39;s manual search.");
	link = g_strdup_printf("<a href=\"/title/%" G_GINT64_FORMAT "\">Open the movie</a>",
		qi(fx, "SELECT title_id FROM movie WHERE id = %" G_GINT64_FORMAT, ferry));
	assert_contains(one, link);
	assert_lacks(one, "Gullwing Ferry");
	{
		g_autofree gchar *path = g_strdup_printf("/title/%" G_GINT64_FORMAT,
			qi(fx, "SELECT title_id FROM movie WHERE id = %" G_GINT64_FORMAT, ferry));
		g_autofree gchar *of = g_strdup_printf(" FROM movie m JOIN meta_title t ON t.id = m.title_id"
			" WHERE m.id = %" G_GINT64_FORMAT, ferry);
		g_autofree gchar *ask_sql = g_strconcat("SELECT '/title/film/' || t.provider_id", of, NULL);
		g_autofree gchar *answer_sql = g_strconcat("SELECT json_build_object('id', t.provider_id, 'kind', 'film',"
			" 'title', t.title, 'year', t.year, 'status', 'released')::text", of, NULL);
		g_autofree gchar *asked = axis_test_db_query(fx->t->db, ask_sql);
		g_autofree gchar *answer = axis_test_db_query(fx->t->db, answer_sql);
		g_autoptr(GBytes) body = g_bytes_new(answer, strlen(answer));
		AxisTestReply page;

		/* The title page asks the provider for a title's details. */
		axis_test_plex_route_full(fx->fa->api, asked, 200, "application/json", body, NULL);
		page = get_as(fx, fx->admin, path);
		g_assert_cmpuint(page.status, ==, 200);
		axis_test_reply_clear(&page);
	}

	road = add_movie(fx, "Saltmarsh Road", NULL, TRUE, NULL);
	add_movie_grab(fx, road, "hand", "stalled", 20);
	read_board(fx);
	two = page_of(fx, fx->admin);
	assert_contains(two, "The releases chosen by hand for 2 movies failed to download, and no search follows them");
	assert_contains(two, "<a href=\"/films/history\">Open Movies, History</a>");

	/* A person's manual search afterwards changes nothing. */
	sql(fx, "INSERT INTO movie_search (movie_id, cause, finished_at, outcome, outcome_text) VALUES (%" G_GINT64_FORMAT
		", 'list', now(), 'nothing_found', 'As the test made it.')", road);
	read_board(fx);
	looked = page_of(fx, fx->admin);
	assert_contains(looked, "for 2 movies failed to download");

	/* A later grab of the first, and an automatic search of the second
	 * after its failure: none is left. */
	add_movie_grab(fx, ferry, NULL, NULL, 0);
	read_board(fx);
	later = page_of(fx, fx->admin);
	assert_contains(later, "for 1 movie failed to download");
	g_clear_pointer(&link, g_free);
	link = g_strdup_printf("<a href=\"/title/%" G_GINT64_FORMAT "\">Open the movie</a>",
		qi(fx, "SELECT title_id FROM movie WHERE id = %" G_GINT64_FORMAT, road));
	assert_contains(later, link);
	sql(fx, "INSERT INTO movie_search (movie_id, cause, finished_at, outcome, outcome_text) VALUES (%" G_GINT64_FORMAT
		", 'scheduled', now(), 'nothing_found', 'As the test made it.')", road);
	read_board(fx);
	searched = page_of(fx, fx->admin);
	assert_lacks(searched, "chosen by hand");

	/* A series: the grab by hand of one episode failed. */
	title = qi(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'The Morning Tide Report', 2019, 'ended', 'fixture', 's1') RETURNING id");
	series = qi(fx, "INSERT INTO series (title_id, quality_profile_id, root_id) VALUES (%" G_GINT64_FORMAT ","
		" (SELECT id FROM quality_profile WHERE slug = 'balanced'), %" G_GINT64_FORMAT ") RETURNING id", title,
		fx->root_id);
	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true)", series);
	low_water = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 1, 'Low Water', DATE '2019-03-04', true) RETURNING id", series);
	ropes = qi(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored)"
		" VALUES (%" G_GINT64_FORMAT ", 1, 2, 'The Ropes', DATE '2019-03-11', true) RETURNING id", series);
	grab = qi(fx, "INSERT INTO series_grab (series_id, release_name, protocol, name_key, manual, set_aside, scope,"
		" episode_id, season_number, closed_at, close_reason) VALUES (%" G_GINT64_FORMAT ", 'Made.Up.Show.S01E01',"
		" 'torrent', '1:0:made up show s01e01', true, 'hand', 'episode', %" G_GINT64_FORMAT ", 1, now() - interval"
		" '15 minutes', 'gone') RETURNING id", series, low_water);
	sql(fx, "INSERT INTO series_grab_episode (grab_id, episode_id, open) VALUES (%" G_GINT64_FORMAT ", %"
		G_GINT64_FORMAT ", false)", grab, low_water);
	read_board(fx);
	series_one = page_of(fx, fx->admin);
	assert_contains(series_one, "The release chosen by hand for 1 series failed to download, and no search follows it");
	g_clear_pointer(&link, g_free);
	link = g_strdup_printf("<a href=\"/series/%" G_GINT64_FORMAT "\">Open the series</a>", series);
	assert_contains(series_one, link);

	/* A grab of another episode is not its episode's. */
	grab = qi(fx, "INSERT INTO series_grab (series_id, release_name, protocol, name_key, scope, episode_id,"
		" season_number) VALUES (%" G_GINT64_FORMAT ", 'Made.Up.Show.S01E02', 'torrent', '1:0:made up show s01e02',"
		" 'episode', %" G_GINT64_FORMAT ", 1) RETURNING id", series, ropes);
	sql(fx, "INSERT INTO series_grab_episode (grab_id, episode_id) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")",
		grab, ropes);
	read_board(fx);
	other_episode = page_of(fx, fx->admin);
	assert_contains(other_episode, "for 1 series failed to download");

	/* A search of its season that finished after it: gone. */
	sql(fx, "INSERT INTO series_search (series_id, scope, season_number, cause, finished_at, outcome) VALUES (%"
		G_GINT64_FORMAT ", 'season', 1, 'scheduled', now(), 'nothing_found')", series);
	read_board(fx);
	season_searched = page_of(fx, fx->admin);
	assert_lacks(season_searched, "chosen by hand");
}

/* Spec (attention): A grab by hand that was a fake release.  A release
 * chosen by hand whose download held a program is named so, not counted as an
 * ordinary failure (block-fake-releases); mixed with a failure, the fake is
 * said too. */
static void
test_hand_grabs_fake(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *faked = NULL;
	g_autofree gchar *mixed = NULL;
	gint64 fake;

	start(fx);
	fake = add_movie(fx, "Driftwood Pier", NULL, TRUE, NULL);
	add_movie_grab(fx, fake, "hand", "fake", 30);
	read_board(fx);
	faked = page_of(fx, fx->admin);
	assert_contains(faked, "The release chosen by hand for 1 movie was a fake release: its download held a program, so "
		"Axis blocked it and removed the download, and no search follows it");
	assert_lacks(faked, "failed to download");
	add_movie_grab(fx, add_movie(fx, "Lantern Row", NULL, TRUE, NULL), "hand", "failed", 30);
	read_board(fx);
	mixed = page_of(fx, fx->admin);
	assert_contains(mixed, "failed to download, and no search follows them");
	assert_contains(mixed, "1 of them was a fake release: its download held a program.");
}

/* Spec (attention): The outbound interface.  After its wait, "Not working";
 * an indexer the binding refused is its consequence meanwhile; gone with the
 * binding. */
static void
test_outbound_interface(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *early = NULL;
	g_autofree gchar *late = NULL;
	g_autofree gchar *off = NULL;
	AxisOutboundTarget target;
	gint64 indexer;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "outbound connections: *");
	start(fx);
	g_assert_true(axis_outbound_target_parse("axis-absent0", &target, NULL));
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	/* Refused by the binding at two contacts, for 40 minutes. */
	indexer = add_indexer(fx, "Driftwood", "unreachable", 40, 2);
	sql(fx, "UPDATE indexer_source SET state_message = 'Driftwood cannot be reached: the outbound interface"
		" axis-absent0 does not exist; nothing was sent' WHERE id = %" G_GINT64_FORMAT, indexer);
	read_board(fx);
	early = page_of(fx, fx->admin);
	/* Just found missing: a VPN that reconnects comes back by itself. */
	assert_lacks(early, "outbound interface has not been up");
	assert_lacks(early, "Driftwood");

	clock_at(fx, 11);
	read_board(fx);
	late = page_of(fx, fx->admin);
	assert_contains(late, "id=\"attention-broken\"");
	assert_contains(late, "The outbound interface has not been up for 11 minutes: the outbound interface axis-absent0 "
		"does not exist. Axis sends nothing the binding covers (the indexers and the details providers on the "
		"internet) until it is up, and nothing goes another way.");
	assert_contains(late, "<a href=\"/admin/network\">Open Outbound network and VPN</a>");
	assert_lacks(late, "Driftwood");

	/* The binding taken away: its notice is gone, and the indexer's own is
	 * there. */
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	read_board(fx);
	off = page_of(fx, fx->admin);
	assert_lacks(off, "outbound interface has not been up");
	assert_contains(off, "<bdi>Driftwood</bdi><span> has not answered for 51 minutes.</span>");
}

/* Spec (sandbox): Enforce refuses a helper when a required layer is
 * missing, and the notice says so: "Not working" while the sandbox is
 * enforced and a required layer is missing, or a run was refused in the last
 * hour; "Worth a look" while it is best effort and one is missing; none when
 * it is off or nothing is missing. */
static void
test_sandbox_notices(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *enforced = NULL;
	g_autofree gchar *partial = NULL;
	g_autofree gchar *refused = NULL;
	g_autofree gchar *off = NULL;
	g_autofree gchar *whole = NULL;
	AxisProbeRunSpec spec;
	AxisProbeRunResult result;
	const gchar *argv[2];

	start(fx);
	axis_sandbox_test_hide(AXIS_SANDBOX_LAYER_FILES);
	axis_sandbox_set_mode(AXIS_SANDBOX_ENFORCE);
	read_board(fx);
	enforced = page_of(fx, fx->admin);
	assert_contains(enforced, "id=\"attention-broken\"");
	assert_contains(enforced, "No helper program is run: the sandbox is enforced, and this machine lacks the file "
		"system rules (Landlock) (taken away by a test). Nothing is probed, converted or fetched from YouTube "
		"until it has, or until the setting sandbox.mode is best effort.");
	assert_contains(enforced, "<a href=\"/admin/helpers\">Open Helper programs</a>");

	axis_sandbox_set_mode(AXIS_SANDBOX_BEST_EFFORT);
	read_board(fx);
	partial = page_of(fx, fx->admin);
	assert_lacks(partial, "No helper program is run");
	assert_contains(partial, "The helper programs run without the file system rules (Landlock) (taken away by a "
		"test): a file made to break ffprobe or ffmpeg would reach further than the program.");

	/* Off is a choice: no notice. */
	axis_sandbox_set_mode(AXIS_SANDBOX_OFF);
	read_board(fx);
	off = page_of(fx, fx->admin);
	assert_lacks(off, "helper program");

	/* Every layer here, enforced: a run refused for a folder it cannot be
	 * given is a notice for an hour. */
	axis_sandbox_test_hide(0);
	axis_sandbox_set_mode(AXIS_SANDBOX_ENFORCE);
	read_board(fx);
	whole = page_of(fx, fx->admin);
	assert_lacks(whole, "helper program");
	if (axis_sandbox_get_missing_required() == 0) {
		argv[0] = "/bin/true";
		argv[1] = NULL;
		memset(&spec, 0, sizeof(spec));
		spec.argv = argv;
		spec.fd = -1;
		spec.timeout_ms = 5000;
		spec.output_cap = 4096;
		spec.error_cap = 4096;
		spec.working_directory = "/nonexistent/axis-scratch";
		spec.sandbox.profile = AXIS_SANDBOX_CONVERT;
		axis_probe_run(&spec, &result);
		g_assert_true(result.sandbox_refused);
		axis_probe_run_result_clear(&result);
		read_board(fx);
		refused = page_of(fx, fx->admin);
		assert_contains(refused, "A helper program was not run in the last hour: it was not run, because its "
			"sandbox could not be set up: /nonexistent/axis-scratch cannot be given to it (No such file or "
			"directory).");
	}
	axis_sandbox_set_mode(AXIS_SANDBOX_BEST_EFFORT);
}

/* Spec (attention): A proxy that should be trusted.  Not known until ten
 * forwarded requests came; then "Worth a look"; gone when one comes from
 * another address. */
static void
test_proxy_to_trust(Fixture *fx, gconstpointer data)
{
	static const gchar *const forwarded[] = { "X-Forwarded-For", "203.0.113.9", NULL };
	g_autofree gchar *few = NULL;
	g_autofree gchar *ten = NULL;
	g_autofree gchar *mixed = NULL;
	guint i;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "Every request so far came through one private address*");
	start(fx);
	for (i = 0; i < 10; i++) {
		AxisTestReply reply;

		if (i == 9) {
			read_board(fx);
			few = page_of(fx, fx->admin);
			assert_lacks(few, "X-Forwarded-For");
		}
		reply = axis_test_web_request(fx->session, fx->port, "GET", "/test-things", fx->admin, forwarded, NULL);
		g_assert_cmpuint(reply.status, ==, 200);
		axis_test_reply_clear(&reply);
	}
	read_board(fx);
	ten = page_of(fx, fx->admin);
	assert_contains(ten, "id=\"attention-look\"");
	assert_contains(ten, "<span>Every request with an X-Forwarded-For header came from one private address, </span>"
		"<bdi>127.0.0.1</bdi><span>, and no reverse proxy is trusted. If it is your reverse proxy, every visitor shares "
		"one login throttle: add it to AXIS_TRUSTED_PROXIES (trusted_proxies in the configuration file) and restart "
		"Axis.</span>");
	assert_contains(ten, "<a href=\"/admin/proxies\">Open Reverse proxies</a>");

	/* A forwarded request from another address: no single proxy. */
	axis_web_auth_note_forwarded(fx->auth, "10.9.9.9");
	read_board(fx);
	mixed = page_of(fx, fx->admin);
	assert_lacks(mixed, "X-Forwarded-For header");
}

/* ── Told outside Axis (notices-outside-axis, slice 1) ──────────── */

/*
 * The board tells the plugins what it found (attention_tell(),
 * data/migrations/0102_attention_told.sql) at the reading after the one that
 * found it, so these tests read with read_and_tell() (and read_again()),
 * after which what the board found after the call is told.  (read_board()
 * alone leaves that untold when a reading was in flight at its call: its
 * first reading is that one, its second finds the board, and none tells.)
 * A plugin row that listens for the two events stands for an active
 * plugin; the events are read from the outbox.  Every wait is passed with
 * the readings' clock, never with a real one.
 */

/* An active plugin that listens for both events, and the board telling. */
static void
listen_and_tell(Fixture *fx)
{
	sql(fx, "INSERT INTO plugin (id) VALUES ('listener')");
	sql(fx, "INSERT INTO plugin_subscription (event, plugin_id) VALUES ('attention.raised', 'listener'),"
		" ('attention.ended', 'listener')");
	axis_web_attention_set_telling(fx->web, TRUE);
}

static gchar *
text_of(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

/* What @format reads first, or %NULL. */
static gchar *
text_of(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *text = NULL;
	va_list ap;

	va_start(ap, format);
	text = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->t->db, text);
}

/* The events written of the notices of @notice, in order ("" for none). */
static void
assert_events(
	Fixture     *fx,
	const gchar *notice,
	const gchar *want
){
	g_autofree gchar *got = text_of(fx, "SELECT coalesce(string_agg(event, ' ' ORDER BY id), '') FROM plugin_event"
		" WHERE fields->>'notice' = '%s'", notice);

	g_assert_cmpstr(got, ==, want);
}

/* @field of the last @event of @notice (%NULL: not in it). */
static gchar *
field_of(
	Fixture     *fx,
	const gchar *event,
	const gchar *notice,
	const gchar *field
){
	return text_of(fx, "SELECT fields->>'%s' FROM plugin_event WHERE event = '%s' AND fields->>'notice' = '%s'"
		" ORDER BY id DESC LIMIT 1", field, event, notice);
}

static void
assert_field(
	Fixture     *fx,
	const gchar *event,
	const gchar *notice,
	const gchar *field,
	const gchar *want
){
	g_autofree gchar *got = field_of(fx, event, notice, field);

	g_assert_cmpstr(got, ==, want);
}

/* Of @notice, whether a row of what was told is there, and gone since when:
 * "none", "on the board" or "gone". */
static void
assert_told_row(
	Fixture     *fx,
	const gchar *notice,
	const gchar *want
){
	g_autofree gchar *got = text_of(fx, "SELECT coalesce((SELECT CASE WHEN gone_since IS NULL THEN 'on the board'"
		" ELSE 'gone' END FROM attention_told WHERE kind = '%s'), 'none')", notice);

	g_assert_cmpstr(got, ==, want);
}

static void
unplug_attic(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*volume 'Attic'*is offline at*");
	axis_test_library_unplug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
}

static void
plug_attic(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	axis_test_library_plug(fx->t, fx->disk, "attic-away");
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
}

/* The disk Attic offline for 11 minutes, and told raised. */
static void
attic_told(Fixture *fx)
{
	listen_and_tell(fx);
	start(fx);
	unplug_attic(fx);
	clock_at(fx, 11);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised");
}

/* Spec (attention): Raised once. */
static void
test_told_raised_once(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *subject = g_strdup_printf("%" G_GINT64_FORMAT, fx->volume_id);
	g_autofree gchar *link = g_strdup_printf("/storage/volumes/%" G_GINT64_FORMAT, fx->volume_id);
	g_autofree gchar *since = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *entity = NULL;

	attic_told(fx);
	assert_field(fx, "attention.raised", "volume.offline", "subject", subject);
	assert_field(fx, "attention.raised", "volume.offline", "link", link);
	assert_field(fx, "attention.raised", "volume.offline", "count", "1");
	assert_field(fx, "attention.raised", "volume.offline", "state", "not-working");
	assert_field(fx, "attention.raised", "volume.offline", "old_state", NULL);
	/* The sentence as the bell shows it, joined; the path of the disk is not
	 * in it. */
	text = field_of(fx, "attention.raised", "volume.offline", "text");
	g_assert_true(g_str_has_prefix(text, "The disk Attic has been offline for 11 minutes. "));
	assert_contains(text, "the disk is not mounted");
	assert_lacks(text, fx->disk);
	since = text_of(fx, "SELECT floor(extract(epoch FROM unusable_since))::bigint FROM volume WHERE id = %" G_GINT64_FORMAT,
		fx->volume_id);
	assert_field(fx, "attention.raised", "volume.offline", "since", since);
	entity = text_of(fx, "SELECT entity = 'attention:volume.offline/%s' FROM plugin_event WHERE event ="
		" 'attention.raised'", subject);
	g_assert_cmpstr(entity, ==, "t");

	/* The readings after it, while the disk stays offline: none. */
	clock_at(fx, 12);
	read_and_tell(fx);
	clock_at(fx, 75);
	read_and_tell(fx);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised");
	assert_told_row(fx, "volume.offline", "on the board");
	plug_attic(fx);
}

/* Spec (attention): More of them.  (The test's own notice stands for "3
 * imports are blocked": a number, of one notice.) */
static void
test_told_more_of_them(Fixture *fx, gconstpointer data)
{
	listen_and_tell(fx);
	start(fx);
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 7);
	read_and_tell(fx);
	assert_events(fx, "test.thing", "attention.raised");
	assert_field(fx, "attention.raised", "test.thing", "count", "3");
	assert_field(fx, "attention.raised", "test.thing", "state", "waiting-for-you");
	assert_field(fx, "attention.raised", "test.thing", "text", "3 test things wait at Pier <Nine>.");
	assert_field(fx, "attention.raised", "test.thing", "link", "/test-things");
	assert_field(fx, "attention.raised", "test.thing", "since", NULL);

	/* A fourth, and a later "newest": the row follows, nothing is told. */
	set_fake(fx, 4, AXIS_ATTENTION_WAITING, 8);
	read_and_tell(fx);
	read_and_tell(fx);
	assert_events(fx, "test.thing", "attention.raised");
	g_assert_cmpint(qi(fx, "SELECT count FROM attention_told WHERE kind = 'test.thing'"), ==, 4);
	/* And a level that drops: the row keeps the level that was told. */
	set_fake(fx, 4, AXIS_ATTENTION_LOOK, 8);
	read_and_tell(fx);
	assert_events(fx, "test.thing", "attention.raised");
	g_assert_cmpint(qi(fx, "SELECT severity FROM attention_told WHERE kind = 'test.thing'"), ==, AXIS_ATTENTION_WAITING);
}

/* Spec (attention): A level that rises. */
static void
test_told_level_rises(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *gull_subject = NULL;
	gint64 gull;
	gint64 tern;

	listen_and_tell(fx);
	start(fx);
	gull = add_indexer(fx, "Gull", "refused", 5, 1);
	tern = add_indexer(fx, "Tern", "ok", 0, 0);
	gull_subject = g_strdup_printf("%" G_GINT64_FORMAT, gull);
	read_and_tell(fx);
	assert_events(fx, "indexer.failing", "attention.raised");
	assert_field(fx, "attention.raised", "indexer.failing", "state", "worth-a-look");

	/* The last indexer that worked fails as well. */
	sql(fx, "UPDATE indexer_source SET state = 'refused', " NOT_WORKING_SINCE " = now() WHERE id = %" G_GINT64_FORMAT,
		tern);
	read_and_tell(fx);
	read_and_tell(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM plugin_event WHERE event = 'attention.raised' AND fields->>'subject'"
		" = '%s' AND fields->>'state' = 'not-working' AND fields->>'old_state' = 'worth-a-look'", gull_subject), ==, 1);
	/* Gull's twice, Tern's once. */
	assert_events(fx, "indexer.failing", "attention.raised attention.raised attention.raised");
}

/* Spec (attention): Ended after five quiet minutes. */
static void
test_told_ended_after_quiet(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *text = NULL;

	attic_told(fx);
	/* The disk's name is kept, for the end (ended-notice-says-why). */
	text = text_of(fx, "SELECT name FROM attention_told WHERE kind = 'volume.offline'");
	g_assert_cmpstr(text, ==, "Attic");
	g_clear_pointer(&text, g_free);
	plug_attic(fx);
	read_and_tell(fx);
	assert_told_row(fx, "volume.offline", "gone");

	/* Three minutes later: nothing yet. */
	clock_at(fx, 14);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised");

	/* Six: ended, with what it was last told with. */
	clock_at(fx, 17);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised attention.ended");
	assert_field(fx, "attention.ended", "volume.offline", "state", "ended");
	assert_field(fx, "attention.ended", "volume.offline", "old_state", "not-working");
	text = field_of(fx, "attention.ended", "volume.offline", "text");
	g_assert_true(g_str_has_prefix(text, "The disk Attic has been offline for 11 minutes. "));
	/* And why it ended: the disk, as it is now, and how long it was away,
	 * at least (ended-notice-says-why): 11 minutes on the readings' clock,
	 * less a reading. */
	assert_field(fx, "attention.ended", "volume.offline", "reason",
		"The disk Attic is online again, after 10 minutes offline.");
	assert_field(fx, "attention.ended", "volume.offline", "reason_stands_alone", "true");
	assert_told_row(fx, "volume.offline", "none");

	/* Once. */
	clock_at(fx, 40);
	read_and_tell(fx);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised attention.ended");
}

/* Spec (attention): Back within five minutes. */
static void
test_told_back_within_quiet(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;

	attic_told(fx);
	plug_attic(fx);
	read_and_tell(fx);
	clock_at(fx, 14);
	read_and_tell(fx);
	assert_told_row(fx, "volume.offline", "gone");

	/* Away again: its notice is there at once (the readings' clock is past
	 * the wait), and nothing is told. */
	unplug_attic(fx);
	read_and_tell(fx);
	page = page_of(fx, fx->admin);
	assert_contains(page, "<bdi>Attic</bdi>");
	assert_told_row(fx, "volume.offline", "on the board");
	clock_at(fx, 30);
	read_and_tell(fx);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised");
	plug_attic(fx);
}

/* Spec (attention): Dismissed. */
static void
test_told_dismissed(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	attic_told(fx);
	form = g_strdup_printf("kind=volume.offline&subject=%" G_GINT64_FORMAT "&severity=3&count=1&newest=%"
		G_GINT64_FORMAT, fx->volume_id, qi(fx, "SELECT floor(extract(epoch FROM unusable_since))::bigint FROM volume"
		" WHERE id = %" G_GINT64_FORMAT, fx->volume_id));
	reply = post_as(fx, fx->admin, TRUE, "/attention/dismiss", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->ops, TRUE, "/attention/dismiss", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	read_and_tell(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_dismissal"), ==, 2);
	/* Dismissed by every administrator: nothing told, and still on the board
	 * for what is told. */
	assert_events(fx, "volume.offline", "attention.raised");
	assert_told_row(fx, "volume.offline", "on the board");

	plug_attic(fx);
	read_and_tell(fx);
	clock_at(fx, 17);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised attention.ended");
}

/* Spec (attention): A source that cannot be read.  (The disks' source reads
 * memory and cannot fail: the test's own source fails instead, which makes
 * the reading as much not whole.) */
static void
test_told_source_cannot_be_read(Fixture *fx, gconstpointer data)
{
	attic_told(fx);
	g_atomic_int_set(&fx->fake.fail, 1);
	plug_attic(fx);
	read_and_tell(fx);
	clock_at(fx, 20);
	read_and_tell(fx);
	read_and_tell(fx);
	/* Gone from the board, but not found gone. */
	assert_told_row(fx, "volume.offline", "on the board");
	assert_events(fx, "volume.offline", "attention.raised");
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "*the test things could not be read*"), ==, 1);

	/* Read again: gone from now, and ended five minutes after. */
	g_atomic_int_set(&fx->fake.fail, 0);
	read_and_tell(fx);
	assert_told_row(fx, "volume.offline", "gone");
	clock_at(fx, 23);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised");
	clock_at(fx, 26);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised attention.ended");
}

/* Spec (attention): Not known yet. */
static void
test_told_not_known(Fixture *fx, gconstpointer data)
{
	listen_and_tell(fx);
	start(fx);
	sql(fx, "UPDATE download_client SET state = 'ok'");
	sql(fx, "INSERT INTO download (client_id, client_name, source, module, title_label, release_name, protocol, state,"
		" client_ref, client_path, problem, progress_at) SELECT id, name, 'file', 'movies', 'Lantern Bay (2025)',"
		" 'Lantern.Bay.2025.1080p', 'usenet', 'downloading', 'ref-1', '/elsewhere/lantern',"
		" 'Finished at the download client, but cannot be imported yet: nothing is at the mapped place on Attic (check"
		" the mapping).', now() FROM download_client");
	clock_at(fx, 11);
	read_and_tell(fx);
	assert_events(fx, "download.stuck", "attention.raised");
	assert_field(fx, "attention.raised", "download.stuck", "link", "/downloads");

	/* The disk goes away: whether the download is stuck is not known.  It is
	 * no longer there either, which no reading can tell meanwhile. */
	unplug_attic(fx);
	sql(fx, "DELETE FROM download");
	clock_at(fx, 40);
	read_and_tell(fx);
	read_and_tell(fx);
	assert_events(fx, "download.stuck", "attention.raised");
	assert_told_row(fx, "download.stuck", "on the board");

	/* Known again: gone, and ended after five minutes. */
	plug_attic(fx);
	read_and_tell(fx);
	assert_told_row(fx, "download.stuck", "gone");
	clock_at(fx, 47);
	read_and_tell(fx);
	assert_events(fx, "download.stuck", "attention.raised attention.ended");
	{
		g_autofree gchar *name = text_of(fx, "SELECT name FROM download_client");
		g_autofree gchar *want = g_strdup_printf("Axis counts no finished download at the download client %s as stuck"
			" now.", name);

		assert_field(fx, "attention.ended", "download.stuck", "reason", want);
		assert_field(fx, "attention.ended", "download.stuck", "reason_stands_alone", "true");
	}
}

/* Spec (attention): Nobody listens. */
static void
test_told_nobody_listens(Fixture *fx, gconstpointer data)
{
	axis_web_attention_set_telling(fx->web, TRUE);
	start(fx);
	unplug_attic(fx);
	clock_at(fx, 11);
	read_and_tell(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM plugin_event"), ==, 0);
	assert_told_row(fx, "volume.offline", "on the board");

	/* A plugin that listens from now on hears nothing of it: it was told. */
	sql(fx, "INSERT INTO plugin (id) VALUES ('listener')");
	sql(fx, "INSERT INTO plugin_subscription (event, plugin_id) VALUES ('attention.raised', 'listener')");
	clock_at(fx, 12);
	read_and_tell(fx);
	read_and_tell(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM plugin_event"), ==, 0);
	plug_attic(fx);
}

/* Spec (attention): What was told is not shown. */
static void
test_told_not_shown(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *page = NULL;
	g_autofree gchar *bell = NULL;

	attic_told(fx);
	plug_attic(fx);
	read_and_tell(fx);
	page = page_of(fx, fx->admin);
	assert_contains(page, "Nothing needs attention.");
	bell = bell_of(fx, fx->admin);
	assert_contains(bell, "Nothing needs attention");
	assert_told_row(fx, "volume.offline", "gone");
	assert_events(fx, "volume.offline", "attention.raised");
}

/*
 * A second daemon on the same database: a new board, with new objects for the
 * sources whose state is in memory (the disks' "checked since the start", the
 * outbound interface's outage, a details provider's refusal).  The first is
 * stopped first.  Its readings' clock was moved to pass a wait; what it told
 * is set back to before the second start, as the real clock would have it.
 */
typedef struct
{
	AxisWebSettings    *web_settings;
	AxisWebStorage     *storage_ui;
	AxisMeta           *meta;
	AxisWebMeta        *meta_ui;
	AxisModuleRegistry *registry;
	HtmxServer         *server;
	AxisWebAuth        *auth;
	AxisWeb            *web;
	gchar              *admin;
	guint16             port;
} Again;

/* The second daemon's board as it is and told, as read_and_tell() reads the
 * first's: three readings, one after the other. */
static void
read_again(Again *again)
{
	guint round;

	for (round = 0; round < 3; round++) {
		guint before = axis_web_attention_get_readings(again->web);
		gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;

		axis_web_attention_changed(again->web);
		while (axis_web_attention_get_readings(again->web) == before) {
			g_assert_cmpint(g_get_monotonic_time(), <, deadline);
			g_main_context_iteration(NULL, TRUE);
		}
	}
}

/* The second daemon's readings' clock at @minutes from now: from its start
 * when called before it. */
static void
clock_again(
	Again *again,
	gint   minutes
){
	AxisAttentionTuning tuning;

	memset(&tuning, 0, sizeof(tuning));
	tuning.min_gap_ms = 20;
	tuning.period_ms = 3600 * 1000;
	tuning.deadline_ms = 10000;
	tuning.clock_offset_us = minutes * MINUTES;
	axis_web_attention_set_tuning(again->web, &tuning);
}

static void
start_again(
	Fixture *fx,
	Again   *again
){
	g_autoptr(GError) error = NULL;
	AxisMetaTuning meta_tuning;

	axis_web_stop(fx->web);
	sql(fx, "UPDATE attention_told SET told_at = least(told_at, now() - interval '1 minute')");

	memset(again, 0, sizeof(*again));
	again->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	again->storage_ui = axis_web_storage_new(fx->t->storage, NULL);
	again->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	g_assert_true(axis_meta_add_provider(again->meta, &fx->fa->info, &error));
	g_assert_true(axis_meta_add_provider(again->meta, axis_test_tvdb_info(fx->tvdb), &error));
	g_assert_no_error(error);
	memset(&meta_tuning, 0, sizeof(meta_tuning));
	meta_tuning.request_timeout_ms = 3000;
	meta_tuning.background_ms = 8000;
	axis_meta_set_tuning(again->meta, &meta_tuning);
	again->meta_ui = axis_web_meta_new(again->meta);
	again->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(again->registry, axis_web_settings_get_module(), again->web_settings,
		&error));
	g_assert_true(axis_module_registry_register(again->registry, axis_web_storage_get_module(), again->storage_ui,
		&error));
	g_assert_true(axis_module_registry_register(again->registry, axis_web_meta_get_module(again->meta_ui),
		again->meta_ui, &error));
	g_assert_no_error(error);

	again->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(again->server, "127.0.0.1", 0, &error));
	again->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	again->web = axis_web_new(again->server, again->registry, again->auth);
	g_assert_true(htmx_server_start(again->server, &error));
	g_assert_no_error(error);
	again->admin = axis_web_auth_open_test_session(again->auth, "root", AXIS_USER_ROLE_ADMIN);
	again->port = axis_test_web_port(again->server);
	clock_again(again, 0);
	axis_web_attention_set_telling(again->web, TRUE);
	axis_web_attention_start(again->web, fx->t->pool);
	read_again(again);
}

static gchar *
page_again(
	Fixture *fx,
	Again   *again
){
	AxisTestReply reply = axis_test_web_request(fx->session, again->port, "GET", "/attention", again->admin, NULL,
		NULL);
	gchar *body;

	g_assert_cmpuint(reply.status, ==, 200);
	body = g_strdup(reply.body);
	axis_test_reply_clear(&reply);
	return body;
}

static void
stop_again(Again *again)
{
	htmx_server_stop(again->server);
	axis_web_stop(again->web);
	axis_web_meta_stop(again->meta_ui);
	axis_web_storage_stop(again->storage_ui);
	axis_web_settings_stop(again->web_settings);
	axis_meta_stop(again->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(again->web);
	axis_web_auth_free(again->auth);
	g_object_unref(again->server);
	axis_module_registry_free(again->registry);
	axis_web_storage_free(again->storage_ui);
	axis_web_meta_free(again->meta_ui);
	axis_meta_unref(again->meta);
	axis_web_settings_free(again->web_settings);
	g_free(again->admin);
}

/* Spec (attention): Still offline after a restart. */
static void
test_told_restart_still_offline(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *page = NULL;
	Again again;

	attic_told(fx);
	start_again(fx, &again);
	/* Not checked by this daemon yet: not known. */
	clock_again(&again, 30);
	read_again(&again);
	read_again(&again);
	assert_told_row(fx, "volume.offline", "on the board");

	/* Its first check finds it offline still. */
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	read_again(&again);
	read_again(&again);
	page = page_again(fx, &again);
	assert_contains(page, "<bdi>Attic</bdi>");
	clock_again(&again, 90);
	read_again(&again);
	assert_events(fx, "volume.offline", "attention.raised");
	assert_told_row(fx, "volume.offline", "on the board");
	stop_again(&again);
	plug_attic(fx);
}

/* Spec (attention): Ended while Axis was stopped. */
static void
test_told_ended_while_stopped(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	Again again;

	attic_told(fx);
	axis_web_stop(fx->web);
	/* Back while no daemon runs. */
	axis_test_library_plug(fx->t, fx->disk, "attic-away");
	start_again(fx, &again);
	/* Its first check. */
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	read_again(&again);
	assert_told_row(fx, "volume.offline", "gone");

	/* Gone for longer than the quiet time, but within the hour after the
	 * start: nothing. */
	clock_again(&again, 30);
	read_again(&again);
	read_again(&again);
	clock_again(&again, 58);
	read_again(&again);
	read_again(&again);
	assert_events(fx, "volume.offline", "attention.raised");

	/* An hour after the start. */
	clock_again(&again, 61);
	read_again(&again);
	read_again(&again);
	assert_events(fx, "volume.offline", "attention.raised attention.ended");
	stop_again(&again);
}

/* Spec (attention): A wait that begins again, with the outbound interface,
 * whose outage is known in memory only. */
static void
test_told_wait_begins_again(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *early = NULL;
	g_autofree gchar *late = NULL;
	AxisOutboundTarget target;
	Again again;

	axis_test_log_allow(G_LOG_LEVEL_WARNING, "outbound connections: *");
	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "outbound connections: *");
	listen_and_tell(fx);
	start(fx);
	g_assert_true(axis_outbound_target_parse("axis-absent0", &target, NULL));
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	clock_at(fx, 11);
	read_and_tell(fx);
	assert_events(fx, "outbound.down", "attention.raised");
	assert_field(fx, "attention.raised", "outbound.down", "link", "/admin/network");

	/* Restarted: its outage is counted from the start again. */
	axis_web_stop(fx->web);
	axis_outbound_configure(&target, AXIS_OUTBOUND_SCOPE_INTERNET);
	start_again(fx, &again);
	early = page_again(fx, &again);
	assert_lacks(early, "outbound interface has not been up");
	assert_told_row(fx, "outbound.down", "gone");
	clock_again(&again, 7);
	read_again(&again);
	read_again(&again);
	assert_events(fx, "outbound.down", "attention.raised");

	/* After its 10 minutes it is under Needs attention again; nothing was
	 * told. */
	clock_again(&again, 11);
	read_again(&again);
	read_again(&again);
	late = page_again(fx, &again);
	assert_contains(late, "The outbound interface has not been up for 11 minutes");
	assert_told_row(fx, "outbound.down", "on the board");
	clock_again(&again, 90);
	read_again(&again);
	read_again(&again);
	assert_events(fx, "outbound.down", "attention.raised");
	axis_outbound_configure(NULL, AXIS_OUTBOUND_SCOPE_INTERNET);
	stop_again(&again);
}

/* Spec (attention): A refused key across a restart.  (TheTVDB's stand-in:
 * the details provider here whose key can be refused.) */
static void
test_told_refused_key_restart(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *csrf = NULL;
	g_autofree gchar *summary = NULL;
	g_autofree gchar *page = NULL;
	const gchar *extra[3];
	AxisTestReply opened;
	AxisTestReply reply;
	Again again;

	listen_and_tell(fx);
	start(fx);
	axis_test_tvdb_refuse(fx->tvdb, TRUE);
	g_assert_true(axis_settings_set(fx->settings, AXIS_META_TVDB_SETTING_KEY, AXIS_TEST_TVDB_KEY, &error));
	g_assert_no_error(error);
	opened = get_as(fx, fx->admin, "/metadata");
	csrf = axis_test_web_csrf_token(opened.body);
	axis_test_reply_clear(&opened);
	extra[0] = "X-CSRF-Token";
	extra[1] = csrf;
	extra[2] = NULL;
	reply = axis_test_web_request(fx->session, fx->port, "POST", "/metadata/test-key", fx->admin, extra,
		"provider=tvdb");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	read_and_tell(fx);
	assert_events(fx, "meta.refused", "attention.raised");
	assert_field(fx, "attention.raised", "meta.refused", "subject", "tvdb");

	/* Restarted, and nothing asks TheTVDB for an hour and a half: whether
	 * it refuses the key is not known. */
	start_again(fx, &again);
	clock_again(&again, 90);
	read_again(&again);
	read_again(&again);
	assert_told_row(fx, "meta.refused", "on the board");
	assert_events(fx, "meta.refused", "attention.raised");

	/* It refuses the key again: the notice is shown again, and nothing is
	 * told. */
	g_assert_false(axis_meta_test_key(again.meta, "tvdb", NULL, &summary, &error));
	g_clear_error(&error);
	read_again(&again);
	read_again(&again);
	page = page_again(fx, &again);
	assert_contains(page, "TheTVDB refused the key Axis has");
	assert_events(fx, "meta.refused", "attention.raised");
	assert_told_row(fx, "meta.refused", "on the board");
	stop_again(&again);
}

/* Spec (attention): Plugins off: the board is never told to tell. */
static void
test_told_plugins_off(Fixture *fx, gconstpointer data)
{
	sql(fx, "INSERT INTO plugin (id) VALUES ('listener')");
	sql(fx, "INSERT INTO plugin_subscription (event, plugin_id) VALUES ('attention.raised', 'listener')");
	start(fx);
	unplug_attic(fx);
	clock_at(fx, 11);
	read_and_tell(fx);
	read_and_tell(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_told"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM plugin_event"), ==, 0);
	plug_attic(fx);
}

/* Spec (attention): The lock lost.  main.c turns the telling off when the
 * daemon loses its lock, and on when it holds it again; here the board's
 * side of it. */
static void
test_told_telling_off(Fixture *fx, gconstpointer data)
{
	listen_and_tell(fx);
	start(fx);
	axis_web_attention_set_telling(fx->web, FALSE);
	unplug_attic(fx);
	clock_at(fx, 11);
	read_and_tell(fx);
	read_and_tell(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM attention_told"), ==, 0);
	assert_events(fx, "volume.offline", "");

	/* Held again: what stands is told, once. */
	axis_web_attention_set_telling(fx->web, TRUE);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised");
	read_and_tell(fx);
	read_and_tell(fx);
	assert_events(fx, "volume.offline", "attention.raised");
	plug_attic(fx);
}

/* ── Why an ended notice ended (ended-notice-says-why) ──────────── */

/* The reason of the ended notice of @notice about @subject. */
static gchar *
reason_of(
	Fixture     *fx,
	const gchar *notice,
	gint64       subject
){
	return text_of(fx, "SELECT fields->>'reason' FROM plugin_event WHERE event = 'attention.ended' AND fields->>'notice'"
		" = '%s' AND fields->>'subject' = '%" G_GINT64_FORMAT "'", notice, subject);
}

/* Spec (attention): An ended notice says why / Back again, and Deleted.
 * Two indexers' notices end together: one indexer answers again, the other
 * was deleted, and each says so. */
static void
test_told_reason_back_and_deleted(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *gull_reason = NULL;
	g_autofree gchar *tern_reason = NULL;
	gint64 gull;
	gint64 tern;

	listen_and_tell(fx);
	start(fx);
	gull = add_indexer(fx, "Gull", "refused", 5, 1);
	tern = add_indexer(fx, "Tern", "refused", 5, 1);
	(void)add_indexer(fx, "Wren", "ok", 0, 0);
	read_and_tell(fx);
	assert_events(fx, "indexer.failing", "attention.raised attention.raised");

	g_assert_true(axis_indexers_delete_source(fx->indexers, gull, &error));
	g_assert_no_error(error);
	sql(fx, "UPDATE indexer_source SET state = 'ok', " NOT_WORKING_SINCE " = NULL WHERE id = %" G_GINT64_FORMAT, tern);
	read_and_tell(fx);
	assert_events(fx, "indexer.failing", "attention.raised attention.raised");
	clock_at(fx, 6);
	read_and_tell(fx);
	assert_events(fx, "indexer.failing", "attention.raised attention.raised attention.ended attention.ended");
	gull_reason = reason_of(fx, "indexer.failing", gull);
	tern_reason = reason_of(fx, "indexer.failing", tern);
	/* Gull by the name its notice was told with; Tern's after the five
	 * minutes it was not working, less a reading. */
	g_assert_cmpstr(gull_reason, ==, "The indexer Gull was deleted.");
	g_assert_cmpstr(tern_reason, ==, "The indexer Tern works again, after 4 minutes down.");
}

/* Whether the reason of the ended notice of @notice about @subject stands
 * alone. */
static gchar *
alone_of(
	Fixture     *fx,
	const gchar *notice,
	const gchar *subject
){
	return text_of(fx, "SELECT fields->>'reason_stands_alone' FROM plugin_event WHERE event = 'attention.ended' AND"
		" fields->>'notice' = '%s' AND fields->>'subject' = '%s'", notice, subject);
}

/* A notice told by the board's earlier run (@since: seconds before now
 * that its problem began, or NULL), found gone six minutes ago. */
static void
told_gone(
	Fixture     *fx,
	const gchar *kind,
	const gchar *subject,
	const gchar *name,
	const gchar *since
){
	sql(fx, "INSERT INTO attention_told (kind, subject, severity, count, text, name, link, since, told_at, gone_since)"
		" VALUES ('%s', '%s', 3, 1, 'It was so.', %s, '/attention', %s, now(), now() - interval '6 minutes')", kind,
		subject, name, since);
}

/* The rows written behind the board's back are told at its next reading:
 * telling is turned on again, which makes it tell. */
static void
tell_again(Fixture *fx)
{
	axis_web_attention_set_telling(fx->web, FALSE);
	axis_web_attention_set_telling(fx->web, TRUE);
	read_and_tell(fx);
}

/* Spec (attention): An ended notice's reason names what it was about.  How
 * long the problem lasted comes from when the notice says it began and the
 * reading that found it gone, less a reading, and is left out when the
 * notice says nothing of when it began; a thing that is gone is named by the
 * name its notice was told with, and a reason that cannot name it does not
 * stand alone, nor does the fallback. */
static void
test_told_reason_named(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *subject = g_strdup_printf("%" G_GINT64_FORMAT, fx->volume_id);
	g_autofree gchar *since = NULL;
	g_autofree gchar *got = NULL;

	g_autoptr(GError) error = NULL;

	listen_and_tell(fx);
	start(fx);
	/* Checked by this daemon: its notices are known. */
	g_assert_true(axis_storage_check_all(fx->t->storage, NULL, &error));
	g_assert_no_error(error);
	read_board(fx);
	/* Away for 31 minutes, gone six minutes ago: 25 minutes, less a reading. */
	since = text_of(fx, "SELECT floor(extract(epoch FROM now() - interval '31 minutes'))::bigint");
	told_gone(fx, "volume.offline", subject, "'Attic'", since);
	told_gone(fx, "volume.offline", "999998", "'Cellar'", "NULL");
	told_gone(fx, "volume.offline", "999999", "NULL", "NULL");
	told_gone(fx, "podcast.stalled", "", "'Example'", "NULL");
	tell_again(fx);
	got = reason_of(fx, "volume.offline", fx->volume_id);
	g_assert_cmpstr(got, ==, "The disk Attic is online again, after 24 minutes offline.");
	g_clear_pointer(&got, g_free);
	got = alone_of(fx, "volume.offline", subject);
	g_assert_cmpstr(got, ==, "true");
	g_clear_pointer(&got, g_free);
	got = reason_of(fx, "volume.offline", 999998);
	g_assert_cmpstr(got, ==, "The disk Cellar was removed from Axis.");
	g_clear_pointer(&got, g_free);
	got = alone_of(fx, "volume.offline", "999998");
	g_assert_cmpstr(got, ==, "true");
	g_clear_pointer(&got, g_free);
	got = reason_of(fx, "volume.offline", 999999);
	g_assert_cmpstr(got, ==, "The disk was removed from Axis.");
	g_clear_pointer(&got, g_free);
	got = alone_of(fx, "volume.offline", "999999");
	g_assert_cmpstr(got, ==, "false");
	g_clear_pointer(&got, g_free);
	got = alone_of(fx, "podcast.stalled", "");
	g_assert_cmpstr(got, ==, "false");
	g_clear_pointer(&got, g_free);
	got = text_of(fx, "SELECT fields->>'reason' FROM plugin_event WHERE event = 'attention.ended' AND"
		" fields->>'notice' = 'podcast.stalled'");
	g_assert_cmpstr(got, ==, AXIS_ATTENTION_REASON_FALLBACK);
	g_clear_pointer(&got, g_free);

	/* The same disk, with no word of when its problem began. */
	told_gone(fx, "volume.offline", subject, "'Attic'", "NULL");
	tell_again(fx);
	got = text_of(fx, "SELECT fields->>'reason' FROM plugin_event WHERE event = 'attention.ended' AND"
		" fields->>'subject' = '%s' ORDER BY id DESC LIMIT 1", subject);
	g_assert_cmpstr(got, ==, "The disk Attic is online again.");
}

/* Spec (attention): An ended notice says why / Switched off.  The series'
 * notice ends because the TV module was switched off, and says that, not
 * that the series are fine. */
static void
test_told_reason_module_off(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 title;
	gint64 series;

	listen_and_tell(fx);
	start(fx);
	title = qi(fx, "INSERT INTO meta_title (kind, title, year, status, provider, provider_id) VALUES"
		" ('series', 'The Morning Tide Report', 2019, 'ended', 'fixture', 's1') RETURNING id");
	series = qi(fx, "INSERT INTO series (title_id, quality_profile_id) VALUES (%" G_GINT64_FORMAT ","
		" (SELECT id FROM quality_profile WHERE slug = 'balanced')) RETURNING id", title);
	sql(fx, "INSERT INTO series_season (series_id, number, monitored) VALUES (%" G_GINT64_FORMAT ", 1, true)", series);
	sql(fx, "INSERT INTO series_episode (series_id, season_number, number, title, air_date, monitored) VALUES"
		" (%" G_GINT64_FORMAT ", 1, 1, 'Low Water', DATE '2019-03-04', true)", series);
	clock_at(fx, 6);
	axis_web_attention_job_ended(fx->web, "tv.search");
	read_and_tell(fx);
	assert_events(fx, "tv.attention", "attention.raised");

	g_assert_true(axis_module_registry_set_enabled(fx->registry, "tv", FALSE, &error));
	g_assert_no_error(error);
	read_and_tell(fx);
	clock_at(fx, 12);
	read_and_tell(fx);
	assert_events(fx, "tv.attention", "attention.raised attention.ended");
	assert_field(fx, "attention.ended", "tv.attention", "reason",
		"Axis no longer counts the series that need attention" AXIS_ATTENTION_REASON_OFF);
	assert_field(fx, "attention.ended", "tv.attention", "reason_stands_alone", "true");
}

/* Every probe of the catalogue of kinds is a statement the database runs,
 * and reads a name and a state, of a thing that is there or not. */
static void
test_told_reason_probes(Fixture *fx, gconstpointer data)
{
	const AxisAttentionKind *kinds;
	guint probes = 0;
	guint n;
	guint i;

	kinds = axis_attention_kinds(&n);
	for (i = 0; i < n; i++) {
		static const gchar *const keys[] = { "1", "999999" };
		guint k;

		if (kinds[i].probe == NULL)
			continue;
		probes++;
		for (k = 0; k < G_N_ELEMENTS(keys); k++) {
			g_autoptr(AxisDbResult) result = NULL;
			g_autoptr(GError) error = NULL;
			const gchar *params[2];

			params[0] = strcmp(kinds[i].kind, "worker.silent") == 0 ? "attic-gpu" : keys[k];
			params[1] = "1964994600";
			if (!axis_db_pool_exec(fx->t->pool, kinds[i].probe, strstr(kinds[i].probe, "$2") != NULL ? 2 : 1, params,
			        &result, &error))
				g_error("the probe of %s does not run: %s", kinds[i].kind, error->message);
			g_assert_cmpint(axis_db_result_get_n_columns(result), ==, 2);
			g_assert_cmpint(axis_db_result_get_n_rows(result), <=, 1);
		}
	}
	g_assert_cmpuint(probes, >=, 10);

	/* A worker's, by its name, against the second its notice was told: heard
	 * from just now, heard from after it was told, still silent, silent for
	 * more than a day, and paused. */
	{
		static const struct
		{
			const gchar *seen;
			const gchar *paused;
			const gchar *want;
		} workers[] = {
			{ "now() - interval '20 seconds'", "NULL, NULL, NULL", "heard" },
			{ "now() - interval '5 minutes'", "NULL, NULL, NULL", "back" },
			{ "now() - interval '40 minutes'", "NULL, NULL, NULL", "other" },
			{ "now() - interval '2 days'", "NULL, NULL, NULL", "quiet" },
			{ "now() - interval '5 minutes'", "now(), 1, 'The encoder crashed.'", "paused" }
		};
		g_autofree gchar *told = text_of(fx, "SELECT floor(extract(epoch FROM now() - interval '20 minutes'))::bigint");
		guint w;

		for (w = 0; w < G_N_ELEMENTS(workers); w++) {
			g_autoptr(AxisDbResult) result = NULL;
			g_autoptr(GError) error = NULL;
			const gchar *params[2] = { "attic-gpu", told };

			sql(fx, "DELETE FROM worker WHERE name = 'attic-gpu'");
			sql(fx, "INSERT INTO worker (name, token_hash, last_seen_at, paused_at, paused_job, paused_reason)"
				" VALUES ('attic-gpu', md5('attic-gpu') || md5('attic-gpu'), %s, %s)",
				workers[w].seen, workers[w].paused);
			g_assert_true(axis_db_pool_exec(fx->t->pool, axis_attention_kind_find("worker.silent")->probe, 2, params,
				&result, &error));
			g_assert_no_error(error);
			g_assert_cmpstr(axis_db_result_get_text(result, 0, 0), ==, "attic-gpu");
			g_assert_cmpstr(axis_db_result_get_text(result, 0, 1), ==, workers[w].want);
		}
	}
}

/* A board that does not change runs no statement of telling. */
static void
test_told_cost(Fixture *fx, gconstpointer data)
{
	gboolean told = FALSE;
	guint i;

	listen_and_tell(fx);
	start(fx);
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 7);
	read_and_tell(fx);
	read_and_tell(fx);
	assert_events(fx, "test.thing", "attention.raised");

	watch_statements(fx->t->pool);
	for (i = 0; i < 10; i++) {
		guint before = axis_web_attention_get_readings(fx->web);

		axis_web_attention_changed(fx->web);
		pump_until_reading(fx, before);
	}
	axis_db_pool_set_statement_observer(fx->t->pool, NULL, NULL);
	g_mutex_lock(&watch_lock);
	for (i = 0; i < watch_seen->len; i++) {
		if (strstr(g_ptr_array_index(watch_seen, i), "attention_tell") != NULL)
			g_error("a board that did not change told: %.300s", (const gchar *)g_ptr_array_index(watch_seen, i));
	}
	g_clear_pointer(&watch_seen, g_ptr_array_unref);
	g_mutex_unlock(&watch_lock);

	/* And one that changes does (what the observer sees). */
	watch_statements(fx->t->pool);
	set_fake(fx, 4, AXIS_ATTENTION_WAITING, 8);
	read_and_tell(fx);
	axis_db_pool_set_statement_observer(fx->t->pool, NULL, NULL);
	g_mutex_lock(&watch_lock);
	for (i = 0; i < watch_seen->len; i++)
		told = told || strstr(g_ptr_array_index(watch_seen, i), "attention_tell") != NULL;
	g_clear_pointer(&watch_seen, g_ptr_array_unref);
	g_mutex_unlock(&watch_lock);
	g_assert_true(told);
}

/*
 * A change made while a reading is in flight: that reading found the board
 * as it was, the next one finds the change, and the one after tells it.
 * read_and_tell() waits for all three (read_board() alone would end before
 * the change is told).  The reading in flight is held in the test's own
 * source after it read its number.
 */
static void
test_told_reading_in_flight(Fixture *fx, gconstpointer data)
{
	gint64 deadline = g_get_monotonic_time() + 20 * G_USEC_PER_SEC;
	guint before;

	listen_and_tell(fx);
	start(fx);
	g_atomic_int_set(&fx->fake.hold, 1);
	before = axis_web_attention_get_readings(fx->web);
	axis_web_attention_changed(fx->web);
	while (g_atomic_int_get(&fx->fake.holding) == 0) {
		g_assert_cmpint(g_get_monotonic_time(), <, deadline);
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
	set_fake(fx, 3, AXIS_ATTENTION_WAITING, 7);
	g_atomic_int_set(&fx->fake.hold, 0);
	read_and_tell(fx);
	g_assert_cmpuint(axis_web_attention_get_readings(fx->web), ==, before + 3);
	assert_events(fx, "test.thing", "attention.raised");
	assert_field(fx, "attention.raised", "test.thing", "count", "3");
}

/* ── Words ──────────────────────────────────────────────────────── */

static void
test_duration(void)
{
	static const struct
	{
		gint64       minutes;
		const gchar *words;
	} cases[] = {
		{ 0, "less than a minute" }, { 1, "1 minute" }, { 25, "25 minutes" }, { 119, "119 minutes" },
		{ 120, "2 hours" }, { 47 * 60, "47 hours" }, { 48 * 60, "2 days" }, { 40 * 24 * 60, "40 days" }
	};
	guint i;

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *words = axis_attention_duration(cases[i].minutes * MINUTES);

		g_assert_cmpstr(words, ==, cases[i].words);
	}
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
#define ADD(path, func) AXIS_TEST_ADD_DB_CASE(path, Fixture, NULL, func)

	g_test_add_func("/web-attention/duration", test_duration);
	ADD("/web-attention/nothing-waits", test_nothing_waits);
	ADD("/web-attention/not-started", test_not_started);
	ADD("/web-attention/source/disk-offline", test_disk_offline);
	ADD("/web-attention/source/imports", test_imports);
	ADD("/web-attention/source/download-client", test_download_client);
	ADD("/web-attention/source/indexers", test_indexers);
	ADD("/web-attention/source/movies", test_movies);
	ADD("/web-attention/source/series", test_series);
	ADD("/web-attention/source/migration", test_migration);
	ADD("/web-attention/source/provider-refused", test_provider_refused);
	ADD("/web-attention/levels-and-count", test_levels_and_count);
	ADD("/web-attention/dismiss", test_dismiss);
	ADD("/web-attention/dismiss/refusals", test_dismiss_refusals);
	ADD("/web-attention/dismiss/kept", test_dismissals_are_kept);
	ADD("/web-attention/ordinary-user", test_ordinary_user);
	ADD("/web-attention/cost/page-views", test_page_views_cost_nothing);
	ADD("/web-attention/cost/burst", test_burst_is_one_reading);
	ADD("/web-attention/cost/failing-source", test_failing_source);
	ADD("/web-attention/stop/while-blocked", test_stop_while_blocked);
	ADD("/web-attention/live", test_live);
	ADD("/web-attention/review/titles-counted-seldom", test_titles_are_counted_seldom);
	ADD("/web-attention/person/titles-at-once", test_titles_follow_a_person);
	ADD("/web-attention/person/series-count-begins-again", test_series_count_begins_again);
	ADD("/web-attention/person/wanted-unmonitor-movies", test_wanted_unmonitor_movies);
	ADD("/web-attention/person/wanted-unmonitor-series", test_wanted_unmonitor_series);
	ADD("/web-attention/person/wanted-series-search", test_wanted_series_search);
	ADD("/web-attention/person/wanted-select-all", test_wanted_select_all);
	AXIS_TEST_ADD_DB_CASE("/web-attention/review/disk-not-checked-yet", Fixture, OFFLINE_BEFORE_START,
		test_disk_not_checked_yet);
	ADD("/web-attention/review/reason-changes", test_reason_changes_keep_the_clock);
	ADD("/web-attention/review/dismissal-ends", test_dismissal_ends_with_its_notice);
	ADD("/web-attention/review/topic", test_topic_is_administrators);
	ADD("/web-attention/review/switched-on-again", test_switched_on_again);
	ADD("/web-attention/n2/dashboard-card", test_dashboard_card);
	ADD("/web-attention/n2/low-space", test_low_space);
	ADD("/web-attention/n2/imports-read-only", test_imports_read_only);
	ADD("/web-attention/n2/downloads-stuck", test_downloads_stuck);
	ADD("/web-attention/n2/indexer-held", test_indexer_held);
	ADD("/web-attention/n2review/indexer-held-past-its-hour", test_indexer_held_past_its_hour);
	ADD("/web-attention/recheck/indexer-asked-again", test_indexer_asked_again);
	ADD("/web-attention/n2review/not-known-keeps", test_not_known_keeps);
	AXIS_TEST_ADD_DB_CASE("/web-attention/n2review/dismissed-disk-across-a-start", Fixture, OFFLINE_BEFORE_START,
		test_dismissed_disk_across_a_start);
	ADD("/web-attention/n2review/series-first-count", test_series_first_count_keeps_dismissals);
	ADD("/web-attention/n2review/low-space-while-away", test_low_space_while_away);
	ADD("/web-attention/n2/series-held", test_series_held);
	ADD("/web-attention/n2/jobs-and-duplicates", test_jobs_and_duplicates);
	ADD("/web-attention/n2/series-count-at-scale", test_series_count_at_scale);
	ADD("/web-attention/n3/indexer-keys", test_indexer_keys);
	ADD("/web-attention/n3/provider-key-missing", test_provider_key_missing);
	ADD("/web-attention/n3/hand-grabs-failed", test_hand_grabs_failed);
	ADD("/web-attention/n3/hand-grabs-fake", test_hand_grabs_fake);
	ADD("/web-attention/n3/outbound-interface", test_outbound_interface);
	ADD("/web-attention/sandbox", test_sandbox_notices);
	ADD("/web-attention/n3/proxy-to-trust", test_proxy_to_trust);
	ADD("/web-attention/told/raised-once", test_told_raised_once);
	ADD("/web-attention/told/more-of-them", test_told_more_of_them);
	ADD("/web-attention/told/level-rises", test_told_level_rises);
	ADD("/web-attention/told/ended-after-quiet", test_told_ended_after_quiet);
	ADD("/web-attention/told/back-within-quiet", test_told_back_within_quiet);
	ADD("/web-attention/told/dismissed", test_told_dismissed);
	ADD("/web-attention/told/source-cannot-be-read", test_told_source_cannot_be_read);
	ADD("/web-attention/told/not-known", test_told_not_known);
	ADD("/web-attention/told/nobody-listens", test_told_nobody_listens);
	ADD("/web-attention/told/not-shown", test_told_not_shown);
	ADD("/web-attention/told/restart-still-offline", test_told_restart_still_offline);
	ADD("/web-attention/told/ended-while-stopped", test_told_ended_while_stopped);
	ADD("/web-attention/told/wait-begins-again", test_told_wait_begins_again);
	ADD("/web-attention/told/refused-key-restart", test_told_refused_key_restart);
	ADD("/web-attention/told/reading-in-flight", test_told_reading_in_flight);
	ADD("/web-attention/told/plugins-off", test_told_plugins_off);
	ADD("/web-attention/told/telling-off", test_told_telling_off);
	ADD("/web-attention/told/cost", test_told_cost);
	ADD("/web-attention/told/reason-back-and-deleted", test_told_reason_back_and_deleted);
	ADD("/web-attention/told/reason-module-off", test_told_reason_module_off);
	ADD("/web-attention/told/reason-named", test_told_reason_named);
	ADD("/web-attention/told/reason-probes", test_told_reason_probes);

	return g_test_run();
}
