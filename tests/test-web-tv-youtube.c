/*
 * test-web-tv-youtube.c - a YouTube video picked for one episode of a
 * series (youtube-episode), end to end: the series' pages on the real
 * shell, the YouTube downloader with its built-in client in the real
 * downloads layer and its fetch on a real job queue, the series' grab and
 * follow-up, the import with a stand-in ffprobe, a real database and volume,
 * and a stand-in program in yt-dlp's place
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Nothing here reaches the network or runs a real yt-dlp.  The stand-in is a
 * shell script this test writes: it prints a video's record for a look and,
 * for a fetch, writes "video.mkv" into its working directory, a file whose
 * first line the stand-in ffprobe (tests/fixtures/import/fake-ffprobe.sh)
 * reads as a 21-minute 1080p H.264 video.  The video id chooses how it
 * behaves ("failvideo01" fails).  It records every argument it is given.
 * Every title, channel and video id is made up.
 *
 * Spec scenarios (youtube): Picked for an episode and imported under the
 * series' numbering; Nothing is fetched before a person confirms; Offered
 * only while YouTube can run; An episode that has a file; One video, one
 * place; What the confirmation showed has changed; A failed fetch for an
 * episode.  (tv) A pick in flight is not grabbed from the indexers.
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
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-sandbox.h"
#include "axis-test-meta-fixture.h"
#include "axis-test-prowlarr.h"
#include "axis-test-web.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "import/axis-import.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-prowlarr.h"
#include "jobs/axis-job-queue.h"
#include "jobs/axis-job-registry.h"
#include "meta/axis-meta.h"
#include "modules/tv/axis-tv.h"
#include "probe/axis-probe.h"
#include "quality/axis-quality-store.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-downloads.h"
#include "web/axis-web-hub.h"
#include "web/axis-web-indexers.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-settings.h"
#include "web/axis-web-youtube.h"
#include "youtube/axis-youtube.h"

#define KEY      "prowlarr-key-for-youtube-episodes-7c1d"
#define PASSWORD AXIS_TEST_DOWNLOAD_PASSWORD
#define TOOL     "tests/fixtures/import/fake-ffprobe.sh"
#define WATCH    "https://www.youtube.com/watch?v="

/* 2026-11-14 12:00:00 UTC. */
#define NOW_US ((gint64)1794657600 * G_USEC_PER_SEC)

#define SERIES_FOLDER "Harbour Lights (2024) {tvdb-360002}"

static const gchar standin[] =
	"#!/bin/sh\n"
	"# A stand-in for yt-dlp (tests/test-web-tv-youtube.c).\n"
	"log='@LOG@'\n"
	"last=\n"
	"look=0\n"
	"for a in \"$@\"; do\n"
	"	printf '%s\\n' \"$a\" >> \"$log\"\n"
	"	[ \"$a\" = '--dump-single-json' ] && look=1\n"
	"	[ \"$a\" = '--version' ] && { echo '2025.01.15'; exit 0; }\n"
	"	last=$a\n"
	"done\n"
	"printf '%s\\n' '---' >> \"$log\"\n"
	"id=${last##*v=}\n"
	"if [ \"$look\" = 1 ]; then\n"
	"	printf '{\"id\":\"%s\",\"_type\":\"video\",\"title\":\"Low Tide, the Whole Episode\",' \"$id\"\n"
	"	printf '\"channel\":\"Harbour Lights Studio\",\"channel_id\":\"UCharbourlights00000000001\",'\n"
	"	printf '\"upload_date\":\"20240308\",\"duration\":1260,\"live_status\":\"not_live\",'\n"
	"	printf '\"availability\":\"public\",\"requested_formats\":['\n"
	"	printf '{\"height\":1080,\"vcodec\":\"avc1.640028\",\"acodec\":\"none\",\"filesize\":4000},'\n"
	"	printf '{\"vcodec\":\"none\",\"acodec\":\"mp4a.40.2\",\"filesize_approx\":1000}],'\n"
	"	printf '\"description\":\"made up\"}\\n'\n"
	"	exit 0\n"
	"fi\n"
	"case \"$id\" in\n"
	"failvideo01)\n"
	"	echo 'ERROR: unable to download video data: HTTP Error 403: Forbidden' >&2\n"
	"	exit 1;;\n"
	"flakyvideo1)\n"
	"	[ -e \"$log.ok\" ] || { echo 'ERROR: unable to download video data: HTTP Error 503' >&2; exit 1; };;\n"
	"esac\n"
	"echo 'AXIS downloading 4000 4000 NA 2000 0'\n"
	"echo 'AXIS finished 4000 4000 NA NA NA'\n"
	"printf 'AXISFAKE duration=1260 width=1920 height=1080 vcodec=h264 acodec=aac channels=2\\n"
	"a made-up video file\\n' > video.mkv\n"
	"exit 0\n";

typedef struct
{
	AxisTestLibrary      *t;
	gchar                *disk;
	gint64                volume_id;
	gint64                root_id;	/* the series' TV library folder */
	gint64                youtube_root;	/* a YouTube library folder */
	gchar                *shows;
	AxisDataDir          *data;
	AxisSettings         *settings;
	AxisWebSettings      *web_settings;
	AxisTestMetaFixture  *fa;
	AxisMeta             *meta;
	AxisWebMeta          *meta_ui;
	AxisTestProwlarr     *prowlarr;
	AxisIndexers         *indexers;
	AxisWebIndexers      *indexers_ui;
	AxisTestDownloadFake *fake;
	AxisDownloads        *downloads;
	AxisWebDownloads     *downloads_ui;
	gint64                client_id;
	AxisQualityStore     *quality;
	AxisWebQuality       *quality_ui;
	AxisProbe            *probe;
	AxisImport           *import;
	AxisTv               *tv;
	AxisYoutube          *youtube;
	AxisWebYoutube       *youtube_ui;
	AxisModuleRegistry   *registry;
	AxisJobRegistry      *job_registry;
	AxisJobQueue         *queue;
	HtmxServer           *server;
	AxisWebAuth          *auth;
	AxisWeb              *web;
	SoupSession          *session;
	guint16               port;
	gchar                *admin;
	gchar                *viewer;
	gchar                *tool[3];
	gchar                *script;
	gchar                *records;	/* where the stand-in writes its log: its sandbox lets it */
	gchar                *log;
	gchar                *state_dir;
	const gchar          *sandbox_write[2];
} Fixture;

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
start_queue(Fixture *fx)
{
	const AxisModuleInfo *module = axis_web_youtube_get_module();
	g_autoptr(GError) error = NULL;

	g_assert_cmpstr(module->job_handlers[0].kind, ==, AXIS_YOUTUBE_FETCH_KIND);
	fx->job_registry = axis_job_registry_new();
	g_assert_true(axis_job_registry_add(fx->job_registry, &module->job_handlers[0], fx->youtube_ui, &error));
	fx->queue = axis_job_queue_new(fx->t->pool, fx->job_registry);
	axis_job_queue_set_poll_interval(fx->queue, 50);
	g_assert_true(axis_job_queue_start(fx->queue, &error));
	g_assert_no_error(error);
}

static void
stop_queue(Fixture *fx)
{
	if (fx->queue == NULL)
		return;
	g_assert_true(axis_job_queue_stop(fx->queue, 10000));
	g_clear_object(&fx->queue);
	g_clear_pointer(&fx->job_registry, axis_job_registry_unref);
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *base = NULL;
	g_autofree gchar *text = NULL;
	g_auto(GStrv) parts = NULL;
	AxisMetaTuning meta_tuning;
	AxisIndexerTuning indexer_tuning;
	AxisDownloadTuning download_tuning;
	AxisIndexerSourceSpec source;
	AxisDownloadClientSpec client;
	AxisProbeTuning probe_tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	g_assert_true(axis_settings_set(fx->t->settings, AXIS_STORAGE_SETTING_READ_ONLY, "false", &error));
	g_assert_no_error(error);
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "series", AXIS_MEDIA_TV);
	fx->youtube_root = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "YouTube", AXIS_MEDIA_YOUTUBE);
	axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "downloads", AXIS_MEDIA_DOWNLOADS);
	fx->shows = g_build_filename(fx->disk, "series", NULL);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);
	while (g_main_context_iteration(NULL, FALSE))
		;

	/* The stand-in for yt-dlp. */
	fx->script = g_build_filename(fx->t->dir, "yt-dlp-standin", NULL);
	fx->records = g_build_filename(fx->t->dir, "standin-records", NULL);
	g_assert_cmpint(g_mkdir(fx->records, 0700), ==, 0);
	fx->sandbox_write[0] = fx->records;
	fx->sandbox_write[1] = NULL;
	fx->log = g_build_filename(fx->records, "standin-arguments", NULL);
	fx->state_dir = g_build_filename(fx->t->dir, "youtube-state", NULL);
	parts = g_strsplit(standin, "@LOG@", 2);
	text = g_strconcat(parts[0], fx->log, parts[1], NULL);
	g_assert_true(g_file_set_contents(fx->script, text, -1, &error));
	g_assert_cmpint(g_chmod(fx->script, 0755), ==, 0);

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->fa = axis_test_meta_fixture_new("fixture", 50.0, 10);
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->fa->info, &error));
	memset(&meta_tuning, 0, sizeof(meta_tuning));
	meta_tuning.request_timeout_ms = 3000;
	meta_tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &meta_tuning);
	fx->meta_ui = axis_web_meta_new(fx->meta);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_prowlarr_kind(), &error));
	memset(&indexer_tuning, 0, sizeof(indexer_tuning));
	indexer_tuning.request_timeout_ms = 3000;
	indexer_tuning.wait_ms = 5000;
	axis_indexers_set_tuning(fx->indexers, &indexer_tuning);
	fx->indexers_ui = axis_web_indexers_new(fx->indexers);
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	memset(&download_tuning, 0, sizeof(download_tuning));
	download_tuning.request_timeout_ms = 1500;
	axis_downloads_set_tuning(fx->downloads, &download_tuning);
	fx->downloads_ui = axis_web_downloads_new(fx->downloads, fx->t->storage, NULL);
	fx->youtube = axis_youtube_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->t->library,
		fx->state_dir, &error);
	g_assert_no_error(error);
	g_assert_nonnull(fx->youtube);
	{
		AxisYoutubeTuning youtube_tuning;

		memset(&youtube_tuning, 0, sizeof(youtube_tuning));
		youtube_tuning.sandbox_write = fx->sandbox_write;
		axis_youtube_set_tuning(fx->youtube, &youtube_tuning);
	}
	fx->youtube_ui = axis_web_youtube_new(fx->youtube, fx->t->storage);
	fx->quality = axis_quality_store_new(fx->t->pool, fx->settings);
	fx->quality_ui = axis_web_quality_new(fx->quality);

	fx->probe = axis_probe_new(fx->t->pool, fx->t->storage, NULL);
	fx->tool[0] = g_strdup("/bin/sh");
	fx->tool[1] = g_canonicalize_filename(TOOL, NULL);
	fx->tool[2] = NULL;
	memset(&probe_tuning, 0, sizeof(probe_tuning));
	probe_tuning.tool_command = (const gchar *const *)fx->tool;
	axis_probe_set_tuning(fx->probe, &probe_tuning);
	fx->import = axis_import_new(fx->t->pool, fx->settings, fx->t->storage, fx->downloads, fx->probe);

	fx->tv = axis_tv_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage,
		fx->quality);
	axis_tv_set_clock(fx->tv, NOW_US);
	axis_tv_set_import(fx->tv, fx->import);
	axis_tv_set_youtube(fx->tv, fx->youtube);

	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_meta_get_module(fx->meta_ui), fx->meta_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_downloads_get_module(), fx->downloads_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_indexers_get_module(), fx->indexers_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_quality_get_module(), fx->quality_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_tv_get_module(), fx->tv, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_youtube_get_module(), fx->youtube_ui, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_IMPORT_MODULE_ID, axis_import_get_setting_table(),
		&error));
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);
	g_assert_true(axis_settings_set(fx->settings, "metadata.fixture_key", AXIS_TEST_META_KEY, &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_YOUTUBE_SETTING_PROGRAM, fx->script, &error));
	g_assert_no_error(error);

	fx->server = htmx_server_new();
	g_assert_true(htmx_server_listen_on(fx->server, "127.0.0.1", 0, &error));
	fx->auth = axis_web_auth_new(NULL, "", AXIS_SECURE_COOKIES_AUTO, &error);
	g_assert_no_error(error);
	fx->web = axis_web_new(fx->server, fx->registry, fx->auth);
	g_assert_true(htmx_server_start(fx->server, &error));
	g_assert_true(axis_module_registry_start_all(fx->registry, &error));
	g_assert_no_error(error);
	fx->admin = axis_web_auth_open_test_session(fx->auth, "root", AXIS_USER_ROLE_ADMIN);
	fx->viewer = axis_web_auth_open_test_session(fx->auth, "viewer", AXIS_USER_ROLE_USER);
	fx->port = axis_test_web_port(fx->server);
	fx->session = soup_session_new_with_options("timeout", 60, "idle-timeout", 60, NULL);

	/* Harbour Lights: four episodes in season 1. */
	axis_test_meta_fixture_standard(fx->fa);
	axis_test_plex_route_file(fx->fa->api, "/title/series/202", -1, "tests/fixtures/meta/title-series-202.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/0", -1, "tests/fixtures/meta/season-202-0.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/1", -1, "tests/fixtures/meta/season-202-1.json");
	axis_test_plex_route_file(fx->fa->api, "/title/series/202/season/2", -1, "tests/fixtures/meta/season-202-2.json");
	set_route(fx, "/search/series", "{\"results\":[{\"id\":\"202\",\"kind\":\"series\",\"title\":\"Harbour Lights\","
		"\"year\":2024}]}");

	/* An indexer, and a Usenet client, for what a search would grab. */
	fx->prowlarr = axis_test_prowlarr_new(KEY, "");
	base = axis_test_prowlarr_base(fx->prowlarr);
	memset(&source, 0, sizeof(source));
	source.name = "Prowlarr";
	source.kind = AXIS_INDEXER_PROWLARR_NAME;
	source.address = base;
	source.enabled = TRUE;
	source.secret = KEY;
	g_assert_true(axis_indexers_save_source(fx->indexers, 0, &source, NULL, &error));
	g_assert_no_error(error);
	g_clear_pointer(&base, g_free);
	fx->fake = axis_test_download_fake_new(PASSWORD);
	base = axis_test_download_fake_base(fx->fake);
	memset(&client, 0, sizeof(client));
	client.name = "SABnzbd";
	client.kind = "fixturenzb";
	client.address = base;
	client.priority = AXIS_DOWNLOAD_PRIORITY_NORMAL;
	client.enabled = TRUE;
	client.secret = PASSWORD;
	g_assert_true(axis_downloads_save_client(fx->downloads, 0, &client, &fx->client_id, &error));
	g_assert_no_error(error);
	g_assert_true(axis_downloads_add_path_map(fx->downloads, fx->client_id, "/data/downloads", fx->volume_id,
		"downloads", &error));
	g_assert_no_error(error);

	start_queue(fx);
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
	axis_web_youtube_stop(fx->youtube_ui);
	stop_queue(fx);
	axis_tv_stop(fx->tv);
	axis_web_meta_stop(fx->meta_ui);
	axis_web_downloads_stop(fx->downloads_ui);
	axis_web_indexers_stop(fx->indexers_ui);
	axis_web_quality_stop(fx->quality_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_settings_stop(fx->web_settings);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	axis_web_free(fx->web);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_tv_unref(fx->tv);
	axis_import_unref(fx->import);
	axis_probe_unref(fx->probe);
	axis_web_youtube_free(fx->youtube_ui);
	axis_youtube_free(fx->youtube);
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
	axis_test_prowlarr_free(fx->prowlarr);
	axis_test_download_fake_free(fx->fake);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->tool[0]);
	g_free(fx->tool[1]);
	g_free(fx->disk);
	g_free(fx->shows);
	g_free(fx->script);
	g_free(fx->records);
	g_free(fx->log);
	g_free(fx->state_dir);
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

/* A form posted from a page the user has open: its CSRF token from there. */
static AxisTestReply
post_as(
	Fixture     *fx,
	const gchar *cookie,
	const gchar *page,
	const gchar *path,
	const gchar *form
){
	AxisTestReply opened = get_as(fx, cookie, page);
	g_autofree gchar *token = axis_test_web_csrf_token(opened.body);
	g_autofree gchar *escaped = token != NULL ? g_uri_escape_string(token, NULL, TRUE) : g_strdup("");
	g_autofree gchar *body = g_strdup_printf("_csrf=%s%s%s", escaped, form != NULL && form[0] != '\0' ? "&" : "",
		form != NULL ? form : "");

	axis_test_reply_clear(&opened);
	return axis_test_web_request(fx->session, fx->port, "POST", path, cookie, NULL, body);
}

/* @haystack unbroken, with the entities htmx-glib writes for quotes and
 * ampersands read back. */
static gchar *
plain_of(const gchar *haystack)
{
	static const gchar *const entities[][2] = {
		{ "&#39;", "'" }, { "&#x27;", "'" }, { "&apos;", "'" }, { "&quot;", "\"" }, { "&amp;", "&" }
	};
	g_autofree gchar *unbroken = axis_test_web_unbroken(haystack);
	g_autoptr(GString) plain = g_string_new(unbroken);
	guint i;

	for (i = 0; i < G_N_ELEMENTS(entities); i++)
		g_string_replace(plain, entities[i][0], entities[i][1], 0);
	return g_string_free(g_steal_pointer(&plain), FALSE);
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = haystack != NULL ? plain_of(haystack) : NULL;

	if (plain == NULL || strstr(plain, needle) == NULL)
		g_error("expected to find '%s' in:\n%s", needle, haystack != NULL ? haystack : "(null)");
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *plain = haystack != NULL ? plain_of(haystack) : NULL;

	if (plain != NULL && strstr(plain, needle) != NULL)
		g_error("did not expect '%s' in:\n%s", needle, haystack);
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

static gint64
add_series(Fixture *fx)
{
	AxisMetaTitleAnswer answer;
	AxisTvSpec spec;
	g_autoptr(GError) error = NULL;
	gint64 id = 0;

	memset(&answer, 0, sizeof(answer));
	g_assert_true(axis_meta_lookup(fx->meta, "fixture", AXIS_META_KIND_SERIES, "202", 5000, &answer, &error));
	g_assert_nonnull(answer.title);
	memset(&spec, 0, sizeof(spec));
	spec.title_id = answer.title->id;
	spec.root_id = fx->root_id;
	spec.monitor = AXIS_TV_MONITOR_ALL;
	spec.user = "root";
	g_assert_true(axis_tv_add(fx->tv, &spec, &id, &error));
	g_assert_no_error(error);
	axis_meta_title_answer_clear(&answer);
	return id;
}

static gint64
episode_id(
	Fixture *fx,
	gint64   series,
	gint     season,
	gint     number
){
	return qi(fx, "SELECT id FROM series_episode WHERE series_id = %" G_GINT64_FORMAT " AND season_number = %d"
		" AND number = %d", series, season, number);
}

static void
switch_on(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_youtube_set_enabled(fx->youtube, TRUE, "root", NULL, &error));
	g_assert_no_error(error);
}

/* How many times the stand-in ran ("--" before each address). */
static guint
standin_runs(Fixture *fx)
{
	g_autofree gchar *text = NULL;
	g_auto(GStrv) lines = NULL;
	guint n = 0;
	guint i;

	if (!g_file_get_contents(fx->log, &text, NULL, NULL))
		return 0;
	lines = g_strsplit(text, "\n", -1);
	for (i = 0; lines[i] != NULL; i++) {
		if (strcmp(lines[i], "--") == 0)
			n++;
	}
	return n;
}

static gchar *
pick_page(
	gint64 series,
	gint64 episode
){
	return g_strdup_printf("/series/%" G_GINT64_FORMAT "/youtube?episode=%" G_GINT64_FORMAT, series, episode);
}

/* Posts @video_id's address to be looked up for @episode; the reply. */
static AxisTestReply
look(
	Fixture     *fx,
	gint64       series,
	gint64       episode,
	const gchar *video_id
){
	g_autofree gchar *page = pick_page(series, episode);
	g_autofree gchar *path = g_strdup_printf("/series/%" G_GINT64_FORMAT "/youtube/look", series);
	g_autofree gchar *address = g_strconcat(WATCH, video_id, NULL);
	g_autofree gchar *escaped = g_uri_escape_string(address, NULL, FALSE);
	g_autofree gchar *form = g_strdup_printf("episode=%" G_GINT64_FORMAT "&address=%s", episode, escaped);

	return post_as(fx, fx->admin, page, path, form);
}

/* Posts @typed, as a person types it, to be looked up for @episode. */
static AxisTestReply
look_typed(
	Fixture     *fx,
	gint64       series,
	gint64       episode,
	const gchar *typed
){
	g_autofree gchar *page = pick_page(series, episode);
	g_autofree gchar *path = g_strdup_printf("/series/%" G_GINT64_FORMAT "/youtube/look", series);
	g_autofree gchar *escaped = g_uri_escape_string(typed, NULL, FALSE);
	g_autofree gchar *form = g_strdup_printf("episode=%" G_GINT64_FORMAT "&address=%s", episode, escaped);

	return post_as(fx, fx->admin, page, path, form);
}

/* The digest a confirmation carries. */
static gchar *
digest_in(const gchar *body)
{
	g_autoptr(GRegex) regex = g_regex_new("name=\"digest\"[^>]*value=\"([0-9a-f]{64})\"", 0, 0, NULL);
	g_autoptr(GMatchInfo) match = NULL;

	if (body == NULL || !g_regex_match(regex, body, 0, &match))
		return NULL;
	return g_match_info_fetch(match, 1);
}

static AxisTestReply
pick(
	Fixture     *fx,
	gint64       series,
	gint64       episode,
	const gchar *video_id,
	const gchar *digest
){
	g_autofree gchar *page = pick_page(series, episode);
	g_autofree gchar *path = g_strdup_printf("/series/%" G_GINT64_FORMAT "/youtube/pick", series);
	g_autofree gchar *form = g_strdup_printf("episode=%" G_GINT64_FORMAT "&video=%s&digest=%s", episode, video_id,
		digest);

	return post_as(fx, fx->admin, page, path, form);
}

/* Looks @video_id up for @episode and confirms what was shown; the pick's
 * reply. */
static AxisTestReply
look_and_pick(
	Fixture     *fx,
	gint64       series,
	gint64       episode,
	const gchar *video_id
){
	AxisTestReply looked = look(fx, series, episode, video_id);
	g_autofree gchar *digest = digest_in(looked.body);

	if (looked.status != 200 || digest == NULL)
		g_error("the look did not show a confirmation (%u):\n%s", looked.status, looked.body);
	axis_test_reply_clear(&looked);
	return pick(fx, series, episode, video_id, digest);
}

static gboolean
wait_video(
	Fixture     *fx,
	const gchar *video_id,
	const gchar *state
){
	g_autofree gchar *sql = g_strdup_printf("SELECT state FROM youtube_video WHERE video_id = '%s'", video_id);

	return axis_test_wait_query(fx->t->db, sql, state, 2 * AXIS_TEST_WAIT_MS);
}

/*
 * The daemon's tracking job, which this fixture does not run (its queue runs
 * the fetches alone): one look at each client it follows.
 */
static void
track(Fixture *fx)
{
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_downloads_run_tracking(fx->downloads, NULL, 0, &error));
	g_assert_no_error(error);
}

/*
 * Waits for the newest download of @video_id to be in @state, after its fetch
 * ended and the downloads layer looked at the client.  A download's state is
 * what a look at the client gives it.  The fetch's end has the downloads layer
 * look at once (tell_downloads()), but that look can come too early: while
 * the release is still being sent (the fetch is queued before the client's
 * identifier is recorded, and a record being sent is left alone), and, for a
 * record left 'sending', before the test made it old enough to be adopted.
 * The daemon's tracking job looks again later; here track() does, once the
 * fetch has ended and the caller's send has returned, and one look is enough.
 */
static gboolean
wait_download(
	Fixture     *fx,
	const gchar *video_id,
	const gchar *state
){
	g_autofree gchar *ended = g_strdup_printf("SELECT state IN ('fetched', 'failed', 'cancelled') FROM youtube_video"
		" WHERE video_id = '%s'", video_id);
	g_autofree gchar *sql = g_strdup_printf("SELECT state FROM download WHERE left(client_ref, 11) = '%s' AND protocol = 'youtube'"
		" ORDER BY id DESC LIMIT 1", video_id);

	if (!axis_test_wait_query(fx->t->db, ended, "t", 2 * AXIS_TEST_WAIT_MS))
		return FALSE;
	track(fx);
	return axis_test_wait_query(fx->t->db, sql, state, 2 * AXIS_TEST_WAIT_MS);
}

static AxisAcquireFollowReport
follow(Fixture *fx)
{
	AxisAcquireFollowReport report;
	g_autoptr(GError) error = NULL;

	if (!axis_tv_run_follow(fx->tv, &report, &error))
		g_error("the follow-up failed: %s", error->message);
	return report;
}

/* Runs the newest import of the series' downloads; its state afterwards. */
static gchar *
run_import(Fixture *fx)
{
	AxisImportReport report;
	g_autoptr(GError) error = NULL;
	gint64 import_id = qi(fx, "SELECT coalesce(max(id), 0) FROM import WHERE module = 'tv'");

	g_assert_cmpint(import_id, >, 0);
	if (!axis_import_run(fx->import, import_id, NULL, &report, &error))
		g_error("the import failed: %s", error->message);
	return axis_test_db_queryf(fx->t->db, "SELECT state FROM import WHERE id = %" G_GINT64_FORMAT, import_id);
}

/* The names in the folder yt-dlp works in, in the series' library folder
 * (0 when it is not there). */
static guint
staging_entries(
	Fixture     *fx,
	const gchar *inner
){
	g_autofree gchar *path = g_build_filename(fx->shows, AXIS_YOUTUBE_STAGING_DIR, inner, NULL);
	GDir *dir = g_dir_open(path, 0, NULL);
	guint n = 0;

	if (dir == NULL)
		return 0;
	while (g_dir_read_name(dir) != NULL)
		n++;
	g_dir_close(dir);
	return n;
}

/* A person's Remove on the Downloads page (its form, as posted). */
static AxisTestReply
remove_on_page(
	Fixture *fx,
	gint64   download
){
	g_autofree gchar *path = g_strdup_printf("/downloads/remove/%" G_GINT64_FORMAT, download);

	return post_as(fx, fx->admin, path, path, "confirm=yes");
}

/* ── The tests ──────────────────────────────────────────────────── */

/* Spec (youtube): Picked for an episode and imported under the series'
 * numbering; Nothing is fetched before a person confirms. */
static void
test_pick_to_import(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *page = pick_page(series, episode);
	g_autofree gchar *series_page = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=1", series);
	g_autofree gchar *digest = NULL;
	g_autofree gchar *location = NULL;
	g_autofree gchar *file = NULL;
	g_autofree gchar *rel = NULL;
	g_autofree gchar *why = NULL;
	g_autofree gchar *staged = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *history = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	switch_on(fx);
	/* The episode's row offers it to an administrator, not to anyone else. */
	reply = get_as(fx, fx->admin, series_page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Pick a YouTube video for S01E02");
	assert_contains(reply.body, page);
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->viewer, series_page);
	assert_lacks(reply.body, "Pick a YouTube video");
	axis_test_reply_clear(&reply);

	/* The page: the episode, and the box. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "A YouTube video for S01E02: Harbour Lights (2024)");
	assert_contains(reply.body, "Low Tide");
	assert_contains(reply.body, "2024-03-08");
	assert_contains(reply.body, "/youtube/look");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(standin_runs(fx), ==, 0);

	/* The look: the video beside the episode, and nothing downloaded. */
	reply = look(fx, series, episode, "lowtide0001");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Low Tide, the Whole Episode");
	assert_contains(reply.body, "Harbour Lights Studio");
	assert_contains(reply.body, "2024-03-08");
	assert_contains(reply.body, "21 min 00 s");
	assert_contains(reply.body, "lowtide0001");
	assert_contains(reply.body, "Download it for S01E02");
	digest = digest_in(reply.body);
	g_assert_nonnull(digest);
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(standin_runs(fx), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_YOUTUBE_FETCH_KIND "'"), ==, 0);

	/* Confirmed: a grab by hand bound to the episode, sent to the built-in
	 * client, and the page goes back to the episode's row. */
	reply = pick(fx, series, episode, "lowtide0001", digest);
	if (reply.status != 303)
		g_error("the pick was not taken (%u):\n%s", reply.status, reply.body);
	location = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=1&done=youtube#episode-%" G_GINT64_FORMAT, series,
		episode);
	g_assert_cmpstr(axis_test_reply_header(&reply, "Location"), ==, location);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab WHERE protocol = 'youtube' AND set_aside = 'hand' AND bound"
		" AND manual AND grabbed_by = 'root' AND closed_at IS NULL AND release_name ="
		" 'Harbour Lights S01E02 1080p WEB-DL-YouTube [lowtide0001]' AND quality = 'webdl_1080p'"), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab_episode ge JOIN series_grab g ON g.id = ge.grab_id"
		" WHERE ge.open AND ge.episode_id = %" G_GINT64_FORMAT, episode), ==, 1);
	why = axis_test_db_query(fx->t->db, "SELECT why FROM series_grab");
	g_assert_nonnull(strstr(why, "Picked by root from YouTube for S01E02"));
	g_assert_nonnull(strstr(why, "lowtide0001"));
	g_assert_nonnull(strstr(why, "Harbour Lights Studio"));
	g_assert_nonnull(strstr(why, "Low Tide, the Whole Episode"));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM youtube_video WHERE video_id = 'lowtide0001' AND target = 'episode'"
		" AND target_label = 'Harbour Lights (2024) S01E02' AND root_id = %" G_GINT64_FORMAT, fx->root_id), ==, 1);

	/* Fetched into the series' library folder, and left there for the
	 * import: the download completes, it is not imported by itself. */
	g_assert_true(wait_video(fx, "lowtide0001", "fetched"));
	/* The fetch's end has the downloads layer look at the client at once
	 * (a look after the fetch ended, before wait_download()'s own). */
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT c.last_checked_at >= y.finished_at FROM download d JOIN"
		" download_client c ON c.id = d.client_id, youtube_video y WHERE d.protocol = 'youtube' AND y.video_id ="
		" 'lowtide0001'", "t", 2 * AXIS_TEST_WAIT_MS));
	g_assert_true(wait_download(fx, "lowtide0001", "completed"));
	staged = axis_test_db_query(fx->t->db, "SELECT rel_path FROM download WHERE protocol = 'youtube'");
	g_assert_true(g_str_has_prefix(staged, "series/" AXIS_YOUTUBE_STAGING_DIR "/lowtide0001-"));
	{
		g_autofree gchar *recorded = axis_test_db_query(fx->t->db, "SELECT rel_path FROM youtube_video");

		g_assert_cmpstr(staged, ==, recorded);
	}
	{
		g_autofree gchar *name = g_path_get_basename(staged);

		g_assert_cmpuint(staging_entries(fx, name), ==, 1);
		/* A start, or another fetch into the library folder, leaves it while
		 * its download waits for its import. */
		axis_youtube_recover(fx->youtube);
		g_assert_cmpuint(staging_entries(fx, name), ==, 1);
	}
	/* The series' history says who picked which video, and when. */
	history = axis_test_db_query(fx->t->db, "SELECT string_agg(kind || ': ' || text, E'\\n' ORDER BY id) FROM"
		" series_event");
	if (strstr(history, "grabbed: Grabbed by hand Harbour Lights S01E02 1080p WEB-DL-YouTube [lowtide0001] (WEB-DL"
	        " 1080p, ") == NULL || strstr(history, ", from YouTube) and sent it to YouTube (yt-dlp). Picked by root from"
	        " YouTube for S01E02: the video lowtide0001, \"Low Tide, the Whole Episode\" from the channel Harbour Lights"
	        " Studio, 21 min 00 s, uploaded 2024-03-08.") == NULL)
		g_error("the history does not say who picked which video:\n%s", history);

	/* The follow-up and the series' import, as for any grab. */
	follow(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import WHERE module = 'tv'"), ==, 1);
	state = run_import(fx);
	g_assert_cmpstr(state, ==, "imported");
	rel = axis_test_db_queryf(fx->t->db, "SELECT lf.rel_path FROM series_file sf JOIN library_file lf ON lf.id ="
		" sf.file_id JOIN series_file_episode sfe ON sfe.file_id = sf.file_id WHERE sfe.episode_id = %" G_GINT64_FORMAT,
		episode);
	g_assert_cmpstr(rel, ==, SERIES_FOLDER "/Season 01/Harbour Lights (2024) - S01E02 - Low Tide [WEB-DL 1080p][AAC"
		" 2.0][x264]-YouTube.mkv");
	file = g_build_filename(fx->shows, rel, NULL);
	g_assert_true(g_file_test(file, G_FILE_TEST_IS_REGULAR));
	/* Moved: nothing of it is left in the folder yt-dlp worked in. */
	{
		g_autofree gchar *name = g_path_get_basename(staged);

		g_assert_cmpuint(staging_entries(fx, name), ==, 0);
	}
	/* A hand link: by who picked it, kept by hand. */
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_file WHERE hand_how = 'forced' AND hand_by = 'root' AND kept"
		" AND hand_at IS NOT NULL AND release_name = 'Harbour Lights S01E02 1080p WEB-DL-YouTube [lowtide0001]'"), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab WHERE closed_at IS NULL"), ==, 0);
	g_assert_true(wait_download(fx, "lowtide0001", "imported"));
	/* The episode's row says where its file came from, and offers no pick. */
	reply = get_as(fx, fx->admin, series_page);
	assert_contains(reply.body, "Its file came from a YouTube video a person picked for it.");
	assert_lacks(reply.body, "Pick a YouTube video for S01E02");
	axis_test_reply_clear(&reply);

	/* The folder yt-dlp left the file in goes at the next start. */
	axis_youtube_recover(fx->youtube);
	{
		g_autofree gchar *folder = g_build_filename(fx->shows, staged + strlen("series/"), NULL);

		g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	}
	/* One video, one place: not again, for another episode or the YouTube
	 * library. */
	reply = look(fx, series, episode_id(fx, series, 1, 3), "lowtide0001");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This video is the file of Harbour Lights (2024) S01E02 already");
	assert_lacks(reply.body, "Download it for");
	axis_test_reply_clear(&reply);
	g_assert_false(axis_youtube_download(fx->youtube, "lowtide0001", fx->youtube_root, "root", NULL, &error));
	g_assert_error(error, AXIS_YOUTUBE_ERROR, AXIS_YOUTUBE_ERROR_EXISTS);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_YOUTUBE_FETCH_KIND "'"), ==, 1);
}

/* Spec (youtube): Offered only while YouTube can run. */
static void
test_switched_off(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *page = pick_page(series, episode);
	g_autofree gchar *series_page = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=1", series);
	AxisTestReply reply;

	/* No offer on the series' page while YouTube is switched off. */
	reply = get_as(fx, fx->admin, series_page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_lacks(reply.body, "Pick a YouTube video");
	axis_test_reply_clear(&reply);
	/* Its page says why, and offers no box. */
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "YouTube is switched off.");
	assert_lacks(reply.body, "/youtube/look");
	axis_test_reply_clear(&reply);
	/* A look posted all the same asks nothing of YouTube. */
	reply = look(fx, series, episode, "lowtide0001");
	assert_contains(reply.body, "YouTube is switched off.");
	assert_lacks(reply.body, "Download it for");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(standin_runs(fx), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM youtube_video"), ==, 0);
	/* And a pick posted with a made-up digest fetches nothing. */
	reply = pick(fx, series, episode, "lowtide0001", "0000000000000000000000000000000000000000000000000000000000000000");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "Nothing was downloaded.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab"), ==, 0);
	/* Not for anyone but an administrator. */
	reply = get_as(fx, fx->viewer, page);
	g_assert_cmpuint(reply.status, ==, 403);
	axis_test_reply_clear(&reply);
}

/* An address that is not one video's is the look's refusal: the box stays.
 * And with the YouTube module switched off, nothing is offered or asked. */
static void
test_bad_address_and_module_off(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *page = pick_page(series, episode);
	g_autofree gchar *path = g_strdup_printf("/series/%" G_GINT64_FORMAT "/youtube/look", series);
	g_autofree gchar *form = g_strdup_printf("episode=%" G_GINT64_FORMAT "&address=%s", episode,
		"https%3A%2F%2Fwww.youtube.com%2Fplaylist%3Flist%3DPLmadeup0000000000000000000000001");
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	switch_on(fx);
	reply = post_as(fx, fx->admin, page, path, form);
	g_assert_cmpuint(reply.status, ==, 400);
	assert_contains(reply.body, "one video at a time");
	assert_contains(reply.body, "/youtube/look");
	assert_lacks(reply.body, "Download it for");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(standin_runs(fx), ==, 0);

	g_assert_true(axis_module_registry_set_enabled(fx->registry, AXIS_YOUTUBE_MODULE_ID, FALSE, &error));
	g_assert_no_error(error);
	reply = get_as(fx, fx->admin, page);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "The YouTube module is switched off");
	axis_test_reply_clear(&reply);
	reply = get_as(fx, fx->admin, "/series");
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *series_page = g_strdup_printf("/series/%" G_GINT64_FORMAT "?season=1", series);

		reply = get_as(fx, fx->admin, series_page);
		assert_lacks(reply.body, "Pick a YouTube video");
		axis_test_reply_clear(&reply);
	}
	g_assert_cmpuint(standin_runs(fx), ==, 0);
	/* Posted all the same, a look and a pick ask nothing and change nothing. */
	reply = look(fx, series, episode, "lowtide0001");
	assert_contains(reply.body, "The YouTube module is switched off");
	assert_lacks(reply.body, "Download it for");
	axis_test_reply_clear(&reply);
	reply = pick(fx, series, episode, "lowtide0001",
		"0000000000000000000000000000000000000000000000000000000000000000");
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "The YouTube module is switched off");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(standin_runs(fx), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM youtube_video"), ==, 0);
}

/* Spec (youtube): An episode that has a file. */
static void
test_episode_with_file(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *page = pick_page(series, episode);
	g_autofree gchar *sql = NULL;
	AxisTestReply reply;

	switch_on(fx);
	/* A file of it in the index, linked to it. */
	sql = g_strdup_printf("WITH lf AS (INSERT INTO library_file (root_id, volume_id, rel_path, kind, size, mtime_sec,"
		" mtime_nsec, ctime_sec, ctime_nsec, inode, nlink, pinned, pinned_links, pinned_downloads, first_seen_generation,"
		" last_seen_generation, changed_generation) VALUES (%" G_GINT64_FORMAT ", %" G_GINT64_FORMAT ", '"
		SERIES_FOLDER "/Season 01/Harbour Lights (2024) - S01E02.mkv', 'video', 700000000, 1, 0, 1, 0, 7000002, 1,"
		" false, false, false, 1, 1, 1) RETURNING id),"
		" sf AS (INSERT INTO series_file (file_id, series_id, quality, release_name) SELECT lf.id, %" G_GINT64_FORMAT
		", 'webdl_1080p', 'Harbour.Lights.S01E02.1080p.WEB-DL-GRP' FROM lf RETURNING file_id)"
		" INSERT INTO series_file_episode (file_id, episode_id) SELECT file_id, %" G_GINT64_FORMAT " FROM sf",
		fx->root_id, fx->volume_id, series, episode);
	axis_test_db_exec(fx->t->db, sql);
	reply = get_as(fx, fx->admin, page);
	assert_contains(reply.body, "S01E02 has a file in the library already");
	assert_contains(reply.body, "Axis never replaces an episode's file by itself");
	assert_lacks(reply.body, "/youtube/look");
	axis_test_reply_clear(&reply);
	reply = look(fx, series, episode, "lowtide0001");
	assert_contains(reply.body, "S01E02 has a file in the library already");
	axis_test_reply_clear(&reply);
	g_assert_cmpuint(standin_runs(fx), ==, 0);
}

/* Spec (youtube): What the confirmation showed has changed. */
static void
test_changed_digest(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *digest = NULL;
	AxisTestReply reply;

	switch_on(fx);
	/* The video's id alone, as a person may type it, is its address. */
	reply = look_typed(fx, series, episode, " lowtide0001 ");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "Low Tide, the Whole Episode");
	digest = digest_in(reply.body);
	g_assert_nonnull(digest);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *arguments = NULL;

		g_assert_true(g_file_get_contents(fx->log, &arguments, NULL, NULL));
		g_assert_nonnull(strstr(arguments, "\n--\nhttps://www.youtube.com/watch?v=lowtide0001\n---\n"));
	}
	/* Confirmed for another episode than the one shown. */
	reply = pick(fx, series, episode_id(fx, series, 1, 3), "lowtide0001", digest);
	g_assert_cmpuint(reply.status, ==, 409);
	assert_contains(reply.body, "What this page showed has changed");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM youtube_video WHERE state = 'listed'"), ==, 1);
}

/* Spec (tv): A pick in flight is not grabbed from the indexers.  And the
 * same episode is not picked twice. */
static void
test_in_flight(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *origin = axis_test_prowlarr_base(fx->prowlarr);
	g_autofree gchar *releases = NULL;
	g_autoptr(GError) error = NULL;
	AxisAcquireSearchReport report;
	AxisTestReply reply;

	switch_on(fx);
	/* The fetch waits its turn: nothing takes the job. */
	stop_queue(fx);
	reply = look_and_pick(fx, series, episode, "lowtide0001");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM youtube_video WHERE state = 'wanted'"), ==, 1);

	/* An indexer has a release of it: an automatic search does not look,
	 * and a person's search finds it and grabs nothing. */
	releases = g_strdup_printf("[{\"guid\":\"https://indexer.example/1\",\"title\":\"Harbour.Lights.S01E02.1080p.WEB-DL"
		".H.264-FIXTURE\",\"size\":2000000000,\"indexerId\":3,\"indexer\":\"NewsOwl\",\"publishDate\":"
		"\"2026-11-13T10:00:00Z\",\"downloadUrl\":\"%s/3/download?apikey=%s&link=L1&file=hearth-nzb\",\"magnetUrl\":null,"
		"\"protocol\":\"usenet\",\"tvdbId\":360002,\"seeders\":null,\"leechers\":null,\"categories\":[{\"id\":5040}]}]",
		origin, KEY);
	axis_test_prowlarr_set_search(fx->prowlarr, NULL, releases);
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, episode, "scheduled", NULL, NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_false(report.searched);
	g_assert_cmpstr(report.skipped, ==, "a grab of it is in flight");
	g_assert_true(axis_tv_run_search(fx->tv, series, AXIS_TV_SCOPE_EPISODE, episode, "manual", "root", NULL, &report,
		&error));
	g_assert_no_error(error);
	g_assert_cmpint(report.grab_id, ==, 0);
	g_assert_cmpuint(axis_test_download_fake_count(fx->fake, "add", NULL), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab"), ==, 1);

	/* Picked again: refused, the episode being downloaded already. */
	reply = look(fx, series, episode, "othervid001");
	assert_contains(reply.body, "S01E02 is being downloaded already (Harbour Lights S01E02 1080p WEB-DL-YouTube"
		" [lowtide0001])");
	axis_test_reply_clear(&reply);
	/* And the video, for another episode: being downloaded already. */
	reply = look(fx, series, episode_id(fx, series, 1, 3), "lowtide0001");
	assert_contains(reply.body, "This video is being downloaded already, for Harbour Lights (2024) S01E02.");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab"), ==, 1);
}

/* Spec (youtube): A failed fetch for an episode. */
static void
test_failed_fetch(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *history = NULL;
	AxisTestReply reply;

	switch_on(fx);
	reply = look_and_pick(fx, series, episode, "failvideo01");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(wait_video(fx, "failvideo01", "failed"));
	g_assert_true(wait_download(fx, "failvideo01", "failed"));
	follow(fx);
	/* The grab is closed, the video goes on no blocklist, no search
	 * follows, and the episode is free for another pick. */
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab WHERE closed_at IS NOT NULL AND close_reason = 'failed'"),
		==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_blocklist"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM job WHERE kind = '" AXIS_TV_SEARCH_KIND "'"), ==, 0);
	history = axis_test_db_query(fx->t->db, "SELECT string_agg(text, E'\\n' ORDER BY id) FROM series_event");
	g_assert_nonnull(strstr(history, "No search follows the failed download of Harbour Lights S01E02 1080p"
		" WEB-DL-YouTube [failvideo01]: the YouTube video was picked by hand"));
	g_assert_null(strstr(history, "blocklist now"));
	g_assert_cmpuint(staging_entries(fx, NULL), ==, 0);
	reply = look(fx, series, episode, "lowtide0001");
	assert_contains(reply.body, "Download it for S01E02");
	axis_test_reply_clear(&reply);
}

/* Spec (youtube): One video, one place: a video in the YouTube library is
 * not fetched again for an episode. */
static void
test_in_youtube_library(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autoptr(AxisYoutubeVideo) video = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply reply;

	switch_on(fx);
	g_assert_true(axis_youtube_look(fx->youtube, WATCH "lowtide0001", "root", &video, &error));
	g_assert_no_error(error);
	g_assert_true(axis_youtube_download(fx->youtube, "lowtide0001", fx->youtube_root, "root", NULL, &error));
	g_assert_no_error(error);
	g_assert_true(wait_video(fx, "lowtide0001", "fetched"));
	g_assert_true(wait_download(fx, "lowtide0001", "imported"));
	reply = look(fx, series, episode, "lowtide0001");
	g_assert_cmpuint(reply.status, ==, 200);
	assert_contains(reply.body, "This video is in the library already");
	assert_lacks(reply.body, "Download it for");
	axis_test_reply_clear(&reply);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab"), ==, 0);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM youtube_video WHERE target = 'library'"), ==, 1);
}

/* A video fetched for an episode whose download is removed with its data
 * before its import: the folder it was left in goes, its grab is closed,
 * and the video can be picked again. */
static void
test_removed_before_import(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *staged = NULL;
	g_autofree gchar *name = NULL;
	AxisTestReply reply;
	gint64 download;

	switch_on(fx);
	reply = look_and_pick(fx, series, episode, "lowtide0001");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(wait_download(fx, "lowtide0001", "completed"));
	staged = axis_test_db_query(fx->t->db, "SELECT rel_path FROM youtube_video");
	name = g_path_get_basename(staged);
	g_assert_cmpuint(staging_entries(fx, name), ==, 1);
	/* Waiting for its import, the video has its place. */
	reply = look(fx, series, episode_id(fx, series, 1, 3), "lowtide0001");
	assert_contains(reply.body, "This video was downloaded for Harbour Lights (2024) S01E02 and waits for its import");
	axis_test_reply_clear(&reply);

	/* A person's Remove on the Downloads page, which has no box for the
	 * files: it takes the folder all the same. */
	download = qi(fx, "SELECT id FROM download WHERE protocol = 'youtube'");
	reply = remove_on_page(fx, download);
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	{
		g_autofree gchar *folder = g_build_filename(fx->shows, AXIS_YOUTUBE_STAGING_DIR, name, NULL);

		g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	}
	follow(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab WHERE close_reason = 'removed'"), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM import"), ==, 0);
	reply = look(fx, series, episode_id(fx, series, 1, 3), "lowtide0001");
	assert_contains(reply.body, "Download it for S01E03");
	axis_test_reply_clear(&reply);
}

/* A failed fetch's download removed with its data (by the follow-up) after
 * the video was picked again, and fetched, for another episode: the second
 * fetch and its folder are not touched. */
static void
test_old_removal_spares_new_fetch(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 first = episode_id(fx, series, 1, 2);
	gint64 second = episode_id(fx, series, 1, 3);
	g_autofree gchar *ok = g_strconcat(fx->log, ".ok", NULL);
	g_autofree gchar *staged = NULL;
	g_autofree gchar *folder = NULL;
	AxisTestReply reply;

	switch_on(fx);
	reply = look_and_pick(fx, series, first, "flakyvideo1");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(wait_video(fx, "flakyvideo1", "failed"));
	g_assert_true(wait_download(fx, "flakyvideo1", "failed"));
	/* Before the follow-up has seen the failure, the video is picked again,
	 * and the fetch works now. */
	g_assert_true(g_file_set_contents(ok, "ok\n", -1, NULL));
	reply = look_and_pick(fx, series, second, "flakyvideo1");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(wait_video(fx, "flakyvideo1", "fetched"));
	/* (As wait_download() does: the fetch's own look may come too early.) */
	track(fx);
	g_assert_true(axis_test_wait_query(fx->t->db, "SELECT count(*) FROM download WHERE protocol = 'youtube' AND state ="
		" 'completed'", "1", 2 * AXIS_TEST_WAIT_MS));
	staged = axis_test_db_query(fx->t->db, "SELECT rel_path FROM youtube_video");
	{
		g_autofree gchar *name = g_path_get_basename(staged);

		folder = g_build_filename(fx->shows, AXIS_YOUTUBE_STAGING_DIR, name, NULL);
	}
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));

	/* The follow-up removes the first download, with its data. */
	follow(fx);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab WHERE close_reason = 'failed'"), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download WHERE protocol = 'youtube' AND state = 'removed'"), ==, 1);
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	g_assert_true(wait_video(fx, "flakyvideo1", "fetched"));
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download WHERE protocol = 'youtube' AND state = 'completed'"), ==, 1);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM series_grab WHERE closed_at IS NULL"), ==, 1);
}

/* A download left 'sending' (the daemon stopped after the client took the
 * fetch) is adopted by tracking, though an episode's release is sent under
 * its grab's name.  Adopted by the look of wait_download(), after the record
 * is made old enough: the fetch's own look may come before that, and leave
 * it (too young to be judged). */
static void
test_sending_is_adopted(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *ref = NULL;
	AxisTestReply reply;

	switch_on(fx);
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_AFTER_SEND);
	reply = look_and_pick(fx, series, episode, "lowtide0001");
	axis_test_reply_clear(&reply);
	axis_downloads_set_fault(fx->downloads, AXIS_DOWNLOAD_FAULT_NONE);
	g_assert_cmpint(qi(fx, "SELECT count(*) FROM download WHERE protocol = 'youtube' AND state = 'sending'"), ==, 1);
	axis_test_db_exec(fx->t->db, "UPDATE download SET created_at = now() - interval '1 hour' WHERE state = 'sending'");
	g_assert_true(wait_video(fx, "lowtide0001", "fetched"));
	g_assert_true(wait_download(fx, "lowtide0001", "completed"));
	ref = axis_test_db_query(fx->t->db, "SELECT client_ref FROM download WHERE protocol = 'youtube'");
	g_assert_true(g_str_has_prefix(ref, "lowtide0001-"));
}

/* An import dismissed after its video was fetched: the download is left (as
 * any client's is), the video stays refused with that said, and a person's
 * Remove on the Downloads page takes the folder and frees the video. */
static void
test_dismissed_import_left_until_removed(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *staged = NULL;
	g_autofree gchar *folder = NULL;
	AxisTestReply reply;

	switch_on(fx);
	reply = look_and_pick(fx, series, episode, "lowtide0001");
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_true(wait_download(fx, "lowtide0001", "completed"));
	follow(fx);
	staged = axis_test_db_query(fx->t->db, "SELECT rel_path FROM youtube_video");
	{
		g_autofree gchar *name = g_path_get_basename(staged);

		folder = g_build_filename(fx->shows, AXIS_YOUTUBE_STAGING_DIR, name, NULL);
	}
	/* What a person's Dismiss does (the series' dismissed()). */
	axis_test_db_exec(fx->t->db, "UPDATE import SET state = 'dismissed', finished_at = now() WHERE module = 'tv'");
	axis_test_db_exec(fx->t->db, "UPDATE series_grab SET closed_at = now(), close_reason = 'dismissed'");
	axis_youtube_recover(fx->youtube);
	g_assert_true(g_file_test(folder, G_FILE_TEST_IS_DIR));
	reply = look(fx, series, episode_id(fx, series, 1, 3), "lowtide0001");
	assert_contains(reply.body, "also when its import was dismissed");
	axis_test_reply_clear(&reply);

	reply = remove_on_page(fx, qi(fx, "SELECT id FROM download WHERE protocol = 'youtube'"));
	g_assert_cmpuint(reply.status, ==, 303);
	axis_test_reply_clear(&reply);
	g_assert_false(g_file_test(folder, G_FILE_TEST_EXISTS));
	reply = look(fx, series, episode_id(fx, series, 1, 3), "lowtide0001");
	assert_contains(reply.body, "Download it for S01E03");
	axis_test_reply_clear(&reply);
}

/* A video that runs further from the episode's runtime than an import
 * allows: the confirmation says the import will stop and ask. */
static void
test_length_note(Fixture *fx, gconstpointer data)
{
	gint64 series = add_series(fx);
	gint64 episode = episode_id(fx, series, 1, 2);
	g_autofree gchar *sql = g_strdup_printf("UPDATE series_episode SET runtime_minutes = 60 WHERE id = %" G_GINT64_FORMAT,
		episode);
	AxisTestReply reply;

	switch_on(fx);
	axis_test_db_exec(fx->t->db, sql);
	reply = look(fx, series, episode, "lowtide0001");
	assert_contains(reply.body, "The video runs 21 min 00 s, and S01E02 is listed at 60 minutes");
	assert_contains(reply.body, "Its import will stop and ask you to confirm it with Import anyway.");
	assert_contains(reply.body, "Download it for S01E02");
	axis_test_reply_clear(&reply);
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);
	axis_test_sandbox_enforce();

#define ADD(path, func) AXIS_TEST_ADD_DB_CASE("/web-tv-youtube/" path, Fixture, NULL, func)
	ADD("pick-to-import", test_pick_to_import);
	ADD("switched-off", test_switched_off);
	ADD("bad-address-and-module-off", test_bad_address_and_module_off);
	ADD("episode-with-file", test_episode_with_file);
	ADD("changed-digest", test_changed_digest);
	ADD("in-flight", test_in_flight);
	ADD("failed-fetch", test_failed_fetch);
	ADD("in-youtube-library", test_in_youtube_library);
	ADD("removed-before-import", test_removed_before_import);
	ADD("old-removal-spares-new-fetch", test_old_removal_spares_new_fetch);
	ADD("sending-is-adopted", test_sending_is_adopted);
	ADD("dismissed-import-left-until-removed", test_dismissed_import_left_until_removed);
	ADD("length-note", test_length_note);
#undef ADD
	return g_test_run();
}
