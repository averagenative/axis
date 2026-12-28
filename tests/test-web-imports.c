/*
 * test-web-imports.c - the import pages (Activity -> Imports, an import's
 * page, the manual import, the Naming page and its preview), the actions
 * through them, the film's page after its import, and the volume warning,
 * with the real shell on an ephemeral loopback port, a real database and a
 * real volume (a directory of the scratch directory)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Tasks of add-import-pipeline 5.1 to 5.3, 4.4 (the warning on the Download
 * clients and Storage pages) and 6.10: the pages render for an
 * administrator and a viewer, only administrators see and may post the
 * forms, every form carries the session's CSRF token, and every action is
 * recorded with the user.
 *
 * With AXIS_TEST_IMPORTS_PAGES set to a directory, the pages are saved
 * there for looking at in a browser.
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "axis-test-sandbox.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-meta-fixture.h"
#include "axis-test-storage.h"
#include "axis-test-web.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "db/axis-db-conn.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "import/axis-import-private.h"
#include "jobs/axis-job-builtin.h"
#include "jobs/axis-job-private.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-prowlarr.h"
#include "library/axis-library-keep.h"
#include "meta/axis-meta.h"
#include "modules/movies/axis-movies.h"
#include "modules/movies/axis-movies-private.h"
#include "modules/tv/axis-tv.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality-store.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-imports.h"
#include "web/axis-web-imports-private.h"
#include "web/axis-web-jobs.h"
#include "web/axis-web-title-files.h"
#include "web/axis-web-library.h"
#include "web/axis-web-preview.h"
#include "web/axis-web-probe.h"
#include "web/axis-web-storage.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-settings.h"

#define PASSWORD     AXIS_TEST_DOWNLOAD_PASSWORD
#define TOOL         "tests/fixtures/import/fake-ffprobe.sh"
#define FILM_LINE    "AXISFAKE duration=10200 width=1920 height=800 vcodec=h264 acodec=dts aprofile=DTS-HD_MA channels=6"
/* (by-hand) An episode of Harbour Lights (45 minutes), and two of them. */
#define EPISODE_LINE "AXISFAKE duration=2700 width=1920 height=1080 vcodec=h264 acodec=eac3 channels=6"
#define DOUBLE_LINE  "AXISFAKE duration=5400 width=1920 height=1080 vcodec=h264 acodec=eac3 channels=6"
#define PLAY_MAX_STREAMS 3
/* 2026-11-14 12:00:00 UTC: the TV module's clock. */
#define NOW_US       ((gint64)1794657600 * G_USEC_PER_SEC)

typedef struct
{
	AxisTestLibrary      *t;
	gchar                *disk;
	gint64                volume_id;
	gint64                root_id;
	gint64                downloads_root;
	gint64                series_root;	/* (by-hand) a library folder for series */
	gchar                *films;
	gchar                *shows;
	gchar                *downloads;
	AxisDataDir          *data;
	AxisSettings         *settings;
	AxisWebSettings      *web_settings;
	AxisTestMetaFixture  *fa;
	AxisMeta             *meta;
	AxisWebMeta          *meta_ui;
	AxisIndexers         *indexers;
	AxisWebIndexers      *indexers_ui;
	AxisTestDownloadFake *fake;
	AxisDownloads        *downloads_layer;
	AxisWebDownloads     *downloads_ui;
	gint64                client_id;
	AxisQualityStore     *quality;
	AxisWebQuality       *quality_ui;
	AxisMovies           *movies;
	AxisTv               *tv;	/* (by-hand) the series, for their manual import */
	AxisProbe            *probe;
	AxisImport           *import;
	AxisWebImports       *imports_ui;
	AxisWebPreview       *preview;	/* (play) plays the files of imports, and the library's */
	gchar                *tool[3];
	AxisWebHub           *hub;
	AxisWebJobs          *jobs;	/* the job's page of a deletion of a title's files */
	AxisWebStorage       *storage_ui;
	AxisWebLibrary       *library_ui;	/* (file-delete-and-replace) the file page's tests only */
	AxisWebProbe         *probe_ui;	/* the same: the page of one library file */
	AxisModuleRegistry   *registry;
	HtmxServer           *server;
	AxisWebAuth          *auth;
	AxisWeb              *web;
	SoupSession          *session;
	guint16               port;
	gchar                *admin;
	gchar                *viewer;
} Fixture;

/* (file-delete-and-replace) A case's data: the fixture also serves the
 * Library's pages and the page of one library file, with the imports' card
 * "Delete or replace this file" on it. */
static const gchar FILE_PAGE[] = "file page";

static void
set_route(
	Fixture     *fx,
	const gchar *path,
	const gchar *json
){
	g_autoptr(GBytes) body = g_bytes_new(json, strlen(json));

	axis_test_plex_route_full(fx->fa->api, path, 200, "application/json", body, NULL);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *base = NULL;
	AxisMetaTuning meta_tuning;
	AxisDownloadTuning download_tuning;
	AxisDownloadClientSpec client;
	AxisProbeTuning probe_tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "films", AXIS_MEDIA_MOVIES);
	fx->downloads_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "downloads", AXIS_MEDIA_DOWNLOADS);
	fx->series_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "series", AXIS_MEDIA_TV);
	fx->films = g_build_filename(fx->disk, "films", NULL);
	fx->shows = g_build_filename(fx->disk, "series", NULL);
	fx->downloads = g_build_filename(fx->disk, "downloads", NULL);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	fx->fa = axis_test_meta_fixture_new("fixture", 50.0, 10);
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->fa->info, &error));
	memset(&meta_tuning, 0, sizeof(meta_tuning));
	meta_tuning.request_timeout_ms = 3000;
	meta_tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &meta_tuning);
	fx->meta_ui = axis_web_meta_new(fx->meta);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_prowlarr_kind(), &error));
	fx->indexers_ui = axis_web_indexers_new(fx->indexers);
	fx->downloads_layer = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->downloads_layer, axis_test_download_kind(AXIS_DOWNLOAD_TORRENT),
		&error));
	g_assert_true(axis_downloads_add_kind(fx->downloads_layer, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	memset(&download_tuning, 0, sizeof(download_tuning));
	download_tuning.request_timeout_ms = 1500;
	axis_downloads_set_tuning(fx->downloads_layer, &download_tuning);
	fx->downloads_ui = axis_web_downloads_new(fx->downloads_layer, fx->t->storage, NULL);
	fx->quality = axis_quality_store_new(fx->t->pool, fx->settings);
	fx->quality_ui = axis_web_quality_new(fx->quality);
	fx->movies = axis_movies_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads_layer,
		fx->t->storage, fx->quality);
	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->tool[0] = g_strdup("/bin/sh");
	fx->tool[1] = g_canonicalize_filename(TOOL, NULL);
	memset(&probe_tuning, 0, sizeof(probe_tuning));
	probe_tuning.tool_command = (const gchar *const *)fx->tool;
	axis_probe_set_tuning(fx->probe, &probe_tuning);
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads_layer, fx->probe);
	axis_movies_set_import(fx->movies, fx->import);
	fx->tv = axis_tv_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads_layer, fx->t->storage,
		fx->quality);
	axis_tv_set_import(fx->tv, fx->import);
	axis_tv_set_clock(fx->tv, NOW_US);
	fx->imports_ui = axis_web_imports_new(fx->import, fx->settings);
	{
		AxisWebPreviewOptions options;

		memset(&options, 0, sizeof(options));
		options.max_streams = PLAY_MAX_STREAMS;
		options.chunk_bytes = 16 * 1024;
		options.stall_ms = 60000;
		fx->preview = axis_web_preview_new(fx->t->storage, fx->probe, NULL, &options);
		axis_web_imports_set_preview(fx->imports_ui, fx->preview);
	}
	fx->hub = axis_web_hub_new(NULL);
	fx->jobs = axis_web_jobs_new(fx->t->pool, fx->hub);
	axis_web_jobs_add_describe(fx->jobs, AXIS_IMPORT_TITLE_FILES_KIND, axis_web_title_files_job_collect,
		axis_web_title_files_job_render, axis_web_title_files_job_free, fx->import);
	fx->storage_ui = axis_web_storage_new(fx->t->storage, fx->hub);
	if (data == FILE_PAGE) {
		fx->library_ui = axis_web_library_new(fx->t->library, fx->t->storage);
		fx->probe_ui = axis_web_probe_new(fx->probe, fx->t->storage);
		axis_web_imports_set_library(fx->imports_ui, fx->t->library);
		axis_web_probe_add_file_card(fx->probe_ui, axis_web_imports_file_collect, axis_web_imports_file_render,
			axis_web_imports_file_free, fx->imports_ui);
	}

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_storage_get_module(), fx->storage_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_jobs_get_module(), fx->jobs, &error));
	if (data == FILE_PAGE) {
		g_assert_true(axis_module_registry_register(fx->registry, axis_web_library_get_module(), fx->library_ui,
			&error));
		g_assert_true(axis_module_registry_register(fx->registry, axis_web_probe_get_module(), fx->probe_ui, &error));
	}
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_meta_get_module(fx->meta_ui), fx->meta_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_downloads_get_module(), fx->downloads_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_indexers_get_module(), fx->indexers_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_quality_get_module(), fx->quality_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_movies_get_module(), fx->movies, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_tv_get_module(), fx->tv, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_imports_get_module(), fx->imports_ui, &error));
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
	/* The pages show a torrent left with its client; the client holds none. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_TORRENTS, "seed", &error));

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	axis_web_hub_install(fx->hub, fx->web, fx->auth);
	/* The library's own players, for the test that they share the cap. */
	axis_web_preview_register_files(fx->preview, fx->web);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 30, "idle-timeout", 30, NULL);

	axis_test_meta_fixture_standard(fx->fa);
	set_route(fx, "/title/film/107", "{\"id\":\"107\",\"kind\":\"film\",\"title\":\"Hearth\",\"year\":1995,"
		"\"status\":\"released\",\"release_date\":\"1995-12-15\",\"ids\":{\"imdb\":\"tt0600001\",\"tmdb\":\"6001\"},"
		"\"overview\":\"A group of professional bank robbers starts to feel the hearth from police.\"}");
	set_route(fx, "/title/film/108", "{\"id\":\"108\",\"kind\":\"film\",\"title\":\"Rokan\",\"year\":1998,"
		"\"status\":\"released\",\"release_date\":\"1998-09-25\",\"ids\":{\"tmdb\":\"6002\"}}");
	set_route(fx, "/title/film/109", "{\"id\":\"109\",\"kind\":\"film\",\"title\":\"Colliery\",\"year\":2004,"
		"\"status\":\"released\",\"release_date\":\"2004-08-06\",\"ids\":{\"tmdb\":\"6004\"}}");
	set_route(fx, "/title/film/110", "{\"id\":\"110\",\"kind\":\"film\",\"title\":\"Thistle\",\"year\":1981,"
		"\"status\":\"released\",\"release_date\":\"1981-03-27\",\"ids\":{\"tmdb\":\"6005\"}}");
	/* (by-hand) Harbour Lights, for the series' manual import. */
	axis_test_plex_route_file(fx->fa->api, "/title/series/202", -1, "tests/fixtures/meta/title-series-202.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/0", -1, "tests/fixtures/meta/season-202-0.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/1", -1, "tests/fixtures/meta/season-202-1.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/2", -1, "tests/fixtures/meta/season-202-2.json");

	fx->fake = axis_test_download_fake_new(PASSWORD);
	base = axis_test_download_fake_base(fx->fake);
	memset(&client, 0, sizeof(client));
	client.name = "SABnzbd";
	client.kind = "fixturenzb";
	client.address = base;
	client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client.enabled = TRUE;
	client.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads_layer, 0, &client, &fx->client_id, &error));
	g_assert_no_error(error);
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
	axis_movies_stop(fx->movies);
	axis_tv_stop(fx->tv);
	axis_web_meta_stop(fx->meta_ui);
	axis_web_downloads_stop(fx->downloads_ui);
	axis_web_indexers_stop(fx->indexers_ui);
	axis_web_quality_stop(fx->quality_ui);
	if (fx->probe_ui != NULL)
		axis_web_probe_stop(fx->probe_ui);
	if (fx->library_ui != NULL)
		axis_web_library_stop(fx->library_ui);
	axis_web_jobs_stop(fx->jobs);
	axis_web_imports_stop(fx->imports_ui);
	axis_web_preview_stop(fx->preview);
	axis_module_registry_stop_all(fx->registry);
	axis_web_storage_stop(fx->storage_ui);
	axis_web_settings_stop(fx->web_settings);
	axis_downloads_stop(fx->downloads_layer);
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
	if (fx->probe_ui != NULL)
		axis_web_probe_free(fx->probe_ui);
	if (fx->library_ui != NULL)
		axis_web_library_free(fx->library_ui);
	axis_web_imports_free(fx->imports_ui);
	axis_web_preview_unref(fx->preview);
	axis_movies_unref(fx->movies);
	axis_tv_unref(fx->tv);
	axis_import_unref(fx->import);
	axis_probe_unref(fx->probe);
	axis_web_quality_free(fx->quality_ui);
	axis_quality_store_unref(fx->quality);
	axis_web_downloads_free(fx->downloads_ui);
	axis_downloads_unref(fx->downloads_layer);
	axis_web_indexers_free(fx->indexers_ui);
	axis_indexers_unref(fx->indexers);
	axis_web_meta_free(fx->meta_ui);
	axis_meta_unref(fx->meta);
	axis_web_settings_free(fx->web_settings);
	axis_test_meta_fixture_free(fx->fa);
	axis_test_download_fake_free(fx->fake);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->tool[0]);
	g_free(fx->tool[1]);
	g_free(fx->disk);
	g_free(fx->films);
	g_free(fx->shows);
	g_free(fx->downloads);
	g_free(fx->admin);
	g_free(fx->viewer);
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

static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *token_from,
	const gchar *path,
	const gchar *form
){
	g_autofree gchar *token = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *body = NULL;

	if (token_from != NULL) {
		AxisTestReply opened = get_as(fx, cookie, token_from);

		token = axis_test_web_csrf_token(opened.body);
		axis_test_reply_clear(&opened);
	}
	escaped = token != NULL ? g_uri_escape_string(token, NULL, TRUE) : g_strdup("");
	body = g_strdup_printf("_csrf=%s%s%s", escaped, form != NULL && form[0] != '\0' ? "&" : "",
		form != NULL ? form : "");
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, body);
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
	if (haystack != NULL && strstr(haystack, needle) != NULL)
		g_error("did not expect '%s' in:\n%s", needle, haystack);
}

static void
assert_csp_clean(const gchar *body)
{
	g_autoptr(GRegex) inline_script = g_regex_new("<script(?![^>]*\\ssrc=)", 0, 0, NULL);
	g_autoptr(GRegex) handler = g_regex_new("<[a-zA-Z][^>]*\\son[a-z]+=", 0, 0, NULL);

	assert_lacks(body, "style=\"");
	assert_lacks(body, "<style");
	g_assert_false(g_regex_match(inline_script, body, 0, NULL));
	g_assert_false(g_regex_match(handler, body, 0, NULL));
	assert_lacks(body, "javascript:");
}

/* Every form of the page posts with the session's CSRF field. */
static void
assert_forms_carry_token(const gchar *body)
{
	const gchar *p = body;
	guint forms = 0;

	while ((p = strstr(p, "<form")) != NULL) {
		const gchar *end = strstr(p, "</form>");

		g_assert_nonnull(end);
		if (g_strstr_len(p, end - p, "method=\"post\"") != NULL) {
			g_assert_nonnull(g_strstr_len(p, end - p, "name=\"_csrf\""));
			forms++;
		}
		p = end;
	}
	(void)forms;
}

static void
save_page(
	const gchar *name,
	const gchar *body
){
	const gchar *dir = g_getenv("AXIS_TEST_IMPORTS_PAGES");
	g_autofree gchar *path = NULL;

	if (dir == NULL || dir[0] == '\0')
		return;
	path = g_build_filename(dir, name, NULL);
	g_assert_true(g_file_set_contents(path, body, -1, NULL));
}

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gchar *
q(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	return axis_test_db_query(fx->t->db, sql);
}

static void
assert_qf(
	Fixture     *fx,
	const gchar *expected,
	const gchar *format,
	...
) G_GNUC_PRINTF(3, 4);

static void
assert_qf(
	Fixture     *fx,
	const gchar *expected,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *value = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	value = axis_test_db_query(fx->t->db, sql);
	if (g_strcmp0(value, expected) != 0)
		g_error("%s: expected %s, got %s", sql, expected != NULL ? expected : "NULL", value != NULL ? value : "NULL");
}

static gint64
title_of(
	Fixture     *fx,
	const gchar *provider_id
){
	AxisMetaTitleAnswer answer;
	g_autoptr(GError) error = NULL;
	gint64 id;

	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_lookup(fx->meta, "fixture", AXIS_META_KIND_FILM, provider_id, 5000, &answer, &error));
	g_assert_nonnull(answer.title);
	id = answer.title->id;
	axis_meta_title_answer_clear(&answer);
	return id;
}

static gint64
add_film(
	Fixture     *fx,
	const gchar *provider_id
){
	AxisMovieSpec spec;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	memset(&spec, 0, sizeof(spec));
	spec.title_id = title_of(fx, provider_id);
	spec.root_id = fx->root_id;
	spec.monitored = TRUE;
	spec.availability = AXIS_MOVIE_RELEASED;
	spec.user = "root";
	g_assert_true(axis_movies_add(fx->movies, &spec, &id, &error));
	g_assert_no_error(error);
	return id;
}

static void
write_media(
	const gchar *path,
	const gchar *line,
	gsize        size,
	guint        seed
){
	g_autofree gchar *dir = g_path_get_dirname(path);
	g_autofree guchar *bytes = g_malloc(size);
	gsize n = strlen(line);
	gsize i;

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	memcpy(bytes, line, n);
	bytes[n] = '\n';
	for (i = n + 1; i < size; i++)
		bytes[i] = (guchar)((i * 31 + seed * 7) & 0xff);
	g_assert_true(g_file_set_contents(path, (const gchar *)bytes, (gssize)size, NULL));
}

/* A completed download of @release for @movie, its files named @files
 * (each with @line), and its import requested and run once. */
static gint64
download_and_run(
	Fixture            *fx,
	gint64              movie,
	const gchar        *release,
	const gchar *const *files,
	const gchar        *line
){
	g_autofree gchar *title = q(fx, "SELECT title_id FROM movie WHERE id = %" G_GINT64_FORMAT, movie);
	g_autofree gchar *download = NULL;
	g_autofree gchar *grab = NULL;
	g_autoptr(GError) error = NULL;
	AxisImportReport report;
	AxisDbConn *conn;
	gint64 import_id = 0;
	guint i;

	for (i = 0; files[i] != NULL; i++) {
		g_autofree gchar *path = g_build_filename(fx->downloads, release, files[i], NULL);

		if (g_str_has_suffix(files[i], ".srt"))
			g_assert_true(g_file_set_contents(path, "1\n00:00:01,000 --> 00:00:02,000\nHello.\n", -1, NULL));
		else if (strstr(files[i], "-sample") != NULL)
			write_media(path, "AXISFAKE duration=60 width=1920 height=800 vcodec=h264", 8 * 1024, i + 1);
		else
			write_media(path, line, 96 * 1024, i + 1);
	}
	download = q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name,"
		" title_id, title_label, module, state, size_bytes, done_bytes, client_path, volume_id, rel_path, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'ref-%s', 'torrent', 'file', '%s', %s, '%s',"
		" 'movies', 'completed', 1000, 1000, '/data/downloads/%s', %" G_GINT64_FORMAT ", 'downloads/%s',"
		" now() - interval '2 hours', now() - interval '1 hour') RETURNING id", fx->client_id, release, release, title,
		release, release, fx->volume_id, release);
	grab = q(fx, "INSERT INTO movie_grab (movie_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at, quality) VALUES (%" G_GINT64_FORMAT ", '%s', 'torrent', lower('1:0:%s'), %s,"
		" now() - interval '2 hours', now() - interval '1 hour', 'bluray_1080p') RETURNING id", movie, release,
		release, download);
	g_assert_nonnull(grab);
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_import_request(fx->import, conn, AXIS_MOVIES_MODULE_ID, g_ascii_strtoll(download, NULL, 10),
		&import_id, NULL, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run(fx->import, import_id, NULL, &report, &error));
	g_assert_no_error(error);
	return import_id;
}

static gint64
title_id_of(
	Fixture *fx,
	gint64   movie
){
	g_autofree gchar *id = q(fx, "SELECT title_id FROM movie WHERE id = %" G_GINT64_FORMAT, movie);

	return g_ascii_strtoll(id, NULL, 10);
}

/* @body links @words to the title page of @movie, and that page is there. */
static void
assert_movie_link(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *body,
	const gchar *words,
	gint64       movie
){
	g_autofree gchar *path = g_strdup_printf("/title/%" G_GINT64_FORMAT, title_id_of(fx, movie));
	g_autofree gchar *link = g_strdup_printf("<a href=\"%s\">%s</a>", path, words);
	AxisTestReply reply;

	assert_contains(body, link);
	reply = get_as(fx, cookie, path);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
}

/* What the pages are shot from: Hearth upgraded (an older file retired),
 * Rokan blocked with two films, Thistle blocked by another film's name,
 * Colliery waiting for a probe to be tried again, a folder in the
 * downloads root, and the client's folder on another volume. */
typedef struct
{
	gint64 hearth;
	gint64 hearth_import;
	gint64 rokan;
	gint64 rokan_import;
	gint64 thistle;
	gint64 thistle_import;
	gint64 colliery;
	gint64 colliery_import;
} Scene;

static Scene
scene(Fixture *fx)
{
	static const gchar *const hearth_files[] = { "Hearth.1995.1080p.BluRay.x264-GRP.mkv",
		"Hearth.1995.1080p.BluRay.x264-GRP.en.srt", "Hearth.1995.1080p.BluRay.x264-GRP-sample.mkv", NULL };
	static const gchar *const rokan_files[] = { "Rokan.1998.1080p.BluRay.x264-GRP.mkv",
		"Rokan.1998.Directors.Cut.1080p.BluRay.x264-GRP.mkv", NULL };
	static const gchar *const thistle_files[] = { "Rokan.1998.1080p.WEB-DL.x264-GRP.mkv", NULL };
	static const gchar *const colliery_files[] = { "Colliery.2004.1080p.BluRay.x264-GRP.mkv", NULL };
	g_autofree gchar *old = NULL;
	g_autofree gchar *file_id = NULL;
	g_autofree gchar *folder = NULL;
	g_autoptr(GError) error = NULL;
	Scene s;

	memset(&s, 0, sizeof(s));
	/* Hearth: an older file in the library, then the upgrade. */
	s.hearth = add_film(fx, "107");
	old = g_build_filename(fx->films, "Hearth (1995) {tmdb-6001}", "Hearth (1995) {tmdb-6001} [WEB-DL 1080p]-OLD.mkv", NULL);
	write_media(old, FILM_LINE, 64 * 1024, 9);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	file_id = q(fx, "SELECT id FROM library_file WHERE rel_path LIKE '%%-OLD.mkv'");
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO movie_file (file_id, movie_id, quality, release_name)"
			" VALUES (%s, %" G_GINT64_FORMAT ", 'webdl_1080p', 'Hearth.1995.1080p.WEB-DL.x264-OLD')", file_id, s.hearth);

		axis_test_db_exec(fx->t->db, sql);
	}
	s.hearth_import = download_and_run(fx, s.hearth, "Hearth.1995.1080p.BluRay.x264-GRP", hearth_files, FILM_LINE);
	assert_qf(fx, "imported", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.hearth_import);

	s.rokan = add_film(fx, "108");
	s.rokan_import = download_and_run(fx, s.rokan, "Rokan.1998.1080p.BluRay.x264-GRP", rokan_files, FILM_LINE);
	assert_qf(fx, "blocked", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.rokan_import);

	s.thistle = add_film(fx, "110");
	s.thistle_import = download_and_run(fx, s.thistle, "Thistle.1981.1080p.WEB-DL.x264-GRP", thistle_files, FILM_LINE);
	assert_qf(fx, "blocked", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.thistle_import);

	s.colliery = add_film(fx, "109");
	s.colliery_import = download_and_run(fx, s.colliery, "Colliery.2004.1080p.BluRay.x264-GRP",
		colliery_files, "AXISFAKE fail");
	assert_qf(fx, "waiting", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.colliery_import);

	/* A folder put in the downloads root by hand. */
	folder = g_build_filename(fx->downloads, "Some.Film.2001.1080p.WEB-DL.x264-GRP",
		"Some.Film.2001.1080p.WEB-DL.x264-GRP.mkv", NULL);
	write_media(folder, "AXISFAKE duration=6300 width=1920 height=1040 vcodec=hevc acodec=eac3 channels=6", 64 * 1024, 4);
	/* The client puts its downloads on Disk two, the films are on Disk one.
	 * (One filesystem is one volume, so Disk two is only a record here: the
	 * warning reads the database alone.) */
	{
		g_autofree gchar *disk2 = g_build_filename(fx->t->media, "disk2", NULL);
		g_autofree gchar *volume = q(fx, "INSERT INTO volume (uuid, name, path, mount_root, state, state_reason,"
			" marker_created_at) VALUES ('7d3f6b2a-1c4e-4a8b-9f00-2b6c8e1d5a70', 'Disk two', '%s', true, 'offline',"
			" 'unchecked', now()) RETURNING id", disk2);
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO download_path_map (client_id, client_prefix, volume_id,"
			" rel_path) VALUES (%" G_GINT64_FORMAT ", '/mnt/other', %s, '')", fx->client_id, volume);

		axis_test_db_exec(fx->t->db, sql);
	}
	(void)error;
	return s;
}

/* ── The pages ──────────────────────────────────────────────────── */

static void
test_pages(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *path = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	/* Activity -> Imports. */
	reply = get_as(fx, fx->admin, "/imports");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Blocked");
	assert_contains(reply.body, "Waiting");
	assert_contains(reply.body, "Recent");
	assert_contains(reply.body, "Hardlinked, upgrade");
	assert_contains(reply.body, "Rokan (1998)");
	assert_contains(reply.body, "Thistle (1981)");
	assert_contains(reply.body, "Colliery (2004)");
	assert_contains(reply.body, "Import a movie by hand");
	assert_contains(reply.body, ">Imports<");
	/* Leftovers in the download folders has its place under Activity, right
	 * after Imports, whether or not anything is left. */
	{
		const gchar *imports = strstr(reply.body, "href=\"/imports\"");
		const gchar *leftovers = strstr(reply.body, "href=\"/downloads/leftovers\">Download leftovers</a>");
		const gchar *jobs = strstr(reply.body, "href=\"/jobs\"");

		g_assert_nonnull(imports);
		g_assert_nonnull(leftovers);
		g_assert_nonnull(jobs);
		g_assert_true(imports < leftovers && leftovers < jobs);
		g_assert_null(strstr(leftovers + 1, "href=\"/downloads/leftovers\""));
	}
	assert_csp_clean(reply.body);
	axis_test_web_assert_tables(reply.body);
	save_page("imports.html", reply.body);
	axis_test_reply_clear(&reply);
	/* The import settings say what the default does with a torrent. */
	reply = get_as(fx, fx->admin, "/admin/settings");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "After a torrent is imported");
	assert_contains(reply.body, "Axis is not a seedbox");
	assert_contains(reply.body, "private trackers that require a ratio");
	save_page("settings-import.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/imports");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Rokan (1998)");
	assert_lacks(reply.body, "Import a movie by hand");
	/* Not offered to whom it is refused. */
	assert_lacks(reply.body, "Download leftovers");
	axis_test_reply_clear(&reply);

	/* A blocked import: its reasons and what resolves it. */
	path = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.thistle_import);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Ways to resolve this import");
	assert_contains(reply.body, "Import anyway");
	assert_contains(reply.body, "Import this file");
	assert_contains(reply.body, "It is another movie");
	assert_contains(reply.body, "Dismiss");
	assert_contains(reply.body, "Its name reads as another movie");
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	axis_test_web_assert_tables(reply.body);
	save_page("import-blocked.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Its name reads as another movie");
	assert_lacks(reply.body, "Ways to resolve this import");
	assert_lacks(reply.body, "/act\"");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);

	/* Several films: no "import anyway". */
	path = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.rokan_import);
	reply = get_as(fx, fx->admin, path);
	assert_contains(reply.body, "choose the one that is");
	assert_lacks(reply.body, "I checked: it is this movie");
	save_page("import-several.html", reply.body);
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);

	/* The upgrade: placed, how, and what it retired. */
	path = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.hearth_import);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Placed in");
	assert_contains(reply.body, "a hardlink on Disk one");
	assert_contains(reply.body, "Replaced files in the recycle folder");
	assert_contains(reply.body, "Hearth (1995) {tmdb-6001} [WEB-DL 1080p]-OLD.mkv");
	assert_contains(reply.body, "Left with its client (a torrent is left seeding).");
	assert_lacks(reply.body, "Ways to resolve this import");
	axis_test_web_assert_tables(reply.body);
	assert_lacks(reply.body, "Waiting: ");
	save_page("import-upgraded.html", reply.body);
	axis_test_reply_clear(&reply);

	/* A replaced file whose time is up while storage is read-only says why it is still there. */
	axis_test_db_exec(fx->t->db, "UPDATE import_recycle SET remove_after = now() - interval '1 hour'");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Waiting: Read-only storage is on");
	axis_test_reply_clear(&reply);
	/* Spec (web-shell, tidy-labels): A setting named by its label, its key at most in parentheses. */
	{
		g_autofree gchar *waiting = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.colliery_import);

		reply = get_as(fx, fx->admin, waiting);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Read-only storage is on (Settings, Storage; storage.read_only)");
		assert_lacks(reply.body, "the setting storage.read_only");
		axis_test_reply_clear(&reply);
	}
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = get_as(fx, fx->admin, path);
	assert_lacks(reply.body, "Waiting: ");
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);

	/* No such import. */
	reply = get_as(fx, fx->admin, "/imports/999999");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* The manual import (its address is not taken for an import's). */
	reply = get_as(fx, fx->admin, "/imports/manual");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Import a movie by hand");
	assert_contains(reply.body, "Some.Film.2001.1080p.WEB-DL.x264-GRP");
	assert_contains(reply.body, "Colliery.2004.1080p.BluRay.x264-GRP");
	assert_csp_clean(reply.body);
	axis_test_web_assert_tables(reply.body);
	save_page("manual.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/imports/manual");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/imports/manual/inspect?root=%" G_GINT64_FORMAT "&path=Some.Film.2001.1080p.WEB-DL.x264-GRP",
		fx->downloads_root);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Files in this download or folder");
	assert_contains(reply.body, "1920x1040");
	assert_contains(reply.body, "1 h 45 min");
	assert_contains(reply.body, "Let Axis decide");
	assert_forms_carry_token(reply.body);
	axis_test_web_assert_tables(reply.body);
	save_page("manual-inspect.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The Naming page, with its preview. */
	reply = get_as(fx, fx->admin, "/imports/naming");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Hearth (1995) {tmdb-6001}");
	assert_contains(reply.body, "Aurélie (2001) {tmdb-6022}");
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("naming.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/imports/naming");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports/naming/preview?import.rename=true&import.layout=jellyfin"
		"&import.file_format=%7B-group%7D");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Hearth (1995) [tmdbid-6001]-QXR.mkv");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports/naming/preview?import.rename=true&import.layout=tmdb"
		"&import.file_format=%7Bnope%7D");
	assert_contains(reply.body, "a token that does not exist");
	assert_contains(reply.body, "role=\"alert\"");
	axis_test_reply_clear(&reply);

	/* The film's page after its import. */
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/title/%" G_GINT64_FORMAT, title_id_of(fx, s.hearth));
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Files of this movie");
	assert_contains(reply.body, "Hearth (1995) {tmdb-6001} [BluRay 1080p][DTS-HD MA 5.1][x264]-GRP.mkv");
	assert_csp_clean(reply.body);
	save_page("film-in-library.html", reply.body);
	axis_test_reply_clear(&reply);
	g_clear_pointer(&path, g_free);
	path = g_strdup_printf("/title/%" G_GINT64_FORMAT, title_id_of(fx, s.thistle));
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	{
		g_autofree gchar *link = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.thistle_import);

		assert_contains(reply.body, link);
	}
	save_page("film-blocked.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The client's folder on another volume than the films. */
	reply = get_as(fx, fx->admin, "/downloads/clients");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "import-volume-warning");
	assert_contains(reply.body, "as much space again while the torrent seeds");
	assert_csp_clean(reply.body);
	save_page("volume-warning.html", reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/storage/roots");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "import-volume-warning");
	assert_csp_clean(reply.body);
	save_page("roots-warning.html", reply.body);
	axis_test_reply_clear(&reply);

	/* The dashboard asks for a person. */
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, " blocked: each needs a person to decide what to do with its files.");
	save_page("dashboard.html", reply.body);
	axis_test_reply_clear(&reply);

	/* A book's blocked import is not counted here: the Books module's own
	 * notice names the book and links to its page (add-books-module). */
	{
		g_autofree gchar *blocked = q(fx, "SELECT count(*) FROM import WHERE state = 'blocked'");
		g_autofree gchar *partial = q(fx, "SELECT count(*) FROM import WHERE state = 'partial'");
		g_autofree gchar *want = NULL;
		gint64 n = g_ascii_strtoll(blocked, NULL, 10);

		g_assert_cmpstr(partial, ==, "0");
		g_assert_cmpint(n, >=, 2);
		g_free(q(fx, "UPDATE import SET module = 'books' WHERE id = (SELECT min(id) FROM import WHERE state = 'blocked')"
			" RETURNING id"));
		want = n - 1 == 1 ? g_strdup("1 import is blocked: it needs a person") :
			g_strdup_printf("%" G_GINT64_FORMAT " imports are blocked: each needs a person", n - 1);
		axis_test_web_read_attention(fx->web);
		reply = get_as(fx, fx->admin, "/attention");
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, want);
		axis_test_reply_clear(&reply);
	}
}

/* Spec (attention, add-region-rule): an import held for its audio alone is a
 * notice of its own that names its title and links to it, and is not
 * counted again with the blocked imports; more than five are one notice with
 * their number. */
static void
test_audio_notice(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *href = g_strdup_printf("href=\"/imports/%" G_GINT64_FORMAT "\"", s.rokan_import);
	AxisTestReply reply;
	guint i;

	g_free(q(fx, "UPDATE import SET reason = 'audio_language', reason_text = 'Its audio is German only; you want "
		"English.' WHERE id = %" G_GINT64_FORMAT, s.rokan_import));
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The import of </span><bdi>Rokan (1998)</bdi><span> waits for you: its audio is German "
		"only; you want English.</span>");
	assert_contains(reply.body, href);
	assert_contains(reply.body, ">Open the import<");
	/* Thistle's alone is counted with the blocked imports. */
	assert_contains(reply.body, "1 import is blocked: it needs a person to decide what to do with its files.");
	save_page("attention-audio.html", reply.body);
	axis_test_reply_clear(&reply);

	/* Six: one notice with their number. */
	for (i = 0; i < 5; i++)
		g_free(q(fx, "INSERT INTO import (module, title_label, source_path, state, reason, reason_text) VALUES "
			"('movies', 'Example Movie %u (2019)', 'downloads/Example.Movie.%u', 'blocked', 'audio_language', 'Its "
			"audio is German only; you want English.')", i, i));
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/attention");
	assert_contains(reply.body, "6 imports wait for you because their audio is in none of the languages you want.");
	assert_lacks(reply.body, "<bdi>Rokan (1998)</bdi><span> waits for you");
	assert_contains(reply.body, "1 import is blocked: it needs a person");
	axis_test_reply_clear(&reply);
}

/* ── Acting through the pages ───────────────────────────────────── */

static void
test_actions(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.rokan_import);
	g_autofree gchar *act = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/act", s.rokan_import);
	g_autofree gchar *thistle_page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.thistle_import);
	g_autofree gchar *thistle_act = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/act", s.thistle_import);
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	/* No token, a viewer, nothing to do: refused, nothing changed. */
	reply = post_as(fx, fx->admin, NULL, act, "action=dismiss");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, page, act, "action=dismiss");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, act, "action=explode");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "blocked", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.rokan_import);
	assert_qf(fx, "0", "SELECT count(*) FROM import_action");

	/* "Import anyway" cannot choose between two films. */
	reply = post_as(fx, fx->admin, page, act, "action=import_anyway&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "cannot override");
	axis_test_reply_clear(&reply);
	/* Nor anything without the box ticked. */
	reply = post_as(fx, fx->admin, thistle_page, thistle_act, "action=import_anyway");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	/* With it: recorded with the user, queued. */
	reply = post_as(fx, fx->admin, thistle_page, thistle_act, "action=import_anyway&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "waiting/{wrong_name}/root", "SELECT state || '/' || override_codes::text || '/' || override_by"
		" FROM import WHERE id = %" G_GINT64_FORMAT, s.thistle_import);
	assert_qf(fx, "import_anyway/root", "SELECT action || '/' || by_user FROM import_action WHERE import_id = %"
		G_GINT64_FORMAT, s.thistle_import);

	/* Choose one of Rokan's two. */
	{
		g_autofree gchar *position = q(fx, "SELECT position FROM import_file WHERE import_id = %" G_GINT64_FORMAT
			" AND path LIKE 'Rokan.1998.1080p%%'", s.rokan_import);

		form = g_strdup_printf("action=choose_file&position=%s", position);
	}
	reply = post_as(fx, fx->admin, page, act, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "choose_file/root", "SELECT action || '/' || by_user FROM import_action WHERE import_id = %"
		G_GINT64_FORMAT, s.rokan_import);
	/* Dismissed, then: the download stays where it is. */
	reply = post_as(fx, fx->admin, page, act, "action=dismiss");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "dismissed", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.rokan_import);
	assert_qf(fx, "completed", "SELECT d.state FROM download d JOIN import i ON i.download_id = d.id"
		" WHERE i.id = %" G_GINT64_FORMAT, s.rokan_import);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Dismissed");
	assert_contains(reply.body, "What people did");
	axis_test_reply_clear(&reply);

	/* A manual import through its form. */
	g_free(form);
	form = g_strdup_printf("owner=%" G_GINT64_FORMAT "&root=%" G_GINT64_FORMAT
		"&path=Some.Film.2001.1080p.WEB-DL.x264-GRP&position=auto", s.rokan, fx->downloads_root);
	reply = post_as(fx, fx->viewer, "/imports", "/imports/manual", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/imports/manual", "/imports/manual", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "manual/root/waiting", "SELECT kind || '/' || requested_by || '/' || state FROM import"
		" WHERE kind = 'manual'");
	/* A path out of the root is refused. */
	g_free(form);
	form = g_strdup_printf("owner=%" G_GINT64_FORMAT "&root=%" G_GINT64_FORMAT "&path=..%%2Ffilms", s.hearth,
		fx->downloads_root);
	reply = post_as(fx, fx->admin, "/imports/manual", "/imports/manual", form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);

	/* The naming settings: an invalid format is not saved; a valid one is. */
	reply = post_as(fx, fx->admin, "/imports/naming", "/imports/naming",
		"import.rename=true&import.layout=tmdb&import.file_format=%7Bquality");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Nothing was saved");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/imports", "/imports/naming",
		"import.rename=true&import.layout=plain&import.file_format=%7B-group%7D");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/imports/naming", "/imports/naming",
		"import.rename=true&import.layout=plain&import.file_format=%7B-group%7D");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *layout = axis_settings_get_string(fx->settings, AXIS_IMPORT_SETTING_LAYOUT);
		g_autofree gchar *format = axis_settings_get_string(fx->settings, AXIS_IMPORT_SETTING_FORMAT);

		g_assert_cmpstr(layout, ==, "plain");
		g_assert_cmpstr(format, ==, "{-group}");
	}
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
	AxisTestReply page;

	g_assert_cmpuint(reply->status, ==, 303);
	g_assert_nonnull(location);
	g_assert_nonnull(strstr(location, at));
	g_assert_true(g_str_has_suffix(location, tail));
	path = g_strndup(location, strlen(location) - strlen(tail));
	page = get_as(fx, fx->admin, path);
	g_assert_cmpuint(page.status, ==, 200);
	element = strstr(page.body, id);
	notice = strstr(page.body, "notice-here");
	if (element == NULL || notice == NULL || element > notice)
		g_error("expected the notice inside %s in:\n%s", place, page.body);
	axis_test_reply_clear(&page);
	axis_test_reply_clear(reply);
}

/* Spec: a form comes back to the card or row it was posted from */
static void
test_back_to_place(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.rokan_import);
	g_autofree gchar *act = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/act", s.rokan_import);
	g_autofree gchar *thistle_page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.thistle_import);
	g_autofree gchar *thistle_act = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/act", s.thistle_import);
	g_autofree gchar *position = q(fx, "SELECT position FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE 'Rokan.1998.1080p%%'", s.rokan_import);
	g_autofree gchar *form = g_strdup_printf("action=choose_file&position=%s", position);
	AxisTestReply reply;

	/* "What resolves it": import anyway, and choosing a file. */
	reply = post_as(fx, fx->admin, thistle_page, thistle_act, "action=import_anyway&confirm=yes");
	assert_back_to_place(fx, &reply, "import-actions");
	reply = post_as(fx, fx->admin, page, act, form);
	assert_back_to_place(fx, &reply, "import-actions");

	/* The naming settings: their card. */
	reply = post_as(fx, fx->admin, "/imports/naming", "/imports/naming",
		"import.rename=true&import.layout=plain&import.file_format=%7B-group%7D");
	assert_back_to_place(fx, &reply, "naming-card");
}

/* An imported download of @protocol with what happened at its client and to
 * its folder, as recorded; its import's id. */
static gint64
imported_with(
	Fixture     *fx,
	const gchar *protocol,
	const gchar *client_removal,
	const gchar *client_text,
	const gchar *folder_removal,
	const gchar *folder_text
){
	g_autofree gchar *download = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *ct = client_text != NULL ? g_strdup_printf("'%s'", client_text) : g_strdup("NULL");
	g_autofree gchar *fr = folder_removal != NULL ? g_strdup_printf("'%s'", folder_removal) : g_strdup("NULL");
	g_autofree gchar *ft = folder_text != NULL ? g_strdup_printf("'%s'", folder_text) : g_strdup("NULL");

	download = q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state,"
		" client_path, volume_id, rel_path) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'ref-%s-%s', '%s', 'file',"
		" 'Marrowfield.Lanterns.2011.1080p.BluRay.x264-MADEUP', 'imported',"
		" '/usenet/complete/axis/Marrowfield.Lanterns.2011.1080p.BluRay.x264-MADEUP', %" G_GINT64_FORMAT ","
		" 'downloads/axis/Marrowfield.Lanterns.2011.1080p.BluRay.x264-MADEUP') RETURNING id", fx->client_id, protocol,
		folder_removal != NULL ? folder_removal : client_removal, protocol, fx->volume_id);
	id = q(fx, "INSERT INTO import (module, title_label, download_id, source_volume_id, source_path, release_name,"
		" protocol, state, finished_at, client_removal, client_removal_text, folder_removal, folder_removal_text)"
		" VALUES ('movies', 'Marrowfield Lanterns (2011)', %s, %" G_GINT64_FORMAT ","
		" 'downloads/axis/Marrowfield.Lanterns.2011.1080p.BluRay.x264-MADEUP',"
		" 'Marrowfield.Lanterns.2011.1080p.BluRay.x264-MADEUP', '%s', 'imported', now(), '%s', %s, %s, %s)"
		" RETURNING id", download, fx->volume_id, protocol, client_removal, ct, fr, ft);
	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

static void
assert_import_page(
	Fixture     *fx,
	gint64       id,
	const gchar *contains,
	const gchar *lacks
){
	g_autofree gchar *path = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	AxisTestReply reply = get_as(fx, fx->admin, path);

	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, contains);
	if (lacks != NULL)
		assert_lacks(reply.body, lacks);
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
}

/* Spec (import): what the import's page says about the client's removal and
 * the job's leftover folder is what happened: removed from the client and its
 * folder deleted; removed and the folder waiting, and why; the folder left,
 * and by which rule; a torrent removed with its files and no folder of
 * Axis's to speak of. */
static void
test_the_folder_on_the_page(Fixture *fx, gconstpointer data)
{
	gint64 id;

	id = imported_with(fx, "usenet", "done", "The job was removed from its client.", "done",
		"Its folder at the client (/usenet/complete/axis/Marrowfield.Lanterns.2011.1080p.BluRay.x264-MADEUP) was"
		" deleted, with the 7 files and folders the client left in it.");
	assert_import_page(fx, id, "The job was removed from its client.", "with its data");
	assert_import_page(fx, id, "Its folder at the client", NULL);
	assert_import_page(fx, id, "was deleted, with the 7 files and folders the client left in it.", NULL);

	id = imported_with(fx, "usenet", "done", "The job was removed from its client.", "waiting",
		"Its folder at the client is still there, and is deleted once it can be: Read-only storage is on:"
		" nothing on disk ''Disk one'' may be changed. It is tried again every hour.");
	assert_import_page(fx, id, "Read-only storage is on", NULL);
	assert_import_page(fx, id, "It is tried again every hour.", NULL);

	id = imported_with(fx, "usenet", "done", NULL, "left",
		"Its folder was left where it is: it is inside the library root Films.");
	/* Without a recorded text: the job was removed, its data not said to be. */
	assert_import_page(fx, id, "The job was removed from its client.", "with its data");
	assert_import_page(fx, id, "Its folder was left where it is: it is inside the library root Films.", NULL);

	/* Still to be removed from the client: the folder after it. */
	id = imported_with(fx, "usenet", "failed", "Its client could not remove it yet (tried again every hour): the"
		" client could not be reached", "pending", NULL);
	assert_import_page(fx, id, "Deleted once its client has removed the job", NULL);

	id = imported_with(fx, "usenet", "done", NULL, "gone", "Its folder at the client was already gone.");
	assert_import_page(fx, id, "Its folder at the client was already gone.", NULL);

	/* A torrent: removed with its files, no folder line. */
	id = imported_with(fx, "torrent", "done", NULL, NULL, NULL);
	assert_import_page(fx, id, "Removed from its client with its downloaded files.", "Its folder at the client");
}

/* Spec (import): a torrent already gone from its client: the page says so,
 * never that it was removed with its files, and says on its own line what
 * became of what it left: to be looked at, deleted, or left and why and
 * where.  Left seeding: no such line. */
static void
test_a_torrent_gone_on_the_page(Fixture *fx, gconstpointer data)
{
	gint64 id;

	id = imported_with(fx, "torrent", "gone", NULL, "pending", NULL);
	assert_import_page(fx, id, "It was already gone from its client: something else removed it, and the client "
		"deleted none of its files.", "Removed from its client with its downloaded files.");
	assert_import_page(fx, id, "Files left at the download client", "Its folder at the client");
	assert_import_page(fx, id, "To be looked at: the torrent is gone from its client", NULL);

	id = imported_with(fx, "torrent", "gone", "The torrent was already gone from its client: something else removed it"
		" (a person, a plugin of the client or another program), and the client said it no longer has it, so the client"
		" deleted none of its files now.", "left", "Its folder was left where it is: its client keeps the torrents of"
		" Axis in no folder of their own (the label has none). It is at /torrents/done/Marrowfield.Lanterns.2011 at"
		" the client and can be deleted there by hand.");
	assert_import_page(fx, id, "The torrent was already gone from its client", "with its downloaded files;");
	assert_import_page(fx, id, "It is at /torrents/done/Marrowfield.Lanterns.2011 at the client and can be deleted "
		"there by hand.", NULL);

	id = imported_with(fx, "torrent", "gone", NULL, "done", "Its file at the client"
		" (/torrents/done/Marrowfield.Lanterns.2011.mkv) was deleted: the one file of the torrent.");
	assert_import_page(fx, id, "(/torrents/done/Marrowfield.Lanterns.2011.mkv) was deleted", NULL);

	id = imported_with(fx, "torrent", "kept", NULL, NULL, NULL);
	assert_import_page(fx, id, "Left with its client (a torrent is left seeding).", "Files left at the download client");
}

/* Spec (import): a move is said as one, the files' state on the import's page
 * and in the list; an import whose download's files disappeared before it
 * says so, final, where and when. */
static void
test_a_move_on_the_page(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	gint64 id;

	id = imported_with(fx, "torrent", "done", "The torrent was removed from its client without its files, the client "
		"saying it no longer has it, before its files were moved into the library.", "done", "Its folder at the client"
		" (/torrents/done/axis/Marrowfield.Lanterns.2011) was deleted, with the 2 files and folders left in it that the "
		"import did not take (an .nfo, a sample and the like); what it took had been moved into the library.");
	g_free(q(fx, "UPDATE import SET mode = 'move', mode_text = 'a move on Disk one: the download''s file was renamed into"
		" the library, so nothing of it is left in the download''s folder' WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		id));
	assert_import_page(fx, id, "removed from its client without its files", "with its downloaded files");
	assert_import_page(fx, id, "file was renamed into the library, so nothing of it is left in the", NULL);
	assert_import_page(fx, id, "that the import did not take", NULL);
	reply = get_as(fx, fx->admin, "/imports");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Moved");
	assert_contains(reply.body, "Its files are moved there");
	axis_test_reply_clear(&reply);

	/* Files gone before the import. */
	g_free(q(fx, "UPDATE import SET state = 'dismissed', reason = 'files_gone', reason_text = 'The download''s files"
		" were no longer at Disk one: downloads/axis/Marrowfield.Lanterns.2011 when Axis came to import them.',"
		" mode = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", id));
	path = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Files gone");
	assert_contains(reply.body, "were no longer at Disk one: downloads/axis/Marrowfield.Lanterns.2011");
	axis_test_reply_clear(&reply);
}

/* Spec (block-fake-releases): an import that found a program in its download
 * says "Fake release" on its page and in the list of imports, with what Axis
 * did; the download's line under "Finished lately" says it too, for every
 * reader, in place of where the download was. */
static void
test_fake_release_on_the_pages(Fixture *fx, gconstpointer data)
{
	static const gchar words[] = "Fake release: the download held a program (Codec/Install.Player.exe). Axis "
		"imported nothing from it, puts the release on the blocklist, asks the download client to remove it with its "
		"files, and searches again as after a failed download.";
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	gint64 id;

	id = imported_with(fx, "usenet", "done", NULL, NULL, NULL);
	g_free(q(fx, "UPDATE import SET state = 'dismissed', reason = 'fake_release', reason_text = '%s',"
		" client_removal = NULL, client_removal_text = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", words, id));
	g_free(q(fx, "UPDATE download SET state = 'removed', finished_at = now() WHERE id = (SELECT download_id FROM import"
		" WHERE id = %" G_GINT64_FORMAT ") RETURNING id", id));
	path = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, ">Fake release<");
	assert_contains(reply.body, "Fake release: the download held a program (Codec/Install.Player.exe). Axis imported "
		"nothing from it");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, ">Fake release<");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/downloads");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Fake release: the download held a program (Codec/Install.Player.exe).");
	assert_lacks(reply.body, "Removed from the client by Axis.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/downloads");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Fake release: the download held a program (Codec/Install.Player.exe).");
	axis_test_reply_clear(&reply);
	/* Another import of the download, later: its words are the latest's. */
	g_free(q(fx, "UPDATE import SET reason = 'files_gone' WHERE id = %" G_GINT64_FORMAT " RETURNING id", id));
	reply = get_as(fx, fx->viewer, "/downloads");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Fake release: the download held a program");
	assert_contains(reply.body, "Removed from the client by Axis.");
	axis_test_reply_clear(&reply);
}

/* Spec (import): Downloads, Leftovers lists what is in a client's folder for
 * Axis that no download and no import accounts for (administrators only), and
 * deletes one entry on a confirmed, CSRF-checked post through the strict
 * removal; an entry gone since the list is said to be gone on an ordinary
 * page; nothing is deleted while storage is read-only; the Downloads page and
 * the dashboard link to it while it is not empty. */
static void
test_leftovers_page(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *category = g_build_filename(fx->downloads, "axis", NULL);
	g_autofree gchar *old_job = g_build_filename(category, "Quillfeather.Junction.2014.1080p-MADEUP", NULL);
	g_autofree gchar *old_file = g_build_filename(old_job, "Quillfeather.Junction.2014.1080p-MADEUP.mkv", NULL);
	g_autofree gchar *loose = g_build_filename(category, "Brackwater.Lights.2016.nfo", NULL);
	g_autofree gchar *live = g_build_filename(category, "Saltmarsh.Signal.2019.1080p-MADEUP", NULL);
	g_autofree gchar *live_file = g_build_filename(live, "Saltmarsh.Signal.2019.1080p-MADEUP.mkv", NULL);
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *ino = NULL;
	AxisTestReply reply;
	GStatBuf st;

	g_assert_cmpint(g_mkdir_with_parents(old_job, 0755), ==, 0);
	g_assert_true(g_file_set_contents(old_file, "an old download nobody imported", -1, NULL));
	g_assert_true(g_file_set_contents(loose, "a loose nfo", -1, NULL));
	g_assert_cmpint(g_mkdir_with_parents(live, 0755), ==, 0);
	g_assert_true(g_file_set_contents(live_file, "a download still at its client", -1, NULL));
	g_assert_true(axis_downloads_add_path_map(fx->downloads_layer, fx->client_id, "/usenet/complete", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);
	axis_test_download_fake_set_category_dir(fx->fake, "/usenet/complete/axis");
	/* A download Axis follows accounts for its folder. */
	g_free(q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state,"
		" client_path, volume_id, rel_path) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'nzo_live', 'usenet', 'file',"
		" 'Saltmarsh.Signal.2019.1080p-MADEUP', 'completed', '/usenet/complete/axis/Saltmarsh.Signal.2019.1080p-MADEUP',"
		" %" G_GINT64_FORMAT ", 'downloads/axis/Saltmarsh.Signal.2019.1080p-MADEUP') RETURNING id", fx->client_id,
		fx->volume_id));

	/* Not for a viewer. */
	reply = get_as(fx, fx->viewer, "/downloads/leftovers");
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, "/downloads/leftovers");
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("leftovers.html", reply.body);
	axis_test_web_assert_tables(reply.body);
	assert_csp_clean(reply.body);
	assert_contains(reply.body, "Leftovers in the download folders");
	assert_contains(reply.body, "Quillfeather.Junction.2014.1080p-MADEUP");
	assert_contains(reply.body, "Brackwater.Lights.2016.nfo");
	assert_contains(reply.body, "2 files and folders in it belong to no download and no import.");
	assert_contains(reply.body, "/usenet/complete/axis");
	assert_lacks(reply.body, "Saltmarsh.Signal.2019");
	assert_contains(reply.body, "/downloads/leftovers/delete?client=");
	/* Its menu entry, under Activity, is the one marked. */
	{
		const gchar *label = strstr(reply.body, ">Download leftovers</a>");
		const gchar *start = label;
		g_autofree gchar *tag = NULL;

		g_assert_nonnull(label);
		while (start > reply.body && strncmp(start, "<a ", 3) != 0)
			start--;
		tag = g_strndup(start, (gsize)(label - start));
		assert_contains(tag, "href=\"/downloads/leftovers\"");
		assert_contains(tag, "aria-current=\"page\"");
	}
	axis_test_reply_clear(&reply);
	/* Nothing was deleted by looking. */
	g_assert_true(g_file_test(old_file, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "2", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);

	/* The Downloads page and the dashboard link to it now. */
	reply = get_as(fx, fx->admin, "/downloads");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "/downloads/leftovers");
	assert_contains(reply.body, "2 files and folders in the download clients");
	axis_test_reply_clear(&reply);
	axis_test_web_read_attention(fx->web);
	reply = get_as(fx, fx->admin, "/");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "<a href=\"/downloads/leftovers\"><span>2 files and folders are left in the download "
		"folders and were never imported.</span></a>");
	axis_test_reply_clear(&reply);

	/* The confirmation, then the deletion: CSRF checked, the box ticked. */
	g_assert_cmpint(g_lstat(old_job, &st), ==, 0);
	ino = g_strdup_printf("%" G_GUINT64_FORMAT, (guint64)st.st_ino);
	confirm = g_strdup_printf("/downloads/leftovers/delete?client=%" G_GINT64_FORMAT
		"&name=Quillfeather.Junction.2014.1080p-MADEUP&inode=%s", fx->client_id, ino);
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_forms_carry_token(reply.body);
	assert_contains(reply.body, "Delete Quillfeather.Junction.2014.1080p-MADEUP for good");
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("client=%" G_GINT64_FORMAT "&name=Quillfeather.Junction.2014.1080p-MADEUP&inode=%s&confirm=yes",
		fx->client_id, ino);
	reply = post_as(fx, fx->admin, NULL, "/downloads/leftovers/delete", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old_file, G_FILE_TEST_IS_REGULAR));
	{
		g_autofree gchar *unticked = g_strdup_printf("client=%" G_GINT64_FORMAT
			"&name=Quillfeather.Junction.2014.1080p-MADEUP&inode=%s", fx->client_id, ino);

		reply = post_as(fx, fx->admin, "/imports/naming", "/downloads/leftovers/delete", unticked);
		g_assert_cmpuint(reply.status, ==, 400);
		axis_test_reply_clear(&reply);
	}
	/* Storage read-only: nothing is deleted. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = post_as(fx, fx->admin, "/imports/naming","/downloads/leftovers/delete", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing was deleted");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = post_as(fx, fx->admin, "/imports/naming","/downloads/leftovers/delete", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "was deleted, with the 1 files and folders in it.");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(old_job, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(category, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(live_file, G_FILE_TEST_IS_REGULAR));

	/* Gone since (deleted already, or by a cleanup of the person's own): said
	 * so on an ordinary page, nothing else touched. */
	reply = post_as(fx, fx->admin, "/imports/naming","/downloads/leftovers/delete", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "was already gone");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "nothing was deleted");
	axis_test_reply_clear(&reply);

	/* What a download accounts for is refused, whatever is posted. */
	g_assert_cmpint(g_lstat(live, &st), ==, 0);
	g_free(form);
	form = g_strdup_printf("client=%" G_GINT64_FORMAT "&name=Saltmarsh.Signal.2019.1080p-MADEUP&inode=%" G_GUINT64_FORMAT
		"&confirm=yes", fx->client_id, (guint64)st.st_ino);
	reply = post_as(fx, fx->admin, "/imports/naming","/downloads/leftovers/delete", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing was deleted: a download Axis follows");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(live_file, G_FILE_TEST_IS_REGULAR));
	/* So is a name that climbs out. */
	g_free(form);
	form = g_strdup_printf("client=%" G_GINT64_FORMAT "&name=..&inode=1&confirm=yes", fx->client_id);
	reply = post_as(fx, fx->admin, "/imports/naming","/downloads/leftovers/delete", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "That is not one entry of a client");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(category, G_FILE_TEST_IS_DIR));

	/* A client that keeps Axis's downloads in no folder of their own: nothing
	 * listed, saying why. */
	axis_test_download_fake_set_category_dir(fx->fake, NULL);
	reply = get_as(fx, fx->admin, "/downloads/leftovers");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "downloads in no folder of their own");
	assert_lacks(reply.body, "Brackwater.Lights.2016.nfo");
	axis_test_reply_clear(&reply);
}

/* The entry @name of the client's folder on the Leftovers list, or %NULL. */
static const AxisImportLeftover *
leftover_named(
	GPtrArray   *folders,
	const gchar *name
){
	guint i;
	guint k;

	for (i = 0; i < folders->len; i++) {
		const AxisImportLeftoverFolder *folder = g_ptr_array_index(folders, i);

		for (k = 0; folder->entries != NULL && k < folder->entries->len; k++) {
			const AxisImportLeftover *entry = g_ptr_array_index(folder->entries, k);

			if (g_strcmp0(entry->name, name) == 0)
				return entry;
		}
	}
	return NULL;
}

static GPtrArray *
leftovers_now(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	GPtrArray *folders = NULL;

	g_assert_true(axis_import_leftovers(fx->import, fx->client_id, TRUE, &folders, &error));
	g_assert_no_error(error);
	return folders;
}

/* Review of import-by-move, finding 3: every download Axis follows at the
 * client that is not finally closed accounts for its entry, by what the client
 * says of it now, before it completes; a torrent left seeding is not a
 * leftover; a name the client uses for a download it has not finished is never
 * offered for deletion; and while a download Axis follows has no place known
 * yet, nothing that could be it is offered. */
static void
test_leftovers_live(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *category = g_build_filename(fx->downloads, "axis", NULL);
	g_autofree gchar *progress = g_build_filename(category, "Tidewater.Hollow.2020.1080p-MADEUP", NULL);
	g_autofree gchar *progress_file = g_build_filename(progress, "Tidewater.Hollow.2020.1080p-MADEUP.mkv", NULL);
	g_autofree gchar *unpack = g_build_filename(category, "_UNPACK_Wren.Crossing.2018.1080p-MADEUP", NULL);
	g_autofree gchar *unpack_file = g_build_filename(unpack, "part.mkv", NULL);
	g_autofree gchar *seeding = g_build_filename(category, "Gorse.Meadow.2015.1080p-MADEUP", NULL);
	g_autofree gchar *seeding_file = g_build_filename(seeding, "Gorse.Meadow.2015.1080p-MADEUP.mkv", NULL);
	g_autofree gchar *old = g_build_filename(category, "Ember.Quay.2012.1080p-MADEUP", NULL);
	g_autofree gchar *old_file = g_build_filename(old, "Ember.Quay.2012.1080p-MADEUP.mkv", NULL);
	g_autofree gchar *download = NULL;
	g_autofree gchar *text = NULL;
	const AxisImportLeftover *entry;
	AxisImportLeftoverOutcome outcome;
	GStatBuf st;

	g_assert_cmpint(g_mkdir_with_parents(progress, 0755), ==, 0);
	g_assert_true(g_file_set_contents(progress_file, "a download in progress", -1, NULL));
	g_assert_cmpint(g_mkdir_with_parents(unpack, 0755), ==, 0);
	g_assert_true(g_file_set_contents(unpack_file, "a job being unpacked", -1, NULL));
	g_assert_cmpint(g_mkdir_with_parents(seeding, 0755), ==, 0);
	g_assert_true(g_file_set_contents(seeding_file, "a torrent left seeding", -1, NULL));
	g_assert_cmpint(g_mkdir_with_parents(old, 0755), ==, 0);
	g_assert_true(g_file_set_contents(old_file, "a download nobody imported", -1, NULL));
	g_assert_true(axis_downloads_add_path_map(fx->downloads_layer, fx->client_id, "/usenet/complete", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);
	axis_test_download_fake_set_category_dir(fx->fake, "/usenet/complete/axis");
	/* In progress: no place recorded, the client says its name. */
	g_free(q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state)"
		" VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'nzo_tide', 'usenet', 'file', 'Tidewater.Hollow.2020.1080p-MADEUP',"
		" 'downloading') RETURNING id", fx->client_id));
	axis_test_download_fake_put(fx->fake, "nzo_tide", "Tidewater.Hollow.2020.1080p-MADEUP", "axis", NULL, "downloading",
		1000, 10, NULL, NULL);
	/* Imported and left seeding. */
	download = q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state,"
		" client_path, volume_id, rel_path) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'hash_gorse', 'torrent', 'magnet',"
		" 'Gorse.Meadow.2015.1080p-MADEUP', 'imported', '/usenet/complete/axis/Gorse.Meadow.2015.1080p-MADEUP',"
		" %" G_GINT64_FORMAT ", 'downloads/axis/Gorse.Meadow.2015.1080p-MADEUP') RETURNING id", fx->client_id,
		fx->volume_id);
	g_free(q(fx, "INSERT INTO import (module, title_label, download_id, source_volume_id, source_path, release_name,"
		" protocol, state, finished_at, client_removal) VALUES ('movies', 'Gorse Meadow (2015)', %s, %" G_GINT64_FORMAT
		", 'downloads/axis/Gorse.Meadow.2015.1080p-MADEUP', 'Gorse.Meadow.2015.1080p-MADEUP', 'torrent', 'imported',"
		" now(), 'kept') RETURNING id", download, fx->volume_id));

	folders = leftovers_now(fx);
	g_assert_null(leftover_named(folders, "Tidewater.Hollow.2020.1080p-MADEUP"));
	g_assert_null(leftover_named(folders, "Gorse.Meadow.2015.1080p-MADEUP"));
	entry = leftover_named(folders, "_UNPACK_Wren.Crossing.2018.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_false(entry->deletable);
	assert_contains(entry->why, "not finished");
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_true(entry->deletable);
	g_clear_pointer(&folders, g_ptr_array_unref);
	/* Nor deleted by asking: the download in progress, the client's own name. */
	g_assert_cmpint(g_lstat(progress, &st), ==, 0);
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "Tidewater.Hollow.2020.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_REFUSED);
	g_clear_pointer(&text, g_free);
	g_assert_cmpint(g_lstat(unpack, &st), ==, 0);
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "_UNPACK_Wren.Crossing.2018.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_REFUSED);
	g_clear_pointer(&text, g_free);
	g_assert_true(g_file_test(progress_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(unpack_file, G_FILE_TEST_IS_REGULAR));

	/* A download Axis follows whose place nobody knows yet (being sent):
	 * nothing that could be it is offered. */
	g_free(q(fx, "INSERT INTO download (client_id, client_name, protocol, source, release_name, state) VALUES (%"
		G_GINT64_FORMAT ", 'SABnzbd', 'usenet', 'file', 'Saltmarsh.Signal.2019.1080p-MADEUP', 'sending') RETURNING id",
		fx->client_id));
	folders = leftovers_now(fx);
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_false(entry->deletable);
	assert_contains(entry->why, "may belong to Saltmarsh.Signal.2019.1080p-MADEUP");
	g_clear_pointer(&folders, g_ptr_array_unref);
	g_assert_cmpint(g_lstat(old, &st), ==, 0);
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "Ember.Quay.2012.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_REFUSED);
	assert_contains(text, "may belong to");
	g_clear_pointer(&text, g_free);
	g_assert_true(g_file_test(old_file, G_FILE_TEST_IS_REGULAR));
	/* Once it is closed (it failed), the old folder may go. */
	g_free(q(fx, "UPDATE download SET state = 'failed' WHERE state = 'sending' RETURNING id"));
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "Ember.Quay.2012.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_DELETED);
	g_assert_false(g_file_test(old, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(progress_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(seeding_file, G_FILE_TEST_IS_REGULAR));
}

/* The category's folder of the fake client, mapped. */
static void
leftover_setup(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_add_path_map(fx->downloads_layer, fx->client_id, "/usenet/complete", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);
	axis_test_download_fake_set_category_dir(fx->fake, "/usenet/complete/axis");
}

/* A folder in it that no download accounts for; its path on disk. */
static gchar *
leftover_folder(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *category = g_build_filename(fx->downloads, "axis", NULL);
	gchar *dir = g_build_filename(category, name, NULL);
	g_autofree gchar *file = g_build_filename(dir, "file.mkv", NULL);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(file, "a leftover", -1, NULL));
	return dir;
}

/* Second review, item 1: when the client's list cannot be had, or holds
 * what Axis could not read, or names a download only a little differently
 * from an entry (by case), nothing that could be it is offered for deletion. */
static void
test_leftovers_unknown(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *old = NULL;
	g_autofree gchar *text = NULL;
	const AxisImportLeftover *entry;
	AxisImportLeftoverOutcome outcome;
	GStatBuf st;

	leftover_setup(fx);
	old = leftover_folder(fx, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_cmpint(g_lstat(old, &st), ==, 0);
	/* The list fails. */
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_LIST_FAILS);
	folders = leftovers_now(fx);
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_false(entry->deletable);
	assert_contains(entry->why, "could not be asked what it has now");
	g_clear_pointer(&folders, g_ptr_array_unref);
	assert_qf(fx, "0", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "Ember.Quay.2012.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_REFUSED);
	g_clear_pointer(&text, g_free);
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_NORMAL);

	/* An item whose place Axis cannot read (a control character in it). */
	axis_test_download_fake_put(fx->fake, "nzo_unreadable", "Odd.Name.2019-MADEUP", "axis", NULL, "downloading", 1000,
		10, "/usenet/complete/axis/Odd\001Name", NULL);
	folders = leftovers_now(fx);
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_false(entry->deletable);
	/* Which entry, and why (review of the fixes, item 7). */
	assert_contains(entry->why, "cannot read");
	assert_contains(entry->why, "nzo_unreadable");
	assert_contains(entry->why, "Odd.Name.2019-MADEUP");
	assert_contains(entry->why, "its place cannot be read exactly");
	g_clear_pointer(&folders, g_ptr_array_unref);
	axis_test_download_fake_drop(fx->fake, "nzo_unreadable");

	/* A download whose name differs from the entry's only by case. */
	axis_test_download_fake_put(fx->fake, "nzo_case", "ember.quay.2012.1080p-madeup", "axis", NULL, "downloading", 1000,
		10, NULL, NULL);
	folders = leftovers_now(fx);
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_false(entry->deletable);
	assert_contains(entry->why, "differ only by case");
	g_clear_pointer(&folders, g_ptr_array_unref);
	axis_test_download_fake_drop(fx->fake, "nzo_case");

	/* Nothing in doubt: it may go. */
	folders = leftovers_now(fx);
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_true(entry->deletable);
	assert_qf(fx, "1", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);
}

/* Second review, item 9: the count the Downloads page and the dashboard show
 * is of what a person can delete: not a job being unpacked; a failed job's
 * folder that its client no longer lists may be deleted, one it still lists
 * is its client's. */
static void
test_leftovers_count(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *old = NULL;
	g_autofree gchar *unpack = NULL;
	g_autofree gchar *failed = NULL;
	const AxisImportLeftover *entry;

	leftover_setup(fx);
	old = leftover_folder(fx, "Ember.Quay.2012.1080p-MADEUP");
	unpack = leftover_folder(fx, "_UNPACK_Wren.Crossing.2018.1080p-MADEUP");
	failed = leftover_folder(fx, "_FAILED_Gull.Rock.2010.1080p-MADEUP");
	folders = leftovers_now(fx);
	assert_qf(fx, "2", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);
	entry = leftover_named(folders, "_UNPACK_Wren.Crossing.2018.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_false(entry->deletable);
	entry = leftover_named(folders, "_FAILED_Gull.Rock.2010.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_true(entry->deletable);
	g_clear_pointer(&folders, g_ptr_array_unref);
	/* The client still lists the failed job: its folder is its own. */
	axis_test_download_fake_put(fx->fake, "nzo_gull", "Gull.Rock.2010.1080p-MADEUP", "axis", NULL, "failed", 1000, 10,
		NULL, NULL);
	folders = leftovers_now(fx);
	g_assert_null(leftover_named(folders, "_FAILED_Gull.Rock.2010.1080p-MADEUP"));
	assert_qf(fx, "1", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);
}

/* Spec (import): an entry of a client's folder for Axis is offered for
 * deletion only when no client and no record accounts for it: every other
 * client whose path mappings reach the folder is asked what it has there, and
 * when one cannot be asked nothing is offered; two clients whose folders for
 * Axis are the same folder, or one holds the other, are refused, the page and
 * the client's test saying why (finding 1 of the stage 2 bug hunt: a torrent
 * still downloading at a second client sharing the folder was offered and
 * deleted as a leftover of the first). */
static void
test_leftovers_other_clients(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *category = g_build_filename(fx->downloads, "axis", NULL);
	g_autofree gchar *torrent = g_build_filename(category, "Tidewater.Hollow.2020.1080p-MADEUP", NULL);
	g_autofree gchar *torrent_file = g_build_filename(torrent, "Tidewater.Hollow.2020.1080p-MADEUP.mkv", NULL);
	g_autofree gchar *old = NULL;
	g_autofree gchar *base = NULL;
	g_autofree gchar *text = NULL;
	g_autofree gchar *second_text = NULL;
	AxisTestDownloadFake *second;
	AxisDownloadClientSpec client;
	AxisDownloadTestResult result;
	const AxisImportLeftover *entry;
	const AxisImportLeftoverFolder *folder;
	AxisImportLeftoverOutcome outcome;
	gint64 second_id = 0;
	GStatBuf st;

	leftover_setup(fx);
	old = leftover_folder(fx, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_cmpint(g_mkdir_with_parents(torrent, 0755), ==, 0);
	g_assert_true(g_file_set_contents(torrent_file, "a torrent still downloading at the other client", -1, NULL));
	/* A second client, a torrent client, whose folder for Axis is the same. */
	second = axis_test_download_fake_new(PASSWORD);
	base = axis_test_download_fake_base(second);
	memset(&client, 0, sizeof(client));
	client.name = "Deluge";
	client.kind = "fixture";
	client.address = base;
	client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client.enabled = TRUE;
	client.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads_layer, 0, &client, &second_id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(fx->downloads_layer, second_id, "/usenet/complete", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);
	axis_test_download_fake_set_category_dir(second, "/usenet/complete/axis");
	/* A torrent of Axis's, in progress there, in that folder. */
	second_text = g_strdup_printf("%" G_GINT64_FORMAT, second_id);
	g_free(q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state)"
		" VALUES (%s, 'Deluge', 'tor_tide', 'torrent', 'magnet', 'Tidewater.Hollow.2020.1080p-MADEUP', 'downloading')"
		" RETURNING id", second_text));
	axis_test_download_fake_put(second, "tor_tide", "Tidewater.Hollow.2020.1080p-MADEUP", "axis", NULL, "downloading",
		1000, 10, "/usenet/complete/axis/Tidewater.Hollow.2020.1080p-MADEUP", NULL);

	/* The same folder for Axis: refused, nothing listed, the page saying why. */
	folders = leftovers_now(fx);
	g_assert_cmpuint(folders->len, ==, 1);
	folder = g_ptr_array_index(folders, 0);
	g_assert_nonnull(folder->problem);
	assert_contains(folder->problem, "not its own");
	assert_contains(folder->problem, "Deluge");
	g_assert_null(leftover_named(folders, "Tidewater.Hollow.2020.1080p-MADEUP"));
	g_assert_null(leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP"));
	g_clear_pointer(&folders, g_ptr_array_unref);
	/* Nor deleted when asked. */
	g_assert_cmpint(g_lstat(torrent, &st), ==, 0);
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "Tidewater.Hollow.2020.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_REFUSED);
	assert_contains(text, "not its own");
	g_clear_pointer(&text, g_free);
	g_assert_true(g_file_test(torrent_file, G_FILE_TEST_IS_REGULAR));
	/* The client's test says so too. */
	g_assert_true(axis_downloads_test_client(fx->downloads_layer, second_id, &result, &error));
	g_assert_no_error(error);
	g_assert_nonnull(result.note);
	assert_contains(result.note, "not its own");
	assert_contains(result.note, "SABnzbd");
	axis_download_test_result_clear(&result);
	/* And each client's page says it with its problems, after its next look. */
	{
		g_autoptr(AxisDownloadClientInfo) info = NULL;
		AxisDownloadPollReport report;

		g_assert_true(axis_downloads_poll_client(fx->downloads_layer, fx->client_id, NULL, &report, &error));
		g_assert_no_error(error);
		g_assert_true(axis_downloads_get_client(fx->downloads_layer, fx->client_id, &info, &error));
		g_assert_nonnull(info->problem);
		assert_contains(info->problem, "not its own");
	}

	/* A folder of its own beside it, but this torrent saved in the first
	 * client's folder (as a client's manual placement can): it accounts for
	 * its entry, and the old folder may go. */
	axis_test_download_fake_set_category_dir(second, "/usenet/complete/torrents");
	folders = leftovers_now(fx);
	folder = g_ptr_array_index(folders, 0);
	g_assert_null(folder->problem);
	{
		g_autoptr(AxisDownloadClientInfo) info = NULL;
		AxisDownloadPollReport report;

		g_assert_true(axis_downloads_poll_client(fx->downloads_layer, fx->client_id, NULL, &report, &error));
		g_assert_true(axis_downloads_get_client(fx->downloads_layer, fx->client_id, &info, &error));
		g_assert_null(info->problem);
	}
	g_assert_null(leftover_named(folders, "Tidewater.Hollow.2020.1080p-MADEUP"));
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_true(entry->deletable);
	g_clear_pointer(&folders, g_ptr_array_unref);
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "Tidewater.Hollow.2020.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_REFUSED);
	g_clear_pointer(&text, g_free);
	g_assert_true(g_file_test(torrent_file, G_FILE_TEST_IS_REGULAR));

	/* The second client cannot be asked: nothing is offered. */
	axis_test_download_fake_set_mode(second, AXIS_TEST_DOWNLOAD_LIST_FAILS);
	folders = leftovers_now(fx);
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_false(entry->deletable);
	assert_contains(entry->why, "Deluge");
	g_clear_pointer(&folders, g_ptr_array_unref);
	g_assert_cmpint(g_lstat(old, &st), ==, 0);
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "Ember.Quay.2012.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_REFUSED);
	g_clear_pointer(&text, g_free);
	g_assert_true(g_file_test(old, G_FILE_TEST_IS_DIR));

	/* Answering again: the old folder goes, the torrent's stays. */
	axis_test_download_fake_set_mode(second, AXIS_TEST_DOWNLOAD_NORMAL);
	g_assert_true(axis_import_leftover_delete(fx->import, fx->client_id, "Ember.Quay.2012.1080p-MADEUP",
		(guint64)st.st_ino, &outcome, &text, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_LEFTOVER_DELETED);
	g_assert_false(g_file_test(old, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(torrent_file, G_FILE_TEST_IS_REGULAR));
	axis_test_download_fake_free(second);
}

/* Review of the fixes, items 1, 4, 7 and 8: whether anything of a client's is
 * at a path is asked of every client configured, one switched off in Axis
 * too; a torrent a person took over (moved to a category of their own, so its
 * download is gone to Axis, imported by hardlink and left at its client) is
 * accounted for whatever its download's state says; an entry Axis cannot read
 * is named, with why; another client whose folder for Axis cannot be worked
 * out makes nothing deletable, the page and the client's page saying so; and
 * the client's page stops saying so once the client has no folder of its own
 * (the Leftovers page then says that). */
static void
test_leftovers_taken_over(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *old = NULL;
	g_autofree gchar *taken = NULL;
	g_autofree gchar *elsewhere = NULL;
	g_autofree gchar *download = NULL;
	g_autofree gchar *base = NULL;
	AxisTestDownloadFake *second;
	AxisDownloadClientSpec client;
	const AxisImportLeftover *entry;
	const AxisImportLeftoverFolder *folder;
	gint64 second_id = 0;

	leftover_setup(fx);
	old = leftover_folder(fx, "Ember.Quay.2012.1080p-MADEUP");
	taken = leftover_folder(fx, "Gorse.Meadow.2015.1080p-MADEUP");
	elsewhere = leftover_folder(fx, "Tidewater.Hollow.2020.1080p-MADEUP");
	/* A torrent a person moved to a category of their own after it was
	 * imported by hardlink: its download gone to Axis, its import keeping it
	 * at its client. */
	download = q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state,"
		" client_path, volume_id, rel_path, finished_at) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'hash_gorse',"
		" 'torrent', 'magnet', 'Gorse.Meadow.2015.1080p-MADEUP', 'gone',"
		" '/usenet/complete/axis/Gorse.Meadow.2015.1080p-MADEUP', %" G_GINT64_FORMAT ","
		" 'downloads/axis/Gorse.Meadow.2015.1080p-MADEUP', now()) RETURNING id", fx->client_id, fx->volume_id);
	g_free(q(fx, "INSERT INTO import (module, title_label, download_id, source_volume_id, source_path, release_name,"
		" protocol, state, finished_at, client_removal) VALUES ('movies', 'Gorse Meadow (2015)', %s, %" G_GINT64_FORMAT
		", 'downloads/axis/Gorse.Meadow.2015.1080p-MADEUP', 'Gorse.Meadow.2015.1080p-MADEUP', 'torrent', 'imported',"
		" now(), 'kept') RETURNING id", download, fx->volume_id));
	/* A second client, switched off in Axis, its program still running, with
	 * a download of another program's in the first client's folder. */
	second = axis_test_download_fake_new(PASSWORD);
	base = axis_test_download_fake_base(second);
	memset(&client, 0, sizeof(client));
	client.name = "Deluge";
	client.kind = "fixture";
	client.address = base;
	client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client.enabled = FALSE;
	client.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads_layer, 0, &client, &second_id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(fx->downloads_layer, second_id, "/usenet/complete", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);
	axis_test_download_fake_set_category_dir(second, "/usenet/complete/torrents");
	axis_test_download_fake_put(second, "tor_tide", "Tidewater.Hollow.2020.1080p-MADEUP", "tv", NULL, "completed",
		1000, 1000, "/usenet/complete/axis/Tidewater.Hollow.2020.1080p-MADEUP", NULL);

	/* The taken-over torrent and the switched-off client's download are not
	 * leftovers; the old folder is. */
	folders = leftovers_now(fx);
	folder = g_ptr_array_index(folders, 0);
	g_assert_null(folder->problem);
	g_assert_null(leftover_named(folders, "Gorse.Meadow.2015.1080p-MADEUP"));
	g_assert_null(leftover_named(folders, "Tidewater.Hollow.2020.1080p-MADEUP"));
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_true(entry->deletable);
	g_clear_pointer(&folders, g_ptr_array_unref);

	/* An entry of the client's that Axis reads by its identifier only: the
	 * page says which, and why. */
	axis_test_download_fake_put(fx->fake, "nzo_odd", "Odd.Entry.2019-MADEUP", "axis", NULL, "downloading", 1000, 10,
		NULL, NULL);
	axis_test_download_fake_set_unreadable(fx->fake, "nzo_odd", "it has no name Axis can read");
	folders = leftovers_now(fx);
	entry = leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP");
	g_assert_nonnull(entry);
	g_assert_false(entry->deletable);
	assert_contains(entry->why, "nzo_odd");
	assert_contains(entry->why, "it has no name Axis can read");
	g_clear_pointer(&folders, g_ptr_array_unref);
	axis_test_download_fake_drop(fx->fake, "nzo_odd");

	/* The second client keeps Axis's downloads in no folder of their own: it
	 * may keep them in this one, so nothing is listed, and both pages say so. */
	axis_test_download_fake_set_category_dir(second, NULL);
	folders = leftovers_now(fx);
	folder = g_ptr_array_index(folders, 0);
	g_assert_nonnull(folder->problem);
	assert_contains(folder->problem, "may not be its own");
	assert_contains(folder->problem, "Deluge");
	g_assert_null(leftover_named(folders, "Ember.Quay.2012.1080p-MADEUP"));
	g_clear_pointer(&folders, g_ptr_array_unref);
	{
		g_autoptr(AxisDownloadClientInfo) info = NULL;
		AxisDownloadPollReport report;

		g_assert_true(axis_downloads_poll_client(fx->downloads_layer, fx->client_id, NULL, &report, &error));
		g_assert_no_error(error);
		g_assert_true(axis_downloads_get_client(fx->downloads_layer, fx->client_id, &info, &error));
		g_assert_nonnull(info->problem);
		assert_contains(info->problem, "may not be its own");
	}

	/* The first client keeps Axis's downloads in no folder of their own any
	 * more: the Leftovers page says that, and its page no longer says the
	 * folder is shared. */
	axis_test_download_fake_set_category_dir(fx->fake, NULL);
	folders = leftovers_now(fx);
	folder = g_ptr_array_index(folders, 0);
	g_assert_nonnull(folder->problem);
	assert_contains(folder->problem, "no folder of their own");
	g_clear_pointer(&folders, g_ptr_array_unref);
	{
		g_autoptr(AxisDownloadClientInfo) info = NULL;
		AxisDownloadPollReport report;

		g_assert_true(axis_downloads_poll_client(fx->downloads_layer, fx->client_id, NULL, &report, &error));
		g_assert_no_error(error);
		g_assert_true(axis_downloads_get_client(fx->downloads_layer, fx->client_id, &info, &error));
		g_assert_true(info->problem == NULL || strstr(info->problem, "may not be its own") == NULL);
	}
	axis_test_download_fake_free(second);
}

/* Spec (import): a download the client names but whose place it does not say
 * accounts for the entry of exactly its name, white space and all (finding 5
 * of the stage 2 bug hunt: its name was compared cleaned, white space
 * collapsed, so a folder of its name with two spaces in it was offered). */
static void
test_leftovers_exact_names(Fixture *fx, gconstpointer data)
{
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *spaced = NULL;
	const AxisImportLeftover *entry;

	leftover_setup(fx);
	spaced = leftover_folder(fx, "Saltmarsh  Signal (2019)");
	g_free(q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state)"
		" VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'nzo_salt', 'usenet', 'file', 'Saltmarsh  Signal (2019)',"
		" 'downloading') RETURNING id", fx->client_id));
	/* No path: the fixture client says no place of it. */
	axis_test_download_fake_put(fx->fake, "nzo_salt", "Saltmarsh  Signal (2019)", "axis", NULL, "downloading", 1000,
		10, NULL, NULL);
	folders = leftovers_now(fx);
	entry = leftover_named(folders, "Saltmarsh  Signal (2019)");
	g_assert_null(entry);
}

/* ── Leftovers: deleting many (leftovers-delete-all) ────────────── */

/* An empty folder in the client's folder for Axis; its path on disk. */
static gchar *
leftover_empty(
	Fixture     *fx,
	const gchar *name
){
	g_autofree gchar *category = g_build_filename(fx->downloads, "axis", NULL);
	gchar *dir = g_build_filename(category, name, NULL);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	return dir;
}

/* The review's identifier in a review page's form, or %NULL. */
static gchar *
review_of(const gchar *body)
{
	g_autoptr(GRegex) after = g_regex_new("name=\"review\"[^>]*value=\"([0-9a-f]{32})\"", 0, 0, NULL);
	g_autoptr(GRegex) before = g_regex_new("value=\"([0-9a-f]{32})\"[^>]*name=\"review\"", 0, 0, NULL);
	g_autoptr(GMatchInfo) first = NULL;
	g_autoptr(GMatchInfo) second = NULL;

	if (g_regex_match(after, body, 0, &first))
		return g_match_info_fetch(first, 1);
	if (g_regex_match(before, body, 0, &second))
		return g_match_info_fetch(second, 1);
	return NULL;
}

/* Opens the review of @what ("empty" or "all") at the client as an
 * administrator; its identifier. */
static gchar *
open_review(
	Fixture     *fx,
	const gchar *what
){
	g_autofree gchar *path = g_strdup_printf("/downloads/leftovers/delete-many?client=%" G_GINT64_FORMAT "&what=%s",
		fx->client_id, what);
	AxisTestReply reply;
	gchar *id;

	/* The review's time is on the system's clock tick: what was made
	 * before it must be older than that tick. */
	g_usleep(20000);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	id = review_of(reply.body);
	if (id == NULL)
		g_error("no review in:\n%s", reply.body);
	axis_test_reply_clear(&reply);
	return id;
}

/* Posts the confirmation of the review @id, ticked, with the CSRF field. */
static AxisTestReply
confirm_review(
	Fixture     *fx,
	const gchar *cookie,
	gint64       client_id,
	const gchar *what,
	const gchar *id
){
	g_autofree gchar *form = g_strdup_printf("client=%" G_GINT64_FORMAT "&what=%s&review=%s&confirm=yes", client_id,
		what, id);

	return post_as(fx, cookie, "/imports/naming", "/downloads/leftovers/delete-many", form);
}

/* (Tests) A file put into the folder of inode leftover_race_inode once every
 * rule let it go, right before its removal: as another program might. */
static guint64 leftover_race_inode;
static gchar *leftover_race_file;

static AxisImportHookVerdict
leftover_race_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	if (g_strcmp0(step, "leftover_checked") == 0 && (guint64)file_id == leftover_race_inode &&
	    leftover_race_file != NULL)
		g_assert_true(g_file_set_contents(leftover_race_file, "arrived just now", -1, NULL));
	return AXIS_IMPORT_HOOK_GO;
}

/* Spec (import): the list offers "Delete the empty folders" and "Delete every
 * leftover that can be deleted" with what each would delete; each review
 * shows the client, its folder, the disk, the number and the size and the
 * entries by name, and writes nothing, not even the count; a user who is not
 * an administrator is refused the review and the post. */
static void
test_leftovers_many_review(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *alder = NULL;
	g_autofree gchar *bramble = NULL;
	g_autofree gchar *cinder = NULL;
	g_autofree gchar *dunmore = NULL;
	g_autofree gchar *loose = g_build_filename(fx->downloads, "axis", "Eskerfield.2009.nfo", NULL);
	g_autofree gchar *empty_path = NULL;
	g_autofree gchar *all_path = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	leftover_setup(fx);
	alder = leftover_empty(fx, "Alder.Run.2001.720p-MADEUP");
	bramble = leftover_empty(fx, "Bramble.Cove.2003.1080p-MADEUP");
	cinder = leftover_empty(fx, "Cinder.Fell.2005.1080p-MADEUP");
	dunmore = leftover_folder(fx, "Dunmore.Wake.2007.1080p-MADEUP");
	g_assert_true(g_file_set_contents(loose, "a loose nfo", -1, NULL));

	/* The list offers both, with their counts. */
	reply = get_as(fx, fx->admin, "/downloads/leftovers");
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("leftovers-many.html", reply.body);
	assert_contains(reply.body, "Delete the empty folders (3)");
	assert_contains(reply.body, "Delete every leftover that can be deleted (5, 21 bytes)");
	assert_contains(reply.body, "action=\"/downloads/leftovers/delete-many\"");
	assert_contains(reply.body, "value=\"empty\"");
	assert_contains(reply.body, "value=\"all\"");
	assert_forms_carry_token(reply.body);
	axis_test_reply_clear(&reply);

	/* Not for a viewer. */
	empty_path = g_strdup_printf("/downloads/leftovers/delete-many?client=%" G_GINT64_FORMAT "&what=empty",
		fx->client_id);
	all_path = g_strdup_printf("/downloads/leftovers/delete-many?client=%" G_GINT64_FORMAT "&what=all", fx->client_id);
	reply = get_as(fx, fx->viewer, empty_path);
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);

	/* The review of the empty folders: what would go, and nothing written. */
	g_free(q(fx, "UPDATE download_client SET leftover_count = 41 WHERE id = %" G_GINT64_FORMAT " RETURNING id",
		fx->client_id));
	reply = get_as(fx, fx->admin, empty_path);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("leftovers-many-review.html", reply.body);
	axis_test_web_assert_tables(reply.body);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	assert_contains(reply.body, "Delete the empty folders");
	assert_contains(reply.body, "/usenet/complete/axis");
	assert_contains(reply.body, "Disk one");
	assert_contains(reply.body, "Alder.Run.2001.720p-MADEUP");
	assert_contains(reply.body, "Bramble.Cove.2003.1080p-MADEUP");
	assert_contains(reply.body, "Cinder.Fell.2005.1080p-MADEUP");
	assert_lacks(reply.body, "Dunmore.Wake");
	assert_lacks(reply.body, "Eskerfield");
	assert_contains(reply.body, "cannot be undone");
	assert_contains(reply.body, "Delete these 3 empty folders for good");
	id = review_of(reply.body);
	g_assert_nonnull(id);
	axis_test_reply_clear(&reply);
	/* Every leftover that can be deleted. */
	reply = get_as(fx, fx->admin, all_path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Delete every leftover that can be deleted");
	assert_contains(reply.body, "Dunmore.Wake.2007.1080p-MADEUP");
	assert_contains(reply.body, "Eskerfield.2009.nfo");
	assert_contains(reply.body, "21 bytes");
	assert_contains(reply.body, "Delete these 5 leftovers for good");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(alder, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(bramble, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(cinder, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(dunmore, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(loose, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "41", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);

	/* A viewer's post is refused and deletes nothing. */
	form = g_strdup_printf("client=%" G_GINT64_FORMAT "&what=empty&review=%s&confirm=yes", fx->client_id, id);
	reply = post_as(fx, fx->viewer, "/", "/downloads/leftovers/delete-many", form);
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(alder, G_FILE_TEST_IS_DIR));

	/* The administrator's confirmation deletes the three. */
	reply = confirm_review(fx, fx->admin, fx->client_id, "empty", id);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The 3 empty folders were deleted.");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(alder, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(bramble, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(cinder, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(dunmore, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(loose, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "2", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);
}

/* Spec (import): "Delete the empty folders" deletes the empty folders that were
 * reviewed and nothing else: a folder that got a file after the review, or as
 * Axis came to it (one rmdir, which the system refuses for a folder that holds
 * anything), stays with its file, an empty folder made after the review
 * stays, and a folder with a file in it was never in the review; the page
 * counts each and says what is left. */
static void
test_leftovers_many_empty(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *alder = NULL;
	g_autofree gchar *bramble = NULL;
	g_autofree gchar *cinder = NULL;
	g_autofree gchar *dunmore = NULL;
	g_autofree gchar *fennel = NULL;
	g_autofree gchar *bramble_file = NULL;
	g_autofree gchar *cinder_file = NULL;
	g_autofree gchar *dunmore_file = NULL;
	g_autofree gchar *id = NULL;
	AxisTestReply reply;
	GStatBuf st;

	leftover_setup(fx);
	alder = leftover_empty(fx, "Alder.Run.2001.720p-MADEUP");
	bramble = leftover_empty(fx, "Bramble.Cove.2003.1080p-MADEUP");
	cinder = leftover_empty(fx, "Cinder.Fell.2005.1080p-MADEUP");
	dunmore = leftover_folder(fx, "Dunmore.Wake.2007.1080p-MADEUP");
	dunmore_file = g_build_filename(dunmore, "file.mkv", NULL);
	id = open_review(fx, "empty");

	/* After the review: one gets a file, and a new empty folder appears. */
	bramble_file = g_build_filename(bramble, "arrived.nfo", NULL);
	g_assert_true(g_file_set_contents(bramble_file, "arrived after the review", -1, NULL));
	fennel = leftover_empty(fx, "Fennel.Point.2011.1080p-MADEUP");
	/* And one gets a file as Axis comes to it, after every rule let it go. */
	g_assert_cmpint(g_lstat(cinder, &st), ==, 0);
	cinder_file = g_build_filename(cinder, "arrived.mkv", NULL);
	leftover_race_inode = (guint64)st.st_ino;
	leftover_race_file = cinder_file;
	axis_import_set_hook(fx->import, leftover_race_hook, NULL);
	reply = confirm_review(fx, fx->admin, fx->client_id, "empty", id);
	axis_import_set_hook(fx->import, NULL, NULL);
	leftover_race_file = NULL;
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("leftovers-many-empty-done.html", reply.body);
	assert_csp_clean(reply.body);
	assert_contains(reply.body, "1 of the 3 empty folders was deleted.");
	assert_contains(reply.body, "2 are not empty folders now. They were left with what is in them.");
	assert_contains(reply.body, "Left at SABnzbd: 4 files and folders that belong to no download and no import.");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(alder, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(bramble_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(cinder_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(dunmore_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(fennel, G_FILE_TEST_IS_DIR));
	assert_qf(fx, "4", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);
}

/* Spec (import): "Delete every leftover that can be deleted" deletes what was
 * reviewed, each entry through the deletion of one entry, asked again: one
 * that became a download's after the review is left and said to be in use,
 * a folder that got a file after the review is left as changed, one that
 * appeared after the review stays, and the page counts each. */
static void
test_leftovers_many_all(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *gorse = NULL;
	g_autofree gchar *heron = NULL;
	g_autofree gchar *juniper = NULL;
	g_autofree gchar *kestrel = NULL;
	g_autofree gchar *heron_file = NULL;
	g_autofree gchar *kestrel_file = NULL;
	g_autofree gchar *loose = g_build_filename(fx->downloads, "axis", "Ivybridge.Lane.2013.nfo", NULL);
	g_autofree gchar *osier = NULL;
	g_autofree gchar *osier_added = NULL;
	g_autofree gchar *id = NULL;
	AxisTestReply reply;

	leftover_setup(fx);
	gorse = leftover_folder(fx, "Gorse.Meadow.2015.1080p-MADEUP");
	heron = leftover_folder(fx, "Heron.Bight.2017.1080p-MADEUP");
	heron_file = g_build_filename(heron, "file.mkv", NULL);
	juniper = leftover_empty(fx, "Juniper.Tor.2019.1080p-MADEUP");
	osier = leftover_folder(fx, "Osier.Reach.2023.1080p-MADEUP");
	osier_added = g_build_filename(osier, "arrived.srt", NULL);
	g_assert_true(g_file_set_contents(loose, "a loose nfo", -1, NULL));
	id = open_review(fx, "all");

	/* After the review: one gets a file of its own, which changes it (later
	 * than the system's clock tick, so that its time of change is another). */
	g_usleep(20000);
	g_assert_true(g_file_set_contents(osier_added, "arrived after the review", -1, NULL));
	/* One becomes a download's, and another appears. */
	g_free(q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name, state,"
		" client_path, volume_id, rel_path) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', 'nzo_heron', 'usenet', 'file',"
		" 'Heron.Bight.2017.1080p-MADEUP', 'completed', '/usenet/complete/axis/Heron.Bight.2017.1080p-MADEUP',"
		" %" G_GINT64_FORMAT ", 'downloads/axis/Heron.Bight.2017.1080p-MADEUP') RETURNING id", fx->client_id,
		fx->volume_id));
	kestrel = leftover_folder(fx, "Kestrel.Ford.2021.1080p-MADEUP");
	kestrel_file = g_build_filename(kestrel, "file.mkv", NULL);

	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("leftovers-many-all-done.html", reply.body);
	assert_csp_clean(reply.body);
	assert_contains(reply.body, "3 of the 5 files and folders reviewed were deleted, 21 bytes in all.");
	assert_contains(reply.body, "1 is in use: a download Axis follows, or an import still open, is in it or around it "
		"now. It was left.");
	assert_contains(reply.body, "Heron.Bight.2017.1080p-MADEUP");
	assert_contains(reply.body, "1 changed after the review. It was left.");
	assert_contains(reply.body, "Osier.Reach.2023.1080p-MADEUP changed since the review");
	assert_contains(reply.body, "Left at SABnzbd: 2 files and folders that belong to no download and no import.");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(gorse, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(juniper, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(loose, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(heron_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(kestrel_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(osier_added, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "2", "SELECT leftover_count FROM download_client WHERE id = %" G_GINT64_FORMAT, fx->client_id);
}

/* Spec (import): what stops the whole folder at the post stops the deletion of
 * many before anything goes, the page saying why: the client cannot be asked
 * what it has, storage is read-only, another client keeps Axis's downloads in
 * the same folder. */
static void
test_leftovers_many_blocks(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *old = NULL;
	g_autofree gchar *old_file = NULL;
	g_autofree gchar *gull = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *base = NULL;
	AxisTestDownloadFake *second;
	AxisDownloadClientSpec client;
	gint64 second_id = 0;
	AxisTestReply reply;

	leftover_setup(fx);
	old = leftover_folder(fx, "Ember.Quay.2012.1080p-MADEUP");
	old_file = g_build_filename(old, "file.mkv", NULL);
	gull = leftover_empty(fx, "Gull.Rock.2010.1080p-MADEUP");

	/* The client cannot be asked what it has any more. */
	id = open_review(fx, "all");
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_LIST_FAILS);
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("leftovers-many-blocked.html", reply.body);
	assert_contains(reply.body, "Nothing was deleted: ");
	assert_contains(reply.body, "could not be asked what it has now");
	/* Said once: it stopped at the first. */
	assert_lacks(reply.body, "Axis stopped before");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(gull, G_FILE_TEST_IS_DIR));
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_NORMAL);

	/* Storage read-only since the review. */
	g_free(id);
	id = open_review(fx, "all");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing was deleted: ");
	assert_contains(reply.body, "Read-only storage is on");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(gull, G_FILE_TEST_IS_DIR));
	/* Nor offered while it is. */
	reply = get_as(fx, fx->admin, "/downloads/leftovers");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Delete every leftover that can be deleted (");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;

	/* Another client keeps Axis's downloads in the same folder since. */
	g_free(id);
	id = open_review(fx, "empty");
	second = axis_test_download_fake_new(PASSWORD);
	base = axis_test_download_fake_base(second);
	memset(&client, 0, sizeof(client));
	client.name = "Deluge";
	client.kind = "fixture";
	client.address = base;
	client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client.enabled = TRUE;
	client.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads_layer, 0, &client, &second_id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(fx->downloads_layer, second_id, "/usenet/complete", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);
	axis_test_download_fake_set_category_dir(second, "/usenet/complete/axis");
	reply = confirm_review(fx, fx->admin, fx->client_id, "empty", id);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing was deleted: ");
	assert_contains(reply.body, "not its own");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(gull, G_FILE_TEST_IS_DIR));
	axis_test_download_fake_free(second);
}

/* Spec (import): a confirmation is bound to its review: one that names no
 * review kept (made up, or confirmed already), or a review of another client,
 * of the other action or of another person, is refused and deletes nothing;
 * so is one without the CSRF field, and one not ticked. */
static void
test_leftovers_many_stale(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *old = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *other = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	leftover_setup(fx);
	old = leftover_folder(fx, "Ember.Quay.2012.1080p-MADEUP");

	/* Made up. */
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", "0123456789abcdef0123456789abcdef");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "this review is not current");
	axis_test_reply_clear(&reply);

	id = open_review(fx, "all");
	/* The other action, another client, another person. */
	reply = confirm_review(fx, fx->admin, fx->client_id, "empty", id);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "does not belong to the review it names");
	axis_test_reply_clear(&reply);
	reply = confirm_review(fx, fx->admin, fx->client_id + 1000, "all", id);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "does not belong to the review it names");
	axis_test_reply_clear(&reply);
	other = axis_web_auth_open_test_session(fx->auth, "second", AXIS_USER_ROLE_ADMIN);
	reply = confirm_review(fx, other, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "does not belong to the review it names");
	axis_test_reply_clear(&reply);
	/* Without the CSRF field; not ticked. */
	form = g_strdup_printf("client=%" G_GINT64_FORMAT "&what=all&review=%s&confirm=yes", fx->client_id, id);
	reply = post_as(fx, fx->admin, NULL, "/downloads/leftovers/delete-many", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("client=%" G_GINT64_FORMAT "&what=all&review=%s", fx->client_id, id);
	reply = post_as(fx, fx->admin, "/imports/naming", "/downloads/leftovers/delete-many", form);
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old, G_FILE_TEST_IS_DIR));

	/* Confirmed by the person who made it: once. */
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The file or folder reviewed was deleted, 10 bytes.");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(old, G_FILE_TEST_EXISTS));
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "this review is not current");
	axis_test_reply_clear(&reply);
}

/* The deletion of what was reviewed, by itself: no entry is begun after the
 * deadline or once Axis is stopping, and an entry deleted by something else
 * since the review is counted as gone. */
static void
test_leftovers_many_report(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GCancellable) stopping = g_cancellable_new();
	g_autofree gchar *larch = NULL;
	g_autofree gchar *moss = NULL;
	g_autofree gchar *moss_file = NULL;
	g_autofree gchar *nettle = NULL;
	AxisImportLeftoverFolder *reviewed = NULL;
	AxisImportLeftoversReport report;

	leftover_setup(fx);
	larch = leftover_folder(fx, "Larch.Bay.2004.1080p-MADEUP");
	moss = leftover_folder(fx, "Moss.Ridge.2006.1080p-MADEUP");
	moss_file = g_build_filename(moss, "file.mkv", NULL);
	nettle = leftover_empty(fx, "Nettle.Holm.2008.1080p-MADEUP");
	g_usleep(20000);
	g_assert_true(axis_import_leftovers_review(fx->import, fx->client_id, FALSE, &reviewed, &error));
	g_assert_no_error(error);
	g_assert_nonnull(reviewed);
	g_assert_cmpuint(reviewed->entries->len, ==, 3);

	/* The time is up before the first. */
	axis_import_leftovers_delete_reviewed(fx->import, reviewed, FALSE, 1, NULL, &report);
	g_assert_cmpuint(report.not_reached, ==, 3);
	g_assert_cmpuint(report.deleted, ==, 0);
	g_assert_nonnull(report.stopped);
	axis_import_leftovers_report_clear(&report);
	/* Axis is stopping. */
	g_cancellable_cancel(stopping);
	axis_import_leftovers_delete_reviewed(fx->import, reviewed, FALSE, 0, stopping, &report);
	g_assert_cmpuint(report.not_reached, ==, 3);
	axis_import_leftovers_report_clear(&report);
	g_assert_true(g_file_test(larch, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(moss, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(nettle, G_FILE_TEST_IS_DIR));

	/* One deleted by something else since the review. */
	g_assert_cmpint(g_remove(moss_file), ==, 0);
	g_assert_cmpint(g_rmdir(moss), ==, 0);
	axis_import_leftovers_delete_reviewed(fx->import, reviewed, FALSE, 0, NULL, &report);
	g_assert_cmpuint(report.deleted, ==, 2);
	g_assert_cmpuint(report.gone, ==, 1);
	g_assert_cmpuint(report.not_reached, ==, 0);
	g_assert_null(report.stopped);
	axis_import_leftovers_report_clear(&report);
	g_assert_false(g_file_test(larch, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(nettle, G_FILE_TEST_EXISTS));
	axis_import_leftover_folder_free(reviewed);
}

/* ── Leftovers: deleting many, the second review's findings ─────── */

/* Written to in place with its modification time put back: only its change
 * time shows it. */
static void
write_in_place(const gchar *path)
{
	struct timespec times[2];
	struct stat st;
	FILE *file;

	g_assert_cmpint(stat(path, &st), ==, 0);
	times[0] = st.st_atim;
	times[1] = st.st_mtim;
	file = fopen(path, "ab");
	g_assert_nonnull(file);
	fputs("more", file);
	g_assert_cmpint(fclose(file), ==, 0);
	g_assert_cmpint(utimensat(AT_FDCWD, path, times, 0), ==, 0);
}

/* A file at @path with the given content and a modification time of the
 * epoch. */
static void
write_epoch(
	const gchar *path,
	const gchar *content
){
	struct timespec times[2];

	g_assert_true(g_file_set_contents(path, content, -1, NULL));
	times[0].tv_sec = 0;
	times[0].tv_nsec = 0;
	times[1] = times[0];
	g_assert_cmpint(utimensat(AT_FDCWD, path, times, 0), ==, 0);
}

/* (Tests) What the hook does once every rule let an entry go: hold the run
 * until the test lets it go; stop the client from answering; or put a file
 * where a folder was. */
static gint leftover_hold;	/* 1 armed, 2 held, 3 let go (atomic) */
static gint leftover_stop_asking;	/* 1: the client's list fails from now on (atomic) */
static AxisTestDownloadFake *leftover_stop_fake;
static guint64 leftover_swap_inode;
static gchar *leftover_swap_path;

static AxisImportHookVerdict
leftover_many_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	if (g_strcmp0(step, "leftover_checked") != 0)
		return AXIS_IMPORT_HOOK_GO;
	if (g_atomic_int_compare_and_exchange(&leftover_hold, 1, 2)) {
		guint i;

		for (i = 0; i < 1000 && g_atomic_int_get(&leftover_hold) != 3; i++)
			g_usleep(10000);
	}
	if (g_atomic_int_compare_and_exchange(&leftover_stop_asking, 1, 0))
		axis_test_download_fake_set_mode(leftover_stop_fake, AXIS_TEST_DOWNLOAD_LIST_FAILS);
	if (leftover_swap_path != NULL && (guint64)file_id == leftover_swap_inode) {
		g_assert_cmpint(g_rmdir(leftover_swap_path), ==, 0);
		g_assert_true(g_file_set_contents(leftover_swap_path, "a file now", -1, NULL));
	}
	return AXIS_IMPORT_HOOK_GO;
}

/* Spec (import): what Axis comes to delete is the folder as it was
 * reviewed, all of it: a name added deep inside, a file written to in place
 * (its modification time put back), or a file written to after the review
 * leaves it whole, said as changed since the review; what did not change goes,
 * and a file whose modification time is the epoch is looked at as well. */
static void
test_leftovers_many_deeper(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *tamarisk = NULL;
	g_autofree gchar *tamarisk_sub = NULL;
	g_autofree gchar *tamarisk_new = NULL;
	g_autofree gchar *tamarisk_old = NULL;
	g_autofree gchar *willow = NULL;
	g_autofree gchar *willow_file = NULL;
	g_autofree gchar *yarrow = NULL;
	g_autofree gchar *aster = g_build_filename(fx->downloads, "axis", "Aster.2001.nfo", NULL);
	g_autofree gchar *briar = g_build_filename(fx->downloads, "axis", "Briar.2002.nfo", NULL);
	g_autofree gchar *cedar = g_build_filename(fx->downloads, "axis", "Cedar.2003.nfo", NULL);
	g_autofree gchar *zinnia = g_build_filename(fx->downloads, "axis", "Zinnia.2004.nfo", NULL);
	g_autofree gchar *id = NULL;
	AxisTestReply reply;

	leftover_setup(fx);
	tamarisk = leftover_folder(fx, "Tamarisk.Run.2001.1080p-MADEUP");
	tamarisk_sub = g_build_filename(tamarisk, "Sub", "Deeper", NULL);
	tamarisk_old = g_build_filename(tamarisk_sub, "old.nfo", NULL);
	tamarisk_new = g_build_filename(tamarisk_sub, "new.nfo", NULL);
	g_assert_cmpint(g_mkdir_with_parents(tamarisk_sub, 0755), ==, 0);
	g_assert_true(g_file_set_contents(tamarisk_old, "old", -1, NULL));
	willow = leftover_folder(fx, "Willow.Bend.2002.1080p-MADEUP");
	willow_file = g_build_filename(willow, "file.mkv", NULL);
	yarrow = leftover_folder(fx, "Yarrow.Gap.2003.1080p-MADEUP");
	g_assert_true(g_file_set_contents(aster, "a loose file", -1, NULL));
	write_epoch(briar, "epoch");
	g_assert_true(g_file_set_contents(cedar, "another loose file", -1, NULL));
	g_assert_true(g_file_set_contents(zinnia, "untouched", -1, NULL));
	id = open_review(fx, "all");

	/* After the review: a name added two folders deep (the folder's own
	 * time of modification is as it was); a file inside written to in
	 * place, and loose ones too; one with the epoch for its time left alone. */
	g_assert_true(g_file_set_contents(tamarisk_new, "arrived", -1, NULL));
	write_in_place(willow_file);
	write_in_place(aster);
	g_assert_cmpint(g_remove(cedar), ==, 0);
	g_assert_true(g_file_set_contents(cedar, "replaced", -1, NULL));

	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "3 of the 7 files and folders reviewed were deleted");
	assert_contains(reply.body, "4 changed after the review. They were left.");
	assert_contains(reply.body, "changed since the review");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(tamarisk_new, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(tamarisk_old, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(willow_file, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(aster, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(cedar, G_FILE_TEST_IS_REGULAR));
	g_assert_false(g_file_test(yarrow, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(briar, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(zinnia, G_FILE_TEST_EXISTS));
}

/* Spec (import): the folder for Axis that a review was of is the one that is
 * deleted from, and no other: when the client's folder is another one by
 * the confirmation, nothing is deleted. */
static void
test_leftovers_many_folder_moved(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *old = NULL;
	g_autofree gchar *other = g_build_filename(fx->downloads, "other", NULL);
	g_autofree gchar *old_file = NULL;
	g_autofree gchar *id = NULL;
	AxisTestReply reply;

	leftover_setup(fx);
	old = leftover_folder(fx, "Ember.Quay.2012.1080p-MADEUP");
	old_file = g_build_filename(old, "file.mkv", NULL);
	id = open_review(fx, "all");
	g_assert_cmpint(g_mkdir_with_parents(other, 0755), ==, 0);
	axis_test_download_fake_set_category_dir(fx->fake, "/usenet/complete/other");
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing was deleted: ");
	assert_contains(reply.body, "not the folder that was reviewed");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old_file, G_FILE_TEST_IS_REGULAR));
}

/* Spec (import): a second confirmation for a client with a run going is
 * refused with 409 and its review is kept; a confirmation Axis cannot take
 * (busy) is refused with 503 and its review is kept; both can be confirmed
 * afterwards. */
typedef struct
{
	gboolean  done;
	GBytes   *body;
	guint     status;
} Waiting;

static void
waiting_done(
	GObject      *source,
	GAsyncResult *result,
	gpointer      data
){
	Waiting *waiting = data;
	GError *error = NULL;

	waiting->body = soup_session_send_and_read_finish(SOUP_SESSION(source), result, &error);
	g_clear_error(&error);
	waiting->done = TRUE;
}

static void
test_leftovers_many_busy(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *ember = NULL;
	g_autofree gchar *fennel = NULL;
	g_autofree gchar *id_a = NULL;
	g_autofree gchar *id_b = NULL;
	g_autofree gchar *id_c = NULL;
	g_autofree gchar *token = NULL;
	g_autofree gchar *escaped = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *url = NULL;
	g_autoptr(SoupMessage) message = NULL;
	g_autoptr(GBytes) form_bytes = NULL;
	AxisTestReply reply;
	AxisTestReply opened;
	Waiting waiting = { FALSE, NULL, 0 };
	guint pending;
	guint i;

	leftover_setup(fx);
	ember = leftover_folder(fx, "Ember.Quay.2012.1080p-MADEUP");
	fennel = leftover_folder(fx, "Fennel.Point.2011.1080p-MADEUP");
	id_a = open_review(fx, "all");
	id_b = open_review(fx, "all");
	id_c = open_review(fx, "all");

	/* The first confirmation is held at its first entry. */
	opened = get_as(fx, fx->admin, "/imports/naming");
	token = axis_test_web_csrf_token(opened.body);
	axis_test_reply_clear(&opened);
	escaped = g_uri_escape_string(token, NULL, TRUE);
	form = g_strdup_printf("_csrf=%s&client=%" G_GINT64_FORMAT "&what=all&review=%s&confirm=yes", escaped,
		fx->client_id, id_a);
	url = g_strdup_printf("http://127.0.0.1:%u/downloads/leftovers/delete-many", (guint)fx->port);
	message = soup_message_new("POST", url);
	soup_message_headers_append(soup_message_get_request_headers(message), "Cookie", fx->admin);
	form_bytes = g_bytes_new(form, strlen(form));
	soup_message_set_request_body_from_bytes(message, "application/x-www-form-urlencoded", form_bytes);
	soup_session_set_idle_timeout(fx->session, 0);
	g_atomic_int_set(&leftover_hold, 1);
	axis_import_set_hook(fx->import, leftover_many_hook, NULL);
	soup_session_send_and_read_async(fx->session, message, G_PRIORITY_DEFAULT, NULL, waiting_done, &waiting);
	for (i = 0; i < 1000 && g_atomic_int_get(&leftover_hold) != 2; i++) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(10000);
	}
	g_assert_cmpint(g_atomic_int_get(&leftover_hold), ==, 2);

	/* A second confirmation for the client: refused, nothing deleted by it. */
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id_b);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "deleting leftovers at this client already");
	axis_test_reply_clear(&reply);

	/* Let the first go on, and wait for it. */
	g_atomic_int_set(&leftover_hold, 3);
	for (i = 0; i < 1000 && !waiting.done; i++) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(10000);
	}
	g_assert_true(waiting.done);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpuint(soup_message_get_status(message), ==, 200);
	g_clear_pointer(&waiting.body, g_bytes_unref);
	g_assert_false(g_file_test(ember, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(fennel, G_FILE_TEST_EXISTS));

	/* The second review was not used up: it can be confirmed now. */
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id_b);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "already gone");
	axis_test_reply_clear(&reply);

	/* Axis too busy to take it: 503, and the review is kept. */
	pending = fx->imports_ui->pending;
	fx->imports_ui->pending = AXIS_WEB_IMPORTS_MAX_PENDING;
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id_c);
	fx->imports_ui->pending = pending;
	g_assert_cmpuint(reply.status, ==, 503);
	assert_contains(reply.body, "Nothing was deleted: Axis is busy");
	axis_test_reply_clear(&reply);
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id_c);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	g_atomic_int_set(&leftover_hold, 0);
}

/* Spec (import): an entry that became a symbolic link after the review is
 * left, and nothing behind the link is touched; the single Delete refuses a
 * link too. */
static void
test_leftovers_many_link(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *pine = NULL;
	g_autofree gchar *pine_file = NULL;
	g_autofree gchar *outside = g_build_filename(fx->downloads, "outside-of-axis", NULL);
	g_autofree gchar *outside_file = g_build_filename(outside, "kept.mkv", NULL);
	g_autofree gchar *rowan = g_build_filename(fx->downloads, "axis", "Rowan.Link.2010", NULL);
	g_autofree gchar *id = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;
	struct stat st;

	leftover_setup(fx);
	g_assert_cmpint(g_mkdir_with_parents(outside, 0755), ==, 0);
	g_assert_true(g_file_set_contents(outside_file, "not the client's", -1, NULL));
	pine = leftover_folder(fx, "Pine.Hollow.2009.1080p-MADEUP");
	pine_file = g_build_filename(pine, "file.mkv", NULL);
	id = open_review(fx, "all");
	/* The folder is taken away and a link to the outside is put at its name. */
	g_assert_cmpint(g_remove(pine_file), ==, 0);
	g_assert_cmpint(g_rmdir(pine), ==, 0);
	g_assert_cmpint(symlink(outside, pine), ==, 0);
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing was deleted.");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(pine, G_FILE_TEST_IS_SYMLINK));
	g_assert_true(g_file_test(outside_file, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(g_remove(pine), ==, 0);

	/* The single Delete: a link posted by name and inode is refused. */
	g_assert_cmpint(symlink(outside, rowan), ==, 0);
	g_assert_cmpint(g_lstat(rowan, &st), ==, 0);
	form = g_strdup_printf("client=%" G_GINT64_FORMAT "&name=Rowan.Link.2010&inode=%" G_GUINT64_FORMAT "&confirm=yes",
		fx->client_id, (guint64)st.st_ino);
	reply = post_as(fx, fx->admin, "/imports/naming", "/downloads/leftovers/delete", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing was deleted: Rowan.Link.2010 is a symbolic link");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(rowan, G_FILE_TEST_IS_SYMLINK));
	g_assert_true(g_file_test(outside_file, G_FILE_TEST_IS_REGULAR));
}

/* Spec (import): a block met in the middle of a run stops it there: what was
 * deleted before stays deleted and reported, and nothing more is. */
static void
test_leftovers_many_midrun(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *first = NULL;
	g_autofree gchar *second = NULL;
	g_autofree gchar *third = NULL;
	g_autofree gchar *id = NULL;
	AxisTestReply reply;

	leftover_setup(fx);
	first = leftover_folder(fx, "A.First.2001.1080p-MADEUP");
	second = leftover_folder(fx, "B.Second.2002.1080p-MADEUP");
	third = leftover_folder(fx, "C.Third.2003.1080p-MADEUP");
	id = open_review(fx, "all");
	leftover_stop_fake = fx->fake;
	g_atomic_int_set(&leftover_stop_asking, 1);
	axis_import_set_hook(fx->import, leftover_many_hook, NULL);
	reply = confirm_review(fx, fx->admin, fx->client_id, "all", id);
	axis_import_set_hook(fx->import, NULL, NULL);
	axis_test_download_fake_set_mode(fx->fake, AXIS_TEST_DOWNLOAD_NORMAL);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "1 of the 3 files and folders reviewed was deleted");
	assert_contains(reply.body, "Axis stopped before the other 2, and deleted none of them");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(first, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(second, G_FILE_TEST_IS_DIR));
	g_assert_true(g_file_test(third, G_FILE_TEST_IS_DIR));
}

/* Spec (import): an empty folder that became a file in the gap is left, as
 * no longer a folder, and its file is not touched; and opened by its address
 * while storage is read-only, a review says that storage is. */
static void
test_leftovers_many_swapped(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *ash = NULL;
	g_autofree gchar *birch = NULL;
	g_autofree gchar *id = NULL;
	g_autofree gchar *path = NULL;
	AxisTestReply reply;
	struct stat st;

	leftover_setup(fx);
	ash = leftover_empty(fx, "Ash.Run.2001.1080p-MADEUP");
	birch = leftover_empty(fx, "Birch.Run.2002.1080p-MADEUP");
	g_assert_cmpint(g_lstat(ash, &st), ==, 0);
	id = open_review(fx, "empty");
	leftover_swap_inode = (guint64)st.st_ino;
	leftover_swap_path = ash;
	axis_import_set_hook(fx->import, leftover_many_hook, NULL);
	reply = confirm_review(fx, fx->admin, fx->client_id, "empty", id);
	axis_import_set_hook(fx->import, NULL, NULL);
	leftover_swap_path = NULL;
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "1 of the 2 empty folders was deleted.");
	assert_contains(reply.body, "is no longer a folder");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(ash, G_FILE_TEST_IS_REGULAR));
	g_assert_false(g_file_test(birch, G_FILE_TEST_EXISTS));

	/* Read-only: the review says why it holds nothing. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
	path = g_strdup_printf("/downloads/leftovers/delete-many?client=%" G_GINT64_FORMAT "&what=all", fx->client_id);
	reply = get_as(fx, fx->admin, path);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Read-only storage is on");
	assert_lacks(reply.body, "name=\"review\"");
	axis_test_reply_clear(&reply);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	while (g_main_context_iteration(NULL, FALSE))
		;
}

/* ── Assign by hand (add-force-grab-and-assign, slice B) ────────── */

static gchar *
digest_of(const gchar *body)
{
	g_autoptr(GRegex) after = g_regex_new("name=\"digest\"[^>]*value=\"([0-9a-f]{32})\"", 0, 0, NULL);
	g_autoptr(GRegex) before = g_regex_new("value=\"([0-9a-f]{32})\"[^>]*name=\"digest\"", 0, 0, NULL);
	g_autoptr(GMatchInfo) first = NULL;
	g_autoptr(GMatchInfo) second = NULL;

	if (g_regex_match(after, body, 0, &first))
		return g_match_info_fetch(first, 1);
	if (g_regex_match(before, body, 0, &second))
		return g_match_info_fetch(second, 1);
	g_error("no digest in:\n%s", body);
	return NULL;
}

/* One run of the import's job, as the queue would make it. */
static void
run_again(
	Fixture *fx,
	gint64   import_id
){
	g_autoptr(GError) error = NULL;
	AxisImportReport report;

	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_run(fx->import, import_id, NULL, &report, &error));
	g_assert_no_error(error);
}

/*
 * add-force-grab-and-assign, slice B: "Assign by hand" through its pages.
 * The import delta's scenarios "A movie's file chosen", "It would replace a
 * file", "Not a video", "Out of date" and "A viewer": the form and the
 * confirmation write nothing; the one post that writes is an
 * administrator's, with the token, the digest and the ticks.
 */
static void
test_assign(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *thistle_page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.thistle_import);
	g_autofree gchar *thistle_assign = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/assign", s.thistle_import);
	g_autofree gchar *rokan_assign = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/assign", s.rokan_import);
	g_autofree gchar *hearth_assign = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/assign", s.hearth_import);
	g_autofree gchar *position = q(fx, "SELECT position FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND kind = 'video'", s.thistle_import);
	g_autofree gchar *rokan_position = q(fx, "SELECT position FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE 'Rokan.1998.1080p%%'", s.rokan_import);
	g_autofree gchar *choice = g_strdup_printf("step=review&file=%s", position);
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *old = NULL;
	g_autofree gchar *old_id = NULL;
	AxisTestReply reply;

	/* The import's page offers it to an administrator, not to a viewer. */
	reply = get_as(fx, fx->admin, thistle_page);
	assert_contains(reply.body, "Assign by hand");
	assert_contains(reply.body, thistle_assign);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, thistle_page);
	assert_lacks(reply.body, thistle_assign);
	axis_test_reply_clear(&reply);

	/* Scenario: A viewer.  Neither the form nor a post is a viewer's, and a
	 * post without the token is no one's. */
	reply = get_as(fx, fx->viewer, thistle_assign);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, thistle_page, thistle_assign, choice);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, thistle_assign, choice);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* The form: every video file with its choice; it writes nothing. */
	reply = get_as(fx, fx->admin, thistle_assign);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This file is the movie");
	assert_contains(reply.body, "Rokan.1998.1080p.WEB-DL.x264-GRP.mkv");
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("assign-form.html", reply.body);
	axis_test_reply_clear(&reply);
	/* An import that is not waiting for a person cannot be assigned. */
	reply = get_as(fx, fx->admin, hearth_assign);
	assert_contains(reply.body, "not waiting for a person");
	axis_test_reply_clear(&reply);

	/* Scenario: Not a video.  A file that is no video of the import is
	 * refused. */
	reply = post_as(fx, fx->admin, thistle_assign, thistle_assign, "step=review&file=77");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "not a video file");
	axis_test_reply_clear(&reply);
	/* An apply that was never reviewed is not one. */
	reply = post_as(fx, fx->admin, thistle_assign, thistle_assign, "step=apply&file=0&digest=nope");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);

	/* Scenario: A movie's file chosen.  The confirmation says what the file
	 * becomes, and writes nothing. */
	reply = post_as(fx, fx->admin, thistle_assign, thistle_assign, choice);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Confirm the assignment");
	assert_contains(reply.body, "is imported as Thistle (1981)");
	assert_contains(reply.body, "Its name in the library: Thistle (1981)");
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("assign-confirm.html", reply.body);
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "blocked/0", "SELECT state || '/' || (SELECT count(*) FROM import_assignment) FROM import"
		" WHERE id = %" G_GINT64_FORMAT, s.thistle_import);
	assert_qf(fx, "0", "SELECT count(*) FROM import_action WHERE action = 'assign_files'");

	/* Scenario: Out of date.  A file arrives for the movie after the
	 * confirmation was shown: the post applies nothing and shows it again. */
	old = g_build_filename(fx->films, "Thistle (1981) {tmdb-6005}", "Thistle (1981) {tmdb-6005} [WEB-DL 720p]-OLD.mkv",
		NULL);
	write_media(old, FILM_LINE, 64 * 1024, 11);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	old_id = q(fx, "SELECT id FROM library_file WHERE rel_path LIKE 'Thistle%%-OLD.mkv'");
	g_assert_nonnull(old_id);
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
	{
		g_autofree gchar *sql = g_strdup_printf("INSERT INTO movie_file (file_id, movie_id, quality, release_name)"
			" VALUES (%s, %" G_GINT64_FORMAT ", 'webdl_1080p', 'Thistle.1981.1080p.WEB-DL.x264-OLD')", old_id, s.thistle);

		axis_test_db_exec(fx->t->db, sql);
	}
	form = g_strdup_printf("step=apply&file=%s&digest=%s", position, digest);
	reply = post_as(fx, fx->admin, thistle_assign, thistle_assign, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "changed since this page was shown");
	/* Scenario: It would replace a file.  The confirmation names the file
	 * and asks for its tick. */
	assert_contains(reply.body, "Replace ");
	assert_contains(reply.body, "-OLD.mkv");
	g_free(digest);
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "blocked/0", "SELECT state || '/' || (SELECT count(*) FROM import_assignment) FROM import"
		" WHERE id = %" G_GINT64_FORMAT, s.thistle_import);
	/* Without the tick nothing is applied, and the page says which is
	 * missing. */
	g_free(form);
	form = g_strdup_printf("step=apply&file=%s&digest=%s", position, digest);
	reply = post_as(fx, fx->admin, thistle_assign, thistle_assign, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Tick replacing");
	axis_test_reply_clear(&reply);
	assert_qf(fx, "blocked/0", "SELECT state || '/' || (SELECT count(*) FROM import_assignment) FROM import"
		" WHERE id = %" G_GINT64_FORMAT, s.thistle_import);
	g_assert_true(g_file_test(old, G_FILE_TEST_EXISTS));
	/* With it: recorded with the user, queued, and imported as the movie
	 * although its name reads as another; the old file is in the recycle
	 * folder, not deleted. */
	g_free(form);
	form = g_strdup_printf("step=apply&file=%s&digest=%s&replace_%s=yes", position, digest, old_id);
	reply = post_as(fx, fx->admin, thistle_assign, thistle_assign, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "waiting/1/root", "SELECT state || '/' || (SELECT count(*) FROM import_assignment) || '/' ||"
		" (SELECT by_user FROM import_action WHERE action = 'assign_files') FROM import WHERE id = %" G_GINT64_FORMAT,
		s.thistle_import);
	run_again(fx, s.thistle_import);
	assert_qf(fx, "imported", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.thistle_import);
	assert_qf(fx, "assigned/root/true", "SELECT mf.hand_how || '/' || mf.hand_by || '/' || mf.kept::text"
		" FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id WHERE mf.movie_id = %" G_GINT64_FORMAT
		" AND lf.state = 'present'", s.thistle);
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE import_id = %" G_GINT64_FORMAT " AND state = 'kept'",
		s.thistle_import);
	g_assert_false(g_file_test(old, G_FILE_TEST_EXISTS));
	reply = get_as(fx, fx->admin, thistle_page);
	assert_contains(reply.body, "Assigned by hand:");
	axis_test_reply_clear(&reply);

	/* One of two files that could each be the movie: the one chosen is
	 * imported, the other is left alone, in the download. */
	g_free(form);
	form = g_strdup_printf("step=review&file=%s", rokan_position);
	reply = post_as(fx, fx->admin, rokan_assign, rokan_assign, form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "1 other video file is left alone");
	g_free(digest);
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("step=apply&file=%s&digest=%s", rokan_position, digest);
	reply = post_as(fx, fx->admin, rokan_assign, rokan_assign, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	run_again(fx, s.rokan_import);
	assert_qf(fx, "imported", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.rokan_import);
	assert_qf(fx, "1", "SELECT count(*) FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND reasons::text LIKE '%%Left alone when the files were assigned by hand%%'", s.rokan_import);
	{
		g_autofree gchar *left = g_build_filename(fx->downloads, "Rokan.1998.1080p.BluRay.x264-GRP",
			"Rokan.1998.Directors.Cut.1080p.BluRay.x264-GRP.mkv", NULL);

		g_assert_true(g_file_test(left, G_FILE_TEST_EXISTS));
	}
}

/* ── Duplicates (add-force-grab-and-assign, slice D) ────────────── */

/* A movie with two files in its folder, both linked: @good (WEB-DL 1080p,
 * the larger) and @poor (HDTV 720p, which the Balanced profile does not
 * allow), or two of the same quality and size when @same.  Their library
 * file ids. */
static gint64
two_files(
	Fixture     *fx,
	const gchar *provider_id,
	const gchar *folder,
	gboolean     same,
	gint64      *good,
	gint64      *poor
){
	g_autofree gchar *a = g_strdup_printf("%s/%s/%s [WEB-DL 1080p].mkv", fx->films, folder, folder);
	g_autofree gchar *b = g_strdup_printf("%s/%s/%s [%s].mkv", fx->films, folder, folder, same ? "WEB-DL 1080p] [2" :
		"HDTV 720p");
	g_autofree gchar *a_id = NULL;
	g_autofree gchar *b_id = NULL;
	g_autofree gchar *sql = NULL;
	gint64 movie = add_film(fx, provider_id);

	write_media(a, FILM_LINE, 96 * 1024, 3);
	write_media(b, FILM_LINE, same ? 96 * 1024 : 64 * 1024, 5);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
	a_id = q(fx, "SELECT id FROM library_file WHERE rel_path = '%s/%s [WEB-DL 1080p].mkv'", folder, folder);
	b_id = q(fx, "SELECT id FROM library_file WHERE rel_path LIKE '%s/%%' AND id <> %s AND kind = 'video'", folder, a_id);
	g_assert_nonnull(a_id);
	g_assert_nonnull(b_id);
	sql = g_strdup_printf("INSERT INTO movie_file (file_id, movie_id, quality, release_name) VALUES"
		" (%s, %" G_GINT64_FORMAT ", 'webdl_1080p', 'A.1080p.WEB-DL.x264-GRP'),"
		" (%s, %" G_GINT64_FORMAT ", '%s', '%s')", a_id, movie, b_id, movie, same ? "webdl_1080p" : "hdtv_720p",
		same ? "A.1080p.WEB-DL.x264-GRP" : "B.x264-GRP");
	axis_test_db_exec(fx->t->db, sql);
	/* Both analysed as they are, an hour and a half each: without that the
	 * page recommends nothing, and no file may stay on its own. */
	axis_test_db_exec(fx->t->db, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec,"
		" mtime_nsec, ctime_sec, ctime_nsec, inode, container, duration_ms, resolution_class) SELECT f.id, 'ok', 1,"
		" f.size, f.mtime_sec, f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 'matroska', 90 * 60000, '1080p'"
		" FROM library_file f WHERE f.kind = 'video' ON CONFLICT (file_id) DO NOTHING");
	*good = g_ascii_strtoll(a_id, NULL, 10);
	*poor = g_ascii_strtoll(b_id, NULL, 10);
	return movie;
}

/* Whether the review's tick for library file @id starts ticked. */
static gboolean
tick_set(
	const gchar *body,
	gint64       id
){
	g_autofree gchar *needle = g_strdup_printf("id=\"dup-remove-%" G_GINT64_FORMAT "\"", id);
	const gchar *at = strstr(body, needle);
	const gchar *start;
	const gchar *end;

	if (at == NULL)
		g_error("no tick for file %" G_GINT64_FORMAT " in:\n%s", id, body);
	start = g_strrstr_len(body, at - body, "<input");
	end = strchr(at, '>');
	g_assert_nonnull(start);
	g_assert_nonnull(end);
	return g_strstr_len(start, end - start, "checked") != NULL;
}

static gchar *
path_of(
	Fixture *fx,
	gint64   file
){
	g_autofree gchar *rel = q(fx, "SELECT rel_path FROM library_file WHERE id = %" G_GINT64_FORMAT, file);

	g_assert_nonnull(rel);
	return g_build_filename(fx->films, rel, NULL);
}

static guint64
inode_of(const gchar *path)
{
	GStatBuf st;

	g_assert_cmpint(g_stat(path, &st), ==, 0);
	return (guint64)st.st_ino;
}

/* How many tries of a removal's record, and of its history, the hook still
 * fails (atomic: the hook runs on the page's worker). */
static gint dup_fail_record;
static gint dup_fail_history;

static AxisImportHookVerdict
dup_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	gint *left = g_strcmp0(step, "duplicate_moved") == 0 ? &dup_fail_record :
		g_strcmp0(step, "duplicate_history") == 0 ? &dup_fail_history : NULL;

	if (left == NULL || g_atomic_int_get(left) <= 0)
		return AXIS_IMPORT_HOOK_GO;
	g_atomic_int_add(left, -1);
	return AXIS_IMPORT_HOOK_FAIL;
}

/* The digest of @movie's review as it stands. */
static gchar *
review_digest(
	Fixture *fx,
	gint64   movie
){
	g_autofree gchar *path = g_strdup_printf("/duplicates/review?module=movies&owner=%" G_GINT64_FORMAT "&item=0", movie);
	AxisTestReply reply = get_as(fx, fx->admin, path);
	gchar *digest;

	g_assert_cmpuint(reply.status, ==, 200);
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	return digest;
}

/* A removal posted for @movie with @ticks ("remove_12=yes&remove_13=yes")
 * and @digest: refused with 409, saying @says, and nothing moved. */
static void
assert_refused(
	Fixture     *fx,
	gint64       movie,
	const gchar *review,
	const gchar *digest,
	const gchar *ticks,
	const gchar *says,
	const gchar *first,
	const gchar *second
){
	g_autofree gchar *form = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&item=0&digest=%s%s%s", movie,
		digest, ticks[0] != '\0' ? "&" : "", ticks);
	AxisTestReply reply = post_as(fx, fx->admin, review, "/duplicates/remove", form);

	if (reply.status != 409)
		g_error("expected 409 for '%s', got %u:\n%s", ticks, reply.status, reply.body);
	assert_contains(reply.body, says);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(first, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(second, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "2", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, movie);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle");
}

/*
 * add-force-grab-and-assign, slice D: the Duplicates page, the review of one
 * movie and the removal.  The import delta's scenarios "A movie with two
 * files", "Axis cannot tell", "Kept by hand", "A viewer looks", "The
 * recommended file removed", "Every file ticked", "A pinned file", "Its disk
 * cannot be written", "An import is open", "The page is out of date", "A
 * viewer posts" and "Nothing is kept in the recycle folder".  The page and
 * the review write nothing; the one post that removes is an administrator's,
 * with the token, the digest and the ticks, and it removes the ticked files
 * only, into the recycle folder.
 */
static void
test_duplicates(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *review = NULL;
	g_autofree gchar *thistle_review = NULL;
	g_autofree gchar *colliery_review = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *thistle_digest = NULL;
	g_autofree gchar *good_path = NULL;
	g_autofree gchar *poor_path = NULL;
	g_autofree gchar *pinned_path = NULL;
	g_autofree gchar *link_path = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *after = NULL;
	g_autofree gchar *ticks = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *href = NULL;
	gint64 hearth_good = 0, hearth_poor = 0;
	gint64 rokan_a = 0, rokan_b = 0;
	gint64 colliery_good = 0, colliery_kept = 0;
	gint64 thistle_good = 0, thistle_pinned = 0;
	gint64 hearth = two_files(fx, "107", "Hearth (1995) {tmdb-6001}", FALSE, &hearth_good, &hearth_poor);
	gint64 rokan = two_files(fx, "108", "Rokan (1998) {tmdb-6002}", TRUE, &rokan_a, &rokan_b);
	gint64 colliery = two_files(fx, "109", "Colliery (2004) {tmdb-6004}", FALSE, &colliery_good, &colliery_kept);
	gint64 thistle = two_files(fx, "110", "Thistle (1981) {tmdb-6005}", FALSE, &thistle_good, &thistle_pinned);
	guint64 good_inode;
	gsize good_size = 0;
	gsize after_size = 0;
	AxisTestReply reply;

	good_path = path_of(fx, hearth_good);
	poor_path = path_of(fx, hearth_poor);
	pinned_path = path_of(fx, thistle_pinned);
	/* Colliery's worse file was linked by hand and is kept; Thistle's has
	 * another name on the disk. */
	axis_test_db_exec(fx->t->db, "UPDATE movie_file SET hand_how = 'linked', hand_by = 'root', hand_at = now(),"
		" kept = true WHERE quality = 'hdtv_720p' AND movie_id = (SELECT m.id FROM movie m JOIN meta_title t"
		" ON t.id = m.title_id WHERE t.title = 'Colliery')");
	link_path = g_build_filename(fx->downloads, "thistle-other-name.mkv", NULL);
	g_assert_cmpint(link(pinned_path, link_path), ==, 0);
	{
		g_autofree gchar *sql = g_strdup_printf("UPDATE library_file SET pinned = true, pinned_links = true, nlink = 2"
			" WHERE id = %" G_GINT64_FORMAT, thistle_pinned);

		axis_test_db_exec(fx->t->db, sql);
	}
	review = g_strdup_printf("/duplicates/review?module=movies&owner=%" G_GINT64_FORMAT "&item=0", hearth);
	thistle_review = g_strdup_printf("/duplicates/review?module=movies&owner=%" G_GINT64_FORMAT "&item=0", thistle);
	colliery_review = g_strdup_printf("/duplicates/review?module=movies&owner=%" G_GINT64_FORMAT "&item=0", colliery);
	href = g_strdup_printf("owner=%" G_GINT64_FORMAT "&", hearth);

	/* Scenario: A viewer looks.  The groups and the recommendations, and no
	 * way to review or remove. */
	reply = get_as(fx, fx->viewer, "/duplicates");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	save_page("duplicates.html", reply.body);
	/* Scenario: A movie with two files. */
	assert_contains(reply.body, "Hearth (1995)");
	assert_contains(reply.body, "Axis would keep Hearth (1995) {tmdb-6001} [WEB-DL 1080p].mkv");
	assert_contains(reply.body, "its quality is higher");
	assert_lacks(reply.body, "allows its quality and not that of the other");
	assert_contains(reply.body, "Remove. Of the file to keep");
	/* Each file's running time, as the analysis read it. */
	assert_contains(reply.body, "Running time");
	assert_contains(reply.body, "1 h 30 min");
	assert_contains(reply.body, "/duplicates/recycled");
	/* Scenario: Axis cannot tell. */
	assert_contains(reply.body, "Axis cannot tell which file is better");
	assert_contains(reply.body, "have the same quality and the same size");
	assert_contains(reply.body, "No recommendation.");
	/* Scenario: Kept by hand. */
	assert_contains(reply.body, "Axis would remove it");
	assert_contains(reply.body, "root linked it by hand, and it is kept by hand");
	/* Pinned: never offered. */
	assert_contains(reply.body, "Stays, whatever Axis would recommend: it has another name on its disk");
	assert_contains(reply.body, "/analysis/duplicates");
	assert_lacks(reply.body, "/duplicates/review");
	assert_lacks(reply.body, "/duplicates/remove");
	assert_movie_link(fx, fx->viewer, reply.body, "Hearth (1995)", hearth);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/duplicates");
	assert_contains(reply.body, "/duplicates/review?module=movies");
	assert_contains(reply.body, href);
	assert_movie_link(fx, fx->admin, reply.body, "Hearth (1995)", hearth);
	axis_test_reply_clear(&reply);

	/* Scenario: A viewer posts.  Neither the review nor a post is a
	 * viewer's, and a post without the token is no one's. */
	reply = get_as(fx, fx->viewer, review);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* The review: the recommended file ticked, the file to keep not; it
	 * writes nothing. */
	reply = get_as(fx, fx->admin, review);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("duplicates-review.html", reply.body);
	g_assert_true(tick_set(reply.body, hearth_poor));
	g_assert_false(tick_set(reply.body, hearth_good));
	assert_contains(reply.body, "1 h 30 min</td>");
	assert_contains(reply.body, "deleted from there after 2 days");
	assert_contains(reply.body, "At least one file must stay");
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "2", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, hearth);
	assert_qf(fx, "0", "SELECT count(*) FROM movie_event WHERE kind = 'hand_link'");

	ticks = g_strdup_printf("remove_%" G_GINT64_FORMAT "=yes", hearth_poor);
	form = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&item=0&digest=%s&%s", hearth, digest, ticks);
	reply = post_as(fx, fx->viewer, "/duplicates", "/duplicates/remove", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, "/duplicates/remove", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(poor_path, G_FILE_TEST_IS_REGULAR));

	/* Scenario: Kept by hand.  Its tick is not set for the person. */
	reply = get_as(fx, fx->admin, colliery_review);
	g_assert_false(tick_set(reply.body, colliery_kept));
	g_assert_false(tick_set(reply.body, colliery_good));
	assert_contains(reply.body, "tick it yourself only if you mean to remove it");
	axis_test_reply_clear(&reply);

	/* Not copies of one thing (the review's blocker B2).  Rokan's two files
	 * run for different lengths, as the two parts of a movie do: the page
	 * says so, recommends nothing and ticks nothing.  Then one of them could
	 * not be read. */
	{
		g_autofree gchar *shorter = g_strdup_printf("UPDATE media_info SET duration_ms = 45 * 60000 WHERE file_id = %"
			G_GINT64_FORMAT, rokan_b);
		g_autofree gchar *unread = g_strdup_printf("UPDATE media_info SET status = 'failed', error = 'cut short',"
			" duration_ms = NULL, container = NULL, resolution_class = NULL WHERE file_id = %" G_GINT64_FORMAT, rokan_b);
		g_autofree gchar *whole = g_strdup_printf("UPDATE media_info SET status = 'ok', error = NULL,"
			" duration_ms = 90 * 60000, container = 'matroska', resolution_class = '1080p' WHERE file_id = %"
			G_GINT64_FORMAT, rokan_b);
		g_autofree gchar *rokan_review = g_strdup_printf("/duplicates/review?module=movies&owner=%" G_GINT64_FORMAT
			"&item=0", rokan);

		axis_test_db_exec(fx->t->db, shorter);
		reply = get_as(fx, fx->viewer, "/duplicates");
		assert_contains(reply.body, "These files run for different lengths, so they may not be copies of the same thing");
		assert_contains(reply.body, "runs 45 min");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, rokan_review);
		g_assert_false(tick_set(reply.body, rokan_a));
		g_assert_false(tick_set(reply.body, rokan_b));
		assert_contains(reply.body, "Nothing is recommended and nothing is ticked for you");
		axis_test_reply_clear(&reply);
		axis_test_db_exec(fx->t->db, unread);
		reply = get_as(fx, fx->viewer, "/duplicates");
		assert_contains(reply.body, "Axis could not read one of these files");
		assert_contains(reply.body, "Could not be read");
		axis_test_reply_clear(&reply);
		axis_test_db_exec(fx->t->db, whole);
	}
	/* The file with the better name is the one that cannot be read (cut
	 * short when it was copied): it is not recommended, the complete file is
	 * not ticked, and a person who ticks the complete file all the same is
	 * refused, as the unreadable one cannot be the file that stays.  The same
	 * for a file analysed before it last changed. */
	{
		g_autofree gchar *unread = g_strdup_printf("UPDATE media_info SET status = 'failed', error = 'cut short',"
			" duration_ms = NULL, container = NULL, resolution_class = NULL WHERE file_id = %" G_GINT64_FORMAT,
			hearth_good);
		g_autofree gchar *stale = g_strdup_printf("UPDATE media_info SET status = 'ok', error = NULL,"
			" duration_ms = 90 * 60000, container = 'matroska', resolution_class = '1080p', file_size = file_size + 1"
			" WHERE file_id = %" G_GINT64_FORMAT, hearth_good);
		g_autofree gchar *whole = g_strdup_printf("UPDATE media_info SET file_size = file_size - 1 WHERE file_id = %"
			G_GINT64_FORMAT, hearth_good);
		g_autofree gchar *fresh = NULL;

		axis_test_db_exec(fx->t->db, unread);
		reply = get_as(fx, fx->admin, review);
		g_assert_false(tick_set(reply.body, hearth_poor));
		g_assert_false(tick_set(reply.body, hearth_good));
		assert_contains(reply.body, "Axis could not read one of these files");
		assert_contains(reply.body, "Could not be read</td>");
		fresh = digest_of(reply.body);
		axis_test_reply_clear(&reply);
		assert_refused(fx, hearth, review, fresh, ticks, "could not be read as a video when it was analysed", good_path,
			poor_path);
		g_clear_pointer(&fresh, g_free);
		axis_test_db_exec(fx->t->db, stale);
		fresh = review_digest(fx, hearth);
		assert_refused(fx, hearth, review, fresh, ticks, "has not been analysed since it was added or last changed",
			good_path, poor_path);
		axis_test_db_exec(fx->t->db, whole);
	}
	/* The digest covers who linked a file by hand (L4): the review named
	 * root, and the link is another person's by the time of the post. */
	{
		g_autofree gchar *colliery_digest = review_digest(fx, colliery);
		g_autofree gchar *kept_tick = g_strdup_printf("remove_%" G_GINT64_FORMAT "=yes", colliery_kept);
		g_autofree gchar *other = g_strdup_printf("UPDATE movie_file SET hand_by = 'someone' WHERE file_id = %"
			G_GINT64_FORMAT, colliery_kept);
		g_autofree gchar *back = g_strdup_printf("UPDATE movie_file SET hand_by = 'root' WHERE file_id = %"
			G_GINT64_FORMAT, colliery_kept);
		g_autofree gchar *first = path_of(fx, colliery_good);
		g_autofree gchar *second = path_of(fx, colliery_kept);

		axis_test_db_exec(fx->t->db, other);
		assert_refused(fx, colliery, colliery_review, colliery_digest, kept_tick, "changed since this page was shown",
			first, second);
		axis_test_db_exec(fx->t->db, back);
	}

	/* Scenario: Every file ticked. */
	{
		g_autofree gchar *all = g_strdup_printf("remove_%" G_GINT64_FORMAT "=yes&remove_%" G_GINT64_FORMAT "=yes",
			hearth_good, hearth_poor);
		g_autofree gchar *other = g_strdup_printf("remove_%" G_GINT64_FORMAT "=yes", rokan_a);
		g_autoptr(GString) many = g_string_new(NULL);
		guint n;

		/* More files than one request moves while the title is locked. */
		for (n = 0; n < 21; n++)
			g_string_append_printf(many, "%sremove_%u=yes", n > 0 ? "&" : "", 900001 + n);
		assert_refused(fx, hearth, review, digest, many->str, "More than 20 files were ticked", good_path, poor_path);
		assert_refused(fx, hearth, review, digest, all, "One must stay", good_path, poor_path);
		/* Nothing ticked, and a file that is another movie's. */
		assert_refused(fx, hearth, review, digest, "", "Nothing was ticked", good_path, poor_path);
		assert_refused(fx, hearth, review, digest, other, "is not one of the files of Hearth (1995)", good_path,
			poor_path);
	}

	/* Scenario: A pinned file.  It has no tick on the review, and a post
	 * that names it all the same is refused whole. */
	reply = get_as(fx, fx->admin, thistle_review);
	{
		g_autofree gchar *field = g_strdup_printf("remove_%" G_GINT64_FORMAT, thistle_pinned);

		assert_lacks(reply.body, field);
	}
	assert_contains(reply.body, ">Stays</td>");
	assert_contains(reply.body, "A file marked Stays has no box");
	thistle_digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *pinned = g_strdup_printf("remove_%" G_GINT64_FORMAT "=yes", thistle_pinned);
		g_autofree gchar *good = path_of(fx, thistle_good);

		assert_refused(fx, thistle, thistle_review, thistle_digest, pinned, "cannot be removed here: it has another name",
			good, pinned_path);
	}

	/* Scenario: The page is out of date.  The file was kept by hand after
	 * the review was shown. */
	{
		g_autofree gchar *keep = g_strdup_printf("UPDATE movie_file SET kept = true WHERE file_id = %" G_GINT64_FORMAT,
			hearth_poor);
		g_autofree gchar *let = g_strdup_printf("UPDATE movie_file SET kept = false WHERE file_id = %" G_GINT64_FORMAT,
			hearth_poor);

		axis_test_db_exec(fx->t->db, keep);
		assert_refused(fx, hearth, review, digest, ticks, "changed since this page was shown", good_path, poor_path);
		axis_test_db_exec(fx->t->db, let);
	}

	/* Scenario: An import is open; and a grab of the movie. */
	{
		g_autofree gchar *open = g_strdup_printf("INSERT INTO import (module, owner_id, title_id, title_label,"
			" source_path, state) VALUES ('movies', %" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Hearth (1995)',"
			" 'downloads/Hearth.Other', 'blocked')", hearth, title_id_of(fx, hearth));
		g_autofree gchar *grab = g_strdup_printf("INSERT INTO movie_grab (movie_id, release_name, protocol, name_key)"
			" VALUES (%" G_GINT64_FORMAT ", 'Hearth.1995.2160p.WEB-DL.x265-GRP', 'torrent', 'hearth-open-grab')", hearth);

		axis_test_db_exec(fx->t->db, open);
		assert_refused(fx, hearth, review, digest, ticks, "An import of Hearth (1995) is open", good_path, poor_path);
		reply = get_as(fx, fx->admin, review);
		assert_contains(reply.body, "An import of Hearth (1995) is open");
		assert_lacks(reply.body, "/duplicates/remove");
		axis_test_reply_clear(&reply);
		axis_test_db_exec(fx->t->db, "DELETE FROM import WHERE source_path = 'downloads/Hearth.Other'");
		axis_test_db_exec(fx->t->db, grab);
		assert_refused(fx, hearth, review, digest, ticks, "A download for this movie is on the way", good_path,
			poor_path);
		axis_test_db_exec(fx->t->db, "DELETE FROM movie_grab WHERE name_key = 'hearth-open-grab'");
	}

	/* Scenario: Its disk cannot be written.  Read-only storage: no file is
	 * offered, and the post made from the earlier review is refused. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = get_as(fx, fx->admin, review);
	assert_contains(reply.body, "Read-only storage is on");
	assert_contains(reply.body, "No file of it can be removed now");
	assert_lacks(reply.body, "/duplicates/remove");
	axis_test_reply_clear(&reply);
	assert_refused(fx, hearth, "/duplicates", digest, ticks, "changed since this page was shown", good_path, poor_path);
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	/* The disk gone since the review: no file that stays can be seen. */
	axis_test_library_unplug(fx->t, fx->disk, "disk1");
	reply = post_as(fx, fx->admin, "/duplicates", "/duplicates/remove", form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "can be seen on its disk now");
	axis_test_reply_clear(&reply);
	axis_test_library_plug(fx->t, fx->disk, "disk1");
	g_assert_true(g_file_test(good_path, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(poor_path, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle");

	/* Scenario: Nothing is kept in the recycle folder. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "0", &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, review);
	assert_contains(reply.body, "deleted for good");
	assert_contains(reply.body, "It cannot be brought back");
	assert_contains(reply.body, "Delete the ticked files for good");
	axis_test_reply_clear(&reply);
	/* The digest of the review made under another retention does not hold. */
	assert_refused(fx, hearth, review, digest, ticks, "changed since this page was shown", good_path, poor_path);
	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "2d", &error));
	g_assert_no_error(error);

	/* Scenario: The recommended file removed.  The ticked file is in the
	 * recycle folder of its disk and linked to nothing; the other is the very
	 * file it was (its inode and its content); nothing else moved. */
	good_inode = inode_of(good_path);
	g_assert_true(g_file_get_contents(good_path, &before, &good_size, NULL));
	/* The database is lost once after the file moved, and once when the
	 * history is written (L1): each is tried again on another connection, and
	 * the removal ends as if nothing had happened. */
	axis_import_set_hook(fx->import, dup_hook, NULL);
	g_atomic_int_set(&dup_fail_record, 1);
	g_atomic_int_set(&dup_fail_history, 1);
	reply = post_as(fx, fx->admin, review, "/duplicates/remove", form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	g_assert_cmpint(g_atomic_int_get(&dup_fail_record), ==, 0);
	g_assert_cmpint(g_atomic_int_get(&dup_fail_history), ==, 0);
	g_assert_nonnull(strstr(axis_test_reply_header(&reply, "Location"), "/duplicates?done=1"));
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(poor_path, G_FILE_TEST_EXISTS));
	recycled = g_build_filename(fx->disk, ".axis-recycle", "films", "Hearth (1995) {tmdb-6001}",
		"Hearth (1995) {tmdb-6001} [HDTV 720p].mkv", NULL);
	g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(good_path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpuint(inode_of(good_path), ==, good_inode);
	g_assert_true(g_file_get_contents(good_path, &after, &after_size, NULL));
	g_assert_cmpmem(before, good_size, after, after_size);
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, hearth);
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, hearth_poor);
	assert_qf(fx, "1", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT " AND state = 'present'",
		hearth_good);
	assert_qf(fx, "kept|true|true|moved","SELECT state || '|' || (import_id IS NULL)::text || '|' || (remove_after >"
		" now() + interval '1 day')::text || '|' || how FROM import_recycle");
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle");
	assert_qf(fx, "root", "SELECT by_user FROM movie_event WHERE kind = 'hand_link' AND movie_id = %" G_GINT64_FORMAT,
		hearth);
	assert_qf(fx, "true", "SELECT (text LIKE 'root removed a duplicate file of Hearth (1995)%%' AND text LIKE"
		" '%%[HDTV 720p].mkv%%' AND text LIKE '%%Stays linked:%%[WEB-DL 1080p].mkv%%')::text FROM movie_event"
		" WHERE kind = 'hand_link'");
	/* Every other movie's files are where they were. */
	assert_qf(fx, "6", "SELECT count(*) FROM movie_file WHERE movie_id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		", %" G_GINT64_FORMAT ")", rokan, colliery, thistle);
	g_assert_true(g_file_test(pinned_path, G_FILE_TEST_IS_REGULAR));
	/* The movie is no duplicate any more, and the same post again finds none. */
	reply = get_as(fx, fx->admin, "/duplicates?done=1");
	assert_contains(reply.body, "1 file was removed from the library");
	assert_lacks(reply.body, href);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/duplicates", "/duplicates/remove", form);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "1", "SELECT count(*) FROM import_recycle");

	/* A removed duplicate can be found again (L5): the history names where
	 * it is and when it is deleted, and a list anyone signed in may read says
	 * the same.  A list only: it has no form. */
	assert_qf(fx, "true", "SELECT (text LIKE '%%now .axis-recycle/films/Hearth (1995) {tmdb-6001}/%%[HDTV 720p].mkv"
		" on Disk one%%' AND text LIKE '%%from where it is deleted after 20%% UTC%%')::text FROM movie_event"
		" WHERE kind = 'hand_link'");
	assert_qf(fx, "Hearth (1995)|root", "SELECT label || '|' || by_user FROM import_recycle");
	reply = get_as(fx, fx->viewer, "/duplicates/recycled");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	save_page("duplicates-recycled.html", reply.body);
	assert_contains(reply.body, "Recycled duplicates");
	assert_contains(reply.body, "Hearth (1995)");
	assert_contains(reply.body, ".axis-recycle/films/Hearth (1995) {tmdb-6001}/");
	assert_contains(reply.body, "on Disk one");
	assert_contains(reply.body, "by root");
	assert_contains(reply.body, "In the recycle folder");
	assert_lacks(reply.body, "<form method=\"post\" action=\"/duplicates");
	axis_test_reply_clear(&reply);

	/* The database stays lost after a file moved (L1): the record is tried
	 * twice and fails twice.  The page says where the file is, not "not
	 * removed"; the history says the same; and the clean-up job finishes the
	 * record, once the row is old enough not to be a removal under way. */
	{
		g_autofree gchar *colliery_digest = review_digest(fx, colliery);
		g_autofree gchar *post = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&item=0&digest=%s&remove_%"
			G_GINT64_FORMAT "=yes", colliery, colliery_digest, colliery_kept);
		g_autofree gchar *kept_path = path_of(fx, colliery_kept);
		g_autofree gchar *stays_path = path_of(fx, colliery_good);
		g_autofree gchar *in_recycle = g_build_filename(fx->disk, ".axis-recycle", "films", "Colliery (2004) {tmdb-6004}",
			"Colliery (2004) {tmdb-6004} [HDTV 720p].mkv", NULL);
		AxisImportCleanupReport report;

		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*duplicates: a file was moved into the recycle folder*");
		g_atomic_int_set(&dup_fail_record, 2);
		reply = post_as(fx, fx->admin, colliery_review, "/duplicates/remove", post);
		if (reply.status != 200)
			g_error("expected the page of what was done, got %u:\n%s", reply.status, reply.body);
		assert_contains(reply.body, "moved, but not recorded");
		assert_contains(reply.body, "It was moved into the recycle folder of its disk");
		assert_contains(reply.body, "the library still lists it");
		assert_lacks(reply.body, "not removed, and still linked as it was");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(g_atomic_int_get(&dup_fail_record), ==, 0);
		g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*duplicates: a file was moved into the recycle "
			"folder*"), ==, 1);
		g_assert_false(g_file_test(kept_path, G_FILE_TEST_EXISTS));
		g_assert_true(g_file_test(in_recycle, G_FILE_TEST_IS_REGULAR));
		g_assert_true(g_file_test(stays_path, G_FILE_TEST_IS_REGULAR));
		assert_qf(fx, "moving|true", "SELECT state || '|' || (import_id IS NULL AND remove_after IS NULL)::text"
			" FROM import_recycle WHERE label = 'Colliery (2004)'");
		assert_qf(fx, "2", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, colliery);
		assert_qf(fx, "true", "SELECT (text LIKE '%%the record of it could not be written%%')::text FROM movie_event"
			" WHERE kind = 'hand_link' AND movie_id = %" G_GINT64_FORMAT, colliery);
		reply = get_as(fx, fx->viewer, "/duplicates/recycled");
		assert_contains(reply.body, "Being recorded");
		axis_test_reply_clear(&reply);

		/* Too young to be taken for a record cut short. */
		memset(&report, 0, sizeof(report));
		g_assert_true(axis_import_recover_duplicates(fx->import, 300, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.recovered, ==, 0);
		assert_qf(fx, "moving", "SELECT state FROM import_recycle WHERE label = 'Colliery (2004)'");
		/* Old enough: the file is in the recycle folder and not at its
		 * place, so the record is finished. */
		g_assert_true(axis_import_recover_duplicates(fx->import, 0, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.recovered, ==, 1);
		assert_qf(fx, "kept|true|true", "SELECT state || '|' || (remove_after > now() + interval '1 day')::text || '|'"
			" || (recycle_path = '.axis-recycle/films/Colliery (2004) {tmdb-6004}/Colliery (2004) {tmdb-6004}"
			" [HDTV 720p].mkv')::text FROM import_recycle WHERE label = 'Colliery (2004)'");
		assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, colliery_kept);
		assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, colliery);
		assert_qf(fx, "1", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT " AND state = 'present'",
			colliery_good);
		g_assert_true(g_file_test(in_recycle, G_FILE_TEST_IS_REGULAR));
		g_assert_true(g_file_test(stays_path, G_FILE_TEST_IS_REGULAR));
		/* Done once: a second look finds nothing left to do. */
		memset(&report, 0, sizeof(report));
		g_assert_true(axis_import_recover_duplicates(fx->import, 0, &report, &error));
		g_assert_cmpuint(report.recovered, ==, 0);
	}
	/* A row whose file never moved (the daemon died between the row and the
	 * move): the file is still at its place, so the row is forgotten and the
	 * file, its index row and its link are left as they are. */
	{
		g_autofree gchar *row = g_strdup_printf("INSERT INTO import_recycle (volume_id, original_path, inode, size, how,"
			" label) SELECT lf.volume_id, r.rel_path || '/' || lf.rel_path, lf.inode, lf.size, 'moved', 'Thistle (1981)'"
			" FROM library_file lf JOIN library_root r ON r.id = lf.root_id WHERE lf.id = %" G_GINT64_FORMAT, thistle_good);
		g_autofree gchar *place = path_of(fx, thistle_good);
		g_autofree gchar *orphan = g_strdup_printf("INSERT INTO import_recycle (volume_id, original_path, inode, size,"
			" how) SELECT lf.volume_id, r.rel_path || '/' || lf.rel_path, lf.inode, lf.size, 'moved'"
			" FROM library_file lf JOIN library_root r ON r.id = lf.root_id WHERE lf.id = %" G_GINT64_FORMAT, thistle_good);
		AxisImportCleanupReport report;

		/* A row with no import and no label is a deleted import's (R3), not a
		 * duplicate's: the recovery leaves it alone. */
		axis_test_db_exec(fx->t->db, orphan);
		memset(&report, 0, sizeof(report));
		g_assert_true(axis_import_recover_duplicates(fx->import, 0, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.recovered, ==, 0);
		assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE label IS NULL AND state = 'moving'");
		axis_test_db_exec(fx->t->db, "DELETE FROM import_recycle WHERE label IS NULL AND state = 'moving'");
		axis_test_db_exec(fx->t->db, row);
		assert_qf(fx, "1", "SELECT count(*) FROM import_recycle WHERE label = 'Thistle (1981)' AND state = 'moving'");
		memset(&report, 0, sizeof(report));
		g_assert_true(axis_import_recover_duplicates(fx->import, 0, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.recovered, ==, 1);
		assert_qf(fx, "0", "SELECT count(*) FROM import_recycle WHERE label = 'Thistle (1981)'");
		g_assert_true(g_file_test(place, G_FILE_TEST_IS_REGULAR));
		assert_qf(fx, "2", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, thistle);
	}
	/* The history cannot be written at all (L1): the file went all the same,
	 * and the page says so rather than failing as if nothing had happened. */
	{
		g_autofree gchar *rokan_digest = review_digest(fx, rokan);
		g_autofree gchar *rokan_review = g_strdup_printf("/duplicates/review?module=movies&owner=%" G_GINT64_FORMAT
			"&item=0", rokan);
		g_autofree gchar *post = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&item=0&digest=%s&remove_%"
			G_GINT64_FORMAT "=yes", rokan, rokan_digest, rokan_b);
		g_autofree gchar *gone = path_of(fx, rokan_b);

		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*duplicates: the history of Rokan (1998) could not be written*");
		g_atomic_int_set(&dup_fail_history, 2);
		reply = post_as(fx, fx->admin, rokan_review, "/duplicates/remove", post);
		if (reply.status != 200)
			g_error("expected the page of what was done, got %u:\n%s", reply.status, reply.body);
		assert_contains(reply.body, "history could not be written (the database could not be reached)");
		assert_contains(reply.body, "removed from the library");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(g_atomic_int_get(&dup_fail_history), ==, 0);
		g_assert_false(g_file_test(gone, G_FILE_TEST_EXISTS));
		assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, rokan);
		assert_qf(fx, "0", "SELECT count(*) FROM movie_event WHERE kind = 'hand_link' AND movie_id = %" G_GINT64_FORMAT,
			rokan);
		assert_qf(fx, "kept", "SELECT state FROM import_recycle WHERE label = 'Rokan (1998)'");
		g_assert_cmpuint(axis_test_log_count(G_LOG_LEVEL_WARNING, "*duplicates: the history of Rokan (1998) could not "
			"be written*"), ==, 1);
	}
	axis_import_set_hook(fx->import, NULL, NULL);
}

/* ── Delete this download (add-replace-grab-and-delete-download, B) ── */

#define JUNK_RELEASE "Thistle.1981.1080p.BluRay.x264-MADEUP"
#define JUNK_REF     "SABnzbd_nzo_thistle"
#define JUNK_CLIENT  "/usenet/complete/axis/" JUNK_RELEASE
#define JUNK_REL     "downloads/axis/" JUNK_RELEASE

/* A Usenet job of Thistle that completed in its own folder inside the
 * client's folder for Axis, whose import waits for a person (blocked).  Its
 * folder on the disk in *@dir. */
static gint64
junk_import(
	Fixture  *fx,
	gint64   *movie_out,
	gint64   *download_out,
	gchar   **dir
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *film = NULL;
	g_autofree gchar *nfo = NULL;
	g_autofree gchar *title = NULL;
	g_autofree gchar *download = NULL;
	g_autofree gchar *mapped = NULL;
	GStatBuf st;
	AxisDbConn *conn;
	gint64 movie = add_film(fx, "110");
	gint64 import_id = 0;

	*dir = g_build_filename(fx->downloads, "axis", JUNK_RELEASE, NULL);
	film = g_build_filename(*dir, JUNK_RELEASE ".mkv", NULL);
	nfo = g_build_filename(*dir, JUNK_RELEASE ".nfo", NULL);
	write_media(film, FILM_LINE, 96 * 1024, 3);
	g_assert_true(g_file_set_contents(nfo, "an nfo\n", -1, NULL));
	mapped = q(fx, "SELECT count(*) FROM download_path_map WHERE client_id = %" G_GINT64_FORMAT, fx->client_id);
	if (g_strcmp0(mapped, "0") == 0) {
		g_assert_true(axis_downloads_add_path_map(fx->downloads_layer, fx->client_id, "/usenet/complete", fx->volume_id,
			"downloads", &error));
		g_assert_no_error(error);
	}
	axis_test_download_fake_set_category_dir(fx->fake, "/usenet/complete/axis");
	axis_test_download_fake_keep_completed(fx->fake, TRUE);
	axis_test_download_fake_put(fx->fake, JUNK_REF, JUNK_RELEASE, "axis", NULL, "completed", 1000, 1000, JUNK_CLIENT,
		NULL);
	g_assert_cmpint(g_lstat(*dir, &st), ==, 0);
	title = q(fx, "SELECT title_id FROM movie WHERE id = %" G_GINT64_FORMAT, movie);
	download = q(fx, "INSERT INTO download (client_id, client_name, client_ref, protocol, source, release_name,"
		" title_id, title_label, module, state, size_bytes, done_bytes, client_path, volume_id, rel_path,"
		" location_inode, sent_at, completed_at) VALUES (%" G_GINT64_FORMAT ", 'SABnzbd', '" JUNK_REF "', 'usenet',"
		" 'file', '" JUNK_RELEASE "', %s, 'Thistle (1981)', 'movies', 'completed', 1000, 1000, '" JUNK_CLIENT "', %"
		G_GINT64_FORMAT ", '" JUNK_REL "', %" G_GUINT64_FORMAT ", now(), now()) RETURNING id", fx->client_id, title,
		fx->volume_id, (guint64)st.st_ino);
	g_free(q(fx, "INSERT INTO movie_grab (movie_id, release_name, protocol, name_key, download_id, sent_at,"
		" completed_at) VALUES (%" G_GINT64_FORMAT ", '" JUNK_RELEASE "', 'usenet', lower('1:0:" JUNK_RELEASE "'), %s,"
		" now(), now()) RETURNING id", movie, download));
	conn = axis_db_pool_acquire(fx->t->pool, &error);
	g_assert_no_error(error);
	g_assert_true(axis_import_request(fx->import, conn, AXIS_MOVIES_MODULE_ID, g_ascii_strtoll(download, NULL, 10),
		&import_id, NULL, &error));
	g_assert_no_error(error);
	axis_db_pool_release(fx->t->pool, conn);
	g_free(q(fx, "UPDATE import SET state = 'blocked', reason = 'wrong_name', reason_text = 'The file names another"
		" film.' WHERE id = %" G_GINT64_FORMAT " RETURNING id", import_id));
	if (movie_out != NULL)
		*movie_out = movie;
	if (download_out != NULL)
		*download_out = g_ascii_strtoll(download, NULL, 10);
	return import_id;
}

static gchar *
junk_digest(
	Fixture *fx,
	gint64   import_id
){
	g_autoptr(AxisImportDeletePreview) preview = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_import_delete_preview(fx->import, import_id, &preview, &error));
	g_assert_no_error(error);
	return g_strdup(preview->digest);
}

/* Nothing of the junk download changed: the import, the grab, the download,
 * the client and the disk are as they were. */
static void
assert_junk_untouched(
	Fixture     *fx,
	gint64       import_id,
	gint64       download,
	const gchar *dir,
	const gchar *before
){
	g_autofree gchar *after = axis_test_storage_digest(dir);

	g_assert_cmpstr(after, ==, before);
	assert_qf(fx, "blocked", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
	assert_qf(fx, "completed", "SELECT state FROM download WHERE id = %" G_GINT64_FORMAT, download);
	assert_qf(fx, "1", "SELECT count(*) FROM movie_grab WHERE download_id = %" G_GINT64_FORMAT " AND closed_at IS NULL",
		download);
	assert_qf(fx, "0", "SELECT count(*) FROM import_action WHERE import_id = %" G_GINT64_FORMAT
		" AND action = 'delete_download'", import_id);
	g_assert_true(axis_test_download_fake_has(fx->fake, JUNK_REF));
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "remove", NULL), ==, 0);
}

/* Spec (import): "Delete this download" on the page of a blocked import: the
 * link for an administrator only; the confirmation writes nothing and says
 * what goes; a viewer, a post with no token and a post from a page that is
 * out of date are refused and change nothing; a rule that refuses shows no
 * button; confirmed, the download is deleted and the import's page says so,
 * with the person's name; the row on the Downloads page links to the
 * confirmation, for an administrator only. */
static void
test_delete_download(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *before = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *link = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *stale = NULL;
	gint64 movie = 0;
	gint64 download = 0;
	gint64 id = junk_import(fx, &movie, &download, &dir);
	AxisTestReply reply;

	before = axis_test_storage_digest(dir);
	page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	link = g_strdup_printf("href=\"%s\"", confirm);

	/* The import's page: the link beside Dismiss, for an administrator. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, link);
	/* (Was "Delete this download": the page now offers two named choices.) */
	assert_contains(reply.body, "Delete its files only");
	assert_contains(reply.body, "Block this release and delete its files");
	assert_contains(reply.body, "Dismiss this import (the download stays where it is)");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "delete-download");
	axis_test_reply_clear(&reply);
	/* The Downloads page: the row's link, for an administrator only. */
	reply = get_as(fx, fx->admin, "/downloads");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, link);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/downloads");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "delete-download");
	axis_test_reply_clear(&reply);

	/* A viewer gets neither the confirmation nor the deletion. */
	reply = get_as(fx, fx->viewer, confirm);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	digest = junk_digest(fx, id);
	form = g_strdup_printf("confirm=yes&digest=%s", digest);
	reply = post_as(fx, fx->viewer, "/imports", confirm, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	assert_junk_untouched(fx, id, download, dir, before);

	/* The confirmation: what goes, who deletes, what stays; and nothing
	 * written. */
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	assert_contains(reply.body, "Delete this download?");
	assert_contains(reply.body, "Thistle (1981)");
	assert_contains(reply.body, "Disk one: " JUNK_REL);
	assert_contains(reply.body, JUNK_CLIENT);
	assert_contains(reply.body, "A folder with everything in it: 2 files");
	assert_contains(reply.body, "The Usenet client removes the job and keeps its folder; Axis deletes the folder.");
	assert_contains(reply.body, "Deleting cannot be undone");
	assert_contains(reply.body, "no search is started now");
	/* (Was the unticked checkbox "Also put this release on the blocklist": the
	 * choice is now a sentence, and the page's own choice is carried.) */
	assert_contains(reply.body, "Only the files are deleted; the release is not blocked.");
	assert_lacks(reply.body, "Also put this release on the blocklist");
	assert_contains(reply.body, digest);
	/* The tick is off by default. */
	assert_lacks(reply.body, " checked");
	axis_test_reply_clear(&reply);
	assert_junk_untouched(fx, id, download, dir, before);

	/* A post with no token (forged); one that does not confirm; one whose
	 * digest is not what is so now (a page that is out of date): the page
	 * again, with 409. */
	reply = post_as(fx, fx->admin, NULL, confirm, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, confirm, confirm, "digest=0000000000000000000000000000000000000000000000000000000000000000");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, confirm, confirm,
		"confirm=yes&digest=0000000000000000000000000000000000000000000000000000000000000000");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "changed since this page was made");
	assert_contains(reply.body, "Delete this download?");
	assert_contains(reply.body, digest);
	axis_test_reply_clear(&reply);
	assert_junk_untouched(fx, id, download, dir, before);
	/* Something arrived in the folder after the page was made. */
	stale = g_build_filename(dir, "arrived-later.txt", NULL);
	g_assert_true(g_file_set_contents(stale, "later\n", -1, NULL));
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "A folder with everything in it: 3 files");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(stale, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpint(g_unlink(stale), ==, 0);
	/* (The test's own file came and went: the folder's time changed.) */
	g_free(before);
	before = axis_test_storage_digest(dir);
	assert_junk_untouched(fx, id, download, dir, before);

	/* A rule refuses (the client keeps Axis's category somewhere else now):
	 * which rule, where the files are, and no button. */
	axis_test_download_fake_set_category_dir(fx->fake, "/usenet/complete/other");
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis does not delete this download");
	assert_contains(reply.body, "which is not inside the folder of");
	assert_contains(reply.body, "The files are at " JUNK_CLIENT " at the client.");
	assert_lacks(reply.body, "name=\"digest\"");
	assert_lacks(reply.body, "button-danger");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Axis does not delete this download");
	axis_test_reply_clear(&reply);
	assert_junk_untouched(fx, id, download, dir, before);
	axis_test_download_fake_set_category_dir(fx->fake, "/usenet/complete/axis");

	/* A job is placing the import's files: refused, as a dismissal is. */
	g_free(q(fx, "UPDATE import SET state = 'running', reason = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING id", id));
	g_free(q(fx, "UPDATE job SET state = 'running', lease_token = gen_random_uuid(), lease_expires_at = now() +"
		" interval '5 minutes', started_at = now(), attempts = 1 WHERE dedupe_key = 'import:%" G_GINT64_FORMAT "'"
		" RETURNING id", id));
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "A job is placing that import");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, page, confirm, form);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	g_free(q(fx, "UPDATE job SET state = 'queued', lease_token = NULL, lease_expires_at = NULL WHERE dedupe_key ="
		" 'import:%" G_GINT64_FORMAT "' RETURNING id", id));
	g_free(q(fx, "UPDATE import SET state = 'blocked', reason = 'wrong_name' WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", id));
	assert_junk_untouched(fx, id, download, dir, before);

	/* Confirmed: deleted, and the import's page says what happened. */
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=download_deleted");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
	g_assert_false(axis_test_download_fake_has(fx->fake, JUNK_REF));
	assert_qf(fx, "dismissed/download_deleted", "SELECT state || '/' || reason FROM import WHERE id = %" G_GINT64_FORMAT,
		id);
	assert_qf(fx, "deleted", "SELECT close_reason FROM movie_grab WHERE download_id = %" G_GINT64_FORMAT, download);
	assert_qf(fx, "0", "SELECT count(*) FROM movie_blocklist WHERE movie_id = %" G_GINT64_FORMAT, movie);
	{
		g_autofree gchar *done = g_strdup_printf("/imports/%" G_GINT64_FORMAT "?done=download_deleted", id);

		reply = get_as(fx, fx->admin, done);
	}
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The download was deleted, and the import is closed.");
	assert_contains(reply.body, "Download deleted");
	assert_contains(reply.body, "The download was deleted by root.");
	assert_contains(reply.body, "The job was removed from its client.");
	assert_contains(reply.body, "Its folder at the client (" JUNK_CLIENT ") was deleted");
	assert_contains(reply.body, "Asked to delete the download, on disk and at its client.");
	assert_lacks(reply.body, "/delete-download");
	axis_test_reply_clear(&reply);
	/* Nothing to delete twice. */
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports/999999/delete-download");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
}

/* Spec (import): The blocklist tick, posted from the page: the release is on
 * the title's blocklist as blocked by the person who deleted the download. */
static void
test_delete_download_block(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	gint64 movie = 0;
	gint64 download = 0;
	gint64 id = junk_import(fx, &movie, &download, &dir);
	AxisTestReply reply;

	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	digest = junk_digest(fx, id);
	form = g_strdup_printf("confirm=yes&block=yes&digest=%s", digest);
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
	assert_qf(fx, "blocked/root", "SELECT reason || '/' || created_by FROM movie_blocklist WHERE movie_id = %"
		G_GINT64_FORMAT " AND release_name = '" JUNK_RELEASE "'", movie);
	assert_qf(fx, "root", "SELECT by_user FROM movie_event WHERE movie_id = %" G_GINT64_FORMAT " AND kind = 'removal'",
		movie);
}

/* ── Block and delete, said plainly (import-block-delete-clear) ── */

static void
forget_searches(Fixture *fx)
{
	g_free(q(fx, "DELETE FROM job WHERE kind = 'movies.search' RETURNING 1"));
}

/* Spec (import): the import's page says whether its release is on the
 * blocklist, and offers two named choices; the confirmation says what will
 * happen to the release first, carries the choice (no checkbox), and offers
 * the other one. */
static void
test_block_line_and_choices(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *confirm = NULL;
	gint64 id = junk_import(fx, NULL, NULL, &dir);
	AxisTestReply reply;

	page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This release is not on the blocklist.");
	assert_contains(reply.body, "Block this release and delete its files");
	assert_contains(reply.body, "The release goes on the blocklist, the download client removes the download with its "
		"files, and Axis searches again.");
	assert_contains(reply.body, "Delete its files only");
	assert_contains(reply.body, "The release is not blocked, so a later search may take it again.");
	assert_contains(reply.body, "Retry this import");
	assert_contains(reply.body, "Dismiss this import (the download stays where it is)");
	assert_contains(reply.body, "/delete-download?block=yes");
	assert_csp_clean(reply.body);
	axis_test_reply_clear(&reply);
	/* A viewer is told too, and offered nothing. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This release is not on the blocklist.");
	assert_lacks(reply.body, "delete-download");
	axis_test_reply_clear(&reply);

	/* The confirmation of the block choice. */
	{
		g_autofree gchar *with = g_strdup_printf("%s?block=yes", confirm);

		reply = get_as(fx, fx->admin, with);
	}
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	assert_contains(reply.body, "This release will be put on the blocklist and its files deleted; Axis then searches "
		"again.");
	assert_contains(reply.body, "name=\"block\" value=\"yes\"");
	assert_contains(reply.body, "name=\"seen\" value=\"open\"");
	assert_contains(reply.body, "Block this release and delete its files");
	assert_contains(reply.body, "Delete its files only, and do not block the release");
	assert_lacks(reply.body, "Also put this release on the blocklist");
	assert_lacks(reply.body, "type=\"checkbox\"");
	axis_test_reply_clear(&reply);
	/* And of the other. */
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Only the files are deleted; the release is not blocked.");
	assert_lacks(reply.body, "name=\"block\"");
	assert_contains(reply.body, "name=\"seen\" value=\"open\"");
	assert_contains(reply.body, "Delete its files only");
	assert_contains(reply.body, "Block this release too, and search again");
	axis_test_reply_clear(&reply);
}

/* Spec (import): "Block this release and delete its files" through the
 * confirmation blocks the release by name and, when the grab has one, by
 * hash, deletes the files, closes the grab and queues the search. */
static void
test_block_and_delete(Fixture *fx, gconstpointer data)
{
	static const gchar hash[] = "0123456789abcdef0123456789abcdef01234567";
	g_autofree gchar *dir = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	gint64 movie = 0;
	gint64 download = 0;
	gint64 id = junk_import(fx, &movie, &download, &dir);
	AxisTestReply reply;

	g_free(q(fx, "UPDATE movie_grab SET info_hash = '%s' WHERE download_id = %" G_GINT64_FORMAT " RETURNING 1", hash,
		download));
	forget_searches(fx);
	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	digest = junk_digest(fx, id);
	form = g_strdup_printf("confirm=yes&block=yes&seen=open&digest=%s", digest);
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=block_download_deleted");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
	g_assert_false(axis_test_download_fake_has(fx->fake, JUNK_REF));
	assert_qf(fx, "blocked/root/" JUNK_RELEASE, "SELECT reason || '/' || created_by || '/' || release_name FROM"
		" movie_blocklist WHERE movie_id = %" G_GINT64_FORMAT, movie);
	assert_qf(fx, "1", "SELECT count(*) FROM movie_blocklist WHERE movie_id = %" G_GINT64_FORMAT " AND info_hash = '%s'"
		" AND name_key = lower('1:0:" JUNK_RELEASE "')", movie, hash);
	assert_qf(fx, "deleted", "SELECT close_reason FROM movie_grab WHERE download_id = %" G_GINT64_FORMAT, download);
	assert_qf(fx, "dismissed/download_deleted", "SELECT state || '/' || reason FROM import WHERE id = %" G_GINT64_FORMAT,
		id);
	assert_qf(fx, "1", "SELECT count(*) FROM job WHERE kind = 'movies.search' AND payload->>'cause' = 'retry'");
	{
		g_autofree gchar *done = g_strdup_printf("/imports/%" G_GINT64_FORMAT "?done=block_download_deleted", id);

		reply = get_as(fx, fx->admin, done);
	}
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The release is on the blocklist now, under your name, and Axis searches again");
	assert_contains(reply.body, "The download was deleted, and the import is closed.");
	assert_contains(reply.body, "This release is on the blocklist of Thistle (1981) since ");
	assert_contains(reply.body, ", by root.");
	axis_test_reply_clear(&reply);
}

/* Spec (import): "Delete its files only" deletes and does not block, and
 * starts no search. */
static void
test_delete_files_only(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	gint64 movie = 0;
	gint64 download = 0;
	gint64 id = junk_import(fx, &movie, &download, &dir);
	AxisTestReply reply;

	forget_searches(fx);
	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	digest = junk_digest(fx, id);
	form = g_strdup_printf("confirm=yes&seen=open&digest=%s", digest);
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=download_deleted");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
	assert_qf(fx, "0", "SELECT count(*) FROM movie_blocklist WHERE movie_id = %" G_GINT64_FORMAT, movie);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'movies.search'");
	assert_qf(fx, "deleted", "SELECT close_reason FROM movie_grab WHERE download_id = %" G_GINT64_FORMAT, download);
}

/* Spec (import): a release that is on the blocklist already is said so, and
 * only "Delete its files" is offered; a post that asks for a block anyway
 * only deletes. */
static void
test_already_blocked(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	gint64 movie = 0;
	gint64 id = junk_import(fx, &movie, NULL, &dir);
	AxisTestReply reply;

	g_free(q(fx, "INSERT INTO movie_blocklist (movie_id, key, name_key, release_name, reason, reason_text, created_by)"
		" VALUES (%" G_GINT64_FORMAT ", 'name:1:0:" JUNK_RELEASE "', lower('1:0:" JUNK_RELEASE "'), '" JUNK_RELEASE "',"
		" 'blocked', 'Blocked by ada.', 'ada') RETURNING 1", movie));
	forget_searches(fx);
	page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This release is on the blocklist of Thistle (1981) since ");
	assert_contains(reply.body, ", by ada.");
	assert_contains(reply.body, "This release is already on the blocklist; this only deletes its files.");
	assert_contains(reply.body, "Delete its files");
	assert_lacks(reply.body, "Block this release and delete its files");
	assert_lacks(reply.body, "Delete its files only");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This release is already on the blocklist; you are only confirming that its files are "
		"deleted.");
	assert_contains(reply.body, "name=\"seen\" value=\"blocked\"");
	assert_lacks(reply.body, "Block this release too");
	axis_test_reply_clear(&reply);
	digest = junk_digest(fx, id);
	form = g_strdup_printf("confirm=yes&block=yes&seen=blocked&digest=%s", digest);
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	assert_contains(axis_test_reply_header(&reply, "Location"), "done=download_deleted");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
	assert_qf(fx, "1/ada", "SELECT count(*) || '/' || max(created_by) FROM movie_blocklist WHERE movie_id = %"
		G_GINT64_FORMAT, movie);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'movies.search'");
}

/* Spec (import): a fake release whose client has not removed the download
 * yet says it is on the blocklist, offers only "Delete its files", and the
 * deletion works; once the files are gone it offers nothing. */
static gint64
fake_junk_import(
	Fixture  *fx,
	gint64   *download_out,
	gchar   **dir
){
	gint64 movie = 0;
	gint64 id = junk_import(fx, &movie, download_out, dir);

	g_free(q(fx, "INSERT INTO movie_blocklist (movie_id, key, name_key, release_name, reason, reason_text, created_by)"
		" VALUES (%" G_GINT64_FORMAT ", 'name:1:0:" JUNK_RELEASE "', lower('1:0:" JUNK_RELEASE "'), '" JUNK_RELEASE "',"
		" 'fake', 'The download held a program (Codec/Install.Player.exe).', 'Axis') RETURNING 1", movie));
	g_free(q(fx, "UPDATE movie_grab SET closed_at = now(), close_reason = 'fake' WHERE download_id = %" G_GINT64_FORMAT
		" RETURNING id", *download_out));
	g_free(q(fx, "UPDATE import SET state = 'dismissed', reason = 'fake_release', reason_text = 'Fake release: the"
		" download held a program (Codec/Install.Player.exe).', finished_at = now() WHERE id = %" G_GINT64_FORMAT
		" RETURNING id", id));
	forget_searches(fx);
	return id;
}

static void
test_fake_release_delete_files(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	gint64 download = 0;
	gint64 id = fake_junk_import(fx, &download, &dir);
	AxisTestReply reply;

	page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, ">Fake release<");
	assert_contains(reply.body, "This release is on the blocklist of Thistle (1981) since ");
	assert_contains(reply.body, "This release is already on the blocklist; this only deletes its files.");
	assert_contains(reply.body, "Delete its files");
	assert_lacks(reply.body, "Block this release and delete its files");
	assert_lacks(reply.body, "Delete its files only");
	axis_test_reply_clear(&reply);
	/* Not for a viewer. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "delete-download");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, confirm);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This release is already on the blocklist; you are only confirming that its files are "
		"deleted.");
	axis_test_reply_clear(&reply);
	digest = junk_digest(fx, id);
	form = g_strdup_printf("confirm=yes&seen=blocked&digest=%s", digest);
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(dir, G_FILE_TEST_EXISTS));
	/* The blocklist is as it was, and no search began. */
	assert_qf(fx, "1", "SELECT count(*) FROM movie_blocklist WHERE reason = 'fake'");
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'movies.search'");
	/* Once the files are gone: the line, and nothing to delete. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This release is on the blocklist of Thistle (1981) since ");
	assert_lacks(reply.body, "Delete its files");
	axis_test_reply_clear(&reply);
}

static void
test_fake_release_files_gone(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *confirm = NULL;
	gint64 download = 0;
	gint64 id = fake_junk_import(fx, &download, &dir);
	AxisTestReply reply;

	{
		g_autofree gchar *film = g_build_filename(dir, JUNK_RELEASE ".mkv", NULL);
		g_autofree gchar *nfo = g_build_filename(dir, JUNK_RELEASE ".nfo", NULL);

		g_assert_cmpint(g_remove(film), ==, 0);
		g_assert_cmpint(g_remove(nfo), ==, 0);
		g_assert_cmpint(g_remove(dir), ==, 0);
	}
	page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This release is on the blocklist of Thistle (1981) since ");
	assert_contains(reply.body, "The files of this download are gone");
	assert_lacks(reply.body, "delete-download");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, confirm);
	assert_contains(reply.body, "gone already");
	assert_lacks(reply.body, "name=\"digest\"");
	axis_test_reply_clear(&reply);
}

/* Spec (import): an import that did not come from a search has no blocklist
 * line and no block choice, and says why. */
static void
test_no_grab_no_block(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *page = NULL;
	gint64 id = junk_import(fx, NULL, NULL, &dir);
	AxisTestReply reply;

	g_free(q(fx, "UPDATE import SET download_id = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING 1", id));
	page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "No release to block: this import did not come from a search");
	assert_lacks(reply.body, "This release is not on the blocklist");
	assert_lacks(reply.body, "Block this release");
	assert_lacks(reply.body, "delete-download");
	axis_test_reply_clear(&reply);
}

/* Spec (import): a change of the blocklist between the confirmation and the
 * post is reported, and nothing is deleted. */
static void
test_blocklist_changed_between(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *dir = NULL;
	g_autofree gchar *confirm = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *before = NULL;
	gint64 movie = 0;
	gint64 download = 0;
	gint64 id = junk_import(fx, &movie, &download, &dir);
	AxisTestReply reply;

	before = axis_test_storage_digest(dir);
	confirm = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/delete-download", id);
	digest = junk_digest(fx, id);
	form = g_strdup_printf("confirm=yes&block=yes&seen=open&digest=%s", digest);
	/* Someone blocked it in between. */
	g_free(q(fx, "INSERT INTO movie_blocklist (movie_id, key, name_key, release_name, reason, reason_text, created_by)"
		" VALUES (%" G_GINT64_FORMAT ", 'name:1:0:" JUNK_RELEASE "', lower('1:0:" JUNK_RELEASE "'), '" JUNK_RELEASE "',"
		" 'blocked', 'Blocked by ada.', 'ada') RETURNING 1", movie));
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "The blocklist changed since this page was made.");
	assert_contains(reply.body, "This release is on the blocklist of Thistle (1981) since ");
	assert_contains(reply.body, "Nothing was deleted.");
	assert_contains(reply.body, "This release is already on the blocklist; you are only confirming that its files are "
		"deleted.");
	axis_test_reply_clear(&reply);
	assert_junk_untouched(fx, id, download, dir, before);
	/* The other way: it was blocked when the page was made, and is not now. */
	g_free(q(fx, "DELETE FROM movie_blocklist WHERE movie_id = %" G_GINT64_FORMAT " RETURNING 1", movie));
	g_free(form);
	form = g_strdup_printf("confirm=yes&seen=blocked&digest=%s", digest);
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "The blocklist changed since this page was made. This release is not on the blocklist.");
	axis_test_reply_clear(&reply);
	assert_junk_untouched(fx, id, download, dir, before);
	/* A block asked for an import with no grab is refused. */
	g_free(q(fx, "UPDATE import SET download_id = NULL WHERE id = %" G_GINT64_FORMAT " RETURNING 1", id));
	reply = post_as(fx, fx->admin, confirm, confirm, form);
	g_assert_cmpuint(reply.status, >=, 400);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(dir, G_FILE_TEST_EXISTS));
}

/* ── By hand (by-hand) ─────────────────────────────────────────── */

/* Harbour Lights, managed, every episode monitored. */
static gint64
add_harbour(Fixture *fx)
{
	AxisMetaTitleAnswer answer;
	AxisTvSpec spec;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_lookup(fx->meta, "fixture", AXIS_META_KIND_SERIES, "202", 5000, &answer, &error));
	g_assert_no_error(error);
	g_assert_nonnull(answer.title);
	memset(&spec, 0, sizeof(spec));
	spec.title_id = answer.title->id;
	axis_meta_title_answer_clear(&answer);
	spec.root_id = fx->series_root;
	spec.monitor = AXIS_TV_MONITOR_ALL;
	spec.user = "root";
	g_assert_true(axis_tv_add(fx->tv, &spec, &id, &error));
	g_assert_no_error(error);
	g_assert_cmpint(id, >, 0);
	return id;
}

static gint64
qi(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static gint64
qi(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	g_autofree gchar *value = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	value = axis_test_db_query(fx->t->db, sql);
	if (value == NULL)
		g_error("%s: no value", sql);
	return g_ascii_strtoll(value, NULL, 10);
}

static void
exec(
	Fixture     *fx,
	const gchar *format,
	...
) G_GNUC_PRINTF(2, 3);

static void
exec(
	Fixture     *fx,
	const gchar *format,
	...
){
	g_autofree gchar *sql = NULL;
	va_list ap;

	va_start(ap, format);
	sql = g_strdup_vprintf(format, ap);
	va_end(ap);
	axis_test_db_exec(fx->t->db, sql);
}

/* The episodes the files linked to @series hold, "S01E01,S01E02". */
static gchar *
linked_episodes(
	Fixture *fx,
	gint64   series
){
	return q(fx, "SELECT string_agg('S' || lpad(e.season_number::text, 2, '0') || 'E' || lpad(e.number::text, 2, '0'),"
		" ',' ORDER BY e.season_number, e.number) FROM series_file_episode x JOIN series_episode e ON e.id = x.episode_id"
		" WHERE e.series_id = %" G_GINT64_FORMAT, series);
}

/* A test's hook for the steps made by hand: each one asked of it (a
 * "rename_moved" or a "restore_moved") fails, as a lost database would,
 * while there are some left. */
static gint byhand_fail;

static AxisImportHookVerdict
byhand_hook(
	const gchar *step,
	gint64       import_id,
	gint64       file_id,
	gpointer     data
){
	if ((g_strcmp0(step, "rename_moved") != 0 && g_strcmp0(step, "restore_moved") != 0) ||
	    g_atomic_int_get(&byhand_fail) <= 0)
		return AXIS_IMPORT_HOOK_GO;
	g_atomic_int_add(&byhand_fail, -1);
	return AXIS_IMPORT_HOOK_FAIL;
}

/*
 * by-hand, part 1 and part 2: a series imported by hand from a folder of a
 * downloads root.  The pages say what happens before anything is done and
 * post with the token; a file that holds a double episode is read by its
 * name and linked to both; a file whose name says no episode is left, and
 * the import, which ended imported, offers "Assign by hand" for it while the
 * folder's files are where they were; assigned, it is imported for the
 * episode a person named.  Once the files it left are gone (its download
 * removed), nothing is offered.
 */
static void
test_manual_series(Fixture *fx, gconstpointer data)
{
	gint64 series = add_harbour(fx);
	g_autofree gchar *pack = g_build_filename(fx->downloads, "Harbour.Lights.S01.Part", NULL);
	g_autofree gchar *two = g_build_filename(pack, "Harbour.Lights.S01E01E02.1080p.WEB-DL.x264-GRP.mkv", NULL);
	g_autofree gchar *plain = g_build_filename(pack, "harbour lights night one.mkv", NULL);
	g_autofree gchar *other = g_build_filename(pack, "harbour lights night two.mkv", NULL);
	g_autofree gchar *inspect = g_strdup_printf("/imports/manual/inspect?root=%" G_GINT64_FORMAT
		"&path=Harbour.Lights.S01.Part&for=series", fx->downloads_root);
	g_autofree gchar *form = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *assign = NULL;
	g_autofree gchar *position = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *episodes = NULL;
	AxisTestReply reply;
	gint64 id;

	write_media(two, DOUBLE_LINE, 96 * 1024, 11);
	write_media(plain, EPISODE_LINE, 64 * 1024, 12);
	write_media(other, EPISODE_LINE, 64 * 1024, 13);

	/* The Imports page leads to it, for an administrator. */
	reply = get_as(fx, fx->admin, "/imports");
	assert_contains(reply.body, "Import a series by hand");
	assert_contains(reply.body, "/imports/manual?for=series");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/imports/manual?for=series");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* The downloads and folders, each to be looked at for a series. */
	reply = get_as(fx, fx->admin, "/imports/manual?for=series");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	save_page("import-series-by-hand.html", reply.body);
	assert_contains(reply.body, "Import a series by hand");
	assert_contains(reply.body, "S01E03E04 for a file that holds two");
	assert_contains(reply.body, "Harbour.Lights.S01.Part");
	assert_contains(reply.body, "for=series");
	axis_test_reply_clear(&reply);
	/* What Axis reads from the folder, and the series to choose: no file of a
	 * movie to choose.  Nothing is written. */
	reply = get_as(fx, fx->admin, inspect);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("import-series-inspect.html", reply.body);
	assert_contains(reply.body, "The series");
	assert_contains(reply.body, "Harbour Lights");
	assert_contains(reply.body, "Import the files for this series");
	assert_contains(reply.body, "harbour lights night one.mkv");
	assert_lacks(reply.body, "The movie&#39;s file");
	axis_test_reply_clear(&reply);
	assert_qf(fx, "0", "SELECT count(*) FROM import WHERE module = 'tv'");

	/* Imported by hand: the double episode's file is linked to both of its
	 * episodes; the files whose names say no episode are left. */
	form = g_strdup_printf("for=series&owner=%" G_GINT64_FORMAT "&root=%" G_GINT64_FORMAT
		"&path=Harbour.Lights.S01.Part", series, fx->downloads_root);
	reply = post_as(fx, fx->admin, inspect, "/imports/manual", form);
	g_assert_cmpuint(reply.status, ==, 303);
	assert_contains(axis_test_reply_header(&reply, "Location"), "?done=manual");
	axis_test_reply_clear(&reply);
	id = qi(fx, "SELECT id FROM import WHERE module = 'tv' AND owner_id = %" G_GINT64_FORMAT, series);
	assert_qf(fx, "manual", "SELECT kind FROM import WHERE id = %" G_GINT64_FORMAT, id);
	run_again(fx, id);
	assert_qf(fx, "imported", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, id);
	episodes = linked_episodes(fx, series);
	g_assert_cmpstr(episodes, ==, "S01E01,S01E02");
	assert_qf(fx, "1|2", "SELECT count(DISTINCT x.file_id) || '|' || count(*) FROM series_file_episode x"
		" JOIN series_episode e ON e.id = x.episode_id WHERE e.series_id = %" G_GINT64_FORMAT, series);
	/* A folder's files stay where they are. */
	g_assert_true(g_file_test(two, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(plain, G_FILE_TEST_IS_REGULAR));

	/* Ended imported with files left where they were: "Assign by hand". */
	page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
	assign = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/assign", id);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "import-assign-card");
	assert_contains(reply.body, "This import placed what it could read");
	assert_contains(reply.body, assign);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, page);
	assert_lacks(reply.body, "import-assign-card");
	axis_test_reply_clear(&reply);
	position = q(fx, "SELECT position FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND path LIKE 'harbour lights night one%%'", id);
	g_assert_nonnull(position);
	reply = get_as(fx, fx->admin, assign);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "harbour lights night one.mkv");
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("step=review&to_%s=S01E03", position);
	reply = post_as(fx, fx->admin, assign, assign, form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "S01E03");
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("step=apply&to_%s=S01E03&digest=%s", position, digest);
	reply = post_as(fx, fx->admin, assign, assign, form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "waiting", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, id);
	run_again(fx, id);
	assert_qf(fx, "imported", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, id);
	g_free(episodes);
	episodes = linked_episodes(fx, series);
	g_assert_cmpstr(episodes, ==, "S01E01,S01E02,S01E03");
	assert_qf(fx, "assigned", "SELECT sf.hand_how FROM series_file sf JOIN series_file_episode x ON x.file_id = sf.file_id"
		" JOIN series_episode e ON e.id = x.episode_id WHERE e.series_id = %" G_GINT64_FORMAT
		" AND e.season_number = 1 AND e.number = 3", series);
	g_assert_true(g_file_test(other, G_FILE_TEST_IS_REGULAR));

	/* A file this import placed whose step a later run cleared (it was
	 * upgraded since, and its index row is gone) is still a placed file, by
	 * the final name's inode it recorded: not offered, on the page or in the
	 * review, while the file left is. */
	assert_qf(fx, "true", "SELECT (dest_inode IS NOT NULL)::text FROM import_file WHERE import_id = %" G_GINT64_FORMAT
		" AND position = %s", id, position);
	exec(fx, "UPDATE import_file SET step = NULL, library_file_id = NULL WHERE import_id = %" G_GINT64_FORMAT
		" AND position = %s", id, position);
	reply = get_as(fx, fx->admin, assign);
	{
		g_auto(GStrv) parts = g_strsplit(reply.body, "In the library already, from this import.", -1);

		/* The double episode's file and the one assigned, both imported. */
		g_assert_cmpuint(g_strv_length(parts), ==, 3);
	}
	assert_contains(reply.body, "assign-to-");
	axis_test_reply_clear(&reply);

	/* The file left still is where it was: offered again.  Once the import's
	 * download is removed with its files, it is not, and the review says
	 * why. */
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "import-assign-card");
	axis_test_reply_clear(&reply);
	exec(fx, "UPDATE import SET client_removal = 'done', folder_removal = 'done' WHERE id = %" G_GINT64_FORMAT, id);
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, "import-assign-card");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, assign);
	assert_contains(reply.body, "the files it left are not where they were");
	axis_test_reply_clear(&reply);
}

/* The new name of a review's first file, from its page ("X becomes Y."). */
static gchar *
becomes(
	const gchar *body,
	const gchar *from
){
	g_autofree gchar *escaped = g_regex_escape_string(from, -1);
	g_autofree gchar *pattern = g_strdup_printf("%s becomes ([^<]+?)\\.(<| )", escaped);
	g_autoptr(GRegex) regex = g_regex_new(pattern, 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;
	g_autofree gchar *plain = axis_test_web_unbroken(body);

	if (!g_regex_match(regex, plain, 0, &match))
		g_error("no new name for %s in:\n%s", from, body);
	return g_match_info_fetch(match, 1);
}

/* A file of @root at @rel, written, scanned and linked by hand by root to
 * @movie: its library file id. */
static gint64
hand_linked_film(
	Fixture     *fx,
	gint64       movie,
	const gchar *rel,
	const gchar *release
){
	g_autofree gchar *path = g_build_filename(fx->films, rel, NULL);
	gint64 file;

	write_media(path, FILM_LINE, 96 * 1024, 21);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
	file = qi(fx, "SELECT id FROM library_file WHERE rel_path = '%s'", rel);
	exec(fx, "INSERT INTO movie_file (file_id, movie_id, quality, release_name, linked_by, hand_how, hand_by, hand_at,"
		" kept) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'webdl_1080p', '%s', 'root', 'linked', 'root',"
		" now(), true)", file, movie, release);
	return file;
}

/*
 * by-hand, part 3: a file linked by hand renamed to match its link.  The
 * links page offers it; the review says what each name becomes, the file's
 * and its subtitle's, and writes nothing; a new name that is taken is never
 * replaced and nothing is renamed; renamed, the file is the same inode and
 * keeps its link, the index has its new path, and the history says so.  A
 * record lost after the renames is finished by the clean-up from the disk,
 * and one whose answer was lost is read and taken for made.  A series'
 * episode is given the episode's name.
 */
static void
test_rename(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 movie = add_film(fx, "107");
	gint64 file = hand_linked_film(fx, movie, "Odd Folder/hearth.1995.1080p.web-dl.x264-grp.mkv",
		"Hearth.1995.1080p.WEB-DL.x264-GRP");
	g_autofree gchar *folder = g_build_filename(fx->films, "Odd Folder", NULL);
	g_autofree gchar *old_path = g_build_filename(folder, "hearth.1995.1080p.web-dl.x264-grp.mkv", NULL);
	g_autofree gchar *old_sub = g_build_filename(folder, "hearth.1995.1080p.web-dl.x264-grp.en.srt", NULL);
	g_autofree gchar *links = g_strdup_printf("/films/%" G_GINT64_FORMAT "/links", movie);
	g_autofree gchar *review = g_strdup_printf("/imports/rename?module=movies&owner=%" G_GINT64_FORMAT "&file=%"
		G_GINT64_FORMAT, movie, file);
	g_autofree gchar *href = g_strdup_printf("/imports/rename?module=movies&amp;owner=%" G_GINT64_FORMAT "&amp;file=%"
		G_GINT64_FORMAT, movie, file);
	g_autofree gchar *new_name = NULL;
	g_autofree gchar *new_sub = NULL;
	g_autofree gchar *new_path = NULL;
	g_autofree gchar *taken = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	guint64 inode;
	AxisTestReply reply;

	axis_test_storage_write(old_sub, "1\n00:00:01,000 --> 00:00:02,000\nA line.\n");
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	inode = inode_of(old_path);

	/* The links page offers it for the file linked by hand. */
	reply = get_as(fx, fx->admin, links);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Rename it to match its link");
	assert_contains(reply.body, href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, review);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* The review: what each name becomes; nothing is written. */
	reply = get_as(fx, fx->admin, review);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("rename-review.html", reply.body);
	assert_contains(reply.body, "Rename the file to match its link?");
	assert_contains(reply.body, "Linked by hand to");
	assert_contains(reply.body, "Hearth (1995)");
	new_name = becomes(reply.body, "hearth.1995.1080p.web-dl.x264-grp.mkv");
	new_sub = becomes(reply.body, "The subtitle hearth.1995.1080p.web-dl.x264-grp.en.srt");
	g_assert_true(g_str_has_prefix(new_name, "Hearth (1995) {tmdb-6001}"));
	g_assert_true(g_str_has_suffix(new_name, ".mkv"));
	g_assert_true(g_str_has_prefix(new_sub, "Hearth (1995) {tmdb-6001}"));
	g_assert_true(g_str_has_suffix(new_sub, ".en.srt"));
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(old_path, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "0", "SELECT count(*) FROM library_rename");

	/* A rename whose new name is taken: the review says so and offers
	 * nothing; the post made from the earlier review renames nothing, and
	 * the file of that name is the one it was. */
	taken = g_build_filename(folder, new_name, NULL);
	axis_test_storage_write(taken, "another file of that name");
	reply = get_as(fx, fx->admin, review);
	assert_contains(reply.body, "is in that folder already: Axis does not replace it");
	assert_lacks(reply.body, "name=\"digest\"");
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&file=%" G_GINT64_FORMAT "&confirm=yes&digest=%s",
		movie, file, digest);
	reply = post_as(fx, fx->admin, review, "/imports/rename", form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "nothing was renamed");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(inode_of(old_path), ==, inode);
	{
		g_autofree gchar *content = axis_test_storage_read(taken);

		g_assert_cmpstr(content, ==, "another file of that name");
	}
	g_assert_cmpint(g_unlink(taken), ==, 0);
	assert_qf(fx, "0", "SELECT count(*) FROM library_rename");

	/* Renamed: the same inode, the link kept, the index's paths new. */
	reply = post_as(fx, fx->admin, review, "/imports/rename", form);
	if (reply.status != 200)
		g_error("expected the page of what was done, got %u:\n%s", reply.status, reply.body);
	assert_contains(reply.body, "rename-done");
	save_page("rename-done.html", reply.body);
	axis_test_reply_clear(&reply);
	new_path = g_build_filename(folder, new_name, NULL);
	g_assert_false(g_file_test(old_path, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(old_sub, G_FILE_TEST_EXISTS));
	g_assert_cmpuint(inode_of(new_path), ==, inode);
	{
		g_autofree gchar *sub_path = g_build_filename(folder, new_sub, NULL);

		g_assert_true(g_file_test(sub_path, G_FILE_TEST_IS_REGULAR));
	}
	{
		g_autofree gchar *rel = q(fx, "SELECT rel_path FROM library_file WHERE id = %" G_GINT64_FORMAT, file);
		g_autofree gchar *expected = g_strconcat("Odd Folder/", new_name, NULL);
		g_autofree gchar *sub_rel = g_strconcat("Odd Folder/", new_sub, NULL);

		g_assert_cmpstr(rel, ==, expected);
		assert_qf(fx, "1", "SELECT count(*) FROM library_file WHERE rel_path = '%s' AND kind = 'subtitle'", sub_rel);
	}
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT " AND file_id = %"
		G_GINT64_FORMAT " AND hand_how = 'linked'", movie, file);
	assert_qf(fx, "0", "SELECT count(*) FROM library_rename");
	assert_qf(fx, "true", "SELECT (text LIKE 'root renamed a file and its subtitles to match its link made by hand%%')"
		"::text FROM movie_event WHERE kind = 'hand_link' AND movie_id = %" G_GINT64_FORMAT, movie);
	/* Its name is the import's now: nothing to rename. */
	reply = get_as(fx, fx->admin, review);
	assert_contains(reply.body, "Its name is already the one an import would give it");
	assert_lacks(reply.body, "name=\"digest\"");
	axis_test_reply_clear(&reply);

	/* A record lost after the renames: the files have their new names, the
	 * index the old ones and the records of intent stay; the clean-up
	 * finishes it from where the inodes are. */
	{
		AxisImportCleanupReport report;
		gint64 rokan = add_film(fx, "108");
		gint64 other = hand_linked_film(fx, rokan, "Rokan Here/rokan.1998.mkv", "Rokan.1998.1080p.WEB-DL.x264-GRP");
		g_autofree gchar *path = g_strdup_printf("/imports/rename?module=movies&owner=%" G_GINT64_FORMAT "&file=%"
			G_GINT64_FORMAT, rokan, other);
		g_autofree gchar *old = g_build_filename(fx->films, "Rokan Here", "rokan.1998.mkv", NULL);
		g_autofree gchar *name = NULL;
		g_autofree gchar *moved = NULL;
		g_autofree gchar *expected = NULL;
		g_autofree gchar *rel = NULL;
		guint64 ino = inode_of(old);

		reply = get_as(fx, fx->admin, path);
		name = becomes(reply.body, "rokan.1998.mkv");
		g_free(digest);
		digest = digest_of(reply.body);
		axis_test_reply_clear(&reply);
		g_free(form);
		form = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&file=%" G_GINT64_FORMAT "&confirm=yes&digest=%s",
			rokan, other, digest);
		axis_test_log_allow(G_LOG_LEVEL_WARNING, "*was renamed, but that could not be recorded*");
		axis_import_set_hook(fx->import, byhand_hook, NULL);
		g_atomic_int_set(&byhand_fail, 1);
		reply = post_as(fx, fx->admin, path, "/imports/rename", form);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "the clean-up job finishes the record within the hour");
		axis_test_reply_clear(&reply);
		axis_import_set_hook(fx->import, NULL, NULL);
		g_assert_cmpint(g_atomic_int_get(&byhand_fail), ==, 0);
		moved = g_build_filename(fx->films, "Rokan Here", name, NULL);
		g_assert_cmpuint(inode_of(moved), ==, ino);
		g_assert_false(g_file_test(old, G_FILE_TEST_EXISTS));
		assert_qf(fx, "Rokan Here/rokan.1998.mkv", "SELECT rel_path FROM library_file WHERE id = %" G_GINT64_FORMAT,
			other);
		assert_qf(fx, "1", "SELECT count(*) FROM library_rename");
		/* Not yet old enough for the clean-up: left. */
		memset(&report, 0, sizeof(report));
		g_assert_true(axis_import_recover_renames(fx->import, 300, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.recovered, ==, 0);
		assert_qf(fx, "1", "SELECT count(*) FROM library_rename");
		g_assert_true(axis_import_recover_renames(fx->import, 0, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.recovered, ==, 1);
		expected = g_strconcat("Rokan Here/", name, NULL);
		rel = q(fx, "SELECT rel_path FROM library_file WHERE id = %" G_GINT64_FORMAT, other);
		g_assert_cmpstr(rel, ==, expected);
		assert_qf(fx, "0", "SELECT count(*) FROM library_rename");
		assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE file_id = %" G_GINT64_FORMAT, other);
		g_assert_cmpuint(inode_of(moved), ==, ino);
	}

	/* The record's COMMIT answered and its answer lost: read on another
	 * connection, and taken for made. */
	{
		g_autoptr(AxisImportRename) preview = NULL;
		g_autoptr(AxisImportRename) after = NULL;
		gint64 colliery = add_film(fx, "109");
		gint64 other = hand_linked_film(fx, colliery, "Colliery Here/colliery.2004.mkv",
			"Colliery.2004.1080p.WEB-DL.x264-GRP");
		AxisImportRenameOutcome outcome = AXIS_IMPORT_RENAME_REFUSED;

		g_assert_true(axis_import_rename_preview(fx->import, "movies", colliery, other, &preview, &error));
		g_assert_no_error(error);
		g_assert_true(preview->ready);
		axis_db_test_fault_after("DELETE FROM library_rename", "COMMIT", 0, 1, AXIS_DB_TEST_FAULT_LOST_AFTER, NULL);
		g_assert_true(axis_import_rename(fx->import, "movies", colliery, other, preview->digest, "root", &outcome, &after,
			&error));
		g_assert_no_error(error);
		g_assert_cmpuint(axis_db_test_fault_count(), ==, 1);
		axis_db_test_fault(NULL, 0, 0, AXIS_DB_TEST_FAULT_REFUSE, NULL);
		g_assert_cmpint(outcome, ==, AXIS_IMPORT_RENAME_DONE);
		assert_qf(fx, "0", "SELECT count(*) FROM library_rename");
		assert_qf(fx, "false", "SELECT (rel_path = 'Colliery Here/colliery.2004.mkv')::text FROM library_file"
			" WHERE id = %" G_GINT64_FORMAT, other);
	}

	/* An episode's file linked by hand: named after its episode. */
	{
		gint64 series = add_harbour(fx);
		gint64 episode = qi(fx, "SELECT id FROM series_episode WHERE series_id = %" G_GINT64_FORMAT
			" AND season_number = 1 AND number = 3 AND gone_at IS NULL", series);
		g_autofree gchar *path = g_build_filename(fx->shows, "Somewhere", "harbour lights three.mkv", NULL);
		g_autofree gchar *series_links = g_strdup_printf("/series/%" G_GINT64_FORMAT "/links", series);
		g_autofree gchar *series_review = NULL;
		g_autofree gchar *name = NULL;
		gint64 episode_file;

		write_media(path, EPISODE_LINE, 64 * 1024, 31);
		axis_scan_result_free(axis_test_library_scan(fx->t, fx->series_root));
		axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
		episode_file = qi(fx, "SELECT id FROM library_file WHERE rel_path = 'Somewhere/harbour lights three.mkv'");
		exec(fx, "INSERT INTO series_file (file_id, series_id, quality, linked_by, hand_how, hand_by, hand_at, kept)"
			" VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'webdl_1080p', 'root', 'linked', 'root', now(), true)",
			episode_file, series);
		exec(fx, "INSERT INTO series_file_episode (file_id, episode_id) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
			")", episode_file, episode);
		reply = get_as(fx, fx->admin, series_links);
		assert_contains(reply.body, "Rename it to match its link");
		axis_test_reply_clear(&reply);
		series_review = g_strdup_printf("/imports/rename?module=tv&owner=%" G_GINT64_FORMAT "&file=%" G_GINT64_FORMAT,
			series, episode_file);
		reply = get_as(fx, fx->admin, series_review);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Harbour Lights (2024) S01E03");
		name = becomes(reply.body, "harbour lights three.mkv");
		g_assert_true(g_str_has_prefix(name, "Harbour Lights (2024) - S01E03"));
		axis_test_reply_clear(&reply);
	}
}

/*
 * by-hand, part 4: a duplicate removed on the Duplicates page, put back.
 * Its row says what it was a file of; Recycled duplicates offers it to an
 * administrator; the review says where it goes and what it is linked to, and
 * writes nothing; a place that is taken again is never replaced and nothing
 * moves; put back, it is at its place, in the index and linked to the movie
 * as a link made by hand.  A record lost after the move is finished by the
 * clean-up, from where the file is; one whose answer was lost is read and
 * taken for made.
 */
static void
test_restore(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *poor_path = NULL;
	g_autofree gchar *stale_rel = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *review = NULL;
	g_autofree gchar *restore = NULL;
	gint64 stale_root;
	g_autofree gchar *href = NULL;
	gint64 good = 0;
	gint64 poor = 0;
	gint64 hearth = two_files(fx, "107", "Hearth (1995) {tmdb-6001}", FALSE, &good, &poor);
	gint64 row;
	guint64 poor_inode;
	AxisImportCleanupReport report;
	AxisTestReply reply;

	poor_path = path_of(fx, poor);
	poor_inode = inode_of(poor_path);
	stale_rel = q(fx, "SELECT rel_path FROM library_file WHERE id = %" G_GINT64_FORMAT, poor);
	stale_root = qi(fx, "SELECT root_id FROM library_file WHERE id = %" G_GINT64_FORMAT, poor);
	recycled = g_build_filename(fx->disk, ".axis-recycle", "films", "Hearth (1995) {tmdb-6001}",
		"Hearth (1995) {tmdb-6001} [HDTV 720p].mkv", NULL);
	/* Removed on the Duplicates page: its row says what it was a file of. */
	review = g_strdup_printf("/duplicates/review?module=movies&owner=%" G_GINT64_FORMAT "&item=0", hearth);
	digest = review_digest(fx, hearth);
	form = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&item=0&digest=%s&remove_%" G_GINT64_FORMAT "=yes",
		hearth, digest, poor);
	reply = post_as(fx, fx->admin, review, "/duplicates/remove", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "movies|true|{}|hdtv_720p|B.x264-GRP", "SELECT owner_module || '|' || (owner_id = %" G_GINT64_FORMAT
		")::text || '|' || owner_items::text || '|' || link_quality || '|' || link_release FROM import_recycle", hearth);
	row = qi(fx, "SELECT id FROM import_recycle");

	/* Recycled duplicates offers it to an administrator, not to a viewer. */
	restore = g_strdup_printf("/duplicates/recycled/restore?row=%" G_GINT64_FORMAT, row);
	href = g_strdup_printf("/duplicates/recycled/restore?row=%" G_GINT64_FORMAT, row);
	reply = get_as(fx, fx->admin, "/duplicates/recycled");
	assert_contains(reply.body, href);
	assert_contains(reply.body, "Put it back");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, "/duplicates/recycled");
	assert_lacks(reply.body, href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, restore);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* The review: where it goes, what it is linked to; nothing written. */
	reply = get_as(fx, fx->admin, restore);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("restore-review.html", reply.body);
	assert_contains(reply.body, "Put this file back?");
	assert_contains(reply.body, "Goes back to");
	assert_contains(reply.body, "films/Hearth (1995) {tmdb-6001}/Hearth (1995) {tmdb-6001} [HDTV 720p].mkv");
	/* An ordinary import's file comes back ordinary, and the page says so. */
	assert_contains(reply.body, "as it was when it was removed: an ordinary link, not kept by hand");
	assert_lacks(reply.body, "made by hand by you");
	g_free(digest);
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "kept", "SELECT state FROM import_recycle WHERE id = %" G_GINT64_FORMAT, row);

	/* The index still lists a row at its place (the last scan saw a file there,
	 * not yet forgotten by a scan): the put back would revive it, with what
	 * is tied to it, so the review refuses; the row gone, it offers it. */
	exec(fx, "INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, state, first_seen_generation,"
		" last_seen_generation, changed_generation, changed) SELECT %" G_GINT64_FORMAT ", r.volume_id, '%s', 'video', 1,"
		" 1, 0, 1, 0, 987654, 1, false, false, false, 'present', 1, 1, 1, false FROM library_root r WHERE r.id = %"
		G_GINT64_FORMAT, stale_root, stale_rel, stale_root);
	reply = get_as(fx, fx->admin, restore);
	assert_contains(reply.body, "The library still lists a file at its place");
	assert_lacks(reply.body, "name=\"digest\"");
	axis_test_reply_clear(&reply);
	exec(fx, "DELETE FROM library_file WHERE inode = 987654");
	reply = get_as(fx, fx->admin, restore);
	assert_lacks(reply.body, "The library still lists");
	axis_test_reply_clear(&reply);

	/* Its place is taken again: the review says so and offers nothing; the
	 * post made from the earlier review moves nothing, and the file at the
	 * place is the one there. */
	axis_test_storage_write(poor_path, "a file at its place again");
	reply = get_as(fx, fx->admin, restore);
	assert_contains(reply.body, "A file is at its place again");
	assert_lacks(reply.body, "name=\"digest\"");
	axis_test_reply_clear(&reply);
	g_free(form);
	form = g_strdup_printf("row=%" G_GINT64_FORMAT "&confirm=yes&digest=%s", row, digest);
	reply = post_as(fx, fx->admin, restore, "/duplicates/recycled/restore", form);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "nothing was moved");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(inode_of(recycled), ==, poor_inode);
	{
		g_autofree gchar *content = axis_test_storage_read(poor_path);

		g_assert_cmpstr(content, ==, "a file at its place again");
	}
	assert_qf(fx, "kept", "SELECT state FROM import_recycle WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_cmpint(g_unlink(poor_path), ==, 0);

	/* A record lost after the move: the file is at its place, the row is
	 * "restoring", and nothing lists or links it until the clean-up finishes
	 * the record from where the file is. */
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*is at its place again, but that could not be recorded*");
	axis_import_set_hook(fx->import, byhand_hook, NULL);
	g_atomic_int_set(&byhand_fail, 1);
	reply = post_as(fx, fx->admin, restore, "/duplicates/recycled/restore", form);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "the clean-up job finishes the record within the hour");
	axis_test_reply_clear(&reply);
	axis_import_set_hook(fx->import, NULL, NULL);
	g_assert_cmpint(g_atomic_int_get(&byhand_fail), ==, 0);
	g_assert_cmpuint(inode_of(poor_path), ==, poor_inode);
	g_assert_false(g_file_test(recycled, G_FILE_TEST_EXISTS));
	assert_qf(fx, "restoring|root", "SELECT state || '|' || restored_by FROM import_recycle WHERE id = %"
		G_GINT64_FORMAT, row);
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, hearth);
	/* The cleanup does not delete a row that is being put back. */
	memset(&report, 0, sizeof(report));
	exec(fx, "UPDATE import_recycle SET remove_after = now() - interval '1 minute' WHERE id = %" G_GINT64_FORMAT, row);
	g_assert_true(axis_import_cleanup_due(fx->import, 0, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(inode_of(poor_path), ==, poor_inode);
	assert_qf(fx, "restoring", "SELECT state FROM import_recycle WHERE id = %" G_GINT64_FORMAT, row);
	/* A put back that holds its claim is slow, not dead: the recovery leaves
	 * its row alone, and takes it once the claim is let go. */
	{
		g_autoptr(AxisDbResult) got = NULL;
		g_autofree gchar *key = g_strdup_printf("%" G_GINT64_FORMAT, row);
		const gchar *params[1];
		AxisDbConn *claim = axis_db_pool_acquire(fx->t->pool, &error);

		g_assert_no_error(error);
		params[0] = key;
		g_assert_true(axis_db_conn_exec(claim, "SELECT pg_try_advisory_lock(hashtext('axis.import.restore'),"
			" ($1::bigint % 2147483647)::integer)", 1, params, &got, &error));
		g_assert_no_error(error);
		g_assert_cmpstr(axis_db_result_get_text(got, 0, 0), ==, "t");
		axis_db_conn_note_session_lock(claim);
		memset(&report, 0, sizeof(report));
		g_assert_true(axis_import_recover_restores(fx->import, 0, &report, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(report.recovered, ==, 0);
		assert_qf(fx, "restoring", "SELECT state FROM import_recycle WHERE id = %" G_GINT64_FORMAT, row);
		g_assert_true(axis_db_conn_unlock(claim, "SELECT pg_advisory_unlock(hashtext('axis.import.restore'),"
			" ($1::bigint % 2147483647)::integer)", 1, params, &error));
		g_assert_no_error(error);
		axis_db_pool_release(fx->t->pool, claim);
	}
	memset(&report, 0, sizeof(report));
	g_assert_true(axis_import_recover_restores(fx->import, 0, &report, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(report.recovered, ==, 1);
	assert_qf(fx, "restored", "SELECT state FROM import_recycle WHERE id = %" G_GINT64_FORMAT, row);
	assert_qf(fx, "2", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, hearth);
	/* The recovered link has the standing the file had: an ordinary import's. */
	assert_qf(fx, "-|false|-|hdtv_720p|B.x264-GRP", "SELECT coalesce(mf.hand_how, '-') || '|' || mf.kept::text || '|' ||"
		" coalesce(mf.kept_how, '-') || '|' || mf.quality || '|' || mf.release_name FROM movie_file mf JOIN"
		" library_file lf ON lf.id = mf.file_id WHERE lf.inode = %" G_GUINT64_FORMAT " AND lf.state = 'present'",
		poor_inode);
	assert_qf(fx, "true", "SELECT (text LIKE 'root put a removed duplicate back from the recycle folder%%')::text"
		" FROM movie_event WHERE kind = 'hand_link' AND text LIKE '%%put a removed duplicate back%%'");
	reply = get_as(fx, fx->viewer, "/duplicates/recycled");
	assert_contains(reply.body, "Put back");
	assert_lacks(reply.body, href);
	axis_test_reply_clear(&reply);
	/* The same post again: it was put back already. */
	reply = post_as(fx, fx->admin, restore, "/duplicates/recycled/restore", form);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);

	/* Removed again, and put back with its record's answer lost: read on
	 * another connection, and taken for made. */
	{
		g_autoptr(AxisImportRestore) preview = NULL;
		g_autoptr(AxisImportRestore) after = NULL;
		AxisImportRestoreOutcome outcome = AXIS_IMPORT_RESTORE_REFUSED;
		gint64 again = qi(fx, "SELECT lf.id FROM library_file lf WHERE lf.inode = %" G_GUINT64_FORMAT
			" AND lf.state = 'present'", poor_inode);
		gint64 second;

		g_free(digest);
		digest = review_digest(fx, hearth);
		g_free(form);
		form = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&item=0&digest=%s&remove_%" G_GINT64_FORMAT
			"=yes", hearth, digest, again);
		reply = post_as(fx, fx->admin, review, "/duplicates/remove", form);
		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
		second = qi(fx, "SELECT id FROM import_recycle WHERE state = 'kept'");
		g_assert_true(axis_import_restore_preview(fx->import, second, &preview, &error));
		g_assert_no_error(error);
		g_assert_null(preview->refused);
		axis_db_test_fault_after("UPDATE import_recycle SET state = 'restored'", "COMMIT", 0, 1,
			AXIS_DB_TEST_FAULT_LOST_AFTER, NULL);
		g_assert_true(axis_import_restore(fx->import, second, preview->digest, "root", &outcome, &after, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(axis_db_test_fault_count(), ==, 1);
		axis_db_test_fault(NULL, 0, 0, AXIS_DB_TEST_FAULT_REFUSE, NULL);
		g_assert_cmpint(outcome, ==, AXIS_IMPORT_RESTORE_DONE);
		assert_qf(fx, "restored", "SELECT state FROM import_recycle WHERE id = %" G_GINT64_FORMAT, second);
		assert_qf(fx, "2", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, hearth);
		g_assert_cmpuint(inode_of(poor_path), ==, poor_inode);
	}

	/* A put back cut short before its rename, whose library folder is not
	 * one of Axis's any more when the clean-up looks: the file is still in the
	 * recycle folder, so the row is "kept" again all the same. */
	{
		g_autofree gchar *folder = NULL;
		gint64 root = qi(fx, "SELECT root_id FROM library_file WHERE inode = %" G_GUINT64_FORMAT
			" AND state = 'present'", poor_inode);
		gint64 again = qi(fx, "SELECT id FROM library_file WHERE inode = %" G_GUINT64_FORMAT " AND state = 'present'",
			poor_inode);
		gint64 third;

		g_free(digest);
		digest = review_digest(fx, hearth);
		g_free(form);
		form = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&item=0&digest=%s&remove_%" G_GINT64_FORMAT
			"=yes", hearth, digest, again);
		reply = post_as(fx, fx->admin, review, "/duplicates/remove", form);
		g_assert_cmpuint(reply.status, ==, 303);
		axis_test_reply_clear(&reply);
		third = qi(fx, "SELECT id FROM import_recycle WHERE state = 'kept'");
		g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
		exec(fx, "UPDATE import_recycle SET state = 'restoring', restored_by = 'root', restored_at = now() - interval"
			" '10 minutes' WHERE id = %" G_GINT64_FORMAT, third);
		exec(fx, "UPDATE library_root SET media_type = 'downloads' WHERE id = %" G_GINT64_FORMAT, root);
		memset(&report, 0, sizeof(report));
		g_assert_true(axis_import_recover_restores(fx->import, 0, &report, &error));
		g_assert_no_error(error);
		exec(fx, "UPDATE library_root SET media_type = 'movies' WHERE id = %" G_GINT64_FORMAT, root);
		g_assert_cmpuint(report.recovered, ==, 1);
		assert_qf(fx, "kept", "SELECT state FROM import_recycle WHERE id = %" G_GINT64_FORMAT, third);
		g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
	}
}


/* A film's poor file removed on the Duplicates page: the recycle row. */
static gint64
remove_poor(
	Fixture     *fx,
	gint64       movie,
	gint64       poor
){
	g_autofree gchar *review = g_strdup_printf("/duplicates/review?module=movies&owner=%" G_GINT64_FORMAT "&item=0",
		movie);
	g_autofree gchar *token = NULL;
	g_autofree gchar *form = NULL;
	AxisTestReply reply;

	token = review_digest(fx, movie);
	form = g_strdup_printf("module=movies&owner=%" G_GINT64_FORMAT "&item=0&digest=%s&remove_%" G_GINT64_FORMAT "=yes",
		movie, token, poor);
	reply = post_as(fx, fx->admin, review, "/duplicates/remove", form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	axis_test_reply_clear(&reply);
	return qi(fx, "SELECT id FROM import_recycle WHERE state = 'kept' ORDER BY id DESC LIMIT 1");
}

/* The row put back by "root": its review, then the put back.  The review's
 * words of how it is linked are returned. */
static gchar *
put_back(
	Fixture *fx,
	gint64   row
){
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisImportRestore) preview = NULL;
	g_autoptr(AxisImportRestore) after = NULL;
	AxisImportRestoreOutcome outcome = AXIS_IMPORT_RESTORE_REFUSED;
	gchar *standing;

	g_assert_true(axis_import_restore_preview(fx->import, row, &preview, &error));
	g_assert_no_error(error);
	g_assert_null(preview->refused);
	standing = g_strdup(preview->link_standing);
	g_assert_true(axis_import_restore(fx->import, row, preview->digest, "root", &outcome, &after, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_RESTORE_DONE);
	return standing;
}

/*
 * by-hand, after the owner's decision on standing: a file put back gets the
 * standing its link had when it was removed.  An ordinary import's file comes
 * back not kept by hand; one linked by hand by another person comes back with
 * that person's facts, not those of the one who puts it back; one brought
 * over comes back brought over; a row that stored no standing comes back
 * ordinary, and the review says so.
 */
static void
test_restore_standing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *standing = NULL;
	g_autofree gchar *path = NULL;
	gint64 good = 0;
	gint64 poor = 0;
	gint64 movie;
	gint64 row;
	guint64 inode;

	/* An ordinary import's file. */
	movie = two_files(fx, "107", "Hearth (1995) {tmdb-6001}", FALSE, &good, &poor);
	path = path_of(fx, poor);
	inode = inode_of(path);
	row = remove_poor(fx, movie, poor);
	assert_qf(fx, "false||||", "SELECT link_kept::text || '|' || coalesce(link_kept_how, '') || '|' ||"
		" coalesce(link_hand_how, '') || '|' || coalesce(link_hand_by, '') || '|' || coalesce(link_hand_at::text, '')"
		" FROM import_recycle WHERE id = %" G_GINT64_FORMAT, row);
	standing = put_back(fx, row);
	g_assert_cmpstr(standing, ==, "as it was when it was removed: an ordinary link, not kept by hand");
	assert_qf(fx, "false|false|false|-|-|-", "SELECT " AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND("lf.id") "::text || '|' ||"
		" mf.kept::text || '|' || " AXIS_LIBRARY_SQL_FILE_BROUGHT("lf.id") "::text || '|' ||"
		" coalesce(mf.hand_how, '-') || '|' || coalesce(mf.hand_by, '-') || '|' || coalesce(mf.hand_at::text, '-')"
		" FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id WHERE lf.inode = %" G_GUINT64_FORMAT
		" AND lf.state = 'present' AND mf.movie_id = %" G_GINT64_FORMAT, inode, movie);
	g_clear_pointer(&standing, g_free);
	g_clear_pointer(&path, g_free);

	/* Linked by hand by another person: their facts come back, not root's. */
	movie = two_files(fx, "108", "Rokan (1998) {tmdb-6002}", FALSE, &good, &poor);
	path = path_of(fx, poor);
	inode = inode_of(path);
	exec(fx, "UPDATE movie_file SET hand_how = 'linked', hand_by = 'mina',"
		" hand_at = '2026-03-04 05:06:07+00', kept = true WHERE file_id = %" G_GINT64_FORMAT, poor);
	row = remove_poor(fx, movie, poor);
	assert_qf(fx, "true|linked|mina", "SELECT link_kept::text || '|' || link_hand_how || '|' || link_hand_by"
		" FROM import_recycle WHERE id = %" G_GINT64_FORMAT, row);
	standing = put_back(fx, row);
	g_assert_cmpstr(standing, ==, "as it was when it was removed: a link made by hand by mina, kept by hand");
	assert_qf(fx, "true|linked|mina|2026-03-04 05:06:07+00|true", "SELECT " AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND("lf.id")
		"::text || '|' || mf.hand_how || '|' || mf.hand_by || '|' || (mf.hand_at AT TIME ZONE 'UTC')::text || '+00|'"
		" || mf.kept::text FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id WHERE lf.inode = %"
		G_GUINT64_FORMAT " AND lf.state = 'present' AND mf.movie_id = %" G_GINT64_FORMAT, inode, movie);
	g_clear_pointer(&standing, g_free);
	g_clear_pointer(&path, g_free);

	/* Brought over by migration. */
	movie = two_files(fx, "109", "Colliery (2004) {tmdb-6004}", FALSE, &good, &poor);
	path = path_of(fx, poor);
	inode = inode_of(path);
	exec(fx, "UPDATE movie_file SET hand_how = 'brought', hand_by = 'root',"
		" hand_at = now(), kept = true, kept_how = 'brought' WHERE file_id = %" G_GINT64_FORMAT, poor);
	row = remove_poor(fx, movie, poor);
	standing = put_back(fx, row);
	g_assert_cmpstr(standing, ==, "as it was when it was removed: brought over from another app, so not upgraded "
		"automatically");
	assert_qf(fx, "false|true|brought|brought", "SELECT " AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND("lf.id")
		"::text || '|' || " AXIS_LIBRARY_SQL_FILE_BROUGHT("lf.id") "::text || '|' || mf.hand_how || '|' || mf.kept_how"
		" FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id WHERE lf.inode = %" G_GUINT64_FORMAT
		" AND lf.state = 'present' AND mf.movie_id = %" G_GINT64_FORMAT, inode, movie);
	g_clear_pointer(&standing, g_free);
	g_clear_pointer(&path, g_free);

	/* A row recycled before the standing was stored: ordinary, and the
	 * review says why. */
	movie = two_files(fx, "110", "Thistle (1981) {tmdb-6005}", FALSE, &good, &poor);
	path = path_of(fx, poor);
	inode = inode_of(path);
	exec(fx, "UPDATE movie_file SET hand_how = 'linked', hand_by = 'mina', hand_at = now(),"
		" kept = true WHERE file_id = %" G_GINT64_FORMAT, poor);
	row = remove_poor(fx, movie, poor);
	exec(fx, "UPDATE import_recycle SET link_kept = NULL, link_kept_how = NULL, link_hand_how = NULL,"
		" link_hand_by = NULL, link_hand_at = NULL WHERE id = %" G_GINT64_FORMAT, row);
	standing = put_back(fx, row);
	assert_contains(standing, "did not record how it was linked");
	assert_contains(standing, "an ordinary link, not kept by hand");
	assert_qf(fx, "false|-", "SELECT " AXIS_LIBRARY_SQL_FILE_KEPT_BY_HAND("lf.id") "::text || '|' ||"
		" coalesce(mf.hand_how, '-') FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
		" WHERE lf.inode = %" G_GUINT64_FORMAT " AND lf.state = 'present' AND mf.movie_id = %" G_GINT64_FORMAT,
		inode, movie);
}

/* A video file of the series folder @rel, scanned and analysed, linked to
 * @series' episodes @episodes ("1,2", numbers of season 1): its id. */
static gint64
series_file(
	Fixture     *fx,
	gint64       series,
	const gchar *rel,
	const gchar *line,
	const gchar *episodes,
	guint        seed
){
	g_autofree gchar *path = g_build_filename(fx->shows, rel, NULL);
	gint64 file;

	write_media(path, line, 64 * 1024 + seed * 1024, seed);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->series_root));
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
	file = qi(fx, "SELECT id FROM library_file WHERE rel_path = '%s'", rel);
	exec(fx, "INSERT INTO series_file (file_id, series_id, quality, release_name, linked_by) VALUES (%" G_GINT64_FORMAT
		", %" G_GINT64_FORMAT ", 'webdl_1080p', 'Harbour.Lights.S01.1080p.WEB-DL.x264-GRP', 'root')", file, series);
	exec(fx, "INSERT INTO series_file_episode (file_id, episode_id) SELECT %" G_GINT64_FORMAT ", e.id FROM series_episode e"
		" WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = 1 AND e.number = ANY ('{%s}'::integer[])"
		" AND e.gone_at IS NULL", file, series, episodes);
	exec(fx, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec, mtime_nsec, ctime_sec,"
		" ctime_nsec, inode, container, duration_ms, resolution_class) SELECT f.id, 'ok', 1, f.size, f.mtime_sec,"
		" f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 'matroska', 45 * 60000, '1080p' FROM library_file f"
		" WHERE f.id = %" G_GINT64_FORMAT, file);
	return file;
}

/*
 * by-hand, part 4, for a series: a file that holds S01E01 and S01E02,
 * removed as a duplicate of S01E01, is put back linked to both episodes
 * again, with its quality and release name.
 */
static void
test_restore_double(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(AxisImportRestore) preview = NULL;
	g_autoptr(AxisImportRestore) after = NULL;
	gint64 series = add_harbour(fx);
	gint64 double_file = series_file(fx, series, "Harbour Lights (2024)/Season 01/double.mkv", DOUBLE_LINE, "1,2", 41);
	gint64 first = series_file(fx, series, "Harbour Lights (2024)/Season 01/first.mkv", EPISODE_LINE, "1", 42);
	gint64 e1 = qi(fx, "SELECT id FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " AND season_number = 1"
		" AND number = 1", series);
	g_autofree gchar *review = g_strdup_printf("/duplicates/review?module=tv&owner=%" G_GINT64_FORMAT "&item=%"
		G_GINT64_FORMAT, series, e1);
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *place = g_build_filename(fx->shows, "Harbour Lights (2024)", "Season 01", "double.mkv", NULL);
	AxisImportRestoreOutcome outcome = AXIS_IMPORT_RESTORE_REFUSED;
	AxisTestReply reply;
	guint64 inode = inode_of(place);
	gint64 row;

	/* S01E02 keeps a file of its own, so the double may go from S01E01.  The
	 * double was assigned by hand by another person, who is not the one who
	 * puts it back. */
	exec(fx, "UPDATE series_file SET hand_how = 'assigned', hand_by = 'mina', hand_at = '2026-03-04 05:06:07+00',"
		" kept = true WHERE file_id = %" G_GINT64_FORMAT, double_file);
	series_file(fx, series, "Harbour Lights (2024)/Season 01/second.mkv", EPISODE_LINE, "2", 43);
	reply = get_as(fx, fx->admin, review);
	g_assert_cmpuint(reply.status, ==, 200);
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("module=tv&owner=%" G_GINT64_FORMAT "&item=%" G_GINT64_FORMAT "&digest=%s&remove_%"
		G_GINT64_FORMAT "=yes", series, e1, digest, double_file);
	reply = post_as(fx, fx->admin, review, "/duplicates/remove", form);
	if (reply.status != 303)
		g_error("expected a redirect, got %u:\n%s", reply.status, reply.body);
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(place, G_FILE_TEST_EXISTS));
	/* The row says what it held: both episodes. */
	assert_qf(fx, "tv|2|webdl_1080p", "SELECT owner_module || '|' || cardinality(owner_items) || '|' || link_quality"
		" FROM import_recycle");
	row = qi(fx, "SELECT id FROM import_recycle");
	g_assert_true(axis_import_restore_preview(fx->import, row, &preview, &error));
	g_assert_no_error(error);
	g_assert_null(preview->refused);
	g_assert_cmpstr(preview->link_label, ==, "Harbour Lights (2024) S01E01-E02");
	g_assert_true(axis_import_restore(fx->import, row, preview->digest, "root", &outcome, &after, &error));
	g_assert_no_error(error);
	g_assert_cmpint(outcome, ==, AXIS_IMPORT_RESTORE_DONE);
	g_assert_cmpuint(inode_of(place), ==, inode);
	/* Linked to both episodes again, as it was: assigned by mina, not by root. */
	assert_qf(fx, "1,2|assigned|mina|2026-03-04 05:06:07+00|true|webdl_1080p", "SELECT string_agg(e.number::text, ','"
		" ORDER BY e.number) || '|' || min(sf.hand_how) || '|' || min(sf.hand_by) || '|' ||"
		" (min(sf.hand_at) AT TIME ZONE 'UTC')::text || '+00|' || bool_and(sf.kept)::text || '|' || min(sf.quality)"
		" FROM library_file lf JOIN series_file sf ON sf.file_id = lf.id"
		" JOIN series_file_episode x ON x.file_id = lf.id JOIN series_episode e ON e.id = x.episode_id"
		" WHERE lf.inode = %" G_GUINT64_FORMAT " AND lf.state = 'present'", inode);
	assert_qf(fx, "1", "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT, first);
}


/*
 * "Import anyway" is offered by what the import recorded as blocking it,
 * for a series as for a movie: a series import's files carry no role
 * "film", and its page once never showed the button, though the action
 * would have worked.
 */
static void
test_anyway_for_a_series(Fixture *fx, gconstpointer data G_GNUC_UNUSED)
{
	static const gchar insert[] = "INSERT INTO import (module, title_label, source_volume_id, source_path,"
		" release_name, protocol, state, reason, reason_text, blockers) VALUES ('tv', 'Harbour Lights (2024)',"
		" %" G_GINT64_FORMAT ", 'downloads/axis/Harbour.Lights.S01E01.1080p.WEB-DL.x264-MADEUP',"
		" 'Harbour.Lights.S01E01.1080p.WEB-DL.x264-MADEUP', 'usenet', 'blocked', '%s', 'The file runs 45 min;"
		" S01E01 runs 1 h 00 min.', '[{\"c\": \"%s\", \"o\": %s, \"t\": \"The file runs 45 min; S01E01 runs"
		" 1 h 00 min.\"}]') RETURNING id";
	g_autofree gchar *may = NULL;
	g_autofree gchar *may_not = NULL;

	may = q(fx, insert, fx->volume_id, "runtime", "runtime", "true");
	g_assert_nonnull(may);
	assert_import_page(fx, g_ascii_strtoll(may, NULL, 10), "Import anyway", NULL);
	/* A blocker that cannot be overridden: no button. */
	may_not = q(fx, insert, fx->volume_id, "runtime", "runtime", "false");
	g_assert_nonnull(may_not);
	assert_import_page(fx, g_ascii_strtoll(may_not, NULL, 10), "Ways to resolve this import", "Import anyway");
}

/* ── Import all anyway (import-all-anyway) ──────────────────────── */

/* An import of @module for @label in @state ("blocked" or "partial"),
 * stopped by @code, which "import anyway" can override when @overridable;
 * its id. */
static gint64
stopped_import(
	Fixture     *fx,
	const gchar *module,
	const gchar *label,
	const gchar *release,
	const gchar *state,
	const gchar *code,
	gboolean     overridable
){
	g_autofree gchar *id = q(fx, "INSERT INTO import (module, title_label, source_volume_id, source_path,"
		" release_name, protocol, state, reason, reason_text, blockers, finished_at) VALUES ('%s', '%s', %"
		G_GINT64_FORMAT ", 'downloads/axis/%s', '%s', 'usenet', '%s', '%s', 'The file runs 1 h 32 min; the title"
		" runs 1 h 58 min.', '[{\"c\": \"%s\", \"o\": %s, \"t\": \"The file runs 1 h 32 min; the title runs 1 h 58"
		" min.\"}]', %s) RETURNING id", module, label, fx->volume_id, release, release, state, code, code,
		overridable ? "true" : "false", g_strcmp0(state, "partial") == 0 ? "now()" : "NULL");

	g_assert_nonnull(id);
	return g_ascii_strtoll(id, NULL, 10);
}

/* The ids the page's "Import the selected anyway" form carries a tick
 * for, in the order of the page ("12,15,40"). */
static gchar *
anyway_ids_of(const gchar *body)
{
	g_autoptr(GRegex) tick = g_regex_new("<input[^>]*name=\"pick_([0-9]+)\"", 0, 0, NULL);
	g_autoptr(GMatchInfo) info = NULL;
	GString *ids = g_string_new(NULL);

	g_regex_match(tick, body, 0, &info);
	while (g_match_info_matches(info)) {
		g_autofree gchar *id = g_match_info_fetch(info, 1);

		g_string_append_printf(ids, "%s%s", ids->len > 0 ? "," : "", id);
		g_match_info_next(info, NULL);
	}
	return g_string_free(ids, FALSE);
}

/* The tag of the tick of @id, which is ticked and named for a screen reader;
 * NULL when there is none. */
static gchar *
anyway_tick_of(
	const gchar *body,
	gint64       id
){
	g_autofree gchar *pattern = g_strdup_printf("<input[^>]*name=\"pick_%" G_GINT64_FORMAT "\"[^>]*>", id);
	g_autoptr(GRegex) tick = g_regex_new(pattern, 0, 0, NULL);
	g_autoptr(GMatchInfo) info = NULL;

	if (!g_regex_match(tick, body, 0, &info))
		return NULL;
	return g_match_info_fetch(info, 0);
}

/*
 * "Import the selected anyway" on the Imports page has a tick, ticked, for
 * the blocked imports whose own page offers "Import anyway", and for those
 * alone, in one form that wraps the table.  Its post takes the ticked ones
 * as that page does (overridden in the user's name, recorded, queued),
 * leaves the others as they are, takes none that was blocked after the page
 * was shown, and comes back to the card with a notice that counts what was
 * queued and what was left.  Without a tick, its confirmation, its token or
 * an administrator it changes nothing.
 */
static void
test_anyway_all(Fixture *fx, gconstpointer data G_GNUC_UNUSED)
{
	g_autofree gchar *ids = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *no_tick = NULL;
	g_autofree gchar *expected = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *after = NULL;
	gint64 offline;
	gint64 orchard;
	gint64 meridian;
	gint64 harbour;
	gint64 brook;
	gint64 partial;
	gint64 later;
	g_autofree gchar *tag = NULL;
	AxisTestReply reply;

	/* Nothing that "import anyway" can override: no form. */
	offline = stopped_import(fx, "movies", "Copper Valley (2007)", "Copper.Valley.2007.1080p.BluRay.x264-MADEUP",
		"blocked", "volume_offline", FALSE);
	reply = get_as(fx, fx->admin, "/imports");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Copper Valley (2007)");
	assert_lacks(reply.body, "/imports/anyway");
	assert_lacks(reply.body, "I checked: these are the right files");
	assert_lacks(reply.body, "pick_");
	axis_test_reply_clear(&reply);

	/* Two movies and a series' episode it can override; one partly
	 * imported, which it never takes. */
	orchard = stopped_import(fx, "movies", "Lantern Orchard (2003)", "Lantern.Orchard.2003.1080p.BluRay.x264-MADEUP",
		"blocked", "runtime", TRUE);
	meridian = stopped_import(fx, "movies", "Quiet Meridian (2015)", "Quiet.Meridian.2015.1080p.WEB-DL.x264-MADEUP",
		"blocked", "wrong_name", TRUE);
	harbour = stopped_import(fx, "tv", "Harbour Lights (2024)", "Harbour.Lights.S01E01.1080p.WEB-DL.x264-MADEUP",
		"blocked", "runtime", TRUE);
	brook = stopped_import(fx, "movies", "Silver Brook (2012)", "Silver.Brook.2012.1080p.BluRay.x264-MADEUP",
		"blocked", "runtime", TRUE);
	partial = stopped_import(fx, "movies", "Thornbury Gate (1999)", "Thornbury.Gate.1999.1080p.BluRay.x264-MADEUP",
		"partial", "runtime", TRUE);
	reply = get_as(fx, fx->admin, "/imports");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "id=\"imports-blocked\"");
	assert_contains(reply.body, "4 of the imports below are blocked only by what");
	assert_contains(reply.body, "Untick the ones to leave out.");
	assert_contains(reply.body, "Each ticked import is imported anyway as on its own page, and what you override is "
		"recorded with your name.");
	assert_contains(reply.body, "I checked: these are the right files");
	assert_contains(reply.body, "Import the selected anyway");
	assert_lacks(reply.body, "Import all");
	assert_lacks(reply.body, "name=\"ids\"");
	assert_lacks(reply.body, "name=\"shown\"");
	/* One form wraps the blocked table; the waiting table has no tick. */
	{
		g_autoptr(GRegex) wrapped = g_regex_new("<form[^>]*action=\"/imports/anyway\".*?<table.*?Lantern Orchard.*?"
			"</table>.*?</form>", G_REGEX_DOTALL, 0, NULL);

		g_assert_true(g_regex_match(wrapped, reply.body, 0, NULL));
	}
	/* The column keeps its heading; the box there ticks every row or none. */
	assert_contains(reply.body, "<th class=\"col-text\" scope=\"col\">Include<input ");
	/* A tick, ticked and named, for the overridable rows only. */
	tag = anyway_tick_of(reply.body, orchard);
	g_assert_nonnull(tag);
	assert_contains(tag, "checked");
	assert_contains(tag, "aria-label=\"Import anyway: Lantern Orchard (2003)\"");
	assert_contains(tag, "value=\"yes\"");
	g_clear_pointer(&tag, g_free);
	g_assert_null((tag = anyway_tick_of(reply.body, offline)));
	g_assert_null((tag = anyway_tick_of(reply.body, partial)));
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	axis_test_web_assert_tables(reply.body);
	ids = anyway_ids_of(reply.body);
	expected = g_strdup_printf("%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT,
		orchard, meridian, harbour, brook);
	g_assert_cmpstr(ids, ==, expected);
	save_page("imports-anyway-all.html", reply.body);
	axis_test_reply_clear(&reply);
	/* A viewer sees the list, and no form. */
	reply = get_as(fx, fx->viewer, "/imports");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Lantern Orchard (2003)");
	assert_lacks(reply.body, "/imports/anyway");
	axis_test_reply_clear(&reply);

	/* No token, a viewer, no tick, or a tick whose name is not an id:
	 * refused, and nothing changed. */
	/* The page's own post with brook unticked: the ticks of the other three,
	 * and nothing else of the list. */
	form = g_strdup_printf("pick_%" G_GINT64_FORMAT "=yes&pick_%" G_GINT64_FORMAT "=yes&pick_%" G_GINT64_FORMAT
		"=yes&confirm=yes", orchard, meridian, harbour);
	no_tick = g_strdup_printf("pick_%" G_GINT64_FORMAT "=yes", orchard);
	reply = post_as(fx, fx->admin, NULL, "/imports/anyway", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/imports", "/imports/anyway", form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", no_tick);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Tick the box to confirm.");
	axis_test_reply_clear(&reply);
	/* None ticked (a tick that is not "yes" is none): nothing done. */
	reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Tick at least one import.");
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", "pick_1=no&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Tick at least one import.");
	axis_test_reply_clear(&reply);
	/* A name that is not an id. */
	reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", "pick_x1=yes&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", "pick_-2=yes&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", "pick_0=yes&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", "pick_1234567890123456789=yes&confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "0", "SELECT count(*) FROM import_action");
	assert_qf(fx, "5/1", "SELECT count(*) FILTER (WHERE state = 'blocked') || '/' || count(*) FILTER (WHERE state ="
		" 'partial') FROM import");
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE dedupe_key LIKE '" AXIS_IMPORT_KEY_PREFIX "%%'");

	/* Between the page and the post, another person retries one of them,
	 * and another import is blocked. */
	exec(fx, "UPDATE import SET state = 'waiting', reason = NULL, reason_text = NULL, blockers = '[]'"
		" WHERE id = %" G_GINT64_FORMAT, meridian);
	later = stopped_import(fx, "movies", "Harbour of Glass (2010)", "Harbour.of.Glass.2010.1080p.WEB-DL.x264-MADEUP",
		"blocked", "runtime", TRUE);

	reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", form);
	g_assert_cmpuint(reply.status, ==, 303);
	location = g_strdup(axis_test_reply_header(&reply, "Location"));
	g_assert_true(g_str_has_prefix(location,
		"/imports?queued=2&cannot=2&unticked=2&gone=1&done=import_all"));
	assert_back_to_place(fx, &reply, "imports-blocked");

	/* Each one as its own page takes it: overridden in the user's name,
	 * recorded with the user, queued. */
	assert_qf(fx, "waiting/{runtime}/root", "SELECT state || '/' || override_codes::text || '/' || override_by"
		" FROM import WHERE id = %" G_GINT64_FORMAT, orchard);
	assert_qf(fx, "waiting/{runtime}/root", "SELECT state || '/' || override_codes::text || '/' || override_by"
		" FROM import WHERE id = %" G_GINT64_FORMAT, harbour);
	assert_qf(fx, "2", "SELECT count(*) FROM import_action WHERE action = 'import_anyway' AND by_user = 'root'"
		" AND import_id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")", orchard, harbour);
	assert_qf(fx, "2", "SELECT count(*) FROM import_action");
	assert_qf(fx, "1", "SELECT count(*) FROM job WHERE dedupe_key = '" AXIS_IMPORT_KEY_PREFIX "%" G_GINT64_FORMAT
		"' AND state = 'queued'", orchard);
	assert_qf(fx, "1", "SELECT count(*) FROM job WHERE dedupe_key = '" AXIS_IMPORT_KEY_PREFIX "%" G_GINT64_FORMAT
		"' AND state = 'queued'", harbour);
	/* The others are as they were: the disk away, the partly imported one,
	 * the one left unticked, the one blocked since, and the one retried
	 * meanwhile. */
	assert_qf(fx, "blocked/runtime/", "SELECT state || '/' || reason || '/' || coalesce(override_by, '')"
		" FROM import WHERE id = %" G_GINT64_FORMAT, brook);
	assert_qf(fx, "blocked/volume_offline/", "SELECT state || '/' || reason || '/' || coalesce(override_by, '')"
		" FROM import WHERE id = %" G_GINT64_FORMAT, offline);
	assert_qf(fx, "partial/runtime/", "SELECT state || '/' || reason || '/' || coalesce(override_by, '')"
		" FROM import WHERE id = %" G_GINT64_FORMAT, partial);
	assert_qf(fx, "blocked/runtime/", "SELECT state || '/' || reason || '/' || coalesce(override_by, '')"
		" FROM import WHERE id = %" G_GINT64_FORMAT, later);
	assert_qf(fx, "waiting/", "SELECT state || '/' || coalesce(override_by, '') FROM import WHERE id = %"
		G_GINT64_FORMAT, meridian);

	/* The page after the redirect says what was done, and offers the one
	 * blocked since. */
	after = g_strndup(location, strcspn(location, "#"));
	reply = get_as(fx, fx->admin, after);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "2 imports are queued again, with what blocked them overridden in your name.");
	assert_contains(reply.body, "4 are left as they are: 2 that &quot;Import anyway&quot; cannot override, 2 that were "
		"not ticked (left out, or blocked after the page was shown). Open each to see what blocks it.");
	assert_contains(reply.body, "1 was no longer blocked, and was left alone.");
	assert_contains(reply.body, "Import the selected anyway");
	assert_contains(reply.body, "2 of the imports below are blocked only by what");
	g_clear_pointer(&ids, g_free);
	ids = anyway_ids_of(reply.body);
	g_free(expected);
	expected = g_strdup_printf("%" G_GINT64_FORMAT ",%" G_GINT64_FORMAT, brook, later);
	g_assert_cmpstr(ids, ==, expected);
	save_page("imports-anyway-all-done.html", reply.body);
	axis_test_reply_clear(&reply);

	/* A ticked import that is no longer blocked: it counts as gone, and
	 * what was not ticked as not ticked. */
	{
		g_autofree gchar *gone_form = g_strdup_printf("pick_%" G_GINT64_FORMAT "=yes&confirm=yes", meridian);

		reply = post_as(fx, fx->admin, "/imports", "/imports/anyway", gone_form);
		g_assert_cmpuint(reply.status, ==, 303);
		g_assert_true(g_str_has_prefix(axis_test_reply_header(&reply, "Location"),
			"/imports?queued=0&cannot=2&unticked=2&gone=1&done=import_all"));
		axis_test_reply_clear(&reply);
	}
	assert_qf(fx, "2", "SELECT count(*) FROM import_action");

	/* The notice's words for one, and for a refusal; a count that is not a
	 * number is none; without its word there is no notice. */
	reply = get_as(fx, fx->admin, "/imports?done=import_all&queued=1&refused=1&gone=x&at=imports-blocked");
	assert_contains(reply.body, "1 import is queued again, with what blocked it overridden in your name.");
	assert_contains(reply.body, "1 is left as it is: 1 that Axis refused when it looked again. Open it to see what "
		"blocks it.");
	assert_lacks(reply.body, "no longer blocked");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports?done=import_all&queued=0&gone=2");
	assert_contains(reply.body, "No import was queued. 2 were no longer blocked, and were left alone.");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports?queued=5");
	assert_lacks(reply.body, "queued again");
	assert_lacks(reply.body, "No import was queued");
	axis_test_reply_clear(&reply);
}

/* The first tag of @element whose attributes match @attribute. */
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

/* How many times @needle is in @haystack. */
static guint
count_of(
	const gchar *haystack,
	const gchar *needle
){
	const gchar *at;
	guint n = 0;

	for (at = strstr(haystack, needle); at != NULL; at = strstr(at + strlen(needle), needle))
		n++;
	return n;
}

/* The Blocked imports card as "picks" leaves it: every tick ticked or none,
 * the heading's box the same, and its htmx asking for the other way. */
static void
assert_picks(
	const gchar *body,
	gboolean     ticked,
	gint64       first,
	gint64       second
){
	g_autofree gchar *box = tag_of(body, "input", "id=\"imports-picks-all\"");
	g_autofree gchar *table = tag_of(body, "table", "id=\"imports-picks\"");
	g_autofree gchar *one = NULL;
	g_autofree gchar *two = NULL;

	g_assert_nonnull(box);
	assert_contains(box, "type=\"checkbox\"");
	assert_contains(box, "aria-label=\"Select all imports on this page\"");
	assert_contains(box, ticked ? "hx-get=\"/imports?picks=none\"" : "hx-get=\"/imports?picks=all\"");
	assert_contains(box, "hx-trigger=\"change\"");
	assert_contains(box, "hx-target=\"#imports-picks\"");
	assert_contains(box, "hx-select=\"#imports-picks\"");
	assert_contains(box, "hx-swap=\"outerHTML\"");
	/* Never posted with the form. */
	assert_lacks(box, "name=");
	if (ticked)
		assert_contains(box, "checked");
	else
		assert_lacks(box, "checked");
	/* One box, in the heading of the ticks' column, which keeps its word;
	 * the table it swaps has the id. */
	g_assert_cmpuint(count_of(body, "hx-select="), ==, 1);
	assert_contains(body, "<th class=\"col-text\" scope=\"col\">Include<input ");
	g_assert_nonnull(table);
	assert_contains(table, "kind-imports-pick");
	/* The links, for a phone and a browser without htmx: back at the card. */
	assert_contains(body, "<a href=\"/imports?picks=all#imports-blocked\">Select all</a>");
	assert_contains(body, "<a href=\"/imports?picks=none#imports-blocked\">Select none</a>");
	/* Each tick as the box is. */
	one = anyway_tick_of(body, first);
	two = anyway_tick_of(body, second);
	g_assert_nonnull(one);
	g_assert_nonnull(two);
	if (ticked) {
		assert_contains(one, "checked");
		assert_contains(two, "checked");
	} else {
		assert_lacks(one, "checked");
		assert_lacks(two, "checked");
	}
	assert_csp_clean(body);
	assert_lacks(body, "<noscript");
}

/*
 * Select all and Select none on Blocked imports (select-all): the box in
 * the heading of Include, ticked as every tick is by default, and the two
 * links.  "picks=none" in the address unticks every tick and the box,
 * "picks=all" ticks them, any other value is the default.  htmx asks for the
 * same page and takes the table from it (a fragment, with the table's id).
 * Nothing is stored: a post from a page with "picks" takes the ticks it
 * sends, as before, and comes back without "picks".
 */
static void
test_anyway_select_all(Fixture *fx, gconstpointer data G_GNUC_UNUSED)
{
	g_autofree gchar *form = NULL;
	g_autofree gchar *location = NULL;
	gint64 offline;
	gint64 orchard;
	gint64 meridian;
	AxisTestReply reply;

	offline = stopped_import(fx, "movies", "Copper Valley (2007)", "Copper.Valley.2007.1080p.BluRay.x264-MADEUP",
		"blocked", "volume_offline", FALSE);
	orchard = stopped_import(fx, "movies", "Lantern Orchard (2003)", "Lantern.Orchard.2003.1080p.BluRay.x264-MADEUP",
		"blocked", "runtime", TRUE);
	meridian = stopped_import(fx, "movies", "Quiet Meridian (2015)", "Quiet.Meridian.2015.1080p.WEB-DL.x264-MADEUP",
		"blocked", "wrong_name", TRUE);

	/* By default: every tick ticked, so is the box, which asks for none. */
	reply = get_as(fx, fx->admin, "/imports");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_picks(reply.body, TRUE, orchard, meridian);
	g_assert_null(anyway_tick_of(reply.body, offline));
	save_page("imports-picks-default.html", reply.body);
	axis_test_reply_clear(&reply);

	/* None: no tick ticked, nor the box, which asks for all. */
	reply = get_as(fx, fx->admin, "/imports?picks=none");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_picks(reply.body, FALSE, orchard, meridian);
	assert_contains(reply.body, "Each of them has a box, ticked unless you selected none.");
	axis_test_reply_clear(&reply);

	/* All, and a value that is neither: as the default. */
	reply = get_as(fx, fx->admin, "/imports?picks=all");
	assert_picks(reply.body, TRUE, orchard, meridian);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports?picks=some");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_picks(reply.body, TRUE, orchard, meridian);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports?picks=");
	assert_picks(reply.body, TRUE, orchard, meridian);
	axis_test_reply_clear(&reply);

	/* What the box asks htmx for: the page's content, the table in it with
	 * its id, and the box the other way. */
	{
		const gchar *extra[] = { "HX-Request", "true", "HX-Target", "imports-picks", "HX-Trigger",
			"imports-picks-all", NULL };

		reply = axis_test_web_request(fx->session, fx->port, "GET", "/imports?picks=none", fx->admin, extra, NULL);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_lacks(reply.body, "<html");
		assert_picks(reply.body, FALSE, orchard, meridian);
		axis_test_reply_clear(&reply);
	}

	/* A viewer: the list alone, no box and no links. */
	reply = get_as(fx, fx->viewer, "/imports?picks=all");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Lantern Orchard (2003)");
	assert_lacks(reply.body, "imports-picks");
	assert_lacks(reply.body, "Select none");
	axis_test_reply_clear(&reply);

	/* The post from a page with picks=none: what it sends, as before, and
	 * back to the list as it opens by default. */
	form = g_strdup_printf("pick_%" G_GINT64_FORMAT "=yes&confirm=yes", meridian);
	reply = post_as(fx, fx->admin, "/imports?picks=none", "/imports/anyway", form);
	g_assert_cmpuint(reply.status, ==, 303);
	location = g_strdup(axis_test_reply_header(&reply, "Location"));
	g_assert_true(g_str_has_prefix(location, "/imports?queued=1&cannot=1&unticked=1&done=import_all"));
	g_assert_null(strstr(location, "picks"));
	axis_test_reply_clear(&reply);
	assert_qf(fx, "waiting/{wrong_name}/root", "SELECT state || '/' || override_codes::text || '/' || override_by"
		" FROM import WHERE id = %" G_GINT64_FORMAT, meridian);
	assert_qf(fx, "blocked/", "SELECT state || '/' || coalesce(override_by, '') FROM import WHERE id = %"
		G_GINT64_FORMAT, orchard);
	/* None ticked from a page with picks=none: refused as before. */
	reply = post_as(fx, fx->admin, "/imports?picks=none", "/imports/anyway", "confirm=yes");
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "Tick at least one import.");
	axis_test_reply_clear(&reply);
	assert_qf(fx, "1", "SELECT count(*) FROM import_action");
}

/* ── Playing a file of a download ───────────────────────────────── */

#define ROKAN_RELEASE "Rokan.1998.1080p.BluRay.x264-GRP"
#define ROKAN_FILE    "Rokan.1998.1080p.BluRay.x264-GRP.mkv"

/* The position of the file of @import whose name starts with @prefix. */
static gint
position_of(
	Fixture     *fx,
	gint64       import_id,
	const gchar *prefix
){
	return (gint)qi(fx, "SELECT position FROM import_file WHERE import_id = %" G_GINT64_FORMAT " AND path LIKE '%s%%'",
		import_id, prefix);
}

static gchar *
play_page(
	gint64 import_id,
	gint   position
){
	return g_strdup_printf("/imports/%" G_GINT64_FORMAT "/files/%d/play", import_id, position);
}

static gchar *
play_stream(
	gint64 import_id,
	gint   position
){
	return g_strdup_printf("/imports/%" G_GINT64_FORMAT "/files/%d/stream", import_id, position);
}

static gchar *
rokan_path(Fixture *fx)
{
	return g_build_filename(fx->downloads, ROKAN_RELEASE, ROKAN_FILE, NULL);
}

/* Scenarios (preview-import-files): the Play link on a blocked import's
 * video files and not on its other files; not for a viewer; not for an
 * import whose files are gone from where they were. */
static void
test_play_link(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.rokan_import);
	g_autofree gchar *hearth = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.hearth_import);
	g_autofree gchar *colliery = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.colliery_import);
	g_autofree gchar *first = play_page(s.rokan_import, position_of(fx, s.rokan_import, ROKAN_FILE));
	g_autofree gchar *second = play_page(s.rokan_import, position_of(fx, s.rokan_import, "Rokan.1998.Directors"));
	g_autofree gchar *subtitle = play_page(s.hearth_import, position_of(fx, s.hearth_import,
		"Hearth.1995.1080p.BluRay.x264-GRP.en.srt"));
	gint sample_position = position_of(fx, s.hearth_import, "Hearth.1995.1080p.BluRay.x264-GRP-sample");
	g_autofree gchar *sample = play_page(s.hearth_import, sample_position);
	AxisTestReply reply;

	/* Blocked: both films, a link each. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_contains(reply.body, first);
	assert_contains(reply.body, second);
	save_page("import-play-link.html", reply.body);
	axis_test_reply_clear(&reply);
	/* Waiting (its probe is to be tried again): the file is there. */
	reply = get_as(fx, fx->admin, colliery);
	assert_contains(reply.body, "/files/0/play");
	axis_test_reply_clear(&reply);
	/* Not for someone who may not play. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "/files/");
	axis_test_reply_clear(&reply);

	/* Imported: its files are left where they were (a torrent left seeding),
	 * so its video files, but not its subtitle, have the link; once the
	 * download is removed with its files, none does. */
	reply = get_as(fx, fx->admin, hearth);
	assert_contains(reply.body, sample);
	assert_lacks(reply.body, subtitle);
	axis_test_reply_clear(&reply);
	exec(fx, "UPDATE import SET client_removal = 'done', folder_removal = 'done' WHERE id = %" G_GINT64_FORMAT,
		s.hearth_import);
	reply = get_as(fx, fx->admin, hearth);
	assert_lacks(reply.body, sample);
	axis_test_reply_clear(&reply);
	/* The player page refuses it too, and its stream. */
	reply = get_as(fx, fx->admin, sample);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "not left where they were");
	assert_lacks(reply.body, "<video");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *stream = play_stream(s.hearth_import, sample_position);

		reply = get_as(fx, fx->admin, stream);
		g_assert_cmpuint(reply.status, ==, 403);
		axis_test_reply_clear(&reply);
	}
	/* A file that is not a video is not played, whatever the address says. */
	{
		g_autofree gchar *stream = play_stream(s.hearth_import, position_of(fx, s.hearth_import,
			"Hearth.1995.1080p.BluRay.x264-GRP.en.srt"));

		exec(fx, "UPDATE import SET client_removal = NULL, folder_removal = NULL WHERE id = %" G_GINT64_FORMAT,
			s.hearth_import);
		reply = get_as(fx, fx->admin, stream);
		g_assert_cmpuint(reply.status, ==, 403);
		assert_contains(reply.body, "not a video file");
		axis_test_reply_clear(&reply);
	}
}

/* A part of a disc has no link, and says why. */
static void
test_play_disc(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.rokan_import);
	gint position = position_of(fx, s.rokan_import, ROKAN_FILE);
	g_autofree gchar *first = play_page(s.rokan_import, position);
	AxisTestReply reply;

	exec(fx, "UPDATE import_file SET path = 'VIDEO_TS/VTS_01_1.VOB' WHERE import_id = %" G_GINT64_FORMAT
		" AND position = %d", s.rokan_import, position);
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, first);
	assert_contains(reply.body, "part of a disc, which does not play alone");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, first);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "part of a disc");
	assert_lacks(reply.body, "<video");
	axis_test_reply_clear(&reply);
}

/* Two disc folders whose names begin alike ("Disc 1" and "Disc 10"): each
 * line of the files table folds the files of its own folder only. */
static void
test_disc_folds_by_folder(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.rokan_import);
	AxisTestReply reply;
	guint i;

	exec(fx, "UPDATE import SET discs = '[{\"kind\": \"dvd\", \"folder\": \"Disc 1\", \"shown\": \"Disc 1\", \"sets\": 1,"
		" \"titles\": []}, {\"kind\": \"dvd\", \"folder\": \"Disc 10\", \"shown\": \"Disc 10\", \"sets\": 1, \"titles\": []}]'"
		" WHERE id = %" G_GINT64_FORMAT, s.rokan_import);
	for (i = 0; i < 3; i++)
		exec(fx, "INSERT INTO import_file (import_id, position, path, kind, size, reasons) VALUES (%" G_GINT64_FORMAT
			", %u, '%s/VTS_01_%u.VOB', 'video', 2048, '[{\"c\": \"disc\", \"o\": false, \"t\": \"Part of the DVD disc"
			" folder.\"}]')", s.rokan_import, 900 + i, i == 0 ? "Disc 1" : "Disc 10", i + 1);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "1 files of the disc");
	assert_contains(reply.body, "2 files of the disc");
	assert_lacks(reply.body, "3 files of the disc");
	axis_test_reply_clear(&reply);
}

/*
 * An imported film made from a DVD title: the page says a conversion
 * profile can make it smaller; but when the title's check 3 allowed frames
 * with the timestamp of the one before (where the disc's pieces were
 * joined), it says instead that Axis does not convert it yet
 * (dvd-disc-folders).
 */
static void
test_disc_conversion_hint(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.hearth_import);
	AxisTestReply reply;

	exec(fx, "UPDATE import SET discs = '[{\"kind\": \"dvd\", \"folder\": \"\", \"shown\": \"VIDEO_TS\", \"sets\": 1,"
		" \"titles\": []}]' WHERE id = %" G_GINT64_FORMAT, s.hearth_import);
	exec(fx, "INSERT INTO import_disc_title (import_id, folder, title, state, evidence) VALUES (%" G_GINT64_FORMAT
		", '', 1, 'placed', '{\"decode\": {\"status\": \"ok\", \"code\": 0, \"error_bytes\": 0, \"said\": null}}')",
		s.hearth_import);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "A conversion profile can make it smaller");
	assert_lacks(reply.body, "Repeated timestamps from a DVD");
	axis_test_reply_clear(&reply);

	exec(fx, "UPDATE import_disc_title SET evidence = '{\"decode\": {\"status\": \"ok\", \"code\": 0, \"error_bytes\": 390,"
		" \"said\": \"[null @ 0x55d0c0ffee00] Application provided invalid\", \"equal_dts\": 3, \"other_bytes\": 0}}'"
		" WHERE import_id = %" G_GINT64_FORMAT, s.hearth_import);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "A conversion profile can make it smaller");
	assert_contains(reply.body, "Axis does not convert it yet");
	assert_contains(reply.body, "Repeated timestamps from a DVD");
	axis_test_reply_clear(&reply);
}

/*
 * A download that is the disc folder itself: its title, checked, is in the
 * work area of the download's disk, and the disc's card says so and why; a
 * title put beside a disc folder in a folder of its own is "In the download
 * as", as before (disc-download-is-the-disc).
 */
static void
test_disc_placed_in_work(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.hearth_import);
	AxisTestReply reply;

	exec(fx, "UPDATE import SET discs = '[{\"kind\": \"dvd\", \"folder\": \"\", \"shown\": \"VIDEO_TS\", \"sets\": 1,"
		" \"titles\": [{\"number\": 1, \"duration_ms\": 6000, \"parts\": 1, \"chapters\": 1}]}]' WHERE id = %"
		G_GINT64_FORMAT, s.hearth_import);
	exec(fx, "INSERT INTO import_disc_title (import_id, folder, title, state, placed_name, placed_inode) VALUES (%"
		G_GINT64_FORMAT ", '', 1, 'placed', '.axis-work/disc-7-1.mkv', 12)", s.hearth_import);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "disk as disc-7-1.mkv: the download is the disc folder itself, and Axis writes nothing "
		"inside a disc folder, so the import takes the file from there.");
	assert_lacks(reply.body, "In the download as");
	axis_test_reply_clear(&reply);

	exec(fx, "UPDATE import SET discs = '[{\"kind\": \"dvd\", \"folder\": \"Box/Disc 1\", \"shown\": \"Box/Disc 1\","
		" \"sets\": 1, \"titles\": [{\"number\": 1, \"duration_ms\": 6000, \"parts\": 1, \"chapters\": 1}]}]' WHERE id = %"
		G_GINT64_FORMAT, s.hearth_import);
	exec(fx, "UPDATE import_disc_title SET folder = 'Box/Disc 1', placed_name = 'Box/DVD title 01 from import 3"
		" (assembled by Axis, 7).mkv' WHERE import_id = %" G_GINT64_FORMAT, s.hearth_import);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "In the download as Box/DVD title 01 from import 3 (assembled by Axis, 7).mkv.");
	assert_lacks(reply.body, "In the work area");
	axis_test_reply_clear(&reply);
}

/* Scenarios: the stream returns the file's bytes, whole and by range, with
 * the headers of the library's players; the page names the import, the file
 * and what was read from it, and links back. */
static void
test_play_stream(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	g_autofree gchar *file = rokan_path(fx);
	g_autofree gchar *contents = NULL;
	gsize length = 0;
	gint position = position_of(fx, s.rokan_import, ROKAN_FILE);
	g_autofree gchar *stream = play_stream(s.rokan_import, position);
	g_autofree gchar *page = play_page(s.rokan_import, position);
	g_autofree gchar *back = g_strdup_printf("/imports/%" G_GINT64_FORMAT, s.rokan_import);
	const gchar *const range[] = { "Range", "bytes=10-99", NULL };
	const gchar *const tail[] = { "Range", "bytes=-100", NULL };
	AxisTestReply reply;

	g_assert_true(g_file_get_contents(file, &contents, &length, NULL));

	/* The page. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	save_page("import-play.html", reply.body);
	assert_contains(reply.body, "Rokan");
	assert_contains(reply.body, ROKAN_FILE);
	assert_contains(reply.body, "<video");
	assert_contains(reply.body, stream);
	assert_contains(reply.body, "2 h 50 min");
	assert_contains(reply.body, "1920x800, h264");
	assert_contains(reply.body, back);
	assert_contains(reply.body, "Back to the import");
	axis_test_reply_clear(&reply);

	/* The whole file. */
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(reply.length, ==, length);
	g_assert_cmpmem(reply.body, reply.length, contents, length);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Accept-Ranges"), ==, "bytes");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Type"), ==, "video/x-matroska");
	g_assert_cmpstr(axis_test_reply_header(&reply, "Cache-Control"), ==, "no-store");
	g_assert_cmpstr(axis_test_reply_header(&reply, "X-Content-Type-Options"), ==, "nosniff");
	axis_test_reply_clear(&reply);
	/* A range: exactly those bytes. */
	reply = axis_test_web_request(fx->session, fx->port, "GET", stream, fx->admin, range, NULL);
	g_assert_cmpuint(reply.status, ==, 206);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Content-Range"), ==, "bytes 10-99/98304");
	g_assert_cmpuint(reply.length, ==, 90);
	g_assert_cmpmem(reply.body, 90, contents + 10, 90);
	axis_test_reply_clear(&reply);
	reply = axis_test_web_request(fx->session, fx->port, "GET", stream, fx->admin, tail, NULL);
	g_assert_cmpuint(reply.status, ==, 206);
	g_assert_cmpuint(reply.length, ==, 100);
	g_assert_cmpmem(reply.body, 100, contents + length - 100, 100);
	axis_test_reply_clear(&reply);
	/* A head asks for no body and writes nothing. */
	reply = axis_test_web_request(fx->session, fx->port, "HEAD", stream, fx->admin, NULL, NULL);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "blocked", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, s.rokan_import);
}

/* Scenarios: who may play; a file of another import, or none. */
static void
test_play_who(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	gint position = position_of(fx, s.rokan_import, ROKAN_FILE);
	gint second = position_of(fx, s.rokan_import, "Rokan.1998.Directors");
	g_autofree gchar *stream = play_stream(s.rokan_import, position);
	g_autofree gchar *page = play_page(s.rokan_import, position);
	g_autofree gchar *other = play_stream(s.thistle_import, second);
	g_autofree gchar *none = play_stream(s.rokan_import, 57);
	g_autofree gchar *nobody = play_stream(s.rokan_import + 1000, 0);
	g_autofree gchar *own = play_stream(s.thistle_import, 0);
	AxisTestReply reply;

	/* A viewer: neither the page nor the bytes. */
	reply = get_as(fx, fx->viewer, stream);
	g_assert_cmpuint(reply.status, ==, 403);
	assert_lacks(reply.body, "AXISFAKE");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Nobody logged in: nothing. */
	reply = get_as(fx, NULL, stream);
	g_assert_cmpuint(reply.status, !=, 200);
	assert_lacks(reply.body, "AXISFAKE");
	axis_test_reply_clear(&reply);
	/* A post is no way to ask for it. */
	reply = post_as(fx, fx->admin, page, stream, NULL);
	g_assert_cmpuint(reply.status, !=, 200);
	axis_test_reply_clear(&reply);

	/* Thistle's import has one file, at position 0: the Rokan import's
	 * second file's position is not its, and an import that is not there has
	 * none. */
	g_assert_cmpint(second, !=, 0);
	reply = get_as(fx, fx->admin, other);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_lacks(reply.body, "AXISFAKE");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, none);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, nobody);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	/* A path is no address. */
	reply = get_as(fx, fx->admin, "/imports/1/files/..%2F..%2Fetc%2Fshadow/stream");
	g_assert_true(reply.status == 400 || reply.status == 404);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/imports/1/files/00/stream");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	/* Thistle's own file plays, from Thistle's folder. */
	reply = get_as(fx, fx->admin, own);
	g_assert_cmpuint(reply.status, ==, 200);
	g_assert_cmpuint(reply.length, >, 0);
	axis_test_reply_clear(&reply);
}

/* Scenarios: a file changed since the import read it is refused, and says
 * so (its size, the time recorded, the file replaced). */
static void
test_play_changed(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	gint position = position_of(fx, s.rokan_import, ROKAN_FILE);
	g_autofree gchar *stream = play_stream(s.rokan_import, position);
	g_autofree gchar *page = play_page(s.rokan_import, position);
	g_autofree gchar *file = rokan_path(fx);
	g_autofree gchar *contents = NULL;
	gsize length = 0;
	AxisTestReply reply;
	struct stat st;
	FILE *out;

	g_assert_true(g_file_get_contents(file, &contents, &length, NULL));
	/* Still being written: bigger than the import read. */
	out = fopen(file, "ab");
	g_assert_nonnull(out);
	fputs("more", out);
	fclose(out);
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "changed since the import read it");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "changed since the import read it");
	assert_lacks(reply.body, "<video");
	axis_test_reply_clear(&reply);
	/* Put back with the same size, it plays again... */
	g_assert_true(g_file_set_contents(file, contents, (gssize)length, NULL));
	g_assert_cmpint(stat(file, &st), ==, 0);
	/* ... unless it is another file than the one read (another inode). */
	exec(fx, "UPDATE import_file SET inode = inode + 1 WHERE import_id = %" G_GINT64_FORMAT " AND position = %d",
		s.rokan_import, position);
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 409);
	axis_test_reply_clear(&reply);
	exec(fx, "UPDATE import_file SET inode = %" G_GINT64_FORMAT " WHERE import_id = %" G_GINT64_FORMAT
		" AND position = %d", (gint64)st.st_ino, s.rokan_import, position);
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
	/* The time the import recorded for it (when it did) is not its. */
	exec(fx, "UPDATE import_file SET source_mtime_ns = 1000 WHERE import_id = %" G_GINT64_FORMAT " AND position = %d",
		s.rokan_import, position);
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "changed since the import read it");
	axis_test_reply_clear(&reply);
	exec(fx, "UPDATE import_file SET source_mtime_ns = %" G_GINT64_FORMAT " WHERE import_id = %" G_GINT64_FORMAT
		" AND position = %d", (gint64)st.st_mtim.tv_sec * G_GINT64_CONSTANT(1000000000) + st.st_mtim.tv_nsec,
		s.rokan_import, position);
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 200);
	axis_test_reply_clear(&reply);
}

/* Scenarios: a symbolic link in the download is never followed (the file's,
 * or its folder's, or a folder of it), and what is not a regular file is not
 * played. */
static void
test_play_symlink(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	gint position = position_of(fx, s.rokan_import, ROKAN_FILE);
	g_autofree gchar *stream = play_stream(s.rokan_import, position);
	g_autofree gchar *page = play_page(s.rokan_import, position);
	g_autofree gchar *file = rokan_path(fx);
	g_autofree gchar *folder = g_build_filename(fx->downloads, ROKAN_RELEASE, NULL);
	g_autofree gchar *outside = g_build_filename(fx->t->dir, "outside", NULL);
	g_autofree gchar *secret = g_build_filename(outside, "secret.mkv", NULL);
	g_autofree gchar *moved = g_strdup_printf("%s.moved", folder);
	g_autofree gchar *contents = NULL;
	AxisTestReply reply;

	g_assert_true(g_file_get_contents(file, &contents, NULL, NULL));
	g_assert_cmpint(g_mkdir_with_parents(outside, 0755), ==, 0);
	/* The same bytes, size and all, outside the source folder. */
	g_assert_true(g_file_set_contents(secret, contents, -1, NULL));

	/* The file is a link to it. */
	g_assert_cmpint(g_unlink(file), ==, 0);
	g_assert_cmpint(symlink(secret, file), ==, 0);
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 403);
	assert_contains(reply.body, "symbolic link");
	assert_lacks(reply.body, "AXISFAKE");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "symbolic link");
	assert_lacks(reply.body, "<video");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_unlink(file), ==, 0);
	g_assert_true(g_file_set_contents(file, contents, -1, NULL));

	/* The download's own folder is a link to a folder outside. */
	g_assert_cmpint(g_rename(folder, moved), ==, 0);
	{
		g_autofree gchar *inside = g_build_filename(outside, ROKAN_FILE, NULL);

		g_assert_true(g_file_set_contents(inside, contents, -1, NULL));
		g_assert_cmpint(symlink(outside, folder), ==, 0);
		reply = get_as(fx, fx->admin, stream);
		g_assert_cmpuint(reply.status, ==, 403);
		assert_lacks(reply.body, "AXISFAKE");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(g_unlink(folder), ==, 0);
	}
	g_assert_cmpint(g_rename(moved, folder), ==, 0);

	/* A folder inside the download that is a link. */
	{
		g_autofree gchar *sub = g_build_filename(folder, "Extras", NULL);
		g_autofree gchar *in_outside = g_build_filename(outside, "Behind.the.Scenes.mkv", NULL);
		g_autofree gchar *deep = NULL;

		g_assert_true(g_file_set_contents(in_outside, contents, -1, NULL));
		g_assert_cmpint(symlink(outside, sub), ==, 0);
		exec(fx, "INSERT INTO import_file (import_id, position, path, kind, size, inode, role, accepted) VALUES"
			" (%" G_GINT64_FORMAT ", 40, 'Extras/Behind.the.Scenes.mkv', 'video', %" G_GSIZE_FORMAT ", 1, NULL, false)",
			s.rokan_import, strlen(contents));
		deep = play_stream(s.rokan_import, 40);
		reply = get_as(fx, fx->admin, deep);
		g_assert_cmpuint(reply.status, ==, 403);
		assert_lacks(reply.body, "AXISFAKE");
		axis_test_reply_clear(&reply);
		g_assert_cmpint(g_unlink(sub), ==, 0);
	}

	/* A fifo where the file was: not a regular file. */
	g_assert_cmpint(g_unlink(file), ==, 0);
	g_assert_cmpint(mkfifo(file, 0600), ==, 0);
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_unlink(file), ==, 0);
	g_assert_true(g_file_set_contents(file, contents, -1, NULL));
}

/* Scenario: a file that is gone gives a page that says so, not an error. */
static void
test_play_gone(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	gint position = position_of(fx, s.rokan_import, ROKAN_FILE);
	g_autofree gchar *stream = play_stream(s.rokan_import, position);
	g_autofree gchar *page = play_page(s.rokan_import, position);
	g_autofree gchar *file = rokan_path(fx);
	AxisTestReply reply;

	g_assert_cmpint(g_unlink(file), ==, 0);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "not where the import found it any more");
	assert_lacks(reply.body, "<video");
	assert_contains(reply.body, "Back to the import");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 404);
	assert_contains(reply.body, "The file is gone");
	axis_test_reply_clear(&reply);
}

/* Scenario: the cap on answers at once is the library players' too. */
static void
test_play_cap(Fixture *fx, gconstpointer data)
{
	Scene s = scene(fx);
	gint position = position_of(fx, s.rokan_import, ROKAN_FILE);
	g_autofree gchar *stream = play_stream(s.rokan_import, position);
	g_autofree gchar *file = rokan_path(fx);
	g_autofree gchar *library_path = g_build_filename(fx->films, "Thistle (1981) {tmdb-6005}",
		"Thistle (1981) {tmdb-6005} [WEB-DL 1080p]-LIB.mkv", NULL);
	g_autofree gchar *library_id = NULL;
	g_autofree gchar *library_file = NULL;
	g_autofree gchar *bytes = g_strnfill(32 * 1024 * 1024, 'T');
	AxisTestStream *streams[PLAY_MAX_STREAMS];
	struct stat st;
	AxisTestReply reply;
	guint i;

	/* A file of the library, to be played by the library's own players. */
	write_media(library_path, FILM_LINE, 64 * 1024, 5);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	library_id = q(fx, "SELECT id FROM library_file WHERE rel_path LIKE '%%-LIB.mkv' AND kind = 'video'");
	g_assert_nonnull(library_id);
	library_file = g_strdup_printf("/library/file/%s/play", library_id);
	/* The file is big, and is the file the import read. */
	g_assert_true(g_file_set_contents(file, bytes, 32 * 1024 * 1024, NULL));
	g_assert_cmpint(stat(file, &st), ==, 0);
	exec(fx, "UPDATE import_file SET size = %" G_GINT64_FORMAT ", inode = %" G_GINT64_FORMAT " WHERE import_id = %"
		G_GINT64_FORMAT " AND position = %d", (gint64)st.st_size, (gint64)st.st_ino, s.rokan_import, position);

	for (i = 0; i < PLAY_MAX_STREAMS; i++) {
		streams[i] = axis_test_stream_open(fx->port, stream, fx->admin, 4096);
		g_assert_true(axis_test_stream_wait_for(streams[i], "HTTP/1.1 200", 10000));
		axis_test_stream_set_paused(streams[i], TRUE);
	}
	axis_test_pump_for(200);
	g_assert_cmpuint(axis_web_preview_get_n_busy(fx->preview), ==, PLAY_MAX_STREAMS);
	/* Another of the import's, and a library file: the same cap. */
	reply = get_as(fx, fx->admin, stream);
	g_assert_cmpuint(reply.status, ==, 503);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Retry-After"), ==, "5");
	assert_contains(reply.body, "Too many files playing");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, library_file);
	g_assert_cmpuint(reply.status, ==, 503);
	assert_contains(reply.body, "Too many files playing");
	axis_test_reply_clear(&reply);
	for (i = 0; i < PLAY_MAX_STREAMS; i++)
		axis_test_stream_free(streams[i]);
	for (i = 0; i < 200 && axis_web_preview_get_n_busy(fx->preview) > 0; i++)
		axis_test_pump_for(50);
	g_assert_cmpuint(axis_web_preview_get_n_busy(fx->preview), ==, 0);
}

/* Scenario: an import that ended imported with files left, a series' double
 * episode: its link, and the page with the episode it is read as and the
 * runtime that episode should have, beside the file's. */
static void
test_play_series(Fixture *fx, gconstpointer data)
{
	gint64 series = add_harbour(fx);
	g_autofree gchar *pack = g_build_filename(fx->downloads, "Harbour.Lights.S01.Part", NULL);
	g_autofree gchar *two = g_build_filename(pack, "Harbour.Lights.S01E01E02.1080p.WEB-DL.x264-GRP.mkv", NULL);
	g_autofree gchar *form = NULL;
	g_autofree gchar *inspect = g_strdup_printf("/imports/manual/inspect?root=%" G_GINT64_FORMAT
		"&path=Harbour.Lights.S01.Part&for=series", fx->downloads_root);
	AxisTestReply reply;
	gint64 id;
	gint position;

	g_autofree gchar *plain = g_build_filename(pack, "harbour lights night one.mkv", NULL);

	write_media(two, DOUBLE_LINE, 96 * 1024, 11);
	write_media(plain, EPISODE_LINE, 64 * 1024, 12);
	form = g_strdup_printf("for=series&owner=%" G_GINT64_FORMAT "&root=%" G_GINT64_FORMAT
		"&path=Harbour.Lights.S01.Part", series, fx->downloads_root);
	reply = post_as(fx, fx->admin, inspect, "/imports/manual", form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	id = qi(fx, "SELECT id FROM import WHERE module = 'tv' AND owner_id = %" G_GINT64_FORMAT, series);
	run_again(fx, id);
	assert_qf(fx, "imported", "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, id);
	position = position_of(fx, id, "Harbour.Lights.S01E01E02");
	{
		g_autofree gchar *page = g_strdup_printf("/imports/%" G_GINT64_FORMAT, id);
		g_autofree gchar *play = play_page(id, position);
		g_autofree gchar *assign = g_strdup_printf("/imports/%" G_GINT64_FORMAT "/assign", id);
		g_autofree gchar *night = play_page(id, position_of(fx, id, "harbour lights night one"));

		reply = get_as(fx, fx->admin, page);
		assert_contains(reply.body, play);
		assert_contains(reply.body, night);
		axis_test_reply_clear(&reply);
		/* The page of "Assign by hand" lists the file it left, with the link. */
		reply = get_as(fx, fx->admin, assign);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, night);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, play);
		g_assert_cmpuint(reply.status, ==, 200);
		save_page("import-play-series.html", reply.body);
		assert_contains(reply.body, "Axis reads its name as");
		assert_contains(reply.body, "S01E01");
		assert_contains(reply.body, "That episode should run");
		assert_contains(reply.body, "1 h 30 min");
		axis_test_reply_clear(&reply);
	}
}


/* ── A file's page: delete it, or replace it (file-delete-and-replace) ── */

/* A film's only file, scanned and linked to @movie, read by the analysis
 * (@readable) or one ffprobe could not read: its id, its path in *@path. */
static gint64
film_file(
	Fixture     *fx,
	gint64       movie,
	const gchar *folder,
	const gchar *name,
	gboolean     readable,
	gchar      **path
){
	gint64 file;

	*path = g_build_filename(fx->films, folder, name, NULL);
	write_media(*path, readable ? FILM_LINE : "AXISFAKE fail", 96 * 1024, 3);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->root_id));
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
	file = qi(fx, "SELECT id FROM library_file WHERE rel_path = '%s/%s'", folder, name);
	if (movie > 0)
		exec(fx, "INSERT INTO movie_file (file_id, movie_id, quality, release_name) VALUES (%" G_GINT64_FORMAT ", %"
			G_GINT64_FORMAT ", 'webdl_1080p', 'A.1080p.WEB-DL.x264-GRP')", file, movie);
	if (readable)
		exec(fx, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec, mtime_nsec, ctime_sec,"
			" ctime_nsec, inode, container, duration_ms, resolution_class) SELECT f.id, 'ok', 1, f.size, f.mtime_sec,"
			" f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 'matroska', 90 * 60000, '1080p' FROM library_file f"
			" WHERE f.id = %" G_GINT64_FORMAT, file);
	else
		exec(fx, "INSERT INTO media_info (file_id, status, probe_version, file_size, mtime_sec, mtime_nsec, ctime_sec,"
			" ctime_nsec, inode, error) SELECT f.id, 'failed', 1, f.size, f.mtime_sec, f.mtime_nsec, f.ctime_sec,"
			" f.ctime_nsec, f.inode, 'Invalid data found when processing input' FROM library_file f WHERE f.id = %"
			G_GINT64_FORMAT, file);
	return file;
}

/* A post to @path with @form, made from @from: answered @status, saying
 * @says (nullable). */
static void
assert_post(
	Fixture     *fx,
	const gchar *from,
	const gchar *path,
	const gchar *form,
	guint        status,
	const gchar *says
){
	AxisTestReply reply = post_as(fx, fx->admin, from, path, form);

	if (reply.status != status)
		g_error("%s: expected %u, got %u:\n%s", path, status, reply.status, reply.body);
	if (says != NULL)
		assert_contains(reply.body, says);
	axis_test_reply_clear(&reply);
}

/* A delete of @file posted with @digest: refused with 409, saying @says, and
 * the file, its record and its link as they were. */
static void
assert_not_deleted(
	Fixture     *fx,
	gint64       file,
	gint64       movie,
	const gchar *path,
	const gchar *digest,
	const gchar *says
){
	g_autofree gchar *page = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, file);
	g_autofree gchar *action = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", file);
	g_autofree gchar *form = g_strdup_printf("confirm=yes&digest=%s", digest);

	assert_post(fx, page, action, form, 409, says);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "1", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT " AND state = 'present'", file);
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, movie);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle");
	assert_qf(fx, "0", "SELECT count(*) FROM movie_event WHERE kind = 'hand_link'");
}

/* The digest of @file's review as it stands. */
static gchar *
file_digest(
	Fixture *fx,
	gint64   file
){
	g_autofree gchar *review = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", file);
	AxisTestReply reply = get_as(fx, fx->admin, review);
	gchar *digest;

	g_assert_cmpuint(reply.status, ==, 200);
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	return digest;
}

/*
 * "Delete this file" on the page of a film's only file, one ffprobe could
 * not read: the card is an administrator's alone, the review writes nothing,
 * every refusal leaves everything as it was, and the deletion is a removed
 * duplicate's (the recycle folder, the record and the link gone with it, the
 * title's history), with no search; then it is put back.
 */
static void
test_file_delete(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *review = NULL;
	g_autofree gchar *search_review = NULL;
	g_autofree gchar *href = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *recycle = NULL;
	g_autofree gchar *recycled = NULL;
	g_autofree gchar *aside = NULL;
	g_autofree gchar *standing = NULL;
	gint64 hearth = add_film(fx, "107");
	gint64 file = film_file(fx, hearth, "Hearth (1995) {tmdb-6001}", "Hearth (1995) {tmdb-6001} [WEB-DL 1080p].mkv",
		FALSE, &path);
	guint64 inode = inode_of(path);
	AxisTestReply reply;

	page = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, file);
	review = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", file);
	search_review = g_strdup_printf("%s?search=yes", review);
	href = g_strdup_printf("href=\"%s\"", review);
	recycle = g_build_filename(fx->disk, ".axis-recycle", NULL);

	/* A viewer: the page, with no card and no way to delete. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Delete or replace this file");
	assert_lacks(reply.body, review);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, review);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, search_review);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* An administrator: both ways, and Read this file again as before. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("file-delete-card.html", reply.body);
	assert_contains(reply.body, "Delete or replace this file");
	assert_contains(reply.body, href);
	assert_contains(reply.body, "Delete and search for a replacement");
	assert_contains(reply.body, "/delete?search=yes");
	assert_contains(reply.body, "where it stays for 2 days before Axis deletes it");
	assert_contains(reply.body, "Read this file again");
	axis_test_reply_clear(&reply);

	/* The review: what goes, where, and for how long; it writes nothing. */
	reply = get_as(fx, fx->admin, review);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("file-delete-review.html", reply.body);
	assert_contains(reply.body, "Hearth (1995) {tmdb-6001} [WEB-DL 1080p].mkv");
	assert_contains(reply.body, "Disk one");
	assert_contains(reply.body, "<dt>Size</dt>");
	assert_contains(reply.body, "Hearth (1995)");
	assert_movie_link(fx, fx->admin, reply.body, "Hearth (1995)", hearth);
	assert_contains(reply.body, ".axis-recycle at the top of Disk one");
	assert_contains(reply.body, "Axis deletes it from there after 2 days");
	assert_contains(reply.body, "an administrator can put it back from Duplicates, Recycled duplicates");
	assert_contains(reply.body, "Delete Hearth (1995) {tmdb-6001} [WEB-DL 1080p].mkv");
	assert_contains(reply.body, "A monitored title is searched for again at its next scheduled search");
	assert_lacks(reply.body, "Axis does not search for a replacement by itself");
	assert_contains(reply.body, "name=\"confirm\"");
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, search_review);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Then Axis searches for Hearth (1995) at once");
	assert_contains(reply.body, "name=\"search\"");
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	g_assert_false(g_file_test(recycle, G_FILE_TEST_EXISTS));
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, hearth);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle");
	assert_qf(fx, "0", "SELECT count(*) FROM movie_event WHERE kind = 'hand_link'");
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'movies.search'");

	/* A viewer's post, and one without the token. */
	form = g_strdup_printf("confirm=yes&digest=%s", digest);
	reply = post_as(fx, fx->viewer, "/duplicates", review, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, NULL, review, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* Not confirmed: the box not ticked. */
	{
		g_autofree gchar *unticked = g_strdup_printf("digest=%s", digest);

		assert_post(fx, page, review, unticked, 400, "Tick the box to delete it");
	}
	/* Out of date: the page was another's. */
	assert_not_deleted(fx, file, hearth, path, "0123456789abcdef0123456789abcdef", "changed since this page was shown");
	g_assert_cmpuint(inode_of(path), ==, inode);

	/* Read-only storage: the card and the review say so, and a post is
	 * refused. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Axis cannot delete it now: Read-only storage is on");
	assert_lacks(reply.body, href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, review);
	assert_contains(reply.body, "Read-only storage is on");
	assert_contains(reply.body, "Nothing can be deleted now.");
	assert_lacks(reply.body, "name=\"confirm\"");
	axis_test_reply_clear(&reply);
	assert_not_deleted(fx, file, hearth, path, digest, "Read-only storage is on");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;

	/* A job is working on the file: a conversion of it queued. */
	exec(fx, "INSERT INTO conversion (file_id, volume_id, root_id, root_path, rel_path, new_rel_path, container,"
		" revision_id, outcome, state, requested_by, verdict, src_size, src_mtime_sec, src_mtime_nsec, src_ctime_sec,"
		" src_ctime_nsec, src_inode, src_nlink) SELECT f.id, f.volume_id, f.root_id, 'films', f.rel_path, f.rel_path,"
		" 'mkv', (SELECT min(id) FROM conversion_profile_revision), 'replace', 'queued', 'root', 'safe', f.size,"
		" f.mtime_sec, f.mtime_nsec, f.ctime_sec, f.ctime_nsec, f.inode, 1 FROM library_file f WHERE f.id = %"
		G_GINT64_FORMAT, file);
	assert_not_deleted(fx, file, hearth, path, digest, "a conversion of it is under way");
	exec(fx, "DELETE FROM conversion WHERE file_id = %" G_GINT64_FORMAT, file);
	/* An import of the film is open, and may place a file there. */
	exec(fx, "INSERT INTO import (module, owner_id, title_id, title_label, source_path, state) VALUES ('movies', %"
		G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", 'Hearth (1995)', 'downloads/Hearth.Other', 'blocked')", hearth,
		title_id_of(fx, hearth));
	assert_not_deleted(fx, file, hearth, path, digest, "An import of Hearth (1995) is open");
	exec(fx, "DELETE FROM import WHERE source_path = 'downloads/Hearth.Other'");
	/* An import of another title placed this very file (its destination
	 * inode and disk) and has not linked it: still open, so it stays. */
	exec(fx, "INSERT INTO import (module, owner_id, title_label, source_path, state, dest_volume_id)"
		" VALUES ('movies', %" G_GINT64_FORMAT ", 'Other (1999)', 'downloads/Other.Placed', 'running', %"
		G_GINT64_FORMAT ")", (gint64)987654, fx->volume_id);
	exec(fx, "INSERT INTO import_file (import_id, position, path, kind, dest_inode) SELECT i.id, 0, 'x.mkv', 'video',"
		" lf.inode FROM import i, library_file lf WHERE i.source_path = 'downloads/Other.Placed' AND lf.id = %"
		G_GINT64_FORMAT, file);
	assert_not_deleted(fx, file, hearth, path, digest, "The import that placed");
	exec(fx, "DELETE FROM import WHERE source_path = 'downloads/Other.Placed'");
	/* A download of the film is on the way. */
	exec(fx, "INSERT INTO movie_grab (movie_id, release_name, protocol, name_key) VALUES (%" G_GINT64_FORMAT ","
		" 'Hearth.1995.2160p.WEB-DL.x265-GRP', 'torrent', 'hearth-open-grab')", hearth);
	assert_not_deleted(fx, file, hearth, path, digest, "A download for this movie is on the way");
	exec(fx, "DELETE FROM movie_grab WHERE name_key = 'hearth-open-grab'");

	/* The file on its disk is not the one recorded: another file of the same
	 * size has its name. */
	aside = g_strdup_printf("%s.aside", path);
	g_assert_cmpint(g_rename(path, aside), ==, 0);
	write_media(path, "AXISFAKE fail", 96 * 1024, 7);
	g_assert_cmpuint(inode_of(path), !=, inode);
	assert_not_deleted(fx, file, hearth, path, digest, "is not the one the library records");
	g_assert_cmpint(g_unlink(path), ==, 0);
	g_assert_cmpint(g_rename(aside, path), ==, 0);
	g_assert_cmpuint(inode_of(path), ==, inode);

	/* The recycle folder cannot be used: something else has its name. */
	g_assert_true(g_file_set_contents(recycle, "not a folder\n", -1, NULL));
	assert_not_deleted(fx, file, hearth, path, digest, "Nothing was deleted:");
	g_assert_cmpint(g_unlink(recycle), ==, 0);
	g_assert_cmpuint(inode_of(path), ==, inode);

	/* Deleted: into the recycle folder of its disk, as a removed duplicate
	 * goes; its record and its link gone; the title's history says so; and no
	 * search. */
	reply = post_as(fx, fx->admin, review, review, form);
	if (reply.status != 200)
		g_error("expected the page of what was done, got %u:\n%s", reply.status, reply.body);
	assert_csp_clean(reply.body);
	save_page("file-delete-done.html", reply.body);
	assert_contains(reply.body, "File deleted");
	assert_contains(reply.body, "was moved into the recycle folder of Disk one");
	assert_contains(reply.body, "it can be put back from Duplicates, Recycled duplicates");
	assert_movie_link(fx, fx->admin, reply.body, "Open Hearth (1995)", hearth);
	axis_test_reply_clear(&reply);
	recycled = g_build_filename(recycle, "films", "Hearth (1995) {tmdb-6001}",
		"Hearth (1995) {tmdb-6001} [WEB-DL 1080p].mkv", NULL);
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpuint(inode_of(recycled), ==, inode);
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, file);
	assert_qf(fx, "0", "SELECT count(*) FROM media_info WHERE file_id = %" G_GINT64_FORMAT, file);
	assert_qf(fx, "0", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, hearth);
	assert_qf(fx, "kept|true|true|Hearth (1995)|root|movies", "SELECT state || '|' || (import_id IS NULL)::text || '|'"
		" || (remove_after > now() + interval '1 day')::text || '|' || label || '|' || by_user || '|' || owner_module"
		" FROM import_recycle");
	assert_qf(fx, "true", "SELECT (text LIKE 'root deleted a file of Hearth (1995) from its page under Files.%%'"
		" AND text LIKE '%%now .axis-recycle/films/Hearth (1995) {tmdb-6001}/%%[WEB-DL 1080p].mkv on Disk one%%'"
		" AND text NOT LIKE '%%Stays linked%%')::text FROM movie_event WHERE kind = 'hand_link' AND movie_id = %"
		G_GINT64_FORMAT, hearth);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'movies.search'");
	/* The film is without a file now, as its facts say. */
	{
		g_autoptr(AxisMovieFacts) facts = NULL;
		AxisDbConn *conn = axis_db_pool_acquire(fx->t->pool, &error);

		g_assert_no_error(error);
		g_assert_true(axis_movies_store_facts_one(conn, hearth, &facts, &error));
		axis_db_pool_release(fx->t->pool, conn);
		g_assert_no_error(error);
		g_assert_nonnull(facts);
		g_assert_cmpint(facts->n_files, ==, 0);
	}
	/* The same post again: there is no such file any more. */
	assert_post(fx, "/duplicates", review, form, 409, "index any more. Nothing was deleted.");
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* Put back, as a removed duplicate is: at its place, the same file,
	 * linked to the film again. */
	reply = get_as(fx, fx->admin, "/duplicates/recycled");
	assert_contains(reply.body, "Hearth (1995)");
	assert_contains(reply.body, "/duplicates/recycled/restore?row=");
	axis_test_reply_clear(&reply);
	standing = put_back(fx, qi(fx, "SELECT id FROM import_recycle"));
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	g_assert_cmpuint(inode_of(path), ==, inode);
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id WHERE"
		" mf.movie_id = %" G_GINT64_FORMAT " AND lf.inode = %" G_GUINT64_FORMAT, hearth, inode);
}

/*
 * "Delete and search for a replacement": offered only while a search can be
 * asked (not with the module off, not for a file of no title); the search is
 * a person's Search now, queued once the file went; for a film and for an
 * episode.  A file of no title is deleted all the same, and can be put back.
 */
static void
test_file_delete_and_search(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *loose = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *review = NULL;
	g_autofree gchar *search_review = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	gint64 colliery = add_film(fx, "109");
	gint64 file = film_file(fx, colliery, "Colliery (2004) {tmdb-6004}", "Colliery (2004) {tmdb-6004} [WEB-DL 1080p].mkv",
		TRUE, &path);
	gint64 loose_file = film_file(fx, 0, "Loose", "loose.mkv", TRUE, &loose);
	AxisTestReply reply;

	page = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, file);
	review = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", file);
	search_review = g_strdup_printf("%s?search=yes", review);

	/* The Movies module switched off: no search offered, and the review and
	 * a post say why. */
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MOVIES_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Delete and search for a replacement is not offered: Its module is switched off");
	assert_lacks(reply.body, "/delete?search=yes");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, search_review);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Axis cannot search for a replacement now: Its module is switched off");
	assert_lacks(reply.body, "name=\"confirm\"");
	axis_test_reply_clear(&reply);
	digest = file_digest(fx, file);
	form = g_strdup_printf("confirm=yes&search=yes&digest=%s", digest);
	assert_post(fx, page, review, form, 409, "Nothing was deleted, as no search can be asked for it now");
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, colliery);
	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_MOVIES_MODULE_ID, TRUE, &error));
	g_assert_no_error(error);
	g_clear_pointer(&digest, g_free);
	g_clear_pointer(&form, g_free);

	/* A file of no title: nothing to search for, and deleted all the same. */
	{
		g_autofree gchar *loose_page = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, loose_file);
		g_autofree gchar *loose_review = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", loose_file);
		g_autofree gchar *loose_digest = NULL;
		g_autofree gchar *loose_form = NULL;
		g_autofree gchar *in_recycle = g_build_filename(fx->disk, ".axis-recycle", "films", "Loose", "loose.mkv", NULL);
		guint64 loose_inode = inode_of(loose);

		reply = get_as(fx, fx->admin, loose_page);
		assert_contains(reply.body, "Delete and search for a replacement is not offered: It is not linked to a movie or "
			"an episode, so there is nothing to search for.");
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, loose_review);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Nothing: it is not linked to a movie, an episode or a book");
		loose_digest = digest_of(reply.body);
		axis_test_reply_clear(&reply);
		loose_form = g_strdup_printf("confirm=yes&search=yes&digest=%s", loose_digest);
		assert_post(fx, loose_page, loose_review, loose_form, 409, "It is not linked to a movie or an episode");
		/* An open import placed it and has not linked it: not even a file of
		 * no title goes. */
		exec(fx, "INSERT INTO import (module, owner_id, title_label, source_path, state, dest_volume_id)"
			" VALUES ('movies', %" G_GINT64_FORMAT ", 'Other (1999)', 'downloads/Loose.Placed', 'blocked', %"
			G_GINT64_FORMAT ")", (gint64)987655, fx->volume_id);
		exec(fx, "INSERT INTO import_file (import_id, position, path, kind, dest_inode) SELECT i.id, 0, 'x.mkv',"
			" 'video', lf.inode FROM import i, library_file lf WHERE i.source_path = 'downloads/Loose.Placed'"
			" AND lf.id = %" G_GINT64_FORMAT, loose_file);
		g_free(loose_form);
		loose_form = g_strdup_printf("confirm=yes&digest=%s", loose_digest);
		assert_post(fx, loose_page, loose_review, loose_form, 409, "The import that placed");
		g_assert_true(g_file_test(loose, G_FILE_TEST_IS_REGULAR));
		assert_qf(fx, "0", "SELECT count(*) FROM import_recycle");
		exec(fx, "DELETE FROM import WHERE source_path = 'downloads/Loose.Placed'");
		g_assert_true(g_file_test(loose, G_FILE_TEST_IS_REGULAR));
		g_free(loose_form);
		loose_form = g_strdup_printf("confirm=yes&digest=%s", loose_digest);
		assert_post(fx, loose_page, loose_review, loose_form, 200, "File deleted");
		g_assert_false(g_file_test(loose, G_FILE_TEST_EXISTS));
		g_assert_cmpuint(inode_of(in_recycle), ==, loose_inode);
		assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, loose_file);
		assert_qf(fx, "kept|no movie or episode|", "SELECT state || '|' || label || '|' || coalesce(owner_module, '')"
			" FROM import_recycle");
		/* It goes back unlinked, as it was. */
		g_free(put_back(fx, qi(fx, "SELECT id FROM import_recycle")));
		g_assert_cmpuint(inode_of(loose), ==, loose_inode);
		assert_qf(fx, "0", "SELECT count(*) FROM movie_file mf JOIN library_file lf ON lf.id = mf.file_id"
			" WHERE lf.inode = %" G_GUINT64_FORMAT, loose_inode);
		exec(fx, "DELETE FROM import_recycle");
	}
	/* A file in a downloads folder: never deleted from here. */
	{
		g_autofree gchar *fetched = g_build_filename(fx->downloads, "Some.Film.2001.1080p.WEB-DL.x264-GRP",
			"Some.Film.2001.1080p.WEB-DL.x264-GRP.mkv", NULL);
		g_autofree gchar *fetched_page = NULL;
		g_autofree gchar *fetched_review = NULL;
		gint64 fetched_file;

		write_media(fetched, FILM_LINE, 64 * 1024, 4);
		axis_scan_result_free(axis_test_library_scan(fx->t, fx->downloads_root));
		fetched_file = qi(fx, "SELECT id FROM library_file WHERE root_id = %" G_GINT64_FORMAT " AND rel_path LIKE"
			" '%%.mkv'", fx->downloads_root);
		fetched_page = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, fetched_file);
		fetched_review = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", fetched_file);
		reply = get_as(fx, fx->admin, fetched_page);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Axis cannot delete it now: it lies in a downloads folder");
		assert_lacks(reply.body, fetched_review);
		axis_test_reply_clear(&reply);
		reply = get_as(fx, fx->admin, fetched_review);
		assert_contains(reply.body, "it lies in a downloads folder");
		assert_lacks(reply.body, "name=\"confirm\"");
		axis_test_reply_clear(&reply);
		/* The review has no form; a post all the same is refused before its
		 * digest is looked at. */
		assert_post(fx, fetched_page, fetched_review, "confirm=yes&digest=0123456789abcdef0123456789abcdef", 409,
			"it lies in a downloads folder");
		g_assert_true(g_file_test(fetched, G_FILE_TEST_IS_REGULAR));
		assert_qf(fx, "0", "SELECT count(*) FROM import_recycle");
	}

	/* Delete and search: the file goes, then a person's Search now. */
	reply = get_as(fx, fx->admin, search_review);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("file-delete-search-review.html", reply.body);
	assert_contains(reply.body, "Then Axis searches for Colliery (2004) at once");
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'movies.search'");
	form = g_strdup_printf("confirm=yes&search=yes&digest=%s", digest);
	reply = post_as(fx, fx->admin, search_review, review, form);
	if (reply.status != 200)
		g_error("expected the page of what was done, got %u:\n%s", reply.status, reply.body);
	assert_contains(reply.body, "File deleted");
	assert_contains(reply.body, "A search for the movie is queued");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	assert_qf(fx, "0", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, colliery);
	assert_qf(fx, "1", "SELECT count(*) FROM job WHERE kind = 'movies.search' AND state = 'queued'");
	assert_qf(fx, "root", "SELECT by_user FROM import_recycle WHERE label = 'Colliery (2004)'");

	/* An episode's file: deleted, and its episode searched for. */
	{
		gint64 series = add_harbour(fx);
		gint64 episode_file = series_file(fx, series, "Harbour Lights (2024)/Season 01/first.mkv", EPISODE_LINE, "1",
			44);
		g_autofree gchar *place = g_build_filename(fx->shows, "Harbour Lights (2024)", "Season 01", "first.mkv", NULL);
		g_autofree gchar *episode_review = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete?search=yes",
			episode_file);
		g_autofree gchar *episode_action = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", episode_file);
		g_autofree gchar *episode_digest = NULL;
		g_autofree gchar *episode_form = NULL;

		reply = get_as(fx, fx->admin, episode_review);
		g_assert_cmpuint(reply.status, ==, 200);
		assert_contains(reply.body, "Harbour Lights (2024) S01E01");
		assert_contains(reply.body, "href=\"/series/");
		episode_digest = digest_of(reply.body);
		axis_test_reply_clear(&reply);
		assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'tv.search'");
		episode_form = g_strdup_printf("confirm=yes&search=yes&digest=%s", episode_digest);
		assert_post(fx, episode_review, episode_action, episode_form, 200, "A search for the episode is queued");
		g_assert_false(g_file_test(place, G_FILE_TEST_EXISTS));
		assert_qf(fx, "0", "SELECT count(*) FROM series_file WHERE file_id = %" G_GINT64_FORMAT, episode_file);
		assert_qf(fx, "1", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued'");
		assert_qf(fx, "tv|1", "SELECT owner_module || '|' || cardinality(owner_items) FROM import_recycle"
			" WHERE label = 'Harbour Lights (2024) S01E01'");
	}
}

/*
 * "Delete for good" when the recycle folder keeps nothing: the page says so,
 * and a review made while files were kept cannot be confirmed once the
 * retention is 0 (its digest changed).
 */
static void
test_file_delete_no_retention(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *review = NULL;
	g_autofree gchar *kept_digest = NULL;
	g_autofree gchar *form = NULL;
	gint64 reed = add_film(fx, "108");
	gint64 file = film_file(fx, reed, "Reed (1990) {tmdb-6007}", "Reed (1990) {tmdb-6007} [WEB-DL 1080p].mkv", FALSE,
		&path);
	AxisTestReply reply;

	page = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, file);
	review = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/delete", file);
	/* A file indexed as a symbolic link is not offered, and the review
	 * refuses: Axis does not delete through links. */
	exec(fx, "UPDATE library_file SET kind = 'symlink' WHERE id = %" G_GINT64_FORMAT, file);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "Axis does not delete through links");
	assert_lacks(reply.body, review);
	axis_test_reply_clear(&reply);
	assert_post(fx, page, review, "confirm=yes&digest=0123456789abcdef0123456789abcdef", 409,
		"does not delete through links");
	exec(fx, "UPDATE library_file SET kind = 'video' WHERE id = %" G_GINT64_FORMAT, file);
	g_assert_true(g_file_test(path, G_FILE_TEST_IS_REGULAR));
	kept_digest = file_digest(fx, file);

	g_assert_true(axis_settings_set(fx->settings, AXIS_IMPORT_SETTING_RETENTION, "0", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	/* The review made while files were kept does not hold now. */
	assert_not_deleted(fx, file, reed, path, kept_digest, "changed since this page was shown");
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "it is deleted for good at the next clean-up");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, review);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "The recycle folder keeps nothing");
	assert_contains(reply.body, "Delete Reed (1990) {tmdb-6007} [WEB-DL 1080p].mkv for good");
	assert_contains(reply.body, "Delete for good");
	assert_contains(reply.body, "It cannot be brought back");
	{
		g_autofree gchar *digest = digest_of(reply.body);

		form = g_strdup_printf("confirm=yes&digest=%s", digest);
	}
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->admin, review, review, form);
	if (reply.status != 200)
		g_error("expected the page of what was done, got %u:\n%s", reply.status, reply.body);
	assert_contains(reply.body, "is deleted for good at the next clean-up");
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, file);
	assert_qf(fx, "0", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, reed);
	assert_qf(fx, "true", "SELECT (count(*) = 1 AND bool_and(remove_after <= now() + interval '1 minute'))::text"
		" FROM import_recycle");
}

/*
 * A missing file's page: no Read this file again; Search for a replacement,
 * a person's Search now; Remove this record now, the scan's own removal at
 * once, after one confirmation, with nothing on any disk touched.  A viewer
 * sees none of it and may post none of it; a file that is present or only
 * suspected is refused both.
 */
static void
test_file_missing(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *search = NULL;
	g_autofree gchar *forget = NULL;
	g_autofree gchar *probe = NULL;
	g_autofree gchar *folder = NULL;
	gint64 thistle = add_film(fx, "110");
	gint64 file = film_file(fx, thistle, "Thistle (1981) {tmdb-6005}", "Thistle (1981) {tmdb-6005} [WEB-DL 1080p].mkv",
		TRUE, &path);
	gint64 bramble = add_film(fx, "109");
	g_autofree gchar *other_path = NULL;
	gint64 other = film_file(fx, bramble, "Bramble (1988) {tmdb-6008}", "Bramble (1988) {tmdb-6008} [WEB-DL 1080p].mkv",
		TRUE, &other_path);
	AxisTestReply reply;

	page = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, file);
	search = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/search", file);
	forget = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/forget", file);
	probe = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/probe", file);
	folder = g_path_get_dirname(path);

	/* Present: neither is offered, and a post is refused. */
	reply = get_as(fx, fx->admin, page);
	assert_lacks(reply.body, forget);
	assert_lacks(reply.body, search);
	axis_test_reply_clear(&reply);
	assert_post(fx, page, search, "", 409, "The last complete scan found this file on its disk");
	assert_post(fx, page, forget, "", 409, "found this file on its disk, so its record stays");
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'movies.search'");

	/* Gone from its disk; one complete scan missed it: only suspected. */
	g_assert_cmpint(g_unlink(path), ==, 0);
	exec(fx, "UPDATE library_file SET state = 'suspected', suspected_at = now() - interval '2 hours',"
		" suspected_scan_id = (SELECT max(id) FROM library_scan) WHERE id = %" G_GINT64_FORMAT, file);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "If the next complete scan, an hour or more later, does not find it either");
	assert_lacks(reply.body, forget);
	axis_test_reply_clear(&reply);
	assert_post(fx, page, search, "", 409, "it is not marked missing yet");
	assert_post(fx, page, forget, "", 409, "it is not marked missing yet");

	/* Missing; a second film's file in the same root is missing too. */
	exec(fx, "UPDATE library_file SET state = 'missing', suspected_at = now() - interval '2 hours',"
		" suspected_scan_id = (SELECT max(id) FROM library_scan), missing_at = now() - interval '1 hour'"
		" WHERE id IN (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ")", file, other);
	/* A viewer: nothing of it. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Replace this missing file");
	assert_lacks(reply.body, forget);
	assert_lacks(reply.body, search);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, forget);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/duplicates", search, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, "/duplicates", forget, "");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	/* An administrator: no Read this file again, and the two ways. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("file-missing.html", reply.body);
	assert_lacks(reply.body, "Read this file again");
	assert_lacks(reply.body, probe);
	assert_contains(reply.body, "so there is nothing to read again");
	assert_contains(reply.body, "Replace this missing file");
	assert_contains(reply.body, search);
	assert_contains(reply.body, "Search for a replacement");
	assert_contains(reply.body, "Searches for Thistle (1981) now");
	assert_contains(reply.body, forget);
	assert_contains(reply.body, "Remove this record now");
	axis_test_reply_clear(&reply);
	assert_post(fx, "/duplicates", probe, "", 409, "nothing to read again");

	/* Search for a replacement: a person's Search now, once. */
	assert_post(fx, page, search, "", 200, "A search for the movie is queued");
	assert_qf(fx, "1", "SELECT count(*) FROM job WHERE kind = 'movies.search' AND state = 'queued'");
	assert_post(fx, page, search, "", 200, "a search of the movie was queued or running already");
	assert_qf(fx, "1", "SELECT count(*) FROM job WHERE kind = 'movies.search'");

	/* Remove this record now: the confirmation writes nothing. */
	reply = get_as(fx, fx->admin, forget);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("file-forget.html", reply.body);
	assert_contains(reply.body, "Axis removes the record of a missing file by itself 30 days after");
	assert_contains(reply.body, "Nothing on any disk is looked at or touched");
	assert_contains(reply.body, "Thistle (1981)");
	axis_test_reply_clear(&reply);
	assert_qf(fx, "1", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, file);
	/* Not while a scan of its disk holds the disk's lock: refused, nothing
	 * removed. */
	{
		g_autoptr(AxisDbResult) got = NULL;
		g_autofree gchar *volume = g_strdup_printf("%" G_GINT64_FORMAT, fx->volume_id);
		const gchar *params[1] = { volume };
		AxisDbConn *scan = axis_db_pool_acquire(fx->t->pool, NULL);

		g_assert_nonnull(scan);
		g_assert_true(axis_db_conn_exec(scan, "SELECT pg_try_advisory_lock(hashtext('axis.library.volume'),"
			" $1::integer)", 1, params, &got, NULL));
		g_assert_cmpstr(axis_db_result_get_text(got, 0, 0), ==, "t");
		axis_db_conn_note_session_lock(scan);
		assert_post(fx, forget, forget, "", 409, "A scan of its disk is running now");
		assert_qf(fx, "1", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, file);
		assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, thistle);
		g_assert_true(axis_db_conn_unlock(scan, "SELECT pg_advisory_unlock(hashtext('axis.library.volume'),"
			" $1::integer)", 1, params, NULL));
		axis_db_pool_release(fx->t->pool, scan);
	}
	/* Then removed, with its link and what was read of it; the folder on the
	 * disk as it was. */
	reply = post_as(fx, fx->admin, forget, forget, "");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Nothing on any disk was touched");
	assert_movie_link(fx, fx->admin, reply.body, "Open Thistle (1981)", thistle);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "0", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT, file);
	assert_qf(fx, "0", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, thistle);
	assert_qf(fx, "0", "SELECT count(*) FROM media_info WHERE file_id = %" G_GINT64_FORMAT, file);
	assert_qf(fx, "0", "SELECT count(*) FROM import_recycle");
	/* The other missing file of the root, its record and its links, stay. */
	assert_qf(fx, "1", "SELECT count(*) FROM library_file WHERE id = %" G_GINT64_FORMAT " AND state = 'missing'", other);
	assert_qf(fx, "1", "SELECT count(*) FROM movie_file WHERE movie_id = %" G_GINT64_FORMAT, bramble);
	assert_qf(fx, "1", "SELECT count(*) FROM media_info WHERE file_id = %" G_GINT64_FORMAT, other);
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	reply = post_as(fx, fx->admin, "/duplicates", forget, "");
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);

	/* An episode's missing file: each episode it held searched for. */
	{
		gint64 series = add_harbour(fx);
		gint64 episode_file = series_file(fx, series, "Harbour Lights (2024)/Season 01/double.mkv", DOUBLE_LINE, "1,2",
			45);
		g_autofree gchar *episode_page = g_strdup_printf("/library/file/%" G_GINT64_FORMAT, episode_file);
		g_autofree gchar *episode_search = g_strdup_printf("/library/file/%" G_GINT64_FORMAT "/search", episode_file);

		exec(fx, "UPDATE library_file SET state = 'missing', suspected_at = now() - interval '2 hours',"
			" suspected_scan_id = (SELECT max(id) FROM library_scan), missing_at = now() - interval '1 hour'"
			" WHERE id = %" G_GINT64_FORMAT, episode_file);
		reply = get_as(fx, fx->admin, episode_page);
		assert_contains(reply.body, "Searches for Harbour Lights (2024) S01E01-E02 now");
		axis_test_reply_clear(&reply);
		assert_post(fx, episode_page, episode_search, "", 200, "A search is queued for each episode it held");
		assert_qf(fx, "2", "SELECT count(*) FROM job WHERE kind = 'tv.search' AND state = 'queued'");
	}
}

/* ── delete-with-files: the pages ───────────────────────────────── */

/* @marks in @body, each found after the one before it (in the text with no
 * <wbr />): the order of a confirmation page's cards (fixes-1.0.1). */
static void
assert_in_order(
	const gchar        *body,
	const gchar *const *marks
){
	g_autofree gchar *plain = axis_test_web_unbroken(body);
	const gchar *at = plain;
	guint i;

	for (i = 0; marks[i] != NULL; i++) {
		const gchar *found = strstr(at, marks[i]);

		if (found == NULL)
			g_error("expected '%s' after '%s' in:\n%s", marks[i], i > 0 ? marks[i - 1] : "the start", body);
		at = found + strlen(marks[i]);
	}
}

#define TF_FOLDER  "Harbour Lights (2024)"
#define TF_S01E01  TF_FOLDER "/Season 01/Harbour Lights (2024) - S01E01.mkv"
#define TF_S01SUB  TF_FOLDER "/Season 01/Harbour Lights (2024) - S01E01.en.srt"
#define TF_S01E02  TF_FOLDER "/Season 01/Harbour Lights (2024) - S01E02.mkv"
#define TF_S02E01  TF_FOLDER "/Season 02/Harbour Lights (2024) - S02E01.mkv"

/* A video of season @season of @series holding @episodes, at @rel in the TV
 * folder, linked as an import links it. */
static gint64
season_video(
	Fixture     *fx,
	gint64       series,
	const gchar *rel,
	gint         season,
	const gchar *episodes,
	guint        seed
){
	g_autofree gchar *path = g_build_filename(fx->shows, rel, NULL);
	gint64 file;

	write_media(path, EPISODE_LINE, 64 * 1024 + seed * 1024, seed);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->series_root));
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
	file = qi(fx, "SELECT id FROM library_file WHERE rel_path = '%s'", rel);
	exec(fx, "INSERT INTO series_file (file_id, series_id, quality, release_name, linked_by) VALUES (%" G_GINT64_FORMAT
		", %" G_GINT64_FORMAT ", 'webdl_1080p', 'Harbour.Lights.S01.1080p.WEB-DL.x264-GRP', 'root')", file, series);
	exec(fx, "INSERT INTO series_file_episode (file_id, episode_id) SELECT %" G_GINT64_FORMAT ", e.id FROM"
		" series_episode e WHERE e.series_id = %" G_GINT64_FORMAT " AND e.season_number = %d AND e.number = ANY"
		" ('{%s}'::integer[]) AND e.gone_at IS NULL", file, series, season, episodes);
	return file;
}

/* A text file at @rel under @top, then the scan of @root. */
static void
text_file(
	Fixture     *fx,
	const gchar *top,
	gint64       root,
	const gchar *rel
){
	g_autofree gchar *path = g_build_filename(top, rel, NULL);
	g_autofree gchar *dir = g_path_get_dirname(path);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	g_assert_true(g_file_set_contents(path, "1\n00:00:01,000 --> 00:00:02,000\nAhoy.\n", -1, NULL));
	axis_scan_result_free(axis_test_library_scan(fx->t, root));
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
}

/* The deletion's job, run once as the queue would run it, with its context
 * (so that it writes what it did for its page). */
static void
title_files_run(
	Fixture *fx,
	gint64   job
){
	g_autofree gchar *text = q(fx, "SELECT payload::text FROM job WHERE id = %" G_GINT64_FORMAT, job);
	g_autoptr(JsonParser) parser = json_parser_new();
	g_autoptr(GError) error = NULL;
	AxisImportTitleFilesReport report;
	AxisJobContext *context;
	AxisJobClaim claim;

	g_assert_nonnull(text);
	g_assert_true(json_parser_load_from_data(parser, text, -1, &error));
	g_assert_no_error(error);
	memset(&claim, 0, sizeof(claim));
	claim.id = job;
	claim.kind = (gchar *)AXIS_IMPORT_TITLE_FILES_KIND;
	claim.queue = (gchar *)AXIS_JOB_MAINTENANCE_QUEUE;
	claim.payload = (gchar *)"{}";
	claim.attempt = 1;
	claim.max_attempts = 1;
	claim.lease_token = (gchar *)"00000000-0000-0000-0000-000000000000";
	context = axis_job_context_new(&claim, json_node_get_object(json_parser_get_root(parser)), fx->t->pool, NULL,
		NULL, NULL);
	g_assert_true(axis_import_title_files_run(fx->import, json_node_get_object(json_parser_get_root(parser)), context,
		&report, &error));
	axis_job_context_unref(context);
	g_assert_no_error(error);
	g_assert_false(report.stopped);
	axis_import_title_files_report_clear(&report);
	exec(fx, "UPDATE job SET state = 'succeeded', finished_at = now() WHERE id = %" G_GINT64_FORMAT, job);
}

/*
 * delete-with-files, a season's files from the series' page: the link is an
 * administrator's, by each season that has files, opened or not; the page
 * says what goes, where and for how long, with "Stop monitoring this season"
 * ticked; a viewer, a post without the token, one not ticked, one out of
 * date and one while storage is read-only change nothing; the post queues
 * the job and comes back to the season, whose page says how far it is.
 */
static void
test_title_files_season(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	gint64 series = add_harbour(fx);
	g_autofree gchar *page = g_strdup_printf("/series/%" G_GINT64_FORMAT, series);
	g_autofree gchar *review = g_strdup_printf("/series/%" G_GINT64_FORMAT "/season/1/delete", series);
	g_autofree gchar *href = g_strdup_printf("href=\"%s\"", review);
	g_autofree gchar *href2 = g_strdup_printf("href=\"/series/%" G_GINT64_FORMAT "/season/2/delete\"", series);
	g_autofree gchar *remove = g_strdup_printf("href=\"/series/%" G_GINT64_FORMAT "/remove\"", series);
	g_autofree gchar *e1 = g_build_filename(fx->shows, TF_S01E01, NULL);
	g_autofree gchar *sub = g_build_filename(fx->shows, TF_S01SUB, NULL);
	g_autofree gchar *e2 = g_build_filename(fx->shows, TF_S01E02, NULL);
	g_autofree gchar *other = g_build_filename(fx->shows, TF_S02E01, NULL);
	g_autofree gchar *recycled = g_build_filename(fx->disk, ".axis-recycle", "series", TF_S01E01, NULL);
	g_autofree gchar *season_dir = g_build_filename(fx->shows, TF_FOLDER, "Season 01", NULL);
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *back = NULL;
	g_autofree gchar *job_href = NULL;
	AxisTestReply reply;
	gint64 job;

	season_video(fx, series, TF_S01E01, 1, "1", 61);
	season_video(fx, series, TF_S01E02, 1, "2", 62);
	season_video(fx, series, TF_S02E01, 2, "1", 63);
	text_file(fx, fx->shows, fx->series_root, TF_S01SUB);
	assert_qf(fx, "subtitle", "SELECT kind FROM library_file WHERE rel_path = '%s'", TF_S01SUB);

	/* A viewer: no link, and neither the page nor the post. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, href);
	assert_lacks(reply.body, href2);
	assert_lacks(reply.body, remove);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, review);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = post_as(fx, fx->viewer, page, review, "confirm=yes&stop=yes&digest=0123456789abcdef0123456789abcdef");
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	/* An administrator: Remove near the top, and each season's link, the
	 * closed season's too (the page opens the latest). */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_contains(reply.body, remove);
	assert_contains(reply.body, ">Remove<");
	assert_contains(reply.body, ">Remove this series<");
	assert_contains(reply.body, href);
	assert_contains(reply.body, href2);
	assert_contains(reply.body, ">Delete this season&#39;s files<");
	axis_test_reply_clear(&reply);

	/* The page: what goes, where, for how long; nothing written. */
	reply = get_as(fx, fx->admin, review);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("title-files-season.html", reply.body);
	assert_contains(reply.body, "Delete the files of season 1 of Harbour Lights (2024)");
	assert_contains(reply.body, "The series stays, with its other seasons");
	assert_contains(reply.body, "3 files go: 2 videos and 1 subtitle beside them.");
	/* What goes in a card of its own, the folder in its heading and each
	 * file by its name below it; then the confirmation; then what stays
	 * (fixes-1.0.1). */
	{
		const gchar *const marks[] = {
			"<h2>What is deleted: 3 files (", ") in Harbour Lights (2024)/Season 01</h2>",
			"<bdi>Harbour Lights (2024) - S01E01.en.srt</bdi>", "<h2>Delete these files</h2>",
			"Yes, delete these 3 files", ">Delete the files<", "<h2>What stays</h2>",
			"The files of its other seasons, and the series itself, stay", NULL
		};

		assert_in_order(reply.body, marks);
	}
	assert_lacks(reply.body, "S02E01");
	assert_contains(reply.body, ".axis-recycle at the top of Disk one");
	assert_contains(reply.body, "Axis deletes them from there after 2 days");
	assert_contains(reply.body, "Duplicates, Recycled duplicates");
	assert_contains(reply.body, "Stop monitoring this season");
	assert_contains(reply.body, "Otherwise Axis sees its episodes as missing once their files are gone, and downloads "
		"them again.");
	assert_contains(reply.body, "Yes, delete these 3 files");
	assert_contains(reply.body, ">Delete the files<");
	g_assert_true(strstr(reply.body, "name=\"stop\"") != NULL);
	{
		const gchar *stop = strstr(reply.body, "id=\"season-delete-stop\"");
		const gchar *end = stop != NULL ? strchr(stop, '>') : NULL;
		g_autofree gchar *tag = NULL;

		g_assert_nonnull(end);
		tag = g_strndup(stop, (gsize)(end - stop));
		g_assert_nonnull(strstr(tag, "checked"));
	}
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'import.title_files'");

	/* Refused: no token, no tick, a bad form, out of date. */
	form = g_strdup_printf("confirm=yes&stop=yes&digest=%s", digest);
	reply = post_as(fx, fx->admin, NULL, review, form);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *unticked = g_strdup_printf("stop=yes&digest=%s", digest);

		assert_post(fx, review, review, unticked, 400, "Tick the box to confirm.");
	}
	assert_post(fx, review, review, "confirm=yes&stop=yes&digest=xyz", 400, "The form is not complete");
	assert_post(fx, review, review, "confirm=yes&stop=yes&digest=0123456789abcdef0123456789abcdef", 409,
		"what would be deleted changed since the page was shown");
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'import.title_files'");

	/* Read-only storage: the page says so and offers nothing; the post is
	 * refused. */
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "true", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	reply = get_as(fx, fx->admin, review);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Read-only storage is on");
	assert_contains(reply.body, "Nothing can be deleted now.");
	assert_lacks(reply.body, "name=\"confirm\"");
	axis_test_reply_clear(&reply);
	assert_post(fx, page, review, form, 409, "Read-only storage is on");
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'import.title_files'");
	assert_qf(fx, "t", "SELECT monitored FROM series_season WHERE series_id = %" G_GINT64_FORMAT " AND number = 1",
		series);

	/* Confirmed: the job queued, the season not monitored, back at it. */
	reply = post_as(fx, fx->admin, review, review, form);
	g_assert_cmpuint(reply.status, ==, 303);
	back = g_strdup_printf("%s?season=1&done=files_deleting_stopped&at=season-1#season-1", page);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, back);
	axis_test_reply_clear(&reply);
	job = qi(fx, "SELECT id FROM job WHERE kind = 'import.title_files' AND state = 'queued'");
	assert_qf(fx, "f", "SELECT monitored FROM series_season WHERE series_id = %" G_GINT64_FORMAT " AND number = 1",
		series);
	g_assert_true(g_file_test(e1, G_FILE_TEST_IS_REGULAR));
	job_href = g_strdup_printf("href=\"/jobs/%" G_GINT64_FORMAT "\"", job);
	reply = get_as(fx, fx->admin, back);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("title-files-season-queued.html", reply.body);
	assert_contains(reply.body, "The files of that season are being deleted");
	assert_contains(reply.body, "The season is no longer monitored");
	assert_contains(reply.body, "The files of season 1 of Harbour Lights (2024) are about to be deleted");
	assert_contains(reply.body, job_href);
	axis_test_reply_clear(&reply);
	/* A second post while it is queued: refused, naming the job. */
	reply = get_as(fx, fx->admin, review);
	assert_contains(reply.body, "is under way already");
	assert_contains(reply.body, ">Open the job</a>");
	assert_lacks(reply.body, "(/jobs/");
	assert_lacks(reply.body, "name=\"confirm\"");
	axis_test_reply_clear(&reply);

	/* Run: the very files in the recycle folder, the other season's stays,
	 * the empty season folder gone; the page says it is done. */
	title_files_run(fx, job);
	g_assert_false(g_file_test(e1, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(e2, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(sub, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(recycled, G_FILE_TEST_IS_REGULAR));
	g_assert_true(g_file_test(other, G_FILE_TEST_IS_REGULAR));
	g_assert_false(g_file_test(season_dir, G_FILE_TEST_EXISTS));
	assert_qf(fx, "3|tv|root", "SELECT count(*) || '|' || min(owner_module) || '|' || min(by_user) FROM import_recycle"
		" WHERE state = 'kept'");
	assert_qf(fx, "1", "SELECT count(*) FROM series_file WHERE series_id = %" G_GINT64_FORMAT, series);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "The files of season 1 of Harbour Lights (2024) were deleted.");
	assert_contains(reply.body, job_href);
	assert_lacks(reply.body, href);
	assert_contains(reply.body, href2);
	axis_test_reply_clear(&reply);
	assert_qf(fx, "true", "SELECT bool_or(text LIKE 'The files of season 1 of Harbour Lights (2024) were deleted by "
		"root. 3 files (%%) went into the recycle folder of Disk one%%')::text FROM series_event WHERE series_id = %"
		G_GINT64_FORMAT, series);
	reply = get_as(fx, fx->admin, review);
	assert_contains(reply.body, "Season 1 has no file Axis could delete.");
	axis_test_reply_clear(&reply);
}

/* The removal's two buttons in @body: the one that keeps first and plain,
 * the one that deletes second and drawn as dangerous, saying how many files;
 * no choice and no tick of the files' own. */
static void
assert_remove_buttons(
	const gchar *body,
	const gchar *delete_label
){
	const gchar *keep = strstr(body, ">Remove, and keep its files<");
	const gchar *drop = strstr(body, delete_label);
	g_autofree gchar *drop_tag = NULL;
	const gchar *open;

	g_assert_nonnull(keep);
	g_assert_nonnull(drop);
	g_assert_true(keep < drop);
	open = drop;
	while (open > body && *open != '<')
		open--;
	drop_tag = g_strndup(open, (gsize)(drop - open));
	assert_contains(drop_tag, "button-danger");
	assert_contains(drop_tag, "name=\"delete_files\"");
	assert_contains(drop_tag, "value=\"yes\"");
	assert_contains(body, "name=\"keep_files\"");
	assert_lacks(body, "type=\"radio\"");
	assert_lacks(body, "name=\"files_confirm\"");
	assert_lacks(body, "name=\"files\"");
}

/*
 * delete-with-files, a series removed with its files: the removal's page has
 * no choice of its own for the files, only two buttons that each say what
 * they do (fixes-1.0.1); a post that names both, neither, or a field of the
 * earlier form is refused with 400 and nothing is done; the button that
 * deletes removes the series at once, and the list of series that follows
 * says so and links the job, which empties the folders.
 */
static void
test_title_files_series(Fixture *fx, gconstpointer data)
{
	gint64 series = add_harbour(fx);
	gint64 title = qi(fx, "SELECT title_id FROM series WHERE id = %" G_GINT64_FORMAT, series);
	g_autofree gchar *page = g_strdup_printf("/series/%" G_GINT64_FORMAT, series);
	g_autofree gchar *title_page = g_strdup_printf("/title/%" G_GINT64_FORMAT, title);
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/remove", series);
	g_autofree gchar *href = g_strdup_printf("href=\"%s\"", action);
	g_autofree gchar *folder = g_build_filename(fx->shows, TF_FOLDER, NULL);
	g_autofree gchar *e1 = g_build_filename(fx->shows, TF_S01E01, NULL);
	g_autofree gchar *e3 = g_build_filename(fx->shows, TF_S02E01, NULL);
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *job_href = NULL;
	AxisTestReply reply;
	gint64 job;

	season_video(fx, series, TF_S01E01, 1, "1", 71);
	season_video(fx, series, TF_S02E01, 2, "1", 72);
	text_file(fx, fx->shows, fx->series_root, TF_S01SUB);

	/* The title's page leads to it too, for an administrator. */
	reply = get_as(fx, fx->admin, title_page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, title_page);
	assert_lacks(reply.body, href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, action);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, action);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("title-files-series.html", reply.body);
	assert_contains(reply.body, "Remove Harbour Lights (2024)");
	assert_contains(reply.body, "The button you press below says what becomes of its files");
	assert_contains(reply.body, "They are in 2 folders:");
	{
		const gchar *const marks[] = {
			"<h2>What is deleted: 3 files (", ") in Harbour Lights (2024)</h2>",
			"These go only with the button &quot;Remove, and delete its 3 files&quot;.",
			"Below Harbour Lights (2024), in the library folder ", "<bdi>Season 01/Harbour Lights (2024) - S01E01.mkv</bdi>",
			"<bdi>Season 02/Harbour Lights (2024) - S02E01.mkv</bdi>", "<h2>Remove this series</h2>",
			"Yes, remove this series", ">Remove, and keep its files<", ">Remove, and delete its 3 files<",
			"<h2>What stays</h2>", "Nothing of it stays", NULL
		};

		assert_in_order(reply.body, marks);
	}
	assert_contains(reply.body, "Yes, remove this series");
	assert_contains(reply.body, "&quot;Remove, and keep its files&quot; touches no file.");
	assert_contains(reply.body, "&quot;Remove, and delete its 3 files&quot; deletes the 3 files (");
	assert_remove_buttons(reply.body, ">Remove, and delete its 3 files<");
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);

	/* Both buttons, neither, a value that is not yes, the earlier form's
	 * fields (with either of its choices), or the delete without the
	 * removal's tick: refused, and nothing done. */
	{
		g_autofree gchar *both = g_strdup_printf("keep_files=yes&delete_files=yes&confirm=yes&digest=%s", digest);
		g_autofree gchar *neither = g_strdup_printf("confirm=yes&digest=%s", digest);
		g_autofree gchar *other = g_strdup_printf("delete_files=1&confirm=yes&digest=%s", digest);
		g_autofree gchar *earlier = g_strdup_printf("files=yes&files_confirm=yes&confirm=yes&digest=%s", digest);
		g_autofree gchar *earlier_mixed = g_strdup_printf("files=no&delete_files=yes&confirm=yes&digest=%s", digest);
		g_autofree gchar *no_confirm = g_strdup_printf("delete_files=yes&digest=%s", digest);

		assert_post(fx, action, action, both, 400, "The form must say one thing about the files");
		assert_post(fx, action, action, neither, 400, "Nothing was removed and no file was touched");
		assert_post(fx, action, action, other, 400, "The form must say one thing about the files");
		assert_post(fx, action, action, earlier, 400, "This form is from an earlier version of the page.");
		assert_post(fx, action, action, "files=no&confirm=yes", 400, "This form is from an earlier version");
		assert_post(fx, action, action, earlier_mixed, 400, "This form is from an earlier version");
		assert_post(fx, action, action, no_confirm, 400, "Tick the box to confirm.");
		assert_post(fx, action, action, "delete_files=yes&confirm=yes", 400, "The form is not complete");
		assert_post(fx, action, action, "delete_files=yes&confirm=yes&digest=0123456789abcdef0123456789abcdef",
			409, "what would be deleted changed since the page was shown");
	}
	assert_qf(fx, "1", "SELECT count(*) FROM series WHERE id = %" G_GINT64_FORMAT, series);
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'import.title_files'");
	g_assert_true(g_file_test(e1, G_FILE_TEST_IS_REGULAR));

	/* The button that deletes: the series is gone at once, and the list of
	 * series says so, with the job. */
	form = g_strdup_printf("delete_files=yes&confirm=yes&digest=%s", digest);
	reply = post_as(fx, fx->admin, action, action, form);
	g_assert_cmpuint(reply.status, ==, 303);
	job = qi(fx, "SELECT id FROM job WHERE kind = 'import.title_files'");
	location = g_strdup_printf("/series?done=removed_files&job=%" G_GINT64_FORMAT, job);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, location);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, location);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Harbour Lights (2024) was removed. Its 3 files are being deleted (they wait in the "
		"recycle folder for ");
	job_href = g_strdup_printf("href=\"/jobs/%" G_GINT64_FORMAT "\"", job);
	assert_contains(reply.body, job_href);
	axis_test_reply_clear(&reply);
	/* Someone else's job, or none, named in the address: a plain sentence. */
	reply = get_as(fx, fx->admin, "/series?done=removed_files&job=999999");
	assert_contains(reply.body, "The series was removed. Its files are being deleted");
	axis_test_reply_clear(&reply);
	assert_qf(fx, "0", "SELECT count(*) FROM series WHERE id = %" G_GINT64_FORMAT, series);
	assert_qf(fx, "true", "SELECT bool_or(text LIKE 'Removed by root, with its files: 3 files (%%) go into the recycle"
		" folder of their disk (job %%')::text FROM series_event WHERE kind = 'removed' AND by_user = 'root'");
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 404);
	axis_test_reply_clear(&reply);
	g_assert_true(g_file_test(e1, G_FILE_TEST_IS_REGULAR));

	/* The job: every file in the recycle folder, the folders emptied and
	 * gone, the TV folder itself kept. */
	title_files_run(fx, job);
	g_assert_false(g_file_test(e1, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(e3, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(fx->shows, G_FILE_TEST_IS_DIR));
	/* (No owner to put them back to: the series is gone.) */
	assert_qf(fx, "3", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND owner_module IS NULL"
		" AND by_user = 'root' AND label LIKE 'Harbour Lights (2024) %%'");
	assert_qf(fx, "true", "SELECT bool_or(text LIKE 'The files of Harbour Lights (2024) were deleted by root. 3 files"
		" (%%')::text FROM series_event WHERE series_id IS NULL AND kind = 'removed'");
}

/* A video at @rel in the TV folder that identification ties to @title in
 * the unit at @unit (made if it is not there), on no episode of it; its
 * library file id. */
static gint64
tied_video(
	Fixture     *fx,
	gint64       title,
	const gchar *unit,
	const gchar *rel,
	guint        seed
){
	g_autofree gchar *path = g_build_filename(fx->shows, rel, NULL);
	gint64 file;
	gint64 identity;

	write_media(path, EPISODE_LINE, 64 * 1024 + seed * 1024, seed);
	axis_scan_result_free(axis_test_library_scan(fx->t, fx->series_root));
	axis_test_db_exec(fx->t->db, "UPDATE library_root_state SET complete_generation = generation");
	file = qi(fx, "SELECT id FROM library_file WHERE rel_path = '%s'", rel);
	identity = qi(fx, "SELECT coalesce((SELECT id FROM library_identity WHERE root_id = %" G_GINT64_FORMAT
		" AND rel_path = '%s'), 0)", fx->series_root, unit);
	if (identity == 0)
		identity = qi(fx, "INSERT INTO library_identity (root_id, scope_hash, unit_kind, rel_path, state, title_id,"
			" linked_how) VALUES (%" G_GINT64_FORMAT ", '\\x00', 'folder', '%s', 'linked', %" G_GINT64_FORMAT ", 'auto')"
			" RETURNING id", fx->series_root, unit, title);
	exec(fx, "INSERT INTO library_identity_file (file_id, identity_id) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT
		") ON CONFLICT (file_id) DO UPDATE SET identity_id = excluded.identity_id", file, identity);
	return file;
}

#define TF_EXTRA  TF_FOLDER "/Harbour Lights - Behind the Scenes.mkv"

/*
 * fixes-1.0.1: the files that identification ties to a series and places
 * on no episode go with the series' files: its removal's page lists them
 * under a heading of their own; a season's page leaves them, and says how
 * many there are and where they go.
 */
static void
test_title_files_no_episode(Fixture *fx, gconstpointer data)
{
	gint64 series = add_harbour(fx);
	gint64 title = qi(fx, "SELECT title_id FROM series WHERE id = %" G_GINT64_FORMAT, series);
	g_autofree gchar *remove = g_strdup_printf("/series/%" G_GINT64_FORMAT "/remove", series);
	g_autofree gchar *season = g_strdup_printf("/series/%" G_GINT64_FORMAT "/season/1/delete", series);
	g_autofree gchar *remove_href = g_strdup_printf("href=\"%s\"", remove);
	AxisTestReply reply;

	season_video(fx, series, TF_S01E01, 1, "1", 81);
	tied_video(fx, title, TF_FOLDER, TF_S01E01, 81);
	tied_video(fx, title, TF_FOLDER, TF_EXTRA, 82);

	reply = get_as(fx, fx->admin, season);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("title-files-season-no-episode.html", reply.body);
	assert_contains(reply.body, "1 file goes: 1 video.");
	assert_lacks(reply.body, "Behind the Scenes");
	{
		const gchar *const marks[] = {
			"<h2>What stays</h2>", "The series also has 1 file on no episode, which belongs to no season: it stays "
			"here. It goes when you remove the series with its files (", remove_href, "), or one at a time from each "
			"file&#39;s own page (Delete this file)", NULL
		};

		assert_in_order(reply.body, marks);
	}
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, remove);
	g_assert_cmpuint(reply.status, ==, 200);
	save_page("title-files-series-no-episode.html", reply.body);
	{
		const gchar *const marks[] = {
			"<h2>What is deleted: 2 files (", "<bdi>Season 01/Harbour Lights (2024) - S01E01.mkv</bdi>",
			"<h3>1 file of the series that is on no episode</h3>", "Files on disk on no episode",
			"<bdi>Harbour Lights - Behind the Scenes.mkv</bdi>", "<h2>Remove this series</h2>",
			">Remove, and delete its 2 files<", NULL
		};

		assert_in_order(reply.body, marks);
	}
	axis_test_reply_clear(&reply);
}

/*
 * fixes-1.0.1: a series on disk that Axis does not manage has "Delete its
 * files" for an administrator: its page lists every file identification
 * ties to it, the post queues the deletion and leads to the job's page, and
 * the job takes them; nothing of Axis is removed.
 */
static void
test_title_files_on_disk(Fixture *fx, gconstpointer data)
{
	AxisMetaTitleAnswer answer;
	g_autoptr(GError) error = NULL;
	gint64 title;
	g_autofree gchar *page = NULL;
	g_autofree gchar *action = NULL;
	g_autofree gchar *href = NULL;
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *e1 = g_build_filename(fx->shows, TF_S01E01, NULL);
	g_autofree gchar *extra = g_build_filename(fx->shows, TF_EXTRA, NULL);
	AxisTestReply reply;
	gint64 job;

	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_lookup(fx->meta, "fixture", AXIS_META_KIND_SERIES, "202", 5000, &answer, &error));
	g_assert_no_error(error);
	title = answer.title->id;
	axis_meta_title_answer_clear(&answer);
	page = g_strdup_printf("/series/on-disk/%" G_GINT64_FORMAT, title);
	action = g_strdup_printf("/series/on-disk/%" G_GINT64_FORMAT "/delete", title);
	href = g_strdup_printf("href=\"%s\"", action);
	tied_video(fx, title, TF_FOLDER, TF_S01E01, 91);
	tied_video(fx, title, TF_FOLDER, TF_EXTRA, 92);
	text_file(fx, fx->shows, fx->series_root, TF_S01SUB);

	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, action);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, href);
	assert_contains(reply.body, ">Delete its files<");
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, action);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("title-files-on-disk.html", reply.body);
	assert_contains(reply.body, "Delete the files of Harbour Lights (2024)");
	assert_contains(reply.body, "Axis does not manage this series");
	{
		const gchar *const marks[] = {
			"<h2>What is deleted: 3 files (", ") in Harbour Lights (2024)</h2>",
			"3 files go: 2 videos and 1 subtitle beside them.", "<h2>Delete these files</h2>",
			"Yes, delete these 3 files", ">Delete the files<", "<h2>What stays</h2>", NULL
		};

		assert_in_order(reply.body, marks);
	}
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	assert_post(fx, action, action, "digest=0123456789abcdef0123456789abcdef", 400, "Tick the box to confirm.");
	assert_post(fx, action, action, "confirm=yes&digest=0123456789abcdef0123456789abcdef", 409,
		"what would be deleted changed since the page was shown");
	assert_qf(fx, "0", "SELECT count(*) FROM job WHERE kind = 'import.title_files'");

	form = g_strdup_printf("confirm=yes&digest=%s", digest);
	reply = post_as(fx, fx->admin, action, action, form);
	g_assert_cmpuint(reply.status, ==, 303);
	job = qi(fx, "SELECT id FROM job WHERE kind = 'import.title_files'");
	location = g_strdup_printf("/jobs/%" G_GINT64_FORMAT, job);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, location);
	axis_test_reply_clear(&reply);
	title_files_run(fx, job);
	g_assert_false(g_file_test(e1, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(extra, G_FILE_TEST_EXISTS));
	assert_qf(fx, "0", "SELECT count(*) FROM series");
	assert_qf(fx, "true", "SELECT bool_or(text LIKE 'Its files were asked to be deleted by root, as a series on disk"
		" that Axis does not manage: 3 files (%%')::text FROM series_event WHERE series_id IS NULL AND kind = 'removed'");
}

/*
 * fixes-1.0.1: the job's page of a deletion of a title's files says in
 * words what was asked and what was done, for an administrator: while it
 * waits, the files it is to move; once it ran, what moved, where and until
 * when, what stayed and why, the folders removed and kept with what they
 * hold, and links to the title's page and to Recycled duplicates; the
 * payload is folded below.  A viewer sees neither.
 */
static void
test_title_files_job_page(Fixture *fx, gconstpointer data)
{
	gint64 series = add_harbour(fx);
	gint64 title = qi(fx, "SELECT title_id FROM series WHERE id = %" G_GINT64_FORMAT, series);
	g_autofree gchar *action = g_strdup_printf("/series/%" G_GINT64_FORMAT "/remove", series);
	g_autofree gchar *e3 = g_build_filename(fx->shows, TF_S02E01, NULL);
	g_autofree gchar *second = g_build_filename(fx->shows, TF_FOLDER, "Season 02", "second-name.mkv", NULL);
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *page = NULL;
	g_autofree gchar *title_href = g_strdup_printf("href=\"/title/%" G_GINT64_FORMAT "\"", title);
	AxisTestReply reply;
	gint64 job;

	season_video(fx, series, TF_S01E01, 1, "1", 75);
	season_video(fx, series, TF_S02E01, 2, "1", 76);
	text_file(fx, fx->shows, fx->series_root, TF_S01SUB);
	reply = get_as(fx, fx->admin, action);
	g_assert_cmpuint(reply.status, ==, 200);
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);
	form = g_strdup_printf("delete_files=yes&confirm=yes&digest=%s", digest);
	reply = post_as(fx, fx->admin, action, action, form);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	job = qi(fx, "SELECT id FROM job WHERE kind = 'import.title_files'");
	page = g_strdup_printf("/jobs/%" G_GINT64_FORMAT, job);

	/* Queued: what was asked, and the files it is to move. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	save_page("title-files-job-queued.html", reply.body);
	{
		const gchar *const marks[] = {
			"<h2>What was asked</h2>", "root asked to delete the files of Harbour Lights (2024), when the series was "
			"removed: 3 files (", "), 2 videos and 1 subtitle beside them.", "The files it is to move into the recycle "
			"folder:", "<bdi>Harbour Lights (2024)/Season 01/Harbour Lights (2024) - S01E01.mkv</bdi>",
			"<h2>What was done</h2>", "Nothing yet: the job waits for its turn.", title_href,
			"href=\"/duplicates/recycled\"", "id=\"job-payload\"", "<summary>Job input (payload)</summary>", NULL
		};

		assert_in_order(reply.body, marks);
	}
	axis_test_reply_clear(&reply);

	/* Run, with a second name on the disk for the season 2 file: it stays,
	 * and so does its folder. */
	g_assert_cmpint(link(e3, second), ==, 0);
	title_files_run(fx, job);
	g_assert_true(g_file_test(e3, G_FILE_TEST_IS_REGULAR));
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	save_page("title-files-job-done.html", reply.body);
	assert_lacks(reply.body, "The files it is to move");
	{
		const gchar *const marks[] = {
			"<h2>What was asked</h2>", "<h2>What was done</h2>", "Moved 2 files (",
			") into the recycle folder of Disk one (.axis-recycle at the top of the disk).",
			"Axis deletes them for good after 2 days, at about ", "Until then an administrator can put each back "
			"from Recycled duplicates.", "1 file stayed on disk, each with why:",
			"Harbour Lights (2024) - S02E01.mkv (The file has another name on its disk", "1 empty folder was removed.",
			"This folder stays, with what it still holds:", "Harbour Lights (2024), which still holds 1 file",
			"The files moved:",
			"Harbour Lights (2024) - S01E01.mkv", "Open Harbour Lights (2024)", "Recycled duplicates", NULL
		};

		assert_in_order(reply.body, marks);
	}
	axis_test_reply_clear(&reply);
	/* The payload holds what was done, for this page. */
	assert_qf(fx, "2", "SELECT payload->'outcome'->>'moved' FROM job WHERE id = %" G_GINT64_FORMAT, job);

	/* A viewer: the job, without the words or the payload. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "What was asked");
	assert_lacks(reply.body, "Job input (payload)");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(g_unlink(second), ==, 0);
}

/*
 * delete-with-files, a movie removed with its file and the subtitle beside
 * it, from the Remove link on its page: the folder goes once it is empty.
 */
static void
test_title_files_movie(Fixture *fx, gconstpointer data)
{
	g_autofree gchar *path = NULL;
	gint64 hearth = add_film(fx, "107");
	gint64 title = title_id_of(fx, hearth);
	g_autofree gchar *title_page = g_strdup_printf("/title/%" G_GINT64_FORMAT, title);
	g_autofree gchar *action = g_strdup_printf("/films/%" G_GINT64_FORMAT "/remove", hearth);
	g_autofree gchar *href = g_strdup_printf("href=\"%s\"", action);
	g_autofree gchar *folder = g_build_filename(fx->films, "Hearth (1995) {tmdb-6001}", NULL);
	g_autofree gchar *sub = g_build_filename(folder, "Hearth (1995) {tmdb-6001} [WEB-DL 1080p].en.srt", NULL);
	g_autofree gchar *digest = NULL;
	g_autofree gchar *form = NULL;
	g_autofree gchar *location = NULL;
	AxisTestReply reply;
	gint64 job;

	film_file(fx, hearth, "Hearth (1995) {tmdb-6001}", "Hearth (1995) {tmdb-6001} [WEB-DL 1080p].mkv", TRUE, &path);
	text_file(fx, fx->films, fx->root_id, "Hearth (1995) {tmdb-6001}/Hearth (1995) {tmdb-6001} [WEB-DL 1080p].en.srt");

	reply = get_as(fx, fx->admin, title_page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, href);
	assert_contains(reply.body, ">Remove<");
	assert_contains(reply.body, ">Remove this movie<");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, title_page);
	assert_lacks(reply.body, href);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, action);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);

	reply = get_as(fx, fx->admin, action);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_csp_clean(reply.body);
	assert_forms_carry_token(reply.body);
	save_page("title-files-movie.html", reply.body);
	assert_contains(reply.body, "Remove Hearth (1995)");
	assert_contains(reply.body, "&quot;Remove, and keep its files&quot; touches no file. While its file is on disk");
	{
		const gchar *const marks[] = {
			"<h2>What is deleted: 2 files (", ") in Hearth (1995) {tmdb-6001}</h2>",
			"<bdi>Hearth (1995) {tmdb-6001} [WEB-DL 1080p].en.srt</bdi>", "<h2>Remove this movie</h2>",
			">Remove, and keep its files<", ">Remove, and delete its 2 files<", "<h2>What stays</h2>", NULL
		};

		assert_in_order(reply.body, marks);
	}
	assert_contains(reply.body, "2 files go: 1 video and 1 subtitle beside it.");
	assert_contains(reply.body, "Yes, remove this movie");
	assert_remove_buttons(reply.body, ">Remove, and delete its 2 files<");
	digest = digest_of(reply.body);
	axis_test_reply_clear(&reply);

	{
		g_autofree gchar *both = g_strdup_printf("keep_files=yes&delete_files=yes&confirm=yes&digest=%s", digest);
		g_autofree gchar *earlier = g_strdup_printf("files=yes&files_confirm=yes&confirm=yes&digest=%s", digest);

		assert_post(fx, action, action, both, 400, "The form must say one thing about the files");
		assert_post(fx, action, action, "confirm=yes", 400, "The form must say one thing about the files");
		assert_post(fx, action, action, earlier, 400, "This form is from an earlier version of the page.");
		assert_post(fx, action, action, "delete_files=yes&confirm=yes&digest=0123456789abcdef0123456789abcdef",
			409, "Nothing was removed or deleted");
	}
	assert_qf(fx, "1", "SELECT count(*) FROM movie WHERE id = %" G_GINT64_FORMAT, hearth);

	form = g_strdup_printf("delete_files=yes&confirm=yes&digest=%s", digest);
	reply = post_as(fx, fx->admin, action, action, form);
	g_assert_cmpuint(reply.status, ==, 303);
	job = qi(fx, "SELECT id FROM job WHERE kind = 'import.title_files'");
	location = g_strdup_printf("/films?done=removed_files&job=%" G_GINT64_FORMAT, job);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, location);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, location);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Hearth (1995) was removed. Its 2 files are being deleted (they wait in the recycle "
		"folder for ");
	axis_test_reply_clear(&reply);
	assert_qf(fx, "0", "SELECT count(*) FROM movie WHERE id = %" G_GINT64_FORMAT, hearth);
	assert_qf(fx, "true", "SELECT bool_or(text LIKE 'Removed by root, with its files: 2 files (%%) go into the recycle"
		" folder of their disk (job %%')::text FROM movie_event WHERE kind = 'removed' AND by_user = 'root'");

	title_files_run(fx, job);
	g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(sub, G_FILE_TEST_EXISTS));
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	g_assert_true(g_file_test(fx->films, G_FILE_TEST_IS_DIR));
	assert_qf(fx, "2", "SELECT count(*) FROM import_recycle WHERE state = 'kept' AND owner_module IS NULL"
		" AND by_user = 'root' AND label = 'Hearth (1995)'");
	assert_qf(fx, "true", "SELECT bool_or(text LIKE 'The files of Hearth (1995) were deleted by root. 2 files (%%')::text"
		" FROM movie_event WHERE kind = 'removed'");
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	axis_test_sandbox_enforce();
#define ADD(path, func) AXIS_TEST_ADD_DB_CASE(path, Fixture, NULL, func)
	ADD("/web/imports/delete-download/page", test_delete_download);
	ADD("/web/imports/delete-download/block", test_delete_download_block);
	ADD("/web/imports/delete-download/block-line", test_block_line_and_choices);
	ADD("/web/imports/delete-download/block-and-delete", test_block_and_delete);
	ADD("/web/imports/delete-download/files-only", test_delete_files_only);
	ADD("/web/imports/delete-download/already-blocked", test_already_blocked);
	ADD("/web/imports/delete-download/no-grab", test_no_grab_no_block);
	ADD("/web/imports/delete-download/blocklist-changed", test_blocklist_changed_between);
	ADD("/web/imports/duplicates", test_duplicates);
	ADD("/web/imports/assign", test_assign);
	ADD("/web/imports/pages", test_pages);
	ADD("/web/imports/audio-notice", test_audio_notice);
	ADD("/web/imports/actions", test_actions);
	ADD("/web/imports/back-to-place", test_back_to_place);
	ADD("/web/imports/folder", test_the_folder_on_the_page);
	ADD("/web/imports/torrent-gone", test_a_torrent_gone_on_the_page);
	ADD("/web/imports/move", test_a_move_on_the_page);
	ADD("/web/imports/fake-release", test_fake_release_on_the_pages);
	ADD("/web/imports/fake-release/delete-files", test_fake_release_delete_files);
	ADD("/web/imports/fake-release/files-gone", test_fake_release_files_gone);
	ADD("/web/imports/leftovers", test_leftovers_page);
	ADD("/web/imports/leftovers-live", test_leftovers_live);
	ADD("/web/imports/leftovers-unknown", test_leftovers_unknown);
	ADD("/web/imports/leftovers-count", test_leftovers_count);
	ADD("/web/imports/leftovers-other-clients", test_leftovers_other_clients);
	ADD("/web/imports/leftovers-exact-names", test_leftovers_exact_names);
	ADD("/web/imports/leftovers-taken-over", test_leftovers_taken_over);
	ADD("/web/imports/leftovers-many/review", test_leftovers_many_review);
	ADD("/web/imports/leftovers-many/empty", test_leftovers_many_empty);
	ADD("/web/imports/leftovers-many/all", test_leftovers_many_all);
	ADD("/web/imports/leftovers-many/blocks", test_leftovers_many_blocks);
	ADD("/web/imports/leftovers-many/stale", test_leftovers_many_stale);
	ADD("/web/imports/leftovers-many/report", test_leftovers_many_report);
	ADD("/web/imports/leftovers-many/deeper", test_leftovers_many_deeper);
	ADD("/web/imports/leftovers-many/folder-moved", test_leftovers_many_folder_moved);
	ADD("/web/imports/leftovers-many/busy", test_leftovers_many_busy);
	ADD("/web/imports/leftovers-many/link", test_leftovers_many_link);
	ADD("/web/imports/leftovers-many/midrun", test_leftovers_many_midrun);
	ADD("/web/imports/leftovers-many/swapped", test_leftovers_many_swapped);
	ADD("/web/imports/by-hand/manual-series", test_manual_series);
	ADD("/web/imports/by-hand/rename", test_rename);
	ADD("/web/imports/by-hand/restore", test_restore);
	ADD("/web/imports/by-hand/restore-double", test_restore_double);
	ADD("/web/imports/by-hand/restore-standing", test_restore_standing);
	ADD("/web/imports/anyway-for-a-series", test_anyway_for_a_series);
	ADD("/web/imports/anyway-all", test_anyway_all);
	ADD("/web/imports/anyway-select-all", test_anyway_select_all);
	ADD("/web/imports/play/link", test_play_link);
	ADD("/web/imports/play/disc", test_play_disc);
	ADD("/web/imports/disc/folds-by-folder", test_disc_folds_by_folder);
	ADD("/web/imports/disc/conversion-hint", test_disc_conversion_hint);
	ADD("/web/imports/disc/placed-in-work", test_disc_placed_in_work);
	ADD("/web/imports/play/stream", test_play_stream);
	ADD("/web/imports/play/who", test_play_who);
	ADD("/web/imports/play/changed", test_play_changed);
	ADD("/web/imports/play/symlink", test_play_symlink);
	ADD("/web/imports/play/gone", test_play_gone);
	ADD("/web/imports/play/cap", test_play_cap);
	ADD("/web/imports/play/series", test_play_series);
	ADD("/web/imports/title-files/season", test_title_files_season);
	ADD("/web/imports/title-files/series", test_title_files_series);
	ADD("/web/imports/title-files/no-episode", test_title_files_no_episode);
	ADD("/web/imports/title-files/on-disk", test_title_files_on_disk);
	ADD("/web/imports/title-files/job-page", test_title_files_job_page);
	ADD("/web/imports/title-files/movie", test_title_files_movie);
#define ADD_FILE_PAGE(path, func) AXIS_TEST_ADD_DB_CASE(path, Fixture, FILE_PAGE, func)
	ADD_FILE_PAGE("/web/imports/file/delete", test_file_delete);
	ADD_FILE_PAGE("/web/imports/file/delete-and-search", test_file_delete_and_search);
	ADD_FILE_PAGE("/web/imports/file/delete-no-retention", test_file_delete_no_retention);
	ADD_FILE_PAGE("/web/imports/file/missing", test_file_missing);
#undef ADD
	return g_test_run();
}
