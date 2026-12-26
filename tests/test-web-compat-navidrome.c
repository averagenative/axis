/*
 * test-web-compat-navidrome.c - the Media servers page of the setup guide with
 * a Navidrome: its form, where its credential is got, the libraries mapped to
 * Music folders, "Test the connection" against a credential that Navidrome
 * refuses, and the credential in no page
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * The same shell as test-web-compat-jellyfin.c, with the stand-in of
 * axis-test-navidrome.h.  Tasks 5.14 and 5.15, each with an API key and
 * with a user name and a password (the cases ending in -password):
 *
 *   /web/compat/navidrome-form      the form; a refused choice keeps the
 *                                   earlier one (review of PR 205, finding 5)
 *   /web/compat/navidrome-refused   testing the connection
 *   /web/compat/navidrome-not-admin a user who may not scan (finding 2)
 *   /web/compat/navidrome-notice    the notice of a Navidrome that fails waits
 *                                   from the first failure (finding 3)
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "axis-test-analysis.h"
#include "axis-test-navidrome.h"
#include "axis-test-compat.h"
#include "axis-test-db.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-savings.h"
#include "axis-test-storage.h"
#include "axis-test-web.h"
#include "core/axis-module.h"
#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "core/axis-module-state.h"
#include "library/axis-analysis.h"
#include "library/axis-library.h"
#include "probe/axis-probe.h"
#include "transcode/axis-estimator.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-analysis.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-browser.h"
#include "web/axis-web-compat.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-library.h"
#include "web/axis-web-probe.h"
#include "web/axis-web-savings.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-setup.h"
#include "web/axis-web-storage.h"

typedef struct
{
	AxisTestDb         *db;
	AxisDbPool         *pool;
	AxisSettings       *settings;
	AxisWebSettings    *web_settings;
	AxisStorage        *storage;
	AxisLibrary        *library;
	AxisProbe          *probe;
	AxisAnalysis       *analysis;
	AxisEstimator      *estimator;
	AxisCompat         *compat;
	AxisWebStorage     *storage_ui;
	AxisWebLibrary     *library_ui;
	AxisWebProbe       *probe_ui;
	AxisWebBrowser     *browser_ui;
	AxisWebAnalysis    *analysis_ui;
	AxisWebSavings     *savings_ui;
	AxisWebCompat      *compat_ui;
	AxisIndexers       *indexers;
	AxisDownloads      *downloads;
	AxisWebSetup       *setup_ui;
	AxisTestNavidrome  *nd;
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
	AxisTestSavings     s;
	AxisTestCompat      tc;
	gint                flags;
} Fixture;

#define F_PASSWORD 1	/* a user name and a password, not an API key */

#define SKIP_WITHOUT_DB(fx) do { if ((fx)->db == NULL) return; } while (0)

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	AxisLibraryTuning tuning;

	memset(fx, 0, sizeof(*fx));
	fx->flags = GPOINTER_TO_INT(data);
	axis_test_log_init();
	axis_test_log_reset();
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is offline at*");
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*does not match what is at*");
	axis_session_store_set_idle_seconds(30 * 24 * 3600);

	fx->dir = axis_test_storage_dir_new();
	fx->db = axis_test_db_new();
	if (fx->db == NULL)
		return;
	fx->pool = axis_test_jobs_pool(fx->db, 8);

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
	fx->analysis = axis_analysis_new(fx->pool, fx->settings);
	fx->estimator = axis_estimator_new(fx->pool, fx->storage, fx->settings);
	fx->compat = axis_compat_new(fx->pool, fx->storage, fx->settings, fx->estimator);
	fx->storage_ui = axis_web_storage_new(fx->storage, fx->hub);
	fx->library_ui = axis_web_library_new(fx->library, fx->storage);
	fx->probe_ui = axis_web_probe_new(fx->probe, fx->storage);
	fx->browser_ui = axis_web_browser_new(fx->library, fx->probe, fx->storage, fx->hub);
	fx->analysis_ui = axis_web_analysis_new(fx->analysis);
	fx->savings_ui = axis_web_savings_new(fx->estimator);
	fx->compat_ui = axis_web_compat_new(fx->compat);
	fx->indexers = axis_indexers_new(fx->pool, fx->settings);
	fx->downloads = axis_downloads_new(fx->pool, fx->storage, fx->settings);
	{
		AxisWebSetupLayers layers;

		memset(&layers, 0, sizeof(layers));
		layers.settings = fx->settings;
		layers.indexers = fx->indexers;
		layers.downloads = fx->downloads;
		layers.storage = fx->storage;
		layers.compat = fx->compat;
		fx->setup_ui = axis_web_setup_new(&layers);
	}
	axis_web_savings_set_compat(fx->savings_ui, fx->compat);
	axis_web_probe_set_estimator(fx->probe_ui, fx->estimator);
	axis_web_browser_set_estimator(fx->browser_ui, fx->estimator);

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(),
		fx->web_settings, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_storage_get_module(),
		fx->storage_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_library_get_module(),
		fx->library_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_probe_get_module(),
		fx->probe_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_browser_get_module(),
		fx->browser_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_analysis_get_module(),
		fx->analysis_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_savings_get_module(),
		fx->savings_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_compat_get_module(),
		fx->compat_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_setup_get_module(),
		fx->setup_ui, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_load(fx->settings, fx->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->pool, &error));
	g_assert_true(axis_storage_load(fx->storage, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);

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
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);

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
	axis_test_savings_build(&fx->view, &fx->s);

	/* The support functions of axis-test-compat.h work on this fixture too. */
	fx->tc.lib = &fx->view;
	fx->tc.s = fx->s;
	fx->tc.settings = fx->settings;
	fx->tc.estimator = fx->estimator;
	fx->tc.compat = fx->compat;
	/* The connection is saved through the Settings form, by each test. */
	fx->nd = axis_test_navidrome_new();
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	if (fx->db == NULL) {
		axis_test_storage_dir_free(fx->dir);
		axis_test_log_reset();
		return;
	}

	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_web_setup_stop(fx->setup_ui);
	axis_web_compat_stop(fx->compat_ui);
	axis_web_savings_stop(fx->savings_ui);
	axis_web_analysis_stop(fx->analysis_ui);
	axis_web_browser_stop(fx->browser_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_probe_stop(fx->probe_ui);
	axis_web_library_stop(fx->library_ui);
	axis_web_storage_stop(fx->storage_ui);
	axis_web_settings_stop(fx->web_settings);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	axis_web_hub_free(fx->hub);
	axis_web_setup_free(fx->setup_ui);
	axis_web_compat_free(fx->compat_ui);
	axis_web_savings_free(fx->savings_ui);
	axis_web_analysis_free(fx->analysis_ui);
	axis_web_browser_free(fx->browser_ui);
	axis_web_probe_free(fx->probe_ui);
	axis_web_library_free(fx->library_ui);
	axis_web_storage_free(fx->storage_ui);
	axis_web_settings_free(fx->web_settings);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_compat_unref(fx->compat);
	axis_estimator_unref(fx->estimator);
	axis_analysis_unref(fx->analysis);
	axis_probe_unref(fx->probe);
	axis_library_unref(fx->library);
	axis_storage_stop(fx->storage);
	axis_storage_unref(fx->storage);
	axis_settings_unref(fx->settings);
	axis_db_pool_free(fx->pool);
	axis_test_navidrome_free(fx->nd);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_test_db_free(fx->db);
	axis_test_savings_clear(&fx->s);
	axis_test_storage_dir_free(fx->dir);
	g_free(fx->view.media);
	g_free(fx->view.stash);
	g_free(fx->admin);
	g_free(fx->viewer);
	axis_test_log_reset();
}

/* ── Helpers ────────────────────────────────────────────────────── */

static AxisTestReply
get_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path
){
	return axis_test_web_request(fx->session, fx->port, "GET", path, cookie, NULL, NULL);
}

static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *path,
	const gchar *form
){
	AxisTestReply page = get_as(fx, cookie, "/savings");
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

/* Every link is a path made of characters that cannot break out of it. */
static void
assert_links_safe(const gchar *body)
{
	g_autoptr(GRegex) regex = g_regex_new("href=\"([^\"]*)\"", 0, 0, NULL);
	g_autoptr(GRegex) allowed = g_regex_new("^[/#A-Za-z0-9_.?=&;%:+~-]*$", 0, 0, NULL);
	g_autoptr(GMatchInfo) info = NULL;

	g_regex_match(regex, body, 0, &info);
	while (g_match_info_matches(info)) {
		g_autofree gchar *href = g_match_info_fetch(info, 1);

		if (!g_regex_match(allowed, href, 0, NULL))
			g_error("a link with something other than a path in it: %s", href);
		g_match_info_next(info, NULL);
	}
}

/* The secret given for this test: the key, or the password. */
static const gchar *
secret_of(Fixture *fx)
{
	return (fx->flags & F_PASSWORD) != 0 ? AXIS_TEST_NAVIDROME_PASSWORD : AXIS_TEST_NAVIDROME_KEY;
}

/* The connection, saved as a person does it, through the Settings form
 * (which writes an audit line of its own). */
static void
connect_through_the_form(Fixture *fx)
{
	g_autofree gchar *base = axis_test_navidrome_base(fx->nd);
	g_autofree gchar *address = g_uri_escape_string(base, NULL, FALSE);
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	if ((fx->flags & F_PASSWORD) != 0)
		form = g_strdup_printf(AXIS_COMPAT_NAVIDROME_ADDRESS "=%s&" AXIS_COMPAT_NAVIDROME_USER "="
			AXIS_TEST_NAVIDROME_USER "&" AXIS_COMPAT_NAVIDROME_TOKEN "=" AXIS_TEST_NAVIDROME_PASSWORD, address);
	else
		form = g_strdup_printf(AXIS_COMPAT_NAVIDROME_ADDRESS "=%s&" AXIS_COMPAT_NAVIDROME_TOKEN "="
			AXIS_TEST_NAVIDROME_KEY, address);
	reply = post_as(fx, fx->admin, "/admin/settings/" AXIS_COMPAT_MODULE_ID, form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_lacks(reply.body, secret_of(fx));
	axis_test_reply_clear(&reply);
	g_assert_true(axis_compat_is_configured_kind(fx->compat, AXIS_COMPAT_KIND_NAVIDROME));
	g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_MESSAGE, "audit: setting changed: key=" AXIS_COMPAT_NAVIDROME_TOKEN
		" *"), ==, 1);
}

/* @needle is in no table of the database (but for the one setting row that
 * holds the credential) and in no log line of any level, the audit lines
 * among them. */
static void
assert_kept_nowhere(
	Fixture     *fx,
	const gchar *needle
){
	g_autofree gchar *names = axis_test_db_query(fx->db, "SELECT string_agg(quote_ident(tablename), ',' ORDER BY "
		"tablename) FROM pg_tables WHERE schemaname = current_schema()");
	g_auto(GStrv) tables = g_strsplit(names != NULL ? names : "", ",", -1);
	g_autofree gchar *pattern = g_strconcat("*", needle, "*", NULL);
	g_autofree gchar *like = g_strdup_printf("to_jsonb(x)::text LIKE '%%%s%%'", needle);
	guint i;

	g_assert_cmpuint(g_strv_length(tables), >, 10);
	for (i = 0; tables[i] != NULL; i++) {
		g_autofree gchar *table = g_strconcat(tables[i], " x", NULL);
		g_autofree gchar *where = g_strcmp0(tables[i], "setting") == 0
			? g_strdup_printf("%s AND x.key <> '" AXIS_COMPAT_NAVIDROME_TOKEN "'", like) : g_strdup(like);

		if (axis_test_compat_count(&fx->tc, table, where) != 0)
			g_error("a secret is in the table %s", tables[i]);
	}
	if (axis_test_log_count((GLogLevelFlags)G_LOG_LEVEL_MASK, pattern) != 0)
		g_error("a secret is in a log line");
}

/* Every page that may show the credential, as an administrator: none shows
 * the key, the password, or a token made of the password; and none of them
 * is in a table, a log line, or a request line that Navidrome received (the
 * requests are forms here, so no token is in an address either). */
static void
assert_secret_in_no_page(Fixture *fx)
{
	static const gchar *const paths[] = {
		"/setup-guide", "/setup-guide/players", "/compat", "/compat/mapping", "/compat/rescans", "/admin/settings",
		"/admin/modules", "/attention", "/", NULL
	};
	g_autoptr(GPtrArray) needles = g_ptr_array_new_with_free_func(g_free);
	g_autofree gchar *lines = axis_test_navidrome_request_lines(fx->nd);
	g_autofree gchar *transcript = axis_test_plex_transcript(fx->nd->server);
	guint i;
	guint n;

	g_ptr_array_add(needles, g_strdup(AXIS_TEST_NAVIDROME_KEY));
	g_ptr_array_add(needles, g_strdup(AXIS_TEST_NAVIDROME_PASSWORD));
	g_mutex_lock(&fx->nd->lock);
	for (i = 0; i < fx->nd->salts->len; i++) {
		g_autofree gchar *joined = g_strconcat(AXIS_TEST_NAVIDROME_PASSWORD, g_ptr_array_index(fx->nd->salts, i), NULL);

		g_ptr_array_add(needles, g_compute_checksum_for_string(G_CHECKSUM_MD5, joined, -1));
	}
	g_mutex_unlock(&fx->nd->lock);
	if ((fx->flags & F_PASSWORD) != 0)
		g_assert_cmpuint(needles->len, >, 2);
	for (i = 0; paths[i] != NULL; i++) {
		AxisTestReply page = get_as(fx, fx->admin, paths[i]);

		g_assert_cmpuint(page.status, ==, 200);
		for (n = 0; n < needles->len; n++)
			assert_lacks(page.body, g_ptr_array_index(needles, n));
		axis_test_reply_clear(&page);
	}
	for (n = 0; n < needles->len; n++) {
		assert_kept_nowhere(fx, g_ptr_array_index(needles, n));
		assert_lacks(lines, g_ptr_array_index(needles, n));
	}
	assert_lacks(lines, "apiKey");
	assert_lacks(transcript, AXIS_TEST_NAVIDROME_PASSWORD);
}

/* ── Tests ──────────────────────────────────────────────────────── */

/* Spec: The form.  The Navidrome card says where its credential is got and
 * recommends a user made for Axis; its link goes to Navidrome's page; the
 * libraries of Navidrome are offered once read; a choice is kept, with where
 * Navidrome sees the folder; and the key is shown nowhere. */
static void
test_the_form(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *music = g_build_filename(fx->s.disk_a, "Music", NULL);
	g_autofree gchar *select = g_strdup_printf("name=\"root_id\" value=\"%" G_GINT64_FORMAT "\"", fx->s.music_a);
	AxisTestReply page;
	AxisTestReply reply;
	g_autofree gchar *form = NULL;

	SKIP_WITHOUT_DB(fx);
	connect_through_the_form(fx);
	page = get_as(fx, fx->admin, "/setup-guide/players");
	g_assert_cmpuint(page.status, ==, 200);
	assert_links_safe(page.body);
	assert_contains(page.body, "<h2>Navidrome</h2>");
	assert_contains(page.body, "Media server address (Navidrome)");
	assert_contains(page.body, "Media server user name (Navidrome)");
	assert_contains(page.body, "Media server API key or password (Navidrome)");
	/* Where the credential is got, and the user made for Axis. */
	assert_contains(page.body, "Make a user for Axis alone in Navidrome");
	assert_contains(page.body, "turn on its administrator switch");
	assert_contains(page.body, "href=\"https://www.navidrome.org/docs/\"");
	assert_contains(page.body, "rel=\"noreferrer noopener\"");
	assert_contains(page.body, "Where your Navidrome offers API keys");
	/* Which Navidrome, and when a key cannot be used. */
	assert_contains(page.body, "Axis needs Navidrome 0.59.0 or later");
	assert_contains(page.body, "never in an address, so a Navidrome that does not take requests as a form needs the "
		"user name and the password");
	assert_lacks(page.body, secret_of(fx));
	/* The libraries are not known until the connection is tested. */
	assert_contains(page.body, "Navidrome&#39;s libraries are not known yet");
	assert_lacks(page.body, "Podcasts of Sample");
	axis_test_reply_clear(&page);

	/* Test the connection: it reads the libraries and says what came back. */
	reply = post_as(fx, fx->admin, "/setup-guide/players/check", "server=navidrome");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Connected to Navidrome, with 2 music libraries, version 0.66.0 (test).");
	assert_lacks(reply.body, secret_of(fx));
	/* The form of the Music folder offers them. */
	assert_contains(reply.body, "Podcasts of Sample");
	assert_contains(reply.body, select);
	assert_contains(reply.body, "Save this folder&#39;s library");
	axis_test_reply_clear(&reply);

	/* A choice is kept, with where Navidrome sees the folder. */
	form = g_strdup_printf("root_id=%" G_GINT64_FORMAT "&library=1&server_path=%%2Fmusic", fx->s.music_a);
	reply = post_as(fx, fx->admin, "/setup-guide/players/navidrome", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "navidrome_root", "library_id = '1'"), ==, 1);
	{
		g_autofree gchar *where = g_strdup_printf("server_kind = 'navidrome' AND server_path = '/music' AND axis_path = '%s'",
			music);

		g_assert_cmpint(axis_test_compat_count(&fx->tc, "compat_path_map", where), ==, 1);
	}
	page = get_as(fx, fx->admin, "/setup-guide/players");
	assert_contains(page.body, "value=\"/music\"");
	assert_contains(page.body, "selected");
	assert_lacks(page.body, secret_of(fx));
	axis_test_reply_clear(&page);
	/* A library that Navidrome did not list, and a path that is not one, are
	 * refused, and the choice made before is kept whole: its library and its
	 * path. */
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("root_id=%" G_GINT64_FORMAT "&library=9&server_path=%%2Fsrv%%2Felsewhere", fx->s.music_a);
	reply = post_as(fx, fx->admin, "/setup-guide/players/navidrome", form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("root_id=%" G_GINT64_FORMAT "&library=2&server_path=music", fx->s.music_a);
	reply = post_as(fx, fx->admin, "/setup-guide/players/navidrome", form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "navidrome_root", "library_id = '1'"), ==, 1);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "navidrome_root", NULL), ==, 1);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "compat_path_map", "server_kind = 'navidrome' AND server_path = '/music'"),
		==, 1);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "compat_path_map", "server_kind = 'navidrome'"), ==, 1);
	/* A person who is not an administrator cannot choose. */
	reply = post_as(fx, fx->viewer, "/setup-guide/players/navidrome", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* "No library" forgets the choice and the path. */
	g_clear_pointer(&form, g_free);
	form = g_strdup_printf("root_id=%" G_GINT64_FORMAT "&library=&server_path=", fx->s.music_a);
	reply = post_as(fx, fx->admin, "/setup-guide/players/navidrome", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "navidrome_root", NULL), ==, 0);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "compat_path_map", "server_kind = 'navidrome'"), ==, 0);
	assert_secret_in_no_page(fx);
}

/* Spec: Testing the connection.  A credential that Navidrome refuses: the
 * page says that Navidrome refused it, in its own words and not the
 * server's, and nothing else changes. */
static void
test_testing_a_refused_credential(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;
	gint64 libraries_before;
	gint64 maps_before;

	SKIP_WITHOUT_DB(fx);
	connect_through_the_form(fx);
	/* The libraries known from a test that worked. */
	reply = post_as(fx, fx->admin, "/setup-guide/players/check", "server=navidrome");
	assert_contains(reply.body, "Connected to Navidrome");
	axis_test_reply_clear(&reply);
	libraries_before = axis_test_compat_count(&fx->tc, "navidrome_library", NULL);
	maps_before = axis_test_compat_count(&fx->tc, "compat_path_map", NULL);
	g_assert_cmpint(libraries_before, ==, 2);

	fx->nd->refuse = TRUE;
	reply = post_as(fx, fx->admin, "/setup-guide/players/check", "server=navidrome");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The connection to Navidrome failed: Navidrome refused the credential.");
	assert_lacks(reply.body, AXIS_TEST_NAVIDROME_KEY);
	assert_lacks(reply.body, AXIS_TEST_NAVIDROME_PASSWORD);
	assert_lacks(reply.body, "the server&#39;s own words");
	axis_test_reply_clear(&reply);
	/* Nothing else is changed. */
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "navidrome_library", NULL), ==, libraries_before);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "compat_path_map", NULL), ==, maps_before);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "compat_notify", NULL), ==, 0);
	/* A server that is not set up, and one that is not a kind. */
	reply = post_as(fx, fx->admin, "/setup-guide/players/check", "server=nothing");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* The overview page of Player compatibility has no card for Navidrome: it
	 * gives no sessions to show. */
	reply = get_as(fx, fx->admin, "/compat");
	assert_lacks(reply.body, "Connection to Navidrome");
	axis_test_reply_clear(&reply);
	assert_secret_in_no_page(fx);
}

/* A user who is not an administrator in Navidrome, which refuses such a
 * user every scan: the test of the connection fails, says so plainly and
 * says what to change in Navidrome, and keeps the libraries known before. */
static void
test_a_user_who_may_not_scan(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	connect_through_the_form(fx);
	reply = post_as(fx, fx->admin, "/setup-guide/players/check", "server=navidrome");
	assert_contains(reply.body, "Connected to Navidrome");
	axis_test_reply_clear(&reply);
	fx->nd->not_admin = TRUE;
	reply = post_as(fx, fx->admin, "/setup-guide/players/check", "server=navidrome");
	g_assert_cmpuint(reply.status, ==, 200);
	if ((fx->flags & F_PASSWORD) != 0)
		assert_contains(reply.body, "The connection to Navidrome failed: Navidrome&#39;s user " AXIS_TEST_NAVIDROME_USER
			" is not an administrator, so Navidrome would refuse every scan. In Navidrome, open Users, turn on that "
			"user&#39;s administrator switch, then test again.");
	else
		assert_contains(reply.body, "The connection to Navidrome failed: The user that this API key belongs to is not "
			"an administrator in Navidrome, so Navidrome would refuse every scan. In Navidrome, open Users, turn on "
			"that user&#39;s administrator switch, then test again.");
	assert_lacks(reply.body, "Connected to Navidrome");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "navidrome_library", NULL), ==, 2);
	assert_secret_in_no_page(fx);
}

/* The notice of a Navidrome whose requests fail: Navidrome is never polled,
 * so the last request that worked may be weeks old.  The notice waits
 * AXIS_ATTENTION_SERVER_WAIT_S from the first failure of this run of
 * failures, and links to the Media servers page. */
static void
test_the_notice_waits_from_the_first_failure(Fixture *fx, gconstpointer data)
{
	AxisTestReply reply;

	SKIP_WITHOUT_DB(fx);
	connect_through_the_form(fx);
	reply = post_as(fx, fx->admin, "/setup-guide/players/check", "server=navidrome");
	assert_contains(reply.body, "Connected to Navidrome");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(axis_test_compat_count(&fx->tc, "compat_state", "server_kind = 'navidrome'"), ==, 1);
	/* Failing for a minute, after an answer 19 days ago: no notice yet. */
	axis_test_db_exec(fx->db, "UPDATE compat_state SET failures = 3, last_error = 'As the test made it.',"
		" last_poll_ok_at = now() - interval '19 days', started_at = now() - interval '30 days',"
		" failing_since = now() - interval '1 minute' WHERE server_kind = 'navidrome'");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "requests to the media server");
	axis_test_reply_clear(&reply);
	/* Failing for two hours: a notice, which says for how long. */
	axis_test_db_exec(fx->db, "UPDATE compat_state SET failing_since = now() - interval '2 hours'"
		" WHERE server_kind = 'navidrome'");
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "<span>Axis&#39;s requests to the media server </span>");
	assert_contains(reply.body, "have failed for 2 hours (3 tries in a row). Test the connection.");
	assert_contains(reply.body, "<a href=\"/setup-guide/players\">Open Media servers</a>");
	assert_lacks(reply.body, "19 days");
	axis_test_reply_clear(&reply);
	assert_secret_in_no_page(fx);
}

#define ADD(name, flags, func) \
	g_test_add("/web/compat/" name, Fixture, GINT_TO_POINTER(flags), fixture_setup, func, fixture_teardown)

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

	ADD("navidrome-form", 0, test_the_form);
	ADD("navidrome-form-password", F_PASSWORD, test_the_form);
	ADD("navidrome-refused", 0, test_testing_a_refused_credential);
	ADD("navidrome-refused-password", F_PASSWORD, test_testing_a_refused_credential);
	ADD("navidrome-not-admin", 0, test_a_user_who_may_not_scan);
	ADD("navidrome-not-admin-password", F_PASSWORD, test_a_user_who_may_not_scan);
	ADD("navidrome-notice", 0, test_the_notice_waits_from_the_first_failure);
	return g_test_run();
}
