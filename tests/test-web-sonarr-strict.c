/*
 * test-web-sonarr-strict.c - migrating from Sonarr without a TheTVDB key:
 * the strict check that brings a series under TMDb's numbering only when
 * every episode that matters agrees, with the real shell on an ephemeral
 * loopback port, a stand-in Sonarr, a stand-in details provider (in TMDb's
 * place), a stand-in TheTVDB that has no key and so is never asked, a real
 * database, the TV module, and a real library folder for series with its
 * index
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * Every title here is made up.  What is proved
 * (openspec/changes/migrate-without-tvdb-key, the spec arr-migration):
 *   reading/no-key       without a key Sonarr is read, TheTVDB is asked
 *                        nothing, and each series' own episodes come from the
 *                        details provider; the preview says which numbering
 *                        and why, brings the two series that agree, and skips
 *                        each other one with the episode at fault: a date a
 *                        day apart on a file, a special with a file, a double
 *                        episode in one file that TMDb splits, an episode
 *                        with a file that neither side dates and one dated on
 *                        one side only, a monitored episode TMDb lacks, an
 *                        aired episode of TMDb's that Sonarr does not list in
 *                        a monitored season, a place Sonarr lists twice, and
 *                        a season of TMDb's that was not read (not looked up
 *                        yet).  An episode Sonarr neither monitors nor has a
 *                        file for, and an announced one neither side dates,
 *                        do not stop a series; a future episode of TMDb's
 *                        that Sonarr does not list neither.  Nothing changes
 *                        in the library.
 *   run/brings           a run brings the two under TMDb's numbering: their
 *                        files linked by Sonarr's places, a double episode's
 *                        on both, monitoring copied, held, the episode whose
 *                        file Axis does not see held apart; the anime one
 *                        marked so with no absolute numbers compared; nothing
 *                        searched; nothing on disk changed; nothing of a
 *                        skipped series made
 *   run/checked-again    the run makes the check again in each series'
 *                        transaction: a series whose episodes stopped
 *                        agreeing after the preview is not brought, and the
 *                        run says which episode
 *   run/second           a later run links a file that became visible, by
 *                        Sonarr's place in TMDb's numbering, and ends its
 *                        episode's hold
 *   preview/numbering    a confirmation is of the numbering of the moment: a
 *                        key set after the page was made refuses the run,
 *                        and with the key a series read without it is to be
 *                        read again
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <glib.h>
#include <glib/gstdio.h>
#include <htmx-glib.h>
#include <libsoup/soup.h>
#include <string.h>

#include "arr/axis-arr.h"
#include "arr/axis-arr-private.h"
#include "axis-test-case.h"
#include "axis-test-db.h"
#include "axis-test-download.h"
#include "axis-test-jobs.h"
#include "axis-test-library.h"
#include "axis-test-meta-fixture.h"
#include "axis-test-plex.h"
#include "axis-test-sonarr.h"
#include "axis-test-tvdb.h"
#include "axis-test-web.h"
#include "core/axis-data-dir.h"
#include "core/axis-module-state.h"
#include "download/axis-download.h"
#include "indexer/axis-indexer.h"
#include "indexer/axis-indexer-prowlarr.h"
#include "jobs/axis-job-queue.h"
#include "jobs/axis-job-registry.h"
#include "meta/axis-meta.h"
#include "meta/axis-meta-tvdb.h"
#include "modules/tv/axis-tv.h"
#include "quality/axis-quality-store.h"
#include "web/axis-session-store.h"
#include "web/axis-web.h"
#include "web/axis-web-arr.h"
#include "web/axis-web-auth.h"
#include "web/axis-web-meta.h"
#include "web/axis-web-quality.h"
#include "web/axis-web-settings.h"

/* Made up: no Sonarr has this key. */
#define KEY "sonarr-key-5e1b7d3f9a2c4086"

typedef struct
{
	AxisTestLibrary     *t;
	gchar               *disk;
	gchar               *shows_dir;
	gint64               volume_id;
	gint64               root_id;
	AxisDataDir         *data;
	AxisSettings        *settings;
	AxisWebSettings     *web_settings;
	AxisTestMetaFixture *fa;
	AxisTestTvdb        *tvdb;
	AxisMeta            *meta;
	AxisWebMeta         *meta_ui;
	AxisWebQuality      *quality_ui;
	AxisIndexers        *indexers;
	AxisDownloads       *downloads;
	AxisQualityStore    *quality;
	AxisTv              *tv;
	AxisTestSonarr      *sonarr;
	AxisArr             *arr;
	AxisWebArr          *ui;
	AxisJobQueue        *queue;
	AxisModuleRegistry  *registry;
	HtmxServer          *server;
	AxisWebAuth         *auth;
	AxisWeb             *web;
	SoupSession         *session;
	guint16              port;
	gchar               *admin;
	gchar               *viewer;
	gchar               *profile;	/* the name of one of Axis's quality profiles */
} Fixture;

/* ── The stand-in details provider (in TMDb's place) ────────────── */

/*
 * The series it knows, by their TheTVDB identifier, and its own episodes of
 * each: "S:E:DATE" entries, a space between, DATE "-" for none.  @fails: a
 * season it does not answer for (-1: none).  Its episodes of a season are
 * what its full record counts.
 */
typedef struct
{
	gint64       tvdb;
	const gchar *id;
	const gchar *title;
	gint         year;
	const gchar *episodes;
	gint         fails;
} Known;

static const Known known[] = {
	/* Agrees wherever it matters.  S01E05 is dated otherwise, but Sonarr
	 * neither monitors it nor has a file for it; the special too.  S01E06 is
	 * announced, dated by neither.  S01E07 is to come, and Sonarr does not
	 * list it yet. */
	{ 82001, "8401", "Quiet Harbour Lights", 2016, "0:1:2015-12-25 1:1:2016-03-01 1:2:2016-03-08 1:3:2016-03-08"
	  " 1:4:2016-03-15 1:5:2016-03-23 1:6:- 1:7:2099-01-05", -1 },
	/* A date a day apart, on an episode with a file. */
	{ 82002, "8402", "Bramble Point Ferry", 2020, "1:1:2020-01-06 1:2:2020-01-14", -1 },
	/* A special with a file, dated otherwise. */
	{ 82003, "8403", "Lantern Moss", 2018, "0:1:2018-12-25 1:1:2018-02-01", -1 },
	/* Sonarr's double premiere in one file is two episodes a week apart. */
	{ 82004, "8404", "Copperline Tales", 2019, "1:1:2019-05-01 1:2:2019-05-08", -1 },
	/* Neither dates the episode with a file; the next is dated by Sonarr
	 * only. */
	{ 82005, "8405", "Wren Hollow", 2017, "2:1:- 2:2:-", -1 },
	/* No third season, which Sonarr monitors. */
	{ 82006, "8406", "Pebble Drift", 2015, "1:1:2015-01-05 2:1:2016-01-04", -1 },
	/* An aired fifth episode Sonarr does not list, in a monitored season. */
	{ 82007, "8407", "Sable Orchard", 2016, "1:1:2016-02-01 1:2:2016-02-08 1:3:2016-02-15 1:4:2016-02-22"
	  " 1:5:2016-02-29", -1 },
	/* Sonarr lists its second episode twice. */
	{ 82008, "8408", "Tidewater Clocks", 2014, "1:1:2014-06-02 1:2:2014-06-09", -1 },
	/* Its second season's episodes cannot be read. */
	{ 82009, "8409", "Fernway Station", 2013, "1:1:2013-01-07 2:1:2014-01-06", 2 },
	/* Anime that agrees. */
	{ 82010, "8410", "Starling Gate", 2019, "1:1:2019-04-06 1:2:2019-04-13", -1 },
	{ 0, NULL, NULL, 0, NULL, -1 }
};

static const Known *
known_by_id(const gchar *id)
{
	guint i;

	for (i = 0; known[i].id != NULL; i++) {
		if (strcmp(known[i].id, id) == 0)
			return &known[i];
	}
	return NULL;
}

/* The seasons of @k and how many episodes each has (index: the season). */
static void
seasons_of(
	const Known *k,
	guint        counts[8]
){
	g_auto(GStrv) each = g_strsplit(k->episodes, " ", -1);
	guint i;

	memset(counts, 0, 8 * sizeof(guint));
	for (i = 0; each[i] != NULL; i++) {
		gint season = 0;

		if (sscanf(each[i], "%d:", &season) == 1 && season >= 0 && season < 8)
			counts[season]++;
	}
}

static void
json_answer(
	AxisTestPlexAnswer *answer,
	GString            *json
){
	answer->status = 200;
	answer->content_type = g_strdup("application/json");
	answer->body = g_bytes_new(json->str, json->len);
}

static void
provider(
	const AxisTestPlexRequest *request,
	AxisTestPlexAnswer        *answer,
	gpointer                   user_data
){
	g_autoptr(GHashTable) query = request->query != NULL ?
		g_uri_parse_params(request->query, -1, "&", G_URI_PARAMS_NONE, NULL) : NULL;
	g_autoptr(GString) json = g_string_new(NULL);
	guint i;

	if (g_str_has_prefix(request->path, "/find/series")) {
		const gchar *scheme = query != NULL ? g_hash_table_lookup(query, "scheme") : NULL;
		const gchar *value = query != NULL ? g_hash_table_lookup(query, "value") : NULL;

		g_string_append(json, "{\"results\":[");
		for (i = 0; known[i].id != NULL && scheme != NULL && value != NULL; i++) {
			g_autofree gchar *tvdb = g_strdup_printf("%" G_GINT64_FORMAT, known[i].tvdb);

			if (strcmp(scheme, "tvdb") == 0 && strcmp(tvdb, value) == 0)
				g_string_append_printf(json, "{\"id\":\"%s\",\"kind\":\"series\",\"title\":\"%s\",\"year\":%d,"
					"\"ids\":{\"tvdb\":\"%s\"}}", known[i].id, known[i].title, known[i].year, tvdb);
		}
		g_string_append(json, "]}");
		json_answer(answer, json);
		return;
	}
	if (g_str_has_prefix(request->path, "/title/series/")) {
		const gchar *rest = request->path + strlen("/title/series/");
		const gchar *slash = strchr(rest, '/');
		g_autofree gchar *id = slash != NULL ? g_strndup(rest, (gsize)(slash - rest)) : g_strdup(rest);
		const Known *k = known_by_id(id);
		guint counts[8];
		guint64 number = 0;
		gboolean any = FALSE;

		if (k == NULL) {
			answer->status = 404;
			return;
		}
		seasons_of(k, counts);
		if (slash == NULL) {
			g_autofree gchar *tvdb = g_strdup_printf("%" G_GINT64_FORMAT, k->tvdb);

			g_string_append_printf(json, "{\"id\":\"%s\",\"kind\":\"series\",\"title\":\"%s\",\"year\":%d,"
				"\"ids\":{\"tvdb\":\"%s\",\"tmdb\":\"%s\"},\"status\":\"ended\",\"first_air_date\":\"%d-01-01\","
				"\"overview\":\"A series called %s.\",\"seasons\":[", k->id, k->title, k->year, tvdb, k->id, k->year,
				k->title);
			for (i = 0; i < 8; i++) {
				if (counts[i] == 0)
					continue;
				g_string_append_printf(json, "%s{\"number\":%u,\"name\":\"Season %u\",\"episodes\":%u}", any ? "," : "",
					i, i, counts[i]);
				any = TRUE;
			}
			g_string_append(json, "]}");
			json_answer(answer, json);
			return;
		}
		if (!g_str_has_prefix(slash, "/season/") ||
		    !g_ascii_string_to_unsigned(slash + strlen("/season/"), 10, 0, 7, &number, NULL) || counts[number] == 0) {
			answer->status = 404;
			return;
		}
		if ((gint)number == k->fails) {
			answer->status = 500;
			return;
		}
		{
			g_auto(GStrv) each = g_strsplit(k->episodes, " ", -1);

			g_string_append_printf(json, "{\"number\":%u,\"name\":\"Season %u\",\"episodes\":[", (guint)number,
				(guint)number);
			for (i = 0; each[i] != NULL; i++) {
				gint season = 0;
				gint episode = 0;
				gchar date[16] = { 0 };

				if (sscanf(each[i], "%d:%d:%15s", &season, &episode, date) != 3 || season != (gint)number)
					continue;
				g_string_append_printf(json, "%s{\"number\":%d,\"id\":\"e%s%02d%02d\",\"name\":\"Chapter %d\"",
					any ? "," : "", episode, k->id, season, episode, episode);
				if (strcmp(date, "-") != 0)
					g_string_append_printf(json, ",\"air_date\":\"%s\"", date);
				g_string_append_c(json, '}');
				any = TRUE;
			}
			g_string_append(json, "]}");
			json_answer(answer, json);
		}
		return;
	}
	answer->status = 404;
}

/* ── The fixture ────────────────────────────────────────────────── */

static void
write_file(
	Fixture     *fx,
	const gchar *folder,
	const gchar *name,
	const gchar *content
){
	g_autofree gchar *dir = g_build_filename(fx->shows_dir, folder, NULL);

	g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
	axis_test_write_named(dir, name, content);
}

static void
scan(Fixture *fx)
{
	g_autoptr(AxisScanResult) result = axis_test_library_scan(fx->t, fx->root_id);

	while (g_main_context_iteration(NULL, FALSE))
		;
}

static void
fixture_setup(Fixture *fx, gconstpointer data)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	AxisMetaTuning meta_tuning;
	AxisArrTuning tuning;

	memset(fx, 0, sizeof(*fx));
	axis_test_log_init();
	axis_test_log_reset();
	axis_session_store_set_idle_seconds(30 * 24 * 3600);
	fx->t = axis_test_library_new(16);
	if (fx->t == NULL)
		return;
	/* The stand-ins say in the log what they do not know, and a season that
	 * fails is said too. */
	axis_test_log_allow(G_LOG_LEVEL_WARNING, "*");
	axis_test_log_allow(G_LOG_LEVEL_MESSAGE, "*");
	fx->disk = axis_test_library_disk(fx->t, "disk1");
	fx->volume_id = axis_test_library_add_volume(fx->t, fx->disk, "Disk one");
	fx->root_id = axis_test_library_add_root(fx->t, fx->volume_id, fx->disk, "shows", AXIS_MEDIA_TV);
	fx->shows_dir = g_build_filename(fx->disk, "shows", NULL);
	/* What is on the disk, as Axis sees it below its library folder.  The
	 * file Sonarr has for Quiet Harbour Lights' fourth episode is not there
	 * yet (run/second puts it there). */
	write_file(fx, "Quiet Harbour Lights (2016)/Season 1", "Quiet Harbour Lights - S01E01.mkv", "qh101");
	write_file(fx, "Quiet Harbour Lights (2016)/Season 1", "Quiet Harbour Lights - S01E02-E03.mkv", "qh10203");
	write_file(fx, "Starling Gate (2019)/Season 1", "Starling Gate - S01E01.mkv", "sg101");
	write_file(fx, "Bramble Point Ferry (2020)/Season 1", "Bramble Point Ferry - S01E01.mkv", "bp101");
	write_file(fx, "Bramble Point Ferry (2020)/Season 1", "Bramble Point Ferry - S01E02.mkv", "bp102");
	write_file(fx, "Copperline Tales (2019)/Season 1", "Copperline Tales - S01E01-E02.mkv", "ct10102");
	scan(fx);
	path = g_build_filename(fx->t->dir, "data", NULL);
	fx->data = axis_data_dir_open(path, &error);
	g_assert_no_error(error);

	fx->settings = axis_settings_new();
	fx->web_settings = axis_web_settings_new(fx->settings, fx->t->pool);
	fx->meta = axis_meta_new(fx->t->pool, fx->settings, fx->data, &error);
	g_assert_no_error(error);
	fx->fa = axis_test_meta_fixture_new("fixture", 50.0, 10);
	axis_test_plex_set_handler(fx->fa->api, provider, NULL);
	g_assert_true(axis_meta_add_provider(fx->meta, &fx->fa->info, &error));
	/* TheTVDB is there, without a key: it is never asked. */
	fx->tvdb = axis_test_tvdb_new();
	g_assert_true(axis_meta_add_provider(fx->meta, axis_test_tvdb_info(fx->tvdb), &error));
	g_assert_no_error(error);
	memset(&meta_tuning, 0, sizeof(meta_tuning));
	meta_tuning.request_timeout_ms = 3000;
	meta_tuning.background_ms = 8000;
	axis_meta_set_tuning(fx->meta, &meta_tuning);
	fx->indexers = axis_indexers_new(fx->t->pool, fx->settings);
	g_assert_true(axis_indexers_add_kind(fx->indexers, axis_indexer_prowlarr_kind(), &error));
	fx->downloads = axis_downloads_new(fx->t->pool, fx->t->storage, fx->settings);
	g_assert_true(axis_downloads_add_kind(fx->downloads, axis_test_download_kind(AXIS_DOWNLOAD_USENET), &error));
	fx->quality = axis_quality_store_new(fx->t->pool, fx->settings);
	g_assert_no_error(error);

	fx->sonarr = axis_test_sonarr_new(KEY);
	fx->arr = axis_arr_new(fx->t->pool, fx->meta);
	memset(&tuning, 0, sizeof(tuning));
	tuning.request_timeout_ms = 3000;
	tuning.list_timeout_ms = 20000;
	tuning.series_timeout_ms = 20000;
	tuning.lookup_wait_ms = 5000;
	tuning.requests_per_second = 100000;
	tuning.provider = "fixture";
	axis_arr_set_tuning(fx->arr, &tuning);
	fx->ui = axis_web_arr_new(fx->arr);

	fx->tv = axis_tv_new(fx->t->pool, fx->settings, fx->meta, fx->indexers, fx->downloads, fx->t->storage,
		fx->quality);
	axis_arr_set_tv(fx->arr, fx->tv);
	fx->registry = axis_module_registry_new();
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_settings_get_module(), fx->web_settings,
		&error));
	fx->meta_ui = axis_web_meta_new(fx->meta);
	fx->quality_ui = axis_web_quality_new(fx->quality);
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_meta_get_module(fx->meta_ui), fx->meta_ui,
		&error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_quality_get_module(), fx->quality_ui, &error));
	g_assert_true(axis_module_registry_register(fx->registry, axis_web_arr_get_module(), fx->ui, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_add_modules(fx->settings, fx->registry, &error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_INDEXER_MODULE_ID, axis_indexers_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_DOWNLOAD_MODULE_ID, axis_downloads_get_setting_table(),
		&error));
	g_assert_true(axis_settings_add_table(fx->settings, AXIS_TV_MODULE_ID, axis_tv_get_module()->settings, &error));
	g_assert_no_error(error);
	g_assert_true(axis_settings_load(fx->settings, fx->t->pool, &error));
	g_assert_true(axis_module_state_load(fx->registry, fx->t->pool, &error));
	g_assert_no_error(error);
	axis_web_settings_sync(fx->web_settings);
	g_assert_true(axis_settings_set(fx->settings, "metadata.fixture_key", AXIS_TEST_META_KEY, &error));
	g_assert_true(axis_settings_set(fx->settings, "metadata.fixture_rate", "50", &error));
	g_assert_true(axis_settings_set(fx->settings, AXIS_META_TVDB_SETTING_RATE, "50", &error));
	g_assert_no_error(error);

	fx->profile = axis_test_db_query(fx->t->db, "SELECT name FROM quality_profile ORDER BY id LIMIT 1");
	g_assert_nonnull(fx->profile);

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
	fx->session = soup_session_new_with_options("timeout", 300, "idle-timeout", 300, NULL);
}

static void
fixture_teardown(Fixture *fx, gconstpointer data)
{
	if (fx->t == NULL) {
		axis_test_log_reset();
		return;
	}
	axis_arr_apply_hook = NULL;
	axis_arr_apply_hook_data = NULL;
	g_object_unref(fx->session);
	htmx_server_stop(fx->server);
	axis_web_stop(fx->web);
	axis_arr_stop(fx->arr);
	if (fx->queue != NULL)
		g_assert_true(axis_job_queue_stop(fx->queue, 10000));
	axis_web_arr_stop(fx->ui);
	axis_web_meta_stop(fx->meta_ui);
	axis_web_quality_stop(fx->quality_ui);
	axis_module_registry_stop_all(fx->registry);
	axis_web_settings_stop(fx->web_settings);
	axis_downloads_stop(fx->downloads);
	axis_indexers_stop(fx->indexers);
	axis_meta_stop(fx->meta);
	while (g_main_context_iteration(NULL, FALSE))
		;
	g_clear_object(&fx->queue);
	axis_web_free(fx->web);
	axis_web_auth_free(fx->auth);
	g_object_unref(fx->server);
	axis_module_registry_free(fx->registry);
	axis_web_arr_free(fx->ui);
	axis_arr_unref(fx->arr);
	axis_tv_unref(fx->tv);
	axis_test_sonarr_free(fx->sonarr);
	axis_downloads_unref(fx->downloads);
	axis_indexers_unref(fx->indexers);
	axis_web_quality_free(fx->quality_ui);
	axis_quality_store_unref(fx->quality);
	axis_web_meta_free(fx->meta_ui);
	axis_meta_unref(fx->meta);
	axis_web_settings_free(fx->web_settings);
	axis_test_meta_fixture_free(fx->fa);
	axis_test_tvdb_free(fx->tvdb);
	axis_settings_unref(fx->settings);
	axis_data_dir_unref(fx->data);
	g_free(fx->disk);
	g_free(fx->shows_dir);
	g_free(fx->admin);
	g_free(fx->viewer);
	g_free(fx->profile);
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

static gchar *
plain(const gchar *html)
{
	g_autofree gchar *unbroken = axis_test_web_unbroken(html);
	g_autoptr(GString) text = g_string_new(unbroken);

	g_string_replace(text, "&#39;", "'", 0);
	g_string_replace(text, "&apos;", "'", 0);
	g_string_replace(text, "&#x27;", "'", 0);
	g_string_replace(text, "&quot;", "\"", 0);
	g_string_replace(text, "&amp;", "&", 0);
	return g_string_free(g_steal_pointer(&text), FALSE);
}

static void
assert_contains(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *text = haystack != NULL ? plain(haystack) : NULL;

	if (text == NULL || strstr(text, needle) == NULL)
		g_error("expected to find '%s' in:\n%s", needle, haystack != NULL ? haystack : "(null)");
}

static void
assert_lacks(
	const gchar *haystack,
	const gchar *needle
){
	g_autofree gchar *text = haystack != NULL ? plain(haystack) : NULL;

	if (text != NULL && strstr(text, needle) != NULL)
		g_error("did not expect '%s' in:\n%s", needle, haystack);
}

static void
assert_query(
	Fixture     *fx,
	const gchar *sql,
	const gchar *expected
){
	g_autofree gchar *found = axis_test_db_query(fx->t->db, sql);

	if (g_strcmp0(found, expected) != 0)
		g_error("%s\n  gave %s, expected %s", sql, found != NULL ? found : "(null)", expected);
}

static void
queue_start(Fixture *fx)
{
	const AxisModuleInfo *module = axis_web_arr_get_module();
	g_autoptr(AxisJobRegistry) registry = axis_job_registry_new();
	g_autoptr(GError) error = NULL;

	if (fx->queue != NULL)
		return;
	g_assert_cmpstr(module->job_handlers[0].kind, ==, AXIS_ARR_READ_KIND);
	g_assert_true(axis_job_registry_add(registry, &module->job_handlers[0], fx->ui, &error));
	g_assert_cmpstr(module->job_handlers[2].kind, ==, AXIS_ARR_APPLY_KIND);
	g_assert_true(axis_job_registry_add(registry, &module->job_handlers[2], fx->ui, &error));
	g_assert_no_error(error);
	fx->queue = axis_job_queue_new(fx->t->pool, registry);
	axis_job_queue_set_poll_interval(fx->queue, 50);
	g_assert_true(axis_job_queue_start(fx->queue, &error));
	g_assert_no_error(error);
}

static gint64
add_sonarr(Fixture *fx)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *base = axis_test_sonarr_base(fx->sonarr);
	AxisArrSourceSpec spec;
	gint64 id = 0;

	memset(&spec, 0, sizeof(spec));
	spec.app = "sonarr";
	spec.name = "Sonarr";
	spec.address = base;
	spec.secret = KEY;
	spec.user = "root";
	g_assert_true(axis_arr_save_source(fx->arr, 0, &spec, &id, &error));
	g_assert_no_error(error);
	return id;
}

/* "Read what Sonarr has", from the page, to the end. */
static void
read_from_page(
	Fixture *fx,
	gint64   source
){
	g_autofree gchar *page = g_strdup_printf("/migrate/%" G_GINT64_FORMAT, source);
	g_autofree gchar *action = g_strdup_printf("/migrate/%" G_GINT64_FORMAT "/read", source);
	g_autofree gchar *sql = g_strdup_printf("SELECT count(*) FROM arr_plan p WHERE p.source_id = %" G_GINT64_FORMAT
		" AND p.state = 'complete' AND p.id = (SELECT max(id) FROM arr_plan) AND NOT EXISTS (SELECT 1 FROM job j"
		" WHERE j.kind = 'arr.read' AND j.state IN ('queued', 'running'))", source);
	AxisTestReply posted;

	queue_start(fx);
	posted = post_as(fx, fx->admin, page, action, NULL);
	g_assert_cmpuint(posted.status, ==, 303);
	assert_contains(axis_test_reply_header(&posted, "Location"), "done=reading");
	axis_test_reply_clear(&posted);
	if (!axis_test_wait_query(fx->t->db, sql, "1", 90000)) {
		g_autofree gchar *problem = axis_test_db_query(fx->t->db, "SELECT coalesce(problem, state) FROM arr_plan"
			" ORDER BY id DESC LIMIT 1");

		g_error("the reading did not complete: %s", problem);
	}
}

/* Maps Sonarr's /tv to the library folder, from the page.  (The quality
 * profile needs no choice: Sonarr's has the name of one of Axis's.) */
static void
map_tv(
	Fixture *fx,
	gint64   source
){
	g_autofree gchar *page = g_strdup_printf("/migrate/%" G_GINT64_FORMAT "/preview", source);
	g_autofree gchar *form = g_strdup_printf("profile_ids=&folder_rows=1&folder_prefix_0=%%2Ftv&folder_root_0=%"
		G_GINT64_FORMAT "&folder_below_0=&unmonitored=yes", fx->root_id);
	AxisTestReply posted = post_as(fx, fx->admin, page, page, form);

	g_assert_cmpuint(posted.status, ==, 303);
	axis_test_reply_clear(&posted);
}

static gchar *
digest_now(
	Fixture *fx,
	gint64   source
){
	g_autoptr(AxisArrPreview) preview = NULL;
	g_autoptr(GError) error = NULL;

	g_assert_true(axis_arr_preview(fx->arr, source, AXIS_ARR_SKIP_NONE, 0, 0, &preview, &error));
	g_assert_no_error(error);
	g_assert_nonnull(preview->digest);
	return g_strdup(preview->digest);
}

static AxisTestReply
confirm_run(
	Fixture     *fx,
	gint64       source,
	const gchar *digest
){
	g_autofree gchar *page = g_strdup_printf("/migrate/%" G_GINT64_FORMAT "/preview", source);
	g_autofree gchar *action = g_strdup_printf("/migrate/%" G_GINT64_FORMAT "/run", source);
	g_autofree gchar *form = g_strdup_printf("digest=%s", digest);

	return post_as(fx, fx->admin, page, action, form);
}

/* Confirms the preview as it stands and waits for the run; how it ended. */
static gchar *
run_from_preview(
	Fixture *fx,
	gint64   source
){
	g_autofree gchar *digest = digest_now(fx, source);
	AxisTestReply posted;

	queue_start(fx);
	posted = confirm_run(fx, source, digest);
	g_assert_cmpuint(posted.status, ==, 303);
	assert_contains(axis_test_reply_header(&posted, "Location"), "done=running");
	axis_test_reply_clear(&posted);
	if (!axis_test_wait_query(fx->t->db, "SELECT count(*) FROM job WHERE kind = 'arr.apply'"
	        " AND state IN ('queued', 'running')", "0", 120000))
		g_error("the run did not end");
	return axis_test_db_query(fx->t->db, "SELECT CASE WHEN state = 'succeeded' THEN 'succeeded' ELSE state::text ||"
		" coalesce(': ' || last_error, '') END FROM job WHERE kind = 'arr.apply' ORDER BY id DESC LIMIT 1");
}

static gint
compare_lines(
	gconstpointer a,
	gconstpointer b
){
	return strcmp(*(const gchar *const *)a, *(const gchar *const *)b);
}

static void
collect_files(
	const gchar *dir,
	const gchar *below,
	GPtrArray   *lines
){
	g_autoptr(GDir) open = g_dir_open(dir, 0, NULL);
	const gchar *name;

	g_assert_nonnull(open);
	while ((name = g_dir_read_name(open)) != NULL) {
		g_autofree gchar *path = g_build_filename(dir, name, NULL);
		g_autofree gchar *rel = below[0] != '\0' ? g_strconcat(below, "/", name, NULL) : g_strdup(name);
		GStatBuf st;

		g_assert_cmpint(g_lstat(path, &st), ==, 0);
		if (S_ISDIR(st.st_mode)) {
			g_ptr_array_add(lines, g_strdup_printf("%s/ %" G_GUINT64_FORMAT, rel, (guint64)st.st_ino));
			collect_files(path, rel, lines);
		} else {
			g_autofree gchar *content = NULL;
			gsize length = 0;

			g_assert_true(g_file_get_contents(path, &content, &length, NULL));
			g_ptr_array_add(lines, g_strdup_printf("%s %" G_GUINT64_FORMAT " %" G_GSIZE_FORMAT " %" G_GINT64_FORMAT
				" %s", rel, (guint64)st.st_ino, length, (gint64)st.st_mtime, content));
		}
	}
}

/* Every file and folder below the library folder: its path, its inode, its
 * size, its modification time and its content. */
static gchar *
disk_fingerprint(Fixture *fx)
{
	g_autoptr(GPtrArray) lines = g_ptr_array_new_with_free_func(g_free);

	collect_files(fx->shows_dir, "", lines);
	g_ptr_array_sort(lines, compare_lines);
	g_ptr_array_add(lines, NULL);
	return g_strjoinv("\n", (gchar **)lines->pdata);
}

/* ── The library in Sonarr ──────────────────────────────────────── */

static void
add_series(
	GString     *json,
	gint64       id,
	const gchar *title,
	gint         year,
	gint64       tvdb,
	const gchar *type,
	const gchar *new_items,
	const gchar *seasons
){
	g_string_append_printf(json, "%s{\"id\":%" G_GINT64_FORMAT ",\"title\":\"%s\",\"year\":%d,\"tvdbId\":%"
		G_GINT64_FORMAT ",\"monitored\":true,\"seriesType\":\"%s\",\"qualityProfileId\":4,\"monitorNewItems\":\"%s\","
		"\"path\":\"/tv/%s (%d)\",\"rootFolderPath\":\"/tv\",\"seasons\":%s}", json->len > 1 ? "," : "", id, title,
		year, tvdb, type, new_items, title, year, seasons);
}

/* One of Sonarr's episodes; @date NULL for none. */
static void
add_episode(
	GString     *json,
	gint64       id,
	gint         season,
	gint         number,
	const gchar *date,
	gboolean     monitored,
	gint64       file
){
	g_autofree gchar *aired = date != NULL ? g_strdup_printf("\"airDate\":\"%s\",", date) : g_strdup("");

	g_string_append_printf(json, "%s{\"id\":%" G_GINT64_FORMAT ",\"tvdbId\":%" G_GINT64_FORMAT ",\"seasonNumber\":%d,"
		"\"episodeNumber\":%d,%s\"title\":\"A Made Up Episode\",\"monitored\":%s,\"hasFile\":%s,\"episodeFileId\":%"
		G_GINT64_FORMAT "}", json->len > 1 ? "," : "", id, 9000000 + id, season, number, aired,
		monitored ? "true" : "false", file > 0 ? "true" : "false", file);
}

static void
add_file(
	GString     *json,
	gint64       id,
	const gchar *path,
	gint64       size
){
	g_string_append_printf(json, "%s{\"id\":%" G_GINT64_FORMAT ",\"path\":\"%s\",\"size\":%" G_GINT64_FORMAT
		",\"quality\":{\"quality\":{\"name\":\"WEBDL-1080p\"}},\"sceneName\":\"A.Made.Up.Release-MADEUP\"}",
		json->len > 1 ? "," : "", id, path, size);
}

/* Sonarr's lists of series @id. */
static void
lists(
	Fixture     *fx,
	gint64       id,
	GString     *episodes,
	GString     *files
){
	g_string_append_c(episodes, ']');
	g_string_append_c(files, ']');
	axis_test_sonarr_set_episodes(fx->sonarr, id, episodes->str);
	axis_test_sonarr_set_episode_files(fx->sonarr, id, files->str);
	g_string_assign(episodes, "[");
	g_string_assign(files, "[");
}

#define SEASON_1 "[{\"seasonNumber\":1,\"monitored\":true}]"
#define SEASONS_01 "[{\"seasonNumber\":0,\"monitored\":false},{\"seasonNumber\":1,\"monitored\":true}]"

/* What Sonarr has: one series for each rule (see the provider's table). */
static void
library(Fixture *fx)
{
	g_autoptr(GString) series = g_string_new("[");
	g_autoptr(GString) episodes = g_string_new("[");
	g_autoptr(GString) files = g_string_new("[");
	g_autofree gchar *profiles = g_strdup_printf("[{\"id\":4,\"name\":\"%s\"}]", fx->profile);

	add_series(series, 1, "Quiet Harbour Lights", 2016, 82001, "standard", "all", SEASONS_01);
	add_series(series, 2, "Bramble Point Ferry", 2020, 82002, "standard", "all", SEASON_1);
	add_series(series, 3, "Lantern Moss", 2018, 82003, "standard", "all", SEASONS_01);
	add_series(series, 4, "Copperline Tales", 2019, 82004, "standard", "all", SEASON_1);
	add_series(series, 5, "Wren Hollow", 2017, 82005, "standard", "all", "[{\"seasonNumber\":2,\"monitored\":true}]");
	add_series(series, 6, "Pebble Drift", 2015, 82006, "standard", "none",
		"[{\"seasonNumber\":1,\"monitored\":true},{\"seasonNumber\":3,\"monitored\":true}]");
	add_series(series, 7, "Sable Orchard", 2016, 82007, "standard", "all", SEASON_1);
	add_series(series, 8, "Tidewater Clocks", 2014, 82008, "standard", "all", SEASON_1);
	add_series(series, 9, "Fernway Station", 2013, 82009, "standard", "all",
		"[{\"seasonNumber\":1,\"monitored\":true},{\"seasonNumber\":2,\"monitored\":true}]");
	add_series(series, 10, "Starling Gate", 2019, 82010, "anime", "all", SEASON_1);
	g_string_append_c(series, ']');
	axis_test_sonarr_set_series(fx->sonarr, series->str);
	axis_test_sonarr_set_profiles(fx->sonarr, profiles);
	axis_test_sonarr_set_folders(fx->sonarr, "[{\"path\":\"/tv\",\"accessible\":true}]");
	axis_test_sonarr_set_queue(fx->sonarr, NULL, 0);

	/* 1: a single, a double episode in one file, an episode whose file Axis
	 * does not see, one Sonarr does not monitor (dated otherwise by TMDb),
	 * an announced one dated by neither, and a special Sonarr does not
	 * monitor (dated otherwise by TMDb). */
	add_episode(episodes, 101, 1, 1, "2016-03-01", TRUE, 1001);
	add_episode(episodes, 102, 1, 2, "2016-03-08", TRUE, 1002);
	add_episode(episodes, 103, 1, 3, "2016-03-08", TRUE, 1002);
	add_episode(episodes, 104, 1, 4, "2016-03-15", TRUE, 1003);
	add_episode(episodes, 105, 1, 5, "2016-03-22", FALSE, 0);
	add_episode(episodes, 106, 1, 6, NULL, TRUE, 0);
	add_episode(episodes, 107, 0, 1, "2015-12-24", FALSE, 0);
	add_file(files, 1001, "/tv/Quiet Harbour Lights (2016)/Season 1/Quiet Harbour Lights - S01E01.mkv", 5);
	add_file(files, 1002, "/tv/Quiet Harbour Lights (2016)/Season 1/Quiet Harbour Lights - S01E02-E03.mkv", 7);
	add_file(files, 1003, "/tv/Quiet Harbour Lights (2016)/Season 1/Quiet Harbour Lights - S01E04.mkv", 6);
	lists(fx, 1, episodes, files);

	/* 2: its second episode, with a file, a day apart. */
	add_episode(episodes, 201, 1, 1, "2020-01-06", TRUE, 2001);
	add_episode(episodes, 202, 1, 2, "2020-01-13", TRUE, 2002);
	add_file(files, 2001, "/tv/Bramble Point Ferry (2020)/Season 1/Bramble Point Ferry - S01E01.mkv", 5);
	add_file(files, 2002, "/tv/Bramble Point Ferry (2020)/Season 1/Bramble Point Ferry - S01E02.mkv", 5);
	lists(fx, 2, episodes, files);

	/* 3: a special Sonarr does not monitor but has a file for. */
	add_episode(episodes, 301, 1, 1, "2018-02-01", TRUE, 0);
	add_episode(episodes, 302, 0, 1, "2018-12-24", FALSE, 3001);
	add_file(files, 3001, "/tv/Lantern Moss (2018)/Specials/Lantern Moss - S00E01.mkv", 9);
	lists(fx, 3, episodes, files);

	/* 4: a double premiere in one file. */
	add_episode(episodes, 401, 1, 1, "2019-05-01", TRUE, 4001);
	add_episode(episodes, 402, 1, 2, "2019-05-01", TRUE, 4001);
	add_file(files, 4001, "/tv/Copperline Tales (2019)/Season 1/Copperline Tales - S01E01-E02.mkv", 7);
	lists(fx, 4, episodes, files);

	/* 5: an episode with a file that neither dates, and one Sonarr dates. */
	add_episode(episodes, 501, 2, 1, NULL, TRUE, 5001);
	add_episode(episodes, 502, 2, 2, "2017-09-10", TRUE, 0);
	add_file(files, 5001, "/tv/Wren Hollow (2017)/Season 2/Wren Hollow - S02E01.mkv", 9);
	lists(fx, 5, episodes, files);

	/* 6: a monitored third season TMDb does not have. */
	add_episode(episodes, 601, 1, 1, "2015-01-05", TRUE, 0);
	add_episode(episodes, 602, 3, 1, "2017-01-09", TRUE, 0);
	lists(fx, 6, episodes, files);

	/* 7: four episodes of five. */
	add_episode(episodes, 701, 1, 1, "2016-02-01", TRUE, 0);
	add_episode(episodes, 702, 1, 2, "2016-02-08", TRUE, 0);
	add_episode(episodes, 703, 1, 3, "2016-02-15", TRUE, 0);
	add_episode(episodes, 704, 1, 4, "2016-02-22", TRUE, 0);
	lists(fx, 7, episodes, files);

	/* 8: the second episode twice. */
	add_episode(episodes, 801, 1, 1, "2014-06-02", TRUE, 0);
	add_episode(episodes, 802, 1, 2, "2014-06-09", TRUE, 0);
	add_episode(episodes, 803, 1, 2, "2014-06-09", TRUE, 0);
	lists(fx, 8, episodes, files);

	/* 9: two seasons, of which TMDb's second cannot be read. */
	add_episode(episodes, 901, 1, 1, "2013-01-07", TRUE, 0);
	add_episode(episodes, 902, 2, 1, "2014-01-06", TRUE, 0);
	lists(fx, 9, episodes, files);

	/* 10: anime that agrees. */
	add_episode(episodes, 1001, 1, 1, "2019-04-06", TRUE, 10001);
	add_episode(episodes, 1002, 1, 2, "2019-04-13", TRUE, 0);
	add_file(files, 10001, "/tv/Starling Gate (2019)/Season 1/Starling Gate - S01E01.mkv", 5);
	lists(fx, 10, episodes, files);
}

/* Sonarr is read and the folder is mapped; the connection's number. */
static gint64
read_library(Fixture *fx)
{
	gint64 source = add_sonarr(fx);

	library(fx);
	read_from_page(fx, source);
	map_tv(fx, source);
	return source;
}

/* The links of the series titled @title, by file: "S01E02 S01E03" each. */
static gchar *
links_of(
	Fixture     *fx,
	const gchar *title
){
	return axis_test_db_queryf(fx->t->db, "SELECT string_agg(x.line, ' | ' ORDER BY x.line) FROM (SELECT f.rel_path"
		" || ' = ' || string_agg('S' || lpad(e.season_number::text, 2, '0') || 'E' || lpad(e.number::text, 2, '0'), ' '"
		" ORDER BY e.season_number, e.number) || ' ' || sf.hand_how AS line FROM series_file sf"
		" JOIN library_file f ON f.id = sf.file_id JOIN series_file_episode sfe ON sfe.file_id = sf.file_id"
		" JOIN series_episode e ON e.id = sfe.episode_id JOIN series s ON s.id = sf.series_id JOIN meta_title t"
		" ON t.id = s.title_id WHERE t.title = '%s' GROUP BY f.rel_path, sf.hand_how) x", title);
}

/* ── The tests ──────────────────────────────────────────────────── */

/* Without a TheTVDB key: Sonarr read, TheTVDB asked nothing, and the
 * preview's decision for each rule. */
static void
test_no_key(Fixture *fx, gconstpointer data)
{
	gint64 source = add_sonarr(fx);
	g_autoptr(AxisArrPreview) preview = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply page;

	library(fx);
	g_assert_false(axis_arr_series_tvdb(fx->arr));
	/* The connection's page offers the reading, and says what comes of it
	 * without the key, with the way to the key. */
	page = get_as(fx, fx->admin, "/migrate/1");
	g_assert_cmpuint(page.status, ==, 200);
	assert_contains(page.body, "/migrate/1/read");
	assert_contains(page.body, "Axis has no TheTVDB key. Sonarr numbers its series as TheTVDB does, so without the "
		"key a series is migrated under TMDb's numbering, and only when TMDb has every episode Sonarr monitors or has "
		"a file for at the same season and number, with the same air date.");
	assert_contains(page.body, "Open Movie and TV details to set the TheTVDB key");
	axis_test_reply_clear(&page);

	read_from_page(fx, source);
	map_tv(fx, source);
	/* TheTVDB was asked nothing; the provider's own episodes were read, the
	 * season that does not answer apart. */
	g_assert_cmpuint(axis_test_plex_n_requests(axis_test_tvdb_api(fx->tvdb)), ==, 0);
	assert_query(fx, "SELECT count(*) FROM arr_plan_item WHERE match = 'matched' AND n_episodes IS NOT NULL", "10");
	assert_query(fx, "SELECT count(*) FROM meta_season s JOIN meta_title t ON t.id = s.title_id"
		" WHERE t.title = 'Fernway Station' AND s.source = 'fixture' AND s.episodes_fetched_at IS NULL", "1");

	g_assert_true(axis_arr_preview(fx->arr, source, AXIS_ARR_SKIP_NONE, 0, 0, &preview, &error));
	g_assert_no_error(error);
	g_assert_false(preview->series_tvdb);
	g_assert_cmpuint(preview->counts[AXIS_ARR_SKIP_NONE], ==, 2);
	g_assert_cmpuint(preview->counts[AXIS_ARR_SKIP_NUMBERING], ==, 7);
	g_assert_cmpuint(preview->counts[AXIS_ARR_SKIP_NOT_LOOKED_UP], ==, 1);

	page = get_as(fx, fx->admin, "/migrate/1/preview");
	g_assert_cmpuint(page.status, ==, 200);
	assert_contains(page.body, "id=\"arr-needs-tvdb\"");
	assert_contains(page.body, "Axis has no TheTVDB key. Sonarr numbers its series as TheTVDB does, so without the key "
		"a series is migrated under TMDb's numbering, and only when the two agree wherever it matters");
	assert_contains(page.body, "Would migrate 2 series");
	assert_contains(page.body, "A series migrated from Sonarr would follow TMDb's numbering: Axis has no TheTVDB key.");
	assert_contains(page.body, "TMDb's numbering: its episodes agree with Sonarr's.");
	assert_lacks(page.body, ". TheTVDB's aired order.");
	assert_contains(page.body, "numbered as TMDb numbers it from the start");
	/* Each series skipped with the episode at fault. */
	assert_contains(page.body, "TMDb's numbering does not agree with Sonarr's (7)");
	assert_contains(page.body, "TMDb's numbering does not agree with Sonarr's: Sonarr dates S01E02 2020-01-13, and "
		"TMDb 2020-01-14.");
	assert_contains(page.body, "TMDb's numbering does not agree with Sonarr's: Sonarr dates S00E01 2018-12-24, and "
		"TMDb 2018-12-25.");
	assert_contains(page.body, "TMDb's numbering does not agree with Sonarr's: Sonarr dates S01E02 2019-05-01, and "
		"TMDb 2019-05-08.");
	assert_contains(page.body, "TMDb's numbering does not agree with Sonarr's: Sonarr has a file for S02E01, and "
		"neither Sonarr nor TMDb gives it an air date. 1 more episode does not agree either.");
	assert_contains(page.body, "TMDb's numbering does not agree with Sonarr's: TMDb has no S03E01, which Sonarr "
		"monitors or has a file for.");
	assert_contains(page.body, "TMDb's numbering does not agree with Sonarr's: TMDb has S01E05, aired 2016-02-29, which "
		"Sonarr does not list, in a season Axis would monitor.");
	assert_contains(page.body, "TMDb's numbering does not agree with Sonarr's: Sonarr lists S01E02 twice.");
	assert_contains(page.body, "Not looked up yet: TMDb's episodes of it were not read. Read Sonarr again");
	axis_test_reply_clear(&page);

	/* The run's own look agrees, series by series. */
	{
		g_autoptr(AxisArrPreview) decided = NULL;
		g_autoptr(GPtrArray) decisions = NULL;
		guint i;

		g_assert_true(axis_arr_preview_decide(fx->arr, source, AXIS_ARR_SKIP_NONE, 0, 0, &decided, &decisions, &error));
		g_assert_no_error(error);
		g_assert_cmpuint(decisions->len, ==, 2);
		for (i = 0; i < decisions->len; i++) {
			const AxisArrDecision *decision = g_ptr_array_index(decisions, i);

			g_assert_true(decision->strict);
			g_assert_null(decision->source);
		}
	}
	/* Nothing of the library changed. */
	assert_query(fx, "SELECT (SELECT count(*) FROM series) + (SELECT count(*) FROM series_file) +"
		" (SELECT count(*) FROM arr_brought)", "0");
	axis_test_sonarr_assert_read_only(fx->sonarr);
}

/* The two series that agree come under TMDb's numbering, their files linked
 * by Sonarr's places, and nothing is searched for. */
static void
test_run_brings(Fixture *fx, gconstpointer data)
{
	gint64 source = read_library(fx);
	g_autofree gchar *before = disk_fingerprint(fx);
	g_autofree gchar *after = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *links = NULL;

	state = run_from_preview(fx, source);
	g_assert_cmpstr(state, ==, "succeeded");
	/* The two, under the provider's own numbering, held. */
	assert_query(fx, "SELECT string_agg(t.title || '/' || s.episode_source || '/' || s.search_hold || '/' || s.kind ||"
		" '/' || (s.brought_absolute IS NULL), ' ' ORDER BY t.title) FROM series s JOIN meta_title t ON t.id = s.title_id",
		"Quiet Harbour Lights/fixture/brought/standard/true Starling Gate/fixture/brought/anime/true");
	/* Files linked by Sonarr's places: a double episode's on both. */
	links = links_of(fx, "Quiet Harbour Lights");
	g_assert_cmpstr(links, ==,
		"Quiet Harbour Lights (2016)/Season 1/Quiet Harbour Lights - S01E01.mkv = S01E01 brought | "
		"Quiet Harbour Lights (2016)/Season 1/Quiet Harbour Lights - S01E02-E03.mkv = S01E02 S01E03 brought");
	g_free(links);
	links = links_of(fx, "Starling Gate");
	g_assert_cmpstr(links, ==, "Starling Gate (2019)/Season 1/Starling Gate - S01E01.mkv = S01E01 brought");
	/* Monitoring as Sonarr has it; the episode whose file Axis does not see
	 * held apart; the one to come monitored as its season is. */
	assert_query(fx, "SELECT string_agg('S' || e.season_number || 'E' || e.number || '=' || e.monitored || '/' ||"
		" coalesce(e.search_hold, '-'), ' ' ORDER BY e.season_number, e.number) FROM series_episode e JOIN series s"
		" ON s.id = e.series_id JOIN meta_title t ON t.id = s.title_id WHERE t.title = 'Quiet Harbour Lights'"
		" AND e.gone_at IS NULL",
		"S0E1=false/- S1E1=true/- S1E2=true/- S1E3=true/- S1E4=true/file_unseen S1E5=false/- S1E6=true/- "
		"S1E7=true/-");
	/* Nothing of a skipped series, and nothing searched. */
	assert_query(fx, "SELECT count(*) FROM series_file sf JOIN library_file f ON f.id = sf.file_id"
		" WHERE f.rel_path LIKE 'Bramble%' OR f.rel_path LIKE 'Copperline%'", "0");
	assert_query(fx, "SELECT count(*) FROM arr_brought", "2");
	assert_query(fx, "SELECT (SELECT count(*) FROM job WHERE kind = 'tv.search') + (SELECT count(*) FROM series_grab)"
		" + (SELECT count(*) FROM series_search)", "0");
	/* The anime one: no absolute numbers under TMDb's numbering. */
	assert_query(fx, "SELECT count(*) FROM series_event v JOIN series s ON s.id = v.series_id JOIN meta_title t"
		" ON t.id = s.title_id WHERE t.title = 'Starling Gate' AND v.text LIKE '%absolute%'", "0");
	assert_query(fx, "SELECT count(*) FROM series_event v JOIN series s ON s.id = v.series_id JOIN meta_title t"
		" ON t.id = s.title_id WHERE t.title = 'Quiet Harbour Lights' AND v.text LIKE 'Migrated from Sonarr (Sonarr) by"
		" root, with the quality profile % numbered as %'", "1");
	/* Nothing on disk changed; Sonarr only read; TheTVDB asked nothing. */
	after = disk_fingerprint(fx);
	g_assert_cmpstr(after, ==, before);
	axis_test_sonarr_assert_read_only(fx->sonarr);
	g_assert_cmpuint(axis_test_plex_n_requests(axis_test_tvdb_api(fx->tvdb)), ==, 0);
}

/* The seam of the run: before the first series is taken, TMDb's date of
 * Quiet Harbour Lights' first episode moves in the store. */
static gboolean
move_a_date(
	guint     index,
	gpointer  data,
	GError  **error
){
	Fixture *fx = data;

	/* (On the run's own thread: through the pool, not the test's one
	 * connection, which the test's thread is polling with.) */
	if (index == 0)
		return axis_db_pool_exec(fx->t->pool, "UPDATE meta_episode me SET air_date = DATE '2016-03-02' FROM meta_title t"
			" WHERE t.id = me.title_id AND t.title = 'Quiet Harbour Lights' AND me.season_number = 1"
			" AND me.number = 1", 0, NULL, NULL, error);
	return TRUE;
}

/* The check is made again in each series' transaction: a series that
 * stopped agreeing after the preview is not brought, and the run says which
 * episode; the other one is. */
static void
test_checked_again(Fixture *fx, gconstpointer data)
{
	gint64 source = read_library(fx);
	g_autofree gchar *state = NULL;

	axis_arr_apply_hook = move_a_date;
	axis_arr_apply_hook_data = fx;
	state = run_from_preview(fx, source);
	g_assert_true(g_str_has_prefix(state, "failed"));
	assert_contains(state, "1 series was not migrated: Quiet Harbour Lights (2016): TMDb's numbering of it no longer "
		"agrees with Sonarr's: Sonarr dates S01E01 2016-03-01, and TMDb 2016-03-02. The others were.");
	assert_query(fx, "SELECT string_agg(t.title, ' ') FROM series s JOIN meta_title t ON t.id = s.title_id",
		"Starling Gate");
	assert_query(fx, "SELECT count(*) FROM series_file sf JOIN library_file f ON f.id = sf.file_id"
		" WHERE f.rel_path LIKE 'Quiet%'", "0");
}

/* A later run links the file that became visible, by Sonarr's place in
 * TMDb's numbering, and ends its episode's hold. */
static void
test_second_run(Fixture *fx, gconstpointer data)
{
	gint64 source = read_library(fx);
	g_autoptr(AxisArrPreview) preview = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *state = NULL;
	g_autofree gchar *links = NULL;

	state = run_from_preview(fx, source);
	g_assert_cmpstr(state, ==, "succeeded");
	write_file(fx, "Quiet Harbour Lights (2016)/Season 1", "Quiet Harbour Lights - S01E04.mkv", "qh104x");
	scan(fx);
	read_from_page(fx, source);
	g_assert_true(axis_arr_preview(fx->arr, source, AXIS_ARR_SKIP_NONE, 0, 0, &preview, &error));
	g_assert_no_error(error);
	g_assert_cmpuint(preview->n_relink, ==, 1);
	g_assert_cmpuint(preview->n_relink_renumbered, ==, 0);
	g_assert_cmpuint(preview->counts[AXIS_ARR_SKIP_NONE], ==, 0);
	g_free(state);
	state = run_from_preview(fx, source);
	g_assert_cmpstr(state, ==, "succeeded");
	links = links_of(fx, "Quiet Harbour Lights");
	g_assert_cmpstr(links, ==,
		"Quiet Harbour Lights (2016)/Season 1/Quiet Harbour Lights - S01E01.mkv = S01E01 brought | "
		"Quiet Harbour Lights (2016)/Season 1/Quiet Harbour Lights - S01E02-E03.mkv = S01E02 S01E03 brought | "
		"Quiet Harbour Lights (2016)/Season 1/Quiet Harbour Lights - S01E04.mkv = S01E04 brought");
	assert_query(fx, "SELECT count(*) FROM series_episode WHERE search_hold IS NOT NULL", "0");
	assert_query(fx, "SELECT count(*) FROM job WHERE kind = 'tv.search'", "0");
}

/* A confirmation is of the numbering of the moment. */
static void
test_numbering_of_the_moment(Fixture *fx, gconstpointer data)
{
	gint64 source = read_library(fx);
	g_autofree gchar *digest = digest_now(fx, source);
	g_autoptr(AxisArrPreview) preview = NULL;
	g_autoptr(GError) error = NULL;
	AxisTestReply posted;

	/* A key set after the page was made: the run it confirmed is refused. */
	g_assert_true(axis_settings_set(fx->settings, AXIS_META_TVDB_SETTING_KEY, AXIS_TEST_TVDB_KEY, &error));
	g_assert_no_error(error);
	g_assert_true(axis_arr_series_tvdb(fx->arr));
	posted = confirm_run(fx, source, digest);
	g_assert_cmpuint(posted.status, ==, 409);
	assert_contains(posted.body, "The preview changed after this page was made. Nothing was migrated");
	axis_test_reply_clear(&posted);
	assert_query(fx, "SELECT count(*) FROM job WHERE kind = 'arr.apply'", "0");
	/* With the key, a series read without it waits for a reading under
	 * TheTVDB's aired order: none would be migrated from this plan. */
	g_assert_true(axis_arr_preview(fx->arr, source, AXIS_ARR_SKIP_NONE, 0, 0, &preview, &error));
	g_assert_no_error(error);
	g_assert_true(preview->series_tvdb);
	g_assert_cmpuint(preview->counts[AXIS_ARR_SKIP_NONE], ==, 0);
	g_assert_cmpuint(preview->counts[AXIS_ARR_SKIP_NUMBERING], ==, 0);
	g_assert_cmpuint(preview->counts[AXIS_ARR_SKIP_NOT_LOOKED_UP], ==, 10);
	assert_query(fx, "SELECT count(*) FROM series", "0");
}

int
main(int argc, char **argv)
{
	g_test_init(&argc, &argv, NULL);

#define ADD(path, func) AXIS_TEST_ADD_DB_CASE("/web-sonarr-strict/" path, Fixture, NULL, func)
	ADD("reading/no-key", test_no_key);
	ADD("run/brings", test_run_brings);
	ADD("run/checked-again", test_checked_again);
	ADD("run/second", test_second_run);
	ADD("preview/numbering", test_numbering_of_the_moment);
#undef ADD
	return g_test_run();
}
